# Building QuadM

Milestone-1 groundwork: the hub loads one libretro core and plays one verified game.
Switching between games at the ship comes next.

## What the setup does

1. Installs or checks the toolchain (GCC, CMake, Ninja).
2. Fetches every dependency at the exact version pinned in [`deps.lock`](../deps.lock) and verifies it
   (commit SHA for git sources, SHA-256 for downloads). Nothing third-party is committed.
3. Builds the mGBA and bsnes libretro cores into `cores/`.
4. Builds the hub (`build/quadm`) and runs the headless tests.

## Windows

From PowerShell in the repo root:

```powershell
powershell -ExecutionPolicy Bypass -File scripts\setup.ps1 -Record
```

This installs MSYS2 to `C:\msys64` if missing (pinned installer), installs the UCRT64 GCC toolchain
with pacman, then runs `scripts/setup.sh` inside MSYS2.

## Linux

```bash
scripts/setup.sh --install-packages --record   # --install-packages: Debian/Ubuntu only, uses sudo
scripts/setup.sh --am2r-zip ~/path/AM2R_11.zip  # also install AM2R (see "Installing AM2R")
```

On other distros, install GCC, git, curl, make, ninja and SDL3's X11/Wayland/audio development
packages yourself, then run `scripts/setup.sh --record`.

## First run and pins

`deps.lock` ships with pins set to `-`. The first run with `--record` (`-Record` on Windows) fills in
the commit or SHA-256 it actually fetched. Review with `git diff deps.lock` and commit it. Every later
run without `--record` fails if anything fetched differs from the pins.

To bump a dependency: edit its ref or URL, set its pin to `-`, run with `--record`, re-test, commit.

## Build fixes to pinned sources

Some pinned sources predate current compilers. `scripts/setup.sh` applies minimal fixes to the
working tree after verifying the pinned commit (the pin itself is unchanged), and logs each one:

| Source | Problem | Fix |
| --- | --- | --- |
| mGBA 0.10.3 | Declares a CMake minimum below 3.5, rejected by CMake 4.x | Configure with `-DCMAKE_POLICY_VERSION_MINIMUM=3.5` |
| bsnes v115 | `nall/windows/guard.hpp` forces an old `__MSVCRT_VERSION__`, hiding C11 functions under MSYS2 UCRT | Remove that override |
| bsnes v115 | Defaults to `-march=native`, producing cores that only run on the build machine's CPU | Build with `local=false` |
| bsnes v115 | `std::runtime_error` used without `<stdexcept>` (GCC 13+) | Add the include to `nall/arithmetic.hpp` |
| bsnes v115 | Windows: the libretro link hardcodes `-lgomp` with `-static`, and MSYS2's GCC 16 has no static `libgomp.a` (`cannot find -lgomp`, found on a fresh install) | Windows only: drop `-lgomp` from that line, build with `openmp=false` (OpenMP only spreads rendering over several cores); old objects are rebuilt once |

QuadM feature patches live as files in `patches/<dependency>/` and are applied in order by setup
(skipped if already applied):

| Patch | Purpose |
| --- | --- |
| `patches/bsnes/0001-expose-memory.patch` | bsnes's libretro core exposes no memory; expose work RAM and cartridge RAM so the hub can read game state |
| `patches/sdl/0001-keep-xinput-without-directinput.patch` | Keep detecting XInput controllers on Windows if DirectInput fails to initialize |

## Running

