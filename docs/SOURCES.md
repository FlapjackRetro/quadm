# QuadM — Logic Sources

As of 2026-11-14.

QuadM's logic is built from eight community sources: one apworld and one PopTracker pack per game.
The apworld is the primary logic source; the tracker pack is the cross-check and test oracle.

- Project folder: `C:\Users\Flynn\Documents\repos\quadm`
- Repo: <https://gitlab.seaofsimulation.org/root/quadm-randomizer>


## Required originals

Users supply all four originals; QuadM ships no game data and verifies each file on first run.
US versions only at first.

| Game | File | SHA-1 | Hash source |
| --- | --- | --- | --- |
| Super Metroid | `sm.smc` (US, unheadered) | `da957f0d63d14cb441d215462904c4fa8519c613` | [snesrev/sm](https://github.com/snesrev/sm) |
| Zero Mission | `mzm_us_baserom.gba` | `5de8536afe1f0078ee6fe1089f890e8c7aa0a6e8` | [metroidret/mzm](https://github.com/metroidret/mzm) |
| Metroid Fusion | `mf_us_baserom.gba` | `ca33f4348c2c05dd330d37b97e2c5a69531dfe87` | [metroidret/mf](https://github.com/metroidret/mf) |
| AM2R | `AM2R_11.zip` (official 1.1 release) | `b6b722a2b4fb366e6e94dfda869d369f4ad93cbc` | Recorded from the user's copy (2026-11-15); the AM2RLauncher accepts the same file |

## Sources

Versions are the copies analyzed on 2026-11-14. Licenses come from each package or repo; the two
PopTracker packs without one are assumed GPL-3.0, PopTracker's own license.

| Game | Kind | Source | Version analyzed | Authors | License |
| --- | --- | --- | --- | --- | --- |
| Super Metroid | apworld | [ArchipelagoMW/Archipelago](https://github.com/ArchipelagoMW/Archipelago/releases) (`worlds/sm`, VARIA logic) | Pinned to AP 0.6.8 (compiled .pyc only) | Archipelago / VARIA | MIT (AP core; VARIA upstream [RandomMetroidSolver](https://github.com/theonlydude/RandomMetroidSolver) also MIT) |
| Super Metroid | tracker | [Cyb3RGER/sm_ap_tracker](https://github.com/Cyb3RGER/sm_ap_tracker/releases) | 0.1.1.1 | Cyb3R | MIT |
| Zero Mission | apworld | [lilDavid/Archipelago-Metroid-Zero-Mission](https://github.com/lilDavid/Archipelago-Metroid-Zero-Mission/releases) | 0.5.3 (min AP 0.6.4) | lil David, NoiseCrush | MIT |
| Zero Mission | tracker | [ladybunne/MetroidZeroMission_PopTrackerPack](https://github.com/ladybunne/MetroidZeroMission_PopTrackerPack/releases) | 1.4.2 | Ladybunne | MIT (per repo) |
| Metroid Fusion | apworld | [StalledStorm/ArchipelagoMine](https://github.com/StalledStorm/ArchipelagoMine/releases) | 1.23.0, pinned (deps.lock `fusion-apworld`; bundles MARS patcher 0.18.1) | Not listed in manifest | GPL-3.0 |
| Metroid Fusion | tracker | [RunInAWeek/Metroid-Fusion-AP-Tracker](https://github.com/RunInAWeek/Metroid-Fusion-AP-Tracker/releases) | 1.0.9 | Run_In_A_Week, Crit Magnet | Assumed GPL-3.0 ([PopTracker's license](https://github.com/black-sliver/PopTracker)) |
| AM2R | apworld | [Ehseezed/Archipelago-Integration](https://github.com/Ehseezed/Archipelago-Integration/releases) | 1.4.6 (min AP 0.5.0) | Ehseezed, DodoBirby, rm_steele | MIT (repo root, inherited from Archipelago) |
| AM2R | tracker | [Ehseezed/AM2R-Tracker](https://github.com/Ehseezed/AM2R-Tracker/releases) | 1.2.1 | Ehseezed | Assumed GPL-3.0 (PopTracker's license) |

## Engine sources

The code QuadM's game modules and the AM2R sidecar build on. Licenses not yet checked.

| Game | Kind | Source | State | Role |
| --- | --- | --- | --- | --- |
| Super Metroid | PC port (C reimplementation) | [snesrev/sm](https://github.com/snesrev/sm) | Playable; early, buggy | Base of the Super Metroid module |
| Super Metroid | Disassembly | [InsaneFirebat/sm_disassembly](https://github.com/InsaneFirebat/sm_disassembly) | Relocatable, based on P.JBoy's bank logs | Reference for RAM, routines and patch points |
| Super Metroid | Disassembly | [strager/supermetroid](https://github.com/strager/supermetroid) | Not yet reviewed | Second disassembly reference |
| Zero Mission | Decomp | [metroidret/mzm](https://github.com/metroidret/mzm) | 2718/2721 functions (99.89%) | Base of the Zero Mission module |
| Metroid Fusion | Decomp | [metroidret/mf](https://github.com/metroidret/mf) | About 89% of functions; not shiftable | Base of the Fusion module, once shiftable |
| M1, M4 | Emulator core (v1) | [mgba-emu/mgba](https://github.com/mgba-emu/mgba) | Mature; MPL-2.0; recommended by the GBA reference randomizers | Runs Zero Mission and Fusion in v1 |
| M3 | Emulator core (v1) | [bsnes-emu/bsnes](https://github.com/bsnes-emu/bsnes) | Mature; GPL-3.0; v115 or later recommended for Super Metroid randomizers | Runs Super Metroid in v1 |
| AM2R | Launcher | [AM2R-Community-Developers/AM2RLauncher](https://github.com/AM2R-Community-Developers/AM2RLauncher/releases/latest) | 2.3.0 reviewed; GPL-3.0 | Reference for verifying and patching the user's 1.1 zip |
| AM2R | Patch data (Community Updates) | [AM2R-Community-Developers/AM2R-Autopatcher-Windows](https://github.com/AM2R-Community-Developers/AM2R-Autopatcher-Windows) | Commit `537a68fe` (Community Updates 1.5.5); GPL-3.0 | The AM2RLauncher's own patch source. Vanilla QuadM's AM2R (decision #14): sparse-fetched at setup, never bundled |
| AM2R | Mod (multiworld builds) | [AbyssalCreature/AM2R-Re-Splashed](https://github.com/AbyssalCreature/AM2R-Re-Splashed/releases?q=multiworld&expanded=true) | Not yet reviewed | Candidate game-side multiworld client for the AM2R sidecar |
| AM2R | Mod (multiworld) | [rm-steele/AM2R-Multisquared](https://github.com/rm-steele/AM2R-Multisquared/releases/latest) | 1.4.3 reviewed: AM2RLauncher profile (xdelta patches applied to the user's AM2R 1.1, Community Updates 1.5.5 base); runs a JSON-lines TCP server on 127.0.0.1:64197. License: AM2R Community Updates terms, all rights reserved, post-1.1 code not to be used outside AM2R-related projects without the authors' permission | Chosen AM2R client (decision #12): fetched at setup, never bundled; QuadM talks to it over TCP. QuadM's own patch runs on the installed game (decision #12, step 3), under tentative permission; no public release until approved |
| AM2R | Modding tool | [UnderminersTeam/UndertaleModTool](https://github.com/UnderminersTeam/UndertaleModTool/releases) | CLI 0.9.2.0; GPL-3.0 | Fetched at setup (pinned SHA-256) to apply QuadM's own AM2R patch (`patches/am2r/quadm.csx`) after Multisquared is installed |
| Hub | Ogg Vorbis decoder | [nothings/stb](https://github.com/nothings/stb) `stb_vorbis.c` | Commit `9600522d`; public domain / MIT | Decodes AM2R's music for the title screen (decision #15); sparse-fetched at setup, never bundled |

## Logic per game

Extraction order, easiest first: Fusion, Super Metroid, Zero Mission, AM2R.

| Game | Locations | Logic structure | Extraction approach | Tracker's role |
| --- | --- | --- | --- | --- |
| Metroid Fusion | 127 (24 major, 103 minor) | Class tree of regions, connections and about 98 `Requirement` classes; `Requirement.unpack()` flattens rules to item sets plus ammo and tank counts | Export `unpack()` output with a stub options object; only `data/items.py` imports Archipelago | Independent hand-written logic (251 rule strings, about 80 Lua helpers): a true cross-check |
| Super Metroid | 109 (100 items plus bosses), 93 access points | VARIA graph with weighted difficulty and 11 JSON presets | Trace rules with a recording object (101 of 109 traced on first try), expand helpers from the tracker's Lua | Full Lua port of VARIA: `logic.lua` defines about 139 helpers, `areas.lua` exits, `doors.json` door rando |
| Zero Mission | 109 entries, 85 named tricks | `all`/`any`/`Trick` combinators that become lambdas at import | Shim `all`, `any` and `Requirement` to build trees, then import `rules.py` and `tricks.py` | Lua translated from the apworld, same structure; adds `tricks.json` and option definitions |
| AM2R | 136 entries, about 40 regions | Hand-written lambdas and 8 helpers; coarse, with placeholder rules | Parse the Python AST or hand-port; consider Randovania's AM2R database for real logic | Plain item-name lists only; useful for location IDs and map positions |

## Open questions

- [x] Confirm which license the AM2R apworld repo's LICENSE file is
- [x] Decide QuadM's own license: GPL-3.0 (see DECISIONS.md #1)
- [x] Record the SHA-1 of the official AM2R 1.1 zip
- [ ] Check Randovania's AM2R database as the AM2R logic source, and its license
- [ ] Exclude tracker map images and other game graphics from anything QuadM ships
- [ ] Check licenses of the remaining engine sources (snesrev/sm, both disassemblies, both decomps, AM2R-Re-Splashed); AM2RLauncher (GPL-3.0) and Multisquared (AM2R CU terms) done
- [x] Ask the Multisquared authors for permission: tentative permission to develop a QuadM tweak (2026-11-15)
- [x] Multisquared's license covers a multi-game randomizer that includes AM2R (Lojemiru and
      TheyCallMeXander, rm-steele/AM2R-Multisquared issue #1, 2026-11-17; DECISIONS.md #34)
- [x] Release gate for the QuadM tweak: closed by the user on the strength of #34 (2026-11-17)

## Experimental Super Metroid MapRandomizer backend

The local backend uses [MapRandomizer revision dbeaac3](https://github.com/blkerby/MapRandomizer/tree/dbeaac351c4e758970c51db5951c11ac9299ca4c).
Its root MIT license credits maddo and kyleb (2023) and requires the copyright and permission
notices to accompany copies or substantial portions. QuadM retains the full notice, including
the upstream exception for subdirectories with their own licenses. [Upstream license](https://github.com/blkerby/MapRandomizer/blob/dbeaac351c4e758970c51db5951c11ac9299ca4c/LICENSE)

The MIT terms for that code are compatible with QuadM's GPLv3 license.
[GNU's GPLv3 compatibility guide](https://www.gnu.org/licenses/quick-guide-gplv3.pdf#page=4)

The pinned sm-json-data logic credits the A Link to the Past Randomizer and Super Metroid
Randomizer communities under CC BY 4.0. QuadM converts traversal results into local seed rules.
[sm-json-data attribution](https://github.com/vg-json-data/sm-json-data/blob/a642b828e54263c9dc2f623c6ea02a4a9adea296/LICENSE.md)

The lznint compression library by NobodyNada uses CC0 1.0. [lznint license](https://github.com/NobodyNada/lznint/blob/2005ae96bd5c600cbc5c62e042233443da06e233/LICENSE)

Copies of these notices ship in
`data/credits/licenses`. The Windows release downloads the pinned Mosaic archive directly from
upstream on first ROM creation, verifies its SHA-256 and installs the Vanilla base patches.
MapRandomizer's contributor credits appear in
QuadM's Super Metroid credits. [Upstream credits](https://maprando.com/about#credits)
