//! [moonriver] #134: Import higher-bitrate BC1/BC3 textures from a player's own Wii U copy of Bayonetta 2
//! to replace the Switch release's ASTC 8x8 textures.
//!
//! Reads a Wii U `.wux`, `.wud` (with Cemu-format `keys.txt`), or an extracted Wii U folder (`content/data*.cpk`),
//! pairs every shared `.dat` archive against the Switch RomFS (`targets/romfs/data*.cpk`), deswizzles the Wii U
//! GX2 mip chains for Switch ASTC 8x8 textures, and writes a hash-indexed LZ4 texture pack (`build/cache/wiiu/`)
//! read directly by `runtime/tex_pack.c`. No game assets or keys are ever stored in this repository.

use aes::cipher::{BlockCipherDecrypt, KeyInit};
use aes::{Aes128, Block};
use rayon::prelude::*;
use std::collections::{HashMap, HashSet};
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom, Write};
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::Mutex;
use std::time::Instant;

// --------------------------------------------------------------------------- endian helpers

#[inline]
pub(super) fn r_u16_le(b: &[u8], o: usize) -> u16 {
    u16::from_le_bytes([b[o], b[o + 1]])
}
#[inline]
pub(super) fn r_u32_le(b: &[u8], o: usize) -> u32 {
    u32::from_le_bytes([b[o], b[o + 1], b[o + 2], b[o + 3]])
}
#[inline]
pub(super) fn r_u64_le(b: &[u8], o: usize) -> u64 {
    u64::from_le_bytes(b[o..o + 8].try_into().unwrap())
}
#[inline]
fn r_u16_be(b: &[u8], o: usize) -> u16 {
    u16::from_be_bytes([b[o], b[o + 1]])
}
#[inline]
fn r_u32_be(b: &[u8], o: usize) -> u32 {
    u32::from_be_bytes([b[o], b[o + 1], b[o + 2], b[o + 3]])
}
#[inline]
fn r_u64_be(b: &[u8], o: usize) -> u64 {
    u64::from_be_bytes(b[o..o + 8].try_into().unwrap())
}

// --------------------------------------------------------------------------- AES-128-CBC

fn aes128_cbc_decrypt(key: &[u8; 16], iv: &[u8; 16], data: &[u8]) -> Vec<u8> {
    let cipher = Aes128::new(key.into());
    let mut out = vec![0u8; data.len()];
    let mut prev = *iv;
    for (src, dst) in data.chunks_exact(16).zip(out.chunks_exact_mut(16)) {
        let mut blk = Block::default();
        blk.copy_from_slice(src);
        cipher.decrypt_block(&mut blk);
        for i in 0..16 {
            dst[i] = blk[i] ^ prev[i];
        }
        prev.copy_from_slice(src);
    }
    out
}

// --------------------------------------------------------------------------- Wii U keys.txt

fn parse_keys_file(path: &Path) -> Result<Vec<[u8; 16]>, String> {
    let text = fs::read_to_string(path).map_err(|e| format!("{}: {}", path.display(), e))?;
    let mut seen = HashSet::new();
    let mut keys = Vec::new();
    for line in text.lines() {
        let code = line.split('#').next().unwrap_or("");
        for tok in code.split_whitespace() {
            if tok.len() == 32 && tok.bytes().all(|b| b.is_ascii_hexdigit()) {
                let mut k = [0u8; 16];
                for i in 0..16 {
                    k[i] = u8::from_str_radix(&tok[i * 2..i * 2 + 2], 16).unwrap();
                }
                if seen.insert(k) {
                    keys.push(k);
                }
            }
        }
    }
    if keys.is_empty() {
        return Err(format!("{}: no 128-bit hex keys found", path.display()));
    }
    Ok(keys)
}

pub fn discover_wiiu_keys(hint: &Path, repo: &Path) -> Option<PathBuf> {
    let mut candidates = Vec::new();
    if let Some(p) = hint.parent() {
        candidates.push(p.join("keys.txt"));
    }
    if hint.is_dir() {
        candidates.push(hint.join("keys.txt"));
    }
    candidates.push(repo.join("keys.txt"));
    if let Ok(home) = std::env::var("HOME") {
        let h = PathBuf::from(home);
        candidates.push(h.join(".local/share/Cemu/keys.txt"));
        candidates.push(h.join(".config/Cemu/keys.txt"));
        candidates.push(h.join("Downloads/keys.txt"));
    }
    if let Ok(app) = std::env::var("APPDATA") {
        candidates.push(PathBuf::from(app).join("Cemu/keys.txt"));
    }
    candidates.into_iter().find(|p| p.is_file())
}

// --------------------------------------------------------------------------- WUX / WUD disc image reader

trait RawDisc: Send {
    fn read_at(&mut self, offset: u64, size: usize) -> Result<Vec<u8>, String>;
}

struct WudFile {
    f: File,
}

impl RawDisc for WudFile {
    fn read_at(&mut self, offset: u64, size: usize) -> Result<Vec<u8>, String> {
        let mut buf = vec![0u8; size];
        self.f.seek(SeekFrom::Start(offset)).map_err(|e| format!("WUD seek: {}", e))?;
        self.f.read_exact(&mut buf).map_err(|e| format!("WUD read: {}", e))?;
        Ok(buf)
    }
}

struct WuxFile {
    f: File,
    sector_size: u64,
    data_off: u64,
    lut: Vec<u32>,
}

impl WuxFile {
    fn open(path: &Path) -> Result<Self, String> {
        let mut f = File::open(path).map_err(|e| format!("{}: {}", path.display(), e))?;
        let mut hdr = [0u8; 32];
        f.read_exact(&mut hdr).map_err(|e| format!("{}: {}", path.display(), e))?;
        if &hdr[0..4] != b"WUX0" {
            return Err(format!("{}: not a WUX0 image", path.display()));
        }
        let sector_size = r_u32_le(&hdr, 8) as u64;
        let uncomp_size = r_u64_le(&hdr, 16);
        if sector_size == 0 || uncomp_size == 0 {
            return Err(format!("{}: invalid WUX header", path.display()));
        }
        let n_sectors = ((uncomp_size + sector_size - 1) / sector_size) as usize;
        let lut_bytes_len = n_sectors * 4;
        let data_off = (0x20u64 + lut_bytes_len as u64 + sector_size - 1) & !(sector_size - 1);
        let mut lut_raw = vec![0u8; lut_bytes_len];
        f.read_exact(&mut lut_raw).map_err(|e| format!("WUX LUT read: {}", e))?;
        let lut = lut_raw.chunks_exact(4).map(|c| u32::from_le_bytes(c.try_into().unwrap())).collect();
        Ok(Self { f, sector_size, data_off, lut })
    }
}

impl RawDisc for WuxFile {
    fn read_at(&mut self, mut offset: u64, mut size: usize) -> Result<Vec<u8>, String> {
        let mut out = Vec::with_capacity(size);
        let mut tmp = vec![0u8; self.sector_size as usize];
        while size > 0 {
            let sec = (offset / self.sector_size) as usize;
            let off_in = (offset % self.sector_size) as usize;
            let take = size.min(self.sector_size as usize - off_in);
            let phys = *self.lut.get(sec).ok_or_else(|| format!("WUX sector {} out of range", sec))? as u64;
            self.f
                .seek(SeekFrom::Start(self.data_off + phys * self.sector_size + off_in as u64))
                .map_err(|e| format!("WUX seek: {}", e))?;
            self.f.read_exact(&mut tmp[..take]).map_err(|e| format!("WUX read: {}", e))?;
            out.extend_from_slice(&tmp[..take]);
            offset += take as u64;
            size -= take;
        }
        Ok(out)
    }
}

