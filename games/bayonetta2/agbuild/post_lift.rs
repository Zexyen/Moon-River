//! Post-lift C patches for Bayonetta 2 v1.2 (update v131072):
//!   1. Cutscene deleted-character safety (Findings 146 & 150)
//!   2. Action prompt ring angle for printed-letter layouts (Finding 148)
//!   3. Frame rate above 60 fps up to 120 fps (Findings 107, 113, 114, 129, 134, 136, 139, 144)
//!   4. Wide screens 21:9 / 32:9 (Hor+ width, post-effect buffers, centered 2D projection)
//!   5. Menu confirm/cancel swap for hardcoded Yes/No dialogs (Muspelheim & Gates of Hell teleporters, Chapter 1 telephone)
//!
//! All runtime helper bodies live in games/bayonetta2/runtime/game_shim_eh.c (compiled once with
//! system headers into game_shim_eh.o); this module only inserts one-line calls into the lifted
//! c_*.c files and appends their prototypes to build/gen_eh/funcs.h, so the player's freestanding
//! compile of c_*.c needs no extra system headers.

use std::collections::{BTreeMap, HashMap, HashSet};
use std::fs;
use std::path::Path;

const FUNCS_H_PROTOS: &str = r#"
/* [bayonetta2 post_lift] runtime helpers in games/bayonetta2/runtime/game_shim_eh.c */
void recomps_evfix_deleted(Ctx *c, uint64_t entry);
void recomps_evfix_slot(Ctx *c, uint64_t slot);
void recomps_evfix_test(Ctx *c);
int recomps_evflt_owns(uint64_t ev7264, uint64_t mgr, uint64_t owner_off);
int recomps_evflt_active(void);
int recomps_evflt_other_cutscene(uint64_t ev);
int recomps_evflt_defer_start(uint64_t slot);
void recomps_prompt_ring(uint64_t at, uint32_t mask);
int recomps_uncap_on(void);
float recomps_uncap_min(void);
float recomps_clock_min(void);
float recomps_uncap_f(uint64_t a);
void recomps_uncap_limit(void);
void recomps_uncap_tick(Ctx *c, float step);
extern int recomps_fps_tick;
uint32_t recomps_fps_ci(Ctx *c, uint64_t key, uint64_t field, uint32_t wb, int k, int sign);
int recomps_fps_cf(Ctx *c, uint64_t key, uint64_t field, float w, int sign);
float recomps_fps_fs(Ctx *c, uint64_t key, uint64_t field);
float recomps_fps_lmul(Ctx *c, int slot, uint64_t key, uint64_t field, float a);
float recomps_fps_lsum(Ctx *c, int slot);
void recomps_fps_reload(Ctx *c, int C, int X);
float recomps_fps_smk(Ctx *c, float k, uint64_t key, uint64_t field);
int recomps_cine_fix_on(void);
void recomps_cine_shot_end(Ctx *c);
void recomps_cine_last_hold(Ctx *c);
int recomps_cine_end_early(Ctx *c);
int recomps_slowmo_fix(void);
void recomps_slowmo_timer(Ctx *c);
int recomps_slowmo_align(Ctx *c);
int recomps_movie_fix_on(void);
void recomps_movie_timeout_step(Ctx *c);
void recomps_cutscene_fps_set(Ctx *c);
void recomps_cutscene_fps_sync(void);
uint32_t recomps_cutscene_30_bit(void);
unsigned recomps_uw_width(void);
unsigned recomps_uw_height(void);
void recomps_vert_plus_fov(Ctx *c, int frustum);
void recomps_ach_tick(Ctx *c);
void recomps_ach_live_eval(Ctx *c);
void recomps_rebind_pad(Ctx *c);
void recomps_rebind_action(Ctx *c, int for_p1);
void recomps_rebind_guide_entry(Ctx *c);
void recomps_swap_jukebox(uint64_t jukebox);
void recomps_rebind_combo_id(Ctx *c);
void recomps_mouse_cam(Ctx *c, int site);
uint32_t recomps_sf_override(uint64_t player, uint32_t mode);
uint32_t recomps_sf_vis_mode(uint64_t player, uint64_t slot, uint32_t mode);
uint32_t recomps_sf_hand_handle(uint64_t player, uint32_t set2_handle);
void recomps_model_lod(uint64_t model);
void recomps_mash_hud(uint64_t hud);
void recomps_layout_clear(uint64_t elems, uint32_t count);
"#;

// 0x7100b9f7f8 (UI layout init) with the new element array in x8 and its count just loaded into x9.
const LAYOUT_COUNT: &str = "L_7100b9f868: {  uint64_t a = c->x[19] + 0ULL; c->x[9] = (uint64_t)(rd32(a));  }";

// (function, the +1 on the held count in x8, the pad's register, where the function goes when nothing repeats)
const PAD_REPEAT_SITES: [(&str, &str, u32, &str); 2] =
    [("7100d9eef4", "7100d9f614", 19, "7100d9f654"), ("7100d9f680", "7100d9f6ac", 0, "7100d9f6e4")];

fn pad_repeat_hook(lab: &str, base: u32, end: &str) -> String {
    format!(
        "if (!recomps_fps_ci(c, 0x{lab}ULL, c->x[{base}] + 492ULL, (uint32_t)c->x[8], 1, 1)) goto L_{end};\nL_{lab}: c->x[8] ="
    )
}

const FPS_TICKS_TXT: &str = include_str!("../lifter/fps_ticks.txt");
const FPS_SMOOTH_TXT: &str = include_str!("../lifter/fps_smooth.txt");

// ---- tiny zero-dependency matchers for the exact C statements the lifter emits ----

fn label_of(line: &str) -> Option<&str> {
    let rest = line.strip_prefix("L_")?;
    let colon = rest.find(':')?;
    let hex = &rest[..colon];
    if !hex.is_empty() && hex.bytes().all(|b| b.is_ascii_hexdigit()) {
        Some(hex)
    } else {
        None
    }
}

fn body_of(line: &str) -> Option<&str> {
    let rest = line.strip_prefix("L_")?;
    let colon = rest.find(": ")?;
    Some(&rest[colon + 2..])
}

/// The lifter's statement for a nop instruction (`L_<addr>: ;`).
fn is_nop(line: &str) -> bool {
    body_of(line).map(str::trim) == Some(";")
}

fn parse_u32_prefix(s: &str) -> Option<(u32, &str)> {
    let n = s.bytes().take_while(|b| b.is_ascii_digit()).count();
    if n == 0 {
        return None;
    }
    Some((s[..n].parse().ok()?, &s[n..]))
}

fn parse_hex_u64_prefix(s: &str) -> Option<(u64, &str)> {
    let s = s.strip_prefix("0x")?;
    let n = s.bytes().take_while(|b| b.is_ascii_hexdigit()).count();
    if n == 0 {
        return None;
    }
    Some((u64::from_str_radix(&s[..n], 16).ok()?, &s[n..]))
}

fn is_call(line: &str) -> bool {
    if line.contains("call_indirect") {
        return true;
    }
    let bytes = line.as_bytes();
    let mut i = 0;
    while let Some(pos) = line[i..].find("f_") {
        let p = i + pos;
        let boundary = p == 0 || !bytes[p - 1].is_ascii_alphanumeric() && bytes[p - 1] != b'_';
        if boundary {
            let after = &line[p + 2..];
            let hex = after.bytes().take_while(|b| b.is_ascii_hexdigit()).count();
            if hex > 0 && after[hex..].starts_with("(c)") {
                return true;
            }
        }
        i = p + 2;
    }
    false
}

fn is_stop(line: &str) -> bool {
    is_call(line) || line.contains("return") || line.contains("goto ")
}

/// Match: `{ float t = fnan32(c->v[A].f[0] - c->v[B].f[0]); vzero(&c->v[S]); c->v[S].f[0] = t; }`
fn match_fsub(line: &str) -> Option<(u32, u32, u32)> {
    let b = body_of(line)?;
    let r = b.strip_prefix("{ float t = fnan32(c->v[")?;
    let (va, r) = parse_u32_prefix(r)?;
    let r = r.strip_prefix("].f[0] - c->v[")?;
    let (vb, r) = parse_u32_prefix(r)?;
    let r = r.strip_prefix("].f[0]); vzero(&c->v[")?;
    let (vs, r) = parse_u32_prefix(r)?;
    let r = r.strip_prefix("]); c->v[")?;
    let (vs2, r) = parse_u32_prefix(r)?;
    if vs == vs2 && r == "].f[0] = t; }" {
        Some((va, vb, vs))
    } else {
        None
    }
}

/// A flag helper's call -> the rest of it: `name(c, ` with the flags on Ctx, `name_f(&fl, ` with them in the lifted
/// function's locals (MRBUILD_NZCV_LOCAL, the default)
fn flag_call<'a>(s: &'a str, name: &str) -> Option<&'a str> {
    s.strip_prefix(&format!("{}(c, ", name)).or_else(|| s.strip_prefix(&format!("{}_f(&fl, ", name)))
}

/// A lifted call without the flags' write-back and reload around it (MRBUILD_NZCV_LOCAL)
fn without_fl(s: &str) -> String {
    s.replace("fl_out(c, &fl); ", "").replace(" fl_in(c, &fl);", "")
}

/// Match: `fcmp(c, (double)c->v[S].f[0], (double)0);` or `fcmpe(...)` (or the `_f(&fl, ` form, flag_call)
fn match_fcmp0(line: &str, s: u32) -> bool {
    let Some(b) = body_of(line) else { return false };
    let rest = format!("(double)c->v[{}].f[0], (double)0);", s);
    ["fcmp", "fcmpe"].iter().any(|n| flag_call(b, n) == Some(rest.as_str()))
}

/// Match: `{  uint64_t a = c->x[BASE] + OFFULL; wrv(a, &c->v[S], 4);  }` -> (base, off)
fn match_stv(line: &str, s: u32) -> Option<(u32, u64)> {
    let b = body_of(line)?;
    let r = b.strip_prefix("{  uint64_t a = c->x[")?;
    let (base, r) = parse_u32_prefix(r)?;
    let r = r.strip_prefix("] + ")?;
    let n = r.bytes().take_while(|c| c.is_ascii_digit()).count();
    let off: u64 = r[..n].parse().ok()?;
    let r = &r[n..];
    if r == format!("ULL; wrv(a, &c->v[{}], 4);  }}", s) {
        Some((base, off))
    } else {
        None
    }
}

/// Match: `{  uint64_t a = c->x[BASE] + OFFULL; c->v[R] = rdv(a, 4);  }`
fn match_ldv(line: &str, base: u32, off: u64, reg: u32) -> bool {
    body_of(line) == Some(format!("{{  uint64_t a = c->x[{}] + {}ULL; c->v[{}] = rdv(a, 4);  }}", base, off, reg).as_str())
}

/// Match: `{  uint64_t a = c->x[BASE] + OFFULL; c->x[R] = (uint64_t)(rd32(a));  }`
fn match_ldx(line: &str, base: u32, off: u64, reg: u32) -> bool {
    body_of(line) == Some(format!("{{  uint64_t a = c->x[{}] + {}ULL; c->x[{}] = (uint64_t)(rd32(a));  }}", base, off, reg).as_str())
}

/// Match: `if (cond(c, 8)) goto L_...;` or `cond(c, 12)` (or the `_f(&fl, ` form, flag_call)
fn match_br_gt(line: &str) -> bool {
    let Some(r) = body_of(line).and_then(|b| b.strip_prefix("if (")).and_then(|b| flag_call(b, "cond")) else { return false };
    (r.starts_with("8)) goto L_") || r.starts_with("12)) goto L_")) && r.ends_with(';')
}

/// Match: `c->x[R] = (uint32_t)(0x...ULL);` or `c->x[R] = (uint32_t)(0U | 0x...ULL);`
fn match_movw(line: &str) -> Option<(u32, u64)> {
    let b = body_of(line)?;
    let r = b.strip_prefix("c->x[")?;
    let (reg, r) = parse_u32_prefix(r)?;
    let r = r.strip_prefix("] = (uint32_t)(")?;
    let r = r.strip_prefix("0U | ").unwrap_or(r);
    let (val, r) = parse_hex_u64_prefix(r)?;
    if r == "ULL);" {
        Some((reg, val))
    } else {
        None
    }
}

/// Match: `c->x[R] = (uint32_t)(((uint32_t)c->x[R] & ~0xffffULL) | 0x...ULL);`
fn match_movk(line: &str, reg: u32) -> Option<u64> {
    let b = body_of(line)?;
    let pfx = format!("c->x[{}] = (uint32_t)(((uint32_t)c->x[{}] & ~0xffffULL) | ", reg, reg);
    let r = b.strip_prefix(&pfx)?;
    let (val, r) = parse_hex_u64_prefix(r)?;
    if r == "ULL);" {
        Some(val)
    } else {
        None
    }
}

/// Match: `{  uint64_t a = c->x[BASE] + OFFULL; wr32(a, (uint32_t)c->x[R]);  }`
fn match_stw(line: &str, base: u32, off: u64, reg: u32) -> bool {
    body_of(line) == Some(format!("{{  uint64_t a = c->x[{}] + {}ULL; wr32(a, (uint32_t)c->x[{}]);  }}", base, off, reg).as_str())
}

/// Match store field `(base, off)` of `wr32` or `wrv(..., 4)`
fn store_field(line: &str) -> Result<(u32, u64), String> {
    let err = || format!("post_lift: not a store to c->x[n] + imm: {}", line.trim());
    let idx = line.find("{  uint64_t a = c->x[").ok_or_else(err)?;
    let r = &line[idx + "{  uint64_t a = c->x[".len()..];
    let (base, r) = parse_u32_prefix(r).ok_or_else(err)?;
    let r = r.strip_prefix("] + ").ok_or_else(err)?;
    let n = r.bytes().take_while(|b| b.is_ascii_digit()).count();
    if n == 0 {
        return Err(err());
    }
    let off: u64 = r[..n].parse().map_err(|_| err())?;
    let r = &r[n..];
    if !r.starts_with("ULL; wr32(a, (uint32_t)c->x[") && !r.starts_with("ULL; wrv(a, &c->v[") {
        return Err(err());
    }
    Ok((base, off))
}

/// The constant a `movz` (+ optional `movk`) pair leaves in x`reg` before `lines[j]`: the offset register of
/// `c->x[BASE] + ((uint64_t)c->x[reg])` fields beyond the immediate range (player + 0x1029c, issue #98).
fn const_before(lines: &[String], lo: usize, j: usize, reg: u32) -> Option<u64> {
    let mut low: Option<u64> = None;
    for k in (lo.max(j.saturating_sub(8))..j).rev() {
        if is_call(&lines[k]) {
            return None;
        }
        if !assigns_x(&lines[k], reg) {
            continue;
        }
        if low.is_none() {
            if let Some(v) = match_movk(&lines[k], reg) {
                low = Some(v);
                continue;
            }
        }
        let (r, hi) = match_movw(&lines[k])?;
        return (r == reg).then(|| low.map_or(hi, |l| (hi & !0xffff) | l));
    }
    None
}

/// `(base, index register, tail)` of `{  uint64_t a = c->x[BASE] + ((uint64_t)c->x[IDX]); <tail>`
fn indexed_field(line: &str) -> Option<(u32, u32, &str)> {
    let r = body_of(line)?.strip_prefix("{  uint64_t a = c->x[")?;
    let (base, r) = parse_u32_prefix(r)?;
    let (idx, r) = parse_u32_prefix(r.strip_prefix("] + ((uint64_t)c->x[")?)?;
    Some((base, idx, r.strip_prefix("]); ")?))
}

fn assigns_x(line: &str, reg: u32) -> bool {
    body_of(line).is_some_and(|b| b.starts_with(&format!("c->x[{}] = ", reg)))
}

