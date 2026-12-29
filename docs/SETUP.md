# Playing QuadM

QuadM puts four Metroid games into one randomizer: Metroid: Zero Mission, AM2R, Super Metroid and
Metroid Fusion. You play them side by side from one program, travelling between them as you go;
the items can be shuffled within each game or across all four. This guide is for players
installing the Windows release (`QuadM-<version>-windows.zip`). To build QuadM yourself, see
[BUILD.md](BUILD.md).

The game labels used throughout QuadM follow the series: **M1** Zero Mission, **M2** AM2R,
**M3** Super Metroid, **M4** Fusion.

## 1. What you need

QuadM includes no game files. You need your own copies of:

| Game | File | Version |
| --- | --- | --- |
| Metroid: Zero Mission | `.gba` | USA |
| Super Metroid | `.sfc` or `.smc` | Japan/USA (a copier header is fine) |
| Metroid Fusion | `.gba` | USA |
| AM2R | `AM2R_11.zip` | the official 1.1 release zip, unopened |

File names don't matter: QuadM recognises each file by its contents (the hashes are in
[SOURCES.md](SOURCES.md)). Any other region or a modified ROM is turned down.

You can leave a game out of a playthrough, so you don't strictly need all four; New Game greys out
any game QuadM can't find.

QuadM also needs an internet connection once, while it installs AM2R (step 3), and for
Archipelago.

## 2. Unzip QuadM

1. Extract the whole ZIP to a folder you own, such as `Documents\QuadM`. Don't run QuadM from
   inside the ZIP, and avoid `Program Files`: QuadM keeps your saves and settings beside itself.
2. The ZIP holds one folder, `QuadM-<version>`, with `quadm.exe`, `quadm-install-am2r.exe`,
   `quadm-sprites.exe`, a `cores` folder (the emulators), `data`, the licences and
   `INSTALLATION INSTRUCTIONS.txt` (a short version of this guide).
3. Windows may warn that it doesn't know the program the first time you run it. Choose **More
   info**, then **Run anyway**.

## 3. Add your ROMs and AM2R

1. Copy your three ROMs and `AM2R_11.zip` into the QuadM folder (the one with `quadm.exe`). A
   `roms` folder inside it works too.
2. Run **`quadm-install-am2r.exe`**. It asks which AM2R to install:
   - **Both** (press Enter): needed to play every mode.
   - **Randomized only**: Multisquared, the AM2R used by every randomized mode.
   - **Vanilla only**: AM2R Community Updates, used only by Vanilla mode.

   It downloads AM2R's update files and UndertaleModTool and installs AM2R into QuadM's
   `userdata` folder, which takes a few minutes. When it says it's done, press Enter to close it.
   Your AM2R zip is only read; nothing outside the QuadM folder is changed.
3. Run **`quadm.exe`**. On its first start it finds your ROMs and makes the item pictures for
   the games you have ("please wait"), then shows the title screen. If a game's ROM wasn't found,
   the title screen names it.

A ROM added later is found the next time QuadM starts, or you can drag it onto QuadM's window on
any title screen. To install AM2R again (for example after adding the other version), use
**Options > Install AM2R**.

## 4. Controls

QuadM uses the same buttons in every emulated game and in its own menus, set in **Options >
Controls**. The defaults:

| Button | Keyboard | Controller |
| --- | --- | --- |
| D-pad | Arrow keys | D-pad (the left stick works too) |
| A | X | Right face button |
| B | Z | Bottom face button |
| X | S | Top face button |
| Y | A | Left face button |
| L / R | Q / W | Shoulder buttons |
| Start | Enter | Start |
| Select | Right Shift | Back / Select |

These are SNES positions: A is the right button and B the bottom one, so on an Xbox controller A
is **B** and B is **A**. The Game Boy Advance games use A, B, L, R, Start and Select.

In QuadM's own screens, **A** (or Start) chooses and **B** goes back. Enter, Esc and the arrow
keys always work there too, whatever your mapping, so a bad mapping can't lock you out.

### The hub menu (in a game)

The hub menu is how you switch games. Open it in Zero Mission, Super Metroid or
Fusion with:

- **Esc** or **F1** on the keyboard, or
- **L + R + Down + B** held together for two seconds on a controller.

It lists the games in this playthrough, **Options**, and **Quit QuadM**. Choose **Options** to
adjust volume, change controls, or resize the window. **Install AM2R** is grayed out during play
and is available from the main menu. B or Esc returns from Options to the hub. Press it again
to resume the current game. Emulated games pause while the hub is open or its window is out of focus.

