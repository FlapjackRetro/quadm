// SPDX-License-Identifier: GPL-3.0-or-later
// QuadM save slots (ARCHITECTURE.md, "Unified save slots"): QuadM slot N is file N in every game.
// Load Game lists which games have a save in the chosen slot and the player picks one. Cartridge
// games keep all three files in one save RAM image; the hub works out which file a save went to by
// which file's region changed, so each file gets its own resume snapshot.
#pragma once

#include "rom_verify.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace quadm {

constexpr int kSlots = 3;

// Where file N (0-based) of a cartridge game lives in its save RAM image.
struct SlotLayout {
    size_t base, stride, size;   // file n: [base + n*stride, +size)
    size_t backup;               // file n's backup copy: [backup + n*stride, +size); 0 = none
    uint8_t blank;               // byte value of an erased file
};
// nullptr for games without a layout (AM2R: one file per slot).
const SlotLayout *slot_layout(GameId id, bool maprando = false);

// Which file (1-3) differs between two save RAM images, 0 if none or unknown. Compares only the
// bytes both images have (mGBA reports a larger area before the game first touches it).
int changed_slot(GameId id, const uint8_t *before, size_t before_size, const uint8_t *after, size_t after_size);

// Whether file `slot` (1-3) holds a save: its region is neither blank (all 0x00 or all 0xFF) nor
// missing from the image.
bool slot_has_data(GameId id, const uint8_t *sram, size_t size, int slot, bool maprando = false);

// Erases file `slot` (1-3) in a save RAM image so the game sees an empty file: the file and its
// backup copy are blanked, and Super Metroid's checksums for it are reset to the empty pattern.
// Returns false if the image is too small for the layout.
bool erase_slot(GameId id, std::vector<uint8_t> &sram, int slot);

}  // namespace quadm