struct FstCluster {
    addr: u32,
    hash_mode: u8,
}

struct FstFile {
    offset: u32,
    size: u32,
    cid: u16,
}

struct WudPartition {
    part_off: u64,
    key: [u8; 16],
    unit_sz: u64,
    clusters: Vec<FstCluster>,
    files: HashMap<String, FstFile>,
}

impl WudPartition {
    fn open(disc: &mut dyn RawDisc, part_off: u64, key: [u8; 16], fst_size: usize) -> Result<Self, String> {
        let enc = disc.read_at(part_off + 0x8000, fst_size)?;
        let fst = aes128_cbc_decrypt(&key, &[0u8; 16], &enc);
        if fst.len() < 0x20 || &fst[0..3] != b"FST" {
            return Err("invalid FST magic (wrong key?)".into());
        }
        let unit_sz = r_u32_be(&fst, 4) as u64;
        let num_clusters = r_u32_be(&fst, 8) as usize;
        let mut clusters = Vec::with_capacity(num_clusters);
        for i in 0..num_clusters {
            let off = 0x20 + i * 0x20;
            clusters.push(FstCluster {
                addr: r_u32_be(&fst, off),
                hash_mode: fst[off + 0x14],
            });
        }
        let fe_off = 0x20 + num_clusters * 0x20;
        let num_entries = r_u32_be(&fst, fe_off + 8) as usize;
        let str_off = fe_off + num_entries * 0x10;
        let get_name = |no: usize| -> String {
            let start = str_off + no;
            let end = fst[start..].iter().position(|&c| c == 0).map_or(fst.len(), |p| start + p);
            String::from_utf8_lossy(&fst[start..end]).into_owned()
        };
        let mut files = HashMap::new();
        let mut stack: Vec<(String, usize)> = vec![(String::new(), num_entries)];
        for idx in 1..num_entries {
            while stack.last().is_some_and(|&(_, end)| idx >= end) {
                stack.pop();
            }
            let eoff = fe_off + idx * 0x10;
            let tn = r_u32_be(&fst, eoff);
            let off_or_parent = r_u32_be(&fst, eoff + 4);
            let sz_or_next = r_u32_be(&fst, eoff + 8);
            let cid = r_u16_be(&fst, eoff + 14);
            let etype = (tn >> 24) as u8;
            let name = get_name((tn & 0x00FF_FFFF) as usize);
            let cur = &stack.last().unwrap().0;
            let path = if cur.is_empty() { name } else { format!("{}/{}", cur, name) };
            if etype & 1 != 0 {
                stack.push((path, sz_or_next as usize));
            } else {
                files.insert(path, FstFile { offset: off_or_parent, size: sz_or_next, cid });
            }
        }
        Ok(Self { part_off, key, unit_sz, clusters, files })
    }

    fn read_file(&self, disc: &mut dyn RawDisc, path: &str, offset_in_file: u64, size: usize) -> Result<Vec<u8>, String> {
        let fe = self.files.get(path).ok_or_else(|| format!("WUD file not found: {}", path))?;
        let c = &self.clusters[fe.cid as usize];
        let avail = (fe.size as u64).saturating_sub(offset_in_file) as usize;
        let to_read = size.min(avail);
        if to_read == 0 {
            return Ok(Vec::new());
        }
        let file_off = fe.offset as u64 * self.unit_sz + offset_in_file;
        let cluster_base = self.part_off + c.addr as u64 * 0x8000;
        let mut out = Vec::with_capacity(to_read);
        let mut pos = file_off;
        let mut rem = to_read;
        if c.hash_mode == 2 {
            while rem > 0 {
                let blk = pos / 0xFC00;
                let oi = (pos % 0xFC00) as usize;
                let take = rem.min(0xFC00 - oi);
                let raw_blk = disc.read_at(cluster_base + blk * 0x10000, 0x10000)?;
                let h0 = aes128_cbc_decrypt(&self.key, &[0u8; 16], &raw_blk[..0x400]);
                let h0_idx = (blk % 16) as usize;
                let iv: [u8; 16] = h0[h0_idx * 20..h0_idx * 20 + 16].try_into().unwrap();
                let data = aes128_cbc_decrypt(&self.key, &iv, &raw_blk[0x400..]);
                out.extend_from_slice(&data[oi..oi + take]);
                pos += take as u64;
                rem -= take;
            }
        } else {
            while rem > 0 {
                let sec = pos / 0x8000;
                let oi = (pos % 0x8000) as usize;
                let take = rem.min(0x8000 - oi);
                let raw = disc.read_at(cluster_base + sec * 0x8000, 0x8000)?;
                let dec = aes128_cbc_decrypt(&self.key, &[0u8; 16], &raw);
                out.extend_from_slice(&dec[oi..oi + take]);
                pos += take as u64;
                rem -= take;
            }
        }
        Ok(out)
    }
}

struct WudGame {
    disc: Box<dyn RawDisc>,
    gm: WudPartition,
}

impl WudGame {
    fn open(path: &Path, keys: &[[u8; 16]]) -> Result<Self, String> {
        let mut hdr4 = [0u8; 4];
        File::open(path)
            .and_then(|mut f| f.read_exact(&mut hdr4))
            .map_err(|e| format!("{}: {}", path.display(), e))?;
        let mut disc: Box<dyn RawDisc> = if &hdr4 == b"WUX0" {
            Box::new(WuxFile::open(path)?)
        } else {
            Box::new(WudFile { f: File::open(path).map_err(|e| format!("{}: {}", path.display(), e))? })
        };

        // 1. Find disc key by decrypting partition table header at 0x18000 (magic 0xCCA6E67B).
        let pt_first = disc.read_at(0x18000, 16)?;
        let disc_key = keys
            .iter()
            .copied()
            .find(|k| {
                let dec = aes128_cbc_decrypt(k, &[0u8; 16], &pt_first);
                r_u32_be(&dec, 0) == 0xCCA6_E67B
            })
            .ok_or_else(|| "no matching Wii U disc key found in keys.txt for this Bayonetta 2 disc".to_string())?;

        let pt = aes128_cbc_decrypt(&disc_key, &[0u8; 16], &disc.read_at(0x18000, 0x8000)?);
        let num_parts = r_u32_be(&pt, 0x1C) as usize;
        let mut si_off = None;
        let mut gm_parts: Vec<(usize, String, u64)> = Vec::new();
        for i in 0..num_parts {
            let off = 0x800 + i * 0x80;
            let name_end = pt[off..off + 0x19].iter().position(|&c| c == 0).unwrap_or(0x19);
            let name = String::from_utf8_lossy(&pt[off..off + name_end]).into_owned();
            let p_off = r_u32_be(&pt, off + 0x20) as u64 * 0x8000;
            if name == "SI" {
                si_off = Some(p_off);
            } else if name.starts_with("GM00050000") {
                gm_parts.push((i, name, p_off));
            }
        }
        let si_off = si_off.ok_or("WUD has no SI partition")?;
        let (gm_idx, _gm_name, gm_off) = gm_parts
            .into_iter()
            .next()
            .ok_or("WUD has no GM00050000 game partition")?;

        let si = WudPartition::open(disc.as_mut(), si_off, disc_key, 0x8000)?;
        let tik_path = format!("{:02}/title.tik", gm_idx);
        let tik = si.read_file(disc.as_mut(), &tik_path, 0, 0x350)?;
        if tik.len() < 0x1E4 {
            return Err("SI title.tik too short".into());
        }
        let enc_tkey: [u8; 16] = tik[0x1BF..0x1CF].try_into().unwrap();
        let mut tid_iv = [0u8; 16];
        tid_iv[..8].copy_from_slice(&tik[0x1DC..0x1E4]);

        // 2. Find Wii U Common Key by decrypting title_key and checking GM FST magic "FST".
        let gm_fst_first = disc.read_at(gm_off + 0x8000, 16)?;
        let title_key = keys
            .iter()
            .find_map(|ck| {
                let tk_vec = aes128_cbc_decrypt(ck, &tid_iv, &enc_tkey);
                let tk: [u8; 16] = tk_vec.try_into().unwrap();
                let fst0 = aes128_cbc_decrypt(&tk, &[0u8; 16], &gm_fst_first);
                if &fst0[0..3] == b"FST" { Some(tk) } else { None }
            })
            .ok_or_else(|| "no matching Wii U Common Key found in keys.txt".to_string())?;

        let gm = WudPartition::open(disc.as_mut(), gm_off, title_key, 0x80000)?;
        Ok(Self { disc, gm })
    }
}