fn match_vdef(line: &str, reg: u32) -> bool {
    line.contains(&format!("c->v[{}].f[0] = t;", reg))
        || line.contains(&format!("c->v[{}] = rdv", reg))
        || line.contains(&format!("vzero(&c->v[{}]);", reg))
        || line.contains(&format!("c->v[{}] = t;", reg))
        || line.contains(&format!("c->v[{}] = t1;", reg))
        || line.contains(&format!("c->v[{}] = t2;", reg))
}

fn check_base(lines: &[String], a: usize, b: usize, base: u32, what: &str) -> Result<(), String> {
    for line in &lines[a..b] {
        if assigns_x(line, base) || is_call(line) {
            return Err(format!("post_lift: {}: x{} changes before store: {}", what, base, line.trim()));
        }
    }
    Ok(())
}

/// Finding 136: find all float timer reload sites in one file's pristine lines.
fn find_reloads(lines: &[String]) -> Vec<(usize, u32, u32)> {
    let mut jumped: HashSet<String> = HashSet::new();
    for l in lines {
        if !l.trim_start().starts_with("case 0x") {
            let mut rest = l.as_str();
            while let Some(p) = rest.find("goto L_") {
                let after = &rest[p + 7..];
                let n = after.bytes().take_while(|b| b.is_ascii_hexdigit()).count();
                if n > 0 && after[n..].starts_with(';') {
                    jumped.insert(after[..n].to_string());
                }
                rest = &after[n..];
            }
        }
    }
    let mut out = Vec::new();
    let mut fstart = 0usize;
    for i in 0..lines.len() {
        let l = &lines[i];
        if (l.starts_with("void f_") || l.starts_with("static void f_")) && l.contains('{') {
            fstart = i;
        }
        let Some((va, _vb, vs)) = match_fsub(l) else { continue };
        let (mut k, mut cmp_ok, mut st_ok, mut base, mut off) = (i + 1, false, false, 0u32, 0u64);
        while k < lines.len().min(i + 3) && !(cmp_ok && st_ok) {
            if match_fcmp0(&lines[k], vs) {
                cmp_ok = true;
            } else if let Some((b, o)) = match_stv(&lines[k], vs) {
                base = b;
                off = o;
                st_ok = true;
            } else {
                break;
            }
            k += 1;
        }
        if !(cmp_ok && st_ok) || k >= lines.len() || !match_br_gt(&lines[k]) {
            continue;
        }
        let lo = fstart.max(i.saturating_sub(10));
        if !(lo..i).any(|j| match_ldv(&lines[j], base, off, va)) {
            continue;
        }
        let mut found: Option<(u32, f32)> = None;
        let v_pat = format!("c->v[{}]", vs);
        for j in (k + 1)..lines.len().min(k + 9) {
            let Some(lab) = label_of(&lines[j]) else { break };
            if jumped.contains(lab) || is_stop(&lines[j]) || lines[j].contains(&v_pat) {
                break;
            }
            if found.is_none() {
                if let Some((reg, mut val)) = match_movw(&lines[j]) {
                    if j + 1 < lines.len() {
                        if let Some(lo16) = match_movk(&lines[j + 1], reg) {
                            val = (val & 0xffff_0000) | lo16;
                        }
                    }
                    let p = f32::from_bits((val & 0xffff_ffff) as u32);
                    found = Some((reg, p));
                    continue;
                }
            }
            if let Some((reg, p)) = found {
                if match_stw(&lines[j], base, off, reg) {
                    if (0.01..=100000.0).contains(&p) {
                        out.push((j, reg, vs));
                    }
                    break;
                }
                if assigns_x(&lines[j], reg) && match_movk(&lines[j], reg).is_none() {
                    break;
                }
            }
        }
    }
    out
}

fn func_range(lines: &[String], fn_hex: &str) -> Result<(usize, usize), String> {
    let pat = format!("void f_{}(", fn_hex);
    let start = lines
        .iter()
        .position(|l| l.starts_with(&pat) && l.contains('{'))
        .ok_or_else(|| format!("post_lift: function f_{} not found", fn_hex))?;
    let end = (start..lines.len())
        .find(|&i| lines[i].starts_with('}'))
        .ok_or_else(|| format!("post_lift: closing brace for f_{} not found", fn_hex))?;
    Ok((start, end))
}

fn replace_once(lines: &mut [String], prefix: &str, repl_prefix: &str) -> Result<(), String> {
    let hits: Vec<usize> = lines.iter().enumerate().filter(|(_, l)| l.starts_with(prefix)).map(|(i, _)| i).collect();
    if hits.len() != 1 {
        return Err(format!("post_lift: expected 1 line starting with {:?}, found {}", prefix, hits.len()));
    }
    let i = hits[0];
    let rest = lines[i][prefix.len()..].to_string();
    lines[i] = format!("{}{}", repl_prefix, rest);
    Ok(())
}

fn guard_line(lines: &mut [String], label: &str, cond: &str) -> Result<(), String> {
    let pfx = format!("L_{}: ", label);
    let hits: Vec<usize> = lines.iter().enumerate().filter(|(_, l)| l.starts_with(&pfx)).map(|(i, _)| i).collect();
    if hits.len() != 1 {
        return Err(format!("post_lift: expected 1 line starting with {:?}, found {}", pfx, hits.len()));
    }
    let i = hits[0];
    let body = lines[i][pfx.len()..].to_string();
    lines[i] = format!("{}if ({}) {{ {} }}", pfx, cond, body);
    Ok(())
}

/// Patch integer counter (+/- 1 or 2) feeding store at `lines[i]`.
fn patch_int(lines: &mut [String], lo: usize, i: usize, key: u64) -> Result<(), String> {
    let what = lines[i].split(':').next().unwrap_or("?").to_string();
    let store_s = lines[i].as_str();
    let wr_pos = store_s.find("wr32(a, (uint32_t)c->x[").ok_or_else(|| format!("post_lift: {}: expected wr32 store", what))?;
    let (mut reg, _) = parse_u32_prefix(&store_s[wr_pos + "wr32(a, (uint32_t)c->x[".len()..])
        .ok_or_else(|| format!("post_lift: {}: bad store reg", what))?;
    let indexed = indexed_field(store_s).filter(|(_, _, tail)| tail.starts_with("wr32(a, (uint32_t)c->x["));
    let (base, off) = match indexed {
        Some((base, idx, _)) => (
            base,
            const_before(lines, lo, i, idx).ok_or_else(|| format!("post_lift: {}: offset register x{} is not a constant", what, idx))?,
        ),
        None => store_field(store_s)?,
    };

    let k_lo = lo.max(i.saturating_sub(14));
    for k in (k_lo..i).rev() {
        if !assigns_x(&lines[k], reg) {
            continue;
        }
        // Check MOV: `= (uint32_t)(0U | (uint32_t)c->x[M]);` or `= (uint64_t)(0ULL | c->x[M]);`
        if let Some(b) = body_of(&lines[k]) {
            if let Some(mv) = b.strip_prefix(&format!("c->x[{}] = (uint32_t)(0U | (uint32_t)c->x[", reg))
                .or_else(|| b.strip_prefix(&format!("c->x[{}] = (uint32_t)(0U | c->x[", reg)))
                .or_else(|| b.strip_prefix(&format!("c->x[{}] = (uint64_t)(0ULL | c->x[", reg)))
            {
                if let Some((mreg, tail)) = parse_u32_prefix(mv) {
                    if tail == "]);" {
                        reg = mreg;
                        continue;
                    }
                }
            }
        }
        // Match one of the 4 integer counter op forms
        let line = lines[k].clone();
        let matched: Option<(u32, u32, i32, &str)> = (|| {
            for imm in [1u32, 2u32] {
                if let Some(p) = line.find("(uint32_t)((uint32_t)c->x[") {
                    let r = &line[p + "(uint32_t)((uint32_t)c->x[".len()..];
                    if let Some((src, t)) = parse_u32_prefix(r) {
                        if t.starts_with(&format!("] + {}ULL)", imm)) {
                            return Some((src, imm, 1, "add"));
                        }
                        if t.starts_with(&format!("] - {}ULL)", imm)) {
                            return Some((src, imm, -1, "sub"));
                        }
                    }
                }
                let adds = ["adds32(c, (uint32_t)c->x[", "adds32_f(&fl, (uint32_t)c->x["]
                    .iter()
                    .find_map(|pfx| line.find(pfx).map(|p| &line[p + pfx.len()..]));
                if let Some(r) = adds {
                    if let Some((src, t)) = parse_u32_prefix(r) {
                        if t.starts_with(&format!("], ~(uint32_t){}ULL, 1)", imm)) {
                            return Some((src, imm, -1, "subs"));
                        }
                        if t.starts_with(&format!("], (uint32_t){}ULL, 0)", imm)) {
                            return Some((src, imm, 1, "adds"));
                        }
                    }
                }
            }
            None
        })();
        let Some((src, imm, sign, form)) = matched else {
            return Err(format!("post_lift: {}: no +/-1 on line defining x{}: {}", what, reg, line.trim()));
        };
        if reg == base {
            return Err(format!("post_lift: {}: counter is its own base register", what));
        }
        check_base(lines, k + 1, i, base, &what)?;
        let load_lo = lo.max(k.saturating_sub(12));
        let loads = |j: usize| {
            match_ldx(&lines[j], base, off, src)
                || indexed_field(&lines[j]).is_some_and(|(b, idx, tail)| {
                    b == base && tail == format!("c->x[{}] = (uint64_t)(rd32(a));  }}", src) && const_before(lines, lo, j, idx) == Some(off)
                })
        };
        if !(load_lo..k).any(loads) {
            return Err(format!("post_lift: {}: stepped value not loaded from stored field", what));
        }
        let call = format!(
            "recomps_fps_ci(c, 0x{:x}ULL, c->x[{}] + {}ULL, (uint32_t)c->x[{}], {}, {})",
            key, base, off, src, imm, sign
        );
        let new_line = match form {
            "add" => line.replacen(&format!("+ {}ULL)", imm), &format!("+ (uint64_t){})", call), 1),
            "sub" => line.replacen(&format!("- {}ULL)", imm), &format!("- (uint64_t){})", call), 1),
            "subs" => line.replacen(&format!("~(uint32_t){}ULL, 1)", imm), &format!("~(uint32_t){}, 1)", call), 1),
            "adds" => line.replacen(&format!("(uint32_t){}ULL, 0)", imm), &format!("(uint32_t){}, 0)", call), 1),
            _ => unreachable!(),
        };
        if new_line == line {
            return Err(format!("post_lift: {}: replacement had no effect", what));
        }
        lines[k] = new_line;
        return Ok(());
    }
    Err(format!("post_lift: {}: no definition of x{} found", what, reg))
}

/// Extract `(r1, op_char, r2)` from `fnan32(c->v[R1].f[0] +/- c->v[R2].f[0])`
fn parse_faddsub_line(line: &str) -> Option<(u32, char, u32)> {
    let p = line.find("fnan32(c->v[")?;
    let r = &line[p + "fnan32(c->v[".len()..];
    let (r1, r) = parse_u32_prefix(r)?;
    let (op, r) = if let Some(rest) = r.strip_prefix("].f[0] + c->v[") {
        ('+', rest)
    } else if let Some(rest) = r.strip_prefix("].f[0] - c->v[") {
        ('-', rest)
    } else {
        return None;
    };
    let (r2, r) = parse_u32_prefix(r)?;
    if r.starts_with("].f[0])") {
        Some((r1, op, r2))
    } else {
        None
    }
}

fn replace_in_fnan32(line: &str, old: &str, rep: &str) -> Result<String, String> {
    let p = line.find("fnan32(").ok_or_else(|| format!("post_lift: missing fnan32 in {}", line))?;
    let (a, b) = line.split_at(p + "fnan32(".len());
    let b2 = b.replacen(old, rep, 1);
    if b2 == b {
        return Err(format!("post_lift: {:?} not found in fnan32 of {}", old, line));
    }
    Ok(format!("{}{}", a, b2))
}

fn patch_f1(
    lines: &mut [String],
    lo: usize,
    hi: usize,
    mut i: usize,
    key: u64,
    op_mode: bool,
    lin_slot: Option<usize>,
    anystep: bool,
) -> Result<(), String> {
    let what = lines[i].split(':').next().unwrap_or("?").to_string();
    let j = if op_mode {
        let p = lines[i].find("vzero(&c->v[").ok_or_else(|| format!("post_lift: {}: no vzero", what))?;
        let (d, _) = parse_u32_prefix(&lines[i][p + "vzero(&c->v[".len()..]).ok_or_else(|| format!("post_lift: {}: bad vzero", what))?;
        let store_pat = format!("wrv(a, &c->v[{}], 4)", d);
        let st = ((i + 1)..hi.min(i + 8))
            .find(|&k| lines[k].contains(&store_pat))
            .ok_or_else(|| format!("post_lift: {}: store for v{} not found", what, d))?;
        let op_idx = i;
        i = st;
        op_idx
    } else {
        let p = lines[i].find("wrv(a, &c->v[").ok_or_else(|| format!("post_lift: {}: no wrv", what))?;
        let (v, _) = parse_u32_prefix(&lines[i][p + "wrv(a, &c->v[".len()..]).ok_or_else(|| format!("post_lift: {}: bad wrv", what))?;
        ((lo + 1)..i)
            .rev()
            .find(|&k| match_vdef(&lines[k], v))
            .ok_or_else(|| format!("post_lift: {}: no v{} def before store", what, v))?
    };

    let (base, off) = store_field(&lines[i])?;
    let (r1, op, r2) = parse_faddsub_line(&lines[j]).ok_or_else(|| format!("post_lift: {}: no float add: {}", what, lines[j].trim()))?;

    if anystep {
        if op != '+' {
            return Err(format!("post_lift: {}: f1step expects +", what));
        }
        for (step, x) in [(r2, r1), (r1, r2)] {
            let mut loaded = false;
            let k_lo = lo.max(j.saturating_sub(24));
            for k in (k_lo..j).rev() {
                if match_ldv(&lines[k], base, off, x) {
                    loaded = true;
                    break;
                }
                if match_vdef(&lines[k], x) || (x < 8 && is_call(&lines[k])) || assigns_x(&lines[k], base) {
                    break;
                }
            }
            if !loaded {
                continue;
            }
            check_base(lines, j, i, base, &what)?;
            let old = format!("c->v[{}].f[0]", step);
            let rep = format!(
                "({} * (float)recomps_fps_cf(c, 0x{:x}ULL, c->x[{}] + {}ULL, c->v[{}].f[0], 1))",
                old, key, base, off, x
            );
            lines[j] = replace_in_fnan32(&lines[j], &old, &rep)?;
            return Ok(());
        }
        return Err(format!("post_lift: {}: f1step field load not found", what));
    }

    for (r, other) in [(r1, r2), (r2, r1)] {
        for k in ((lo + 1)..j).rev() {
            if r < 8 && is_call(&lines[k]) {
                break;
            }
            if !match_vdef(&lines[k], r) {
                continue;
            }
            let c1_sign = if lines[k].contains("fnan32((float)1.0)") {
                1i32
            } else if lines[k].contains("fnan32((float)-1.0)") {
                -1i32
            } else {
                break;
            };
            if op == '-' && r == r1 {
                return Err(format!("post_lift: {}: 1.0 - x is not a counter", what));
            }
            let sign = c1_sign * if op == '-' && r == r2 { -1 } else { 1 };
            let field = format!("c->x[{}] + {}ULL", base, off);
            let old = format!("c->v[{}].f[0]", r);
            let rep = if let Some(slot) = lin_slot {
                let mul = ((lo + 1)..j)
                    .rev()
                    .find(|&q| match_vdef(&lines[q], other))
                    .ok_or_else(|| format!("post_lift: {}: f1lin mul not found", what))?;
                let mp = format!("fnan32(c->v[{}].f[0] * c->v[", other);
                let idx = lines[mul].find(&mp).ok_or_else(|| format!("post_lift: {}: bad f1lin mul: {}", what, lines[mul].trim()))?;
                let (fa_reg, _) = parse_u32_prefix(&lines[mul][idx + mp.len()..]).ok_or_else(|| format!("post_lift: {}: bad fa reg", what))?;
                if fa_reg == other {
                    return Err(format!("post_lift: {}: f1lin self multiply", what));
                }
                check_base(lines, mul, i, base, &what)?;
                let load_lo = lo.max(mul.saturating_sub(12));
                if !(load_lo..mul).any(|q| match_ldv(&lines[q], base, off, other)) {
                    return Err(format!("post_lift: {}: f1lin field load not found", what));
                }
                let fa = format!("c->v[{}].f[0]", fa_reg);
                let lmul = format!("* recomps_fps_lmul(c, {}, 0x{:x}ULL, {}, {})", slot, key, field, fa);
                lines[mul] = replace_in_fnan32(&lines[mul], &format!("* {}", fa), &lmul)?;
                format!("({} * recomps_fps_lsum(c, {}))", old, slot)
            } else {
                check_base(lines, j, i, base, &what)?;
                let load_lo = lo.max(j.saturating_sub(12));
                if !(load_lo..j).any(|q| match_ldv(&lines[q], base, off, other)) {
                    return Err(format!("post_lift: {}: float counter field load not found", what));
                }
                format!("({} * (float)recomps_fps_cf(c, 0x{:x}ULL, {}, c->v[{}].f[0], {}))", old, key, field, other, sign)
            };
            lines[j] = replace_in_fnan32(&lines[j], &old, &rep)?;
            return Ok(());
        }
    }
    Err(format!("post_lift: {}: float add has no constant 1.0 operand: {}", what, lines[j].trim()))
}

