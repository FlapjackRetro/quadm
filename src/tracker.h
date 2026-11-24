// SPDX-License-Identifier: GPL-3.0-or-later
// The PopTracker pack and what it shows (DECISIONS.md #59). The hub writes the pack into userdata
// from data/tracker (scripts, manifest, which items each game shows) and the sprite bank (the
// pictures, which come from the user's own games and so never go in the repo). While a seed is
// played the hub sends the tracker, over UAT (uat.h), how many of each item every game has and
// which layout fits the seed: one grid per game, or for shared majors one grid of the shared items
// and per game only the rest.
#pragma once

#include "delivery.h"
#include "json.h"
#include "sprites.h"

#include <string>
#include <utility>
#include <vector>

namespace quadm::tracker {

// The tracker's item codes, which are also the UAT variable names: "m3_hi_jump_boots" for a
// game's item, "shared_hi_jump" for a shared-majors group.
std::string item_code(const std::string &tag, const std::string &item);
std::string shared_code(const std::string &group);

struct Item {
    std::string tag;    // its game ("shared" for a group)
    std::string name;   // its name in that game (the group's name)
    std::string code;
    bool counts = false;   // tanks, ammo, Metroids: a number rather than on/off
};

class Items {
public:
    // data/tracker/items.json and data/logic/shared_majors.json.
    bool load(const std::string &tracker_dir, const std::string &logic_dir, std::string &error);

    const std::vector<Item> &all() const { return all_; }
    // A layout's name: "per_game_m1m3" or "shared_m1m3m4" (the games in tag order); "none" with no
    // games.
    static std::string layout_name(bool shared, const std::vector<std::string> &games);
    // The layout file's contents for that choice.
    Json layout(bool shared, const std::vector<std::string> &games) const;

    // What the tracker shows for a seed (null: no seed): the layout, then every item's count.
    // Counts come from the checked locations (delivery::owed), so a game parked or not running
    // still shows what it has.
    std::vector<std::pair<std::string, Json>> variables(const Json *seed, const delivery::Ledger *ledger) const;

    // The whole pack, pictures from `bank` where it has them: a zip when `path` ends in .zip (as
    // PopTracker packs usually come), else a folder. What's at `path` is replaced only when it's
    // QuadM's own pack.
    bool write_pack(const std::string &tracker_dir, const sprites::Bank &bank, const std::string &path,
                    const std::string &version, std::string &error) const;
    // Whether this build can write zips (it needs miniz, fetched by setup).
    static bool can_zip();

private:
    struct Game {
        std::string tag;
        std::vector<std::vector<std::string>> rows;
        std::vector<std::string> counts;
    };
    std::vector<Game> games_;                                       // m1..m4
    std::vector<std::vector<std::string>> shared_rows_;              // group names
    std::vector<std::pair<std::string, Json>> groups_;               // group -> {tag: member}
    std::vector<std::string> image_order_;
    std::vector<Item> all_;

    const Game *game(const std::string &tag) const;
    const Json *group(const std::string &name) const;
    bool in_group(const std::string &tag, const std::string &item) const;
};

}  // namespace quadm::tracker