enum WiiUSource {
    Wud(Mutex<WudGame>),
    Dir(PathBuf),
}

impl WiiUSource {
    fn open(path: &Path, keys_path: Option<&Path>, repo: &Path) -> Result<Self, String> {
        if path.is_dir() {
            let content = if path.join("content/data000.cpk").is_file() {
                path.join("content")
            } else if path.join("data000.cpk").is_file() {
                path.to_path_buf()
            } else {
                return Err(format!("{}: no data000.cpk or content/data000.cpk found", path.display()));
            };
            return Ok(Self::Dir(content));
        }
        let kp = match keys_path {
            Some(p) => p.to_path_buf(),
            None => discover_wiiu_keys(path, repo).ok_or_else(|| {
                "Wii U disc images (.wux / .wud) require a keys.txt file (pass --keys <path> or place keys.txt next to the dump)".to_string()
            })?,
        };
        let keys = parse_keys_file(&kp)?;
        Ok(Self::Wud(Mutex::new(WudGame::open(path, &keys)?)))
    }

    fn cpk_names(&self) -> Vec<String> {
        match self {
            Self::Wud(m) => {
                let g = m.lock().unwrap();
                let mut names: Vec<String> = g
                    .gm
                    .files
                    .keys()
                    .filter(|k| k.starts_with("content/") && k.ends_with(".cpk"))
                    .cloned()
                    .collect();
                names.sort();
                names
            }
            Self::Dir(dir) => {
                let mut names = Vec::new();
                if let Ok(rd) = fs::read_dir(dir) {
                    for e in rd.flatten() {
                        let name = e.file_name().to_string_lossy().into_owned();
                        if name.ends_with(".cpk") {
                            names.push(name);
                        }
                    }
                }
                names.sort();
                names
            }
        }
    }

    fn read_cpk_range(&self, cpk_name: &str, offset: u64, size: usize) -> Result<Vec<u8>, String> {
        match self {
            Self::Wud(m) => {
                let mut g = m.lock().unwrap();
                let g = &mut *g;
                g.gm.read_file(g.disc.as_mut(), cpk_name, offset, size)
            }
            Self::Dir(dir) => {
                let mut f = File::open(dir.join(cpk_name)).map_err(|e| format!("{}: {}", cpk_name, e))?;
                f.seek(SeekFrom::Start(offset)).map_err(|e| format!("{}: seek: {}", cpk_name, e))?;
                let mut buf = vec![0u8; size];
                f.read_exact(&mut buf).map_err(|e| format!("{}: read: {}", cpk_name, e))?;
                Ok(buf)
            }
        }
    }
}

// --------------------------------------------------------------------------- CRI CPK + CRILAYLA

enum UtfVal {
    U64(u64),
    Str(String),
    None,
}

impl UtfVal {
    fn as_u64(&self) -> Option<u64> {
        match self {
            Self::U64(v) => Some(*v),
            _ => None,
        }
    }
    fn as_str(&self) -> &str {
        match self {
            Self::Str(s) => s.as_str(),
            _ => "",
        }
    }
}

fn read_utf_val(buf: &[u8], pos: &mut usize, ctype: u8, base: usize, strings_off: usize) -> UtfVal {
    match ctype {
        0 | 1 => {
            let v = buf[*pos] as u64;
            *pos += 1;
            UtfVal::U64(v)
        }
        2 | 3 => {
            let v = r_u16_be(buf, *pos) as u64;
            *pos += 2;
            UtfVal::U64(v)
        }
        4 | 5 => {
            let v = r_u32_be(buf, *pos) as u64;
            *pos += 4;
            UtfVal::U64(v)
        }
        6 | 7 => {
            let v = r_u64_be(buf, *pos);
            *pos += 8;
            UtfVal::U64(v)
        }
        8 => {
            *pos += 4;
            UtfVal::None
        }
        0xA => {
            let off = r_u32_be(buf, *pos) as usize;
            *pos += 4;
            let s = base + strings_off + off;
            let e = buf[s..].iter().position(|&c| c == 0).map_or(buf.len(), |p| s + p);
            UtfVal::Str(String::from_utf8_lossy(&buf[s..e]).into_owned())
        }
        0xB => {
            *pos += 8;
            UtfVal::None
        }
        _ => UtfVal::None,
    }
}

fn parse_utf(buf: &[u8]) -> Result<Vec<HashMap<String, UtfVal>>, String> {
    if buf.len() < 32 || &buf[0..4] != b"@UTF" {
        return Err("bad @UTF magic".into());
    }
    let rows_off = r_u32_be(buf, 8) as usize;
    let strings_off = r_u32_be(buf, 12) as usize;
    let num_cols = r_u16_be(buf, 24) as usize;
    let row_len = r_u16_be(buf, 26) as usize;
    let num_rows = r_u32_be(buf, 28) as usize;
    let base = 8usize;

    let get_str = |off: usize| -> String {
        let s = base + strings_off + off;
        let e = buf[s..].iter().position(|&c| c == 0).map_or(buf.len(), |p| s + p);
        String::from_utf8_lossy(&buf[s..e]).into_owned()
    };

    let mut cols = Vec::with_capacity(num_cols);
    let mut pos = 32usize;
    for _ in 0..num_cols {
        let flags = buf[pos];
        pos += 1;
        let name = get_str(r_u32_be(buf, pos) as usize);
        pos += 4;
        let storage = flags & 0xF0;
        let ctype = flags & 0x0F;
        let cval = if storage == 0x30 {
            Some(read_utf_val(buf, &mut pos, ctype, base, strings_off))
        } else {
            None
        };
        cols.push((name, storage, ctype, cval));
    }

    let mut rows = Vec::with_capacity(num_rows);
    for r in 0..num_rows {
        let mut rpos = base + rows_off + r * row_len;
        let mut map = HashMap::with_capacity(num_cols);
        for (name, storage, ctype, cval) in &cols {
            let val = match *storage {
                0x30 => match cval.as_ref().unwrap() {
                    UtfVal::U64(v) => UtfVal::U64(*v),
                    UtfVal::Str(s) => UtfVal::Str(s.clone()),
                    UtfVal::None => UtfVal::None,
                },
                0x50 => read_utf_val(buf, &mut rpos, *ctype, base, strings_off),
                _ => UtfVal::None,
            };
            map.insert(name.clone(), val);
        }
        rows.push(map);
    }
    Ok(rows)
}

#[derive(Clone)]
pub(super) struct CpkEntry {
    pub(super) file_offset: u64,
    pub(super) file_size: usize,
}

