//! [moonriver] #55: `mrbuild textures`: the game's ASTC textures as BC7, converted once ahead of play.
//!
//! A GPU without ASTC makes the runtime decode every texture on the CPU and encode it as BC7 at its first draw, and the
//! game hands most of them over one frame before that draw: a frame of 100 ms and more where an area starts. This reads
//! every BNTX texture in the Switch RomFS (`targets/romfs/data*.cpk`), converts it with the runtime's own decoder and
//! encoder (runtime/tex_decode.c, so the blocks are the ones the game would make) and writes the pack the runtime looks
//! for in `build/cache/bc7` (runtime/tex_pack.c, `bc7_textures` in graphics.ini). No game data is stored in this repository.

use super::wiiu_textures::{bntx_astc_info, crilayla_decompress, r_u16_le, r_u32_le, r_u64_le, read_cpk_toc, tex_pack_hash, PackWriter, PackedTex};
use rayon::prelude::*;
use std::fs::{self, File};
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};
use std::time::Instant;

extern "C" {
    // tools/mrbuild/src/tex_shim.c
    fn tx_info(fmt: i32, w: i32, h: i32, mips: i32, layout: i32, levels: *mut i32, bc7_size: *mut i64) -> i64;
    fn tx_bc7(fmt: i32, w: i32, h: i32, mips: i32, layout: i32, src: *const u8, out: *mut u8) -> i32;
}

/// One ASTC texture found in a file: where its bytes are and how the runtime will ask for it.
struct Found {
    off: usize,
    data_size: usize,
    bc7_size: usize,
    fmt: u32,
    w: u32,
    h: u32,
    mips: u32,
    levels: u16,
    layout: u32,
    hash: u64,
}

impl Found {
    fn key(&self) -> PackedTex {
        PackedTex {
            hash: self.hash,
            data_size: self.data_size as u64,
            format: self.fmt,
            width: self.w,
            height: self.h,
            levels: self.levels,
            layers: 1,
            out_fmt: 0x4D,
            raw_len: self.bc7_size as u32,
            stored: Vec::new(),
        }
    }
}

/// Every plain 2D ASTC texture of the BNTX files in `buf`, wherever they sit (.wtp, .wtb, inside a .dat or alone).
fn find_textures(buf: &[u8]) -> Vec<Found> {
    let mut out = Vec::new();
    let mut at = 0;
    while let Some(p) = buf[at..].windows(8).position(|w| w == b"BNTX\0\0\0\0") {
        let base = at + p;
        at = base + 8;
        let bntx = &buf[base..];
        if bntx.len() < 0x40 || &bntx[0x20..0x24] != b"NX  " {
            continue;
        }
        let count = r_u32_le(bntx, 0x24) as usize;
        let ptrs = r_u64_le(bntx, 0x28) as usize;
        for i in 0..count.min(4096) {
            let Some(brti) = bntx.get(ptrs + i * 8..ptrs + i * 8 + 8).map(|b| r_u64_le(b, 0) as usize) else { break };
            let Some(hdr) = bntx.get(brti..brti + 0x78) else { continue };
            // shortcut: cube maps, arrays and 3D textures are left to the runtime's decode at their use, add them if they show in nvn_vk_upl
            if &hdr[0..4] != b"BRTI" || hdr[0x11] != 2 || r_u32_le(hdr, 0x2C) != 1 || r_u32_le(hdr, 0x30) != 1 {
                continue;
            }
            let (mips, w, h, layout) = (r_u16_le(hdr, 0x16) as u32, r_u32_le(hdr, 0x24), r_u32_le(hdr, 0x28), r_u32_le(hdr, 0x34));
            let Some((fmt, _, _)) = bntx_astc_info(r_u32_le(hdr, 0x1C)) else { continue };
            if w == 0 || h == 0 || w > 16384 || h > 16384 || mips == 0 || mips > 16 {
                continue;
            }
            let Some(off) = bntx.get(r_u64_le(hdr, 0x70) as usize..).filter(|b| b.len() >= 8).map(|b| r_u64_le(b, 0) as usize) else { continue };
            let (mut levels, mut bc7) = (0i32, 0i64);
            let data_size = unsafe { tx_info(fmt as i32, w as i32, h as i32, mips as i32, layout as i32, &mut levels, &mut bc7) };
            if data_size <= 0 || bc7 <= 0 || bc7 > u32::MAX as i64 {
                continue;
            }
            let Some(data) = bntx.get(off..off + data_size as usize) else { continue };
            out.push(Found {
                off: base + off,
                data_size: data_size as usize,
                bc7_size: bc7 as usize,
                fmt,
                w,
                h,
                mips,
                levels: levels as u16,
                layout,
                hash: tex_pack_hash(data),
            });
        }
    }
    out
}

