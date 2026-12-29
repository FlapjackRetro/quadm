// SPDX-License-Identifier: GPL-3.0-or-later
// Randomizing a QuadM playthrough: the seed file (fill, docs/LOGIC_FORMAT.md) and the per-game
// randomized ROMs (seed writers, DECISIONS.md #18-#20). Used by the hub at New Game and by the
// quadm-seed / quadm-patch command-line tools.
#pragma once

#include "json.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace quadm::randomize {

// Where the data the fill and the writers read lives: QuadM's logic and patch templates, and the
// pinned apworlds scripts/setup fetched (DECISIONS.md #18: read at patch time, never copied).
struct Dirs {
    std::string logic = "data/logic";
    std::string patch = "data/patch";
    std::string deps = "deps/src";
    std::string sprites;   // the stand-in sprite bank (userdata/sprites, DECISIONS.md #31); empty: none
    std::string map_pools = "userdata/map-pools";
};

// Display only. Placement lookup, hint triggers and the ledger keep the canonical check key.
std::string location_label(const Json &seed, const std::string &tag, const std::string &location);

std::string release_version(const Dirs &dirs, const std::string &build_version);

// The per-game seed every game's fill uses: the slot's seed mixed with the game's tag.
uint64_t game_seed(uint64_t seed, const std::string &tag);

// Shared majors (DECISIONS.md #41): a multi-world pool where a major found in any game counts in
// every game that has it (data/logic/shared_majors.json). Pass to make_seed_file with
// multi_world set.
struct SharedOptions {
    bool freed_ammo = false;   // the checks dropped copies leave: extra ammo, not nothing
};

// Logic presets (DECISIONS.md #48, #49): a game's logic file in data/logic for a preset. Zero
// Mission has easy / medium / hard and the bosses goal (m1.json is medium with Mecha Ridley open,
// m1-hard-bosses.json and so on); Super Metroid stores its MapRandomizer rules in the seed.
// Fusion has easy / medium / hard (m4.json is easy, as before, though New
// Game defaults to medium: m4-medium.json, m4-hard.json; #50); AM2R medium / hard (m2.json is
// hard, the apworld's own rules; New Game defaults to medium, m2-medium.json; #57).
struct LogicChoice {
    std::string preset;     // "": the game's default (Basic skill for Super Metroid)
    bool bosses = false;    // Zero Mission: Mecha Ridley's door needs the bosses
    struct MapOptions {
        std::string quality = "Default", objectives = "Bosses", doors = "Ammo";
        std::string start = "Ship", animals = "No", layout = "Vanilla", source = "Local";
    };
    std::string progression{}; // MapRandomizer item progression, default Normal
    MapOptions map{};
};
// A game's presets, easiest first, and its default; none for a game without presets.
const std::vector<std::string> &logic_presets(const std::string &tag);
const std::vector<std::string> &sm_progression_presets();
std::string default_preset(const std::string &tag);
std::string base_preset(const std::string &tag);   // the preset in <tag>.json
std::string logic_file(const std::string &tag, const LogicChoice &choice);
// An empty filename denotes seed-specific MapRandomizer rules. read_seed_logic handles both forms.
std::string seed_logic_file(const Json &seed, const std::string &tag);
bool read_seed_logic(const std::string &dir, const Json &seed, const std::string &tag, Json &doc, std::string &err);

// A seed file: each game in `randomized` (indexed m1..m4) is filled from its logic; the others
// are written as {"randomized": false}, plus "played": false for a game `played` turns off
// (DECISIONS.md #40; such a game is never randomized). Single-world pool fills each game on its own; with
// `multi_world` the randomized games share one pool (fill::generate_multi). `log` gets a line
// per game (single) or for the world (multi). early_anywhere (multi only): Zero Mission's early
// item may go to any game's sphere 1 too, instead of its own (DECISIONS.md #33). release_on_goal
// (multi only): a finished game releases its remaining locations to the others (#38).
bool make_seed_file(const Dirs &dirs, uint64_t seed, const std::array<bool, 4> &randomized,
                    const std::string &quadm_version, Json &out, std::string &err,
                    std::vector<std::string> *log = nullptr, bool multi_world = false,
                    bool early_anywhere = false, bool release_on_goal = true,
                    const std::array<bool, 4> &played = {true, true, true, true},
                    const struct SharedOptions *shared = nullptr,
                    const std::array<LogicChoice, 4> &logic = {});

// The seed's spoiler log (DECISIONS.md #35): seed, mode and options; the playthrough sphere by
// sphere, progression items only (by each game's logic); then every location, game by game.
// Items carry their game's label in a multi-world pool ("Morph Ball (M1)").
bool spoiler_text(const Dirs &dirs, const Json &seed, std::string &out, std::string &err);

// Whether `tag` has a seed writer (m1, m3, m4; AM2R is randomized through Multisquared instead).
bool has_writer(const std::string &tag);

// The randomized ROM for `tag` from the user's verified ROM image.
bool patch_game(const Dirs &dirs, const std::string &tag, const Json &seed, const std::vector<uint8_t> &rom,
                std::vector<uint8_t> &out, std::string &err);

}  // namespace quadm::randomize