pub(super) fn read_cpk_toc<F>(mut read_fn: F) -> Result<HashMap<String, CpkEntry>, String>
where
    F: FnMut(u64, usize) -> Result<Vec<u8>, String>,
{
    let hdr = read_fn(0, 16)?;
    if &hdr[0..4] != b"CPK " {
        return Err("bad CPK magic".into());
    }
    let utf_sz = r_u32_le(&hdr, 8) as usize;
    let cpk_rows = parse_utf(&read_fn(16, utf_sz)?)?;
    let h = cpk_rows.first().ok_or("empty CPK header")?;
    let toc_off = h.get("TocOffset").and_then(UtfVal::as_u64).ok_or("CPK missing TocOffset")?;
    let content_off = h.get("ContentOffset").and_then(UtfVal::as_u64).unwrap_or(toc_off);
    let base = toc_off.min(content_off);

    let th = read_fn(toc_off, 16)?;
    if &th[0..4] != b"TOC " {
        return Err("bad TOC magic".into());
    }
    let t_sz = r_u32_le(&th, 8) as usize;
    let toc_rows = parse_utf(&read_fn(toc_off + 16, t_sz)?)?;
    let mut entries = HashMap::with_capacity(toc_rows.len());
    for r in toc_rows {
        let dir = r.get("DirName").map_or("", UtfVal::as_str);
        let fname = r.get("FileName").map_or("", UtfVal::as_str);
        let foff = r.get("FileOffset").and_then(UtfVal::as_u64).unwrap_or(0);
        let fsz = r.get("FileSize").and_then(UtfVal::as_u64).unwrap_or(0) as usize;
        let path = if dir.is_empty() { fname.to_string() } else { format!("{}/{}", dir, fname) };
        entries.insert(path.to_ascii_lowercase(), CpkEntry { file_offset: base + foff, file_size: fsz });
    }
    Ok(entries)
}

pub(super) fn crilayla_decompress(src: &[u8]) -> Result<Vec<u8>, String> {
    if src.len() < 16 || &src[0..8] != b"CRILAYLA" {
        return Ok(src.to_vec());
    }
    let uncomp_sz = r_u32_le(src, 8) as usize;
    let hdr_off = r_u32_le(src, 12) as usize;
    if 16 + hdr_off + 0x100 > src.len() {
        return Err("CRILAYLA truncated".into());
    }
    let total = uncomp_sz + 0x100;
    let mut out = vec![0u8; total];
    out[..0x100].copy_from_slice(&src[16 + hdr_off..16 + hdr_off + 0x100]);

    let mut in_pos: isize = (16 + hdr_off) as isize - 1;
    let mut bit_pool: u32 = 0;
    let mut bits_left: i32 = 0;
    let mut get_bits = |mut n: i32| -> u32 {
        let mut val = 0u32;
        while n > 0 {
            if bits_left == 0 {
                bit_pool = if in_pos >= 0 { src[in_pos as usize] as u32 } else { 0 };
                in_pos -= 1;
                bits_left = 8;
            }
            let take = n.min(bits_left);
            val = (val << take) | ((bit_pool >> (bits_left - take)) & ((1u32 << take) - 1));
            bits_left -= take;
            n -= take;
        }
        val
    };

    const VLE: [i32; 4] = [2, 3, 5, 8];
    let mut out_pos = 0usize;
    while out_pos < uncomp_sz {
        if get_bits(1) != 0 {
            let back = get_bits(13) as usize + 3;
            let mut len = 3usize;
            let mut more = true;
            for &bits in &VLE {
                let v = get_bits(bits) as usize;
                len += v;
                if v != (1usize << bits) - 1 {
                    more = false;
                    break;
                }
            }
            while more {
                let v = get_bits(8) as usize;
                len += v;
                if v != 255 {
                    break;
                }
            }
            for _ in 0..len {
                if out_pos >= uncomp_sz {
                    break;
                }
                let dst = total - 1 - out_pos;
                out[dst] = out[dst + back];
                out_pos += 1;
            }
        } else {
            out[total - 1 - out_pos] = get_bits(8) as u8;
            out_pos += 1;
        }
    }
    Ok(out)
}

// --------------------------------------------------------------------------- PlatinumGames DAT / WTA / BNTX / GX2

fn parse_dat(buf: &[u8], be: bool) -> HashMap<String, (usize, usize)> {
    let mut out = HashMap::new();
    if buf.len() < 28 || &buf[0..4] != b"DAT\0" {
        return out;
    }
    let ru32 = |o: usize| if be { r_u32_be(buf, o) } else { r_u32_le(buf, o) } as usize;
    let n = ru32(4);
    let off_tbl = ru32(8);
    let name_tbl = ru32(16);
    let size_tbl = ru32(20);
    if n == 0 || n > 4096 || off_tbl + n * 4 > buf.len() || size_tbl + n * 4 > buf.len() || name_tbl + 4 > buf.len() {
        return out;
    }
    let name_stride = ru32(name_tbl);
    if name_stride == 0 || name_tbl + 4 + n * name_stride > buf.len() {
        return out;
    }
    for i in 0..n {
        let ns = name_tbl + 4 + i * name_stride;
        let ne = buf[ns..ns + name_stride].iter().position(|&c| c == 0).unwrap_or(name_stride);
        let name = String::from_utf8_lossy(&buf[ns..ns + ne]).to_ascii_lowercase();
        let o = ru32(off_tbl + i * 4);
        let s = ru32(size_tbl + i * 4);
        if o + s <= buf.len() {
            out.insert(name, (o, s));
        }
    }
    out
}

struct WtaInfo {
    count: usize,
    offs: Vec<usize>,
    sizes: Vec<usize>,
    ids: Vec<u32>,
    info_tbl: usize,
}

fn parse_wta(wta: &[u8], be: bool) -> Option<WtaInfo> {
    if wta.len() < 32 {
        return None;
    }
    let ru32 = |o: usize| if be { r_u32_be(wta, o) } else { r_u32_le(wta, o) };
    let count = ru32(8) as usize;
    let off_tbl = ru32(12) as usize;
    let sz_tbl = ru32(16) as usize;
    let idx_tbl = ru32(24) as usize;
    let info_tbl = ru32(28) as usize;
    if count == 0 || count > 4096 || off_tbl + count * 4 > wta.len() || sz_tbl + count * 4 > wta.len() || idx_tbl + count * 4 > wta.len() {
        return None;
    }
    let offs = (0..count).map(|i| ru32(off_tbl + i * 4) as usize).collect();
    let sizes = (0..count).map(|i| ru32(sz_tbl + i * 4) as usize).collect();
    let ids = (0..count).map(|i| ru32(idx_tbl + i * 4)).collect();
    Some(WtaInfo { count, offs, sizes, ids, info_tbl })
}

// --------------------------------------------------------------------------- Tegra data_size + tex_pack_hash (mirrors runtime/tex_decode.c & tex_pack.c)

pub(super) fn tex_pack_hash(p: &[u8]) -> u64 {
    let mut h = 0x9E37_79B9_7F4A_7C15u64 ^ (p.len() as u64);
    for chunk in p.chunks_exact(8) {
        let w = u64::from_le_bytes(chunk.try_into().unwrap());
        h = (h ^ w).wrapping_mul(0x0000_0100_0000_01B3u64);
        h ^= h >> 29;
    }
    h
}

fn tex_rule_mip_bh_log2(hrows: usize, mut bh0: usize) -> usize {
    while bh0 > 0 && hrows <= (8usize << bh0) / 2 {
        bh0 -= 1;
    }
    bh0
}

