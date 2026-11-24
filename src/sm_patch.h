// SPDX-License-Identifier: GPL-3.0-or-later
// Super Metroid seed writer (DECISIONS.md #20): rebuilds the Super Metroid apworld's ROM writes
// (VARIA's RomPatcher plus the apworld's multiworld tables, Archipelago 0.6.8 worlds/sm) for a
// QuadM seed. The constant part comes from data/patch/m3.json (tools/patch/sm_template.py: the
// order of IPS patches, VARIA's own inline patches and constant writes); IPS files and sprites
// are read from the pinned apworld at patch time; the seed-dependent writes are ported here.
// tools/patch/sm_reference.py runs the upstream Python on the same seed; the output must match.
#pragma once

#include "json.h"

#include <cstdint>
#include <string>
#include <vector>

namespace quadm::sm {

// apworld_dir: the apworld's `sm` folder (deps/src/archipelago/worlds/sm). bank_dir: the stand-in
// sprite bank (DECISIONS.md #31) for another game's item with no look-alike.
bool patch_rom(const std::vector<uint8_t> &vanilla, const std::string &apworld_dir, const Json &seed,
               const Json &tmpl, std::vector<uint8_t> &out, std::string &error, const std::string &bank_dir = "");

// The colours items are drawn with: the eight background palette rows (128 colours), each
// colour the most common value over the 29 tilesets, and per row the colours (bits 1-15) that
// are the same in every tileset. `rom` is headerless.
void item_palette(const std::vector<uint8_t> &rom, uint16_t cgram[128], uint16_t stable[8]);

// CPython's random.Random(seed).randint(0, 0xFFFF), exposed for tests.
std::vector<uint32_t> python_randint16(uint64_t seed, int count);

}  // namespace quadm::sm
