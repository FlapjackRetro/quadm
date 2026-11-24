// SPDX-License-Identifier: GPL-3.0-or-later
// Offline item placement over a QuadM logic file (DECISIONS.md #3: a C++ fill over logic data).
#pragma once

#include "json.h"
#include "logic.h"

#include <cstdint>
#include <string>
#include <vector>

namespace quadm::fill {

// Deterministic on every platform (std distributions are not), so a seed number always gives
// the same placements.
class Rng {
public:
    explicit Rng(uint64_t seed) : s_(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    uint64_t next();                 // splitmix64
    uint64_t below(uint64_t n);      // uniform in [0, n)
    double unit();                   // uniform in [0, 1)
    template <class T> void shuffle(std::vector<T> &v) {
        for (size_t i = v.size(); i > 1; --i) std::swap(v[i - 1], v[static_cast<size_t>(below(i))]);
    }

private:
    uint64_t s_;
};

struct Result {
    std::vector<int> placement;                  // location -> item id (-1: none / fixed)
    std::vector<std::vector<int>> spheres;       // playthrough, item locations only
    int attempts = 0;
};

// Single-world pool: the game's own items into the game's own locations. Early items go to
// sphere 1, progression by assumed fill, then filler (excluded locations get filler only).
// Fails if the playthrough cannot reach the goal and every location.
bool generate(const logic::Game &game, uint64_t seed, const logic::NativeFn *native, Result &out,
              std::string &error, int max_attempts = 100);

// Seed file section for one game (docs/LOGIC_FORMAT.md).
Json game_json(const logic::Game &game, const Result &r, const std::string &logic_file);

// ---- Multi-world pool (ARCHITECTURE.md "Randomization modes") ----
// Every game's items go into any game's locations. An item only counts in its own game: the
// games' logic stays separate and is joined only by the items that cross over.

// An item of one game: (game index into the world, item id in that game). Packed as
// game << 16 | item in placements; -1 is no item.
inline int pack_item(int game, int item) { return (game << 16) | item; }
// A check that holds nothing (shared majors' freed checks, DECISIONS.md #41). Written to the seed
// file as {"game": "none", "item": "Nothing"}.
constexpr int kNothing = -2;
inline int item_game(int packed) { return packed >> 16; }
inline int item_id(int packed) { return packed & 0xFFFF; }

// The name of game `tag`'s item in a multi-world pool: "Charge Beam (M1)".
std::string labeled_name(const std::string &tag, const std::string &item);

struct World {
    std::vector<const logic::Game *> games;
    std::vector<const logic::NativeFn *> natives;   // per game, may be null
    // Games whose early items stay in their own sphere 1 (DECISIONS.md #33): by default Zero
    // Mission, whose home save station needs its Morph Ball. Empty = every early item may go to
    // any game's sphere 1 (#29's rule, kept as an option).
    std::vector<std::string> own_early = {"m1"};

    // ---- Shared majors (DECISIONS.md #41): empty in a multi-world pool ----
    // One item that counts in every member's game: (game index, item id) per member, in tag
    // order. The first member is the copy placed; the others leave the pool.
    struct Shared {
        std::string name;
        std::vector<std::pair<int, int>> members;
    };
    std::vector<Shared> shared;
    // What the checks the dropped copies leave hold: nothing, or extra ammo of that game (ammo[g],
    // weights by item id).
    bool freed_ammo = false;
    std::vector<std::vector<std::pair<int, double>>> ammo;
};

struct MultiResult {
    std::vector<std::vector<int>> placement;              // [game][location] -> packed item or -1
    std::vector<std::vector<std::pair<int, int>>> spheres;  // playthrough: (game, location)
    int attempts = 0;
};

// Early items go to sphere 1 of their own game (World::own_early) or of any game, progression by
// assumed fill over the joined world,
// then filler. Fails unless the playthrough reaches every game's goal and every location.
bool generate_multi(const World &world, uint64_t seed, MultiResult &out, std::string &error,
                    int max_attempts = 100);

// Seed file section for game `g` of the world (placements name each item's own game). A shared
// major is written as the game's own member when it has one ({"game": <g>, "item": its name,
// "shared": group}), else as the placed copy with "shared" added.
Json game_json_multi(const World &world, size_t g, const MultiResult &r, const std::string &logic_file);

}  // namespace quadm::fill
