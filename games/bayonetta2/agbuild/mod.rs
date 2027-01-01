//! The game this checkout builds: what agbuild knows about one game only. The dump it accepts, the addresses the lifter
//! patches or sends to host functions (../runtime/game_shim_eh.c), and the runtime sources only this game needs.
//! affogato/tools/agbuild/src/main.rs includes this file as `crate::game`.
//!
//! Bayonetta 2 (Nintendo Switch, version 1.2 / update v131072).

use crate::lifter::Image;
use std::fs::File;
use std::io::{Read, Seek, SeekFrom};
use std::path::{Path, PathBuf};

#[path = "post_lift.rs"]
mod post_lift_impl;
#[path = "wiiu_textures.rs"]
pub mod wiiu_textures;

/// the folder under games/
pub const NAME: &str = "bayonetta2";

/// this game's own runtime sources (../runtime), built into the host runtime after the shared ones
pub const RUNTIME_SOURCES: &[&str] = &[
    "b2_imports.c", "b2_hooks.c",
    "prompts.c",
    "achievements.c",
    "third_party/rl_achievements/src/rl_achievements.c",
    "third_party/rl_achievements/third_party/cjson/cJSON.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_alloc.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_condition.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_condset.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_consoleinfo.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_format.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_lboard.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_memref.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_operand.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_richpresence.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_runtime.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_runtime_progress.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_trigger.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_typed_value.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_validate.c",
    "third_party/rl_achievements/third_party/rcheevos/src/runtime/rc_value.c",
    "third_party/rl_achievements/third_party/rcheevos/src/util/md5.c",
    "third_party/rl_achievements/third_party/rcheevos/src/util/rc_compat.c",
    "third_party/rl_achievements/third_party/rcheevos/src/util/rc_util.c",
    "third_party/rl_achievements/third_party/rcheevos/src/util/rc_version.c",
];
/// what the achievements library needs of the compiler
pub const RUNTIME_FLAGS: &[&str] = &[
    "-Ithird_party/rl_achievements/include",
    "-Ithird_party/rl_achievements/third_party/cjson",
    "-Ithird_party/rl_achievements/third_party/rcheevos/include",
    "-Ithird_party/rl_achievements/third_party/rcheevos/src",
    "-DRC_DISABLE_LUA",
];

/// data the game library exports to this game's own runtime sources, besides what every game has (affogato/runtime/game_shim_eh.h)
pub const EXPORTS: &[&str] = &[
    "game_presence",
    "game_rebind",
    "game_rebind_on",
    "game_dpad_weapons",
    "game_dpad_pair",
    "game_dpad_event",
    "game_lock_dodge",
    "game_ach_event",
    "game_in_play",
];

// ---- Bayonetta 2 version 1.2 (update v131072)
pub const DISPLAY_NAME: &str = "Bayonetta 2";
pub const UPDATE_LABEL: &str = "Update 1.2";
pub const VERSION: &str = "Bayonetta 2 version 1.2 (update v131072)";
/// Nintendo Switch Title IDs for Bayonetta 2 (base: 01007960049A0000, update: 01007960049A0800)
pub const TITLE_MASK: u64 = 0xFFFF_FFFF_FFFF_F000;
pub const TITLE_BASE_ID: u64 = 0x0100_7960_049A_0000;
pub const TITLE_UPDATE_ID: u64 = 0x0100_7960_049A_0800;
/// the dump's exefs files: name, size, sha256, NSO build id. The first is main
pub const EXEFS: &[(&str, u64, &str, Option<&str>)] = &[
    (
        "main",
        13166635,
        "95b2d654ec9d9fe391f1a5ad991bcb5c0d1ed97105dce46e4360dce1d8a3356e",
        Some("f19b2e01e1794f933a9720c1404bb6f600000000"),
    ),
    (
        "sdk",
        4181288,
        "2b8824ba37e7ea3e0b7cc9853e5f81b643334374ce3a92efb2a49ae040f77d09",
        Some("8ceabb1750539c3874cc9fab45cab335f784cc38"),
    ),
    (
        "subsdk0",
        6072185,
        "348d4bf6ca468fdabd455ed41bebb6b37b221c5c694cf2a7b4e81fc55feae779",
        Some("a82aa14c5d5a359ad04dc4eab9f5d5901315ee5e"),
    ),
    (
        "rtld",
        7099,
        "c2d9a6e220bf93bc8196b3ea58080f1cd88cf6820508bd9b10e76dc5bb79b92a",
        Some("4044eca5abc5055b1b0bb8b9babe1c9b524a4579"),
    ),
    (
        "main.npdm",
        1476,
        "4b9cbd4e3baf419381d70560cacea255b9c2e5726a82ba779f893e8a22aac702",
        None,
    ),
];
/// the files of EXEFS a dump must have
pub const REQUIRED: &[&str] = &["main", "sdk", "main.npdm"];
/// a few RomFS files checked one by one: path, size, sha256
pub const ROMFS_FILES: &[(&str, u64, &str)] = &[
    (
        "data006.cpk",
        24378176,
        "a6aaa3c1f036eba30011e758ae2b42cdcbb0045ad54ad6bea953ebbcc3e11ac7",
    ),
    (
        "data005.cpk",
        183508728,
        "ce8fb1b0a7cf2f698554f4f82ac00e8dc04e6afbfb82d6ecc8d296ef0dfa39ac",
    ),
    (
        "sound/WwiseInfo.wai",
        113996,
        "45461675e561ae8fa903467a953a53841b5c366b56e1b8b0b6ccdc044c4dd43f",
    ),
];
/// the whole RomFS: file count, bytes, sha256 of its manifest
pub const ROMFS_MANIFEST: (usize, u64, &str) = (
    1643,
    13480389777,
    "4d5e288d43f669353e483f279e325984544906c253d932863b649f8f681c340d",
);

