// SPDX-License-Identifier: GPL-3.0-or-later
// Fusion seed writer: a C++ port of the MARS patcher (mars_patcher, MetroidAdvRandomizerSystem,
// GPL-3.0) as bundled in the pinned Fusion apworld, for the parts of a patch the apworld writes
// with QuadM's options (DECISIONS.md #19). MARS's data files (base patch, IPS patches, location
// table, character map, main hub graphics, minimap edits, credits lines) are read from the pinned
// apworld at patch time; the apworld's own side of the patch comes from data/patch/m4.json
// (tools/patch/fusion_template.py). tools/patch/fusion_reference.py runs the upstream Python on
// the same seed, and the output must match byte for byte.
#pragma once

#include "json.h"

#include <cstdint>
#include <string>
#include <vector>

namespace quadm::mf {

// Builds the MARS patch dict for a QuadM seed file (the apworld's generate_output, as
// fusion_apworld.py runs it): template is data/patch/m4.json.
// bank_dir: the stand-in sprite bank (DECISIONS.md #31) for another game's item with no look-alike.
bool patch_from_seed(const Json &seed, const Json &tmpl, Json &patch, std::string &error, const std::string &bank_dir = "");

// Applies a MARS patch dict to the user's Fusion (U) ROM. apworld_dir is the apworld's
// `metroidfusion` folder (deps/src/fusion-apworld/worlds/metroidfusion).
bool patch_rom(const std::vector<uint8_t> &vanilla, const std::string &apworld_dir, const Json &patch,
               const Json &tmpl, std::vector<uint8_t> &out, std::string &error);

enum class HintStation { None, OperationsDeck, Nexus };
// Point the station's English dialogue in the running randomized ROM at QuadM's terminal.
bool set_terminal_hint_dialogue(std::vector<uint8_t> &image, const std::string &apworld_dir, HintStation station,
                                std::string &error);

// Exposed for tests.
std::vector<uint8_t> rle_compress(const std::vector<uint8_t> &data);
std::vector<uint8_t> lz77_compress(const std::vector<uint8_t> &data);

}  // namespace quadm::mf