pub(super) fn tegra_2d_data_size(w: usize, h: usize, levels: usize, bw: usize, bh: usize, bpb: usize, bh_log2: usize) -> usize {
    let mut off = 0usize;
    for l in 0..levels {
        let mw = (w >> l).max(1);
        let mh = (h >> l).max(1);
        let wb = (mw + bw - 1) / bw;
        let hb = (mh + bh - 1) / bh;
        let lbh = if levels == 1 { bh_log2 } else { tex_rule_mip_bh_log2(hb, bh_log2) };
        let pitch = (wb * bpb + 63) / 64 * 64;
        let rows_blk = 8usize << lbh;
        let rows = (hb + rows_blk - 1) / rows_blk * rows_blk;
        off += pitch * rows;
    }
    off
}

pub(super) fn bntx_astc_info(bntx_fmt: u32) -> Option<(u32, usize, usize)> {
    // Returns (nvn_unorm_format, block_w, block_h) for ASTC formats
    match bntx_fmt >> 8 {
        0x2D => Some((0x79, 4, 4)),
        0x2E => Some((0x7A, 5, 4)),
        0x2F => Some((0x7B, 5, 5)),
        0x30 => Some((0x7C, 6, 5)),
        0x31 => Some((0x7D, 6, 6)),
        0x32 => Some((0x7E, 8, 5)),
        0x33 => Some((0x7F, 8, 6)),
        0x34 => Some((0x80, 8, 8)),
        0x35 => Some((0x81, 10, 5)),
        0x36 => Some((0x82, 10, 6)),
        0x37 => Some((0x83, 10, 8)),
        0x38 => Some((0x84, 10, 10)),
        0x39 => Some((0x85, 12, 10)),
        0x3A => Some((0x86, 12, 12)),
        _ => None,
    }
}

// --------------------------------------------------------------------------- Wii U GX2 AddrLib deswizzling

#[inline]
fn micro_tile_index(x: usize, y: usize, bpp: usize) -> usize {
    let (b0, b1, b2, b3, b4, b5) = match bpp {
        32 => (x & 1, (x >> 1) & 1, y & 1, (x >> 2) & 1, (y >> 1) & 1, (y >> 2) & 1),
        64 => (x & 1, y & 1, (x >> 1) & 1, (x >> 2) & 1, (y >> 1) & 1, (y >> 2) & 1),
        128 => (y & 1, x & 1, (x >> 1) & 1, (x >> 2) & 1, (y >> 1) & 1, (y >> 2) & 1),
        _ => (0, 0, 0, 0, 0, 0),
    };
    (b5 << 5) | (b4 << 4) | (b3 << 3) | (b2 << 2) | (b1 << 1) | b0
}

fn deswizzle_gx2_2d(data: &[u8], w_elems: usize, h_elems: usize, bpp: usize, tile_mode: u32, swizzle_reg: u32, pitch_elems: usize) -> Result<Vec<u8>, String> {
    let elem_bytes = bpp / 8;
    let mut out = vec![0u8; w_elems * h_elems * elem_bytes];

    if tile_mode == 1 {
        for y in 0..h_elems {
            let src = y * pitch_elems * elem_bytes;
            let dst = y * w_elems * elem_bytes;
            let len = w_elems * elem_bytes;
            if src + len > data.len() {
                return Err("GX2 linear slice out of bounds".into());
            }
            out[dst..dst + len].copy_from_slice(&data[src..src + len]);
        }
        return Ok(out);
    }

    if tile_mode == 2 || tile_mode == 3 {
        let micro_tile_bytes = (64 * bpp) / 8;
        let tiles_per_row = (pitch_elems / 8).max(1);
        for y in 0..h_elems {
            for x in 0..w_elems {
                let px_idx = micro_tile_index(x, y, bpp);
                let tile_idx = (y / 8) * tiles_per_row + (x / 8);
                let src = tile_idx * micro_tile_bytes + (px_idx * bpp) / 8;
                let dst = (y * w_elems + x) * elem_bytes;
                if src + elem_bytes > data.len() {
                    return Err("GX2 1D tiled slice out of bounds".into());
                }
                out[dst..dst + elem_bytes].copy_from_slice(&data[src..src + elem_bytes]);
            }
        }
        return Ok(out);
    }

    // tileMode == 4: 2D_TILED_THIN1 (Wii U: 2 pipes, 4 banks, 256B pipe interleave, 32x16 macro tile)
    let pipe_swizzle = ((swizzle_reg >> 8) & 1) as usize;
    let bank_swizzle = ((swizzle_reg >> 9) & 3) as usize;
    let macro_tile_w = 32usize;
    let macro_tile_h = 16usize;
    let macro_tile_bytes = (macro_tile_w * macro_tile_h * bpp) / 8;
    let macro_tiles_per_row = (pitch_elems / macro_tile_w).max(1);

    for y in 0..h_elems {
        let macro_y = y / macro_tile_h;
        for x in 0..w_elems {
            let px_idx = micro_tile_index(x, y, bpp);
            let elem_off = (px_idx * bpp) / 8;
            let pipe = (((y >> 3) ^ (x >> 3)) & 1) ^ pipe_swizzle;
            let bank = ((((y >> 5) ^ (x >> 3)) & 1) | ((((y >> 4) ^ (x >> 4)) & 1) << 1)) ^ bank_swizzle;
            let macro_x = x / macro_tile_w;
            let macro_idx = macro_y * macro_tiles_per_row + macro_x;
            let macro_off = macro_idx * macro_tile_bytes;
            let total_no_pb = elem_off + (macro_off >> 3);
            let low = total_no_pb & 0xFF;
            let high = total_no_pb >> 8;
            let src = low | (pipe << 8) | (bank << 9) | (high << 11);
            let dst = (y * w_elems + x) * elem_bytes;
            if src + elem_bytes > data.len() {
                return Err(format!("GX2 2D tiled slice out of bounds: src={} len={}", src, data.len()));
            }
            out[dst..dst + elem_bytes].copy_from_slice(&data[src..src + elem_bytes]);
        }
    }
    Ok(out)
}

#[inline]
fn next_pow2(x: usize) -> usize {
    if x <= 1 { 1 } else { x.next_power_of_two() }
}

fn gx2_mip_params(w_px: usize, h_px: usize, is_bc: bool, base_tm: u32, base_pitch: usize, mip: usize) -> (usize, usize, u32, usize) {
    let mw = (w_px >> mip).max(1);
    let mh = (h_px >> mip).max(1);
    let we = if is_bc { (mw + 3) / 4 } else { mw };
    let he = if is_bc { (mh + 3) / 4 } else { mh };
    if mip == 0 {
        return (we, he, base_tm, base_pitch);
    }
    let pw = next_pow2(we);
    let ph = next_pow2(he);
    let mut tm = base_tm;
    if tm == 4 && (pw < 32 || ph < 16) {
        tm = 2;
    }
    let pitch = match tm {
        4 => ((pw + 31) & !31).max(32),
        2 => ((pw + 7) & !7).max(8),
        _ => pw.max(1),
    };
    (we, he, tm, pitch)
}

// --------------------------------------------------------------------------- Texture pack entry & builder

#[derive(Clone)]
pub(super) struct PackedTex {
    pub(super) hash: u64,
    pub(super) data_size: u64,
    pub(super) format: u32,
    pub(super) width: u32,
    pub(super) height: u32,
    pub(super) levels: u16,
    pub(super) layers: u16,
    pub(super) out_fmt: u16,
    pub(super) raw_len: u32,
    pub(super) stored: Vec<u8>,
}

fn align_up(v: usize, a: usize) -> usize {
    (v + a - 1) & !(a - 1)
}