Item finds, terminal hints, and errors appear during normal play. To see detailed save, emulator,
and delivery messages while troubleshooting, launch with `quadm.exe --verbose`.

Finishing a game marks it **cleared** in the travel hub and the slot's game list. The hub opens
with an unfinished game selected so you can travel immediately. Clearing the last game in the
playthrough starts QuadM's credits. After the roll, the farewell screen shows your seed's
active play time across all its games. Time in the hub and between sessions is excluded.
Press **Esc** to dismiss the screen. For a slot already in progress when
timing was added, the screen shows the time tracked since the update.
Clears stay with the slot until you restart or erase it.
If you already have AM2R Community Updates installed, run **Options > Install AM2R** for that
version to enable its ending signal.

### Remapping

**Options > Controls** lists each console button with its key and its controller input. Choose a
button, then press the key or controller button you want for it (Esc cancels). An input that was
already on another button swaps onto that one, so nothing is left unmapped. Changes are saved at
once; **Reset to defaults** puts everything back. **Test controller** shows a SNES controller and
a GBA that light up as you press each button; leave it with Esc, or by holding Start + Select for
two seconds.

AM2R is a separate program with its own controls: set them in AM2R's own options menu. QuadM
keeps that setup and uses it for both AM2R versions.

## 5. Options

| Option | What it does |
| --- | --- |
| ZM / SM / MF volume | Left/right: each emulated game's volume, in 5% steps. AM2R's volume is in AM2R's own options. |
| Controls | Remapping and the controller test (above). |
| Window size | Left/right: the window's size, in whole multiples of AM2R's 320x240 screen. AM2R's window always matches QuadM's; it takes a new size the next time AM2R starts. |
| Install AM2R | Installs (or reinstalls) AM2R from the zip in QuadM's folder, as in step 3. |

## 6. Starting a new game

Choose **New Game** on the main menu. On setup pages, use Up/Down to highlight a setting and Left/Right to change its value.
Press A or Enter on a setting to jump to **Continue**, then press it again to advance. On the **How to play**,
**Choose a mode**, **Item hints**, save slot, and starting game lists, use Up/Down and press A or Enter
once to pick the highlighted entry. B goes back one screen.

1. **How to play**: **Local Play** (default; a seed made on your computer) or **Archipelago**
   (join a multiworld room, section 9).
2. **Mode**:
   - **Vanilla**: every game as released, items where they always are.
   - **Single-world pool**: each game's items are shuffled within that game.
   - **Multi-world pool**: every game's items are shuffled across all the games you play. You'll
     find other games' items in each game, shown with their own game's picture; they reach their
     game the next time you play it.
   - **Shared majors**: as the multi-world pool, but each major upgrade exists once, and finding
     it in any game gives it to every game that has it (Varia found in Fusion is Varia in all
     four). Energy Tanks and ammo stay per game.

   After choosing either pooled mode, choose **Simple** (the default), **Precise**, or **Off**.
   With Simple hints, checking a major upgrade's original location prints its shuffled game and region
   in the terminal. Precise hints also name the exact pickup. In Multi-world pool, checking Super Metroid's Plasma Beam spot reveals where
   its copy went. In Shared majors, any participating game's Plasma Beam spot reveals the shared
   copy. If Fusion's goal requires Infant Metroids, use the Navigation station on the Ops Deck
   to print a list of all required Infant Metroids at the selected level of detail. You can use the station again
   to repeat the list. On AM2R's pause map, the down-arrow beside the Metroid icon shows how
   many Metroid DNA pickups remain in your current region. The Mines and Hydro Nest each
   have their own count. The gameplay HUD still tracks DNA needed for the goal.
   Launch with `quadm.exe --sphere-hints` to also show **Hint: next item** in the travel hub.
   This optional hint works with any of the three settings. Select it once for an area and again
   for the item and its exact location.
3. **Games**: use Up/Down to highlight a game and A or Enter to toggle it. Choose **Continue** when ready. The pooled modes (multi-world
   and shared majors) need at least two games. A game is greyed out when QuadM doesn't have it,
   or (for AM2R) when the AM2R that mode needs isn't installed.
