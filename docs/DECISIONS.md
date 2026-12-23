# QuadM — Decisions

Settled decisions, newest first. Open questions live in [SOURCES.md](SOURCES.md) and [ARCHITECTURE.md](ARCHITECTURE.md).

| # | Date | Decision | Rationale |
| --- | --- | --- | --- |
| 12 | 2026-11-15 | **AM2R client: Multisquared.** Never bundled: setup downloads the pinned release from GitHub (deps.lock) and installs it onto the user's own AM2R 1.1. QuadM runs it as a separate process and talks to it over its TCP protocol (127.0.0.1:64197). **Tentative permission (2026-11-15) from the Multisquared authors to develop a QuadM tweak to it; QuadM must not be distributed on GitHub (or anywhere public) until they approve the tweak.** Gate closed 2026-11-17 (#34). | Closest match to the AM2R apworld (shared authors) and already proven by the user. Its license (AM2R Community Updates terms) reserves all rights and limits post-1.1 code to AM2R-related projects, so it is only fetched, never committed, and any change to it needs the authors' approval before release. |
| 11 | 2026-11-15 | **Each game has a travel point ("home"), usually its ship. M1's home is the save station near its starting room in Brinstar, reachable with only the Morph Ball** (the vanilla first item). v1 assumes Morph Ball stays vanilla; final design to be confirmed. | M1's Crateria (the ship) is gated behind early items; in cross-game modes those items may sit in other games, so a ship-only rule could softlock. The nearby save station needs only Morph Ball, and the MZM AP patch's warp to the starting room (L on the map screen) is a fallback route back. Opening ship access from the start (option B) stays a possible later change. |
| 10 | 2026-11-15 | **Input through SDL's gamepad API, bound by button position; console-faithful defaults only for now.** | One API covers XInput, DirectInput and HID on Windows and evdev on Linux. Positional binding makes Nintendo-layout pads (e.g. 8BitDo SN30) match the original consoles. Bindings sit in a table, so remapping and raw-joystick support can be added later. |
| 9 | 2026-11-15 | **UX is built mostly from the constituent games' own assets, extracted at runtime from the user's files.** Placeholders until then; no graphic design work yet. | Authentic look without distributing game data: the repo holds an asset manifest (locations and formats), never pixels. |
| 8 | 2026-11-15 | **Dependencies are fetched, not bundled**: setup scripts download pinned versions from GitHub (or the official source when not on GitHub) and verify checksums. | Keeps the repo free of third-party code; versions are exact and reproducible. ROMs, cores and AM2R rarely change, so pins are re-tested only when upstream releases. |
| 7 | 2026-11-15 | **Build: CMake with GCC on both platforms** (MinGW-w64 GCC via MSYS2 on Windows, system GCC on Linux). | One compiler family for Windows and Linux; bsnes historically builds with GCC/MinGW. |
| 6 | 2026-11-15 | **Cores load through the libretro API**, in-process, inside the custom C++/SDL hub. | Seamless single-window UX; mGBA and bsnes both ship libretro targets; the API maps onto the module interface and eases the v2 swap. |
| 5 | 2026-11-15 | **Platforms: Windows and Linux, both required.** | Both are first-class from the first commit; no platform-specific code in the hub. |
| 4 | 2026-11-15 | **v1 scope: Vanilla mode, Realistic travel.** First milestone: M3 and M1 switching at the ship. | Smallest build that proves hub, module interface, saves and switching; no logic or fill needed. |
| 3 | 2026-11-15 | **Seed patching: static patches plus C++ seed writers (approach B); upstream Python patchers as test oracle (approach A).** | No Python ships in QuadM. Seeds stay data applied by each module, which carries into v2. Byte-for-byte comparison against upstream output catches drift. |
| 2 | 2026-11-15 | **Hub frontend: custom C++/SDL.** Cores are loaded via the libretro API (see #6). | Full control over the hub map, game switching and presentation. |
| 1 | 2026-11-15 | **License: GPL-3.0.** | Compatible with every source: mGBA (MPL-2.0), bsnes (GPL-3.0), the Fusion apworld (GPL-3.0), YAMS (GPL-3.0) and the MIT sources. |

## 63. Version 0.4.0: the first externally playtestable release (2026-11-22)

- **The user**: QuadM's version becomes **0.4.0**, the first release meant for outside
  playtesters. Set in one place for the hub: CMakeLists.txt's `project(QuadM VERSION ...)`, which
  the hub, quadm-seed, seed files (`quadm_version`), the tracker pack and
  scripts/make-release.ps1 all take.
- **The apworld shares it**: tools/apworld/build.py's `WORLD_VERSION` is 0.4.0 too (it was 0.1.0)
  and is kept equal to QuadM's from now on, so a room's apworld and a player's hub can be matched
  by number.
- The other versions in the tree are upstream's (Archipelago, the community apworlds QuadM's
  logic comes from, Mbed TLS and the rest of deps.lock) and don't change with QuadM's.

## 62. Playing over Archipelago: the hub is the slot's client (2026-11-21)

- **Joining**: Load Game of an Archipelago slot joins its room first (the server and slot name
  kept in the slot's record, the password typed this run) and goes on to the game picker once
  connected. New Game > Archipelago now does the same straight after making the slot, so the
  slot is played at once, as with Local Play. The join screen offers Password, Connect and
  **Play offline**: checks are kept and sent when the connection comes up. A room playing
  another seed than the slot's is refused.
- **One connection per slot played** (`ap::Session`, src/archipelago.cpp), on its own thread:
  it reconnects after a drop (5 seconds after one that worked, else doubling to a minute) and,
  each time, sends every check it knows again (the server ignores repeats) and the goal if
  reached. Names come from the room's data package (GetDataPackage for QuadM), so the hub
  never has to know Archipelago's ids. Closing it never waits for a slow connect: its thread
  finishes on its own.
- **The ledger carries Archipelago's items** (src/delivery.h): an Archipelago slot's ledger also
  keeps what was received, in order: each check made here at once (so an item for one of the
  slot's own games doesn't wait for the server), then each item the server sends, by its
  Archipelago name and sender. A server item from one of the slot's own checks is counted once
  (it was received when checked); one from an own location the slot never checked (released or
  collected by the server) is received as sent. `delivery::owed` reads this list instead of the
  checks for such a slot, so every game's client, the tracker and the hints work unchanged. The
  list is append-only, as the clients that count what they were given need. The server's index
  is kept (`server_items`); a skipped index asks for the whole list again (Sync).
- **Messages**: an item from another player reads "received from <player>" (Zero Mission's
  message box; the others as their clients show items).
- **Goal**: every game of the slot finished sends CLIENT_GOAL. Release and collect are the
  server's (the seed says `release: off`).
- **The hint** (#36, #56) knows only this slot's own world. When nothing reachable there helps and
  the goals aren't all in reach, it says "Your next item is in another player's world. Wait for
  it, or ask the room with !hint." (the user, 2026-11-22: the small fix) instead of "everything you
  need" or, as offline, the earliest unreachable check. Asking the server (Archipelago's hints)
  is in TODO.md.
- **Restart this seed** keeps the room: the ledger empties, the server sends its items again
  (an empty ledger asks for the whole list) and every new check goes out as before.
- **Not yet**: another player's item is shown as the writers show any other game's: the
  Archipelago logo (progression or not) and "<item> (AP)"; naming the player is the writers'
  next step (TODO.md). The room's chat and item messages aren't shown in the hub; no DeathLink.

## 61. New Game > Archipelago: the hub downloads its seed from the room (2026-11-21)

- **The user**: New Game asks **Local Play or Archipelago** first, Local Play the default. For
  Archipelago the player gives the **server address and port** and QuadM downloads the seed
  (no patch file to fetch by hand). TLS through **Mbed TLS, pinned** (deps.lock, the 4.1.1
  release tarball, which carries TF-PSA-Crypto and the generated files GitHub's snapshots
  lack). Text is typed on the **keyboard for now**.
- **The seed travels as slot data**: the apworld's `fill_slot_data` returns `{"seed_format": 1,
  "seed": <the seed file>}`, the same document as the `.apquadm` file's seed.json (made once per
  slot, under a lock, since Archipelago calls the two from different threads). The `.apquadm`
  file stays, for a room's host and for testing.
- **Connecting** (src/archipelago.cpp over src/wsclient.cpp over src/netconn.cpp): an address
  without a scheme is tried as `wss://` then `ws://`, port 38281 when none is given (the
  server's default; archipelago.gg rooms give theirs). RoomInfo, then Connect as game "QuadM"
  (items_handling 7, slot_data asked for), then Connected or ConnectionRefused, whose reasons
  are put in words (wrong password, unknown slot name, slot of another game, version). 10
  seconds per step; the connection runs on its own thread and B cancels the wait. The seed
  is checked before it's offered: a mode this hub knows, every game's logic file at hand.
- **Certificates**: checked against the system's roots (the Windows certificate store; the
  first Linux CA bundle found) and the host name; a failure says why. Builds without Mbed TLS
  join `ws://` rooms only and say so on the screen.
- **Screens**: NewPlay (Local Play | Archipelago), ApConnect (Server, Slot name, Password,
  Connect), ApWorking, ApSeed (slot, player number, room, mode, each game and its preset;
  Continue), then the usual slot picker. Typing: A on a field, then Enter or Esc to finish, Tab
  for the next field, Ctrl+V to paste, a controller's A or B also finishes. The password shows
  as stars. The server and slot name are kept in `userdata/archipelago.cfg`; the password never is.
- **The slot**: its record (src/seed.h) gets `ap_server`, `ap_slot` and `ap_seed` (the room's
  seed name) beside the mode and games from the seed; the seed file, spoiler and ROMs are
  written as for a local seed (one shared function now). Until gameplay over Archipelago exists,
  Load Game refuses such a slot with a message rather than playing it offline.

## 60. quadm.apworld: QuadM as one Archipelago slot (2026-11-21)

- **The user's choices**: Archipelago offers **Multi-world pool and Shared majors only** (no
  Single-world pool there). Logic presets are **the same per-game presets as New Game**, same
  defaults. A seed reaches QuadM as a **patch file** (`.apquadm`) the hub opens into a new slot.
  Generation is tested here, in a harness from the pinned Archipelago 0.6.8 source.
- **One logic source** (ARCHITECTURE.md "Offline vs Archipelago", option 2): the apworld reads
  QuadM's own logic files (data/logic, packed into the apworld by tools/apworld/build.py), so a
  seed means the same online as offline. apworld/quadm/rules.py turns the rule trees into
  Archipelago access rules; Super Metroid's boss fights use a Python port of varia_bosses.cpp
  (varia_bosses.py), checked against VARIA's own results like the C++ one.
- **Options** (the YAML): Games (two or more, all randomized; the goal is beating every one),
  Mode, a logic preset per game (plus Zero Mission's bosses-required toggle), Zero Mission
  Morph Ball (its own spot, the default, or any game's sphere 1) and Freed Checks (empty, the
  default, or ammo), as New Game has them. Release is Archipelago's own (the seed file says
  `release: off`). Travel isn't an option: the fill's logic is always Realistic.
- **Items**: "Charge Beam (M1)" for a game's own (the offline spoiler's labels), "Varia Suit
  (Shared)" for a shared-majors group, "Nothing" for a freed check. 99 names in all: 84 game
  items, 14 groups, Nothing. The pool is built as the offline fill builds it (src/fill.cpp
  attempt_multi): shared majors keep the first game's copy (m1, m2, m3, m4 order); Super
  Metroid's random ammo drawn per seed; early items to sphere 1, Zero Mission's to its own
  checks (pre_fill) or, like the others, any QuadM game's (Archipelago's local early items).
  Rules ask for an item: progression (tanks and ammo with many copies skip balancing).
- **Locations and ids**: "Zero Mission - Brinstar Morph Ball"; ids are 0x51440000 + game x 1000 +
  the source apworld's location number mod 1000 (items: + 500 + index by name; groups as game 4).
- **The .apquadm file**: Archipelago's manifest plus `seed.json`, the offline seed file format
  (docs/LOGIC_FORMAT.md) with the placements, spheres and shared-majors table. New in it:
  another player's item is `{"game": "ap", "item", "player", "progression"}`, and an
  `archipelago` section (seed name, slot, player name). The writers and the hub don't read
  `.apquadm` files yet (TODO.md).