/// this main is Bayonetta 2 (and not the small testdata stand-in ELF)
pub fn is_game(img: &[u8]) -> bool {
    img.len() > 0x1000000
}

/// game functions whose direct calls (BL) go to a host function instead: (address, name) calls h_<name>(Ctx *c)
pub const HOST_OVERRIDES: &[(i64, &str)] = &[];

/// this game's changes to the lifted C files (post_lift.rs)
pub fn post_lift(gen: &Path, log: &mut dyn FnMut(String)) -> Result<(), String> {
    post_lift_impl::post_lift(gen, log)
}

/// `agbuild wiiu-textures`: the texture pack from the player's own Wii U dump
pub fn command(args: &[String], repo: &Path) -> Option<Result<(), String>> {
    (args[0] == "wiiu-textures").then(|| wiiu_textures::main(&args[1..], repo))
}

/// `agbuild textures`: the pieces of the RomFS to look for BNTX textures in: file, offset, size. Here the members of data*.cpk
pub fn texture_pieces(romfs: &Path) -> Result<Vec<(PathBuf, u64, usize)>, String> {
    let mut work = Vec::new();
    for (p, _, _) in crate::textures::romfs_files(romfs)?.into_iter().filter(|(p, _, _)| p.extension().is_some_and(|e| e == "cpk")) {
        let err = |e: std::io::Error| format!("{}: {}", p.display(), e);
        let mut f = File::open(&p).map_err(err)?;
        let toc = wiiu_textures::read_cpk_toc(|off, sz| {
            let mut b = vec![0u8; sz];
            f.seek(SeekFrom::Start(off)).and_then(|_| f.read_exact(&mut b)).map_err(err)?;
            Ok(b)
        })?;
        work.extend(toc.values().map(|e| (p.clone(), e.file_offset, e.file_size)));
    }
    work.sort(); // disk order, and the same pack from the same dump
    Ok(work)
}

/// one piece of texture_pieces as read, unpacked (CRILAYLA)
pub fn texture_unpack(raw: Vec<u8>) -> Vec<u8> {
    wiiu_textures::crilayla_decompress(&raw).unwrap_or_default()
}

/// instruction patches of main, checked against the words the binary has (im.patches), and its frame counters
pub fn patches(im: &mut Image) -> Result<(), String> {
    if !im.game {
        return Ok(());
    }
    im.fps_counters = counters();
    Ok(())
}

/// ../lifter/fps_counters.txt: the store address of every site of main whose add counts the game time due
pub fn counters() -> std::collections::HashSet<i64> {
    include_str!("../lifter/fps_counters.txt")
        .lines()
        .filter_map(|l| l.split_whitespace().next())
        .filter(|w| !w.starts_with('#'))
        .map(|w| i64::from_str_radix(w, 16).expect("fps_counters.txt: a hex store address"))
        .collect()
}
