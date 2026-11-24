// SPDX-License-Identifier: GPL-3.0-or-later
// Logic files (docs/LOGIC_FORMAT.md) loaded into flat rule trees, evaluated against an
// inventory, and swept: regions, exits and locations reached step by step from the start.
#include "logic.h"

#include <stdexcept>

namespace quadm::logic {

// The id of an item name, adding it the first time it's seen (rules may name items the
// pool doesn't hold, such as events).
int Game::item(const std::string &name) {
    auto it = item_ids.find(name);
    if (it != item_ids.end()) return it->second;
    int id = static_cast<int>(items.size());
    items.push_back(name);
    item_ids[name] = id;
    return id;
}

namespace {

// Turns JSON rules into nodes in g.nodes. A node's children (and/or) and terms (sum) sit
// in shared arrays, addressed by first and count, so evaluation follows indices only.
struct Builder {
    Game &g;
    std::map<std::string, int> helper_index;
    std::map<std::string, int> native_index;

    // A helper's or native's id by name; a name used before its definition gets its id now.
    int intern(std::vector<std::string> &names, std::map<std::string, int> &index, const std::string &n) {
        auto it = index.find(n);
        if (it != index.end()) return it->second;
        int id = static_cast<int>(names.size());
        names.push_back(n);
        index[n] = id;
        return id;
    }

    // The id of a region, exit or location that must already exist.
    int named(const std::map<std::string, int> &ids, const std::string &name, const char *what) {
        auto it = ids.find(name);
        if (it == ids.end()) throw std::runtime_error(std::string("unknown ") + what + " '" + name + "'");
        return it->second;
    }

    int add(Node n) {
        g.nodes.push_back(n);
        return static_cast<int>(g.nodes.size()) - 1;
    }

