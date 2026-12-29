// SPDX-License-Identifier: GPL-3.0-or-later
// "Next item" hint for a pooled slot (DECISIONS.md #36, #56): the seed's playthrough (`spheres`)
// against the slot's ledger. Each game's logic is swept with the items the player has received;
// only locations reachable now are hinted, and only items that still gain a game something (more
// of it opens a location or the goal). Among those, earliest sphere first:
//   1. a major item (one of a kind in its game, or a shared major);
//   2. an expansion (Missile Tank, Energy Tank, ...) whose type its game has no copy of yet;
//   3. a Metroid (AM2R) or Infant Metroid (Fusion), once they are all that game still needs for
//      its goal ("late game", per game); never before;
//   4. another copy of an expansion (stuck on a count: a boss wanting more Missiles).
// "Done" once nothing left would gain any game anything. An Archipelago slot (#62) whose goals
// aren't all in reach yet but has nothing reachable left to gain from is "Waiting": what it needs
// is in another player's world (or behind it), which this slot's seed doesn't know.
#pragma once

#include "delivery.h"
#include "json.h"
#include "logic.h"
#include "varia_bosses.h"

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace quadm::hint {

// Formats one terminal hint event, including all lines from the same check or station.
std::string terminal_box(const std::vector<std::string> &lines);

// Built once from the local pooled seed. Vanilla checks and Fusion navigation stations
// map to hint lines. The AM2R pause map instead needs unchecked pickup IDs by region.
class RegionHints {
public:
    bool load(const std::string &logic_dir, const Json &seed, std::string &error);
    const std::vector<std::string> &at(const std::string &tag, const std::string &location) const;
    const std::map<mf::HintStation, std::vector<std::string>> &fusion_stations() const { return fusion_stations_; }
    bool am2r_dna_enabled() const { return am2r_dna_enabled_; }
    std::map<std::string, std::vector<int>> remaining_am2r_dna(const delivery::Ledger &ledger) const;

private:
    std::map<std::pair<std::string, std::string>, std::vector<std::string>> lines_;
    std::map<mf::HintStation, std::vector<std::string>> fusion_stations_;
    struct DnaPickup {
        std::string location, region;
        int game_id;
    };
    bool am2r_dna_enabled_ = false;
    std::vector<DnaPickup> dna_pickups_;
};

struct Hint {
    enum State { None, Next, Done, Waiting } state = None;
    int sphere = 0;              // 1-based
    std::string at;              // game tag of the location
    std::string location;        // its name in that game's logic
    std::string label;           // backend room label for display; location is the ledger key
    std::string area;            // the area it is in ("Golden Temple", "Green/Pink Brinstar")
    std::string owner, item;     // the item and its own game
    bool major = false;
    int tier = 0;                // 1-4, as above
    std::string key() const { return at + ":" + location; }
    std::string soft() const;    // "Something important in AM2R: Golden Temple"
    std::string where() const;   // "AM2R, Golden Temple: Spider Ball"
    std::string full() const;    // "Morph Ball (M3) at AM2R, Golden Temple: Spider Ball."
};

class Hints {
public:
    // Reads the logic of each randomized game in `seed` (progression items, pool counts, areas).
    bool load(const std::string &logic_dir, const Json &seed, std::string &error);
    // The hint for `ledger` (a slot of the same `seed`).
    Hint next(const Json &seed, const delivery::Ledger &ledger) const;

private:
    enum Kind { Major, Expansion, Metroid };
    struct Entry {
        std::string at, location, owner, item;
        bool major = false;
        bool shared = false;   // a shared major (#41): useful to its other games after its own ends
        Kind kind = Major;
        int loc = -1;          // the location's id in its game's logic
    };
    struct Game {
        logic::Game logic;
        varia::Bosses bosses;   // Super Metroid's boss rules
        logic::NativeFn native;
        std::set<std::string> metroids;   // items held back until late game (#56)
    };
    std::map<std::string, std::unique_ptr<Game>> games_;
    std::vector<std::vector<Entry>> spheres_;
    std::map<std::string, std::map<std::string, std::string>> areas_;   // tag -> location -> area
};

// The area of a location, from its name or its logic (`game_logic` is that game's logic file).
std::string area_of(const std::string &tag, const std::string &location, const Json &game_logic);

}  // namespace quadm::hint