4. **Logic**, one screen per game you play in a randomized mode: how much the game may ask of you
   to reach its items. Each choice is described on screen. The defaults are in bold:
   - Zero Mission: Easy, **Medium**, Hard; plus **Bosses required** (on: Mecha Ridley's door
     stays locked until Kraid, Ridley, Mother Brain and the Chozo Ghost are defeated).
   - AM2R: **Medium**, Hard.
   - Super Metroid defaults to VARIA, with Newbie, Casual, **Regular**, Veteran, Expert and Master.
     Experimental MapRandomizer defaults to **Vanilla**, which keeps the original room connections.
     **Small** shortens the game by omitting rooms and their checks and pickup hints. **Familiar**
     shuffles the full map while keeping the ship and bosses in their home areas. **Standard**
     keeps the ship in Crateria and Mother Brain in Tourian and favors short return paths. **Wild**
     allows longer return paths and more variation in area sizes. Map stations provide the
     information enabled by the MapRandomizer settings. Hints and spoiler logs use the selected
     backend's room names. [Super Metroid room reference](SM_PICKUP_ROOMS.md)
   - Fusion: Easy, **Medium**, Hard.
5. **When you finish a game** (pooled modes): **Release** (default; the items still in that game
   go to your other games) or **Keep** (you may need to go back into a finished game for another
   game's items).
6. **Morph Ball** (pooled modes with Zero Mission): **Zero Mission's spot** (default; Brinstar,
   as in the original) or **any game's sphere 1**. Read the warning on screen before choosing the
   second.
7. **Freed checks** (Shared majors): what the checks emptied by the removed copies hold:
   **Empty** (default) or **Extra ammo**.
8. **Slot**: one of the save slots. Choosing a slot in use asks first, and erasing it erases it in
   all four games.
9. **Where to start**: the games of the new playthrough. Choose any one to begin; each starts at
   its own title screen, where you start a new file as usual.

Each randomized slot gets a spoiler log, `userdata\slots\slot<N>.spoiler.txt`, if you need it.

### Refreshing the Super Metroid map pools

MapRandomizer selects shuffled layouts from local pools. To generate a new batch, open **Options → Refresh SM map pools → Generate 64 maps**. QuadM runs the GPU generator, shows how many layouts are ready, and estimates the remaining time. Allow about five minutes on an RTX 5080 with the model installed. On later visits the confirmation screen shows how long the last successful refresh took on your machine. Other GPUs and first-time setup can take longer.