Your own US ROMs; QuadM verifies them by SHA-1 and never stores them in the repo. The simplest way
(DECISIONS.md #44): put them in QuadM's folder, or a `roms` folder in it, and start `quadm`. It
finds them by their SHA-1, saves their paths to `userdata/games.cfg` and makes the stand-in
sprites before the title screen. A ROM can also be dropped on the window. Or give each one once
on the command line:

```bash
build/quadm --m3 "/path/to/Super Metroid.sfc" --m1 "/path/to/Zero Mission.gba" --m4 "/path/to/Fusion.gba"
build/quadm                 # QuadM's title screen
build/quadm --start m1      # development: straight into a game
build/quadm --hub           # development: the old hub menu
```

**Title screen** (decision #15): *Press Start* (Enter / Start), then New Game, Load Game, Options
(not yet) and Quit Game. A/Start or Enter selects, B or Esc goes back.

- **Load Game:** choose slot 1–3 (each shows which games have a save in it), then the game to
  resume (games the slot doesn't play are greyed out, and the hub menu leaves them out), or
  **Restart this seed** (decision #42): erase the slot's saves and checks but keep its seed, then
  choose where to start again. QuadM slot N is file N in every game.
- **New Game:** choose a mode (Vanilla, Single-world pool, Multi-world pool or Shared majors),
  then the games to play (decision #40: A turns a game on or off; any combination,
  two or more for a multi-world pool; a game without its ROM stays off), then a slot; if it's in use you're asked to confirm, and file N is then erased in all four games
  (with the slot's own folder, if it was randomized). Then choose the game to start in.
- **Single-world pool** (decisions #22, #23): each game's items are shuffled within that game. New
  Game runs the fill and writes the slot's seed file (`userdata/slots/slot<N>.seed.json`), then
  makes randomized Zero Mission, Super Metroid and Fusion ROMs from your verified ROMs in
  `userdata/slots/slot<N>/` (a few seconds; anything missing, like a ROM or Multisquared, is
  reported on the slot screen and nothing is kept). Those three games keep their saves and
  snapshots in that folder too (`slot<N>/saves/`), so randomized and vanilla slots never share a
  save file. AM2R runs as Multisquared, and the hub sends it the seed's placement and answers its
  checks with the items. Logic, patch data and the pinned apworlds are read from the repo
  (`data/`, `deps/src/`), next to or one folder above the hub.
- **Seed record:** each slot has `userdata\slots\slot<N>.cfg` (seed, mode, travel mode; decision
  #16). New Game currently starts slots in **Permissive** travel (decision #24, while testing):
  every save offers the travel prompt. Until Options exists, set `travel=realistic` there to get it
  only at a game's home. F2 in a game shows the slot, mode, travel and seed.
- **Music:** AM2R's Hydro Station theme loops on the title screens until a game launches, read from your AM2R
  install (needs `scripts\install-am2r` and the stb_vorbis decoder that setup fetches).

On Windows the hub is `build\quadm.exe`; setup copies the runtime DLLs it needs next to it, so it
runs from a normal shell or a double-click. Cores are found in `cores/` beside or above the
executable (override with `--cores <dir>`). Saves go to `userdata/saves/<m1|m3|m4>.srm` (a randomized
slot's: `userdata/slots/slot<N>/saves/`).

**Switching games** (placeholder until ship-based travel): press **Esc** or **F1** to open the hub
menu, pick a game with the D-pad and A/Start; B or Esc closes the menu. (Select+Start no longer
opens it: it is part of Super Metroid's warp-to-start, DECISIONS.md #39.)
Switching writes the current game's save RAM first, like powering off a console: only in-game
saves carry over.

**Travel at home** (Realistic mode): saving at a game's home pauses the game and offers
*Travel (open hub)* or *Stay*. Homes: Super Metroid and Fusion, the ship; Zero Mission, the save
station near the start. **F2** toggles a debug overlay showing the values the hub reads (area,
station/room, game state, saves seen).

Controls: keyboard and any number of controllers work at once (all drive player 1). Controllers
SDL recognises use its gamepad support (XInput, DirectInput and HID on Windows, evdev on Linux),
bound by position; any other controller works through its raw buttons, hats and axes once bound.
The defaults are like the original consoles:

| Console button | Gamepad | Keyboard |
| --- | --- | --- |
| D-pad | D-pad or left stick | Arrow keys |
| B | Bottom face button | Z |
| A | Right face button | X |
| Y | Left face button | A |
| X | Top face button | S |
| L / R | Shoulders | Q / W |
| Start / Select | Start / Select | Enter / Right Shift |

GBA games use A, B, L, R, Start and Select from the same layout. Esc quits (or closes the menu).

**Options > Controls** (decision #26) remaps them: each console button (L, R, Select, Start, the
D-pad, Y, X, B, A) has one key and one controller input. Pick a button and press the input you
want; one another button already uses is swapped onto that button. The bindings drive QuadM's own
screens (A selects, B goes back), the travel prompt, Super Metroid (bsnes) and the GBA games
(mGBA), and are saved in `userdata/input.cfg`. AM2R keeps its own key map (its options menu);
QuadM copies a change made there to both AM2R variants (`userdata/am2r-controls.ini`, decision #28).
**Test controller** shows a SNES controller and a GBA that light up as the console buttons are
pressed (the GBA has no X or Y); leave with Esc or by holding Start + Select for 2 seconds. Enter,
Esc and the arrow keys always work on QuadM's screens, whatever the bindings, so a bad mapping
can't lock you out. Reset to defaults restores the table above.

Super Metroid and the GBA games pause while the QuadM window is in the background (another
window has focus) and carry on when you return to it.

The terminal shows item finds, hints, game clears, and errors during play. For troubleshooting,
launch with `quadm.exe --verbose` to also see save and resume activity, AM2R link updates,
Fusion delivery details, and emulator debug output. Detailed core logs can slow Windows consoles.

## Installing AM2R

AM2R runs as its own program (decisions #12, #14, #21). Install it once from your own AM2R 1.1 zip,
either with setup (`scripts/setup.sh --am2r-zip <zip>`, `setup.ps1 -Am2rZip <zip>`) or on its own.

**Windows: `quadm-install-am2r`** (DECISIONS.md #43), built with QuadM, needs no MSYS2: put
`AM2R_11.zip` in QuadM's folder and run `build\quadm-install-am2r.exe` (double-click works; it
finds the folder and the zip), or Options > Install AM2R in the hub. It downloads the pinned
patch data and UndertaleModTool with Windows' own curl and checks them against deps.lock and
`data/am2r/am2r-cu.sha256`. Started from Explorer it asks which AM2R to install (both,
randomized only, vanilla only; #45), and afterwards removes its downloads. `--zip`,
`--only vanilla|multiworld`, `--force`; `install-am2r.ps1` uses it when it is built:

```powershell
build\quadm-install-am2r.exe --zip C:\path\to\AM2R_11.zip
powershell -ExecutionPolicy Bypass -File scripts\install-am2r.ps1 -Zip C:\path\to\AM2R_11.zip
```

**Linux** (and Windows before QuadM is built, or with `--record`), the shell script:

```bash
scripts/install-am2r.sh ~/path/AM2R_11.zip [--only vanilla|multiworld] [--force] [--record]
```

This checks the zip's SHA-1 and installs two variants, each the way the AM2RLauncher does it on
that platform, then runs QuadM's own patch (`patches/am2r/quadm.csx`) on the finished install with
the pinned UndertaleModTool CLI:

- **Windows:** extract AM2R 1.1, patch `AM2R.exe` and `data.win` with the variant's xdelta files,
  copy its extra files.
- **Linux:** the launcher's Linux layout: `AM2R.exe` is patched into GameMaker's Linux runner
  (`runner`), `data.win` into `assets/game.unx`; the zip's other files go into `assets/` with the
  `.ogg` names lowercased, then the variant's extra files. Patch data comes from the Linux release
  of Multisquared and the launcher's Linux Community Updates repo; UndertaleModTool is its Ubuntu
  CLI build. The runner is **32-bit**: `setup.sh --install-packages` enables i386 packages and
  installs its libraries (plus `patchelf`). Like the launcher's patcher (`--patchopenssl`), the
  install points the runner's OpenSSL 1.0.0 dependencies (no longer shipped by distros) at libcurl.
  The runner still requires the version `OPENSSL_1.0.0`, which libcurl lacks, so
  `scripts/weaken-openssl-versions.py` marks that requirement weak (glibc then only warns; AM2R
  never calls those functions). It warns about any 32-bit library still missing, and the hub says
  so if the runner can't start.

| Folder | Variant | Used for |
|---|---|---|
| `userdata\am2r` | AM2R Community Updates 1.5.5 (pinned patch data from the launcher's own repo) | vanilla QuadM (default) |
| `userdata\am2r-multiworld` | Multisquared (pinned release) | randomized QuadM; `--am2r-multiworld` |

QuadM's patch makes AM2R keep its files in `%LOCALAPPDATA%\QuadM-AM2R` (not `%LOCALAPPDATA%\AM2R`;
on Linux `~/.config/QuadM-AM2R`, not `~/.config/AM2R`),
loads a slot directly when the hub asks, skips the controller screen and, for Multisquared,
connects to the hub. `-Only vanilla` or `-Only multiworld` installs one variant; `-Force`
reinstalls (`--only`, `--force` in the shell script).

### Playing AM2R from the hub

Choose **m2 AM2R** in the hub menu. The hub starts `userdata\am2r\AM2R.exe` (Community Updates; with
`--am2r-multiworld`, `userdata\am2r-multiworld\AM2R.exe` and the TCP link) centred over its own
window. The hub window is 4:3 (960×720 times the Windows display scale to start, e.g. 1440×1080
at 150%; it is not resizable by dragging: window size will be an Options setting). The display scale is included because AM2R isn't
DPI-aware, so Windows enlarges its window by that factor, while QuadM's sizes are real pixels. The hub
passes AM2R the display settings it wants in its boot file, and QuadM's patch applies them through
AM2R's own options code (which saves them to AM2R's config.ini): Widescreen off, so the HUD is laid
out for 4:3, windowed, and Scale = the largest whole multiple of 240 that fits the hub's height
(after dividing out the display scale; 3 by default), so AM2R opens the same size as the hub. The
hub never writes AM2R's config.ini itself: a partial file stops AM2R writing its defaults, and its
controller mappings then read back wrong. `--widescreen` makes the
hub 1280×720 and turns AM2R's widescreen on (1278×720). The hub never resizes AM2R's window
itself: GameMaker only resizes its drawing surface when the game does it, so an outside resize
crops the picture. The other games keep their own aspect ratio inside the hub window.

- **Saves are kept per QuadM slot** (decision #25): each slot's AM2R save is a file in
  `userdata/slots/slot<N>/am2r/<vanilla|multiworld>/save`. When a slot starts AM2R, the hub puts
  only that save into AM2R's save folder (as `save1`), so AM2R's file select never shows another
  slot's game, and copies every save AM2R makes back to the slot. Saves found there from before
  (when QuadM slot N was AM2R file N) are adopted by their slots once, with a copy in
  `userdata/am2r-backup/`. The staging file records the slot's absolute save path. When it
  names a different installation or contains an older relative path, QuadM backs up the
  staged files and starts from the selected installation's own slot.
- With a save: AM2R loads it directly (no title screen, no file select).
- Without one: AM2R stops at its title screen; start a new game there (any file).
- Development paths (`--start m2`, the F1 menu with no slot loaded) use whatever is in AM2R's
  folder, as before.
- Multisquared only: AM2R connects to the hub by itself (no Options > Multiworld step), and the
  hub hides once it has. With Community Updates the hub hides straight away.

Save at the ship: the hub comes back with the travel prompt. **Travel** parks AM2R and opens the
hub menu; **Stay** hides the hub again. Closing AM2R yourself also returns to the hub menu.

**Parking** (any switch from AM2R to another game, travel or the F1 menu): the hub mutes AM2R in
the system mixer, hides its window and freezes it (Windows: per-app mute through the audio
session, `ShowWindowAsync`, `NtSuspendProcess`; Linux: `pactl` mute, X11 unmap, `SIGSTOP`). The
link keeps its connection but sends nothing while parked. Choosing AM2R again resumes it where it
was, in under a second; the menu shows it as *(parked)*. A parked AM2R is closed properly (resumed,
unmuted, then asked to close) when the hub quits, when you load a different QuadM slot, or when
New Game erases a slot. `--am2r-close` restores the old behaviour (close on every switch).
AM2R also dies with the hub if the hub crashes (Windows: kill-on-close job object; Linux:
`PR_SET_PDEATHSIG`); a mute left over from that is cleared the next time AM2R starts.

**Linux:** the hub runs on X11 (XWayland on a Wayland desktop; set `SDL_VIDEO_DRIVER=wayland` to
override), because AM2R's runner is an X11 program and the hub has to move and hide its window.
Muting uses `pactl` (`pulseaudio-utils`, which works with PipeWire too).

Focus after a ship save: Windows only lets the program that handled the latest input take the
foreground, and while AM2R runs that is AM2R, so the hub coming back can be left without
keyboard/controller focus. The hub retries for about 2 seconds: it sends a zero-distance mouse
move (making it the latest input), briefly makes its window topmost, and attaches to the
foreground thread's input before asking for focus. As a fallback the hub also reads the controller
while it isn't focused (SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS), so the prompt works either way;
while it is hidden behind AM2R it ignores the controller. AM2R still sees the same button presses,
so the travel prompt always opens on **Stay**, in every game (decision #24: the A that dismisses a
"saved" message must not switch games), and it ignores input for 0.5 s and until all buttons are
released. The hub keeps watching AM2R while the prompt or the menu is open. Starting a new AM2R
game writes its save file right away; that first write never offers travel.

With `--am2r-multiworld` the placement is a stand-in (majors at their own locations, Missile Tanks
elsewhere, Metroids at the Metroid locations). Multisquared only grants what the client sends back
(decision #14), so the link answers every reply with the items of the locations the game reports
as checked, looked up in the placement it sent (`{"cmd":"items"}`, the full list each time).
`tools\am2r-test-client.ps1` sends the same placement without the hub (and no items). F2 shows
the link status, items sent and the last save seen.

## Volume

The emulated games are turned down to sit closer to AM2R, which is the quietest. Defaults:
Zero Mission and Fusion 0.3, Super Metroid 0.4 (tentative, tuned by ear). Change them in `userdata\games.cfg`
(`m1.volume=0.5`, range 0–1; the lines are added on first run), or use the volume rows in Options or the hub menu (Esc), which change the running game at once.

## Direct-to-gameplay loads

Entering a game from the hub resumes at its last in-game save, skipping the title screen and
file select:

- **M1, M3, M4:** when the game saves, the hub snapshots the emulator (`userdata\saves\<tag>.resume`)
  and restores it next time. The snapshot is ignored (title screen instead) if the save file
  changed since or the core build differs. A game with no snapshot yet boots normally.
- **M2 (AM2R):** the hub writes `quadm_boot.ini` into `%LOCALAPPDATA%\QuadM-AM2R`; QuadM's AM2R
  patch reads it at the title screen, deletes it, connects to the hub and loads the newest save
  slot.

`--vanillasaves` turns this off: games boot to their title screens and file selects as before, and
no snapshots are written. (AM2R still connects to the hub by itself.)

## Generating a seed (offline)

`quadm-seed` builds with the core (no SDL). It reads `data/logic/*.json` and writes a seed file
(docs/LOGIC_FORMAT.md) for a single-world pool (each game's items stay in that game) or, with
`--multi`, a multi-world pool (one pool across the games, DECISIONS.md #29).

```bash
build-test/quadm-seed --seed 42 --out seed.json            # all four games; spoiler in seed.spoiler.txt
build-test/quadm-seed --multi --seed 42 --out seed.json --spoiler spoiler.txt   # one pool, spoiler log named (--no-spoiler: none)
build-test/quadm-seed --from userdata/slots/slot3.seed.json --spoiler slot3.spoiler.txt   # spoiler of an existing seed
build-test/quadm-seed --multi --no-release --seed 42 --out seed.json   # finished games keep their items (#38)
build-test/quadm-seed --m1-logic hard --m1-bosses --seed 42 --out seed.json   # Zero Mission's preset and goal (#48)
build-test/quadm-seed --m3-logic veteran --seed 42 --out seed.json   # Super Metroid's VARIA preset (#49)
build-test/quadm-seed --m4-logic hard --seed 42 --out seed.json   # Fusion's preset; default medium (#50)
build-test/quadm-seed --m2-logic hard --seed 42 --out seed.json   # AM2R's preset; default medium (#57)
build-test/quadm-seed --shared --seed 42 --out seed.json   # shared majors (#41); --freed-ammo, --early-anywhere
build-test/quadm-seed --from userdata/slots/slot3.seed.json --hint userdata/slots/slot3/checks.json   # a slot's next-item hint (#36)
python -I tools/logic/check_seed.py seed.json              # independent check with the Python sweep
```

Super Metroid's boss fights run a C++ port of VARIA's boss math (`src/varia_bosses.cpp`); to
check an SM seed with VARIA's own code, add the SM apworld folder:
`check_seed.py seed.json data/logic <worlds/sm>`.

## Stand-in sprites (DECISIONS.md #31)

`quadm-sprites` exports every item's pickup sprite from your own ROMs and AM2R install into
`userdata/sprites` (never committed), then imports the ones AM2R has no look-alike for into your
Multisquared data file. The hub runs it on start whenever the bank lacks a ROM it has or AM2R's
Multisquared install (DECISIONS.md #44); scripts/setup runs it after building, and the AM2R
installers after installing Multisquared. By hand:

```bash
build/quadm-sprites                       # ROMs from userdata/games.cfg
build/quadm-sprites --m1 zm.gba --m3 sm.sfc --m4 mf.gba --no-am2r
```

The hub (and `quadm-patch --sprites userdata/sprites`) uses the bank when it writes a randomized
ROM. Without it, other games' items with no look-alike show the AP logo as before.

## Item tracker (PopTracker, DECISIONS.md #59)

While the hub runs it serves item tracking over UAT on `ws://localhost:65399` (44444 when that
port is taken; the console says which). It writes a PopTracker pack to
`userdata/tracker/QuadM.zip` whenever the sprite bank or `data/tracker` changes (a `QuadM` folder
instead in builds without miniz); the pictures come from the bank, so build it first (above).

1. Install [PopTracker](https://github.com/black-sliver/PopTracker) (a recent release).
2. Copy `userdata/tracker/QuadM.zip` into one of PopTracker's pack folders, such as
   `Documents/PopTracker/packs`, or drop it on PopTracker's window (again after a QuadM update),
   and load "QuadM".
3. Start QuadM and load a randomized slot. PopTracker connects on its own, shows the seed's
   games (one grid each, or the shared-majors layout) and fills in items as they're found.
   Unrandomized games and the title screen show nothing.

## Writing a randomized ROM (offline)

`quadm-patch` turns a seed file and your own ROM into a randomized ROM, for Zero Mission (`m1`,
DECISIONS.md #18), Super Metroid (`m3`, #20) and Fusion (`m4`, #19). It reads the pinned apworlds from `deps/src`
(scripts/setup fetches them), so run it from the repo root or pass `--deps` and `--patch-data`.

```bash
build-test/quadm-patch --seed seed.json --rom "Metroid - Zero Mission (USA).gba" --out m1-seed.gba m1
build-test/quadm-patch --seed seed.json --rom "Super Metroid (Japan, USA) (En,Ja).sfc" --out m3-seed.sfc m3
build-test/quadm-patch --seed seed.json --rom "Metroid Fusion (USA).gba" --out m4-seed.gba m4
```

To check them against the upstream patchers (dev only, needs Python 3):

```bash
python -I tools/patch/mzm_reference.py deps/src/mzm-apworld seed.json data/logic/m1.json \
    "Metroid - Zero Mission (USA).gba" m1-ref.gba
python -I tools/patch/fusion_reference.py deps/src/fusion-apworld/worlds/metroidfusion seed.json \
    "Metroid Fusion (USA).gba" m4-ref.gba
python -I tools/patch/sm_reference.py deps/src/archipelago/worlds/sm seed.json \
    "Super Metroid (Japan, USA) (En,Ja).sfc" m3-ref.sfc
cmp m1-seed.gba m1-ref.gba && cmp m3-seed.sfc m3-ref.sfc && cmp m4-seed.gba m4-ref.gba
```

After an apworld update, regenerate the patch data (the SM one needs two seed files):
`python -I tools/patch/fusion_template.py deps/src/fusion-apworld/worlds/metroidfusion data/patch/m4.json`,
`python -I tools/patch/sm_template.py deps/src/archipelago/worlds/sm data/patch/m3.json seedA.json seedB.json`.

## Rebuilding after code changes

Windows: `powershell -ExecutionPolicy Bypass -File scripts\build.ps1` (rebuilds, runs the tests,
refreshes the runtime DLLs). Linux: `deps/tools/cmake/bin/cmake --build build`.

## The apworld (Archipelago, DECISIONS.md #60)

For a Windows release, run `scripts\setup.ps1` and `scripts\build-maprando.ps1` first.
The latter prepares the pinned sibling MapRandomizer checkout, builds the Rust helper and installs
the offline map pools. Then run `scripts\make-release.ps1 -Version <version>`. The zip includes
the helper, its runtime data and the worker used by **Refresh SM map pools**.

The first MapRandomizer ROM installs the pinned Mosaic base patches. For an offline playtest,
run `MapRandomizer\install-maprando-base.ps1 -Archive <path-to-maprando-mosaic.tar.zst>`
in the extracted release using the archive cached by the developer build.

`make-release.ps1` includes `quadm.apworld` in the Windows zip and stamps it and the hub's
seed metadata with the release version. To build the world separately, use:

```bash
python tools/apworld/build.py                       # build/quadm.apworld
python tools/apworld/build.py --version 0.5.3        # match a specific release
python tools/apworld/build.py --dir <archipelago>/worlds   # unzipped, for an Archipelago checkout
```

Put `quadm.apworld` in Archipelago's `custom_worlds` folder (Archipelago 0.6.8 or newer). Its
tests need a full clone of the pinned Archipelago (reference only, never committed):

```bash
git clone --depth 1 --branch 0.6.8 https://github.com/ArchipelagoMW/Archipelago deps/ap-ref
python tools/apworld/test_quadm.py                  # about 5 minutes
```

They check the boss math against VARIA, the compiled rules against QuadM's reference sweep for
every preset, solo seeds in each mode against the same sweep, and multiworlds through
Archipelago's own playthrough. Generation needs two of Archipelago's Python packages,
at the versions its requirements.txt pins (the test prints the command when they're missing):

```bash
python -m pip install PyYAML==6.0.3 typing_extensions==4.15.0
```

The others it imports but never uses (schema, pathspec, bsdiff4) are replaced by stand-ins from
tools/apworld/harness when they aren't installed.

## Joining an Archipelago room (DECISIONS.md #61)

New Game > Archipelago: give the server (`archipelago.gg:38281`, `localhost`, or a full
`wss://` / `ws://` address), the slot name from your YAML and the room's password if it has
one, then Connect. QuadM downloads its seed from the room, makes a slot from it and joins the
room to play (DECISIONS.md #62); Load Game of that slot joins again. "Play offline" on the join
screen plays without the room: checks are sent when it connects. Secure
connections (`wss://`) need Mbed TLS, which setup fetches into `deps/src/mbedtls` (deps.lock);
a build without it says "plain ws:// only" on that screen and CMake warns. On Windows it links
`crypt32` and `bcrypt` (MSYS2 has both).

## Tests only (no SDL, no cores)

```bash
cmake -S . -B build-test -DQUADM_BUILD_HUB=OFF
cmake --build build-test
ctest --test-dir build-test --output-on-failure
```

The tests use a small fake libretro core (`tests/fake_core.c`) to check loading, frame
callbacks, input, memory access, save RAM round-trips and unload/reload, plus SHA-1 test vectors.
AM2R tests build synthetic save files (junk bytes included), parse a real Multisquared reply, and
run the TCP link against a fake game on a loopback port. The fill tests generate seeds for a
small test world and for all four committed logic files, and check each playthrough. The VARIA
boss port is checked against `data/logic/m3_native_vectors.json`: 600 inventories x 9 fights,
computed by VARIA itself.