fn parse_reg_tok(tok: &str, prefix: char) -> Option<u32> {
    let rest = tok.strip_prefix(prefix)?;
    if rest.is_empty() || !rest.bytes().all(|b| b.is_ascii_digit()) {
        return None;
    }
    rest.parse().ok()
}

/// Patch a continuous float step (`fs` store-labeled or `fsop` op-labeled) using `recomps_fps_fs`.
/// Scales any constant or loaded step (e.g. `±1/60.0f` second-based timers, `±1.0f` animation phases,
/// or per-frame rotation/fade deltas) by the continuous 60 Hz frame step so high-FPS motion stays smooth
/// and runs at true 60 FPS speed.
fn patch_fs(
    lines: &mut [String],
    lo: usize,
    hi: usize,
    mut i: usize,
    key: u64,
    op_mode: bool,
    step_reg: Option<u32>,
    field_reg: Option<u32>,
) -> Result<(), String> {
    let what = lines[i].split(':').next().unwrap_or("?").to_string();
    let (j, field_expr) = if let Some(freg) = field_reg {
        if !op_mode {
            return Err(format!("post_lift: {}: field register x{} requires fsop", what, freg));
        }
        (i, format!("c->x[{}]", freg))
    } else {
        let j = if op_mode {
            let p = lines[i].find("vzero(&c->v[").ok_or_else(|| format!("post_lift: {}: no vzero", what))?;
            let (d, _) = parse_u32_prefix(&lines[i][p + "vzero(&c->v[".len()..])
                .ok_or_else(|| format!("post_lift: {}: bad vzero", what))?;
            let store_pat = format!("wrv(a, &c->v[{}], 4)", d);
            let st = ((i + 1)..hi.min(i + 16))
                .find(|&k| lines[k].contains(&store_pat))
                .ok_or_else(|| format!("post_lift: {}: store for v{} not found", what, d))?;
            let op_idx = i;
            i = st;
            op_idx
        } else {
            let p = lines[i].find("wrv(a, &c->v[").ok_or_else(|| format!("post_lift: {}: no wrv", what))?;
            let (v, _) = parse_u32_prefix(&lines[i][p + "wrv(a, &c->v[".len()..])
                .ok_or_else(|| format!("post_lift: {}: bad wrv", what))?;
            ((lo + 1)..i)
                .rev()
                .find(|&k| match_vdef(&lines[k], v))
                .ok_or_else(|| format!("post_lift: {}: no v{} def before store", what, v))?
        };
        let (base, off) = store_field(&lines[i])?;
        check_base(lines, j, i, base, &what)?;
        (j, format!("c->x[{}] + {}ULL", base, off))
    };

    let (r1, op, r2) = parse_faddsub_line(&lines[j])
        .ok_or_else(|| format!("post_lift: {}: no float add/sub: {}", what, lines[j].trim()))?;

    let step = if let Some(sr) = step_reg {
        if sr != r1 && sr != r2 {
            return Err(format!("post_lift: {}: step reg v{} not an operand of {}", what, sr, lines[j].trim()));
        }
        if op == '-' && sr == r1 {
            return Err(format!("post_lift: {}: step - x is not a counter", what));
        }
        sr
    } else {
        let (base, off) = store_field(&lines[i])?;
        let mut found = None;
        for (st, x) in [(r2, r1), (r1, r2)] {
            if op == '-' && st == r1 {
                continue;
            }
            let k_lo = lo.max(j.saturating_sub(24));
            for k in (k_lo..j).rev() {
                if match_ldv(&lines[k], base, off, x) {
                    found = Some(st);
                    break;
                }
                if match_vdef(&lines[k], x) || (x < 8 && is_call(&lines[k])) || assigns_x(&lines[k], base) {
                    break;
                }
            }
            if found.is_some() {
                break;
            }
        }
        found.ok_or_else(|| format!("post_lift: {}: fs field load not found", what))?
    };

    let old = format!("c->v[{}].f[0]", step);
    let rep = format!("({} * recomps_fps_fs(c, 0x{:x}ULL, {}))", old, key, field_expr);
    lines[j] = replace_in_fnan32(&lines[j], &old, &rep)?;
    Ok(())
}

