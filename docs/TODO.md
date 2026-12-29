# QuadM — Next steps

The working list, in the order we plan to take it. Design detail and the longer-term to-dos stay in
[ARCHITECTURE.md](ARCHITECTURE.md); settled choices go to [DECISIONS.md](DECISIONS.md).

Last updated 2026-11-20 (Windows playtest of the 11-19 and 11-20 work).

## Where things stand

- Logic for all four games is extracted to `data/logic/*.json` and checked against the apworlds.
- `quadm-seed` fills single-world and multi-world pool seeds; every seed file gets a spoiler log
  beside it (#35). `quadm-patch` writes Zero Mission, Super Metroid and Fusion ROMs.
- The hub plays all four games on Linux, Vanilla, Single-world pool and Multi-world pool, with
  per-slot saves, travel and AM2R through Multisquared. Playtested on Linux (slot 3, a
  multi-world pool): items cross between games and arrive (#30), other games' items show their
  own game's sprite (#31, #32), AM2R controls work with an SN30 (#28).
- Added 2026-11-18, built and unit-tested but **not played yet**: the next-item hint in the
  Select+Start menu (#36), volume rows in Options and the Select+Start menu (#37), release of a
  finished game's items (#38, a New Game choice for multi-world pools).

## Windows catch-up (after the Linux stretch)

Done 2026-11-19: setup (SDL 3.2.30, stb_image), the new files build on Windows, the unit tests
pass, `quadm-sprites` runs, and parking (#21) works on Windows. Two Windows-only bugs fixed on
the way: AM2R save detection read file times in whole seconds (MinGW's `std::filesystem`; now the
Win32 call), and the sprite colour match used `1L << 40` (32-bit `long` on Windows).
Super Metroid's tanks and ammo are in the sprite bank now, from the common room elements
(DECISIONS.md #31; the four exports checked by eye, and Super Metroid's missile seen in Fusion,
2026-11-19). A slot's GBA ROMs keep the stand-ins they were built with: delete them and the hub
rebuilds them from the slot's seed file. Third, found the same day: `quadm-sprites` crashed writing AM2R's stand-in atlas (so Windows AM2R
showed AP sprites for other games' items). `sprites.cpp` declared stb's functions by hand, and
stb 1.18 had changed `stbi_write_png`'s stride to `ptrdiff_t`: on Windows x64 that argument is
on the stack and its upper half was garbage. It now includes stb's own headers. `quadm-sprites`
also prints a crash report (exception, module offsets) on Windows.

## Played 2026-11-19

- Release (#38): a Linux multi-world slot played to completion. Done.
- Hint (#36): works; reworked since (#56, "Hint rework" below).
- Volume (#37): works as designed. Defaults still by ear: tune on Windows (the Linux laptop's
  speakers aren't trustworthy for it).
- Super Metroid in slot 3: delivery messages and stand-in sprites look right.

## Earlier milestones

1. ~~Smoke-test the three writers in the hub~~ done (played through slot 2 and slot 3).
2. ~~Super Metroid seed writer~~ done (DECISIONS.md #20).
3. ~~AM2R through Multisquared~~ done: the seed's placement, other games' items with names and
   sprites, delivery over the link (#21, #29-#32).
4. ~~Hub integration~~ done (#23).
5. **Bundle the writers' runtime data.** Today `quadm-patch` reads `deps/src/...` from the repo. A
   player install needs the apworld data files copied next to the hub (install step, not committed).

## Multi-world pool (DECISIONS.md #29)

- Delivery (#30), stand-ins (#31, #32), release (#38), hint (#36): played (Linux slot 3 to the
  end; Super Metroid and Fusion stand-ins checked 2026-11-19). Run `build/quadm-sprites` again
  after giving the hub new ROMs or a new AM2R install.
- Playtest Super Metroid's room-specific pickup colours. Compare Fusion's keycards and AM2R's
  Energy Tank in motion, including Wrecked Ship power states and rooms with animated palettes.

## Played 2026-11-20 (Windows)

- Release-style install on a clean machine (#43, #44): done.
- Shared majors (#41) and choosing the games at New Game (#40): done.
- Emulated games filling the window (#51) and the start screen's "start at title": done.
- Credits roll: works; the final list of names isn't settled yet (see "Credits roll" below).

## Next

- **Up next: play QuadM in Archipelago** (the user, 2026-11-16; next, 2026-11-20): offer the multi-game randomizer as part of
  an Archipelago multiworld, alongside offline play. Needs:
  - a **`quadm.apworld`**: built (DECISIONS.md #60, 2026-11-21): Multi-world pool and Shared
    majors, the same presets as New Game, from the same logic files as the offline fill;
    generation tested in a harness, not yet in a real multiworld. Next on this side: have the
    writers draw other players' items (`"game": "ap"` placements: Archipelago's sprite, the
    item and player named);
  - a **client**: New Game > Archipelago downloads the slot's seed (#61) and the hub plays it
    over the room (#62, 2026-11-21): checks out, items in for all four games, the goal. Tested
    against a fake room only; next, a real multiworld (the user). Later: show the room's item
    and chat messages in the hub; a hint from the server when the next item is in another world
    (the hub's hint says only that it is, #62; Archipelago's hints cost the room's hint points,
    so the player asks for it); controller text entry (an on-screen keyboard); keyboard only
    for now.
  - **Shared majors must work in Archipelago too** (the user, 2026-11-16): a shared major is one AP
    item; when it arrives (from QuadM's own games or another player), the client activates it in
    every game that has it. The apworld's logic and pool follow the shared-majors rules (done,
    #60); the client side is still to do.

- **Release layout** (the install itself works on a clean Windows machine, 2026-11-20): decide
  what goes beside quadm.exe in a real release (item 5 under Earlier milestones: the writers'
  data files, `deps.lock`, `patches/am2r`, `data/`), and Linux's own installer.

- `tools/logic/check_seed.py` doesn't know shared majors yet (#41).

- **AM2R pickup text.** Investigate why collecting an AM2R-exclusive item in AM2R does
  not show an in-game pickup message. Compare it with a foreign pickup in the same seed.

## Soon after

- **Item tracker** (#59, the user, 2026-11-21): built, not played yet. The hub serves PopTracker
  over UAT; load `userdata/tracker/QuadM.zip` in PopTracker (copy it to
  Documents/PopTracker/packs, or drop it on PopTracker's window). Watch for: the layout switching when a slot starts, counts while a game is
  parked, Super Metroid's checks in single-world seeds (read from the basepatch's send queue,
  until now only used in pooled seeds), and whether the grids want a different order. PopTracker
  and UAT (black-sliver) belong in the credits once those are settled. Later: Archipelago seeds
  through PopTracker's own AP connection, and the in-logic tracker (Parked) could become map
  locations in this pack.


- **Hint rework** (#56, the user, 2026-11-21): built, not played yet. Only what is reachable now;
  majors, then the first copy of each expansion type, Metroids only in each game's late game,
  extra copies only when a game is stuck on a count. Watch for: hints that point somewhere the
  player can't reach (logic and play disagreeing), and whether one Energy Tank per game is
  enough (the user may raise it to two).

- **Controller shortcut for the hub menu** (#39, #52): L+R+Down+B held two seconds, built
  2026-11-20, not played yet.

- **Parked (2026-11-19): stereo biased right after loading into Fusion**: very likely the Linux
  laptop's hardware; revisit only if it shows up on another machine. Notes from the investigation (the user, 2026-11-17, slot 3,
  entering M4 from the hub): the balance was off until a hub prompt interrupted the game, then
  normal. Leads: the prompt pauses and resumes the SDL audio stream (main.cpp), so the stream's
  state at load is suspect: a half stereo frame queued at start would shift left/right by one
  sample until the stream is paused and its queue drained; or the snapshot restores the GBA's
  sound panning registers mid-update and the next sound write corrects it. Check whether it
  happens with every resumed snapshot, only Fusion, or only after another game's audio stream.
  Update (same evening): it also happened mid-play, going through doors on the Main Deck, so not
  only at load. Next: does it happen in a single-world Fusion slot (no delivery writes), and in
  vanilla Fusion through the hub? MARS sets stereo on by default (`stereo_default`), so compare
  with the in-game Mono setting too.
  Update: all three cores and AM2R (its own process and audio stream) do it, so it is very likely
  the machine's audio (output device, PipeWire/PulseAudio), not QuadM. Close once confirmed with
  an app outside QuadM.

- Fill: a swap step when the fill gets stuck (Fusion's two-location sphere 1 retries ~20 times).
- **Window size** (#46; games fill the window since #51, played 2026-11-20): check on a 125% / 150%
  display that AM2R is sharp and exactly the hub's size (the HighDpiAware layer), that each
  window follows the other when dragged, and on Linux (X11) that following doesn't jitter.

## Later

- **Expose more AM2R and Fusion randomizer settings.** The [settings inventory](RANDOMIZER_SETTINGS.md)
  lists upstream choices, QuadM's current values, and the generator, game client, ROM, or hint changes
  each option needs.

- **Evaluate MapRandomizer as a possible Super Metroid base.** Its skill assumptions define
  which tricks a seed may require. Its progression presets (Normal, Tricky, Technical,
  Challenge, Desolate) influence when key items become available, how often harder allowed
  tricks gate progress, and how much ammo and health the player can collect along the way.
  On the vanilla map, compare Normal and Technical at the same skill level. Track how many
  independent routes advance the seed, whether a trick is required for completion, and
  whether a late area such as Lower Norfair holds a required pickup beyond the Ridley fight.
  For local Multi-world Pool and Shared Majors, include unlocks from the other games when
  evaluating those routes. Compare adapting QuadM's cross-game fill with replacing the SM
  logic and ROM patches while preserving cross-game delivery.
  [MapRandomizer](https://github.com/blkerby/MapRandomizer) · [Progression settings](https://maprando.com/generate)

  On `experiment/sm-maprandomizer`, local Super Metroid seeds can use VARIA or experimental MapRandomizer revision
  `dbeaac351c4e758970c51db5951c11ac9299ca4c`. With that checkout beside QuadM and Rust
  installed, run `.\scripts\build-maprando.ps1` and build QuadM normally. The helper reads
  the upstream data locally during generation and ROM writing. The build script prepares the
  pinned submodules, vanilla Mosaic patches, and offline Small, Familiar, Standard and Wild layouts. Options can refresh all four local pools using the player's GPU. Old slots and Archipelago seeds retain their writer.

  After AM2R logic, the Super Metroid backend picker defaults to VARIA Randomizer with Regular
  difficulty. Selecting experimental MapRandomizer opens its three setup pages. Left and Right cycle the highlighted setting.
  Skill assumptions run from Basic through Medium, Hard, Very Hard, Expert and Extreme.
  Item progression offers Normal, Tricky, Technical and Challenge. The defaults are Basic
  and Normal, with Default quality of life, Bosses objectives, the vanilla map, Ammo doors,
  a ship start, and Save the animals set to No. QoL sets the item markers: Off uses Simple, Low uses Uniques, Default uses 3-Tiered, and
  High and Max use 4-Tiered. Infant Metroids and Metroid DNA use the small missile dot in every tier.
  Use `--m3-skill basic --m3-layout familiar` to select Familiar from the CLI. Layout choices are
  `vanilla`, `small`, `familiar`, `standard` and `wild`. Small uses only pickups and objectives present in the layout.
  The [pickup room reference](SM_PICKUP_ROOMS.md) pairs VARIA and MapRandomizer names by physical check.
  For example, `quadm-seed --m3-skill very-hard --m3-progression tricky m3` selects
  Very Hard skill and Tricky progression for a local Super Metroid seed. Single-world seeds
  use the native item placements. Pooled seeds use the inventories from MapRandomizer's route
  as prerequisites for the corresponding checks in QuadM's fill. These are conservative
  requirements. A player can discover other routes. The seed stores its map, doors, rules and
  placements so hints and ROM rebuilding use the same world.

  Foreign pickups use the exported Zero Mission, AM2R and Fusion sprites, matched to the
  room's Mosaic palettes with fixed rows across animation frames. Simple map markers remain
  dots. Empty checks and missing sprites use the Q fallback. Newly patched ROMs show the
  original Super Metroid title sequence with QuadM's silver-blue subtitle. Remaining experiment work
  includes evaluating progression across game combinations. The earlier
  apworld also derives regions from MapRandomizer's progression steps.
  [Tagged apworld source](https://github.com/lordlou/Archipelago/tree/v0.119.4/worlds/sm_map_rando)

- **Potential roadmap item (deferred): vanilla door locks in MapRandomizer.** No near-term implementation is planned. The supported door presets are Blue, Ammo, and Beam.
  The test generator supplies 66 directional ammo locks before item placement. All 104
  vanilla-lock seeds and their 104 Ammo controls passed the solver and ROM writer with visible
  markers (48 multi-world, 48 shared majors, and 8 SM-only per door set).
  In bsnes, the HUD and pause map updated independently for both pickup orders in Cathedral,
  Speed Booster Hall, and Etecoon Energy Tank Room, and both door-opening orders on the two
  Green Brinstar Main Shaft tiles. The green Landing Site exit and yellow Kihunter exit into
  the Moat also retained their one-way locks.
  Check the five overlapping tiles in a generated vanilla-lock ROM with
  `python tools/maprando/tests/visible_doors.py <test-rom.sfc>`.
  If revisited, account for escape-state changes and the powered/unpowered Electric Death Room.
  The solver test used the union of room states.

- **Investigate late-game visits in Fusion and AM2R.** Playtests have covered much of the
  early game, some of the mid game, and little of the late game. Super Metroid's Golden Four
  already require visiting their boss areas, and Zero Mission offers **Bosses required**.
  For local Multi-world Pool and Shared Majors seeds, evaluate placing Metroid DNA or Infant
  Metroid pickups at checks deep in Fusion and AM2R. Count how many copies are reachable
  without visiting those areas, since players can skip the deep pickups if the earlier copies
  satisfy the goal. For Fusion, also evaluate increasing the number of required Infant Metroids.
  Compare seed logic with playtest routes before changing placement rules or goal counts.

- **Randomizer difficulty** (the user, 2026-11-20; DECISIONS.md #48-#50). **Built 2026-11-20,
  not played yet:** Zero Mission (Easy / Medium / Hard and Bosses required), Super Metroid
  (VARIA's six presets) and Fusion (Easy / Medium / Hard, Medium by default). AM2R Medium (default)
  and Hard built 2026-11-21 (#57; both checked against the apworld): Medium covers The Tower so
  far; the user may send other areas.

- **Credits roll** (the user, 2026-11-19, layout 2026-11-20). **Built 2026-11-20, played: works;
  the final names aren't settled.**
  Main > Credits (centred at the foot of the screen, past Quit Game) fades the menu out and
  scrolls `data/credits/credits.txt` up from the bottom; B leaves, A held runs it faster, and it
  returns to the menu at the end. The names come from `data/credits/contributors-raw.tsv`
  (`scripts/fetch-contributors.ps1`, plus lists added by hand) and the AM2R readmes. Still to do:
  check it against licenses/THIRD-PARTY.txt from make-release so no project is left out, refresh
  the names when a source is bumped, and maybe play it after a slot's last game is beaten. The
  debug font is ASCII, so accented letters show without their accents (Torbjorn, Andreas).

      METROID: ZERO MISSION
        all contributors of the MZM apworld
        all contributors of the MZM PopTracker pack
        all contributors of the MZM disassembly

      AM2R
        all contributors of the AM2R apworld
        all contributors of AM2R Community Updates
        all contributors of AM2R Multisquared
        all contributors of the AM2R PopTracker pack
        original author(s) of AM2R

      SUPER METROID
        all contributors of VARIA Randomizer (RandomMetroidSolver)
        all contributors of the SM PopTracker pack
        all contributors of the SM disassembly & port

      METROID FUSION
        all contributors of the Fusion apworld
        all contributors of the MARS patcher (bundled in the Fusion apworld)
        all contributors of the Fusion PopTracker pack
        all contributors of the Fusion disassembly

      CREATIVE ACKNOWLEDGEMENTS
        Archipelago
        SMZ3
        Quad Rando
        Super Metroid Map Rando

- Default travel mode for players: New Game uses Permissive while testing (DECISIONS.md #24).
- Multisquared asks for `musMonsterAppear.ogg`, which neither its Linux nor its Windows profile
  ships (a Community Updates file): no sound there. Upstream; check whether the launcher's
  install has it.

- Shared-pool rulings: done (#41; no local-only toggle for unique items, #54).
- **Zero Mission's Morph Ball choice in the multi-world pool** (#55): built 2026-11-20, not played
  yet.
- Volume: the menu setting is done (#37); still open: measured per-game defaults (by ear today),
  and AM2R's own volume settings.
- Linux AM2R (DECISIONS.md #21): runs, saves, travel prompt, parking, sizing and centring work
  (2026-11-16), and switching between all four games. Parking also played on Windows (2026-11-19).
- QoL survey across the reference randomizers (ARCHITECTURE.md "QoL"): not started.

## Parked

Not before the first outside playtest unless noted (the user, 2026-11-20).

- **In-logic tracker in the hub menu** (the user, 2026-11-18; parked 2026-11-20, revisit after the
  first outside playtest): show what the player can check next,
  per game and area, without spoiling what's there. All the pieces exist:
  - what is checked: the slot's ledger (`slots/slotN/checks.json`, DECISIONS.md #30);
  - what the player holds: each game's start inventory plus its items at checked locations
    (`delivery::owed`, the same list delivery uses);
  - what is reachable: each game's logic swept with that inventory (`logic::sweep`, as the fill
    does; in a multi-world pool each game separately, since items only count in their own game).
  In logic but unchecked = reachable locations with an item that the ledger doesn't have, grouped
  by the logic's regions (their `hint`, e.g. "in Brinstar") with counts per game, on a page of the
  Select+Start menu, **as plain text** (the user: keep it simple; no map), e.g. a line per game
  and area with its count and location names. Still to decide: whether to show what becomes
  reachable with one more item ("next steps"). Refreshed on every hub visit. Limits: the
  ledger only knows checks made since the hub started recording (fine for new slots), boss events
  count as done once reachable (as in the fill), and vanilla games have no ledger yet.

- **Next-item hint for single-world slots** (parked 2026-11-20: single-world may be an
  unpopular mode): done for multi-world pools (DECISIONS.md #36); single
  -world slots keep no ledger of checks yet. In AM2R the menu (and so the hint) opens only through
  Travel at a save: the hub ignores the controller while AM2R has the window.
- **Remap AM2R's controls from QuadM** (the user, 2026-11-17; parked 2026-11-20, revisit after
  the first outside playtest): a workaround for controllers whose
  buttons AM2R's own joypad menu can't see (DECISIONS.md #28: the SN30 on Linux). Options >
  Controls gets an AM2R page: press each button for each AM2R action, QuadM writes the raw button
  numbers (Compatibility Mode on) into its master copy, which goes to both AM2R variants.

- GitHub release (parked 2026-11-20: after more building and testing): the Multisquared gate is closed (DECISIONS.md #34). GitHub gets no development
  history (a fresh repo from a clean tree, as planned).

- **Zero Mission's Metroid DNA goal** (no plans to build yet): DNA items in the pool, the way to the end locked until the
  chosen number is found (a New Game choice beside Bosses required, #48; its own logic files).
- **Fusion's navigation-room hints** (no plans to build yet) (the apworld's EnableHints): would need hints chosen across
  QuadM's pool; design it with the hint tweak (#36) and the in-logic tracker.