fn process_dat_pair(sw_raw: &[u8], wu_raw: &[u8]) -> Result<Vec<PackedTex>, String> {
    let sbuf = crilayla_decompress(sw_raw)?;
    let sdat = parse_dat(&sbuf, false);
    let wtas: Vec<String> = sdat
        .keys()
        .filter(|n| n.ends_with(".wta") && sdat.contains_key(&format!("{}.wtp", &n[..n.len() - 4])))
        .cloned()
        .collect();
    if wtas.is_empty() {
        return Ok(Vec::new());
    }
    let wbuf = crilayla_decompress(wu_raw)?;
    let wdat = parse_dat(&wbuf, true);

    let mut out = Vec::new();
    for wn in wtas {
        let wtp_n = format!("{}.wtp", &wn[..wn.len() - 4]);
        let (&(so0, ss0), &(swpo, swps)) = match (sdat.get(&wn), sdat.get(&wtp_n)) {
            (Some(a), Some(b)) => (a, b),
            _ => continue,
        };
        let (&(wo0, ws0), &(wwpo, wwps)) = match (wdat.get(&wn), wdat.get(&wtp_n)) {
            (Some(a), Some(b)) => (a, b),
            _ => continue,
        };
        let sw_wta = &sbuf[so0..so0 + ss0];
        let sw_wtp = &sbuf[swpo..swpo + swps];
        let wu_wta = &wbuf[wo0..wo0 + ws0];
        let wu_wtp = &wbuf[wwpo..wwpo + wwps];

        let (sw_w, wu_w) = match (parse_wta(sw_wta, false), parse_wta(wu_wta, true)) {
            (Some(a), Some(b)) => (a, b),
            _ => continue,
        };
        if wu_w.info_tbl + wu_w.count * 0xC0 > wu_wta.len() {
            continue;
        }

        // Compute Wii U 0x2000-aligned mip tail bases only when any texture actually has mipmaps.
        let has_any_mips = (0..wu_w.count).any(|j| r_u32_be(wu_wta, wu_w.info_tbl + j * 0xC0 + 0x28) > 0);
        let mut mip_bases = vec![0usize; wu_w.count];
        if has_any_mips {
            let last = wu_w.count - 1;
            let g_last = wu_w.info_tbl + last * 0xC0;
            let last_img_sz = r_u32_be(wu_wta, g_last + 0x20) as usize;
            let last_mip_sz = r_u32_be(wu_wta, g_last + 0x28) as usize;
            let last_span = if last_mip_sz == 0 { wu_w.sizes[last] } else { last_img_sz };
            let mut cur = align_up(wu_w.offs[last] + last_span, 0x2000);
            for j in 0..wu_w.count {
                let msz = r_u32_be(wu_wta, wu_w.info_tbl + j * 0xC0 + 0x28) as usize;
                if msz > 0 {
                    cur = align_up(cur, 0x2000);
                    mip_bases[j] = cur;
                    cur += msz;
                }
            }
            if cur > wu_wtp.len() {
                continue;
            }
        }

        let mut wu_by_id = HashMap::with_capacity(wu_w.count);
        for j in 0..wu_w.count {
            wu_by_id.insert(wu_w.ids[j], j);
        }

        for i in 0..sw_w.count {
            let j = match wu_by_id.get(&sw_w.ids[i]) {
                Some(&j) => j,
                None => continue,
            };
            if sw_w.offs[i] + sw_w.sizes[i] > sw_wtp.len() {
                continue;
            }
            let bntx = &sw_wtp[sw_w.offs[i]..sw_w.offs[i] + sw_w.sizes[i]];
            if bntx.len() < 0x40 || &bntx[0..4] != b"BNTX" {
                continue;
            }
            let info_ptrs_off = r_u64_le(bntx, 0x28) as usize;
            if info_ptrs_off + 8 > bntx.len() {
                continue;
            }
            let brti_off = r_u64_le(bntx, info_ptrs_off) as usize;
            if brti_off + 0x78 > bntx.len() || &bntx[brti_off..brti_off + 4] != b"BRTI" {
                continue;
            }
            let s_dim = bntx[brti_off + 0x11];
            let s_mips = r_u16_le(bntx, brti_off + 0x16) as usize;
            let s_fmt = r_u32_le(bntx, brti_off + 0x1C);
            let sw_w_px = r_u32_le(bntx, brti_off + 0x24) as usize;
            let sw_h_px = r_u32_le(bntx, brti_off + 0x28) as usize;
            let sw_d_px = r_u32_le(bntx, brti_off + 0x2C) as usize;
            let s_arr = r_u32_le(bntx, brti_off + 0x30) as usize;
            let bh_log2 = r_u32_le(bntx, brti_off + 0x34) as usize;
            let mip_ptrs_off = r_u64_le(bntx, brti_off + 0x70) as usize;
            if s_dim != 2 || sw_d_px != 1 || s_arr != 1 || s_mips == 0 || mip_ptrs_off + 8 > bntx.len() {
                continue;
            }
            let (nvn_fmt, bw, bh) = match bntx_astc_info(s_fmt) {
                Some(v) => v,
                None => continue,
            };
            let mip0_off = r_u64_le(bntx, mip_ptrs_off) as usize;
            let data_size = tegra_2d_data_size(sw_w_px, sw_h_px, s_mips, bw, bh, 16, bh_log2);
            if mip0_off + data_size > bntx.len() {
                continue;
            }
            let hash = tex_pack_hash(&bntx[mip0_off..mip0_off + data_size]);

            let g = wu_w.info_tbl + j * 0xC0;
            let g_dim = r_u32_be(wu_wta, g);
            let wu_w_px = r_u32_be(wu_wta, g + 4) as usize;
            let wu_h_px = r_u32_be(wu_wta, g + 8) as usize;
            let wu_d_px = r_u32_be(wu_wta, g + 12) as usize;
            let wu_mips = r_u32_be(wu_wta, g + 16) as usize;
            let g_fmt = r_u32_be(wu_wta, g + 20);
            let g_img_sz = r_u32_be(wu_wta, g + 32) as usize;
            let g_mip_sz = r_u32_be(wu_wta, g + 40) as usize;
            let g_tm = r_u32_be(wu_wta, g + 48);
            let g_swiz = r_u32_be(wu_wta, g + 52);
            let g_pitch = r_u32_be(wu_wta, g + 60) as usize;
            if g_dim != 1 || wu_d_px != 1 || wu_w_px != sw_w_px || wu_h_px != sw_h_px {
                continue;
            }
            // Allow at most 1 missing tail mip (1x1 repeated from 2x2 single 4x4 block).
            if wu_mips == 0 || wu_mips + 1 < s_mips {
                continue;
            }
            let (out_fmt, bpp, is_bc): (u16, usize, bool) = match g_fmt {
                0x0031 | 0x0431 => (0x42, 64, true),   // BC1
                0x0033 | 0x0433 => (0x44, 128, true),  // BC3
                0x001A | 0x041A => (0x25, 32, false),  // RGBA8
                _ => continue,
            };
            if g_tm != 1 && g_tm != 2 && g_tm != 4 {
                continue;
            }

            let mut mip_offs = [0usize; 13];
            for k in 0..13 {
                mip_offs[k] = r_u32_be(wu_wta, g + 0x40 + k * 4) as usize;
            }

            let mut raw_mips = Vec::new();
            let mut last_blk = Vec::new();
            let mut ok = true;
            for m in 0..s_mips {
                if m < wu_mips {
                    let (we, he, tm, pitch) = gx2_mip_params(wu_w_px, wu_h_px, is_bc, g_tm, g_pitch, m);
                    let wsrc = if m == 0 {
                        if wu_w.offs[j] + g_img_sz > wu_wtp.len() {
                            ok = false;
                            break;
                        }
                        &wu_wtp[wu_w.offs[j]..wu_w.offs[j] + g_img_sz]
                    } else {
                        let mo = if m == 1 { 0 } else { mip_offs[m - 1] };
                        if mip_bases[j] == 0 || mip_bases[j] + mo >= mip_bases[j] + g_mip_sz || mip_bases[j] + g_mip_sz > wu_wtp.len() {
                            ok = false;
                            break;
                        }
                        &wu_wtp[mip_bases[j] + mo..mip_bases[j] + g_mip_sz]
                    };
                    match deswizzle_gx2_2d(wsrc, we, he, bpp, tm, g_swiz, pitch) {
                        Ok(lin) => {
                            if m == wu_mips - 1 {
                                last_blk = lin.clone();
                            }
                            raw_mips.extend_from_slice(&lin);
                        }
                        Err(_) => {
                            ok = false;
                            break;
                        }
                    }
                } else if !last_blk.is_empty() && last_blk.len() == bpp / 8 {
                    raw_mips.extend_from_slice(&last_blk);
                } else {
                    ok = false;
                    break;
                }
            }
            if !ok {
                continue;
            }
            let raw_len = raw_mips.len() as u32;
            let comp = lz4_flex::block::compress(&raw_mips);
            let stored = if comp.len() < raw_mips.len() { comp } else { raw_mips };
            out.push(PackedTex {
                hash,
                data_size: data_size as u64,
                format: nvn_fmt,
                width: sw_w_px as u32,
                height: sw_h_px as u32,
                levels: s_mips as u16,
                layers: 1,
                out_fmt,
                raw_len,
                stored,
            });
        }
    }
    Ok(out)
}