pub fn post_lift(gen_dir: &Path, log: &mut dyn FnMut(String)) -> Result<(), String> {
    let mut c_files: Vec<String> = fs::read_dir(gen_dir)
        .map_err(|e| format!("{}: {}", gen_dir.display(), e))?
        .flatten()
        .map(|e| e.file_name().to_string_lossy().into_owned())
        .filter(|n| n.starts_with("c_") && n.ends_with(".c"))
        .collect();
    c_files.sort();

    // Load all files' contents once in memory? There are 386 files (~150 MB total).
    // Even better: single scan builds function->file and label->file indexes, plus runs reload scan
    // on each file, keeping only modified files in memory!
    let mut modified: BTreeMap<String, Vec<String>> = BTreeMap::new();
    let mut fn_to_file: HashMap<String, String> = HashMap::new();
    let mut uw_label_to_file: HashMap<String, String> = HashMap::new();

    let uw_set: HashSet<&str> = std::iter::once(UW_WIDTH_LAB)
        .chain(UW_BUFFERS_LABS.iter().copied())
        .chain(UW_HALF_LABS.iter().copied())
        .chain(UW_QUARTER_LABS.iter().copied())
        .chain(std::iter::once(UW_HEIGHT_LAB))
        .chain(UW_HBUFFERS_LABS.iter().copied())
        .chain(UW_HHALF_LABS.iter().copied())
        .chain(UW_HQUARTER_LABS.iter().copied())
        .chain(std::iter::once(UW_CENTRE_LAB))
        .chain(std::iter::once(UW_FOV_PERSP_LAB))
        .chain(std::iter::once(UW_FOV_FRUST_LAB))
        .chain(std::iter::once(UW_CLOCK_SHIFT_LAB))
        .collect();

    let mut nrl = 0usize;
    let mut rl_files = 0usize;

    for fname in &c_files {
        let text = fs::read_to_string(gen_dir.join(fname)).map_err(|e| format!("{}: {}", fname, e))?;
        let lines: Vec<String> = text.split('\n').map(|s| s.trim_end_matches('\r').to_string()).collect();
        for l in &lines {
            if let Some(rest) = l.strip_prefix("void f_") {
                if let Some(p) = rest.find("(Ctx *c) {") {
                    fn_to_file.insert(rest[..p].to_string(), fname.clone());
                }
            } else if let Some(lab) = label_of(l) {
                if uw_set.contains(lab) {
                    uw_label_to_file.insert(lab.to_string(), fname.clone());
                }
            }
        }
        let reloads = find_reloads(&lines);
        if !reloads.is_empty() {
            rl_files += 1;
            let mut mlines = lines;
            for (j, w, sreg) in reloads {
                let lab = mlines[j].split(':').next().unwrap().to_string();
                let body = mlines[j][lab.len() + 1..].trim_start().to_string();
                mlines[j] = format!("{}: recomps_fps_reload(c, {}, {}); {}", lab, w, sreg, body);
                nrl += 1;
            }
            modified.insert(fname.clone(), mlines);
        }
    }

    let load_file = |fname: &str, modified: &mut BTreeMap<String, Vec<String>>| -> Result<(), String> {
        if !modified.contains_key(fname) {
            let text = fs::read_to_string(gen_dir.join(fname)).map_err(|e| format!("{}: {}", fname, e))?;
            let lines: Vec<String> = text.split('\n').map(|s| s.trim_end_matches('\r').to_string()).collect();
            modified.insert(fname.to_string(), lines);
        }
        Ok(())
    };

    let file_of = |fn_hex: &str| -> Result<String, String> {
        fn_to_file
            .get(fn_hex)
            .cloned()
            .ok_or_else(|| format!("post_lift: function f_{} not found in lifted C", fn_hex))
    };

    // ---- 1. Cutscene deleted-character fix (Findings 146 & 150) ----
    for (fn_hex, call) in [
        ("71009a6d1c", "  recomps_evfix_deleted(c, c->x[0]);   /* [event_fix] */"),
        ("7100e27e1c", "  recomps_evfix_slot(c, c->x[0]);   /* [event_fix] */"),
        ("7100e19d80", "  recomps_evfix_test(c);   /* [event_fix] */"),
    ] {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, _) = func_range(ls, fn_hex)?;
        let expected = format!("  c->fn = 0x{}ULL;", fn_hex);
        if ls.get(lo + 1).map(|s| s.as_str()) != Some(expected.as_str()) {
            return Err(format!("post_lift: f_{} entry mismatch in {}", fn_hex, fname));
        }
        ls.insert(lo + 2, call.to_string());
    }
    // 1b. Overlapping cutscene teardown safety (issues #60, #80, #114): outgoing event teardown must not wipe
    // event filter/light managers already owned by another cutscene or clear 30 fps state while another runs,
    // and the per-frame FilterManager reset must still run whenever no event filter track is active.
    {
        let fname = file_of("7100e26df4")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        guard_line(ls, "7100e26e1c", "recomps_evflt_owns(c->x[19], c->x[0], 9316)")?;
        guard_line(ls, "7100e26e28", "recomps_evflt_owns(c->x[19], c->x[0], 14096)")?;
    }
    {
        let fname = file_of("7100e26b28")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        guard_line(ls, "7100e26d48", "!recomps_evflt_other_cutscene(c->x[19])")?;
    }
    {
        let fname = file_of("7100eb77e0")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(
            ls,
            "L_7100eb7838: (",
            "if ((uint32_t)c->x[0] == 2 && !recomps_evflt_active()) c->x[0] = 1;\nL_7100eb7838: (",
        )?;
    }
    // Also defer a kind-0 real-time cutscene's state 2 -> 3 start while another kind-0 cutscene is still
    // tearing down (issue #114): at cutscene_fps = 60, 0/4010 starts one update before 0/4a02 finishes,
    // while 0/4a02 still has Bayonetta hidden (obj+1268 bit 2), so 0/4010's f_71009b0b44 saves "hidden"
    // into obj+1441 bit 3 and 0/4a02's f_71009b0bc8 skips unhiding her, leaving her invisible for 0/4010.
    {
        let fname = file_of("7100e19d80")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(
            ls,
            "L_7100e19e18: ",
            "if (recomps_evflt_defer_start(c->x[19])) goto L_7100e19e50;\nL_7100e19e18: ",
        )?;
        replace_once(
            ls,
            "L_7100e19ec8: ",
            "if (recomps_evflt_defer_start(c->x[19])) goto L_7100e19ef8;\nL_7100e19ec8: ",
        )?;
    }

    // ---- 2. Action prompt ring angle (Finding 148) ----
    for (fn_hex, label, store, mask) in [
        ("7100c018b0", "7100c01b64", "{  uint64_t a = c->x[8] + 444ULL; wrv(a, &c->v[8], 4);  }", "rd32(c->x[20] + 20ULL)"),
        ("7100c018b0", "7100c01d0c", "{  uint64_t a = c->x[8] + 444ULL; wrv(a, &c->v[0], 4);  }", "rd32(c->x[20] + 20ULL)"),
        ("7100c02bf0", "7100c02d24", "{  uint64_t a = c->x[8] + 444ULL; wrv(a, &c->v[8], 4);  }", "rd32(c->x[20] + 20ULL)"),
        ("7100c02ecc", "7100c02fc4", "{  uint64_t a = c->x[8] + 444ULL; wr32(a, (uint32_t)c->x[9]);  }", "0x40"),
        ("7100c02ecc", "7100c03060", "{  uint64_t a = c->x[8] + 444ULL; wr32(a, 0U);  }", "0x10"),
    ] {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let exact = format!("L_{}: {}", label, store);
        let hits: Vec<usize> = ls.iter().enumerate().filter(|(_, l)| *l == &exact).map(|(i, _)| i).collect();
        if hits.len() != 1 {
            return Err(format!("post_lift: prompt_fix expected 1 match for L_{} in {}, found {}", label, fname, hits.len()));
        }
        ls[hits[0]] = format!("{} recomps_prompt_ring(c->x[8] + 444ULL, {});   /* [prompt_fix] */", exact, mask);
    }

    // ---- 3. Frame rate above 60 fps ----
    // 3a. Clock (0x7100dd1d60)
    {
        let fname = file_of("7100dd1d60")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(ls, "L_7100dd1d60: {", "if (recomps_uncap_on()) c->x[1] = 1;\nL_7100dd1d60: {")?;
        replace_once(
            ls,
            "L_7100dd1e00: { float t = fnan32((float)1.0);",
            "L_7100dd1e00: { float t = fnan32(recomps_clock_min());",
        )?;
        replace_once(
            ls,
            "L_7100dd1e14: c->x[8] = (uint32_t)(0U | 0x3f800000ULL);",
            "L_7100dd1e14: { float m = recomps_clock_min(); uint32_t b; memcpy(&b, &m, 4); c->x[8] = b; }",
        )?;
        replace_once(
            ls,
            "L_7100dd1e30: {  uint64_t a = c->x[19] + 208ULL; wr64(a, c->x[20]);  }",
            "L_7100dd1e30: {  uint64_t a = c->x[19] + 208ULL; wr64(a, c->x[20]);  }\nif (recomps_uncap_on()) recomps_uncap_tick(c, recomps_uncap_f(c->x[19] + 200));\nrecomps_cutscene_fps_sync();\nrecomps_ach_tick(c);",
        )?;
    }
    // 3b. Present (0x7100ed6ca4), 30 fps flag (0x7100dc4f4c), and cutscene 30 fps setter (0x71007b4788)
    {
        let fname = file_of("7100ed6ca4")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(ls, "L_7100ed6ca4: {", "if (recomps_uncap_on()) { c->x[2] = 0; recomps_uncap_limit(); }\nL_7100ed6ca4: {")?;
    }
    {
        let fname = file_of("7100dc4f4c")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(ls, "L_7100dc4f60: {", "if (recomps_uncap_on()) c->x[8] = 0;\nL_7100dc4f60: {")?;
    }
    {
        let fname = file_of("71007b4788")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(ls, "L_71007b4788: (", "recomps_cutscene_fps_set(c);\nL_71007b4788: (")?;
    }
    // 3b'. Readers of the 30 fps flag that mean "a cutscene runs" (issue #52): a boss in room 0x280 keeps its parts
    // drawn only while the flag is set, so with cutscene_fps = 60 the model was gone from the cutscene.
    {
        let fname = file_of("7100664bdc")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        for lab in ["L_7100664c20: if", "L_7100664d18: if", "L_71006661fc: if"] {
            replace_once(ls, lab, &format!("c->x[8] |= recomps_cutscene_30_bit();\n{}", lab))?;
        }
    }
    // 3c. Cinematic shot hold (Finding 129)
    {
        let fname = file_of("7100e322e8")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        for (lab, hook) in [
            ("L_7100e3242c: fcmp", "if (recomps_cine_fix_on() && c->v[0].f[0] >= c->v[1].f[0]) { recomps_cine_shot_end(c); goto L_7100e3244c; }"),
            ("L_7100e32408: fcmp", "if (recomps_cine_fix_on() && c->v[1].f[0] >= c->v[0].f[0]) recomps_cine_last_hold(c);"),
            ("L_7100e327d0: c->x[20] =", "if (recomps_cine_fix_on() && recomps_cine_end_early(c)) goto L_7100e32854;"),
        ] {
            replace_once(ls, lab, &format!("{}\n{}", hook, lab))?;
        }
    }
    // 3d. Time channel 0 slowmo (Finding 144)
    {
        let fname = file_of("7100b55938")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        for (lab, hook) in [
            ("L_7100b55978: {", "if (recomps_slowmo_fix() >= 2) recomps_slowmo_timer(c);"),
            ("L_7100b55b3c: {", "if (recomps_slowmo_fix()) { if (recomps_slowmo_align(c)) goto L_7100b55ba8; goto L_7100b55b40; }"),
        ] {
            replace_once(ls, lab, &format!("{}\n{}", hook, lab))?;
        }
    }
    // 3e. Movie timeout above 60 fps (B2recomp issue #63 / PR #65)
    {
        let fname = file_of("7100b75dc0")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(
            ls,
            "L_7100b76288: {",
            "if (recomps_movie_fix_on()) recomps_movie_timeout_step(c);\nL_7100b76288: {",
        )?;
    }
    // 3e'. New UI layouts start cleared (issue #166)
    {
        let fname = file_of("7100b9f7f8")?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(ls, LAYOUT_COUNT, &format!("{} recomps_layout_clear(c->x[8], (uint32_t)c->x[9]);", LAYOUT_COUNT))?;
    }
    // 3e''. Menu auto-repeat (issue #182): the pad counts the passes a button is held (+492) to repeat it. A pass with no
    // 60 Hz frame due skips the test as well as the count, otherwise the same count would repeat twice.
    for (fn_hex, lab, base, end) in PAD_REPEAT_SITES {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        replace_once(ls, &format!("L_{}: c->x[8] =", lab), &pad_repeat_hook(lab, base, end))?;
    }
    // 3f. Frame counters (fps_ticks.txt)
    let mut nticks = 0usize;
    let mut lin_slots = 0usize;
    for raw in FPS_TICKS_TXT.lines() {
        let s = raw.trim();
        if s.is_empty() || s.starts_with('#') {
            continue;
        }
        let cols: Vec<&str> = s.split_whitespace().collect();
        if cols.len() < 3 {
            continue;
        }
        let (fn_hex, lab, kind) = (cols[0], cols[1], cols[2]);
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let lab_pfx = format!("{}:", lab);
        let i = (lo..hi)
            .find(|&k| ls[k].starts_with(&lab_pfx))
            .ok_or_else(|| format!("post_lift: {} not found in f_{} ({})", lab, fn_hex, fname))?;
        let key = u64::from_str_radix(lab.strip_prefix("L_").unwrap_or(lab), 16)
            .map_err(|_| format!("post_lift: bad label {}", lab))?;
        // issue #146: a code mod (a cheat) that turns the site into a nop has taken the counter out: nothing to scale
        if is_nop(&ls[i]) {
            log(format!("bayonetta2 post_lift: fps site {} is a nop (a mod patched it): left as it is", lab));
            continue;
        }
        match kind {
            "int" => patch_int(ls, lo, i, key)?,
            "f1" => patch_f1(ls, lo, hi, i, key, false, None, false)?,
            "f1op" => patch_f1(ls, lo, hi, i, key, true, None, false)?,
            "f1step" => patch_f1(ls, lo, hi, i, key, false, None, true)?,
            "f1lin" => {
                patch_f1(ls, lo, hi, i, key, false, Some(lin_slots), false)?;
                lin_slots += 1;
            }
            "fs" | "fsop" => {
                let op_mode = kind == "fsop";
                let mut step_reg = None;
                let mut field_reg = None;
                for &tok in cols.iter().skip(3).take(2) {
                    if step_reg.is_none() {
                        if let Some(v) = parse_reg_tok(tok, 'v') {
                            step_reg = Some(v);
                            continue;
                        }
                    }
                    if field_reg.is_none() {
                        if let Some(x) = parse_reg_tok(tok, 'x') {
                            field_reg = Some(x);
                            continue;
                        }
                    }
                    break;
                }
                patch_fs(ls, lo, hi, i, key, op_mode, step_reg, field_reg)?;
            }
            _ => return Err(format!("post_lift: {} {}: unknown kind {}", fn_hex, lab, kind)),
        }
        nticks += 1;
    }
    if lin_slots > 4 {
        return Err("post_lift: more f1lin sites than fps_lin slots".into());
    }
    // 3g. Smoothings (fps_smooth.txt)
    let mut nsmooth = 0usize;
    for raw in FPS_SMOOTH_TXT.lines() {
        let s = raw.trim();
        if s.is_empty() || s.starts_with('#') {
            continue;
        }
        let cols: Vec<&str> = s.split_whitespace().collect();
        if cols.len() < 5 {
            continue;
        }
        let (fn_hex, stl, mul, kreg) = (cols[0], cols[1], cols[2], cols[3]);
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let mi = (lo..hi)
            .find(|&k| ls[k].starts_with(&format!("{}:", mul)))
            .ok_or_else(|| format!("post_lift: smooth mul {} not found in f_{}", mul, fn_hex))?;
        let si = (lo..hi)
            .find(|&k| ls[k].starts_with(&format!("{}:", stl)))
            .ok_or_else(|| format!("post_lift: smooth store {} not found in f_{}", stl, fn_hex))?;
        let (base, off) = store_field(&ls[si])?;
        let kr: u32 = kreg.strip_prefix('v').ok_or_else(|| format!("post_lift: bad kreg {}", kreg))?
            .parse().map_err(|_| format!("post_lift: bad kreg {}", kreg))?;
        check_base(ls, mi, si, base, mul)?;
        let old_k = format!("c->v[{}].f[0]", kr);
        let rep = format!(
            "recomps_fps_smk(c, {}, 0x{}ULL, c->x[{}] + {}ULL)",
            old_k,
            stl.strip_prefix("L_").unwrap_or(stl),
            base,
            off
        );
        ls[mi] = replace_in_fnan32(&ls[mi], &old_k, &rep)?;
        nsmooth += 1;
    }

    // ---- 4. Non-16:9 screens (Hor+ 21:9 / 32:9 and Vert+ 16:10 / 4:3) ----
    let uw_labels: Vec<&str> = std::iter::once(UW_WIDTH_LAB)
        .chain(UW_BUFFERS_LABS.iter().copied())
        .chain(UW_HALF_LABS.iter().copied())
        .chain(UW_QUARTER_LABS.iter().copied())
        .chain(std::iter::once(UW_HEIGHT_LAB))
        .chain(UW_HBUFFERS_LABS.iter().copied())
        .chain(UW_HHALF_LABS.iter().copied())
        .chain(UW_HQUARTER_LABS.iter().copied())
        .chain(std::iter::once(UW_CENTRE_LAB))
        .chain(std::iter::once(UW_FOV_PERSP_LAB))
        .chain(std::iter::once(UW_FOV_FRUST_LAB))
        .chain(std::iter::once(UW_CLOCK_SHIFT_LAB))
        .collect();
    let mut nuw = 0usize;
    for &lab in &uw_labels {
        let fname = uw_label_to_file
            .get(lab)
            .cloned()
            .ok_or_else(|| format!("post_lift: ultrawide site L_{} not found", lab))?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let pfx = format!("L_{}:", lab);
        let i = ls
            .iter()
            .position(|l| l.starts_with(&pfx))
            .ok_or_else(|| format!("post_lift: L_{} vanished from {}", lab, fname))?;
        ls[i] = patch_uw_line(lab, &ls[i])?;
        nuw += 1;
    }

    // ---- 5. Menu confirm/cancel swap for hardcoded dialogs (swap_confirm) ----
    let mut nswap = 0usize;
    for &(fn_hex, lab, reg, bit, cmp_op, mask_addr) in SWAP_CONFIRM_SITES {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let pfx = format!("L_{}:", lab);
        let i = (lo..hi)
            .find(|&k| ls[k].starts_with(&pfx))
            .ok_or_else(|| format!("post_lift: swap_confirm site L_{} not found in f_{} ({})", lab, fn_hex, fname))?;
        ls[i] = patch_swap_confirm_line(lab, reg, bit, cmp_op, mask_addr, &ls[i])?;
        nswap += 1;
    }
    {
        // Combo List (pause book): Back was a fixed Pro B, while Turn ON/OFF reads the confirm mask
        let (fn_hex, lab) = SWAP_COMBO_BACK_SITE;
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let pfx = format!("L_{}:", lab);
        let i = (lo..hi)
            .find(|&k| ls[k].starts_with(&pfx))
            .ok_or_else(|| format!("post_lift: swap_confirm site L_{} not found in f_{} ({})", lab, fn_hex, fname))?;
        ls[i] = patch_swap_combo_back_line(&ls[i])?;
        nswap += 1;
    }

    // ---- 6. Recomp Achievements live unlock hooks ----
    let mut nach = 0usize;
    for &(fn_hex, lab, store) in ACH_LIVE_SITES {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let pfx = format!("L_{}:", lab);
        let i = (lo..hi)
            .find(|&k| ls[k].starts_with(&pfx))
            .ok_or_else(|| format!("post_lift: ach_live site L_{} not found in f_{} ({})", lab, fn_hex, fname))?;
        ls[i] = patch_ach_live_line(lab, store, &ls[i])?;
        nach += 1;
    }

    // ---- 7. Gameplay controller button rebinding (pad, Type A action table, button prompts) ----
    let mut nrebind = 0usize;
    for &(fn_hex, lab, body, hook, after) in REBIND_SITES {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let pfx = format!("L_{}:", lab);
        let i = (lo..hi)
            .find(|&k| ls[k].starts_with(&pfx))
            .ok_or_else(|| format!("post_lift: rebind site L_{} not found in f_{} ({})", lab, fn_hex, fname))?;
        ls[i] = patch_rebind_line(lab, body, hook, after, &ls[i])?;
        nrebind += 1;
    }
    for &(fn_hex, lab, body, hook, after) in MOUSE_CAM_SITES {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let pfx = format!("L_{}:", lab);
        let i = (lo..hi)
            .find(|&k| ls[k].starts_with(&pfx))
            .ok_or_else(|| format!("post_lift: mouse_cam site L_{} not found in f_{} ({})", lab, fn_hex, fname))?;
        ls[i] = patch_hook_line(lab, body, hook, after, "mouse_cam", &ls[i])?;
    }
    for &(fn_hex, lab, body, hook, after) in SF_HOOK_SITES {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let pfx = format!("L_{}:", lab);
        let i = (lo..hi)
            .find(|&k| ls[k].starts_with(&pfx))
            .ok_or_else(|| format!("post_lift: sf_gun site L_{} not found in f_{} ({})", lab, fn_hex, fname))?;
        ls[i] = patch_hook_line(lab, body, hook, after, "sf_gun", &ls[i])?;
    }
    for &(fn_hex, lab) in SF_OVERRIDE_SITES {
        let fname = file_of(fn_hex)?;
        load_file(&fname, &mut modified)?;
        let ls = modified.get_mut(&fname).unwrap();
        let (lo, hi) = func_range(ls, fn_hex)?;
        let pfx = format!("L_{}:", lab);
        let i = (lo..hi)
            .find(|&k| ls[k].starts_with(&pfx))
            .ok_or_else(|| format!("post_lift: sf_gun override site L_{} not found in f_{} ({})", lab, fn_hex, fname))?;
        ls[i] = patch_sf_override_line(lab, &ls[i])?;
    }
    for (sites, tag) in [(MODEL_LOD_SITES, "model_lod"), (MASH_SITES, "mash"), (SWAP_JUKEBOX_SITES, "swap_confirm")] {
        for &(fn_hex, lab, body, hook, after) in sites {
            let fname = file_of(fn_hex)?;
            load_file(&fname, &mut modified)?;
            let ls = modified.get_mut(&fname).unwrap();
            let (lo, hi) = func_range(ls, fn_hex)?;
            let pfx = format!("L_{}:", lab);
            let i = (lo..hi)
                .find(|&k| ls[k].starts_with(&pfx))
                .ok_or_else(|| format!("post_lift: {} site L_{} not found in f_{} ({})", tag, lab, fn_hex, fname))?;
            ls[i] = patch_hook_line(lab, body, hook, after, tag, &ls[i])?;
        }
    }

    // Write modified c_*.c files (c_*.c uses per-file minimal declarations instead of funcs.h,
    // so declare the post_lift runtime helpers directly in every modified file)
    for (fname, lines) in &mut modified {
        if !lines.iter().any(|l| l.contains("/* [bayonetta2 post_lift]")) {
            let pos = lines
                .iter()
                .position(|l| l == "#include \"rt_ext.h\"")
                .map(|i| i + 1)
                .unwrap_or(0);
            lines.insert(pos, FUNCS_H_PROTOS.trim_end().to_string());
        }
        let out = lines.join("\n");
        fs::write(gen_dir.join(fname), out).map_err(|e| format!("{}: {}", fname, e))?;
    }

    // Add prototypes to funcs.h
    let funcs_h_path = gen_dir.join("funcs.h");
    let mut funcs_h = fs::read_to_string(&funcs_h_path).map_err(|e| format!("funcs.h: {}", e))?;
    if !funcs_h.contains("/* [bayonetta2 post_lift]") {
        funcs_h.push_str(FUNCS_H_PROTOS);
        fs::write(&funcs_h_path, funcs_h).map_err(|e| format!("funcs.h: {}", e))?;
    }

    log(format!(
        "bayonetta2 post_lift: {} files patched (event_fix 3 hooks, prompt_fix 5 stores, fps: {} counters + {} reloads in {} files + {} smoothings + clock/present/cine/slowmo/movie, ultrawide {} sites, swap_confirm {} sites, ach_live {} sites, rebind {} sites, mouse_cam {} sites, sf_gun {} sites, model_lod {} sites, mash {} sites)",
        modified.len(),
        nticks,
        nrl,
        rl_files,
        nsmooth,
        nuw,
        nswap + SWAP_JUKEBOX_SITES.len(),
        nach,
        nrebind,
        MOUSE_CAM_SITES.len(),
        SF_HOOK_SITES.len() + SF_OVERRIDE_SITES.len(),
        MODEL_LOD_SITES.len(),
        MASH_SITES.len(),
    ));
    Ok(())
}

