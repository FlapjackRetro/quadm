# QuadM Setup Guide

## Required software

- The QuadM hub, set up with your own ROMs of Metroid: Zero Mission (US), Super Metroid (US) and
  Metroid Fusion (US), and your own AM2R 1.1 (see QuadM's docs/BUILD.md).
- Archipelago 0.6.8 or newer, with `quadm.apworld` in its `custom_worlds` folder.

## Joining a multiworld

1. Write a YAML for the game `QuadM` (Archipelago's Options Creator, or the template it
   generates) and give it to the host.
2. Once the room is up, start the QuadM hub and choose New Game, then Archipelago.
3. Give the room's address (`archipelago.gg:12345`), your slot name and the room's password if it
   has one, then Connect. QuadM downloads your seed from the room, makes a save slot from it,
   writes the ROMs and joins the room.
4. Later, Load Game of that slot joins the room again. Play offline is there when the server
   can't be reached: your checks are sent once it can.

The `.apquadm` file in the generation's output holds the same seed; you don't need it.