/// Writes a texture pack (index.mrx, <prefix>N.mrx shards, `complete`) in the format of runtime/tex_pack.c / tex_pack.h.
pub(super) struct PackWriter {
    out_dir: PathBuf,
    prefix: &'static str,
    seen: HashSet<(u64, u64, u32, u32, u32, u16, u16)>,
    shard_names: Vec<String>,
    shard_file: Option<File>,
    shard_off: u64,
    pub(super) entries: Vec<(u64, u64, u64, u32, u32, u32, u32, u32, u16, u16, u16, u16)>,
    pub(super) total_raw: u64,
    pub(super) total_stored: u64,
}

impl PackWriter {
    const SHARD_LIMIT: u64 = 512 * 1024 * 1024;

    /// Removes the `complete` marker: the pack counts only once finish() has written it again.
    pub(super) fn new(out_dir: &Path, prefix: &'static str) -> Result<Self, String> {
        fs::create_dir_all(out_dir).map_err(|e| format!("{}: {}", out_dir.display(), e))?;
        let _ = fs::remove_file(out_dir.join("complete"));
        Ok(PackWriter {
            out_dir: out_dir.to_path_buf(),
            prefix,
            seen: HashSet::new(),
            shard_names: Vec::new(),
            shard_file: None,
            shard_off: 0,
            entries: Vec::new(),
            total_raw: 0,
            total_stored: 0,
        })
    }

    fn key(t: &PackedTex) -> (u64, u64, u32, u32, u32, u16, u16) {
        (t.hash, t.data_size, t.format, t.width, t.height, t.levels, t.layers)
    }

    pub(super) fn has(&self, t: &PackedTex) -> bool {
        self.seen.contains(&Self::key(t))
    }

    /// false: the pack already holds a texture with this key.
    pub(super) fn add(&mut self, t: PackedTex) -> Result<bool, String> {
        if !self.seen.insert(Self::key(&t)) {
            return Ok(false);
        }
        if self.shard_file.is_none() || (self.shard_off > 0 && self.shard_off + t.stored.len() as u64 > Self::SHARD_LIMIT) {
            let name = format!("{}{}.mrx", self.prefix, self.shard_names.len());
            self.shard_file = Some(File::create(self.out_dir.join(&name)).map_err(|e| format!("{}: {}", name, e))?);
            self.shard_names.push(name);
            self.shard_off = 0;
        }
        self.shard_file.as_mut().unwrap().write_all(&t.stored).map_err(|e| format!("shard write: {}", e))?;
        self.entries.push((
            t.hash,
            t.data_size,
            self.shard_off,
            t.stored.len() as u32,
            t.raw_len,
            t.format,
            t.width,
            t.height,
            t.levels,
            t.layers,
            (self.shard_names.len() - 1) as u16,
            t.out_fmt,
        ));
        self.shard_off += t.stored.len() as u64;
        self.total_raw += t.raw_len as u64;
        self.total_stored += t.stored.len() as u64;
        Ok(true)
    }

    /// Writes the sorted index and the marker: (textures, raw bytes, stored bytes, shards).
    pub(super) fn finish(mut self) -> Result<(usize, u64, u64, usize), String> {
        self.shard_file = None;
        let (mut entries, shard_names, out_dir) = (std::mem::take(&mut self.entries), &self.shard_names, &self.out_dir);
        // Write sorted index.mrx (format documented in runtime/tex_pack.c / tex_pack.h)
        entries.sort_by_key(|e| e.0);
        let mut idx = File::create(out_dir.join("index.mrx")).map_err(|e| format!("index.mrx: {}", e))?;
        idx.write_all(b"MRXI").map_err(|e| e.to_string())?;
        idx.write_all(&1u32.to_le_bytes()).map_err(|e| e.to_string())?;
        idx.write_all(&(shard_names.len() as u32).to_le_bytes()).map_err(|e| e.to_string())?;
        idx.write_all(&(entries.len() as u32).to_le_bytes()).map_err(|e| e.to_string())?;
        for name in shard_names.iter() {
            let mut slot = [0u8; 32];
            let nb = name.as_bytes();
            slot[..nb.len().min(31)].copy_from_slice(&nb[..nb.len().min(31)]);
            idx.write_all(&slot).map_err(|e| e.to_string())?;
        }
        for e in &entries {
            idx.write_all(&e.0.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.1.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.2.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.3.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.4.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.5.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.6.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.7.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.8.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.9.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.10.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&e.11.to_le_bytes()).map_err(|e| e.to_string())?;
            idx.write_all(&0u32.to_le_bytes()).map_err(|e| e.to_string())?;
        }
        drop(idx);

        fs::write(out_dir.join("complete"), format!("{}\n", entries.len())).map_err(|e| format!("complete: {}", e))?;
        Ok((entries.len(), self.total_raw, self.total_stored, shard_names.len()))
    }
}

// --------------------------------------------------------------------------- CLI entry point