/// Gameplay controller button rebinding hook sites (../runtime/rebind.h, game_shim_eh.c):
///   - f_7100991af0: after f_7100969c90 updates pad buffers -> remap copy2[0] during gameplay
///   - f_7100d900c8 / f_7100d900dc: Control Type action lookup -> return Type A (or rebound HUD shoulder)
///   - f_7100bd1b0c: inline button-prompt ID lookup -> remap dynamic & gameplay button IDs
///   - f_7100d69b34 / f_7100d693cc: Combo / Technique list button icon lookups -> remap Dodge/Weapon Set IDs
const REBIND_SITES: &[(&str, &str, &str, &str, bool)] = &[
    (
        "7100991af0",
        "7100991b18",
        "c->x[30] = 0x7100991b1cULL; f_7100969c90(c);",
        "recomps_rebind_pad(c);",
        true,
    ),
    (
        "7100d900c8",
        "7100d900d4",
        "{  uint64_t a = c->x[8] + 36ULL; c->x[0] = (uint64_t)(rd32(a));  }",
        "recomps_rebind_action(c, 1);",
        true,
    ),
    (
        "7100d900dc",
        "7100d9012c",
        "{ c->x[8] += (uint64_t)36LL; uint64_t a = c->x[8]; c->x[0] = (uint64_t)(rd32(a));  }",
        "recomps_rebind_action(c, (uint32_t)c->x[2] == 0);",
        true,
    ),
    (
        "7100bd1b0c",
        "7100bd1b14",
        "c->x[8] = (uint32_t)((uint32_t)c->x[0] - 102ULL);",
        "recomps_rebind_guide_entry(c);",
        false,
    ),
    (
        "7100d69b34",
        "7100d69ce8",
        "c->x[9] = (uint64_t)(0x710186f000ULL);",
        "recomps_rebind_combo_id(c);",
        false,
    ),
    (
        "7100d69b34",
        "7100d69d44",
        "c->x[9] = (uint64_t)(0x710186f000ULL);",
        "recomps_rebind_combo_id(c);",
        false,
    ),
    (
        "7100d693cc",
        "7100d695f0",
        "c->x[9] = (uint64_t)(0x710186f000ULL);",
        "recomps_rebind_combo_id(c);",
        false,
    ),
];

fn patch_rebind_line(lab: &str, body: &str, hook: &str, after: bool, old: &str) -> Result<String, String> {
    patch_hook_line(lab, body, hook, after, "rebind", old)
}

/// a host call put before or after one lifted statement, marked `/* [tag] */`; a line already patched is kept
fn patch_hook_line(lab: &str, body: &str, hook: &str, after: bool, tag: &str, old: &str) -> Result<String, String> {
    let err = || format!("post_lift: unexpected {} line at L_{}: {}", tag, lab, old);
    let mark = format!("   /* [{}] */", tag);
    let rest = old.strip_prefix(&format!("L_{}: ", lab)).ok_or_else(err)?;
    let stmt = match rest.strip_suffix(mark.as_str()) {
        Some(r) if after => r.strip_suffix(&format!(" {}", hook)).ok_or_else(err)?,
        Some(r) => r.strip_prefix(&format!("{} ", hook)).ok_or_else(err)?,
        None => rest,
    };
    // a call's statement also writes the flags back and reads them again when they are in locals
    if without_fl(stmt) != body {
        return Err(err());
    }
    Ok(if after {
        format!("L_{}: {} {}{}", lab, stmt, hook, mark)
    } else {
        format!("L_{}: {} {}{}", lab, hook, stmt, mark)
    })
}

/// The mouse camera (after Witch Time #405, game_shim_eh.c recomps_mouse_cam): f_710093c13c turns the gameplay camera by a stick
/// (x19 the camera, x20 its copy of the right or the left stick). 0x710093c25c: the frame's pitch (s5) and yaw (s1) from the
/// stick, where the mouse's angle is added; 0x710093c308: the "stick in use" test (s2 its x), where a moving mouse counts.
const MOUSE_CAM_SITES: &[(&str, &str, &str, &str, bool)] = &[
    (
        "710093c13c",
        "710093c25c",
        "{  uint64_t a = c->x[19] + 3440ULL; wrv(a, &c->v[5], 4);  }",
        "recomps_mouse_cam(c, 1);",
        false,
    ),
    (
        "710093c13c",
        "710093c308",
        "fcmp_f(&fl, (double)c->v[2].f[0], (double)c->v[1].f[0]);",
        "recomps_mouse_cam(c, 0);",
        false,
    ),
];

/// Scarborough Fair (wp0020 / 0x30020) backup-gun override fix (issue #127, game_shim_eh.c):
///   - f_710002e418 (L_710002e548): weapon visibility override mode read from player[0x4b64]
///   - f_7100038f4c (L_71000390ac, L_7100039184): Charge Shot VFX handle read from player+12088 (Set 2)
///   - f_710004bbcc (L_710004d2ec): scripted action VFX handle read from player+12088 (Set 2)
const SF_HOOK_SITES: &[(&str, &str, &str, &str, bool)] = &[
    (
        "710002e418",
        "710002e548",
        "{  uint64_t a = c->x[8] + 0ULL; c->x[8] = (uint64_t)(rd32(a));  }",
        "c->x[8] = recomps_sf_vis_mode(c->x[19], c->x[24], (uint32_t)c->x[8]);",
        true,
    ),
    (
        "7100038f4c",
        "71000390ac",
        "{  uint64_t a = c->x[19] + 12088ULL; c->x[9] = (uint64_t)(rd32(a));  }",
        "c->x[9] = recomps_sf_hand_handle(c->x[19], (uint32_t)c->x[9]);",
        true,
    ),
    (
        "7100038f4c",
        "7100039184",
        "{  uint64_t a = c->x[19] + 12088ULL; c->x[9] = (uint64_t)(rd32(a));  }",
        "c->x[9] = recomps_sf_hand_handle(c->x[19], (uint32_t)c->x[9]);",
        true,
    ),
    (
        "710004bbcc",
        "710004d2ec",
        "{  uint64_t a = c->x[19] + 12088ULL; c->x[9] = (uint64_t)(rd32(a));  }",
        "c->x[9] = recomps_sf_hand_handle(c->x[19], (uint32_t)c->x[9]);",
        true,
    ),
];

/// Every non-zero Pl0000 store to player[0x4b64] (backup handgun override mode: 1 = hands, 2 = hands & feet).
/// Wrapping the stored value with recomps_sf_override(c->x[19], val) keeps both visibility and bullet/muzzle/SFX
/// selection on the active Scarborough Fair set without disturbing any other weapon or character.
const SF_OVERRIDE_SITES: &[(&str, &str)] = &[
    ("710004bbcc", "710004cb00"),
    ("71000b2bc0", "71000b3320"),
    ("71000c1670", "71000c16e8"),
    ("71000ce47c", "71000ce4d0"),
    ("71000cfc7c", "71000cfcc8"),
    ("71000d0e98", "71000d0ee4"),
    ("71000d2184", "71000d21bc"),
    ("71000d297c", "71000d29b4"),
    ("71000d3260", "71000d329c"),
    ("71000d597c", "71000d5a68"),
    ("71000d7018", "71000d7078"),
    ("71000e40bc", "71000e412c"),
    ("71000e5e74", "71000e5f30"),
    ("71000ea190", "71000ea260"),
    ("71000edd4c", "71000edec8"),
    ("71000edd4c", "71000ee0f4"),
    ("71000edd4c", "71000ee730"),
    ("71000f4ae8", "71000f4b1c"),
    ("71000fe364", "71000fe3e0"),
    ("71000ff064", "71000ff804"),
    ("71001087f0", "7100108860"),
    ("710010d0d8", "710010d128"),
    ("7100112a80", "7100112b44"),
    ("7100116738", "7100116768"),
    ("710011f174", "710011f1e0"),
    ("7100120120", "710012018c"),
    ("7100120cc8", "7100120d54"),
    ("7100121054", "71001210a4"),
    ("7100126bec", "7100126d34"),
    ("710013030c", "7100130364"),
    ("710013d308", "710013d360"),
    ("710013e628", "710013e680"),
    ("710013f530", "710013f590"),
    ("71001569d8", "7100156a50"),
    ("710015c108", "710015c150"),
    ("710015e434", "710015e474"),
    ("710015e6ac", "710015e6ec"),
    ("710015ed04", "710015ee70"),
    ("710015f9fc", "710015fa74"),
    ("7100161a00", "7100161a80"),
    ("7100164aa0", "7100164adc"),
    ("7100164cd4", "7100164d0c"),
    ("71001652b8", "7100165318"),
    ("7100167b90", "7100167be8"),
    ("7100169950", "710016999c"),
    ("710016af54", "710016afa4"),
    ("710016b600", "710016b638"),
    ("710016bd10", "710016bd50"),
];

fn patch_sf_override_line(lab: &str, old: &str) -> Result<String, String> {
    let err = || format!("post_lift: unexpected sf_gun override line at L_{}: {}", lab, old);
    let mark = "   /* [sf_gun] */";
    if old.starts_with(&format!("L_{}: ", lab)) && old.ends_with(mark) && old.contains("recomps_sf_override(c->x[19], ") {
        return Ok(old.to_string());
    }
    let needle = "wr32(a, (uint32_t)c->x[";
    let pos = old.find(needle).ok_or_else(err)?;
    let rest = &old[pos + needle.len()..];
    let end = rest.find("]);").ok_or_else(err)?;
    let reg = &rest[..end];
    if reg.is_empty() || !reg.bytes().all(|b| b.is_ascii_digit()) {
        return Err(err());
    }
    let mut out = String::with_capacity(old.len() + 48);
    out.push_str(&old[..pos]);
    out.push_str("wr32(a, recomps_sf_override(c->x[19], (uint32_t)c->x[");
    out.push_str(reg);
    out.push_str("]));");
    out.push_str(&rest[end + 3..]);
    out.push_str(mark);
    Ok(out)
}

/// Model detail / LOD hook (model_lod = highest, game_shim_eh.c recomps_model_lod):
/// f_7100953bc4 calls f_7100962708 (LOD selector) and applies parent-LOD inheritance before L_7100953cec;
/// hooking right after L_7100953cec runs before the hidden test (L_7100953cf0), shadow LOD, and mesh submission.
const MODEL_LOD_SITES: &[(&str, &str, &str, &str, bool)] = &[(
    "7100953bc4",
    "7100953cec",
    "{  uint64_t a = c->x[19] + 704ULL; wr32(a, 0U);  }",
    "recomps_model_lod(c->x[19]);",
    true,
)];

/// Mash assist (issue #140, game_shim_eh.c recomps_mash_hud): f_7100d353e0 is the per-frame update of the button-prompt
/// HUD that loads hud1_qte_01 / hud1_qte_02 (x19 the HUD, + 8 in use, + 336 its state); the hook sees it while it is on screen.
const MASH_SITES: &[(&str, &str, &str, &str, bool)] = &[(
    "7100d353e0",
    "7100d35400",
    "{  uint64_t a = c->x[19] + 336ULL; c->x[8] = (uint64_t)(rd32(a));  }",
    "recomps_mash_hud(c->x[19]);",
    false,
)];

/// Live achievement evaluation sites (after save_obj state mutations):
///   - f_7100d943b4: chapter record clear / Play History commit (writes slot + 68 = 3)
///   - f_7100d9045c: story Bewitchment unlock (sets bit in save_obj + 432)
///   - f_7100d8fa50: weapon unlock (sets bit in save_obj + 0xa46c)
///   - f_7100d96c68: alternate weapon unlock (sets bit in save_obj + 0xa46c)
const ACH_LIVE_SITES: &[(&str, &str, &str)] = &[
    ("7100d943b4", "7100d9440c", "{  uint64_t a = c->x[8] + 68ULL; wr32(a, (uint32_t)c->x[9]);  }"),
    ("7100d9045c", "7100d90494", "{  uint64_t a = c->x[8] + 0ULL; wr32(a, (uint32_t)c->x[9]);  }"),
    ("7100d8fa50", "7100d8fa70", "{  uint64_t a = c->x[8] + ((uint64_t)c->x[10]); wr32(a, (uint32_t)c->x[11]);  }"),
    ("7100d96c68", "7100d96ce0", "{  uint64_t a = c->x[12] + ((uint64_t)c->x[11]); wr32(a, (uint32_t)c->x[10]);  }"),
];

fn patch_ach_live_line(lab: &str, store: &str, old: &str) -> Result<String, String> {
    let orig = format!("L_{}: {}", lab, store);
    let patched = format!("{} recomps_ach_live_eval(c);   /* [ach_live] */", orig);
    if old == orig || old == patched {
        Ok(patched)
    } else {
        Err(format!("post_lift: unexpected ach_live line at L_{}: {}", lab, old))
    }
}

/// Hardcoded Pro A (bit 4) / Pro B (bit 5) checks in UI dialogs that bypassed
/// Bayonetta 2's global confirm/cancel bitmasks (0x71018e4810 / 0x71018e4814):
///   - f_71007c649c: Muspelheim & Gates of Hell teleporter Yes/No dialog
///   - f_7100b7a29c: Chapter 1 Gates of Hell telephone Yes/No dialog
///   - f_7100b7a624: Chapter 1 Gates of Hell telephone notice dialog
///   - f_7100b6dda0 / f_7100b6e7d8: Gallery Sound Jukebox Back / Play (issue #156: Back looks at the confirm mask first
///     and stops, so with the masks swapped neither button left the screen)
/// (function, label, register, bit, comparison, mask address)
const SWAP_CONFIRM_SITES: &[(&str, &str, u32, u32, &str, u64)] = &[
    ("71007c649c", "71007c65a0", 8, 5, "!=", 0x71018e4814), // portal dialog cancel
    ("71007c649c", "71007c65f8", 8, 4, "==", 0x71018e4810), // portal dialog confirm
    ("7100b7a29c", "7100b7a46c", 8, 5, "!=", 0x71018e4814), // telephone dialog cancel
    ("7100b7a29c", "7100b7a4d0", 8, 4, "==", 0x71018e4810), // telephone dialog confirm
    ("7100b7a624", "7100b7a768", 8, 4, "==", 0x71018e4810), // telephone notice confirm
    ("7100b6dda0", "7100b6dde4", 8, 5, "!=", 0x71018e4814), // jukebox back
    ("7100b6e7d8", "7100b6e82c", 9, 4, "!=", 0x71018e4810), // jukebox play
];

fn patch_swap_confirm_line(
    lab: &str,
    reg: u32,
    bit: u32,
    cmp_op: &str,
    mask_addr: u64,
    old: &str,
) -> Result<String, String> {
    let orig_pfx = format!("L_{}: if (((c->x[{}] >> {}) & 1) {} 0) ", lab, reg, bit, cmp_op);
    let patched_pfx = format!("L_{}: if (((uint32_t)c->x[{}] & rd32(0x{:x}ULL)) {} 0) ", lab, reg, mask_addr, cmp_op);
    let rest = old
        .strip_prefix(&orig_pfx)
        .or_else(|| old.strip_prefix(&patched_pfx))
        .ok_or_else(|| format!("post_lift: unexpected swap_confirm line at L_{}: {}", lab, old))?;
    let goto_stmt = rest.strip_suffix("   /* [swap_confirm] */").unwrap_or(rest);
    if !goto_stmt.starts_with("goto L_") || !goto_stmt.ends_with(';') {
        return Err(format!("post_lift: unexpected swap_confirm branch at L_{}: {}", lab, old));
    }
    Ok(format!("{}{}   /* [swap_confirm] */", patched_pfx, goto_stmt))
}

/// f_7100b40a74 (pause book), Combo List: `pressed & 0x60` closes the list (Pro B = Back, Pro X = the Combo List
/// button) before the Turn ON/OFF check, which reads the confirm mask. With swap_confirm that mask is Pro B too, so
/// the bottom button only went back and nothing toggled (issue #104). Back now reads the cancel mask; X stays.
const SWAP_COMBO_BACK_SITE: (&str, &str) = ("7100b40a74", "7100b40cf0");
const SWAP_COMBO_BACK_OLD: &str = "L_7100b40cf0: c->x[10] = (uint32_t)((uint32_t)c->x[9] & 0x60ULL);";
const SWAP_COMBO_BACK_NEW: &str =
    "L_7100b40cf0: c->x[10] = (uint32_t)((uint32_t)c->x[9] & (0x40ULL | rd32(0x71018e4814ULL)));   /* [swap_confirm] */";

