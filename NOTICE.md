# Notices and attribution

Moon River (Bayonetta 2 Recompiled, https://github.com/Zexyen/Moon-River) combines [Affogato](https://github.com/Zexyen/Affogato)
with Bayonetta 2's port specifics, reverse-engineering findings, and ultrawide/high-FPS fixes from
[B2recomp](https://github.com/K0NL/B2recomp).

B2recomp (Bayonetta 2 Recompiled)
Copyright (C) 2026 K0NL (https://github.com/K0NL), and the ssbu-recomp authors for the parts `affogato/NOTICE.md` lists.

This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
version. This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for more
details. The full text is in `LICENSE`.

The runtime, the build tool and the launcher are Affogato, in `affogato/`. They come from B2recomp and
[ssbu-recomp](https://github.com/Denkishi/ssbu-recomp) (Denkishi), by way of
[Witch Time](https://github.com/Zexyen/Witch-Time), and carry code of other projects:
[`affogato/NOTICE.md`](affogato/NOTICE.md) lists all of it, the third-party components a release has in it, and the tools used.
The files in `games/bayonetta2` that started from B2recomp's or Affogato's are under the same licence.

| In this repository | Origin | Licence |
|---|---|---|
| `games/bayonetta2/runtime/third_party/rl_achievements/` | [Recomp Achievements](https://github.com/elripalda/RecompAchievements) SDK (commit `faf094a`, 2026-11-11), with its vendored [rcheevos](https://github.com/RetroAchievements/rcheevos) and [cJSON](https://github.com/DaveGamble/cJSON) | MIT (`games/bayonetta2/runtime/third_party/rl_achievements/LICENSE`) |
| `games/bayonetta2/launcher/ui/fonts/Marcellus-Regular.ttf`, and `games/bayonetta2/runtime/Marcellus-pcmenu.ttf` made from it | [Marcellus](https://fonts.google.com/specimen/Marcellus) | SIL Open Font License 1.1 (`OFL-Marcellus.txt` beside each) |

## Not included

No code, data, assets, icons, fonts, firmware or keys of Nintendo, PlatinumGames or SEGA, and nothing generated from
them. Names of SDK functions and addresses used for interoperability appear in comments and in
`games/bayonetta2/lifter/sdklift_roots.txt`. `games/bayonetta2/agbuild/mod.rs` holds SHA-256 hashes and sizes of the supported version's files, to
check a player's dump before building.