pub fn main(args: &[String], repo: &Path) -> Result<(), String> {
    let mut dump: Option<PathBuf> = None;
    let mut keys: Option<PathBuf> = None;
    let mut romfs: Option<PathBuf> = None;
    let mut out_dir: Option<PathBuf> = None;

    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--keys" => {
                i += 1;
                keys = Some(PathBuf::from(args.get(i).ok_or("--keys needs a path")?));
            }
            "--romfs" => {
                i += 1;
                romfs = Some(PathBuf::from(args.get(i).ok_or("--romfs needs a path")?));
            }
            "--out" => {
                i += 1;
                out_dir = Some(PathBuf::from(args.get(i).ok_or("--out needs a path")?));
            }
            "--repo" => {
                i += 1; // handled by caller
            }
            a if a.starts_with("--") => return Err(format!("unknown flag: {}", a)),
            a => {
                if dump.is_none() {
                    dump = Some(PathBuf::from(a));
                } else {
                    return Err(format!("unexpected argument: {}", a));
                }
            }
        }
        i += 1;
    }

    let dump = dump.ok_or("usage: mrbuild wiiu-textures <wiiu .wux/.wud or folder> [--keys keys.txt] [--romfs dir] [--out dir]")?;
    let romfs = romfs.unwrap_or_else(|| {
        let t = repo.join("targets/romfs");
        if t.join("data000.cpk").is_file() { t } else { repo.join("dump/romfs") }
    });
    if !romfs.join("data000.cpk").is_file() {
        return Err(format!("{}: Switch RomFS data000.cpk not found (run setup first or pass --romfs)", romfs.display()));
    }
    let out_dir = out_dir.unwrap_or_else(|| repo.join("build/cache/wiiu"));
    let t0 = Instant::now();

    println!("[wiiu-textures] opening Wii U dump: {}", dump.display());
    let wiiu = WiiUSource::open(&dump, keys.as_deref(), repo)?;

    // Index Switch CPKs
    let mut sw_cpk_paths: Vec<PathBuf> = Vec::new();
    for entry in fs::read_dir(&romfs).map_err(|e| format!("{}: {}", romfs.display(), e))?.flatten() {
        let p = entry.path();
        if p.extension().and_then(|s| s.to_str()) == Some("cpk") {
            sw_cpk_paths.push(p);
        }
    }
    sw_cpk_paths.sort();

    let mut sw_index: HashMap<String, (usize, CpkEntry)> = HashMap::new();
    for (ci, p) in sw_cpk_paths.iter().enumerate() {
        let mut f = File::open(p).map_err(|e| format!("{}: {}", p.display(), e))?;
        let toc = read_cpk_toc(|off, sz| {
            f.seek(SeekFrom::Start(off)).map_err(|e| format!("seek: {}", e))?;
            let mut b = vec![0u8; sz];
            f.read_exact(&mut b).map_err(|e| format!("read: {}", e))?;
            Ok(b)
        })?;
        for (k, e) in toc {
            sw_index.insert(k, (ci, e));
        }
    }

    // Index Wii U CPKs
    let wu_cpk_names = wiiu.cpk_names();
    let mut wu_index: HashMap<String, (usize, CpkEntry)> = HashMap::new();
    for (ci, name) in wu_cpk_names.iter().enumerate() {
        let toc = read_cpk_toc(|off, sz| wiiu.read_cpk_range(name, off, sz))?;
        for (k, e) in toc {
            wu_index.insert(k, (ci, e));
        }
    }

    let mut common: Vec<String> = sw_index
        .keys()
        .filter(|k| k.ends_with(".dat") && wu_index.contains_key(*k))
        .cloned()
        .collect();
    common.sort();
    println!(
        "[wiiu-textures] matched {} shared .dat archives across {} Switch and {} Wii U CPKs",
        common.len(),
        sw_cpk_paths.len(),
        wu_cpk_names.len()
    );

    let mut pack = PackWriter::new(&out_dir, "wiiu")?;
    const BATCH: usize = 64;
    let mut bc1_cnt = 0usize;
    let mut bc3_cnt = 0usize;

    let mut sw_files: Vec<File> = sw_cpk_paths
        .iter()
        .map(|p| File::open(p).map_err(|e| format!("{}: {}", p.display(), e)))
        .collect::<Result<_, _>>()?;

    let done_cnt = AtomicUsize::new(0);
    let total_dats = common.len();

    for batch in common.chunks(BATCH) {
        let mut raw_pairs: Vec<(Vec<u8>, Vec<u8>)> = Vec::with_capacity(batch.len());
        for key in batch {
            let &(sci, ref se) = &sw_index[key];
            let &(wci, ref we) = &wu_index[key];
            let mut sb = vec![0u8; se.file_size];
            sw_files[sci].seek(SeekFrom::Start(se.file_offset)).map_err(|e| format!("Switch seek: {}", e))?;
            sw_files[sci].read_exact(&mut sb).map_err(|e| format!("Switch read: {}", e))?;
            let wb = wiiu.read_cpk_range(&wu_cpk_names[wci], we.file_offset, we.file_size)?;
            raw_pairs.push((sb, wb));
        }

        let results: Vec<Vec<PackedTex>> = raw_pairs
            .par_iter()
            .map(|(sb, wb)| process_dat_pair(sb, wb).unwrap_or_default())
            .collect();

        for texs in results {
            for t in texs {
                let out_fmt = t.out_fmt;
                if pack.add(t)? {
                    if out_fmt == 0x42 { bc1_cnt += 1; } else if out_fmt == 0x44 { bc3_cnt += 1; }
                }
            }
        }

        let done = done_cnt.fetch_add(batch.len(), Ordering::Relaxed) + batch.len();
        if done % 256 < BATCH || done == total_dats {
            println!(
                "[{}/{}] textures ({} unique, {:.1} MB written)",
                done,
                total_dats,
                pack.entries.len(),
                pack.total_stored as f64 / (1024.0 * 1024.0)
            );
        }
    }

    if pack.entries.is_empty() {
        return Err("no matching Wii U textures were converted (check that the dump is Bayonetta 2)".into());
    }
    let (n_entries, total_raw, total_stored, n_shards) = pack.finish()?;
    println!(
        "[wiiu-textures] done in {:.1}s: {} unique textures ({} BC1, {} BC3), {:.2} GiB raw -> {:.2} GiB in {} shards -> {}",
        t0.elapsed().as_secs_f64(),
        n_entries,
        bc1_cnt,
        bc3_cnt,
        total_raw as f64 / (1024.0 * 1024.0 * 1024.0),
        total_stored as f64 / (1024.0 * 1024.0 * 1024.0),
        n_shards,
        out_dir.display()
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_tex_pack_hash_matches_c() {
        // Known 16-byte buffer check against runtime/tex_pack.c formula
        let buf: [u8; 16] = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16];
        let mut h = 0x9E37_79B9_7F4A_7C15u64 ^ 16;
        let w0 = u64::from_le_bytes(buf[0..8].try_into().unwrap());
        h = (h ^ w0).wrapping_mul(0x0000_0100_0000_01B3);
        h ^= h >> 29;
        let w1 = u64::from_le_bytes(buf[8..16].try_into().unwrap());
        h = (h ^ w1).wrapping_mul(0x0000_0100_0000_01B3);
        h ^= h >> 29;
        assert_eq!(tex_pack_hash(&buf), h);
    }

    #[test]
    fn test_tegra_astc8x8_data_sizes() {
        // Verified against Switch pl0000.dat BNTX s_img_sz and runtime/tex_decode.c tex_layout:
        assert_eq!(tegra_2d_data_size(512, 512, 10, 8, 8, 16, 3), 90112);
        assert_eq!(tegra_2d_data_size(1024, 1024, 11, 8, 8, 16, 4), 352256);
        assert_eq!(tegra_2d_data_size(256, 256, 9, 8, 8, 16, 2), 24576);
        assert_eq!(tegra_2d_data_size(128, 128, 8, 8, 8, 16, 1), 8192);
        assert_eq!(tegra_2d_data_size(16, 16, 5, 8, 8, 16, 0), 2560);
    }

    #[test]
    fn test_gx2_2d_bijection() {
        // Every element in a 32x16 macro tile (64bpp BC1) must read a unique offset in 0..4096.
        let mut data = vec![0u8; 4096];
        for i in 0..512 {
            data[i * 8..i * 8 + 8].copy_from_slice(&(i as u64).to_le_bytes());
        }
        let out = deswizzle_gx2_2d(&data, 32, 16, 64, 4, 0x30000, 32).unwrap();
        let mut seen = HashSet::new();
        for c in out.chunks_exact(8) {
            seen.insert(u64::from_le_bytes(c.try_into().unwrap()));
        }
        assert_eq!(seen.len(), 512);
    }
}