The standard Windows setup requires Docker Desktop running with the WSL 2 Linux engine and NVIDIA GPU support. QuadM builds the local GPU image on the first refresh, which downloads several GB. A checkout with a configured native GPU runtime can use it directly. [Docker GPU setup](https://docs.docker.com/desktop/features/gpu/)

Each refresh installs 16 layouts apiece for **Small**, **Familiar**, **Standard**, and **Wild** in `userdata/map-pools/pool-v1.json`. QuadM replaces the previous batch after the entire new batch is ready. New seeds try the refreshed layouts first and can use the bundled pool if placement needs another map. Vanilla keeps its original layout. An existing seed file contains its own map. To reproduce a shuffled world after refreshing, use the saved `.seed.json`.

## 7. Moving between games

- **Travel**: every time you save in a game, QuadM asks **Travel (open hub)** or **Stay**. Stay is
  always selected first, so mashing through a save message never moves you; choose Travel
  deliberately, then pick the next game in the hub menu.
- **In Zero Mission, Super Metroid and Fusion** you can also open the hub menu at any time (Esc,
  F1 or the controller hold) and switch. You'll come back to your last save in that game, so save
  before you switch. (AM2R is the exception: it keeps your exact place, section 9.)
- **Coming back** to a game puts you straight back at your last save in it, without its title
  screen or file select.
- **Items for another game** (pooled modes): pick one up and the game it belongs to receives it
  as soon as you're playing that game, with a message, as if you had found it there.

## 8. Continuing a playthrough

Choose **Load Game**, then the slot. QuadM lists the playthrough's games:

- **saved**: choose it to go straight back to your last save there.
- **no save: starts at its title screen**: you haven't saved in it yet.
- **not in this playthrough**: left out at New Game.
- **Restart this seed**: erases the slot's progress in every game but keeps its seed, so you can
  play the same randomization again from the start. It asks first.

## 9. AM2R is different

AM2R isn't emulated: it's the real PC game, run by QuadM next to its own window. This changes a
few things:

- **Its own window**: while AM2R runs, QuadM's window hides and AM2R's sits exactly where it was,
  at the same size. Moving one moves the other.
- **Its own controls and volume**, set in AM2R's options (section 4). QuadM's mapping, Esc and the
  controller hold don't reach it: to leave AM2R, **save at a save station and choose Travel**.
- **It starts slower** than the emulated games the first time in a session, like any PC game.
- **Leaving it parks it**: when you travel to another game, AM2R is paused, muted and hidden, not
  closed, so coming back is instant and you continue exactly where you were, saved or not. It is
  closed for real when you quit QuadM, load another slot or erase the slot.
- **It doesn't pause** when QuadM loses focus, unlike the emulated games; pause it yourself.
- **Two versions**: Vanilla mode plays AM2R Community Updates; every randomized mode plays
  Multisquared. Each QuadM slot keeps its own AM2R save, separate from any AM2R you have installed
  elsewhere.
- **Don't close AM2R's window to switch games**: save and Travel instead, or anything since your
  last save is lost.

## 10. Archipelago

[Archipelago](https://archipelago.gg) is a multiworld randomizer: several players, each playing
their own game, share one item pool, so your items can be in their games and theirs in yours.
QuadM joins as one player: all the games of your QuadM playthrough are your one slot.

**Before the game** (the room's host does the generating):

1. The host needs QuadM's Archipelago world, `quadm.apworld`, in their Archipelago's
   `custom_worlds` folder. It needs Archipelago 0.6.8 or later.
2. You write a player YAML for the game **QuadM** (Archipelago's Options Creator makes one) with
   New Game's choices: the mode (multi-world pool or shared majors), the games, each game's logic,
   Zero Mission's bosses goal, Morph Ball and freed checks. Whether a finished game releases its
   items is the room's setting, not yours. Give the YAML to the host, who generates and hosts the
   room.
3. The host sends you the room's address (for example `archipelago.gg:38281`) and its password,
   if any. You don't need the `.apquadm` file from the generation: QuadM downloads your seed.

**Joining**:

1. **New Game > Archipelago**. Fill in **Server** (the address), **Slot name** (the name in your
   YAML) and **Password**, then **Connect**. To type in a field, choose it: the keyboard types,
   Enter finishes, Tab moves to the next field and Ctrl+V pastes. QuadM remembers the server and
   slot name for next time, never the password.
2. QuadM downloads your seed and shows it (your games and their logic). **Continue**, pick a save
   slot, and choose where to start. Your ROMs are written for this seed and QuadM joins the room.

**Playing** works as Local Play, plus:

- Your checks are sent to the room as you make them, and items other players find for you arrive
  in the game they belong to (Zero Mission names who sent them). Your own items found in your own
  games are given at once.
- Other players' items in your games show the Archipelago logo and their item's name.
- If the connection drops, QuadM reconnects by itself and sends anything you checked meanwhile.
- Finishing every game in your slot completes your goal in the room.
- The optional hub hint (`--sphere-hints`) only knows your own games. When what you need is in someone else's
  world, it says so; ask the room with `!hint` in Archipelago's text client.

**Continuing**: **Load Game** and the slot joins the room again before you play. If the room can't
be reached, the join screen offers **Password** (QuadM doesn't keep it between runs), **Connect**
to try again, and **Play offline**, which plays now and sends your checks once it can connect.

The player-side guide in the apworld,
[apworld/quadm/docs/setup_en.md](../apworld/quadm/docs/setup_en.md), says the same in short.

## 11. Item tracker (optional)

While QuadM runs, [PopTracker](https://github.com/black-sliver/PopTracker) can show which items you
have. QuadM writes its tracker pack to `userdata\tracker\QuadM.zip`: copy it into PopTracker's
packs folder (or drop it on PopTracker's window), load **QuadM**, then load a randomized slot in
QuadM; PopTracker connects by itself. More in [BUILD.md, "Item tracker"](BUILD.md#item-tracker-poptracker-decisionsmd-59).

## 12. Where things are kept

QuadM keeps what it makes in the `userdata` folder beside `quadm.exe`: your save slots
(`userdata\slots`, with each slot's seed and spoiler log and its AM2R saves), the installed AM2R,
the item pictures, and your settings and controls. AM2R's own settings, its controls among them,
are in `%LOCALAPPDATA%\QuadM-AM2R`, apart from any other AM2R you have installed.

## More

- [BUILD.md](BUILD.md): building QuadM from source, and more detail on everything here.
- [DECISIONS.md](DECISIONS.md): why QuadM works the way it does.
- [TODO.md](TODO.md): what's still to come.
- [SOURCES.md](SOURCES.md): the randomizers and logic QuadM builds on, and the ROM hashes.
