// SPDX-License-Identifier: GPL-3.0-or-later
// Zero Mission seed writer: a C++ port of the MZM apworld's ROM patcher (patcher/__init__.py and
// its modules, lilDavid/Archipelago-Metroid-Zero-Mission, MIT). It reads the pinned apworld's
// data files (base patch, symbols, charmap, item sprites) and the user's own ROM; nothing derived
// from the game is stored in QuadM. tools/patch/mzm_reference.py runs the upstream patcher on the
// same input, and the output must match it byte for byte.
#pragma once

#include "json.h"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace quadm::mzm {

struct PlacedItem {
    int location_id = 0;           // the apworld's location number (0..100)
    std::string item;              // an MZM item name ("Morph Ball", "Nothing", ...)
    std::string sprite;            // sprite name; empty = the item's own
    std::optional<std::string> message;  // custom pickup text ("line 1\nline 2"); none = the item's
    // QuadM stand-in (DECISIONS.md #31): its own 4-frame graphics (512 bytes) and palette (32);
    // used instead of `sprite` when set
    std::vector<uint8_t> custom_gfx, custom_pal;
};

struct Config {  // patcher SeedConfig; defaults are QuadM's (the apworld defaults, DECISIONS.md #17)
    std::string goal = "vanilla";  // vanilla | bosses | metroid_dna
    std::string difficulty = "normal";
    bool remove_gravity_heat_resistance = true;
    bool power_bombs_without_bomb = true;
    bool buff_power_bomb_drops = false;
    bool separate_hijump_springball = false;
    bool skip_chozodia_stealth = true;
    bool chozodia_requires_mother_brain = false;
    bool start_with_maps = true;
    bool reveal_maps = true;
    bool reveal_hidden_blocks = true;
    bool skip_tourian_opening_cutscenes = true;
    int elevator_speed = 2;
    int metroid_dna_required = 5;
};

struct PatchInput {
    std::string player_name;
    std::string seed_name;
    Config config;
    std::vector<PlacedItem> locations;
    std::map<std::string, int> start_inventory;            // item -> count (majors: 1)
    std::map<std::string, std::string> story_text;         // "Intro", "Escape 1", "Escape 2"
    // The apworld's Plasma Beam hint (patch.py), shown after Mother Brain: "Could I find the
    // Plasma Beam <location_text><player_text>?". Built into "Escape 2" when set.
    std::optional<std::pair<std::string, std::string>> plasma_hint;
    bool all_layout_patches = true;
};

// Builds the patch input for QuadM's seed file: seed is the whole seed file, logic is m1.json.
// apworld is the pinned MZM apworld (deps/src/mzm-apworld), for another game's item sprites.
// bank_dir: the stand-in sprite bank (userdata/sprites), for another game's item with no
// look-alike; empty = AP logos only.
bool input_from_seed(const Json &seed, const Json &logic, PatchInput &in, std::string &error,
                     const std::string &apworld = "", const std::string &bank_dir = "");

// Zero Mission's sprite for another QuadM game's item: the apworld's look-alike ("match series")
// when it has one, else the AP logo (progression or plain).
std::string offworld_sprite(const std::string &apworld, const std::string &owner, const std::string &item,
                            bool progression);

// data_dir: the apworld's patcher/data folder (deps/src/mzm-apworld/patcher/data).
bool patch_rom(const std::vector<uint8_t> &vanilla, const std::string &data_dir, const PatchInput &input,
               std::vector<uint8_t> &out, std::string &error);

// Exposed for tests.
std::vector<uint8_t> lz10_decompress(const uint8_t *data, size_t size);
std::vector<uint8_t> lz10_compress(const std::vector<uint8_t> &data);
std::vector<uint8_t> rle_decompress(const uint8_t *data, size_t size);
std::vector<uint8_t> rle_compress(const std::vector<uint8_t> &data);
bool bsdiff_patch(const std::vector<uint8_t> &src, const std::vector<uint8_t> &patch, std::vector<uint8_t> &out,
                  std::string &error);

// The AP client's side, for the hub's delivery (DECISIONS.md #30).
struct ClientItem {   // items.py ItemData: what gIncomingItem takes
    int type = 0, acquisition = 0, bits = 0, sound = 0;
};
bool client_item(const std::string &name, ClientItem &out);
// make_item_message(first, second).to_bytes() with the pinned apworld's charmap and widths
// (data_dir = deps/src/mzm-apworld/patcher/data); empty with `error` set on failure.
std::vector<uint8_t> item_message_bytes(const std::string &data_dir, const std::string &first, const std::string &second,
                                        std::string &error);
// The RAM symbols (ewram, iwram) of extracted_symbols.json: name -> GBA address.
bool ram_symbols(const std::string &data_dir, std::map<std::string, uint32_t> &out, std::string &error);

}  // namespace quadm::mzm