- **Tests** (tools/apworld/test_quadm.py): the boss port against VARIA's vectors; the compiled
  rules against QuadM's reference sweep (tools/logic/sweep.py) on random inventories for every
  preset (all agree; a planted mistake is caught); solo seeds in eight configurations checked
  with the reference sweep (every location and goal reachable, pools as the logic files say,
  Morph Ball where the option puts it, shared majors placed once); multiworlds with ChecksFinder
  and with a second QuadM slot. Archipelago's schema, pathspec and bsdiff4 are replaced by
  stand-ins (tools/apworld/harness) when not installed: generation doesn't use them.

## 59. Item tracker: PopTracker over UAT (2026-11-21)

- **The user**: an on-screen display of the items a player has, in a tracker like EmoTracker.
  EmoTracker reads emulator memory through its own connectors, which QuadM's built-in cores
  can't host; PopTracker (open source, Windows and Linux) takes variables from the game over
  UAT instead, so QuadM serves those. PopTracker for Archipelago seeds comes with Archipelago
  play.
- **UAT** (github.com/black-sliver/UAT, PROTOCOL.md; src/uat.cpp): the hub runs a WebSocket
  server on localhost (127.0.0.1 and [::1]) port 65399, or 44444 when that's taken. It sends
  Info on connect, every variable on Sync, and any variable that changes. No new dependency:
  the handshake's SHA-1 is rom_verify's, and the hub polls the sockets from its main loop.
- **Variables**: each item's code, such as `m3_hi_jump_boots` or `m1_missile_tank`, holds how
  many the game has; `shared_hi_jump` and the like hold the shared-majors groups; `layout` names
  the layout for the seed. The counts come from the checked locations (`delivery::owed`), so a
  parked or closed game still shows what it has. Only randomized games are tracked.
