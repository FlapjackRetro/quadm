// SPDX-License-Identifier: GPL-3.0-or-later
// A QuadM save slot's seed record (DECISIONS.md #16): everything chosen at New Game that later
// rules depend on. Stored as userdata/slots/slot<N>.cfg ("key=value" lines), written by New Game,
// read by Load Game and kept for the whole playthrough.
#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace quadm {

enum class Mode { Vanilla, SingleWorldPool, MultiWorldPool, SharedMajors };
enum class Travel { Realistic, Permissive, Speed };

const char *mode_key(Mode m);       // "vanilla", "single-world-pool", ...
const char *mode_label(Mode m);     // "Vanilla", "Single-world pool", ...
const char *travel_key(Travel t);   // "realistic", "permissive", "speed"
const char *travel_label(Travel t);

// The four games in the order of their tags: m1 Zero Mission, m2 AM2R, m3 Super Metroid, m4 Fusion.
constexpr std::array<const char *, 4> kGameTags = {"m1", "m2", "m3", "m4"};
int game_index(const std::string &tag);   // 0-3, -1 if unknown

// An item's name with its game's label, as the multi-world pool names it: "Charge Beam (M1)".
// Game "none" (shared majors' empty checks) is just the item: "Nothing".
std::string labeled_item_name(const std::string &tag, const std::string &item);

struct SeedRecord {
    // 2: adds `randomized`. A format-1 record has none, and gets the default for its mode.
    // 3: adds `games` (played). Records before it have none: all four are played. Read from the
    // file; write_seed always writes the current format.
    int format = 3;
    uint64_t seed = 0;                        // drives every random choice of the playthrough
    Mode mode = Mode::Vanilla;
    Travel travel = Travel::Realistic;        // what the player plays with now (may change)
    Travel logic_travel = Travel::Realistic;  // what the seed's logic was generated for (fixed)
    // Which games this playthrough randomizes, indexed like kGameTags (ARCHITECTURE.md, "any
    // combination"): a vanilla game keeps its own items in place. Vanilla mode: none. The other
    // modes default to all four. Fixed at New Game, like the seed.
    std::array<bool, 4> randomized{};
    // Which games this playthrough plays at all (DECISIONS.md #40): any combination, at least one.
    // An off game is in no pool, has no goal, and isn't offered in Load Game or the hub menu.
    // Fixed at New Game. A game that is off is never randomized.
    std::array<bool, 4> played{true, true, true, true};
    std::string am2r = "community-updates";   // AM2R variant (DECISIONS.md #14)
    std::string created;                      // ISO 8601, local time
    std::string quadm_version;
    bool sm_maprando = false;   // SM's rotating in-game save files use MapRandomizer's layout
    bool adopted = false;                     // made for saves that predate seed records
    // Archipelago (DECISIONS.md #61): the room the seed came from; empty for a local seed. The
    // password isn't kept: it's asked for again when the hub connects.
    std::string ap_server;                    // as the player typed it ("archipelago.gg:38281")
    std::string ap_slot;                      // the slot name
    std::string ap_seed_name;                 // the room's seed name (RoomInfo)
    bool is_archipelago() const { return !ap_server.empty(); }

    bool is_randomized(const std::string &tag) const;
    bool is_played(const std::string &tag) const;
    int played_count() const { return int(played[0]) + played[1] + played[2] + played[3]; }
    // The games chosen at New Game: turns the others off (and unrandomized), and sets the AM2R
    // variant from AM2R's flag again.
    void set_played(const std::array<bool, 4> &games);
    bool any_randomized() const { return randomized[0] || randomized[1] || randomized[2] || randomized[3]; }

    // New Game: a fresh random seed, current time, this QuadM version. Randomizes every game in
    // any mode but Vanilla; AM2R runs as Multisquared when it is randomized (DECISIONS.md #17),
    // Community Updates otherwise.
    static SeedRecord fresh(Mode mode, Travel travel, const std::string &quadm_version);
};

// The default for a mode: none for Vanilla, all four otherwise.
std::array<bool, 4> default_randomized(Mode mode);

bool write_seed(const std::string &path, const SeedRecord &r);
bool read_seed(const std::string &path, SeedRecord &r);   // false if missing or unreadable

// Whether a playthrough may switch its travel mode to `to`; "" if allowed, otherwise why not.
//   - Speed is fixed for the whole seed (its fast travel changes what is reachable).
//   - Realistic <-> Permissive is fine when the logic was generated for Realistic, the stricter
//     mode: you can always walk back to a game's home.
//   - A seed generated for Permissive can't switch to Realistic: you could have left a game
//     somewhere you can't walk back from without items found later in other games.
std::string travel_switch_check(const SeedRecord &r, Travel to);

// Whether a save offers travel under travel mode `t`: Realistic only at a game's home;
// Permissive and Speed at any save.
bool save_offers_travel(Travel t, bool at_home);

}  // namespace quadm
