// SPDX-License-Identifier: GPL-3.0-or-later
// QuadM logic files (docs/LOGIC_FORMAT.md): loading, rule evaluation and reachability sweeps.
// Mirrors tools/logic/logic_eval.py and sweep.py.
#pragma once

#include "json.h"

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace quadm::logic {

using Inventory = std::vector<int>;  // item id -> count

struct Node {
    enum Kind : uint8_t { True, False, Item, Sum, And, Or, Loc, Exit, Region, Helper, Native };
    Kind kind = True;
    int a = 0;          // item / location / exit / region / helper / native name id
    double value = 0;   // Item: count; Sum: atLeast; Native: atMost
    int first = 0;      // And/Or: children; Sum: terms
    int count = 0;
};

struct Exit {
    std::string name;
    int from = 0, to = 0;
    int rule = 0;
};

struct Region {
    std::string name;
    std::vector<int> exits;
};

struct Location {
    std::string name;
    int region = 0;
    int rule = 0;
    bool has_id = false;
    int64_t id = 0;
    int64_t game_id = -1;
    int event = -1;     // fixed event item
    int locked = -1;    // fixed real item (keeps its id)
    bool excluded = false;
    bool fillable() const { return has_id && locked < 0; }
};

struct Game {
    std::string tag, title, world_version;
    std::vector<std::string> items;          // id -> name
    std::map<std::string, int> item_ids;
    std::vector<Region> regions;
    std::map<std::string, int> region_ids;
    std::vector<Exit> exits;
    std::map<std::string, int> exit_ids;
    std::vector<Location> locations;
    std::map<std::string, int> location_ids;
    std::vector<std::string> helper_names;
    std::vector<int> helper_rules;
    std::vector<std::string> native_names;
    Json native;                                      // the file's "native" section, if any

    std::vector<Node> nodes;
    std::vector<int> children;                       // And/Or child node indices
    std::vector<std::pair<int, double>> sum_terms;   // Sum terms

    int start_region = 0;
    std::vector<int> start_inventory;
    int goal_item = -1;
    std::vector<std::pair<int, int>> pool;           // item, count
    std::vector<int> early;
    std::vector<int> early_one_of;
    int random_fill_count = 0;
    std::vector<std::pair<int, double>> random_fill_weights;

    int item(const std::string &name);               // intern
    bool uses_natives() const { return !native_names.empty(); }
};

bool load_game(const Json &doc, Game &game, std::string &error);
bool load_game_file(const std::string &path, Game &game, std::string &error);

// Answers {"native"} leaves: does game code `name` pass at difficulty <= at_most?
using NativeFn = std::function<bool(const Game &, int native, double at_most, const Inventory &)>;

struct Reach {
    std::vector<char> region, exit, loc;
};

class Evaluator {
public:
    Evaluator(const Game &g, const Inventory &inv, const Reach &reach, const NativeFn *native)
        : g_(g), inv_(inv), reach_(reach), native_(native), memo_(g.helper_rules.size(), -1) {}
    bool eval(int node);

private:
    const Game &g_;
    const Inventory &inv_;
    const Reach &reach_;
    const NativeFn *native_;
    std::vector<signed char> memo_;
};

// Sweep from the start: regions, exits and locations reachable with `inventory`. Items at
// reached locations are collected as they come into reach: events and locked items always, and
// placement[loc] (an item id, or -1) when placements are given. Spheres record the locations
// reached in each round.
struct SweepResult {
    Reach reach;
    Inventory inventory;
    std::vector<std::vector<int>> spheres;
};

SweepResult sweep(const Game &g, const Inventory &inventory, const std::vector<int> *placement,
                  const NativeFn *native);

// Items referenced by any rule or helper (and the goal): the ones the fill must treat as progression.
std::vector<char> progression_items(const Game &g);

}  // namespace quadm::logic
