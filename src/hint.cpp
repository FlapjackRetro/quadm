// SPDX-License-Identifier: GPL-3.0-or-later
// RegionHints indexes seed placements for pickup and station hints. The optional
// next-item hub hint uses the seed's spheres and the player's current inventory.
#include "hint.h"

#include "logic.h"
#include "randomize.h"
#include "seed.h"

#include <algorithm>
#include <cctype>

namespace quadm::hint {

namespace {

// Super Metroid's areas: VARIA's GraphArea, kept in each location region's "hint".
std::string sm_area(const std::string &graph_area) {
    static const std::map<std::string, std::string> names = {
        {"Crateria", "Crateria"},         {"GreenPinkBrinstar", "Green/Pink Brinstar"},
        {"RedBrinstar", "Red Brinstar"},  {"Kraid", "Kraid's Lair"},
        {"WreckedShip", "Wrecked Ship"},  {"Norfair", "Norfair"},
        {"Crocomire", "Crocomire's area"}, {"LowerNorfair", "Lower Norfair"},
        {"WestMaridia", "West Maridia"},  {"EastMaridia", "East Maridia"},
        {"Tourian", "Tourian"}};
    auto it = names.find(graph_area);
    return it != names.end() ? it->second : graph_area;
}

}  // namespace

std::string terminal_box(const std::vector<std::string> &lines) {
    if (lines.empty()) return {};
    // Keep even long precise hints inside an 80-column terminal.
    constexpr size_t limit = 76;
    std::vector<std::string> rows;
    size_t width = 0;
    for (const auto &line : lines) {
        size_t start = 0;
        while (line.size() - start > limit) {
            size_t cut = line.rfind(' ', start + limit);
            if (cut == std::string::npos || cut <= start) cut = start + limit;
            rows.push_back(line.substr(start, cut - start));
            width = std::max(width, cut - start);
            start = cut;
            while (start < line.size() && line[start] == ' ') ++start;
        }
        rows.push_back(line.substr(start));
        width = std::max(width, line.size() - start);
    }
    const std::string border = std::string(width + 4, '*') + "\n";
    const std::string padding = "*" + std::string(width + 2, ' ') + "*\n";
    std::string box = border + padding;
    for (const auto &row : rows)
        box += "* " + row + std::string(width - row.size(), ' ') + " *\n";
    return box + padding + border;
}

static std::string exact_location(const std::string &at, const std::string &area, const std::string &location) {
    auto lower = [](std::string t) {
        for (char &c : t) c = char(std::tolower(static_cast<unsigned char>(c)));
        return t;
    };
    const bool named = area.empty() || (at != "m3" && lower(location).find(lower(area)) != std::string::npos);
    return std::string(delivery::game_title(at)) + ", " + (named ? location : area + ": " + location);
}

// Some AM2R location prefixes name a single boss room. Use its surrounding area.
static std::string hint_region(const std::string &tag, const std::string &location, const Json &doc) {
    const std::string area = area_of(tag, location, doc);
    if (tag == "m2") {
        static const std::map<std::string, std::string> surrounding = {
            {"First Alpha", "Main Caves"}, {"Guardian", "Golden Temple"}, {"Arachnus", "Hydro Station"},
            {"Torizo Ascended", "Industrial Complex"}, {"Inside Industrial", "Industrial Complex"},
            {"Serris", "Distribution Center"}, {"EMP", "Distribution Center"}, {"Genesis", "GFS Thoth"}};
        auto it = surrounding.find(area);
        if (it != surrounding.end()) return it->second;
    }
    // area_of can fall back to the check name if area metadata is missing.
    if (area == location && tag != "m1") return {};
    return area;
}

bool RegionHints::load(const std::string &logic_dir, const Json &seed, std::string &error) {
    lines_.clear();
    fusion_stations_.clear();
    am2r_dna_enabled_ = false;
    dna_pickups_.clear();
    const std::string &mode = seed["mode"].as_string();
    if (mode != "multi_world_pool" && mode != "shared_majors") return true;
    if (seed["region_hints"].is_bool() && !seed["region_hints"].as_bool()) return true;
    const bool precise = seed["hint_detail"].as_string() == "precise";

    Json vanilla;
    if (!read_json_file(logic_dir + "/vanilla_hint_checks.json", vanilla, error)) return false;
    decltype(lines_) lines;
    decltype(fusion_stations_) stations;
    std::vector<DnaPickup> dna_pickups;
    std::vector<std::string> metroid_locations;
    size_t metroids_required = 0;
    for (const auto &[tag, game] : seed["games"].members()) {
        if (!game["randomized"].as_bool()) continue;
        Json doc;
        if (!randomize::read_seed_logic(logic_dir, seed, tag, doc, error)) return false;
        if (tag == "m4") metroids_required = std::max(0, doc["source"]["options"]["InfantMetroidsRequired"].as_int());
        for (const auto &[location, p] : game["placements"].members()) {
            if (tag == "m2" && p["game"].as_string() == "m2" && p["item"].as_string() == "Metroid") {
                const auto &id = doc["locations"][location]["game_id"];
                if (id.is_number()) {
                    std::string region = hint_region(tag, location, doc);
                    if (region == "Industrial Nest") region = "Industrial Complex Nest";
                    dna_pickups.push_back({location, region, id.as_int()});
                }
                continue;
            }
            auto destination = [&] {
                const std::string area = hint_region(tag, location, doc);
                if (precise) return exact_location(tag, area, randomize::location_label(seed, tag, location));
                std::string where = delivery::game_title(tag);
                if (!area.empty()) where += ", " + area;
                return where;
            };
            if (p["game"].as_string() == "m4" && p["item"].as_string() == "Infant Metroid") {
                metroid_locations.push_back(destination());
                continue;
            }
            const auto &group = p["shared"];
            const std::string &name = group.is_string() ? group.as_string() : p["item"].as_string();
            auto add = [&](const std::string &owner, const std::string &item) {
                const Json &check = vanilla[owner][item];
                if (!check.is_string()) return;
                const Json &mr = seed["games"][owner]["maprando"];
                if (mr.is_object() && !mr["logic"]["locations"].contains(check.as_string())) return;
                std::string label = labeled_item_name(owner, item);
                if (group.is_string()) label = (name == "Spazer" ? "Spazer / Wide Beam" : name) + " (Shared)";
                const bool plural = name == "Bombs" || name == "Hi-Jump Boots";
                const std::string line = label + (plural ? " are in " : " is in ") + destination() + ".";
                lines[{owner, check.as_string()}].push_back(line);
                if (owner == "m4" && item == "Power Bomb Data") stations[mf::HintStation::Nexus].push_back(line);
            };
            if (group.is_string()) {
                // One shared placement has a single destination, but each member game's
                // vanilla pickup can reveal it. Use the member's native name to find its check.
                for (const auto &[owner, item] : seed["shared_majors"][group.as_string()].members())
                    add(owner, item.as_string());
            } else {
                add(p["game"].as_string(), p["item"].as_string());
            }
        }
    }
    // Every Fusion security terminal reports all four cards, in clearance order.
    std::vector<std::string> terminals, keycards;
    for (int level = 1; level <= 4; ++level) {
        const auto &room = vanilla["m4"]["Level " + std::to_string(level) + " Keycard"];
        if (!room.is_string()) continue;
        terminals.push_back(room.as_string());
        const auto it = lines.find({"m4", room.as_string()});
        if (it != lines.end()) keycards.insert(keycards.end(), it->second.begin(), it->second.end());
    }
    if (!keycards.empty())
        for (const auto &room : terminals) lines[{"m4", room}] = keycards;
    lines_ = std::move(lines);
    am2r_dna_enabled_ = seed["games"]["m2"]["randomized"].as_bool();
    dna_pickups_ = std::move(dna_pickups);
    // Copies are interchangeable. If the pool contains extras, hint enough to meet the goal.
    metroid_locations.resize(std::min(metroid_locations.size(), metroids_required));
    for (size_t i = 0; i < metroid_locations.size(); ++i)
        stations[mf::HintStation::OperationsDeck].push_back("Infant Metroid " + std::to_string(i + 1) + "/" +
            std::to_string(metroid_locations.size()) + " is in " + metroid_locations[i] + ".");
    fusion_stations_ = std::move(stations);
    return true;
}

std::map<std::string, std::vector<int>> RegionHints::remaining_am2r_dna(const delivery::Ledger &ledger) const {
    std::map<std::string, std::vector<int>> remaining;
    for (const auto &pickup : dna_pickups_)
        if (!ledger.has("m2", pickup.location)) remaining[pickup.region].push_back(pickup.game_id);
    return remaining;
}

const std::vector<std::string> &RegionHints::at(const std::string &tag, const std::string &location) const {
    static const std::vector<std::string> empty;
    auto it = lines_.find({tag, location});
    return it == lines_.end() ? empty : it->second;
}

// (hint.h) The area a location is in, as the soft hint names it: from the location's name
// (Zero Mission, AM2R, Fusion) or its region's VARIA area (Super Metroid).
std::string area_of(const std::string &tag, const std::string &location, const Json &game_logic) {
    const Json &loc = game_logic["locations"][location];
    if (tag == "m1") {   // "Brinstar Morph Ball", "Chozodia Lower Tunnel", ...
        const std::string first = location.substr(0, location.find(' '));
        if (first == "Chozo" || first == "Mecha") return "Chozodia";
        if (first == "Mother") return "Tourian";
        return first;
    }
    if (tag == "m2") {   // "Golden Temple: Spider Ball"; a few have no area prefix
        const size_t c = location.find(':');
        if (c != std::string::npos) return location.substr(0, c);
        return loc["region"].is_string() ? loc["region"].as_string() : location;
    }
    if (tag == "m3") {
        const Json &region = game_logic["regions"][loc["region"].as_string()];
        if (region["hint"].is_string()) return sm_area(region["hint"].as_string());
        return location;
    }
    if (tag == "m4") {   // "Sector 2 (TRO) -- Data Courtyard"
        const size_t c = location.find(" -- ");
        return c != std::string::npos ? location.substr(0, c) : location;
    }
    return location;
}

// (hint.h) Kind and area only: "Something important in Fusion: Sector 3 (PYR)."
std::string Hint::soft() const {
    if (state == Done) return "You have everything you need: every goal is in reach.";
    if (state == Waiting) return "Your next item is in another player's world.";
    if (state != Next) return "No hint for this slot.";
    return std::string(major ? "Something important" : "An expansion you need") + " in " +
           delivery::game_title(at) + ": " + area + ".";
}

std::string Hint::where() const {
    // the area, unless the location's name already says it ("Golden Temple: Spider Ball",
    // "Missile (Wrecked Ship middle)")
    return exact_location(at, area, label.empty() ? location : label);
}

// (hint.h) The item and its exact location.
std::string Hint::full() const {
    if (state != Next) return soft();
    return labeled_item_name(owner, item) + " at " + where() + ".";
}

// (hint.h) Per randomized game: its logic (the preset it was filled with), its progression
// items and majors. Then the seed's spheres as entries, keeping only items some game
// needs, each marked major, Metroid or expansion.
bool Hints::load(const std::string &logic_dir, const Json &seed, std::string &error) {
    spheres_.clear();
    areas_.clear();
    games_.clear();
    std::map<std::string, std::set<std::string>> prog, major;
    std::map<std::string, Json> docs;
    for (const auto &[tag, g] : seed["games"].members()) {
        if (!g["randomized"].as_bool()) continue;
        Json &doc = docs[tag];
        // the logic the game was filled with (DECISIONS.md #48: a preset's own file)
        if (!randomize::read_seed_logic(logic_dir, seed, tag, doc, error)) return false;
        auto loaded = std::make_unique<Game>();
        logic::Game &game = loaded->logic;
        if (!logic::load_game(doc, game, error)) return false;
        if (game.uses_natives()) {
            if (!loaded->bosses.load(game.native, game, error)) return false;
            loaded->native = loaded->bosses.native_fn();
        }
        // the goal-only collectibles (#56): AM2R's 46 Metroids open its last area, Fusion's
        // Infant Metroids its ending
        if (tag == "m2") loaded->metroids = {"Metroid"};
        if (tag == "m4") loaded->metroids = {"Infant Metroid"};
        const auto flags = logic::progression_items(game);
        for (size_t i = 0; i < flags.size(); ++i)
            if (flags[i]) prog[tag].insert(game.items[i]);
        // major: one of a kind in its game (Morph Ball is "early", outside the pool)
        // (Super Metroid's random filler adds more Missiles, Supers and Power Bombs: not majors)
        std::set<int> filler;
        for (const auto &[item, weight] : game.random_fill_weights) filler.insert(item);
        for (const auto &[item, count] : game.pool)
            if (count == 1 && !filler.count(item)) major[tag].insert(game.items[item]);
        for (int item : game.early) major[tag].insert(game.items[item]);
        games_[tag] = std::move(loaded);
    }
    for (const Json &sphere : seed["spheres"].items()) {
        std::vector<Entry> entries;
        for (const Json &ref : sphere.items()) {
            const std::string r = ref.as_string();
            const size_t c = r.find(':');
            if (c == std::string::npos) continue;
            Entry e{r.substr(0, c), r.substr(c + 1), "", "", false};
            const Json &p = seed["games"][e.at]["placements"][e.location];
            if (!p.is_object()) continue;
            e.owner = p["game"].as_string();
            e.item = p["item"].as_string();
            e.shared = p["shared"].is_string();
            bool needed = prog[e.owner].count(e.item) > 0;
            if (e.shared)   // a shared major is needed if any of its games needs it (#41)
                for (const auto &[tag, item] : seed["shared_majors"][p["shared"].as_string()].members())
                    needed = needed || prog[tag].count(item.as_string()) > 0;
            if (!needed) continue;
            e.major = e.shared || major[e.owner].count(e.item) > 0;
            const auto og = games_.find(e.owner);
            e.kind = e.major ? Major
                     : og != games_.end() && og->second->metroids.count(e.item) ? Metroid
                                                                                 : Expansion;
            const auto ag = games_.find(e.at);
            if (ag != games_.end()) {
                const auto li = ag->second->logic.location_ids.find(e.location);
                if (li != ag->second->logic.location_ids.end()) e.loc = li->second;
            }
            if (!areas_[e.at].count(e.location)) areas_[e.at][e.location] = area_of(e.at, e.location, docs[e.at]);
            entries.push_back(std::move(e));
        }
        spheres_.push_back(std::move(entries));
    }
    return true;
}

// (hint.h) The earliest reachable unchecked entry of the best tier: 1 a major, 2 the first
// copy of an expansion the game doesn't own yet, 3 a Metroid once only Metroids stand
// between a game and its goal, 4 a further copy. Items count only while they still help
// (more of them reaches a new location or the goal). Nothing reachable: the earliest
// unreachable one; nothing at all: Done.
Hint Hints::next(const Json &seed, const delivery::Ledger &ledger) const {
    // Per game: what it has received, what that reaches, whether its goal is in reach, and whether
    // its Metroids are all that stands between it and its goal (late game, #56).
    struct State {
        logic::Inventory inv;
        logic::Reach reach;
        size_t reached = 0;
        bool goal = false, late = false;
        std::map<std::string, bool> helps;   // item -> more of it opens a location or the goal
    };
    std::map<std::string, State> st;
    auto count_locs = [](const logic::Reach &r) {
        size_t n = 0;
        for (char c : r.loc) n += c != 0;
        return n;
    };
    for (const auto &[tag, g] : games_) {
        const logic::Game &lg = g->logic;
        const logic::NativeFn *native = g->native ? &g->native : nullptr;
        State &s = st[tag];
        s.inv.assign(lg.items.size(), 0);
        for (const delivery::Owed &o : delivery::owed(seed, ledger, tag)) {
            const auto it = lg.item_ids.find(o.item);
            if (it != lg.item_ids.end()) ++s.inv[static_cast<size_t>(it->second)];
        }
        logic::SweepResult r = logic::sweep(lg, s.inv, nullptr, native);
        s.reach = std::move(r.reach);
        s.reached = count_locs(s.reach);
        s.goal = lg.goal_item >= 0 && r.inventory[static_cast<size_t>(lg.goal_item)] > 0;
        logic::Inventory all = s.inv;
        for (const auto &[item, count] : lg.pool)
            if (g->metroids.count(lg.items[static_cast<size_t>(item)]))
                all[static_cast<size_t>(item)] = std::max(all[static_cast<size_t>(item)], count);
        s.late = lg.goal_item >= 0 && logic::sweep(lg, all, nullptr, native).inventory[static_cast<size_t>(lg.goal_item)] > 0;
    }
    // Does more of `item` let game `tag` reach somewhere new, or its goal? (memoised per call)
    auto helps = [&](const std::string &tag, const std::string &item) {
        State &s = st[tag];
        const auto known = s.helps.find(item);
        if (known != s.helps.end()) return known->second;
        const Game &g = *games_.at(tag);
        const auto it = g.logic.item_ids.find(item);
        bool yes = false;
        if (it != g.logic.item_ids.end()) {
            logic::Inventory more = s.inv;
            more[static_cast<size_t>(it->second)] += 99;
            const logic::SweepResult r = logic::sweep(g.logic, more, nullptr, g.native ? &g.native : nullptr);
            yes = count_locs(r.reach) > s.reached ||
                  (!s.goal && g.logic.goal_item >= 0 && r.inventory[static_cast<size_t>(g.logic.goal_item)] > 0);
        }
        return s.helps[item] = yes;
    };
    auto useful = [&](const Entry &e) {   // some game still gains from it
        if (!games_.count(e.owner)) return true;
        if (e.shared)   // a shared major: any game of its group
            for (const auto &[tag, item] : seed["shared_majors"][seed["games"][e.at]["placements"][e.location]["shared"].as_string()].members())
                if (games_.count(tag) && helps(tag, item.as_string())) return true;
        return helps(e.owner, e.item);
    };
    auto owned = [&](const std::string &tag, const std::string &item) {
        const auto g = games_.find(tag);
        if (g == games_.end()) return 0;
        const auto it = g->second->logic.item_ids.find(item);
        return it == g->second->logic.item_ids.end() ? 0 : st[tag].inv[static_cast<size_t>(it->second)];
    };
    auto reachable = [&](const Entry &e) {
        const auto s = st.find(e.at);
        return e.loc < 0 || s == st.end() || s->second.reach.loc[static_cast<size_t>(e.loc)];
    };
    // 0: not hinted (a Metroid before late game, or nothing gained from it)
    auto tier_of = [&](const Entry &e) {
        if (e.kind == Metroid) return st[e.owner].late && !st[e.owner].goal ? 3 : 0;
        if (!useful(e)) return 0;
        if (e.kind == Major) return 1;
        return owned(e.owner, e.item) == 0 ? 2 : 4;
    };

    Hint h;
    h.state = Hint::Done;
    const Entry *pick = nullptr, *first_open = nullptr;
    int pick_tier = 5, pick_sphere = 0, first_sphere = 0;
    for (size_t s = 0; s < spheres_.size(); ++s)
        for (const Entry &e : spheres_[s]) {
            // checked, or an item for a game that is already finished
            if (ledger.has(e.at, e.location) || (ledger.finished(e.owner) && !e.shared)) continue;
            if (!reachable(e)) {
                if (!first_open && tier_of(e) > 0) first_open = &e, first_sphere = int(s);
                continue;
            }
            if (pick_tier == 1) continue;   // nothing beats an earlier major
            const int t = tier_of(e);
            if (t > 0 && t < pick_tier) pick = &e, pick_tier = t, pick_sphere = int(s);
        }
    if (!pick && ledger.archipelago()) {
        // Nothing reachable helps. Offline that means the logic and play disagree (below); in a
        // multiworld it is usually another world's item still to come: say so, unless every
        // goal is in reach (or done) already.
        for (const auto &[tag, s] : st)
            if (!s.goal && !ledger.finished(tag)) h.state = Hint::Waiting;
        return h;
    }
    if (!pick && first_open) pick = first_open, pick_sphere = first_sphere, pick_tier = 4;   // logic and play disagree
    if (!pick) return h;
    h.state = Hint::Next;
    h.sphere = pick_sphere + 1;
    h.tier = pick_tier;
    h.at = pick->at;
    h.location = pick->location;
    h.label = randomize::location_label(seed, h.at, h.location);
    h.area = areas_.at(pick->at).at(pick->location);
    h.owner = pick->owner;
    h.item = pick->item;
    h.major = pick->major;
    return h;
}

}  // namespace quadm::hint
