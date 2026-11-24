# QuadM — Architecture (draft)

Planning notes from 2026-11-14. Nothing here is built yet.

## Game engines

| Game | Base | State (Nov 2026) | Notes |
| --- | --- | --- | --- |
| Super Metroid | [snesrev/sm](https://github.com/snesrev/sm) C reimplementation | Playable, early and buggy | Still emulates SNES PPU/APU under the C code; reads assets from the user's ROM |
| Zero Mission | [metroidret/mzm](https://github.com/metroidret/mzm) decomp | 2718/2721 functions (99.89%) | Builds a matching GBA ROM; needs a PC layer (GBA PPU/sound, IRQ, DMA). See also MZM-Recomp / gbarecomp |
| Metroid Fusion | [metroidret/mf](https://github.com/metroidret/mf) decomp | ~89% functions, not shiftable | Blocked until the decomp is shiftable; shares engine heritage with MZM, so one GBA layer can serve both |
| AM2R | Official 1.1 + YAMS-style patching | GameMaker runtime | Cannot link into one binary; runs as a sidecar process |

## Implementation strategy

Adopted: custom C++/SDL hub with embedded emulator cores. See [DECISIONS.md](DECISIONS.md) #2 and #3.

### Rejected: rebuild in GameMaker

Bringing M1, M3 and M4 into GameMaker to sit beside AM2R is not feasible while keeping the original engines:

- GameMaker cannot run the decomps' C as game logic, so it would be a full remake of physics, AI and
  room data in GML.
- The user's AM2R 1.1 runs on the GameMaker Studio 1.4 runner. A modern GameMaker build would mean
  recompiling AM2R's project rebuilt from the user's `data.win`, the legally murkiest step available.
- AM2R is not a black box: `data.win` is GameMaker bytecode that UndertaleModTool decompiles to GML,
  which is how YAMS patches it. AM2R can be patched from outside without porting it.

### Chosen: hub frontend with emulator cores

QuadM is a small native C++/SDL frontend that:

- runs M1 and M4 in an embedded mGBA core, and M3 in an embedded bsnes core (v115 or later), the
  emulators the reference randomizers recommend;
- loads each user ROM with the vendored static patches (VARIA basepatch, MZM AP base patch, MARS) plus a
  per-seed C++ writer (see DECISIONS.md #3);
- runs AM2R as a child process, patched YAMS-style, with an IPC hook.

Why it fits v1:

- **Reuse**: the patchers already handle item placement, off-world item sprites and save handling.
  The four existing AP clients already define RAM addresses for items, checks and current room.
- **Hooks become memory access**: station ID, spawn override and inventory sync are reads and writes
  through the core, the way AP clients work over BizHawk and SNI today.
- **Fusion unblocked**: no need for a shiftable decomp; MARS already patches the ROM.
- **Accuracy**: the real game code runs, without early-port bugs.
- **One window**: the hub draws every core to the same surface. A switch is: save in-game, stop the core,
  show the hub map, start the next core with the spawn override. AM2R opens or resumes as a borderless
  window at the same position; the one less seamless transition.

### Module interface

Each game module exposes the same calls: load, run frame, read/write memory, save. A core-backed module
and a native-port module look identical to the hub, so native ports (snesrev/sm, decomp-based PC ports of
M1 and M4) can replace cores one game at a time for widescreen, high refresh and mods, with no change to
the hub, logic or Archipelago layer. Under this strategy the decomps become a phase-2 item.

### Path to v2: three PC ports plus AM2R

v2 rebases M1, M3 and M4 on native PC ports. AM2R stays the same child process in both versions.

What carries over:

- **M3**: snesrev/sm keeps the SNES RAM layout as a byte array, so v1's RAM addresses largely still apply.
- **M1, M4**: the decomps expose named globals and structs (Samus equipment, current room, save data);
  hooks become direct field access.
- **Rendering, audio, input**: the ports still produce a framebuffer and audio samples, so they draw
  into the hub window as a core does.

What does not carry over: **code patches**. Data patches (item placement) still work, since snesrev reads
room data from the ROM and the decomps build data from it. Code patches (MARS assembly, off-world item
display, AP receive-item hooks, VARIA ASM) must be re-implemented in each port's source. v2 is mostly
porting each patcher's code changes, one game at a time.

### v1 rules that keep v2 open

1. **No raw addresses in the hub.** The hub calls a semantic API: `give_item`, `get_inventory`,
   `on_location_checked`, `current_room`, `spawn_at_station`, `save`. Modules map these to RAM writes (v1)
   or struct access (v2).
2. **Seeds are data, applied by the module.** The hub passes a seed file; a v1 module patches the ROM
   from it, a v2 module reads it directly. The hub never handles patched ROMs.
3. **The hub owns video, audio and input** through a libretro-style callback API, so cores and native
   ports plug in alike.
4. **One plugin (DLL) per game.** The ports are full of global state, but only one game runs at a time,
   so load and unload per game.
5. **Saves are opaque to the hub.** The module owns the save format; the hub stores the blob plus
   metadata (return point, touched stations). A v2 module can migrate or replace v1 saves without
   hub changes.

v2 order: M3 first (closest), then M1, then M4 once its decomp is shiftable. Hub, logic and Archipelago
layers do not change.

### Core licenses

| Core | License | Fit with a GPL-3.0 QuadM |
| --- | --- | --- |
| mGBA | MPL-2.0 | Compatible |
| bsnes v115+ | GPL-3.0 | Compatible |

mGBA and bsnes v115+ are the emulators the reference randomizers recommend, so the v1 ROM patches are
already tested on them. Snes9x is not used (non-commercial license).

## Shape

- **Hub launcher**: one front end, one save/seed manager, one Archipelago client.
- **One module per game**: each game's global state isolated (separate library or DLL, prefixed symbols).
  The hub swaps games in and out.
- **AM2R sidecar**: separate process, talks to the hub over a local socket or shared file.
- **One item-grant interface**: every module only knows "give item X" and "location Y checked".
  Whether events come from a local seed file or an Archipelago server is the hub's job.
- **Shared inventory**: cross-game equivalence table (e.g. Morph Ball found in Zero Mission counts in Super Metroid).

Suggested phases: Super Metroid + Zero Mission first, add Fusion when its decomp is shiftable,
AM2R as a sidecar throughout.

## Randomization modes

Game labels follow series numbering: **M1** = Zero Mission, **M2** = AM2R, **M3** = Super Metroid,
**M4** = Fusion. Item names carry the label where copies exist, e.g. `Charge Beam (M1)`.

| Mode | Item placement | Logic needed | Build milestone it proves |
| --- | --- | --- | --- |
| Vanilla | All items in vanilla locations; all four games completed unrandomized | Beatability only | Hub, travel, saves |
| Single-world-pool | Each game's items shuffled only within its own checks, mimicking the reference randomizers | Each game's extracted logic as is | Extractors, checked against the reference randomizers and trackers |
| Multi-world-pool | All items shuffled across all four games; one copy per game, e.g. `Charge Beam (M1)` to `(M4)` | Four graphs joined at the hub; items act only in their own game | Cross-game fill and item delivery |
| Shared-majors | A named major found in any game activates it in every game that has it (Varia from M1 unlocks Varia in M2, M3, M4; Spazer from M2 also unlocks it in M3) | Equivalence table and rule renaming | Shared inventory |

QuadM is one Archipelago slot in every mode; the mode is a YAML option.

### Shared-majors rules

- **Duplicate copies are removed from the pool.** Only one copy of each shared major is placed. The
  checks it frees stay empty (empty pedestals): X checks per seed hold nothing.
- **Unique items** (no counterpart in another game, e.g. M4 keycards, M1 Power Grip, M3 Grapple and
  X-Ray, M2 Metroids) stay in the pool and are shuffled across all games, as in multi-world-pool.
- **Not shared**: missiles, super missiles and power bombs.
- **Missile activation**: M1, M2 and M3 enable missiles on the first missile pack. M4 alone needs
  Missile Data before collected missiles work, so Missile Data is a unique M4 item.
- **Per-game mechanics stay**: each game keeps its own rules for an item, e.g. M3's Plasma/Spazer
  exclusivity. The equivalence table records "activates X in game Y", not one shared behaviour.
- **M1 unknown items**: QuadM uses the AP tweak where they are not unknown; collecting one simply
  grants its power-up (Gravity Suit, Space Jump, Plasma Beam).

### Mode to-dos

- [x] Realistic logic across games: resolved by each randomizer's warp-to-start (DECISIONS.md
      #17), so a player trapped by a one-way path or an item in another game can always get home.
- [x] Change the hub's Select+Start menu shortcut: it collided with Super Metroid's warp-to-start
      (Start+Select+L+R). Now Esc (DECISIONS.md #39).
- [x] Seed record: a per-game randomized/vanilla flag (with the "any combination" to-do below),
      added before the first randomized seed so slot files never need migrating (DECISIONS.md #22).
- [x] Let the player play any combination of the four games: New Game turns games off
      (DECISIONS.md #40). The per-game vanilla choice below is still open.
- [ ] Let the player randomize any combination of the four games: a per-game choice of vanilla or
      randomized, so a seed can, for example, randomize Super Metroid and Fusion while Zero Mission
      and AM2R stay vanilla. Affects logic (vanilla games contribute fixed item locations), shared
      majors (which games' pools can mix), and which AM2R variant runs (DECISIONS.md #14).
- [ ] Hook Multisquared properly for randomized modes (DECISIONS.md #14): it never awards an item
      on pickup, only what its client sends back. The hub's link must turn each checked location
      the game reports into the seed's item and send it back (`{"cmd":"items"}` carries the full
      list of received item IDs each time), whether the item is AM2R's own, another QuadM game's
      (shared majors) or another Archipelago player's. Also: real placements instead of the
      stand-in, metroid count, trap seeds, and the vanilla-AM2R item table for rulings.
      Partial (DECISIONS.md #21): the link already answers with the items of the placement it sent.
- [~] Single-world-pool seeds: `quadm-seed` (src/fill.cpp) places each game's items in its own
      locations from `data/logic`, with an assumed fill and a verified playthrough, for all four
      games (Super Metroid's boss fights through `src/varia_bosses.cpp`, a port of VARIA's boss
      math checked against VARIA's own results). Seed writers (DECISIONS.md #3): Zero Mission,
      Super Metroid and Fusion done (`quadm-patch`, DECISIONS.md #18 to #20, byte-identical to
      the upstream patchers); still to do: AM2R replies, and the hub calling the writers when a
      slot is created; a swap step when the fill gets
      stuck (Fusion's two-location sphere 1 now just retries, around 20 attempts, 0.2 s).
- [~] Multi-world-pool seeds (DECISIONS.md #29, #30): fill, all four writers and delivery done;
      playtest next.
- [x] ~~A toggle that makes unique items local-only~~: dropped (DECISIONS.md #54)
- [x] Decide whether Energy Tanks are shared or per game: per game (DECISIONS.md #41)
- [x] Rule on near-matches (DECISIONS.md #41): Wide Beam is Spazer, Bomb Data is Bombs; Power Bomb
      Data, Missile Data and Ice Missile stay unique to Fusion
- [~] Shared-majors seeds (DECISIONS.md #41): fill, seed file, delivery, writers and hub done;
      playtest next.

## Moving between games

A hub map shows the four worlds: Super Metroid's Zebes, Zero Mission's Zebes, SR388 and the BSL station.
The player picks a destination there and the hub loads that game.

### Travel modes

Every game keeps one **return point**: where Samus spawns on next entry. The modes differ only in where
you may leave from and which return points you may pick.

| Mode | Leave from | Return to |
| --- | --- | --- |
| Realistic | Samus's ship only | Always the ship |
| Permissive | Any save station | The station you left from |
| Speed | Any save station | Any station already touched, in any game; doubles as fast travel within one game |

The travel mode is stored in the slot's seed record and can change mid-seed between Realistic and
Permissive when the seed's logic allows it; Speed is fixed per seed (DECISIONS.md #16).

### Hooks per game module

1. **Travel prompt**: a "Travel" option added to the save menu at stations and the ship. Saving first means
   the game's own save file already holds the return point.
2. **Station ID on save**: record which station was used; add it to that game's touched list.
3. **Spawn override on load**: write the chosen station into the save data before loading. Super Metroid
   stores area plus load-station index (the field practice hacks use to warp). The GBA games and AM2R need
   the equivalent field found (decomps, YAMS).
4. **Inventory sync on entry**: write the shared inventory into the game's equipment through the
   item-equivalence table. Open: whether energy and ammo are shared or per game.

AM2R implements all four over the sidecar IPC.

### Travel points (Realistic)

| Game | Ship | Issue |
| --- | --- | --- |
| Super Metroid | Landing Site; ship is a save point | None |
| AM2R | Surface landing site; ship is a save point | None |
| Zero Mission | Save station near the starting room, Brinstar (DECISIONS.md #11) | Crateria is gated early; the nearby save station needs only Morph Ball (vanilla first item). This also sidesteps the ship being shot down after Mother Brain |
| Metroid Fusion | Ship, Main Deck docking bay | None: confirmed reachable from the start and works as a save station |

In all games, block travel during escape timers and scripted sequences (Ceres, the Zebes escapes,
Fusion's ending). Saves are mostly unavailable then anyway; the hook should still check.

### Logic impact

- **Realistic**: each game has one hub entrance, at its ship. Simplest graph.
- **Speed**: each save station gets a hub edge requiring that station to be reachable. Reachability only
  grows, so the fill handles it cleanly. In-game fast travel is the same edge.
- **Permissive**: the return point changes during play, so logic must not rely on it. Generate with
  Realistic logic; Permissive is a convenience on top.
- In Permissive and Speed the hub doubles as an escape from stations you can't leave on foot. Consider a
  "return to ship" option in Realistic to prevent softlocks.

### Hub map rendering

Draw the four maps from the user's own files at first run (Super Metroid's map tiles from its ROM, the GBA
maps from theirs, AM2R's from `data.win`); never ship map images. Clickable spots: the ship and touched
stations. The hub can also show per-game completion and Archipelago hints.

### Build order

1. Realistic: one spawn per game, no override.
2. Permissive: native save plus the travel prompt.
3. Speed: spawn override and touched lists in all four games.

## UI design (deferred)

Intent (DECISIONS.md #9): the title screen, main menu and hub screen are built mostly from the four
games' own assets, extracted at runtime from the user's files through an asset manifest. Until the hub
flow works, every screen uses plain placeholders; no graphic design yet.

Screens to design later:

- [ ] Title screen
- [ ] Main menu (new game, continue, mode and travel settings, Archipelago connect)
- [ ] Hub screen (the four maps, also drawn from the user's files)
- [ ] First-run setup (original QuadM art only, since no game assets are extracted yet)

Nothing committed contains game graphics: no logos, characters or ripped sprites.

## Unified save slots (to do)

- [~] All four games have three save slots. Abstract them into **frontend save slots** handled by
      the hub: frontend slot 1 always loads slot 1 in M1, M2, M3 and M4, slot 2 loads slot 2
      everywhere, and so on. The player picks a slot once, in the hub, instead of in each game's
      file-select screen.
      *Started (DECISIONS.md #15):* QuadM's title screen has New Game / Load Game over three
      slots, with per-file snapshots. Still to do: entering a game with no snapshot for file N
      lands on its title screen, where the player picks file N themselves.
- [ ] Once the hub tracks a QuadM save (a whole run across the four games, equivalent to a seed),
      file each game's resume snapshot (DECISIONS.md #13) under that save and load it automatically
      whenever that save is opened. Today snapshots are one per game, kept beside its save file,
      and used only while that save file is unchanged.
- [ ] Resume where the player left off: when a player quits QuadM in the middle of a seed and
      relaunches later, the hub checks the four games' save files and starts the game they quit
      from, most likely the one whose save was written last, instead of opening the menu. Today
      the hub starts the first configured game (or `--start`).

Notes:

- Each module needs hooks to select its game's slot N directly (skip or auto-drive the in-game
  file select) and to create a new file in that slot.
- In-game menus still need handling where they hold settings: in-game controller remapping
  (M2, M3) and difficulty selection (M1). Either keep those menus reachable or surface the
  settings in the frontend and write them into the game.
- Fits v1 rule 5: the hub stores which frontend slot is active; each game's save data stays opaque.

## Quality-of-life patches (to explore)

- [ ] Survey QoL options in the reference randomizers and other ROM hacks, and decide which QuadM
      offers as toggles. Examples: faster elevators and doors, suppressed or skippable cutscenes,
      shorter item-get fanfares, skipped intros.

- [ ] Normalize volume across the four games: switching from M2 to M1 is jarring because M1 is
      much louder. Options: a per-game gain in the hub for the emulated games (applied to the
      audio stream; SDL_SetAudioStreamGain), matched against AM2R's own music/sound volume
      settings (applied through the boot file and QuadM's patch, like the display settings), with defaults measured once
      (e.g. loudness of each title screen or first area) and a user setting on top.
      Observed by ear (2026-11-15): M4 and M1 loudest, M3 slightly quieter, M2 quietest by a
      clear margin. So the emulated games come down toward AM2R rather than AM2R going up.
      First pass done: per-game hub volume in `games.cfg` (tentative defaults by ear: M1 0.3, M3 0.4, M4 0.3);
      a user-facing setting in Options and the in-game menu (DECISIONS.md #37); still to do: measured defaults, AM2R's own volume settings.

Candidate sources: VARIA (Super Metroid), MARS (Fusion), the Zero Mission AP patch, and YAMS (AM2R).
Each QoL change would ship as a vendored static patch enabled by a seed option (DECISIONS.md #3),
checked against the upstream patcher like any other patch.

## Offline vs Archipelago

One logic source of truth, two options:

1. **Offline = one-player Archipelago game**: bundle the apworld, generate locally, all items local. Least work; ships Python/AP.
2. **Logic as data**: regions, locations and rules in JSON/YAML, read by a small fill in the hub and by the apworld. More work; self-contained offline mode.

Option 2 is adopted (DECISIONS.md #3): offline seeds come from a C++ fill over logic data. A candidate rule syntax is PopTracker's (alternatives as a list, commas for AND,
`$helper|arg`, `@Region` reachability): all four tracker packs already use it, so a combined QuadM tracker pack comes almost free.

## Logic extraction

See [SOURCES.md](SOURCES.md) for per-game structure. Plan:

1. One extractor per apworld, all writing one common JSON schema.
2. Diff each extractor's location count against the game's real count.
3. Use each game's PopTracker pack as a test oracle: same inventory in, compare reachability.
4. Hand-review cross-game item equivalences (Fusion's data downloads and keycards, MZM's unknown items and Metroid DNA, AM2R's Metroids).
5. Normalize difficulty: VARIA uses weighted difficulty numbers; MZM and Fusion use on/off tricks.
   The schema needs a difficulty field per node, or a mapping of VARIA numbers to tiers.

Findings so far:

- **Fusion**: done (`tools/logic/extract_fusion.py`, output `data/logic/m4.json`). Upstream's own
  `Requirement.unpack()` gives the item/ammo alternatives; the extractor applies `LogicObject`'s
  option scaling. 101 regions, 319 exits, 126 item locations, 2 events; `check_fusion.py` matches
  upstream's `logic_rule` on every connection and location. The apworld source still needs
  pinning in deps.lock.
- **Super Metroid**: done (`tools/logic/extract_sm.py`, output `data/logic/m3.json`). VARIA's rules
  run unchanged against a concolic oracle (`smconcolic.py`); cached helpers become named
  sub-rules per difficulty, boss fights stay native leaves, run in C++ by `src/varia_bosses.cpp`
  (a port of VARIA's boss math, tested against `m3_native_vectors.json`). 191 regions (access points plus one per location), 109 locations, 307 helper rules;
  `check_sm.py` matches VARIA on 421 rules (one rule deliberately stricter, see LOGIC_FORMAT.md).
  Ammo keeps VARIA's random 3:2:1 split per seed (`items.random_fill`, DECISIONS.md #17).
- **Zero Mission**: done (`tools/logic/extract_mzm.py`, output `data/logic/m1.json`, format in
  [LOGIC_FORMAT.md](LOGIC_FORMAT.md)). `logic.py`'s `Requirement`, `all` and `any` are swapped for
  tree builders before import and every rule lambda is evaluated once against a symbolic state, so
  options fold away. 46 regions, 101 item locations, 7 events; `check_mzm.py` matches the unmodified
  rules on 5000 random inventories.
- **AM2R**: done (`tools/logic/extract_am2r.py`, output `data/logic/m2.json`) from the AM2R apworld
  Multisquared plays against (1.4.6), default options: Metroids are locations, A6 stays vanilla.
  Rules are small lambdas, run against the same concolic oracle; `check_am2r.py` matches all 230.
  QuadM adds the game's Metroid count (46) to the Deep Caves entrance and the goal, which the
  apworld leaves to the game. The apworld source still needs pinning in deps.lock.