    // One rule: true/false, and/or lists, an item (with count), a weighted sum with atLeast,
    // a reached location/exit/region, a helper, or a native rule (with atMost).
    int build(const Json &j) {
        Node n;
        if (j.is_bool()) {
            n.kind = j.as_bool() ? Node::True : Node::False;
            return add(n);
        }
        if (!j.is_object()) throw std::runtime_error("rule is not an object: " + j.dump());
        if (j.contains("and") || j.contains("or")) {
            bool is_and = j.contains("and");
            const Json &list = j[is_and ? "and" : "or"];
            std::vector<int> kids;
            for (const Json &c : list.items()) kids.push_back(build(c));
            n.kind = is_and ? Node::And : Node::Or;
            n.first = static_cast<int>(g.children.size());
            n.count = static_cast<int>(kids.size());
            g.children.insert(g.children.end(), kids.begin(), kids.end());
            return add(n);
        }
        if (j.contains("item")) {
            n.kind = Node::Item;
            n.a = g.item(j["item"].as_string());
            n.value = j.contains("count") ? j["count"].as_number() : 1;
            return add(n);
        }
        if (j.contains("sum")) {
            n.kind = Node::Sum;
            n.first = static_cast<int>(g.sum_terms.size());
            for (const auto &[name, w] : j["sum"].members()) g.sum_terms.emplace_back(g.item(name), w.as_number());
            n.count = static_cast<int>(j["sum"].size());
            n.value = j["atLeast"].as_number();
            return add(n);
        }
        if (j.contains("loc")) { n.kind = Node::Loc; n.a = named(g.location_ids, j["loc"].as_string(), "location"); return add(n); }
        if (j.contains("exit")) { n.kind = Node::Exit; n.a = named(g.exit_ids, j["exit"].as_string(), "exit"); return add(n); }
        if (j.contains("region")) { n.kind = Node::Region; n.a = named(g.region_ids, j["region"].as_string(), "region"); return add(n); }
        if (j.contains("helper")) {
            n.kind = Node::Helper;
            n.a = intern(g.helper_names, helper_index, j["helper"].as_string());
            return add(n);
        }
        if (j.contains("native")) {
            n.kind = Node::Native;
            n.a = intern(g.native_names, native_index, j["native"].as_string());
            n.value = j["atMost"].as_number();
            return add(n);
        }
        throw std::runtime_error("unknown rule node: " + j.dump());
    }
};

}  // namespace

// (logic.h) A logic document into g; false with `error` on any problem. Names are read
// before rules, so a rule can name any region, exit or location.
bool load_game(const Json &doc, Game &g, std::string &error) {
    try {
        g = Game{};
        if (doc["format"].as_int() != 1) throw std::runtime_error("unsupported logic format");
        g.tag = doc["game"].as_string();
        g.title = doc["title"].as_string();
        if (doc["source"]["world_version"].is_string()) g.world_version = doc["source"]["world_version"].as_string();
        Builder b{g, {}, {}};

        // names first, so rules can refer to any region, exit or location
        for (const auto &[name, r] : doc["regions"].members()) {
            g.region_ids[name] = static_cast<int>(g.regions.size());
            g.regions.push_back(Region{name, {}});
        }
        for (const auto &[name, r] : doc["regions"].members()) {
            for (const Json &e : r["exits"].items()) {
                Exit ex;
                ex.name = e["name"].is_string() ? e["name"].as_string() : name + " -> " + e["to"].as_string();
                ex.from = g.region_ids.at(name);
                ex.to = b.named(g.region_ids, e["to"].as_string(), "region");
                int id = static_cast<int>(g.exits.size());
                g.exit_ids[ex.name] = id;
                g.regions[static_cast<size_t>(ex.from)].exits.push_back(id);
                g.exits.push_back(ex);
            }
        }
        for (const auto &[name, l] : doc["locations"].members()) {
            Location loc;
            loc.name = name;
            loc.region = b.named(g.region_ids, l["region"].as_string(), "region");
            loc.has_id = l["id"].is_number();
            if (loc.has_id) loc.id = static_cast<int64_t>(l["id"].as_number());
            if (l["game_id"].is_number()) loc.game_id = static_cast<int64_t>(l["game_id"].as_number());
            if (l["event"].is_string()) loc.event = g.item(l["event"].as_string());
            if (l["locked"].is_string()) loc.locked = g.item(l["locked"].as_string());
            loc.excluded = l["excluded"].is_bool() && l["excluded"].as_bool();
            g.location_ids[name] = static_cast<int>(g.locations.size());
            g.locations.push_back(loc);
        }

        // rules
        size_t ei = 0;
        for (const auto &[name, r] : doc["regions"].members())
            for (const Json &e : r["exits"].items()) g.exits[ei++].rule = b.build(e["rule"]);
        for (const auto &[name, l] : doc["locations"].members())
            g.locations[static_cast<size_t>(g.location_ids[name])].rule = b.build(l["rule"]);
        // helpers: names first (they can refer to each other), then each rule; a name used but
        // never defined is an error
        const Json &helpers = doc["helpers"];
        std::vector<std::pair<std::string, const Json *>> hs;
        for (const auto &[name, rule] : helpers.members()) hs.emplace_back(name, &rule);
        for (const auto &[name, rule] : hs) b.intern(g.helper_names, b.helper_index, name);
        g.helper_rules.assign(g.helper_names.size(), -1);
        for (const auto &[name, rule] : hs) g.helper_rules[static_cast<size_t>(b.helper_index[name])] = b.build(*rule);
        g.helper_rules.resize(g.helper_names.size(), -1);
        for (size_t i = 0; i < g.helper_rules.size(); ++i)
            if (g.helper_rules[i] < 0) throw std::runtime_error("undefined helper " + g.helper_names[i]);

        g.native = doc["native"];

        // start, goal, items
        g.start_region = b.named(g.region_ids, doc["start"]["region"].as_string(), "region");
        for (const Json &i : doc["start"]["inventory"].items()) g.start_inventory.push_back(g.item(i.as_string()));
        g.goal_item = g.item(doc["goal"]["item"].as_string());
        const Json &items = doc["items"];
        for (const auto &[name, n] : items["pool"].members()) g.pool.emplace_back(g.item(name), n.as_int());
        for (const Json &i : items["early"].items()) g.early.push_back(g.item(i.as_string()));
        for (const Json &i : items["early_one_of"].items()) g.early_one_of.push_back(g.item(i.as_string()));
        if (items["random_fill"].is_object()) {
            g.random_fill_count = items["random_fill"]["count"].as_int();
            for (const auto &[name, w] : items["random_fill"]["weights"].members())
                g.random_fill_weights.emplace_back(g.item(name), w.as_number());
        }
    } catch (const std::exception &e) {
        error = std::string("logic file: ") + e.what();
        return false;
    }
    return true;
}

// (logic.h) load_game from a file, with the path in the error.
bool load_game_file(const std::string &path, Game &game, std::string &error) {
    Json doc;
    if (!read_json_file(path, doc, error)) return false;
    if (!load_game(doc, game, error)) {
        error = path + ": " + error;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- evaluation

// Items beyond the inventory's size are not held.
static int held(const Inventory &inv, int item) {
    return item < static_cast<int>(inv.size()) ? inv[static_cast<size_t>(item)] : 0;
}

// (logic.h) Whether rule node idx holds. Helpers are memoized for this evaluator's
// inventory and reach; a native rule calls the game's own code (Super Metroid's VARIA
// rules) and throws if the game gave none.
bool Evaluator::eval(int idx) {
    const Node &n = g_.nodes[static_cast<size_t>(idx)];
    switch (n.kind) {
    case Node::True: return true;
    case Node::False: return false;
    case Node::Item: return held(inv_, n.a) >= n.value;
    case Node::Sum: {
        double total = 0;
        for (int k = 0; k < n.count; ++k) {
            const auto &[item, w] = g_.sum_terms[static_cast<size_t>(n.first + k)];
            total += w * held(inv_, item);
        }
        return total >= n.value - 1e-9;
    }
    case Node::And:
        for (int k = 0; k < n.count; ++k)
            if (!eval(g_.children[static_cast<size_t>(n.first + k)])) return false;
        return true;
    case Node::Or:
        for (int k = 0; k < n.count; ++k)
            if (eval(g_.children[static_cast<size_t>(n.first + k)])) return true;
        return false;
    case Node::Loc: return reach_.loc[static_cast<size_t>(n.a)] != 0;
    case Node::Exit: return reach_.exit[static_cast<size_t>(n.a)] != 0;
    case Node::Region: return reach_.region[static_cast<size_t>(n.a)] != 0;
    case Node::Helper: {
        signed char &m = memo_[static_cast<size_t>(n.a)];
        if (m < 0) m = eval(g_.helper_rules[static_cast<size_t>(n.a)]) ? 1 : 0;
        return m != 0;
    }
    case Node::Native:
        if (!native_ || !*native_)
            throw std::runtime_error("logic needs native rule " + g_.native_names[static_cast<size_t>(n.a)] +
                                     ", which QuadM does not implement yet");
        return (*native_)(g_, n.a, n.value, inv_);
    }
    return false;
}

// ---------------------------------------------------------------- sweep

// (logic.h) Reachability from the start: open every exit whose rule holds until no more
// open, then collect every location now in reach (its event, locked item, or placed
// item) as one sphere, and repeat until a round finds nothing. `placement` may be null
// (only events and locked items count); `inventory` is added to the start inventory.
SweepResult sweep(const Game &g, const Inventory &inventory, const std::vector<int> *placement,
                  const NativeFn *native) {
    SweepResult r;
    r.inventory = inventory;
    r.inventory.resize(g.items.size(), 0);
    for (int i : g.start_inventory) r.inventory[static_cast<size_t>(i)] += 1;
    r.reach.region.assign(g.regions.size(), 0);
    r.reach.exit.assign(g.exits.size(), 0);
    r.reach.loc.assign(g.locations.size(), 0);
    r.reach.region[static_cast<size_t>(g.start_region)] = 1;

    while (true) {
        // close regions under the current inventory
        bool changed = true;
        while (changed) {
            changed = false;
            Evaluator ev(g, r.inventory, r.reach, native);
            for (size_t e = 0; e < g.exits.size(); ++e) {
                const Exit &ex = g.exits[e];
                if (r.reach.exit[e] || !r.reach.region[static_cast<size_t>(ex.from)]) continue;
                if (ev.eval(ex.rule)) {
                    r.reach.exit[e] = 1;
                    if (!r.reach.region[static_cast<size_t>(ex.to)]) r.reach.region[static_cast<size_t>(ex.to)] = 1;
                    changed = true;
                }
            }
        }
        // locations newly in reach this round
        std::vector<int> sphere;
        {
            Evaluator ev(g, r.inventory, r.reach, native);
            for (size_t l = 0; l < g.locations.size(); ++l) {
                const Location &loc = g.locations[l];
                if (r.reach.loc[l] || !r.reach.region[static_cast<size_t>(loc.region)]) continue;
                if (ev.eval(loc.rule)) sphere.push_back(static_cast<int>(l));
            }
        }
        if (sphere.empty()) break;
        for (int l : sphere) {
            r.reach.loc[static_cast<size_t>(l)] = 1;
            const Location &loc = g.locations[static_cast<size_t>(l)];
            int item = loc.event >= 0 ? loc.event : loc.locked;
            if (item < 0 && placement) item = (*placement)[static_cast<size_t>(l)];
            if (item >= 0) r.inventory[static_cast<size_t>(item)] += 1;
        }
        r.spheres.push_back(std::move(sphere));
    }
    return r;
}

// (logic.h) Items that any rule or sum names, plus the goal: everything else is filler.
std::vector<char> progression_items(const Game &g) {
    std::vector<char> prog(g.items.size(), 0);
    for (const Node &n : g.nodes) {
        if (n.kind == Node::Item) prog[static_cast<size_t>(n.a)] = 1;
        if (n.kind == Node::Sum)
            for (int k = 0; k < n.count; ++k) prog[static_cast<size_t>(g.sum_terms[static_cast<size_t>(n.first + k)].first)] = 1;
    }
    if (g.goal_item >= 0) prog[static_cast<size_t>(g.goal_item)] = 1;
    return prog;
}

}  // namespace quadm::logic