fn convert(buf: &[u8], f: &Found) -> Option<PackedTex> {
    let mut raw = vec![0u8; f.bc7_size];
    let src = &buf[f.off..f.off + f.data_size];
    if unsafe { tx_bc7(f.fmt as i32, f.w as i32, f.h as i32, f.mips as i32, f.layout as i32, src.as_ptr(), raw.as_mut_ptr()) } != 0 {
        return None;
    }
    let comp = lz4_flex::block::compress(&raw);
    Some(PackedTex { stored: if comp.len() < raw.len() { comp } else { raw }, ..f.key() })
}

pub fn main(args: &[String], repo: &Path) -> Result<(), String> {
    let mut romfs: Option<PathBuf> = None;
    let mut out_dir: Option<PathBuf> = None;
    let mut i = 0;
    while i < args.len() {
        match args[i].as_str() {
            "--romfs" => {
                i += 1;
                romfs = Some(PathBuf::from(args.get(i).ok_or("--romfs needs a path")?));
            }
            "--out" => {
                i += 1;
                out_dir = Some(PathBuf::from(args.get(i).ok_or("--out needs a path")?));
            }
            "--repo" => i += 1, // handled by caller
            a => return Err(format!("unexpected argument: {} (usage: mrbuild textures [--romfs dir] [--out dir])", a)),
        }
        i += 1;
    }
    let romfs = romfs.unwrap_or_else(|| {
        let t = repo.join("targets/romfs");
        if t.join("data000.cpk").is_file() { t } else { repo.join("dump/romfs") }
    });
    if !romfs.join("data000.cpk").is_file() {
        return Err(format!("{}: Switch RomFS data000.cpk not found (run setup first or pass --romfs)", romfs.display()));
    }
    let out_dir = out_dir.unwrap_or_else(|| repo.join("build/cache/bc7"));
    let t0 = Instant::now();

    let mut cpks: Vec<PathBuf> = fs::read_dir(&romfs)
        .map_err(|e| format!("{}: {}", romfs.display(), e))?
        .flatten()
        .map(|e| e.path())
        .filter(|p| p.extension().and_then(|s| s.to_str()) == Some("cpk"))
        .collect();
    cpks.sort();
    let mut files: Vec<File> = Vec::new();
    let mut work: Vec<(usize, u64, usize)> = Vec::new(); // CPK, offset, size
    for (ci, p) in cpks.iter().enumerate() {
        let mut f = File::open(p).map_err(|e| format!("{}: {}", p.display(), e))?;
        let toc = read_cpk_toc(|off, sz| {
            f.seek(SeekFrom::Start(off)).map_err(|e| format!("seek: {}", e))?;
            let mut b = vec![0u8; sz];
            f.read_exact(&mut b).map_err(|e| format!("read: {}", e))?;
            Ok(b)
        })?;
        work.extend(toc.values().map(|e| (ci, e.file_offset, e.file_size)));
        files.push(f);
    }
    work.sort(); // disk order, and the same pack from the same dump
    println!("[textures] {} files in {} archives of {}", work.len(), cpks.len(), romfs.display());

    // shortcut: a stopped run starts over, keep the finished shards and skip their keys if the conversion gets slow enough to matter
    let mut pack = PackWriter::new(&out_dir, "bc7_")?;
    for name in fs::read_dir(&out_dir).map_err(|e| format!("{}: {}", out_dir.display(), e))?.flatten().map(|e| e.path()) {
        if name.extension().and_then(|s| s.to_str()) == Some("mrx") {
            fs::remove_file(&name).map_err(|e| format!("{}: {}", name.display(), e))?;
        }
    }

    // disk reads stay in order; unpacking, searching and converting use every core
    const BATCH: usize = 32;
    let mut done = 0;
    for batch in work.chunks(BATCH) {
        let mut raws = Vec::with_capacity(batch.len());
        for &(ci, off, size) in batch {
            let mut b = vec![0u8; size];
            files[ci].seek(SeekFrom::Start(off)).map_err(|e| format!("seek: {}", e))?;
            files[ci].read_exact(&mut b).map_err(|e| format!("read: {}", e))?;
            raws.push(b);
        }
        let found: Vec<(Vec<u8>, Vec<Found>)> = raws
            .into_par_iter()
            .map(|raw| {
                let buf = crilayla_decompress(&raw).unwrap_or_default();
                let f = find_textures(&buf);
                (buf, f)
            })
            .collect();
        // the same texture sits in many files: convert each key once
        let mut todo: Vec<(usize, &Found)> = Vec::new();
        let mut batch_keys = std::collections::HashSet::new();
        for (bi, (_, fs_)) in found.iter().enumerate() {
            for f in fs_ {
                if !pack.has(&f.key()) && batch_keys.insert((f.hash, f.data_size, f.fmt, f.w, f.h, f.levels)) {
                    todo.push((bi, f));
                }
            }
        }
        let made: Vec<Option<PackedTex>> = todo.par_iter().map(|&(bi, f)| convert(&found[bi].0, f)).collect();
        for t in made.into_iter().flatten() {
            pack.add(t)?;
        }
        done += batch.len();
        println!("[{}/{}] textures ({} unique, {:.1} MB written)", done, work.len(), pack.entries.len(), pack.total_stored as f64 / (1024.0 * 1024.0));
    }
    if pack.entries.is_empty() {
        return Err("no ASTC textures found (check that the RomFS is Bayonetta 2's)".into());
    }
    let (n, raw, stored, shards) = pack.finish()?;
    println!(
        "[textures] done in {:.1}s: {} textures, {:.2} GiB raw -> {:.2} GiB in {} shards -> {}",
        t0.elapsed().as_secs_f64(),
        n,
        raw as f64 / (1024.0 * 1024.0 * 1024.0),
        stored as f64 / (1024.0 * 1024.0 * 1024.0),
        shards,
        out_dir.display()
    );
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::game::wiiu_textures::tegra_2d_data_size;

    /// A BNTX with one 16x16 ASTC 8x8 texture of 5 levels around `data`.
    fn bntx(data: &[u8]) -> Vec<u8> {
        let mut b = vec![0u8; 0x200];
        b[0..4].copy_from_slice(b"BNTX");
        b[0x20..0x24].copy_from_slice(b"NX  ");
        b[0x24..0x28].copy_from_slice(&1u32.to_le_bytes());
        b[0x28..0x30].copy_from_slice(&0x40u64.to_le_bytes());
        b[0x40..0x48].copy_from_slice(&0x80u64.to_le_bytes());
        let h = 0x80;
        b[h..h + 4].copy_from_slice(b"BRTI");
        b[h + 0x11] = 2;
        b[h + 0x16..h + 0x18].copy_from_slice(&5u16.to_le_bytes());
        b[h + 0x1C..h + 0x20].copy_from_slice(&0x3401u32.to_le_bytes());
        for o in [0x24, 0x28] {
            b[h + o..h + o + 4].copy_from_slice(&16u32.to_le_bytes());
        }
        for o in [0x2C, 0x30] {
            b[h + o..h + o + 4].copy_from_slice(&1u32.to_le_bytes());
        }
        b[h + 0x70..h + 0x78].copy_from_slice(&0x100u64.to_le_bytes());
        b[0x100..0x108].copy_from_slice(&0x200u64.to_le_bytes());
        b.extend_from_slice(data);
        b
    }

    #[test]
    fn finds_and_converts_a_texture() {
        // the size the runtime hashes is the one the Wii U importer was checked with against the game's files
        let size = tegra_2d_data_size(16, 16, 5, 8, 8, 16, 0);
        let data: Vec<u8> = (0..size).map(|i| (i * 7) as u8).collect();
        let mut file = vec![0u8; 0x30]; // not at the start of the file, as in a .dat
        file.extend_from_slice(&bntx(&data));
        let found = find_textures(&file);
        assert_eq!(found.len(), 1);
        let f = &found[0];
        assert_eq!((f.off, f.data_size, f.fmt, f.levels), (0x230, size, 0x80, 5));
        assert_eq!(f.hash, tex_pack_hash(&data));
        // 16, 8, 4, 2, 1 texels: 16 + 4 + 1 + 1 + 1 blocks of 16 bytes
        assert_eq!(f.bc7_size, 23 * 16);
        let t = convert(&file, f).unwrap();
        assert_eq!((t.raw_len, t.out_fmt, t.layers), (23 * 16, 0x4D, 1));
        // a header cut short is skipped, not read past its end
        assert!(find_textures(&file[..0x30 + 0x90]).is_empty());
    }
}