fn patch_swap_combo_back_line(old: &str) -> Result<String, String> {
    if old == SWAP_COMBO_BACK_OLD || old == SWAP_COMBO_BACK_NEW {
        Ok(SWAP_COMBO_BACK_NEW.to_string())
    } else {
        Err(format!("post_lift: unexpected swap_confirm line at L_{}: {}", SWAP_COMBO_BACK_SITE.1, old))
    }
}

/// The jukebox's Play button picture is a fixed Pro A in its layout: the hook keeps it on the confirm button
/// (x0 the jukebox, every frame it is on screen; issue #156).
const SWAP_JUKEBOX_SITES: &[(&str, &str, &str, &str, bool)] = &[(
    "7100b6e7d8",
    "7100b6e7f4",
    "c->x[19] = (uint64_t)(0ULL | c->x[0]);",
    "recomps_swap_jukebox(c->x[0]);",
    false,
)];

const UW_WIDTH_LAB: &str = "7100dc1e40";
const UW_BUFFERS_LABS: &[&str] = &["710097b9fc", "710097ba0c", "710097cba0", "710097d29c", "7100ed19d8"];
const UW_HALF_LABS: &[&str] = &["710097cbe8", "710097d2d0", "710097d2fc", "710097d328"];
const UW_QUARTER_LABS: &[&str] = &[
    "710097d354", "710097d380", "710097d3a8", "710097d3d0", "710097d3f8",
    "710097d420", "710097d448", "710097d498", "710097d4c0",
];
const UW_HEIGHT_LAB: &str = "7100dc1e50";
const UW_HBUFFERS_LABS: &[&str] = &["710097ba00", "710097ba10", "710097cba4", "710097d2a4", "7100ed19e0"];
const UW_HHALF_LABS: &[&str] = &["710097cbec", "710097d2d4", "710097d300", "710097d32c"];
const UW_HQUARTER_LABS: &[&str] = &[
    "710097d358", "710097d384", "710097d3ac", "710097d3d4", "710097d3fc",
    "710097d424", "710097d44c", "710097d49c", "710097d4c4",
];
const UW_CENTRE_LAB: &str = "710097985c";
const UW_FOV_PERSP_LAB: &str = "7100db6314";
const UW_FOV_FRUST_LAB: &str = "7100db61f8";
// Clock-frame quarter-piece camera (f_710091c030): when a 1:1 square dial piece is active, the game shifts the
// camera target horizontally by (W / H - 1) * half_h before rolling -90 deg and setting aspect = 1.0f, so the
// square crop sits flush with the left or right edge of a 16:9 frame. At non-16:9 ratios, using W / H instead
// of 16/9 over-shifts (21:9: +220 px) or under-shifts (16:10) the subject on the quarter piece (issue #115).
const UW_CLOCK_SHIFT_LAB: &str = "710091c71c";

