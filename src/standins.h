// SPDX-License-Identifier: GPL-3.0-or-later
// Stand-in sprites (DECISIONS.md #31): exporting every QuadM item's pickup sprite from the user's
// own games into the sprite bank (sprites.h), and choosing which items need one in another game.
#pragma once

#include "randomize.h"
#include "sprites.h"

#include <string>
#include <vector>

namespace quadm::standins {

// Exports game `tag`'s (m1, m3 or m4) item sprites from the user's verified ROM into the bank:
//   m1  Zero Mission: the apworld's item sprites in a patched ROM (statue graphics cut from the ROM)
//   m3  Super Metroid: the item graphics in the ROM, coloured with each palette row's most common
//       colours across the tilesets
//   m4  Fusion: MARS's item sprites in a patched ROM (its base patch, applied to the ROM)
// AM2R's come from its data.win through UTMT (patches/am2r/sprites-export.csx).
bool export_game(const randomize::Dirs &dirs, const std::string &tag, const std::vector<uint8_t> &rom,
                 const sprites::Bank &bank, std::vector<std::string> *log, std::string &error);

// Bank item names: each game's own item names (its logic file's), so a seed's placements look
// them up directly.

}  // namespace quadm::standins