- **Every randomized seed records checks** (the user's choice): single-world seeds now keep the
  slot's ledger too, record-only. Items aren't granted (each game gives its own) and a finished
  game releases nothing. Hints stay pooled-only (#36, single-world hints parked).
- **Two layouts** (the user): single-world and multi-world pool get one grid per game, in two
  columns (the user, 2026-11-21): Zero Mission and Super Metroid; AM2R and Fusion. Shared
  majors get a "Shared majors" grid (each group once, only groups one of the seed's games has),
  then per game only what isn't shared, in three columns (the user, 2026-11-21): the shared
  grid; Zero Mission and Super Metroid; AM2R and Fusion. Only the seed's games appear (an empty
  column is left out): the pack has a layout per set of games, and the pack's script loads the
  one the hub names.
- **The pack** (the user's choice: built locally): data/tracker holds the scripts and items.json,
  which items each game shows and in what order (display only). The hub writes the full pack to
  `userdata/tracker/QuadM.zip` (the user: zipped, as PopTracker packs usually are; miniz, already
  pinned for the AM2R installer), with pictures from the sprite bank (each item's first frame, doubled
  to 32x32), whenever any of that changes. A shared group's picture is its member from the first
  game in items.json's `image_order` (Super Metroid, then Zero Mission, Fusion, AM2R). The pack
  never goes in the repo: its pictures come from the user's games.

## 58. Stand-in colours: colourful pixels matched by eye (2026-11-21)

- **The user**: Super Metroid's Super Missile stand-in in Fusion had an olive-yellow tip where SM's
  is yellow-green; the tip matters more than the body. Stand-in colours were picked by RGB distance,
  by which Fusion's olive (176,176,0) is nearer SM's tip (140,239,16) than its bright green
  (72,248,72), though it doesn't look it.
- **Now** (sprites.cpp `nearest`): a strongly coloured pixel (OKLab chroma above 0.15) takes the
  palette colour nearest in OKLab, a perceptual space; greys and darks keep the RGB choice, and the
  palette or CGRAM row a stand-in uses is still chosen by RGB error, so bodies and outlines don't
  change. This is for every fixed-palette stand-in: Fusion's and Super Metroid's (Zero Mission builds
  its own palette per stand-in). The user reviewed all 59 Fusion stand-ins: 19 shift slightly, all
  approved.
- **Exception**: SM's Speed Booster in Fusion. Its navy trim picks the common tank palette, which
  has no green, so its chevron stays yellow; the user chose the alternate palette instead (green
  chevron, grey trim). mf_patch.cpp `kAltPalette` lists such items by game and name.

## 57. Logic presets: AM2R Medium (default) and Hard (2026-11-21)

- **The user**: AM2R gets a difficulty picker after all, written by QuadM rather than taken from
  the apworld (which has one logic). **Hard** is today's logic, the apworld's own rules, and
  stays in m2.json so existing seeds keep their meaning. **Medium** is the new default
  (m2-medium.json): no hard tricks. It starts with The Tower; more areas may follow.
- Medium's Tower rules (the user's, read back and approved): Right Side of Tower nothing; After
  Tester 3 Power Bombs + 3 Energy Tanks + a Super Missile; Outside Reactor a Power Bomb; Patricia
  a Super + (Space Jump or Spider Ball); Variable "GUH" Space Jump or Spider Ball; Slagathor a
  Super + (Space Jump or Spider Ball) + (Bombs or 3 Power Bombs, for the way in); Anakin and
  Xander Space Jump + a Super; Beside Hydro Pipe Screw Attack; Mr.Sandman a Super + (Space Jump,
  or Hi Jump + Speed Booster); In the Ceiling 2 Power Bombs + (Space Jump or Spider Ball), or
  Spider Ball + Bombs; Dark Maze and After Dark Maze (Bombs or 4 Power Bombs, to beat it) +
  (Spider Ball or Space Jump, to get in); Plasma Beam 3 Power Bombs + 3 Energy Tanks + a Super
  and the Tester. The Geothermal checks stay as Hard.
- **How** (extract_am2r.py): PRESET_ADDITIONS are ANDed with the apworld's rule (so Medium is never
  easier there); PRESET_REPLACEMENTS replace it, where the user judged the apworld's requirement a
  hard trick (Patricia's Bombs) or a different wall (the maze, the ceiling). Both are listed in
  the file's `source.quadm_additions`. `extract_am2r.py <pkg> <out> [preset]` extracts;
  `--apply <m2.json> <out> medium` makes Medium from an extracted Hard file without the apworld
  (logically the same, though it can keep a redundant clause). `check_am2r.py ... [preset]`
  checks the rest against the apworld and the changed rules against the additions. Both files
  were extracted from am2r.apworld 1.4.6 (the pinned version, supplied by the user): Hard is the
  committed m2.json plus its preset tag; 230 rules x 5000 trials, 0 mismatched, for each preset.
  The C++ test checks the files load and that Xander needs its Super in Medium only.
- New Game: an AM2R logic screen (Medium, then Hard); `quadm-seed --m2-logic medium|hard`, default
  medium. For Archipelago play (next), quadm.apworld must carry the same rules for AM2R's slot.

## 56. The hint: reachable now, majors first, Metroids last (2026-11-21)

- **The user**: the hint has two phases. Early, the first copy of a game's expansions can be
  what holds progress up; late, AM2R's Metroids and Fusion's Infant Metroids hold up closing
  those games out. Early on, hint only the first copy of each expansion type (done once the game
  owns any copy, wherever it came from; Energy Tanks included, maybe two later) and no Metroids;
  late, add every missing Metroid back, earliest sphere first. The switch is per game (my
  proposal, the user's to try): a game's Metroids become hintable once, with every Metroid
  granted, its goal would be in reach, so they're all it still needs. Metroids never gate
  anything else (AM2R's 46 open its last area; kills are only checks).
- **How** (hint.cpp): each game's logic is swept with the items the player has received (the
  ledger's checks and what they held, shared majors included), so a hint is always reachable now.
  An item is only hinted if more of it gains its game something: a new location or the goal (so
  a game already able to finish doesn't keep getting hints, unless its items open locations that
  hold another game's). Earliest sphere first, in tiers: 1 a major (one of a kind in its game, not
  from Super Metroid's random filler, or a shared major); 2 the first copy of an expansion type;
  3 a Metroid in that game's late game; 4 another copy (stuck on a count, as Fusion's bosses
  wanting Energy Tanks). "Done" reads "You have everything you need: every goal is in reach."
  If logic and play disagree (nothing hintable is reachable), the earliest hintable item anyway.
- On a test seed the walk to the end is 131 hints, where the old rule took 404 (every copy of
  everything). `quadm-seed --hint` prints the tier.

## 55. Zero Mission's Morph Ball choice in the multi-world pool too (2026-11-20)

- **The user**: the Morph Ball screen from Shared majors (#41) is asked in the Multi-world pool
  as well, when Zero Mission is played: **Zero Mission's spot** (default, Brinstar Morph Ball,
  #33) or **any game's sphere 1**, with the same softlock warning. It comes after "when you
  finish a game" (#38). The seed file records it as before (`early_items`: `own_game_m1` /
  `anywhere`); this replaces #33's "no New Game option yet".

## 54. No local-only toggle for unique items (2026-11-20)

- **The user**: dropped. Unique items (Grapple, X-Ray, Fusion's keycards and the rest) are
  shuffled across the games in the pooled modes, with no option to keep them in their own game.

## 53. Zero Mission is always randomized unless every game is vanilla (2026-11-20)

- **The user**: QuadM will never offer a mode where Zero Mission is played unrandomized beside
  randomized games: either it is randomized itself, or every game is vanilla (Vanilla mode, which
  doesn't use the writers). So the Zero Mission writer's refusal of an unrandomized ZM is by design,
  not a gap, and is dropped from the to-dos. A game the player doesn't want randomized is left out
  at New Game (#40).

## 52. A controller chord for the hub menu (2026-11-20)

- **The user**: L + R + Down + B (the bottom button) held for two seconds opens the hub menu in
  an emulated game, a controller-only player's Esc (#39 left one to choose). The buttons are the
  player's RetroPad bindings; one hold opens it once, and the game sees the buttons meanwhile.
  In AM2R the hub doesn't read the controller; its menu opens through Travel at a save, as before.

## 51. Emulated games fill the window, sharp (2026-11-20)

- **The user** (at 5x the whole-multiple rule of #46 left wide borders: GBA 1440x960 and Super
  Metroid 1280x1120 in 1600x1200): fill the window in each game's own shape, kept sharp.
- Super Metroid is drawn at its TV shape, 4:3, so it fills a 4:3 window; the GBA games keep
  3:2 and fill the width with bars above and below (66 px each at 1600x1200).
- Sharp scaling: the frame is first enlarged by the smallest whole multiple at least as large
  as the target (nearest neighbour, into a render target), then drawn to the window with linear
  filtering. Every pixel comes out the same size; only the edges between pixels are blended, so
  there is no uneven-pixel shimmer when scrolling and no overall blur.

## 50. Logic presets: Fusion (2026-11-20)

- **The user**: Easy / Medium / Hard as proposed, with **Medium as New Game's default**:

  | Option | Easy | Medium (default) | Hard |
  |---|---|---|---|
  | WallJumpTrickDifficulty | none | beginner | advanced |
  | ShinesparkTrickDifficulty | none | beginner | advanced |
  | CombatDifficulty | beginner | advanced | expert |
  | PointOfNoReturnsInLogic | off | off | off |

  Combat difficulty also scales bosses' Missiles (×1.25 / ×1.1 / ×1) and, on expert, halves
  their Energy Tanks; the final boss asks for Plasma, Varia, Wide Beam, Super Missiles and 10
  Energy Tanks on Easy, Plasma, Varia and 6 on Medium, and only the base rule (Charge Beam,
  Missiles, 3 Energy Tanks, Space Jump or Hi-Jump) on Hard. Points of no return stay off in all
  three: inside one, Samus can't get back to her ship to travel. No goal toggle; everything else
  stays as in #17. The apworld's "expert" wall jumps and shinesparks are commented out upstream.
- **Files**: m4.json stays Easy (the logic before presets), so a seed that names m4.json keeps
  meaning what it was filled with; Medium is m4-medium.json, Hard m4-hard.json. randomize.cpp's
  `base_preset` is the preset in `<tag>.json` (Fusion easy; the default for the others).
  `quadm-seed --m4-logic easy|medium|hard`, default medium.
- Extracted by `extract_fusion.py <pkg> <out> [preset]` (Easy reproduces the old m4.json) and
  checked by `check_fusion.py <pkg> [trials] [preset]`: 5000 trials each, 0 mismatches.

## 49. Logic presets: Super Metroid's six VARIA presets (2026-11-20)

- **The user**: all six of VARIA's presets, so a future apworld PR maps one to one; the goal
  stays as it is (G4, #17). New Game's Super Metroid screen lists them easiest first with
  VARIA's own descriptions:

  | Preset | Tricks known | File |
  |---|---|---|
  | Newbie | 0 | m3-newbie.json |
  | Casual | 17 | m3-casual.json |
  | Regular (default: as before) | 30 | m3.json |
  | Veteran | 53 | m3-veteran.json |
  | Expert | 75 | m3-expert.json |
  | Master | 86 | m3-master.json |

  Every other setting stays as in #17; max difficulty stays hardcore for all six. Each preset
  also brings its own boss settings, so each file has its own `native` section and its own
  `<base>_native_vectors.json` for the C++ boss port.
- **Extraction**: `tools/logic/extract_sm.py <sm dir> <out> [preset]`, checked by
  `check_sm.py <sm dir> [trials] [preset]` (all six: 2000 trials, 0 mismatches; Wave Beam's
  stricter rule as before) and `sm_native_vectors.py ... [preset]`; regen.sh loops over the six.
  `quadm-seed --m3-logic newbie|casual|regular|veteran|expert|master`. The spoiler names it
  ("M3 logic: master").
- **Extractor fix found by Veteran's check**: VARIA's `canGrappleEscape` reads
  `InfiniteBombJump` in the knows of its access result and then shortens the hell run allowed
  (×0.7). The helper stubs returned no knows, so that exit was looser than VARIA. The
  `canInfiniteBombJump` stub now returns its knows (and extraction stops if two paths at one
  difficulty disagree on them). Regular's `m3.json` changes in that one exit
  (Crocomire Speedway Bottom → Grapple Escape); its boss vectors are unchanged.
- New Game: the logic screens come one per chosen game with presets (Zero Mission's, then Super
  Metroid's); the chosen preset reads "(chosen)".

## 48. Logic presets: Zero Mission first (2026-11-20)

- **The user**: difficulty presets chosen in New Game, one screen per chosen game after "choose
  the games" (a game left out skips its screen), the preset's description under the list. AM2R
  has no presets while its apworld has a single logic (since #57 QuadM writes its own Medium). Zero Mission first; agreed presets:

  | Option | Easy | Medium (default: as before) | Hard |
  |---|---|---|---|
  | LogicDifficulty | simple | normal | advanced |
  | CombatLogicDifficulty | relaxed | normal | normal |
  | IBJInLogic | none | none | horizontal_and_vertical |
  | HazardRuns | disabled | disabled | normal |
  | WallJumps | enabled_not_logical | enabled_not_logical | enabled |
  | TrickyShinesparks | off | off | on |

  Every other option stays as in #17 (Morph Ball early for Realistic travel, Normal in-game
  difficulty, Chozodia open, layout patches, Fully Powered Suit at the start). Minimal combat
  and minimal hazard runs are in no preset.
- **Plus a toggle, Bosses required**: the apworld's `goal: bosses`. Logic: Mecha Ridley also
  needs Mother Brain and the Chozo Ghost. ROM (write_seed_config): Chozodia's hatch lock 15
  waits for Mother Brain's death (event 0x27) and Chozodia gets 16 lock events. The intro reads
  "Exterminate all Metroid organisms and defeat Mother Brain."
- **One logic file per combination**, extracted from the apworld by tools/logic/extract_mzm.py
  (`[preset] [goal]`) and checked against it by check_mzm.py: m1.json (Medium, unchanged),
  m1-easy.json, m1-hard.json and each with -bosses. The seed records the file each game was filled
  with (`games.<tag>.logic.file`); the spoiler, hints and the writer read that one. The spoiler
  names it ("M1 logic: hard, bosses required"). `quadm-seed --m1-logic easy|medium|hard
  --m1-bosses`.
- New Game: the screen comes only in a randomized mode with Zero Mission chosen. A on a preset
  picks it and goes on; A on Bosses required switches it.

## 47. Menus on AM2R's 320x240 screen; Options in two columns (2026-11-20)

- **The user**: the menu text grew unevenly when the window was resized (the old text scale was
  the window width / 480, rounded down, so it jumped at some sizes and not others). Options in
  two columns, labels left-aligned and settings right-aligned. Chosen from three: lay the menus
  out on AM2R's own 320x240 screen and scale by the window's multiple (#46), so the layout is the
  same at every size and always crisp; the text is chunkier (40 characters a line).
- All of QuadM's own screens, the credits and the in-game overlays use that scale.
- Lists: the label on the left, its value right-aligned at the right margin, wrapping right-aligned
  when long. Screens whose notes are descriptions (New Game's mode, release, Morph Ball and freed
  checks; Install AM2R) show only the chosen row's, centred under the list. The logo is large on
  the title and main menu, small at the top of the others. Controls has key and controller
  columns; the controller test drawing is scaled to the narrower screen.
- Shortened to fit: volume bars of ten cells; Options' Controls "remap, test" and Install AM2R
  "both installed" / "randomized only" / "vanilla only" / "not installed"; New Game's AM2R row
  "install in Options" / "no Multisquared (Options)" / "no Community Updates".

## 46. Window size: whole multiples, and the two windows move together (2026-11-20)

- **The user**: whatever size the player picks, QuadM and AM2R are exactly the same size on the
  desktop and stack on top of each other; moving either one moves the other; sizes are clear
  multiples, so nothing smears or skews.
- **Options > Window size** (left/right): the multiples of AM2R's screen, 320x240 (426x240 with
  `--widescreen`), that fit the window's display with room for a title bar: 640x480 (2x),
  960x720 (3x), ... in real pixels. Saved in games.cfg (`window.scale=N`). A first start picks 3x
  at 100% display scale, more on a scaled display. The hub resizes at once (keeping its centre);
  AM2R takes the size the next time it starts (its scale is applied from the boot file, #14).
- **AM2R is started DPI-aware**: the hub sets Windows' `HighDpiAware` compatibility layer
  (`__COMPAT_LAYER`) for it, the same as "Override high DPI scaling: Application" in its
  properties. Without it, on a scaled display Windows stretched AM2R's window by the display scale
  (blurry at 125% and 150%). Its scale is now the hub's multiple, with no display-scale sums.
- **Moving**: while AM2R runs, every 50 ms the hub compares the two windows. If the hub moved since
  the last look, AM2R is centred on it; otherwise the hub (shown or hidden) goes to where AM2R is,
  so it reappears in place. Windows moves a window in a loop of its own while it is dragged, so the
  other one catches up when the drag ends. A parked AM2R is put back on the hub when resumed.
- **Emulated games** are drawn at the largest whole multiple of their own pixels that fits,
  centred (Super Metroid 256x224 x3 in 960x720, the GBA games 240x160 x4), with square pixels:
  Super Metroid is a little narrower than a TV's 4:3. *Replaced by #51.*

## 45. Either AM2R, or both; deps after installing (2026-11-19)

- **The user**: ask whether to install both AM2Rs (to save space), and grey AM2R out where its
  version isn't there.
- `quadm-install-am2r` started from Explorer asks: **both** (default), **randomized only**
  (Multisquared), or **vanilla only** (Community Updates). `--only` answers it from the command
  line; Options > Install AM2R asks the same on its own screen. A version not chosen is left as it
  is (delete `userdata\am2r` or `userdata\am2r-multiworld` to free its space).
- The hub counts AM2R as installed with either one. New Game greys AM2R out in a mode whose version
  is missing: Vanilla needs Community Updates, the other modes Multisquared.
- **After a good install** the installer removes what it downloaded that run (the zips, the
  unpacked Community Updates data) and its work folders. What stays in `deps\`: `src\` (the
  apworld files every new seed and the sprites read) and `tools\utmt\` (UndertaleModTool, for
  `quadm-sprites` when it redoes AM2R's sprites). Installing again downloads them again. A
  checkout's own downloads (setup's) are kept.

## 44. First run: ROMs found in QuadM's folder, sprites made by the hub (2026-11-19)

- **The user**: after unzipping a built QuadM and installing AM2R, one step: "add ROMs, generate
  sprites, launch QuadM".
- **ROMs**: the hub looks in its own folder, the folder above (build/ in a checkout), the current
  folder, and a `roms` folder in each, for `.sfc`/`.smc`/`.gba` files. A file whose SHA-1 is one
  of the three games' fills that game when it has no ROM (or its file is gone), and is saved to
  `games.cfg`. A ROM can also be **dropped on the window** on any title screen. Paths still work
  (`--m1`/`--m3`/`--m4`, games.cfg).
- **Sprites**: on start the hub compares `userdata/sprites/bank.json` with the ROMs it has (by
  SHA-1) and AM2R's Multisquared install; when the bank lacks one it runs `quadm-sprites` (beside
  the hub) behind a "please wait" screen with its last line of output, then shows the title.
  Games still without a ROM are named on the title screen.
- **Options > Install AM2R** runs `quadm-install-am2r` the same way (#43), with the AM2R 1.1 zip
  in QuadM's folder; it reinstalls when AM2R is already there.
- Helpers run with SDL's process API, without a console window; their output goes to the hub's
  log.

## 43. AM2R installs without MSYS2 (2026-11-19)

- **The user**: "ship a release of QuadM that does not require EVERYTHING, only the bare
  necessities, AM2R, and the ROMs". Rulings: one codebase for the release and the checkout; the
  patch data and UndertaleModTool are **downloaded at install time** (pinned, checked, never
  bundled); **Windows first** (Linux keeps `scripts/install-am2r.sh` for now); one path for
  players and developers.
- **`quadm-install-am2r`** (src/am2r_install.*, built by CMake) does what install-am2r.sh does:
  SHA-1 check of the AM2R 1.1 zip; extract with **miniz**; apply each variant's patches with
  **xdelta3**'s decoder, built in, with **liblzma** (xz) for their secondary compression; copy the
  variant's files; run QuadM's patch with the pinned UndertaleModTool CLI; the same
  `.quadm-installed` stamp, so an install either way counts for the other. Then `quadm-sprites`
  when ROMs are set. Downloads use the curl that ships with Windows 10 and 11, checked against
  deps.lock's SHA-256 (`src/sha256.*`).
- **Community Updates' patch data** has no release file: it comes from its repository's archive
  at the pinned commit. GitHub's archives are not byte-stable, so each file is checked against
  **`data/am2r/am2r-cu.sha256`** instead (committed; `scripts/setup.sh` rewrites it from the
  pinned checkout on Windows, so a bump shows up in `git diff`). A checkout's
  `deps/src/am2r-cu` is used when it matches.
- miniz (MIT), xdelta3 (GPL-2.0-or-later) and xz (0BSD; v5.6.4, after the backdoored 5.6.0/5.6.1)
  are pinned in deps.lock and fetched by setup, like the other built-in libraries.
- Started from Explorer, the tool finds QuadM's folder and the zip itself and keeps its window
  open at the end. `scripts/install-am2r.ps1` and `setup.sh` use it when it is built (without
  `--record`); MSYS2 is then only needed to build QuadM.

## 42. Restart a seed from Load Game (2026-11-19)

- **The user**: re-test inside the same seed without erasing the QuadM slot.
- Load Game > slot > **Restart this seed** (below the four games, when the slot has a save), then
  a confirmation that defaults to No. It erases the slot's progress the way New Game does (file N
  of the games the slot shares with others, their snapshots, the slot's own `saves/`, AM2R's
  saves and staged copies, `checks.json`), but keeps the seed record, seed file, spoiler and
  patched ROMs. Then the game list opens as after New Game, to choose where to start.
- Any mode: a Vanilla slot restarts as Vanilla.

## 41. Shared majors (2026-11-19)

The fourth mode (ARCHITECTURE.md "Shared-majors rules"): one pool across the games, as in the
multi-world pool, but a major found in any game counts in every game that has it.

- **The table** is `data/logic/shared_majors.json` (QuadM's own data). Shared in all four games:
  Bombs (Fusion's Bomb Data), Charge, Ice, Wave and Plasma Beams, Varia, Gravity, Hi-Jump, Space
  Jump, Speed Booster and Screw Attack. Spring Ball: AM2R and Super Metroid. Morph Ball: Zero
  Mission, Super Metroid and Fusion (AM2R starts with it). Everything else is unique and shuffled
  across the games as in the multi-world pool: Long Beam, Power Grip, Spider Ball, Grapple, X-Ray,
  Fusion's keycards, Missile/Super Missile/Power Bomb Data, Ice and Diffusion Missiles, Metroids.
- **Rulings, the user, 2026-11-19:**
  - **Energy Tanks are per game**, like ammo.
  - **Fusion's Wide Beam is Spazer**: one item, Spazer in AM2R and Super Metroid, Wide Beam in
    Fusion.
  - **Morph Ball is a New Game choice** (asked when Zero Mission is played): **Zero Mission's
    spot** (default, Brinstar Morph Ball, as #33) or **any game's sphere 1**, with a warning on
    screen: Zero Mission's travel point needs Morph Ball, so starting there without it, with it
    in another game, is a softlock in Realistic travel. Without Zero Mission it goes in any
    game's sphere 1. The seed file records it as `early_items` (`own_game_m1` / `anywhere`).
  - **Freed checks are a New Game choice**: **Empty** (default; they hold Nothing) or **Extra
    ammo** (that game's Missile, Super Missile or Power Bomb packs, weighted by its own pool).
- **Fill** (`fill::World::shared`): only the first member present (tag order) is placed; the
  others leave the pool. Collecting it gives every member to its own game, in the assumed fill,
  the reachability sweep and the playthrough check. A group with one member present is an
  ordinary item. Multi-world seeds are unchanged (checked: same placements for the same seed).
- **Seed file**: mode `shared_majors`, `shared_majors` (each group's members present, by their
  own names), `freed_checks` (`empty` / `ammo`). A placement of a shared major is written as the
  game's own member when it has one (so it is the game's native item), else as the placed copy;
  both carry `"shared": <group>`. An empty check is `{"game": "none", "item": "Nothing"}`.
- **Delivery**: a shared major found anywhere is owed to every game in its group, by its own name
  (`delivery::owed`). The clients grant it as any other item from another game.
- **Writers**: a shared major is native where the game has it; elsewhere it is another game's
  item, as in the multi-world pool. Nothing is Zero Mission's own Nothing item, and another
  game's item named "Nothing" (no label) in the others. No byte-identical path changes.
- **Hub**: Shared majors is selectable. New Game: mode, games (two or more), when you finish a
  game (#38), Morph Ball (with Zero Mission), freed checks, slot. The hint treats a shared major
  as useful while any game in its group still needs it.
- `quadm-seed --shared [--freed-ammo] [--early-anywhere]`.

## 40. New Game picks which games to play (2026-11-19)

- **The user**: a player can turn any of the four games off at New Game and play only the ones
  they choose, in any combination. Chosen 2026-11-19:
  - **Off means not played**: the game is in no pool, has no locations, items or goal, and isn't
    offered in Load Game or the hub menu. (Not the same as the per-game vanilla flag, #22, which
    still has no screen.)
  - **Every mode** gets the choice, Vanilla included.
  - **Multi-world pool needs two or more games**; the other modes need one.
  - **A screen after the mode**: four on/off rows and Continue. A game without its ROM (or AM2R
    not installed; Multisquared too in a randomized mode) starts off and can't be turned on.
- The seed record gets `games=` (the tags played; format 3). Records without it play all four, so
  no slot file needs migrating. An off game is never randomized.
- The seed file writes an off game as `{"randomized": false, "played": false}`; the spoiler log
  lists it under "Not played". Games in the seed file are now always in tag order (m1-m4).
- New Game still erases file N in all four games when a slot is reused: file N is shared, so a
  later playthrough that turns the game on doesn't inherit an old save.
- Delivery and the hint need no change: they only see the randomized games' placements.

## 39. The hub menu opens with Esc, not Select+Start (2026-11-19)

- Select+Start no longer opens the hub menu: Super Metroid's warp-to-start is
  Start+Select+L+R (#17), so the chord fired on the way to every warp.
- **Esc** opens and closes the hub menu in a game (it used to quit QuadM there); F1 still does.
  The menu's "Quit QuadM" row quits. On the title screens Esc is still "back".
- The menu is the one #36 and #37 call "the Select+Start menu" (hint, volume rows).
- For now a controller alone can't open it mid-game; travel at a game's home still offers it.
  A controller shortcut that no game uses is a later choice (TODO.md).

## 38. A finished game releases its remaining items (2026-11-18)

- **The user**: an option for the player: when they finish a game, its remaining checks go to the
  unfinished games; otherwise they'd have to keep playing a finished game for another game's item.
  Chosen at New Game, per seed; on by default.
- New Game > Multi-world pool asks "when you finish a game": **Release** (default) or **Keep**.
  The seed file records it (`"release": "on_goal"` or `"off"`) and the spoiler log shows it.
  Seeds from before the setting (slot 3's) release. `quadm-seed --multi --no-release` for Keep.
- Finished means the goal as each game's AP client reports it: Zero Mission's Chozodia escape
  cutscene or credits (main game mode 7 or 8), Super Metroid's ending (game state $0998 = 0x26 or
  0x27), Fusion's credits (game mode 0x0B), AM2R's `GameCompleted` from the link.
- On finishing, the slot's ledger (#30) lists the game as finished (`"finished"` in checks.json).
  With Release, every unchecked location of that game is added to the ledger as if checked, so
  the other games are owed what it held and receive it the next time they run, through the usual
  delivery. The finished game is granted nothing more.
- The next-item hint (#36) never points at an item for a finished game: no other game needs it.
  With Keep it may still point into a finished game, for another game's item.

## 37. Game volume in the menus, 0-1 in 5% steps (2026-11-18)

- **The user**: a volume control for the three emulated games in Options and in the in-game
  menu, 0 to 1 in 0.05 steps: at 1 they were far louder than AM2R.
- Options (title menu) and the Select+Start menu have a row per game (Zero Mission, Super
  Metroid, Fusion); Left/Right moves it a step. The running game's level changes at once (SDL
  stream gain); the others use theirs when next loaded. Each change rewrites `games.cfg`
  (`m1.volume=0.3`), which can still be edited by hand; values above 1 are read as 1.
- AM2R plays its own sound, so its level stays in its own settings.

## 36. A next-item hint in the hub menu (2026-11-18)

- **The user**: keep it very simple, from what the seed already knows; both a soft and a full hint.
- For a multi-world pool slot, the Select+Start menu has "Hint: next item". The first press shows
  the soft hint (game and area: "Something important in Super Metroid: Wrecked Ship."), the second
  the item and its exact location. Reopening the menu starts at the soft hint again.
- The hint is the earliest sphere of the seed's playthrough (`spheres`, the spoiler's order) that
  still has a progression item at a location the slot's ledger hasn't checked. Within that sphere a
  major item (one of a kind in its game's pool, or an early item) comes before an expansion
  ("An expansion you need in ..."). Always reachable: everything the earlier spheres hold has been
  checked, and that is all the fill needed to reach this sphere. The earliest *major* item across
  all spheres could point past ammo the logic still needs, so it is not used.
- Areas: Zero Mission and Fusion from the location's name, AM2R from its name or its logic region,
  Super Metroid from VARIA's GraphArea (the "hint" of each location region in m3.json).
- `quadm-seed --from SEEDFILE --hint CHECKS.json` prints the hint for a slot (src/hint.cpp).
- Only multi-world pool slots keep a ledger (#30), so single-world slots have no hint yet.

## 35. A spoiler log for every seed (2026-11-17)

- **The user**: every New Game writes `userdata/slots/slotN.spoiler.txt` next to the seed file
  (and erasing the slot removes it): the seed, mode, early-item rule, travel logic, QuadM version
  and games; the playthrough sphere by sphere, progression items only (each game's logic says
  which items its rules use, so ammo counts); then every location, game by game. Multi-world
  items carry their label ("Morph Ball (M1)").
- `quadm-seed --out seed.json` writes `seed.spoiler.txt` beside it by default (2026-11-18;
  `--no-spoiler` skips it). `quadm-seed --spoiler FILE` names the file; `quadm-seed --from SEEDFILE --spoiler
  FILE` writes one for an existing seed file (slot 3's was made that way).
- Loading a randomized slot that has no spoiler log (made before #35, or the file was deleted)
  writes one from its seed file (2026-11-18). Vanilla slots have no seed, so no log.

## 34. Multisquared's license covers QuadM (2026-11-17)

- The user asked on GitHub (rm-steele/AM2R-Multisquared issue #1) whether a multi-game randomizer
  that layers its own edits on Multisquared's released build fits the license ("No post-1.1 part
  of this source code may be used outside of explicitly AM2R-related projects without direct
  permission from its original author").
- **Lojemiru** (owner of the original repo the license was copied from): it falls under the
  intended use; bundling AM2R support into a multi-game randomizer makes it an AM2R-related
  project.
- **TheyCallMeXander**: a multi-game randomizer including AM2R is in line with the license, being
  related to AM2R directly through its inclusion.
- QuadM's approach is unchanged: Multisquared is fetched at a pinned version and patched on the
  user's machine, never committed or redistributed.
- **#12's release gate is closed** (the user, 2026-11-17): the original inquiry was private, this
  reply is public and comes from the original author permitting the use. QuadM may be published.

## 33. Multi-world pool: Zero Mission's Morph Ball stays at Brinstar Morph Ball (2026-11-17)

- **Found in play (the user, slot 3)**: with #29's "early items anywhere in sphere 1", Zero
  Mission's Morph Ball went to AM2R. Checking Brinstar Morph Ball without it strands the player:
  Zero Mission's home save station (#11) needs Morph Ball, so there is no save to travel from
  (only the hub's Select+Start menu got the user out). The apworld forces it early for this reason.
- **Rule** (the user): in the multi-world pool Zero Mission's early item (Morph Ball) stays in its
  own sphere 1, which with its Normal logic is Brinstar Morph Ball only. Other games' early items
  still go to any game's sphere 1 (their homes are reachable from the start). `fill::World::
  own_early`, default `{"m1"}`; the seed file records `"early_items": "own_game_m1"`.
- **#29's rule kept as an option** (the user): `quadm-seed --multi --early-anywhere` (seed file
  `"early_items": "anywhere"`); a New Game choice since #55 (and in Shared majors, #41). Seeds made before this keep
  their placements.

## 32. Other games' items show their own game's sprite (2026-11-17)

- **The user**: now that every game has room, another game's item shows **its own game's
  sprite**, converted (four different Gravity Suits in Super Metroid look different). Replaces
  the look-alike rule of #29 as the first choice: own sprite from the bank (#31), then the
  look-alike, then the AP logo (no bank, or a game's limit reached).
- Per game: Zero Mission converts every one; Super Metroid up to 80 per ROM (graphics from
  $89:AF00 to the end of the bank), later ones fall back to the look-alike; Fusion up to 91
  (sprite numbers below 128), minor locations only; AM2R imports every other game's banked item
  (`.quadm-standins`, about 60) and shows it by name, keeping the look-alike's item number
  underneath. Names are unchanged ("Charge Beam (M1)"; Super Metroid "CHARGE BEAM - M1").
- **Reclaiming room** (the user): when a game holds more different converted items than it has
  room for (Super Metroid 80, Fusion 91), missile expansions are the first to go back to the
  look-alike (Missile/Super Missile tanks of Zero Mission, AM2R and Super Metroid, Fusion's
  Missile Tank; not Fusion's Missile Data or Super Missile upgrades). Anything still over the
  limit falls back in placement order. No seed so far comes near either limit.

## 31. Stand-in sprites from the user's own games (2026-11-17)

- **The user**: an item another game has no look-alike for shows a stand-in: its own sprite,
  exported from its own game and converted for the game it sits in. Nothing of it is in the repo:
  everything is made from the user's ROMs and AM2R install.
- **When** (the user): once, into a **sprite bank** in `userdata/sprites` (`<game>/<item>.png`,
  16x16 frames side by side, `bank.json` naming the ROM each came from), built by
  `quadm-sprites` (scripts/setup after the build, scripts/install-am2r after installing
  Multisquared, or by hand). Each New Game reads the bank; AM2R gets its stand-ins imported into
  its data file at that time.
- **Order** (the user): Zero Mission and AM2R first (no game code changes), then Super Metroid and
  Fusion, each needing a code patch (approved: "proceed with Fusion & Super Metroid"). Super Metroid's colours: the
  nearest of its existing palette rows (the user).
- **Export**, per game:
  - Zero Mission: the apworld's item sprites in a ZM ROM patched for a throwaway seed (the
    `sRando*Sprite` symbols); Plasma Beam, Gravity Suit and Space Jump use the ROM's own statue
    ("unknown item") art, since the apworld's known-item sprites are its own files.
  - Super Metroid: the vanilla item graphics entries (bank $84, graphics in bank $89, two 16x16
    frames, a palette row per tile), coloured with each palette row's most common colours over
    the 29 tilesets (rows differ per tileset; the item colours mostly don't). Tanks and ammo
    (Energy Tank, Missile, Super Missile, Power Bomb) have no such entry (vanilla draws them as
    background blocks), and neither does the AP basepatch (its `sm_item_graphics` words for
    them, 8 to 14, go to `i_load_custom_graphics_alwaysloaded`, which keeps the blocks). Since
    2026-11-19 (the user: a pickup's look should say which game it belongs to) they are rebuilt
    from those blocks: their PLMs draw metatiles $04A-$051 (two frames each; bank $84 log, draw
    instructions $A2DF-$A309), from the common room elements' tile table ($B9:A09D) and tiles
    ($B9:8000, background tiles $280-$3FF), coloured like the rest. The CRE addresses are checked
    at export (sizes, tile numbers); if they don't fit, the four are skipped with a message.
  - Fusion: MARS's item sprites in a Fusion ROM patched for a throwaway seed (mars-fusion-asm
    tank-majors.s: 36 sprites of 512 bytes at 0x08104DCC, palette flags at 0x081095CC; normal
    ones in the common background palette's row 0, the rest in MARS's alternate tank palette),
    measured for the pinned MARS and checked at export (the code's pointer to them, flags 0/1).
  - AM2R: its `sItem*` sprites, exported with the UTMT CLI (patches/am2r/sprites-export.csx).
- **Import**:
  - Zero Mission: the writer converts the bank sprite (4 frames, GBA 4bpp, the 15 colours covering
    the most pixels) and appends it with its own palette for that location.
  - AM2R: quadm-sprites imports one texture page of every other game's item AM2R has no
    look-alike for (`sQuadM_<game>_<item>`, made like AM2R's 16x16 item sprites; listed in the
    install's `.quadm-standins`), patches/am2r/sprites-import.csx; quadm.csx step 4 now also
    reads `[Sprites]` from quadm_names.ini and sets that sprite by name. AM2R's own Morph Ball
    sprite is used for other games' Morph Balls (it has no Morph Ball item to borrow).
  - Super Metroid (the user approved the code patch, 2026-11-17): the basepatch picks an item's
    graphics from a 23-word table at $B8:8800 (graphics 21 + word 3 of the item's table entry
    for off-world items; #29), read by two `lda.l $B88800,x`. The writer copies the table to
    $B8:8900 with one entry per stand-in after it (graphics 23 and up, so word 3 = 2 + n), points
    both reads at the copy, and writes each stand-in's PLM graphics entry ($84:F000, 10 bytes)
    and two frames of graphics into verified free space. Each 8x8 quadrant picks one row from
    the pickup room's palette by scoring both frames together. If the pickup exists in several
    tilesets, only their matching colour slots are used. Copies of an item in different palettes
    can therefore have different graphics. The first 81 variants fit at $89:AF00. Seeds needing
    more use $B8:9000 for the remaining variants, up to all 100 pickup locations.
  - Fusion (the user approved the code patch, 2026-11-17): MARS draws a minor location's item from
    a sprite number into its 36-sprite table (512 bytes each) and a palette-flag table, and stops
    at the last sprite. The writer copies both tables past the end of the 8 MB ROM (padded to 64
    KB) with the stand-ins after them (numbers 36 and up), repoints the four literal-pool words
    (LoadTankGfx, RevealTank, UpdateTankAnimation) and raises the two "last sprite" checks to 127
    (LoadTankGfx adds number >> 7 to its VRAM address, so numbers stay below 128). Each stand-in
    takes the palette (common row 0 or the alternate tank palette) that fits it best. Major
    locations (data rooms, Core-X) have no item sprite, so only minor locations show them.
  - Super Metroid reuses a stand-in wherever the item and room palettes match. The other writers
    reuse one stand-in per item.
- Fusion's MARS sprites are MARS's own art (CC-BY-SA, the MARS team), from the patch QuadM
  fetches; like the rest, only generated on the user's machine.

## 30. Multi-world pool delivery: the hub as each game's AP client (2026-11-17)

- **The ledger**: every location checked in a multi-world slot, in the order the hub saw it, kept
  in `userdata/slots/slotN/checks.json` (`"m3:Charge Beam"`, ...). Append-only. A game is **owed**
  its own items at every checked location, in ledger order (src/delivery.cpp).
- **Reading checks and granting**, ported from each apworld's client (offline, no server), every
  20 frames while a cartridge game runs (and once more when it is left), every second for AM2R:

  | Game | Checks | Grants |
  |---|---|---|
  | M1 Zero Mission | gRandoLocationBitfields, one bit per entry of each area's table in locations.py (read at run time from the pinned apworld) | handle_received_items: tanks and Metroid DNA by count against gEquipment, majors by bit, through gIncomingItem with the apworld's item message ("received from Super Metroid"); items found in ZM itself count only while the loaded save has them checked |
  | M2 AM2R | the link's reply (checked location numbers) | items found elsewhere appended to the link's items list (Multisquared recounts the whole list, so order doesn't matter) |
  | M3 Super Metroid | the basepatch's send queue in save RAM (0x2700, read count 0x2680) | the receive queue (0x2000, write count 0x2602), entries from player 2 "QUADM" (the writer now adds that row to every multi-world ROM): "FROM QUADM" |
  | M4 Fusion | location flags (EWRAM 0x037200 minors, IWRAM 0x06B4 majors; orders from the apworld's minor/major_locations.py) | sync_upgrades only, every time: upgrades, keycards, Infant Metroid count and capacities follow the whole list (a grown capacity also grows the current amount). No received-items counter (see below) |

  Writes happen only in the states the clients require (Zero Mission in game and playing with no
  message pending; Fusion in game).
- Super Metroid keeps its queue counters in save RAM, outside the region the travel watch hashes,
  so a delivery never looks like a save.
- **Fusion has no counter** (fixed 2026-11-17, found in play: items handed over twice). Upstream
  keeps one in save RAM at 0x0E01FFFE. mGBA's libretro core loads a snapshot without its save
  data: the game then runs on a masked copy of save RAM, which it writes over the real one when it
  saves, while the hub's reads and writes go to the real one. So the counter rolled back at the
  first in-game save and the items since the snapshot were granted again. Delivery to Fusion is
  now state-based only, which applying twice cannot double.
- bsnes (QuadM's build) exposes the live cartridge RAM, so writes to it reach the game and are
  saved with it.
- Not ported: deathlink, hints, map tracking, Fusion's on-screen "Received" text (the hub logs it).
- **Untested in play.** The tables and data load in the host tests; the first playtest is the check.

## 29. Multi-world pool: names, fill, other games' items in each game (2026-11-17)

- **Names** (the user): in the multi-world pool every item carries its game's label,
  `<item> (M1)` to `(M4)`, unique items included (`Grapple Beam (M3)`). `labeled_item_name` in
  src/seed.cpp. The seed file keeps `{"game", "item"}` per placement as before, plus
  `"progression": true` on another game's progression item (for the AP-logo fallbacks).
- **Fill** (`fill::generate_multi`, `quadm-seed --multi`, mode `multi_world_pool`): all randomized
  games' items go into all their locations; each game's logic stays its own and an item only
  counts in its own game. Reachability sweeps each game, hands the items found for other games
  over, and repeats until nothing changes; the final check plays it through a sphere at a time and
  needs every game's goal and every location. **Early items go to sphere 1 of any game** (the
  user), except Zero Mission's Morph Ball since #33. Seeds take about 0.2-1 s.
- **Another game's item, shown in each game** (the user): its **native look-alike** sprite when
  the game has one, its labeled name as the whole pickup text, and the AP logo when there is no
  look-alike (progression or plain, as the apworlds do).
  - Zero Mission: the apworld's own "match series" table (item_sprites.py, read from the pinned
    apworld at patch time) for Super Metroid and Fusion; QuadM's table for AM2R.
  - Fusion: the apworld's offworld table (data/patch/m4.json) for Zero Mission and Super Metroid,
    QuadM's for AM2R (and Zero Mission's Hi-Jump, which upstream spells "Hi-Jump Boots"); jingle
    and fallback by classification as upstream (template gains `jingle_filler`,
    `default_sprite_filler`).
  - Super Metroid: no parentheses in its font, so the name is `CHARGE BEAM - M1` (the user), in the
    basepatch's "YOU FOUND / <item> / FOR QUADM" box: destination type 1 (someone else's item:
    nothing granted), an item-name entry of its own (ids 21 and up, as upstream), QuadM's row in
    the player tables. For the native sprite (the user): the basepatch draws an off-world item with
    graphics 21 + word 3 of its item-table entry (upstream 0/1 for progression), so QuadM writes
    `native id - 21` there (SMBasepatch items.asm, i_load_custom_graphics / i_start_draw_loop).
    QuadM's look-alike table maps the same item under other names (Wide Beam shows as Spazer).
  - AM2R: the look-alike's AM2R item number in the placement (AP items 100/101 without one);
    the names go to `quadm_names.ini` in the save folder, and quadm.csx step 4 makes
    scr_multiItem_Create use the name for that location. The link never grants those locations.
- Single-world output is unchanged (Super Metroid checked byte for byte).
- Delivery to the item's own game: #30. Still to come: stand-in sprites for items with no
  look-alike (TODO.md).

## 28. AM2R's controls kept for both AM2R variants (2026-11-17)

- The user: a controller layout set in AM2R should carry over to every AM2R the player runs. It
  doesn't collide with #25: AM2R keeps its controls in config.ini (`[Control]`), not in its saves,
  and the per-slot saves only swap `save1`-`save3`, so every QuadM slot already shares one
  config.ini per variant. What didn't carry over is between the variants: Community Updates uses
  `config.ini`, Multisquared `multitroid/config.ini`.
- **QuadM keeps a master copy**, `userdata/am2r-controls.ini` (the `[Control]` section). When
  AM2R closes, controls that differ from the master are the player's change and become the master.
  Before AM2R starts, the master's values are written into that variant's config.ini; a change
  made in AM2R that the hub never saw close (config.ini newer and different) wins instead. The
  first variant to run sets the master.
- **Only values the file already has are replaced** (byte for byte otherwise, line endings
  included); a variant without a config.ini yet is left alone until AM2R writes its full one.
  #12's rule stands: the hub never creates or trims AM2R's config.ini.
- All of `[Control]` is shared except **JoystickID**: on Linux AM2R picks the controller slot
  itself (when a controller connects, or at the first controller press after keyboard input) and
  saves whichever it used last, so it belongs to that run and that variant (read from AM2R 1.5.5 /
  Multisquared's oControl, 2026-11-17).
- **Linux note**: with Compatibility Mode off, AM2R reads the controller as named Xbox buttons
  (gp_face1, ...) and its joypad menu is the matching remap screen; the 2016 Linux runner only
  provides those for controllers it knows (not the 8BitDo SN30), so that screen never sees a press.
  With Compatibility Mode on, both play and the joypad menu read raw buttons from the controller
  AM2R detected, which works with any controller. "Xbox style controller" only switches the named
  path on or off. Players with such a controller turn Compatibility Mode on, then remap.
- **The SN30 (Android mode, USB) on Linux**: even with Compatibility Mode on, the user's joypad menu
  never saw a press, though play did. A button checklist gave its raw numbers: A 1, B 2, X 4, Y 5,
  L 7, R 8, Select 11, Start 12 (3, 6, 9, 10 are buttons it reports but hasn't). The user's layout
  was written straight into the master copy and both config.ini files. With Missile Style 1 (Super
  Metroid style), AM2R's "R" action cycles weapons and "Select" cancels to the beam.
  Tested by the user 2026-11-17: the layout works in play.
- Controls compare as a set of keys and values, not in file order: Community Updates and
  Multisquared list `[Control]` in different orders, which made an unchanged layout look changed
  (and the host test flaky).

## 27. Emulation pauses while QuadM is in the background (2026-11-17)

- The user: when the hub window loses keyboard focus, the emulated game (bsnes, mGBA) stops
  running frames and its audio pauses; QuadM itself keeps running (events, AM2R, drawing). A
  "Paused" overlay shows over the game. On focus the frame clock restarts, so nothing
  fast-forwards to catch up.
- AM2R is a separate program and isn't affected; while it plays the hub is hidden anyway.

## 26. Controls: a remapping layer for QuadM and the emulated games (2026-11-17)

- **Why** (the user): on Linux the SN30's A and B come through swapped, which also swapped QuadM's
  own menu select and back, and players bring controllers with any layout.
- **Options > Controls**, the second Options entry (Window size stays first, TODO.md): one key and
  one controller input per console button, listed L, R, Select, Start, D-pad up/down/left/right,
  Y, X, B, A. Rebinding is "press what you want"; an input already on another button is swapped
  onto it. Saved to `userdata/input.cfg` at once; Reset to defaults.
- **One layer for everything QuadM reads**: its screens (A select, B back), the travel prompt and
  the F1 menu, and the libretro cores (bsnes, mGBA) through the RetroPad. AM2R is a separate
  program and keeps its own key map.
- **Any controller**: gamepad buttons and axis directions (sticks, triggers) for controllers SDL
  knows, by position; raw joystick buttons, hats and axes (measured from where the axis rests) for
  any other. The left stick also still drives the D-pad.
- **Can't lock yourself out**: Enter, Esc and the arrow keys always work on QuadM's screens.
- **Test controller**: wireframes of a SNES controller and a first-generation GBA (original
  drawings, no console artwork) light each console button while pressed, through the bindings;
  X and Y have nothing to light on the GBA. Leave with Esc or Start + Select held for 2 seconds.

## 25. AM2R saves kept per QuadM slot; new games aren't saves (2026-11-17)

From the second playtest: a randomized slot opened the first test's AM2R save, because all slots
shared AM2R's save folder (Multisquared's in particular), and Zero Mission offered travel as a new
game started.

- **The hub keeps each QuadM slot's AM2R save** (`slots/slot<N>/am2r/<vanilla|multiworld>/save`,
  one per variant). AM2R's save folder becomes a working area: before AM2R starts for slot N the
  hub puts only slot N's save there, as `save1` (none: AM2R starts at its title for a new game),
  with `quadm_owner.txt` naming the slot's store, and copies every save AM2R makes back (also when
  AM2R closes, and when the next slot is staged if a copy was missed). The settings files in the
  folder are untouched. Slot N no longer has to be AM2R file N.
- **Saves from before** (no owner file; QuadM slot k was AM2R file k) are adopted once as each
  slot's store if it has none, and a copy of them goes to `userdata/am2r-backup/<variant>-<time>/`.
- Erasing a slot removes its stores (with its folder) and its staged copy.
- Development paths with no slot loaded use AM2R's folder as it is, as before.
- **A cartridge game's save that creates its file is not a save to travel from**, as with AM2R
  (#24): Zero Mission writes its file as a new game starts. It is still snapshotted. Per game
  (`HomeSpec::new_game_writes_file`, Zero Mission only): in Super Metroid the first station save
  is what creates the file, and the rule had swallowed it (2026-11-17). Fusion not checked yet.

## 24. Travel prompt on Stay; Permissive while testing; save-detection fixes (2026-11-16)

From the first Single-world pool playtest:

- **The travel prompt always opens on Stay** (the user), in every game: a press meant for the
  game, like mashing through a save message, must never switch games.
- **New Game starts slots in Permissive travel while testing** (the user): every save offers the
  prompt. The seed's logic stays Realistic, so a slot can be switched back (`travel=realistic`).
  The default for players is to be decided before release (TODO.md).
- **Super Metroid saves = a change in its three files and checksums** (save RAM 0x0000-0x1323),
  not anywhere in save RAM: the randomized ROM (VARIA) writes counters to save RAM at every door
  and elevator, which the hub took for a save (and snapshotted) each time.
- **AM2R: the write that creates a save file is not a save**: a new Multisquared game writes its
  file at the ship as soon as it starts, which offered travel on the first load.
- **A randomized slot resumes the in-game file saved last**, whichever the player picked at the
  game's file select (the playtest used file 1 in slot 2); Load Game lists a game as saved if any
  file in the slot's own save file has data.
- **The hub keeps polling AM2R while the prompt or menu is open.** It used to poll only with
  neither open, so a prompt left open stopped it noticing later saves (the missing prompt after a
  ship save) or AM2R closing.

## 23. Single-world pool New Game; per-slot files for randomized games (2026-11-16)

- **First randomized mode: Single-world pool** (the user, 2026-11-16): it establishes that the
  randomization works end to end before the shared modes. New Game randomizes all four games
  (no per-game picker yet).
- **New Game does all the work up front**: fill (`randomize::make_seed_file`), the seed file
  `slots/slot<N>.seed.json`, and the patched ROMs `slots/slot<N>/<m1|m3|m4>.<ext>` from the
  user's verified ROMs (`randomize::patch_game`, the same writers as quadm-patch). Prerequisites
  (ROMs set, Multisquared installed) are checked first; any failure leaves nothing behind and is
  shown on the slot screen. A patched ROM that has gone missing is remade from the seed file when
  the game is entered.
- **Per-slot save files for randomized games** (the user, 2026-11-16): a cartridge game the slot
  randomizes keeps its save RAM and resume snapshots in `slots/slot<N>/saves/`; vanilla slots keep
  the shared `saves/`. A patched ROM's save size or layout may differ from the original's, and two
  seeds must never share a file. In the shared files QuadM slot N is in-game file N; in a slot's
  own files any in-game file will do, and the hub resumes the one saved last (#24). Erasing a
  slot deletes its folder and seed file. AM2R needs nothing new: Multisquared keeps its saves in
  `multiworld/`, apart from Community Updates', and slot N is file N there too.
- **AM2R per slot**: the variant follows the slot's record (`am2r=`), not only `--am2r-multiworld`;
  a randomized slot's link sends `am2r::placement_from_seed`. A parked AM2R of the other variant
  is closed rather than resumed.
- The hub finds `data/` and `deps/src/` next to or one folder above its executable, else the
  current directory, until a player install copies them (TODO.md item 5).

## 22. Per-game randomized flags in the seed record (2026-11-16)

- **`randomized=` in `slot<N>.cfg`**: the game tags this playthrough randomizes, comma-separated
  (`randomized=m1,m3,m4`; empty = none). A game not listed keeps its own items in place. Fixed at
  New Game, like the seed. Record format 2.
- **Defaults**: Vanilla mode randomizes none; every other mode all four. A format-1 record (no
  `randomized` line) gets its mode's default when read, so no slot file needs migrating. A tag the
  QuadM reading the file doesn't know makes the record unreadable rather than silently dropped.
- **AM2R variant follows AM2R's flag** at New Game: Multisquared if AM2R is randomized,
  Community Updates if not (`am2r=` line, decision #14).
- When the hub writes the slot's seed file (hub integration, TODO.md), its `games.<g>.randomized`
  (LOGIC_FORMAT.md) comes from these flags.
- Not yet: a New Game screen to choose the games. (The hub uses `am2r=` since #23.)

## 21. AM2R on Linux; parking AM2R between games; item replies (2026-11-16)

- **Linux install = the AM2RLauncher's Linux layout** (`scripts/install-am2r.sh`): `runner` patched
  from `AM2R.exe`, `assets/game.unx` from `data.win`, the zip's other files in `assets/` with `.ogg`
  names lowercased, then the profile's files. Patch data: Multisquared's Linux release
  (`multisquared-linux`) and the launcher's Linux Community Updates repo (`am2r-cu-linux`,
  AM2R-Autopatcher-Linux); QuadM's patch through UndertaleModTool's Ubuntu CLI (`utmt-linux`).
  The new pins start as `-` and are recorded by the first `--record` run. Saves live in
  `~/.config/QuadM-AM2R` (the runner's `~/.config/<game name>`). `setup.sh --am2r-zip` /
  `setup.ps1 -Am2rZip` run the install after the build.
- **The hub runs on X11 on Linux** (XWayland under Wayland; `SDL_VIDEO_DRIVER` overrides): the
  runner is an X11 program, and centring and hiding its window needs X11 positions. libX11 (and
  libXRes, for windows without `_NET_WM_PID`) are loaded at run time.
- **Parking instead of closing** (default; `--am2r-close` for the old behaviour): leaving AM2R for
  another game mutes it in the system mixer, hides its window and freezes it; choosing it again
  thaws it in place. Windows: audio-session mute, `ShowWindowAsync` (waited on, before
  `NtSuspendProcess`), `NtSuspendProcess`/`NtResumeProcess`. Linux: `pactl` mute,
  X11 unmap/map, `SIGSTOP`/`SIGCONT`. The link has a parked state (connection kept, nothing
  sent). Every close of AM2R resumes, shows and unmutes it first (the mixer may remember a mute).
  A parked AM2R is closed when the hub quits, a different QuadM slot is loaded, or a slot is
  erased. Unsaved AM2R progress survives a park (a paused console, unlike the emulated games).
- **AM2R dies with the hub**: Windows, a kill-on-close job object (the process starts suspended
  until it is in the job); Linux, `PR_SET_PDEATHSIG` = SIGKILL (also ends a stopped game). A mute
  left by a hub that died while AM2R was parked is cleared once AM2R's next run has an audio stream.
- **Item replies**: the link resolves each location the game reports as checked through the
  placement it sent and replies with the append-only list of items (`ReceivedItems`); each
  location adds its item once, in the order first seen. With the stand-in placement this already
  awards AM2R's own items. Real placements from the seed, other games' items and the metroid
  count wait for hub integration and AM2R's item numbering from the pinned apworld (TODO.md).
- **What the apworld's Client.py does** (1.4.6, read 2026-11-16): `{"cmd":"items"}` lists every
  item the slot has received, AM2R's own included (items_handling full remote), as the items'
  game numbers (`items.game_ids` in m2.json since this date). `{"cmd":"locations"}` maps each game
  location number to the item number shown there: an AM2R item's own number, 100 for another
  game's progression item, 101 for any other foreign item (traps: a random sprite number), plus
  `metroids` (MetroidsRequired) and `trapseed` (rooms for Wrong Warp).

## 20. Super Metroid seed writer (2026-11-16)

- **Source pinned**: Archipelago 0.6.8 (deps.lock `archipelago`, commit `54803be`), sparse
  checkout of `worlds/sm`: the SM apworld with its bundled VARIA randomizer and multiworld base
  patch.
- **The apworld's writer never reads the ROM.** VARIA's RomPatcher writes to a FakeROM that only
  collects IPS patches and computed bytes; the apworld turns that into token writes and a SNES
  checksum. So the writer is: vanilla ROM + those writes + checksum.
- **Recipe + port.** `tools/patch/sm_template.py` runs the real writer on two seeds and records,
  in `data/patch/m3.json`: the IPS patches in order (files referenced by path and read from the
  pinned apworld at patch time; VARIA's and the apworld's own inline patches as records; the
  offworld item sprites as slices of the apworld's sprite files), VARIA's constant computed
  writes, and the item and location tables. It checks that everything kept is the same for both
  seeds. `src/sm_patch.cpp` ports the parts that depend on the seed: the multiworld item table,
  the ROM name, the credits spoiler and item statistics, the Morph Ball eye check, VARIA's seed
  words (CPython's Mersenne Twister), and the apworld's merge (IPS toDict, then bytearray slice
  writes) and checksum.
- **Byte-identical**: `tools/patch/sm_reference.py` runs the apworld's real `generate_output()`
  (Archipelago stubbed; VARIA real) on the same seed; outputs must match.
- **QuadM's differences**: ROM name (SNES header title and the apworld's copy at 0x1C4F00) is
  "QDM" + seed (upstream "SM<ap version>_<player>_<seed>"); VARIA's seed words come from the
  QuadM seed; the pause-screen objective verbs are the first four synonyms in order (upstream
  random); the Missile/Super/Power Bomb progression flags follow the apworld's create_items (the
  first 3/2/3 in placement order); the credits' progression letters follow placement order.
- **Not yet**: another game's item in a Super Metroid location (the writer stops with an error;
  needs the apworld's offworld item names and player tables), and Nothing items.

## 19. Fusion seed writer (2026-11-15)

- **Source pinned**: the Fusion apworld v1.23.0 (StalledStorm/ArchipelagoMine, deps.lock
  `fusion-apworld`, sparse checkout of `worlds/metroidfusion`). It bundles MARS patcher 0.18.1
  and MARS's base patch `m4rs.bps`. `data/logic/m4.json` was regenerated from it (one rule
  changed: Yard Firing Range).
- **Two halves, as upstream.** The apworld turns a seed into a MARS patch dict; MARS applies it.
  - The apworld half is constant for QuadM's options apart from the placements, so
    `tools/patch/fusion_template.py` writes it, with the location and item tables, to
    `data/patch/m4.json` (apworld-authored text and tables, no game data). `src/mf_patch.cpp`
    fills in the placements per seed the way `generate_output()` does.
  - The MARS half is ported to C++ (`src/mf_patch.cpp`) for the features the apworld uses with
    these options: base patch (BPS), item placement and messages, metroid count, tank amounts,
    elevator and tube connections with the main hub numbers, navigation text and locks, room
    names, credits, the misc toggles, IPS map patches, minimap edits, seed hash, title text. Any
    other MARS feature in a patch makes the writer stop with an error instead of guessing.
  - MARS's own data files (BPS/IPS patches, location table, character map, main hub graphics,
    minimap edits, credits lines) are read from the pinned apworld at patch time, never copied.
- **Byte-identical**: `tools/patch/fusion_reference.py` runs the apworld's real
  `generate_output()` (Archipelago stubbed) and the bundled MARS on the same seed; the outputs
  must match.
- **QuadM's differences from the apworld's output**: seed hash on the file screen = last 8 hex
  digits of the seed; ROM name "QDM" + seed; title screen line 12 "QuadM" instead of
  "Archipelago"; no shiny tanks (upstream 1 in 1024); the three apworld version bytes are written
  in place (upstream assigns them to 2-byte slices, which grows the ROM by 2 bytes). Another
  game's item shows the Fusion sprite the apworld knows for it (or the AP logo) and "Found
  <game>'s / <item>".

## 18. Zero Mission seed writer (2026-11-15)

- **Everything that touches game data runs at patch time on the user's own ROM.** The writer
  (`src/mzm_patch.cpp`, CLI `quadm-patch`) is a C++ port of the whole MZM apworld patcher: it
  applies the upstream `basepatch.bsdiff` itself (BSDIFF40 + bzip2), then redoes the steps that
  read the ROM (item sprites cut from statue graphics, recompressed room data, menu graphics).
  A precomputed patch of their output was rejected: its literals carry bytes derived from the ROM.
- **Upstream files are read from the pinned apworld, not copied into QuadM**: base patch,
  extracted symbols, charmap, character widths (parsed from `patcher/text.py`), item sprite files.
  scripts/setup fetches `mzm-apworld` and `bzip2` (deps.lock).
- **Order and content follow `patch_rom` exactly**, so the output is byte-identical to the
  upstream patcher fed the same patch.json. `tools/patch/mzm_reference.py` builds that patch.json
  from a QuadM seed file and runs the upstream patcher (test oracle, #3).
- **QuadM's own patch.json content**: player name "QuadM", seed name = the seed's hex; options as
  in #17; start inventory = `start.inventory` of m1.json; the Intro story text names QuadM and the
  world version; the Plasma Beam hint (upstream default on) uses the region's name, or "at
  <location> in <game>" when another QuadM game holds it. Another game's item in a ZM location
  shows the AP logo and "<item> / for <game>".
- Not yet: unrandomized ZM in a randomized seed (the writer refuses it), the bosses / Metroid DNA
  goals.

## 17. Groundwork for randomized modes (2026-11-15)

- **AM2R: Multisquared for every randomized mode** (single-world pool included). The hub is always
  its client, offline too: for each location the game reports checked, the hub looks the item up in
  the seed and sends it back. Replaces YAMS-CLI in #3. The Multisquared release gate (#12) applies.
- **Base patches and patchers are fetched from GitHub** at pinned versions by setup (deps.lock),
  like everything else (#8): never vendored into the repo. Replaces "vendored as IPS/BPS" in #3.
  Licenses checked before use (SOURCES.md open item).
- **Seed file: JSON** (one file per QuadM slot, next to its seed record; machine-written, read by the
  hub and the per-game seed writers). Player-facing options for Archipelago stay YAML, as AP expects.
- **Logic mirrors the references** (the current popular randomizers, via their apworlds), extracted
  into QuadM's common logic JSON. One logic setting per game to begin with:

  | Game | Reference | Starting setting |
  |---|---|---|
  | M3 Super Metroid | VARIA (SM apworld) | Regular preset |
  | M1 Zero Mission | MZM apworld | Logic Normal; options below |
  | M4 Fusion | Fusion apworld (MARS) | Wall jump, shinespark and combat difficulty at their lowest; options below |
  | M2 AM2R | AM2R apworld | Its single logic |

  Zero Mission options (confirmed with the user 2026-11-15):

  | Option | Value | Note |
  |---|---|---|
  | CombatLogicDifficulty | normal | AP default is relaxed |
  | IBJInLogic | none | |
  | HazardRuns | disabled | |
  | TrickyShinesparks | off | |
  | TricksAllowed / TricksDenied | empty | |
  | WallJumps | enabled_not_logical | Usable but never required |
  | FullyPoweredSuit | start_with | Only the flag: Plasma, Space Jump and Gravity work on pickup. Varia and Gravity stay in the pool. Ruins Test gives a random item |
  | GameDifficulty | normal | QuadM starts ZM on Normal |
  | ChozodiaAccess | open | Power Bombs open its doors |
  | MorphBallPlacement | early | Required by Realistic travel |
  | LayoutPatches | true | |
  | SpringBall | off | Stays part of Hi-Jump |

  Super Metroid's pool keeps VARIA's random ammo split (confirmed with the user 2026-11-15): each
  seed draws its ammo tanks at Missile 3 : Super 2 : Power Bomb 1, as VARIA does, rather than a
  fixed or vanilla split.

  Fusion options (confirmed with the user 2026-11-15):

  | Option | Value | Note |
  |---|---|---|
  | GameMode | vanilla | Start in the Docking Bay at the ship (home); keycard-locked elevators |
  | WallJump / Shinespark trick difficulty | none | |
  | CombatDifficulty | beginner | |
  | PointOfNoReturnsInLogic | off | AP default is on; safer with Realistic travel |
  | EarlyProgression | normal | Morph Ball or Missiles early |
  | EnableHints | off | Navigation rooms say "No hint data available."; QuadM has no hint picker yet |
  | PaletteRandomization, MusicRando | off | Cosmetics later |
  | Quality-of-life toggles | apworld defaults (v1.23.0) | Instant Morph, Reveal Hidden Blocks and Fast Door Transitions on; alternate health HUD, secondary weapon toggle, major jingles and Geron nerf off |

  Super Metroid patch-side options (2026-11-16): all at the apworld defaults. Elevator and door
  speed-ups on; spin jump restart, speed keep, infinite Space Jump, refill before save off; VARIA
  HUD, random music, no music, animals surprise, hidden items off.

- **Realistic travel logic** (#16): Zero Mission's home is the save station near the start, which
  needs Morph Ball. So Morph Ball must be in sphere 1, or reachable without any check from Zero
  Mission until it has been obtained. The other homes are the ships, reachable from the start.
  Seeds are generated with Realistic logic, which resolves #16's open question: the player can
  switch between Realistic and Permissive at any time.
- **Fallback for Realistic: each randomizer's own warp-to-start.** All four reference randomizers
  have one, and the player can use it to get home if a one-way path or a missing item from another
  game would otherwise trap them:

  | Game | Warp | Effect |
  |---|---|---|
  | M3 (AP/VARIA multiworld basepatch) | Hold Start+Select+L+R in gameplay | Saves progress, returns to the start; VARIA logic may require it |
  | M1 (MZM AP patch) | "Warp to start?" on the pause screen | Returns to the start; progress reverts to the last save |
  | M4 (Fusion AP / MARS) | L on the map screen | Returns to the start; progress since the last save is lost |
  | M2 (Multisquared) | "Return to start" in the menu | Returns to the start; also clears queued traps |

  So each game's **starting location stays at its home** (the ship; Zero Mission's start, next to
  its home station) and starting-location randomization stays off. Zero Mission's warp lands at
  the start, from which its home station needs Morph Ball: covered by the Morph Ball rule.
- **Conflict to fix:** Super Metroid's warp includes Select+Start, the hub's development-menu
  shortcut. The hub's shortcut must change before randomized Super Metroid is playable.
  Fixed 2026-11-19: the menu opens with Esc (#39).

## 16. QuadM saves are seeded; travel-mode switching (2026-11-15)

- **Every QuadM slot has a seed record**, `userdata/slots/slot<N>.cfg` (plain `key=value`): seed
  (64 random bits), mode, travel mode, the travel mode the seed's logic was generated for, AM2R
  variant, creation time, QuadM version. New Game writes it (after the slot is erased, if it was
  in use); Load Game reads it; erasing a slot deletes it. Options and rules that depend on the
  playthrough read and enforce it (`src/seed.h`).
- Slots with saves from before seed records get a Vanilla / Realistic record (`adopted=1`) the first
  time they're loaded.
- **Travel prompt by mode:** Realistic offers travel only after a save at a game's home; Permissive
  and Speed after any save. Permissive is playable now (set `travel=permissive` in the slot file)
  until Options can change it.
- **Switching travel mode mid-seed** (`travel_switch_check`):
  - Realistic <-> Permissive is allowed when the seed's logic was generated for Realistic: it is
    the stricter mode, so you can always walk back to a game's home.
  - A seed generated for Permissive can't switch to Realistic: the player may have left a game
    somewhere they can't walk back from without items found later in other games.
  - Speed is fixed for the whole seed: its fast travel changes what's reachable.
- **Resolved by #17:** seeds are generated with Realistic logic (Speed seeds with Speed logic),
  so Realistic <-> Permissive switching is always allowed. `SeedRecord::fresh` already does this.

## 15. Title screen, QuadM save slots, title music (2026-11-15)

- **Start-up:** QuadM opens on its own title screen (placeholder art, original to QuadM: no game
  assets) with *Press Start*, then **New Game**, **Load Game**, **Options** (greyed out for now)
  and **Quit Game**. `--start <game>` and `--hub` keep the development paths.
- **QuadM slot N = file N in every game.** For the cartridge games the hub reads which files hold a
  save from the save RAM image (file layouts in `src/slots.cpp`, from the mzm/mf decomps and real
  saves); for AM2R, whether `saveN` exists.
- **Load Game:** pick a slot, then pick the game to resume (games with no save in that file are
  listed as starting at their title screen). No guessing which game the player was last in
  (decided against auto-detecting it).
- **New Game:** pick a mode (Vanilla; Single-world pool, Multi-world pool and Shared majors are
  listed greyed out until they exist), then a slot; if any game has a save in it, confirm (default *No*), then file N is
  erased in all four games (the cartridge games' files *and* their backup copies, Super Metroid's
  checksums reset to the empty pattern; AM2R's `saveN` deleted) along with the hub's snapshots of
  it. Then pick the game to start in.
- **Resume snapshots are per file** (`saves/<tag>.file<N>.resume`): the hub works out which file a
  save went to by which file's region of save RAM changed. The old per-game `<tag>.resume` is used
  for file 1 until file 1 gets its own.
- **Title music:** AM2R's Hydro Station theme (`musArea2A.ogg`, the track AM2R's Hydro Station rooms
  play) is read from the user's AM2R install at run time and looped on all of QuadM's title screens
  until a game has actually launched (if launching fails, it keeps playing). Decoded with stb_vorbis (public
  domain / MIT), fetched by setup at a pinned commit; without it the title screen is silent.

## 14. AM2R variant per mode: Community Updates for vanilla, Multisquared for randomized (2026-11-15)

- **Problem:** Multisquared does not award an item when the player collects it. It reports the
  location to its client and only grants what the client sends back (`{"cmd":"items",...}`), so
  with QuadM's current link (which sends an empty list) a vanilla playthrough is impossible. It
  also plays on a modified NG+ map with an open world, so it isn't vanilla AM2R anyway.
- **Vanilla QuadM** (v1) runs **AM2R Community Updates 1.5.5**, the patched 1.1 the AM2RLauncher
  installs by default: `userdata/am2r`. Patch data from the launcher's own source,
  AM2R-Community-Developers/AM2R-Autopatcher-Windows (GPL-3.0), fetched at a pinned commit with a
  sparse checkout (only `profile.xml`, `data/AM2R.xdelta`, `data/data.xdelta`,
  `data/files_to_copy/`; never bundled). No TCP link.
- **Randomized QuadM** keeps Multisquared: `userdata/am2r-multiworld`, hub flag
  `--am2r-multiworld` while it's in development.
- **Both** get QuadM's own patch after install (#12 step 3); it detects the variant. They share
  `%LOCALAPPDATA%\QuadM-AM2R` without clashing: Community Updates keeps `save1..3` and `config.ini`
  at the top, Multisquared in `multiworld/` and `multitroid/` (as in a normal AM2R folder).
- **For randomized builds** the hub's link must hook Multisquared properly: every location the game
  reports as checked has to be resolved through the seed and the resulting item sent back, for
  items local to AM2R as well as items from other games or other players. To do: ARCHITECTURE.md.

## 13. Direct-to-gameplay loads (2026-11-15)

- Entering a game from the hub drops the player at its last in-game save: no title screen, no
  file select. `--vanillasaves` keeps the old behaviour.
- **Cartridge games:** a libretro snapshot taken right after each in-game save (detected by the
  travel watch), restored on entry. Generic, so no per-game ROM patches. Used only if the core
  build and the save file still match; otherwise the game boots normally.
- **AM2R:** QuadM's AM2R patch loads the slot the hub names (the newest save).
- A game with no save yet still boots to its title screen (new game, difficulty, etc.).

## 12. AM2R via Multisquared

- **Fetched, not bundled** (decision #8): `deps.lock` pins the Multisquared and AM2RLauncher
  release assets by URL and SHA-256. Setup downloads them; nothing from either is committed.
- **Installed onto the user's AM2R 1.1**: Multisquared is a launcher profile (two xdelta patches
  plus files) built on Community Updates 1.5.5.
- **Talks over TCP only**: the game serves JSON lines on 127.0.0.1:64197. The hub connects as
  the client (`{"cmd":"items",...}` in; checked locations, completion and slot info out).
- **Connect step**: stock Multisquared only opens its TCP port after the player picks Options >
  Multiworld > Connect to python client. QuadM's patch (step 3 below) does this at the title
  screen when the hub starts the game.
- **Hub behaviour** (2026-11-15): the hub hides while AM2R runs and comes to the front with the
  travel prompt after a ship save. Travel closes AM2R; Stay hides the hub again.
- **Save-at-home detection reads the save file** (2026-11-15): list 0 index 0 of the slot's save
  is the save point, 0 = ship (docs/AM2R_SAVE.md). This needs no change to Multisquared.
- **QuadM tweak (optional, permission pending)**: adding the current room and a "just saved"
  signal to the game's reply is no longer needed for save detection; keep it in reserve. Developed
  under tentative permission; kept out of any public repository until the authors approve it.
- **License note (2026-11-15)**: a Multisquared contributor, told that QuadM uses the published
  release (not the source repo) with QuadM's own edits, said this is probably within the license.
  Informal; not the authors' approval.
- **What QuadM does with Multisquared** (2026-11-15), in order:
  1. Download the official release and verify it against the pinned SHA-256.
  2. Install it exactly as the AM2RLauncher would: apply Multisquared's own xdelta patches to the
     user's AM2R 1.1 and copy its files. Multisquared's release files are never edited.
  3. After that install is complete, run QuadM's own patch script (`patches/am2r/quadm.csx`, with
     the pinned UndertaleModTool CLI) on the installed `data.win`: renames the game so its files
     live in `%LOCALAPPDATA%\QuadM-AM2R` (no clash with another AM2R install), connects to the
     hub automatically, and loads a save slot directly when the hub asks.

  QuadM distributes only its own script, never Multisquared, modified or not. **The nuance:** step 3
  changes code that Multisquared's patches put into `data.win` (such as its connect code), so the
  game on the user's disk after step 3 is a modified Multisquared build, even though nobody
  distributes that build. Step 3 is the "tweak" the release gate below refers to.
- **Release gate**: QuadM is not published on GitHub or elsewhere until the authors approve any
  tweak QuadM ships. If QuadM ships no tweak, revisit this gate. **Closed 2026-11-17** (#34).

## 11. Travel points

- A module reports its **travel point**, or "home" (StationId 0): where Realistic-mode travel happens
  and where Samus arrives when entering that game.

| Game | Home | Reason |
| --- | --- | --- |
| M3 | Ship, Crateria Landing Site | Samus lands there; reachable from the start |
| M2 | Ship, surface landing site | Samus lands there; reachable from the start |
| M1 | Save station near the starting room, Brinstar (area 0, room 36) | Needs only Morph Ball, the vanilla first item. Crateria (the ship) is gated: Power Bombs + ball cannon + wall climb from Brinstar, or Morph + Long Beam/ballspark + a medium morph tunnel via the Norfair elevator (per the MZM apworld's rules) |
| M4 | Ship, Main Deck docking bay | Confirmed in play (2026-11-15): reachable from the start and works as a save station |

- **v1 assumption**: Morph Ball stays in its vanilla location (the first item), so the player can
  always reach home. Final design to be confirmed later.
- Why arrival at the station is safe: leaving M1 requires reaching the station, which needs Morph
  Ball, so every return to M1 already has it. A Chozo statue between the station and the starting
  area lowers when Samus has Morph Ball. A first visit (no save file) starts at the vanilla start.
- Open for the final design:
    - Randomized modes must guarantee Morph Ball: keep it vanilla, place it early in M1 (the MZM
      apworld's "Early" option), or start with it. In shared-majors, one found elsewhere counts.
    - Leaving M1 before finding Morph Ball is not possible. If wanted later: a ROM patch adding a
      save platform to the starting room (diegetic, same hub hook), or a hub prompt in the starting
      room using save states (no ROM change, not diegetic).
- Rejected for now: logic-only gating (option A): needs extra fill constraints in every mode and
  risks softlocks. Deferred: a QuadM patch opening ship access from the start (option B).

## 9. UX from game assets

- **Asset manifest** (planned `assets/manifest`): one entry per asset the UI uses, keyed by a QuadM ID
  such as `m3.font.menu` or `m4.icon.missile`. Each entry records the source game, location (ROM offset
  or `data.win` sprite/texture reference), format, compression, palette and size. Offsets and
  descriptions only; committed to the repo.
- **Extractor**: runs once after the user's files pass their hash checks; decodes every manifest entry
  into textures under `userdata/assets/`. Pinned hashes guarantee the offsets.
- **UI layouts** reference manifest IDs only; QuadM owns the layout, the user's games supply the pixels.
- **Formats per source**:

| Source | Graphics format | Location reference |
| --- | --- | --- |
| M1, M4 (GBA) | GBA LZ77-compressed tiles, 4bpp/8bpp, 15-bit palettes | metroidret/mzm and metroidret/mf decomps |
| M3 (SNES) | Super Metroid's own compression, SNES 4bpp tiles | sm_disassembly / strager disassembly |
| M2 (AM2R) | `data.win` texture pages (PNG) plus sprite table | Parsed from the user's 1.1 `data.win` (not GMX project files) |

- **Pre-verification screens** (first-run setup, choosing the user's files) cannot use game assets:
  they use minimal original QuadM art, which is also the fallback if an extraction fails.
- **Asset viewer**: a debug screen in the hub showing every extracted manifest entry, to verify
  extraction and preview the real look.
- **Mockups** show game assets as labelled placeholders ("M3 menu font"); the real look is checked in
  the asset viewer.
- **Reference sprite sheets** (e.g. The Spriters Resource) may be kept locally in `reference/` to pick
  assets and check the extractor's output. `reference/` is git-ignored; never committed.
- **For now**: all hub UI uses plain placeholders. No graphic design until the hub flow works.

## 8. Dependency fetching

- `deps.lock` (planned) lists every dependency: name, source URL, exact tag or commit, SHA-256.
- `scripts/setup.ps1` (Windows) and `scripts/setup.sh` (Linux) install the toolchain and fetch the
  pinned sources; nothing third-party is committed.
- Upstream versions are re-tested only when a new release appears, then the pin is bumped.

| Dependency | Source | Pin |
| --- | --- | --- |
| mGBA (libretro core) | [mgba-emu/mgba](https://github.com/mgba-emu/mgba) | Latest release tag at setup; record commit and SHA-256 |
| bsnes (libretro core) | [bsnes-emu/bsnes](https://github.com/bsnes-emu/bsnes) | v115 or later release tag |
| SDL | [libsdl-org/SDL](https://github.com/libsdl-org/SDL) | Release tag |
| CMake | [Kitware/CMake](https://github.com/Kitware/CMake) | Release binary |
| MSYS2 (Windows GCC) | [msys2/msys2-installer](https://github.com/msys2/msys2-installer) | Installer release; GCC packages from MSYS2's own repos |
| Upstream patchers (test oracle only) | Repos in SOURCES.md | Versions in SOURCES.md |

Open: MSYS2 and Linux distro packages are harder to pin exactly than GitHub tags. Record the GCC
version both setups produce and check it in CI.

## 4–7. Build baseline

- v1 = Vanilla + Realistic travel. Milestone 1: hub boots M3 and M1 from verified user ROMs and
  switches between them at the ship. Then add M4, then AM2R.
- The hub embeds a minimal libretro host: load core, run frame, video/audio/input callbacks,
  memory read/write via the core's memory maps, save RAM and save states.
- CMake drives the hub build on both platforms; cores are built from their pinned sources by the
  setup scripts using each core's own libretro makefile target.

## 3. Seed patching

Each upstream patcher does two jobs; QuadM splits them:

| Job | Examples | How QuadM does it |
| --- | --- | --- |
| Static code patches (same every seed) | VARIA basepatch `.ips`, MARS assembly, MZM AP base patch | Fetched from GitHub at pinned versions by setup (#17); applied by C++ at load |
| Per-seed data writes | Item placement, off-world item graphics, messages and hints, M3 door/area rando | One C++ seed writer per game, reading the QuadM seed file |

Per game:

- **M1, M3, M4**: approach B. Build order for each writer: item placement first, then text, then item
  graphics, then M3 door/area rando.
- **M2 (AM2R)**: ~~approach C, YAMS-CLI~~ superseded by #17: Multisquared, with the hub as its client.

Seed sources:

- **Archipelago mode**: the QuadM apworld runs inside Archipelago's own Python and writes the seed file.
  QuadM only applies it.
- **Offline mode**: a C++ fill over the logic data (logic-as-data option) writes the same seed file format.

Test oracle (approach A, development only):

- Keep the upstream patchers (VARIA, MZM patcher, MARS) in the dev environment, never in releases.
- For each test seed, patch the ROM both ways and compare byte for byte. Any difference is a bug in the
  C++ writer or upstream drift.
- Re-run the comparison whenever a vendored upstream version changes.

Cost accepted: re-implementing each seed writer and re-checking it on upstream updates.

## 2. Hub frontend

- C++ with SDL for window, input, audio and the hub map.
- mGBA's libretro core for M1 and M4; bsnes v115+ libretro core for M3 (see #6).
- AM2R as a child process with IPC.
- The module interface and the five v1 rules in ARCHITECTURE.md still apply, so cores can later be
  swapped for native ports.

## 1. License

- QuadM is GPL-3.0; full text in [LICENSE](../LICENSE).
- Ships no game data; users supply their own ROMs and AM2R 1.1.