fn patch_uw_line(lab: &str, old: &str) -> Result<String, String> {
    if lab == UW_WIDTH_LAB {
        if !old.contains("c->x[20]") || !old.contains("rd32(a)") {
            return Err(format!("post_lift: unexpected ultrawide width line at {}: {}", lab, old));
        }
        Ok(format!(
            "L_{}: {{  uint64_t a = c->x[20] + 0ULL; c->x[8] = (uint64_t)(rd32(a));  }} if (recomps_uw_width()) c->x[8] = recomps_uw_width();   /* [uw_patch] */",
            lab
        ))
    } else if lab == UW_HEIGHT_LAB {
        if !old.contains("c->x[20]") || !old.contains("rd32(a)") {
            return Err(format!("post_lift: unexpected aspect height line at {}: {}", lab, old));
        }
        Ok(format!(
            "L_{}: {{  uint64_t a = c->x[20] + 4ULL; c->x[8] = (uint64_t)(rd32(a));  }} if (recomps_uw_height()) c->x[8] = recomps_uw_height();   /* [uw_patch] */",
            lab
        ))
    } else if lab == UW_CENTRE_LAB {
        if !old.contains("c->v[3] = t") {
            return Err(format!("post_lift: unexpected ultrawide centre line at {}: {}", lab, old));
        }
        Ok(format!(
            "L_{}: {{ V128 t = c->v[0];  c->v[3] = t; }} if (recomps_uw_width()) {{ float off = (c->v[1].f[0] - 1280.0f) * 0.5f; if (off > 0) {{ c->v[0].f[0] = -off; c->v[1].f[0] -= off; }} }} else if (recomps_uw_height()) {{ float off = (c->v[2].f[0] - 720.0f) * 0.5f; if (off > 0) {{ c->v[3].f[0] = -off; c->v[2].f[0] -= off; }} }}   /* [uw_patch] */",
            lab
        ))
    } else if lab == UW_FOV_PERSP_LAB {
        let call = body_of(old).unwrap_or("");
        let call = call.strip_suffix("   /* [uw_patch] */").and_then(|b| b.strip_prefix("recomps_vert_plus_fov(c, 0); ")).unwrap_or(call);
        if without_fl(call) != "c->x[30] = 0x7100db6318ULL; f_7100da309c(c);" {
            return Err(format!("post_lift: unexpected Vert+ perspective line at {}: {}", lab, old));
        }
        // the call as lifted (with the flags in locals it also writes them back and reads them again)
        Ok(format!("L_{}: recomps_vert_plus_fov(c, 0); {}   /* [uw_patch] */", lab, call))
    } else if lab == UW_FOV_FRUST_LAB {
        if !old.contains("fnan32((float)0.5)") || !old.contains("c->v[1].f[0] = t") {
            return Err(format!("post_lift: unexpected Vert+ frustum line at {}: {}", lab, old));
        }
        Ok(format!(
            "L_{}: recomps_vert_plus_fov(c, 1); {{ float t = fnan32((float)0.5); vzero(&c->v[1]); c->v[1].f[0] = t; }}   /* [uw_patch] */",
            lab
        ))
    } else if lab == UW_CLOCK_SHIFT_LAB {
        if !old.contains("c->v[8].f[0] / c->v[0].f[0]") || !old.contains("c->v[9].f[0]") {
            return Err(format!("post_lift: unexpected clock-frame shift line at {}: {}", lab, old));
        }
        Ok(format!(
            "L_{}: {{ float t = fnan32(c->v[8].f[0] / c->v[0].f[0]); vzero(&c->v[9]); c->v[9].f[0] = (recomps_uw_width() || recomps_uw_height()) ? (16.0f / 9.0f) : t; }}   /* [uw_patch] */",
            lab
        ))
    } else {
        let b = body_of(old).ok_or_else(|| format!("post_lift: bad uw line: {}", old))?;
        let r = b.strip_prefix("c->x[").ok_or_else(|| format!("post_lift: unexpected uw line at {}: {}", lab, old))?;
        let (reg, _) = parse_u32_prefix(r).ok_or_else(|| format!("post_lift: bad uw reg at {}", lab))?;
        if UW_HALF_LABS.contains(&lab) {
            Ok(format!("L_{}: c->x[{}] = (uint32_t)(recomps_uw_width() ? recomps_uw_width() / 2 : 0x280U);   /* [uw_patch] */", lab, reg))
        } else if UW_QUARTER_LABS.contains(&lab) {
            Ok(format!("L_{}: c->x[{}] = (uint32_t)(recomps_uw_width() ? recomps_uw_width() / 4 : 0x140U);   /* [uw_patch] */", lab, reg))
        } else if UW_BUFFERS_LABS.contains(&lab) {
            Ok(format!("L_{}: c->x[{}] = (uint32_t)(recomps_uw_width() ? recomps_uw_width() : 0x500U);   /* [uw_patch] */", lab, reg))
        } else if UW_HHALF_LABS.contains(&lab) {
            Ok(format!("L_{}: c->x[{}] = (uint32_t)(recomps_uw_height() ? recomps_uw_height() / 2 : 0x168U);   /* [uw_patch] */", lab, reg))
        } else if UW_HQUARTER_LABS.contains(&lab) {
            Ok(format!("L_{}: c->x[{}] = (uint32_t)(recomps_uw_height() ? recomps_uw_height() / 4 : 0xb4U);   /* [uw_patch] */", lab, reg))
        } else if UW_HBUFFERS_LABS.contains(&lab) {
            Ok(format!("L_{}: c->x[{}] = (uint32_t)(recomps_uw_height() ? recomps_uw_height() : 0x2d0U);   /* [uw_patch] */", lab, reg))
        } else {
            Err(format!("post_lift: unknown ultrawide label {}", lab))
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn uw_patch_all_41_sites_and_idempotent() {
        let width_in = "L_7100dc1e40: {  uint64_t a = c->x[20] + 0ULL; c->x[8] = (uint64_t)(rd32(a));  }";
        let width_out = patch_uw_line(UW_WIDTH_LAB, width_in).unwrap();
        assert!(width_out.contains("if (recomps_uw_width()) c->x[8] = recomps_uw_width();"));
        assert_eq!(patch_uw_line(UW_WIDTH_LAB, &width_out).unwrap(), width_out);

        let height_in = "L_7100dc1e50: {  uint64_t a = c->x[20] + 4ULL; c->x[8] = (uint64_t)(rd32(a));  }";
        let height_out = patch_uw_line(UW_HEIGHT_LAB, height_in).unwrap();
        assert!(height_out.contains("if (recomps_uw_height()) c->x[8] = recomps_uw_height();"));
        assert_eq!(patch_uw_line(UW_HEIGHT_LAB, &height_out).unwrap(), height_out);

        let centre_in = "L_710097985c: { V128 t = c->v[0];  c->v[3] = t; }";
        let centre_out = patch_uw_line(UW_CENTRE_LAB, centre_in).unwrap();
        assert!(centre_out.contains("float off = (c->v[1].f[0] - 1280.0f) * 0.5f;"));
        assert!(centre_out.contains("float off = (c->v[2].f[0] - 720.0f) * 0.5f;"));
        assert_eq!(patch_uw_line(UW_CENTRE_LAB, &centre_out).unwrap(), centre_out);

        let persp_in = "L_7100db6314: c->x[30] = 0x7100db6318ULL; f_7100da309c(c);";
        let persp_out = patch_uw_line(UW_FOV_PERSP_LAB, persp_in).unwrap();
        assert!(persp_out.contains("recomps_vert_plus_fov(c, 0);"));
        assert_eq!(patch_uw_line(UW_FOV_PERSP_LAB, &persp_out).unwrap(), persp_out);

        let frust_in = "L_7100db61f8: { float t = fnan32((float)0.5); vzero(&c->v[1]); c->v[1].f[0] = t; }";
        let frust_out = patch_uw_line(UW_FOV_FRUST_LAB, frust_in).unwrap();
        assert!(frust_out.contains("recomps_vert_plus_fov(c, 1);"));
        assert_eq!(patch_uw_line(UW_FOV_FRUST_LAB, &frust_out).unwrap(), frust_out);

        let clock_in = "L_710091c71c: { float t = fnan32(c->v[8].f[0] / c->v[0].f[0]); vzero(&c->v[9]); c->v[9].f[0] = t; }";
        let clock_out = patch_uw_line(UW_CLOCK_SHIFT_LAB, clock_in).unwrap();
        assert!(clock_out.contains("(16.0f / 9.0f) : t"));
        assert_eq!(patch_uw_line(UW_CLOCK_SHIFT_LAB, &clock_out).unwrap(), clock_out);

        for &lab in UW_BUFFERS_LABS {
            let line = format!("L_{}: c->x[9] = (uint32_t)(0x500ULL);", lab);
            let out = patch_uw_line(lab, &line).unwrap();
            assert!(out.contains("recomps_uw_width() ? recomps_uw_width() : 0x500U"));
            assert_eq!(patch_uw_line(lab, &out).unwrap(), out);
        }
        for &lab in UW_HALF_LABS {
            let line = format!("L_{}: c->x[10] = (uint32_t)(0x280ULL);", lab);
            let out = patch_uw_line(lab, &line).unwrap();
            assert!(out.contains("recomps_uw_width() ? recomps_uw_width() / 2 : 0x280U"));
            assert_eq!(patch_uw_line(lab, &out).unwrap(), out);
        }
        for &lab in UW_QUARTER_LABS {
            let line = format!("L_{}: c->x[11] = (uint32_t)(0x140ULL);", lab);
            let out = patch_uw_line(lab, &line).unwrap();
            assert!(out.contains("recomps_uw_width() ? recomps_uw_width() / 4 : 0x140U"));
            assert_eq!(patch_uw_line(lab, &out).unwrap(), out);
        }
        for &lab in UW_HBUFFERS_LABS {
            let line = format!("L_{}: c->x[1] = (uint32_t)(0x2d0ULL);", lab);
            let out = patch_uw_line(lab, &line).unwrap();
            assert!(out.contains("recomps_uw_height() ? recomps_uw_height() : 0x2d0U"));
            assert_eq!(patch_uw_line(lab, &out).unwrap(), out);
        }
        for &lab in UW_HHALF_LABS {
            let line = format!("L_{}: c->x[2] = (uint32_t)(0x168ULL);", lab);
            let out = patch_uw_line(lab, &line).unwrap();
            assert!(out.contains("recomps_uw_height() ? recomps_uw_height() / 2 : 0x168U"));
            assert_eq!(patch_uw_line(lab, &out).unwrap(), out);
        }
        for &lab in UW_HQUARTER_LABS {
            let line = format!("L_{}: c->x[2] = (uint32_t)(0xb4ULL);", lab);
            let out = patch_uw_line(lab, &line).unwrap();
            assert!(out.contains("recomps_uw_height() ? recomps_uw_height() / 4 : 0xb4U"));
            assert_eq!(patch_uw_line(lab, &out).unwrap(), out);
        }
        assert_eq!(
            1 + UW_BUFFERS_LABS.len() + UW_HALF_LABS.len() + UW_QUARTER_LABS.len()
                + 1 + UW_HBUFFERS_LABS.len() + UW_HHALF_LABS.len() + UW_HQUARTER_LABS.len()
                + 4,
            42
        );
    }

    #[test]
    fn uw_patch_rejects_unexpected_lines() {
        assert!(patch_uw_line(UW_WIDTH_LAB, "L_7100dc1e40: c->x[8] = 0;").is_err());
        assert!(patch_uw_line(UW_HEIGHT_LAB, "L_7100dc1e50: c->x[8] = 0;").is_err());
        assert!(patch_uw_line(UW_CENTRE_LAB, "L_710097985c: c->v[0] = c->v[1];").is_err());
        assert!(patch_uw_line(UW_FOV_PERSP_LAB, "L_7100db6314: return;").is_err());
        assert!(patch_uw_line(UW_FOV_FRUST_LAB, "L_7100db61f8: return;").is_err());
        assert!(patch_uw_line(UW_CLOCK_SHIFT_LAB, "L_710091c71c: return;").is_err());
        assert!(patch_uw_line("710097b9fc", "L_710097b9fc: ;").is_err());
    }

    #[test]
    fn swap_confirm_patch_all_sites_and_idempotent() {
        let cases = [
            (
                "71007c65a0",
                8,
                5,
                "!=",
                0x71018e4814u64,
                "L_71007c65a0: if (((c->x[8] >> 5) & 1) != 0) goto L_71007c65d4;",
                "L_71007c65a0: if (((uint32_t)c->x[8] & rd32(0x71018e4814ULL)) != 0) goto L_71007c65d4;   /* [swap_confirm] */",
            ),
            (
                "71007c65f8",
                8,
                4,
                "==",
                0x71018e4810u64,
                "L_71007c65f8: if (((c->x[8] >> 4) & 1) == 0) goto L_71007c6678;",
                "L_71007c65f8: if (((uint32_t)c->x[8] & rd32(0x71018e4810ULL)) == 0) goto L_71007c6678;   /* [swap_confirm] */",
            ),
            (
                "7100b7a46c",
                8,
                5,
                "!=",
                0x71018e4814u64,
                "L_7100b7a46c: if (((c->x[8] >> 5) & 1) != 0) goto L_7100b7a4ac;",
                "L_7100b7a46c: if (((uint32_t)c->x[8] & rd32(0x71018e4814ULL)) != 0) goto L_7100b7a4ac;   /* [swap_confirm] */",
            ),
            (
                "7100b7a4d0",
                8,
                4,
                "==",
                0x71018e4810u64,
                "L_7100b7a4d0: if (((c->x[8] >> 4) & 1) == 0) goto L_7100b7a5ac;",
                "L_7100b7a4d0: if (((uint32_t)c->x[8] & rd32(0x71018e4810ULL)) == 0) goto L_7100b7a5ac;   /* [swap_confirm] */",
            ),
            (
                "7100b7a768",
                8,
                4,
                "==",
                0x71018e4810u64,
                "L_7100b7a768: if (((c->x[8] >> 4) & 1) == 0) goto L_7100b7aa04;",
                "L_7100b7a768: if (((uint32_t)c->x[8] & rd32(0x71018e4810ULL)) == 0) goto L_7100b7aa04;   /* [swap_confirm] */",
            ),
            (
                "7100b6dde4",
                8,
                5,
                "!=",
                0x71018e4814u64,
                "L_7100b6dde4: if (((c->x[8] >> 5) & 1) != 0) goto L_7100b6de14;",
                "L_7100b6dde4: if (((uint32_t)c->x[8] & rd32(0x71018e4814ULL)) != 0) goto L_7100b6de14;   /* [swap_confirm] */",
            ),
            (
                "7100b6e82c",
                9,
                4,
                "!=",
                0x71018e4810u64,
                "L_7100b6e82c: if (((c->x[9] >> 4) & 1) != 0) goto L_7100b6ea90;",
                "L_7100b6e82c: if (((uint32_t)c->x[9] & rd32(0x71018e4810ULL)) != 0) goto L_7100b6ea90;   /* [swap_confirm] */",
            ),
        ];
        assert_eq!(cases.len(), SWAP_CONFIRM_SITES.len());
        for (idx, (lab, reg, bit, cmp_op, mask_addr, input, expected)) in cases.iter().enumerate() {
            let (_, s_lab, s_reg, s_bit, s_cmp, s_mask) = SWAP_CONFIRM_SITES[idx];
            assert_eq!((s_lab, s_reg, s_bit, s_cmp, s_mask), (*lab, *reg, *bit, *cmp_op, *mask_addr));
            let out = patch_swap_confirm_line(lab, *reg, *bit, cmp_op, *mask_addr, input).unwrap();
            assert_eq!(out, *expected);
            assert_eq!(patch_swap_confirm_line(lab, *reg, *bit, cmp_op, *mask_addr, &out).unwrap(), out);
        }
    }

    #[test]
    fn swap_combo_back_patch_idempotent_and_strict() {
        let out = patch_swap_combo_back_line(SWAP_COMBO_BACK_OLD).unwrap();
        assert_eq!(out, SWAP_COMBO_BACK_NEW);
        assert_eq!(patch_swap_combo_back_line(&out).unwrap(), out);
        assert!(patch_swap_combo_back_line("L_7100b40cf0: c->x[10] = (uint32_t)((uint32_t)c->x[9] & 0x20ULL);").is_err());
    }

    #[test]
    fn swap_jukebox_patch_site_and_idempotent() {
        for &(_, lab, body, hook, after) in SWAP_JUKEBOX_SITES {
            let out = patch_hook_line(lab, body, hook, after, "swap_confirm", &format!("L_{}: {}", lab, body)).unwrap();
            assert_eq!(out, format!("L_{}: {} {}   /* [swap_confirm] */", lab, hook, body));
            assert_eq!(patch_hook_line(lab, body, hook, after, "swap_confirm", &out).unwrap(), out);
        }
    }

    #[test]
    fn swap_confirm_patch_rejects_unexpected_lines() {
        assert!(patch_swap_confirm_line(
            "71007c65a0",
            8,
            5,
            "!=",
            0x71018e4814,
            "L_71007c65a0: if (((c->x[8] >> 4) & 1) != 0) goto L_71007c65d4;"
        )
        .is_err());
        assert!(patch_swap_confirm_line(
            "71007c65f8",
            8,
            4,
            "==",
            0x71018e4810,
            "L_71007c65f8: if (((c->x[8] >> 4) & 1) != 0) goto L_71007c6678;"
        )
        .is_err());
        assert!(patch_swap_confirm_line(
            "7100b7a768",
            8,
            4,
            "==",
            0x71018e4810,
            "L_7100b7a768: if (((c->x[8] >> 4) & 1) == 0) return;"
        )
        .is_err());
    }

    #[test]
    fn fs_patch_store_and_op_modes() {
        // Store-labeled -1/60 timer (ComboRow f_7100c8fa98 pattern)
        let mut lines: Vec<String> = vec![
            "void f_7100c8fa98(Ctx *c) {",
            "L_7100c8fb64: {  uint64_t a = c->x[19] + 400ULL; c->v[0] = rdv(a, 4);  }",
            "L_7100c8fb78: c->x[8] = (uint64_t)(0x7101462000ULL);",
            "L_7100c8fb7c: {  uint64_t a = c->x[8] + 1956ULL; c->v[1] = rdv(a, 4);  }",
            "L_7100c8fb80: { float t = fnan32(c->v[0].f[0] + c->v[1].f[0]); vzero(&c->v[0]); c->v[0].f[0] = t; }",
            "L_7100c8fb84: fcmp(c, (double)c->v[0].f[0], (double)0);",
            "L_7100c8fb88: {  uint64_t a = c->x[19] + 400ULL; wrv(a, &c->v[0], 4);  }",
            "}",
        ].into_iter().map(String::from).collect();
        patch_fs(&mut lines, 0, 7, 6, 0x7100c8fb88, false, None, None).unwrap();
        assert!(lines[4].contains("(c->v[1].f[0] * recomps_fps_fs(c, 0x7100c8fb88ULL, c->x[19] + 400ULL))"));

        // Umbran Climax magic drain (issue #92): the step is computed after the field is loaded
        let mut drain: Vec<String> = vec![
            "void f_7100d91b30(Ctx *c) {",
            "L_7100d91eb0: c->x[9] = (uint64_t)(c->x[10] + c->x[9]);",
            "L_7100d91eb4: {  uint64_t a = c->x[9] + 0ULL; c->v[1] = rdv(a, 4);  }",
            "L_7100d91eb8: { float t = fnan32(c->v[8].f[0] * c->v[0].f[0]); vzero(&c->v[0]); c->v[0].f[0] = t; }",
            "L_7100d91ebc: { float t = fnan32(c->v[1].f[0] + c->v[0].f[0]); vzero(&c->v[1]); c->v[1].f[0] = t; }",
            "L_7100d91ec0: {  uint64_t a = c->x[9] + 0ULL; wrv(a, &c->v[1], 4);  }",
            "}",
        ].into_iter().map(String::from).collect();
        assert!(is_nop("L_7100d91ec0: ;") && !is_nop(&drain[5])); // issue #146: the store, as a mod's nop
        patch_fs(&mut drain, 0, 6, 5, 0x7100d91ec0, false, None, None).unwrap();
        assert!(drain[4].contains("fnan32(c->v[1].f[0] + (c->v[0].f[0] * recomps_fps_fs(c, 0x7100d91ec0ULL, c->x[9] + 0ULL)))"));

        // Op-labeled wrap animation with csel before store (Chapter Select Card bobbing f_7100601964 pattern)
        let mut card: Vec<String> = vec![
            "void f_7100601964(Ctx *c) {",
            "L_710060198c: {  uint64_t a = c->x[19] + 1456ULL; c->v[0] = rdv(a, 4);  }",
            "L_7100601990: { float t = fnan32((float)1.0); vzero(&c->v[1]); c->v[1].f[0] = t; }",
            "L_7100601994: c->x[8] = (uint64_t)(0x7101462000ULL);",
            "L_7100601998: { float t = fnan32(c->v[0].f[0] + c->v[1].f[0]); vzero(&c->v[0]); c->v[0].f[0] = t; }",
            "L_710060199c: {  uint64_t a = c->x[8] + 2376ULL; c->v[1] = rdv(a, 4);  }",
            "L_71006019a0: c->x[8] = (uint64_t)(0x7101462000ULL);",
            "L_71006019a4: {  uint64_t a = c->x[8] + 1184ULL; c->v[2] = rdv(a, 4);  }",
            "L_71006019a8: c->x[8] = (uint64_t)(0x7101462000ULL);",
            "L_71006019ac: { float t = fnan32(c->v[0].f[0] + c->v[1].f[0]); vzero(&c->v[1]); c->v[1].f[0] = t; }",
            "L_71006019b0: fcmp(c, (double)c->v[0].f[0], (double)c->v[2].f[0]);",
            "L_71006019b4: { float t = fnan32(cond(c, 12) ? c->v[1].f[0] : c->v[0].f[0]); vzero(&c->v[0]); c->v[0].f[0] = t; }",
            "L_71006019b8: {  uint64_t a = c->x[8] + 1320ULL; c->v[1] = rdv(a, 4);  }",
            "L_71006019bc: c->x[8] = (uint64_t)(0x7101462000ULL);",
            "L_71006019c0: {  uint64_t a = c->x[19] + 1456ULL; wrv(a, &c->v[0], 4);  }",
            "}",
        ].into_iter().map(String::from).collect();
        patch_fs(&mut card, 0, 15, 4, 0x7100601998, true, None, None).unwrap();
        assert!(card[4].contains("(c->v[1].f[0] * recomps_fps_fs(c, 0x7100601998ULL, c->x[19] + 1456ULL))"));

        // Explicit step_reg + field_reg (Chapter Select Card rotation f_7100601da4 pattern)
        let mut rot: Vec<String> = vec![
            "void f_7100601da4(Ctx *c) {",
            "L_7100601ed0: { float t = fnan32(c->v[0].f[0] + c->v[1].f[0]); vzero(&c->v[9]); c->v[9].f[0] = t; }",
            "L_7100601edc: c->x[30] = 0x7100601ee0ULL; f_7100963a90(c);",
            "L_7100601ee0: {  uint64_t a = c->x[0] + 132ULL; wrv(a, &c->v[9], 4);  }",
            "}",
        ].into_iter().map(String::from).collect();
        patch_fs(&mut rot, 0, 4, 1, 0x7100601ed0, true, Some(1), Some(19)).unwrap();
        assert!(rot[1].contains("(c->v[1].f[0] * recomps_fps_fs(c, 0x7100601ed0ULL, c->x[19]))"));

        // issue #98: the magic drain of the summoned butterflies (gauge - table constant, the gauge at x9 + 0xa4ec)
        let mut fly: Vec<String> = vec![
            "void f_7100d90cc0(Ctx *c) {",
            "L_7100d90d98: {  uint64_t a = c->x[9] + ((uint64_t)c->x[10]); c->v[0] = rdv(a, 4);  }",
            "L_7100d90d9c: {  uint64_t a = c->x[8] + (((uint64_t)(uint32_t)c->x[11]) << 2); c->v[1] = rdv(a, 4);  }",
            "L_7100d90da8: { float t = fnan32(c->v[0].f[0] - c->v[1].f[0]); vzero(&c->v[0]); c->v[0].f[0] = t; }",
            "L_7100d90db8: {  uint64_t a = c->x[9] + ((uint64_t)c->x[10]); wrv(a, &c->v[0], 4);  }",
            "}",
        ].into_iter().map(String::from).collect();
        patch_fs(&mut fly, 0, 5, 3, 0x7100d90da8, true, Some(1), Some(9)).unwrap();
        assert!(fly[3].contains("fnan32(c->v[0].f[0] - (c->v[1].f[0] * recomps_fps_fs(c, 0x7100d90da8ULL, c->x[9])))"));
    }

    #[test]
    fn ach_live_patch_all_4_sites_and_idempotent() {
        for &(_, lab, store) in ACH_LIVE_SITES {
            let input = format!("L_{}: {}", lab, store);
            let out = patch_ach_live_line(lab, store, &input).unwrap();
            assert!(out.contains("recomps_ach_live_eval(c);"));
            assert_eq!(patch_ach_live_line(lab, store, &out).unwrap(), out);
        }
        assert!(patch_ach_live_line("7100d9440c", "{ wrong }", "L_7100d9440c: return;").is_err());
    }

    #[test]
    fn movie_timeout_hook_inserts_before_label() {
        let mut lines: Vec<String> = vec![
            "void f_7100b75dc0(Ctx *c) {",
            "L_7100b76284: { float t = fnan32((float)-1.0); vzero(&c->v[1]); c->v[1].f[0] = t; }",
            "L_7100b76288: { float t = fnan32(c->v[0].f[0] + c->v[1].f[0]); vzero(&c->v[0]); c->v[0].f[0] = t; }",
            "}",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        replace_once(
            &mut lines,
            "L_7100b76288: {",
            "if (recomps_movie_fix_on()) recomps_movie_timeout_step(c);\nL_7100b76288: {",
        )
        .unwrap();
        assert!(lines[2].starts_with("if (recomps_movie_fix_on()) recomps_movie_timeout_step(c);\nL_7100b76288: {"));
    }

    #[test]
    fn layout_clear_runs_after_the_count_is_loaded() {
        let mut lines = vec![LAYOUT_COUNT.to_string()];
        let hook = format!("{} recomps_layout_clear(c->x[8], (uint32_t)c->x[9]);", LAYOUT_COUNT);
        replace_once(&mut lines, LAYOUT_COUNT, &hook).unwrap();
        assert_eq!(lines[0], hook);
        assert!(replace_once(&mut ["L_7100b9f868: other;".to_string()], LAYOUT_COUNT, &hook).is_err());
    }

    #[test]
    fn cutscene_fps_hook_inserts_before_label() {
        let mut lines: Vec<String> = vec![
            "void f_71007b4788(Ctx *c) {",
            "  c->fn = 0x71007b4788ULL;",
            "L_71007b4788: (void)(adds32(c, (uint32_t)c->x[0], ~(uint32_t)1ULL, 1));",
            "}",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        replace_once(
            &mut lines,
            "L_71007b4788: (",
            "recomps_cutscene_fps_set(c);\nL_71007b4788: (",
        )
        .unwrap();
        assert!(lines[2].starts_with("recomps_cutscene_fps_set(c);\nL_71007b4788: ("));
    }

    #[test]
    fn pad_repeat_skips_count_and_test_when_no_frame_is_due() {
        let count = "c->x[8] = (uint32_t)((uint32_t)c->x[8] + 1ULL);";
        for (_, lab, base, end) in PAD_REPEAT_SITES {
            let mut lines = vec![format!("L_{lab}: {count}")];
            replace_once(&mut lines, &format!("L_{lab}: c->x[8] ="), &pad_repeat_hook(lab, base, end)).unwrap();
            assert_eq!(
                lines[0],
                format!("if (!recomps_fps_ci(c, 0x{lab}ULL, c->x[{base}] + 492ULL, (uint32_t)c->x[8], 1, 1)) goto L_{end};\nL_{lab}: {count}")
            );
        }
    }

    #[test]
    fn clock_min_hook_replaces_lower_clamp() {
        let mut lines: Vec<String> = vec![
            "void f_7100dd1d60(Ctx *c) {",
            "L_7100dd1e00: { float t = fnan32((float)1.0); vzero(&c->v[1]); c->v[1].f[0] = t; }",
            "L_7100dd1e14: c->x[8] = (uint32_t)(0U | 0x3f800000ULL);",
            "}",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        replace_once(
            &mut lines,
            "L_7100dd1e00: { float t = fnan32((float)1.0);",
            "L_7100dd1e00: { float t = fnan32(recomps_clock_min());",
        )
        .unwrap();
        replace_once(
            &mut lines,
            "L_7100dd1e14: c->x[8] = (uint32_t)(0U | 0x3f800000ULL);",
            "L_7100dd1e14: { float m = recomps_clock_min(); uint32_t b; memcpy(&b, &m, 4); c->x[8] = b; }",
        )
        .unwrap();
        assert!(lines[1].contains("fnan32(recomps_clock_min())"));
        assert!(lines[2].contains("float m = recomps_clock_min();"));
    }

    #[test]
    fn rebind_patch_all_7_sites_and_idempotent() {
        for &(_, lab, body, hook, after) in REBIND_SITES {
            let input = format!("L_{}: {}", lab, body);
            let out = patch_rebind_line(lab, body, hook, after, &input).unwrap();
            assert!(out.contains(hook));
            assert!(out.contains("/* [rebind] */"));
            if after {
                assert!(out.find(body).unwrap() < out.find(hook).unwrap());
            } else {
                assert!(out.find(hook).unwrap() < out.find(body).unwrap());
            }
            assert_eq!(patch_rebind_line(lab, body, hook, after, &out).unwrap(), out);
        }
        assert!(patch_rebind_line("7100bd1b14", "expected;", "hook();", false, "L_7100bd1b14: wrong;").is_err());
    }

    #[test]
    fn mouse_cam_patch_sites_and_idempotent() {
        for &(_, lab, body, hook, after) in MOUSE_CAM_SITES {
            let out = patch_hook_line(lab, body, hook, after, "mouse_cam", &format!("L_{}: {}", lab, body)).unwrap();
            assert_eq!(out, format!("L_{}: {} {}   /* [mouse_cam] */", lab, hook, body));
            assert_eq!(patch_hook_line(lab, body, hook, after, "mouse_cam", &out).unwrap(), out);
        }
    }

    /// the lifter's text with the flags in the function's locals (MRBUILD_NZCV_LOCAL, the default)
    #[test]
    fn flags_in_locals_forms() {
        assert!(match_br_gt("L_71006019c4: if (cond_f(&fl, 12)) goto L_71006019d0;"));
        assert!(match_br_gt("L_71006019c4: if (cond(c, 8)) goto L_71006019d0;"));
        assert!(!match_br_gt("L_71006019c4: if (cond_f(&fl, 0)) goto L_71006019d0;"));
        assert!(match_fcmp0("L_7100c8fb84: fcmp_f(&fl, (double)c->v[0].f[0], (double)0);", 0));
        assert!(!match_fcmp0("L_7100c8fb84: fcmp_f(&fl, (double)c->v[1].f[0], (double)0);", 0));

        let call = "c->x[30] = 0x7100991b1cULL; fl_out(c, &fl); f_7100969c90(c); fl_in(c, &fl);";
        let (_, lab, body, hook, after) = REBIND_SITES[0];
        let out = patch_rebind_line(lab, body, hook, after, &format!("L_{}: {}", lab, call)).unwrap();
        assert_eq!(out, format!("L_{}: {} recomps_rebind_pad(c);   /* [rebind] */", lab, call));
        assert_eq!(patch_rebind_line(lab, body, hook, after, &out).unwrap(), out);

        let persp_in = "L_7100db6314: c->x[30] = 0x7100db6318ULL; fl_out(c, &fl); f_7100da309c(c); fl_in(c, &fl);";
        let persp_out = patch_uw_line(UW_FOV_PERSP_LAB, persp_in).unwrap();
        assert_eq!(
            persp_out,
            "L_7100db6314: recomps_vert_plus_fov(c, 0); c->x[30] = 0x7100db6318ULL; fl_out(c, &fl); f_7100da309c(c); fl_in(c, &fl);   /* [uw_patch] */"
        );
        assert_eq!(patch_uw_line(UW_FOV_PERSP_LAB, &persp_out).unwrap(), persp_out);

        let mut lines: Vec<String> = vec![
            "void f_7100c8fa98(Ctx *c) {",
            "L_7100c8fa00: {  uint64_t a = c->x[19] + 8ULL; c->x[8] = (uint64_t)(rd32(a));  }",
            "L_7100c8fa04: c->x[8] = (uint32_t)(adds32_f(&fl, (uint32_t)c->x[8], ~(uint32_t)1ULL, 1));",
            "L_7100c8fa08: {  uint64_t a = c->x[19] + 8ULL; wr32(a, (uint32_t)c->x[8]);  }",
            "}",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        patch_int(&mut lines, 0, 3, 0x7100c8fa08).unwrap();
        assert!(lines[2].contains("adds32_f(&fl, (uint32_t)c->x[8], ~(uint32_t)recomps_fps_ci(c, 0x7100c8fa08ULL, c->x[19] + 8ULL, (uint32_t)c->x[8], 1, -1), 1)"));

        // issue #98: the Punch / Kick press windows of f_7100027754 (two counters loaded first, then stepped; the
        // second one sits at player + 0x1029c, an offset the game builds in a register)
        let mut pk: Vec<String> = vec![
            "void f_7100027754(Ctx *c) {",
            "L_7100027e30: c->x[9] = (uint32_t)(0x10000ULL);",
            "L_7100027e34: c->x[9] = (uint32_t)(((uint32_t)c->x[9] & ~0xffffULL) | 0x298ULL);",
            "L_7100027e38: c->x[8] = (uint32_t)(0x10000ULL);",
            "L_7100027e3c: c->x[8] = (uint32_t)(((uint32_t)c->x[8] & ~0xffffULL) | 0x29cULL);",
            "L_7100027e40: c->x[9] = (uint64_t)(c->x[19] + c->x[9]);",
            "L_7100027e44: {  uint64_t a = c->x[9] + 0ULL; c->x[10] = (uint64_t)(rd32(a));  }",
            "L_7100027e48: {  uint64_t a = c->x[19] + ((uint64_t)c->x[8]); c->x[8] = (uint64_t)(rd32(a));  }",
            "L_7100027e4c: c->x[10] = (uint32_t)(adds32_f(&fl, (uint32_t)c->x[10], ~(uint32_t)1ULL, 1));",
            "L_7100027e50: if (cond_f(&fl, 11)) goto L_7100027e58;",
            "L_7100027e54: {  uint64_t a = c->x[9] + 0ULL; wr32(a, (uint32_t)c->x[10]);  }",
            "L_7100027e58: c->x[8] = (uint32_t)(adds32_f(&fl, (uint32_t)c->x[8], ~(uint32_t)1ULL, 1));",
            "L_7100027e5c: if (cond_f(&fl, 11)) goto L_7100027e6c;",
            "L_7100027e60: c->x[9] = (uint32_t)(0x10000ULL);",
            "L_7100027e64: c->x[9] = (uint32_t)(((uint32_t)c->x[9] & ~0xffffULL) | 0x29cULL);",
            "L_7100027e68: {  uint64_t a = c->x[19] + ((uint64_t)c->x[9]); wr32(a, (uint32_t)c->x[8]);  }",
            "}",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        patch_int(&mut pk, 0, 10, 0x7100027e54).unwrap();
        patch_int(&mut pk, 0, 15, 0x7100027e68).unwrap();
        assert!(pk[8].contains("~(uint32_t)recomps_fps_ci(c, 0x7100027e54ULL, c->x[9] + 0ULL, (uint32_t)c->x[10], 1, -1), 1)"));
        assert!(pk[11].contains("~(uint32_t)recomps_fps_ci(c, 0x7100027e68ULL, c->x[19] + 66204ULL, (uint32_t)c->x[8], 1, -1), 1)"));
        // the offset register must be a known constant, and the value stepped must come from that field
        pk[14] = "L_7100027e64: c->x[9] = (uint64_t)(c->x[19] + c->x[9]);".to_string();
        assert!(patch_int(&mut pk, 0, 15, 0x7100027e68).is_err());
        pk[14] = "L_7100027e64: c->x[9] = (uint32_t)(((uint32_t)c->x[9] & ~0xffffULL) | 0x2a0ULL);".to_string();
        assert!(patch_int(&mut pk, 0, 15, 0x7100027e68).is_err());
    }

    #[test]
    fn func_range_skips_forward_declarations() {
        let lines: Vec<String> = vec![
            "#include \"runtime.h\"",
            "#include \"rt_ext.h\"",
            "void f_7100c8fa98(Ctx *c);",
            "",
            "void f_7100c8fa00(Ctx *c) {",
            "  f_7100c8fa98(c);",
            "}",
            "",
            "void f_7100c8fa98(Ctx *c) {",
            "  c->fn = 0x7100c8fa98ULL;",
            "  return;",
            "}",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        assert_eq!(func_range(&lines, "7100c8fa98").unwrap(), (8, 11));
    }

    #[test]
    fn evflt_teardown_and_reset_hooks() {
        let mut td: Vec<String> = vec![
            "L_7100e26d48: c->x[30] = 0x7100e26d4cULL; fl_out(c, &fl); f_71007b4788(c); fl_in(c, &fl);",
            "L_7100e26e1c: c->x[30] = 0x7100e26e20ULL; f_7100eb05fc(c);",
            "L_7100e26e28: c->x[30] = 0x7100e26e2cULL; f_7100985f7c(c);",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        guard_line(&mut td, "7100e26d48", "!recomps_evflt_other_cutscene(c->x[19])").unwrap();
        guard_line(&mut td, "7100e26e1c", "recomps_evflt_owns(c->x[19], c->x[0], 9316)").unwrap();
        guard_line(&mut td, "7100e26e28", "recomps_evflt_owns(c->x[19], c->x[0], 14096)").unwrap();
        assert_eq!(
            td[0],
            "L_7100e26d48: if (!recomps_evflt_other_cutscene(c->x[19])) { c->x[30] = 0x7100e26d4cULL; fl_out(c, &fl); f_71007b4788(c); fl_in(c, &fl); }"
        );
        assert_eq!(
            td[1],
            "L_7100e26e1c: if (recomps_evflt_owns(c->x[19], c->x[0], 9316)) { c->x[30] = 0x7100e26e20ULL; f_7100eb05fc(c); }"
        );
        assert_eq!(
            td[2],
            "L_7100e26e28: if (recomps_evflt_owns(c->x[19], c->x[0], 14096)) { c->x[30] = 0x7100e26e2cULL; f_7100985f7c(c); }"
        );
        let mut flt: Vec<String> = vec![
            "L_7100eb7834: c->x[30] = 0x7100eb7838ULL; fl_out(c, &fl); f_7100e1abd4(c); fl_in(c, &fl);",
            "L_7100eb7838: (void)(adds32_f(&fl, (uint32_t)c->x[0], ~(uint32_t)2ULL, 1));",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        replace_once(
            &mut flt,
            "L_7100eb7838: (",
            "if ((uint32_t)c->x[0] == 2 && !recomps_evflt_active()) c->x[0] = 1;\nL_7100eb7838: (",
        )
        .unwrap();
        assert!(flt[1].starts_with("if ((uint32_t)c->x[0] == 2 && !recomps_evflt_active()) c->x[0] = 1;\nL_7100eb7838: ("));
        let mut st: Vec<String> = vec![
            "L_7100e19e18: c->x[8] = (uint32_t)((uint32_t)c->x[8] & 0xfffffffdULL);",
            "L_7100e19ec8: c->x[8] = (uint32_t)((uint32_t)c->x[8] & 0xfffffffdULL);",
        ]
        .into_iter()
        .map(String::from)
        .collect();
        replace_once(
            &mut st,
            "L_7100e19e18: ",
            "if (recomps_evflt_defer_start(c->x[19])) goto L_7100e19e50;\nL_7100e19e18: ",
        )
        .unwrap();
        replace_once(
            &mut st,
            "L_7100e19ec8: ",
            "if (recomps_evflt_defer_start(c->x[19])) goto L_7100e19ef8;\nL_7100e19ec8: ",
        )
        .unwrap();
        assert!(st[0].starts_with("if (recomps_evflt_defer_start(c->x[19])) goto L_7100e19e50;\nL_7100e19e18: "));
        assert!(st[1].starts_with("if (recomps_evflt_defer_start(c->x[19])) goto L_7100e19ef8;\nL_7100e19ec8: "));
    }

    #[test]
    fn sf_gun_override_and_vis_hooks() {
        let a = "L_71000b3320: {  uint64_t a = c->x[24] + 0ULL; wr32(a, (uint32_t)c->x[8]);  }";
        let p = patch_sf_override_line("71000b3320", a).unwrap();
        assert_eq!(
            p,
            "L_71000b3320: {  uint64_t a = c->x[24] + 0ULL; wr32(a, recomps_sf_override(c->x[19], (uint32_t)c->x[8]));  }   /* [sf_gun] */"
        );
        // idempotent on already-patched line
        assert_eq!(patch_sf_override_line("71000b3320", &p).unwrap(), p);

        let b = "L_710004cb00: {  uint64_t a = c->x[19] + ((uint64_t)c->x[8]); wr32(a, (uint32_t)c->x[9]);  }";
        assert_eq!(
            patch_sf_override_line("710004cb00", b).unwrap(),
            "L_710004cb00: {  uint64_t a = c->x[19] + ((uint64_t)c->x[8]); wr32(a, recomps_sf_override(c->x[19], (uint32_t)c->x[9]));  }   /* [sf_gun] */"
        );
        // rejects zero store
        assert!(patch_sf_override_line(
            "710004ce5c",
            "L_710004ce5c: {  uint64_t a = c->x[19] + ((uint64_t)c->x[8]); wr32(a, 0U);  }"
        )
        .is_err());

        let vis = patch_hook_line(
            "710002e548",
            SF_HOOK_SITES[0].2,
            SF_HOOK_SITES[0].3,
            SF_HOOK_SITES[0].4,
            "sf_gun",
            "L_710002e548: {  uint64_t a = c->x[8] + 0ULL; c->x[8] = (uint64_t)(rd32(a));  }",
        )
        .unwrap();
        assert!(vis.contains("c->x[8] = recomps_sf_vis_mode(c->x[19], c->x[24], (uint32_t)c->x[8]);"));
        assert_eq!(
            patch_hook_line("710002e548", SF_HOOK_SITES[0].2, SF_HOOK_SITES[0].3, SF_HOOK_SITES[0].4, "sf_gun", &vis)
                .unwrap(),
            vis
        );
    }

    #[test]
    fn mash_patch_site_and_idempotent() {
        for &(_, lab, body, hook, after) in MASH_SITES {
            let out = patch_hook_line(lab, body, hook, after, "mash", &format!("L_{}: {}", lab, body)).unwrap();
            assert_eq!(out, format!("L_{}: {} {}   /* [mash] */", lab, hook, body));
            assert_eq!(patch_hook_line(lab, body, hook, after, "mash", &out).unwrap(), out);
        }
    }

    #[test]
    fn model_lod_patch_site_and_idempotent() {
        for &(_, lab, body, hook, after) in MODEL_LOD_SITES {
            let out = patch_hook_line(lab, body, hook, after, "model_lod", &format!("L_{}: {}", lab, body)).unwrap();
            assert_eq!(out, format!("L_{}: {} {}   /* [model_lod] */", lab, body, hook));
            assert_eq!(patch_hook_line(lab, body, hook, after, "model_lod", &out).unwrap(), out);
        }
        assert!(patch_hook_line(
            "7100953cec",
            MODEL_LOD_SITES[0].2,
            MODEL_LOD_SITES[0].3,
            MODEL_LOD_SITES[0].4,
            "model_lod",
            "L_7100953cec: return;",
        )
        .is_err());
    }
}
