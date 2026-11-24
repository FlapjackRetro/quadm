// SPDX-License-Identifier: GPL-3.0-or-later
// The item fill (fill.h): places a game's items, or several games' items in one pool, so
// that everything stays reachable. Assumed fill, as Archipelago's: progression items are
// placed one at a time where they're reachable assuming every item not yet placed is
// already in hand, so the finished seed can always be played through. A failed attempt is
// retried from scratch with the same random stream.
#include "fill.h"
#include "seed.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>

namespace quadm::fill {

using namespace quadm::logic;

// SplitMix64: small, fast and the same on every platform, so a seed number always gives
// the same placement.
uint64_t Rng::next() {
    uint64_t z = (s_ += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

// Uniform in [0, n): values from the uneven top end of the range are redrawn.
uint64_t Rng::below(uint64_t n) {
    if (n <= 1) return 0;
    uint64_t limit = UINT64_MAX - UINT64_MAX % n;
    uint64_t v;
    do v = next(); while (v >= limit);
    return v % n;
}

// Uniform in [0, 1) from the top 53 bits.
double Rng::unit() { return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0); }

namespace {

// An item drawn by weight (Super Metroid's random filler: Missiles, Supers, Power Bombs).
int pick_weighted(Rng &rng, const std::vector<std::pair<int, double>> &weights) {
    double total = 0;
    for (const auto &w : weights) total += w.second;
    double x = rng.unit() * total;
    for (const auto &w : weights) {
        if (x < w.second) return w.first;
        x -= w.second;
    }
    return weights.back().first;
}

// One try at a single game: the item list (pool, random filler, one of early_one_of),
// then 1 early items in sphere 1, 2 progression by assumed fill, 3 filler (excluded
// locations get filler only), 4 a play-through that must reach the goal and every
// location. False with `error` when a step finds no room; the caller retries.
bool attempt(const Game &g, Rng &rng, const NativeFn *native, Result &out, std::string &error) {
    const size_t nloc = g.locations.size();
    std::vector<int> placement(nloc, -1);
    std::vector<char> prog_flag = progression_items(g);

    // the item list for this seed
    std::vector<int> items;
    for (const auto &[item, n] : g.pool)
        for (int k = 0; k < n; ++k) items.push_back(item);
    for (int k = 0; k < g.random_fill_count; ++k) items.push_back(pick_weighted(rng, g.random_fill_weights));
    std::vector<int> early = g.early;
    if (!g.early_one_of.empty()) {
        int chosen = g.early_one_of[static_cast<size_t>(rng.below(g.early_one_of.size()))];
        auto it = std::find(items.begin(), items.end(), chosen);
        if (it == items.end()) { error = "early item " + g.items[static_cast<size_t>(chosen)] + " is not in the pool"; return false; }
        items.erase(it);
        early.push_back(chosen);
    }
    size_t fillable = 0;
    for (const Location &l : g.locations) fillable += l.fillable();
    if (items.size() + early.size() != fillable) {
        error = "pool has " + std::to_string(items.size() + early.size()) + " items for " + std::to_string(fillable) + " locations";
        return false;
    }

    auto empty_slots = [&](const SweepResult &s, bool allow_excluded) {
        std::vector<int> v;
        for (size_t l = 0; l < nloc; ++l) {
            const Location &loc = g.locations[l];
            if (loc.fillable() && placement[l] < 0 && s.reach.loc[l] && (allow_excluded || !loc.excluded))
                v.push_back(static_cast<int>(l));
        }
        return v;
    };

    // 1. early items: sphere 1 (start inventory only)
    for (int item : early) {
        SweepResult s = sweep(g, Inventory(g.items.size(), 0), &placement, native);
        std::vector<int> slots;
        if (!s.spheres.empty())
            for (int l : s.spheres[0])
                if (g.locations[static_cast<size_t>(l)].fillable() && placement[static_cast<size_t>(l)] < 0 &&
                    !g.locations[static_cast<size_t>(l)].excluded)
                    slots.push_back(l);
        if (slots.empty()) { error = "no sphere-1 location for " + g.items[static_cast<size_t>(item)]; return false; }
        placement[static_cast<size_t>(slots[static_cast<size_t>(rng.below(slots.size()))])] = item;
    }

    // 2. progression: assumed fill
    std::vector<int> prog, filler;
    for (int i : items) (prog_flag[static_cast<size_t>(i)] ? prog : filler).push_back(i);
    rng.shuffle(prog);
    Inventory assumed(g.items.size(), 0);
    for (int i : prog) assumed[static_cast<size_t>(i)] += 1;
    while (!prog.empty()) {
        int item = prog.back();
        prog.pop_back();
        assumed[static_cast<size_t>(item)] -= 1;
        SweepResult s = sweep(g, assumed, &placement, native);
        std::vector<int> slots = empty_slots(s, false);
        if (slots.empty()) { error = "no reachable location left for " + g.items[static_cast<size_t>(item)]; return false; }
        placement[static_cast<size_t>(slots[static_cast<size_t>(rng.below(slots.size()))])] = item;
    }

    // 3. filler: excluded locations first, then the rest
    rng.shuffle(filler);
    std::vector<int> excluded, rest;
    for (size_t l = 0; l < nloc; ++l)
        if (g.locations[l].fillable() && placement[l] < 0)
            (g.locations[l].excluded ? excluded : rest).push_back(static_cast<int>(l));
    if (excluded.size() > filler.size()) { error = "not enough filler for excluded locations"; return false; }
    rng.shuffle(rest);
    size_t f = 0;
    for (int l : excluded) placement[static_cast<size_t>(l)] = filler[f++];
    for (int l : rest) placement[static_cast<size_t>(l)] = filler[f++];

    // 4. verify the playthrough
    SweepResult s = sweep(g, Inventory(g.items.size(), 0), &placement, native);
    if (s.inventory[static_cast<size_t>(g.goal_item)] <= 0) { error = "goal not reachable"; return false; }
    for (size_t l = 0; l < nloc; ++l)
        if (g.locations[l].has_id && !s.reach.loc[l]) { error = "location unreachable: " + g.locations[l].name; return false; }

    out.placement = std::move(placement);
    out.spheres.clear();
    for (const auto &sphere : s.spheres) {
        std::vector<int> v;
        for (int l : sphere)
            if (g.locations[static_cast<size_t>(l)].has_id) v.push_back(l);
        if (!v.empty()) out.spheres.push_back(std::move(v));
    }
    return true;
}

}  // namespace

// (fill.h) Up to max_attempts tries with one random stream; QUADM_FILL_DEBUG prints why
// each failed.
bool generate(const Game &g, uint64_t seed, const NativeFn *native, Result &out, std::string &error,
              int max_attempts) {
    if (g.uses_natives() && (!native || !*native)) {
        error = g.tag + " logic needs native rules (" + g.native_names.front() + ", ...) that QuadM does not implement yet";
        return false;
    }
    Rng rng(seed);
    std::string last;
    for (int a = 1; a <= max_attempts; ++a) {
        try {
            if (attempt(g, rng, native, out, last)) {
                out.attempts = a;
                return true;
            }
            if (std::getenv("QUADM_FILL_DEBUG")) std::fprintf(stderr, "%s attempt %d: %s\n", g.tag.c_str(), a, last.c_str());
        } catch (const std::exception &e) {
            error = e.what();
            return false;
        }
    }
    error = g.tag + ": no valid placement after " + std::to_string(max_attempts) + " attempts (last: " + last + ")";
    return false;
}

// (fill.h) The seed file's entry for a single-world game: logic file, version, and each
// location's item (locked locations keep theirs).
Json game_json(const Game &g, const Result &r, const std::string &logic_file) {
    Json game = Json::object();
    game.set("randomized", true);
    Json logic = Json::object();
    logic.set("file", logic_file);
    logic.set("world_version", g.world_version);
    game.set("logic", logic);
    Json placements = Json::object();
    for (size_t l = 0; l < g.locations.size(); ++l) {
        const Location &loc = g.locations[l];
        if (!loc.has_id) continue;
        int item = loc.locked >= 0 ? loc.locked : r.placement[l];
        Json p = Json::object();
        p.set("game", g.tag);
        p.set("item", g.items[static_cast<size_t>(item)]);
        placements.set(loc.name, p);
    }
    game.set("placements", placements);
    return game;
}

std::string labeled_name(const std::string &tag, const std::string &item) { return labeled_item_name(tag, item); }

namespace {

// What collecting packed item p gives: p itself, or every member of its shared major.
class Grants {
public:
    explicit Grants(const World &w) {
        for (size_t s = 0; s < w.shared.size(); ++s) {
            std::vector<int> m;
            for (const auto &[g, i] : w.shared[s].members) m.push_back(pack_item(g, i));
            for (int p : m) group_[p] = static_cast<int>(groups_.size());
            groups_.push_back(std::move(m));
        }
    }
    std::vector<int> of(int p) const {
        auto it = group_.find(p);
        return it == group_.end() ? std::vector<int>{p} : groups_[static_cast<size_t>(it->second)];
    }
    int group(int p) const {   // -1: not shared
        auto it = group_.find(p);
        return it == group_.end() ? -1 : it->second;
    }

private:
    std::map<int, int> group_;
    std::vector<std::vector<int>> groups_;
};

// Reachability over the joined world: each game swept with its base inventory plus the items
// its own placements give it, then the items found for other games handed over, until nothing
// changes. A shared major also hands over its other members.
std::vector<SweepResult> multi_reach(const World &w, const Grants &grants, const std::vector<Inventory> &base,
                                     const std::vector<std::vector<int>> &placement) {
    const size_t ng = w.games.size();
    std::vector<std::vector<int>> local(ng);
    for (size_t g = 0; g < ng; ++g) {
        local[g].assign(placement[g].size(), -1);
        for (size_t l = 0; l < placement[g].size(); ++l)
            if (placement[g][l] >= 0 && static_cast<size_t>(item_game(placement[g][l])) == g)
                local[g][l] = item_id(placement[g][l]);
    }
    std::vector<Inventory> extra(ng);
    for (size_t g = 0; g < ng; ++g) extra[g].assign(w.games[g]->items.size(), 0);
    std::vector<SweepResult> res(ng);
    while (true) {
        for (size_t g = 0; g < ng; ++g) {
            Inventory inv = base[g];
            inv.resize(w.games[g]->items.size(), 0);
            for (size_t i = 0; i < inv.size(); ++i) inv[i] += extra[g][i];
            res[g] = sweep(*w.games[g], inv, &local[g], w.natives[g]);
        }
        std::vector<Inventory> next(ng);
        for (size_t g = 0; g < ng; ++g) next[g].assign(w.games[g]->items.size(), 0);
        for (size_t g = 0; g < ng; ++g)
            for (size_t l = 0; l < placement[g].size(); ++l) {
                const int p = placement[g][l];
                if (p < 0 || !res[g].reach.loc[l]) continue;
                for (int q : grants.of(p))   // the sweep collected p itself if it is g's own
                    if (!(q == p && static_cast<size_t>(item_game(p)) == g))
                        next[static_cast<size_t>(item_game(q))][static_cast<size_t>(item_id(q))] += 1;
            }
        if (next == extra) return res;
        extra = std::move(next);
    }
}

// One try at the joined world (multi-world pool or shared majors). Items are packed
// (game, item) ints. Per game: its pool minus the shared majors' extra copies (each
// leaves a check that gets Nothing, or ammo with freed_ammo), its random filler, its early
// items (kept to its own sphere 1 when listed in own_early, else any game's). Then the
// same four steps as attempt(), with reachability over all games at once (multi_reach)
// and the play-through done a sphere at a time across the games, which gives the
// spoiler's spheres.
bool attempt_multi(const World &w, Rng &rng, MultiResult &out, std::string &error) {
    const size_t ng = w.games.size();
    const Grants grants(w);
    std::vector<std::vector<int>> placement(ng);
    std::vector<int> items, early, home_early;   // packed; home_early: to their own game's sphere 1
    std::vector<int> freed;                      // shared majors: kNothing per dropped copy
    std::vector<std::vector<char>> prog_flag(ng);
    // shared majors: the copies that leave the pool (every member but the first), per game
    std::vector<std::map<int, int>> dropped(ng);
    for (const auto &sh : w.shared)
        for (size_t k = 1; k < sh.members.size(); ++k)
            dropped[static_cast<size_t>(sh.members[k].first)][sh.members[k].second] += 1;
    for (size_t gi = 0; gi < ng; ++gi) {
        const Game &g = *w.games[gi];
        const int G = static_cast<int>(gi);
        placement[gi].assign(g.locations.size(), -1);
        prog_flag[gi] = progression_items(g);
        std::vector<int> own;
        std::map<int, int> drop = dropped[gi];
        int ndropped = 0;
        auto keep = [&](int item) {   // false for a dropped shared copy (counted once)
            auto d = drop.find(item);
            if (d == drop.end() || d->second == 0) return true;
            --d->second;
            ++ndropped;
            return false;
        };
        for (const auto &[item, n] : g.pool)
            for (int k = 0; k < n; ++k)
                if (keep(item)) own.push_back(item);
        for (int k = 0; k < g.random_fill_count; ++k) own.push_back(pick_weighted(rng, g.random_fill_weights));
        std::vector<int> own_early;
        for (int item : g.early)
            if (keep(item)) own_early.push_back(item);
        std::vector<int> one_of;   // a dropped copy can't be this game's early item
        for (int item : g.early_one_of)
            if (!dropped[gi].count(item) || std::find(own.begin(), own.end(), item) != own.end()) one_of.push_back(item);
        if (!one_of.empty()) {
            int chosen = one_of[static_cast<size_t>(rng.below(one_of.size()))];
            auto it = std::find(own.begin(), own.end(), chosen);
            if (it == own.end()) { error = g.tag + ": early item " + g.items[static_cast<size_t>(chosen)] + " is not in the pool"; return false; }
            own.erase(it);
            own_early.push_back(chosen);
        }
        for (int k = 0; k < ndropped; ++k) {   // the checks the dropped copies leave
            if (w.freed_ammo && gi < w.ammo.size() && !w.ammo[gi].empty())
                own.push_back(pick_weighted(rng, w.ammo[gi]));
            else
                freed.push_back(kNothing);
        }
        size_t fillable = 0;
        for (const Location &l : g.locations) fillable += l.fillable();
        const size_t have = own.size() + own_early.size() + (w.freed_ammo ? 0 : static_cast<size_t>(ndropped));
        if (have != fillable) {
            error = g.tag + ": pool has " + std::to_string(have) + " items for " + std::to_string(fillable) + " locations";
            return false;
        }
        for (int i : own) items.push_back(pack_item(G, i));
        const bool keep_home = std::find(w.own_early.begin(), w.own_early.end(), g.tag) != w.own_early.end();
        for (int i : own_early) (keep_home ? home_early : early).push_back(pack_item(G, i));
    }
    auto name_of = [&](int p) {
        const Game &g = *w.games[static_cast<size_t>(item_game(p))];
        return labeled_name(g.tag, g.items[static_cast<size_t>(item_id(p))]);
    };
    auto zero_invs = [&] {
        std::vector<Inventory> v(ng);
        for (size_t g = 0; g < ng; ++g) v[g].assign(w.games[g]->items.size(), 0);
        return v;
    };

    // 1. early items: sphere 1 (each game's start inventory only) of their own game, or of any
    rng.shuffle(early);
    std::vector<std::pair<int, bool>> all_early;
    for (int item : home_early) all_early.emplace_back(item, true);   // most constrained first
    for (int item : early) all_early.emplace_back(item, false);
    for (const auto &[item, home] : all_early) {
        std::vector<std::pair<int, int>> slots;
        for (size_t g = 0; g < ng; ++g) {
            if (home && g != static_cast<size_t>(item_game(item))) continue;
            const Game &game = *w.games[g];
            SweepResult s = sweep(game, Inventory(game.items.size(), 0), nullptr, w.natives[g]);
            if (s.spheres.empty()) continue;
            for (int l : s.spheres[0]) {
                const Location &loc = game.locations[static_cast<size_t>(l)];
                if (loc.fillable() && !loc.excluded && placement[g][static_cast<size_t>(l)] < 0)
                    slots.emplace_back(static_cast<int>(g), l);
            }
        }
        if (slots.empty()) { error = "no sphere-1 location for " + name_of(item); return false; }
        const auto &[g, l] = slots[static_cast<size_t>(rng.below(slots.size()))];
        placement[static_cast<size_t>(g)][static_cast<size_t>(l)] = item;
    }

    // 2. progression: assumed fill over the joined world (a shared major is progression if any
    // of its members is)
    auto is_prog = [&](int p) {
        for (int q : grants.of(p))
            if (prog_flag[static_cast<size_t>(item_game(q))][static_cast<size_t>(item_id(q))]) return true;
        return false;
    };
    auto add = [&](std::vector<Inventory> &inv, int p, int n) {
        for (int q : grants.of(p)) inv[static_cast<size_t>(item_game(q))][static_cast<size_t>(item_id(q))] += n;
    };
    std::vector<int> prog, filler;
    for (int p : items) (is_prog(p) ? prog : filler).push_back(p);
    filler.insert(filler.end(), freed.begin(), freed.end());
    rng.shuffle(prog);
    std::vector<Inventory> assumed = zero_invs();
    for (int p : prog) add(assumed, p, 1);
    while (!prog.empty()) {
        const int item = prog.back();
        prog.pop_back();
        add(assumed, item, -1);
        std::vector<SweepResult> s = multi_reach(w, grants, assumed, placement);
        std::vector<std::pair<int, int>> slots;
        for (size_t g = 0; g < ng; ++g)
            for (size_t l = 0; l < placement[g].size(); ++l) {
                const Location &loc = w.games[g]->locations[l];
                if (loc.fillable() && !loc.excluded && placement[g][l] < 0 && s[g].reach.loc[l])
                    slots.emplace_back(static_cast<int>(g), static_cast<int>(l));
            }
        if (slots.empty()) { error = "no reachable location left for " + name_of(item); return false; }
        const auto &[g, l] = slots[static_cast<size_t>(rng.below(slots.size()))];
        placement[static_cast<size_t>(g)][static_cast<size_t>(l)] = item;
    }

    // 3. filler: excluded locations first, then the rest
    rng.shuffle(filler);
    std::vector<std::pair<int, int>> excluded, rest;
    for (size_t g = 0; g < ng; ++g)
        for (size_t l = 0; l < placement[g].size(); ++l) {
            const Location &loc = w.games[g]->locations[l];
            if (loc.fillable() && placement[g][l] < 0)
                (loc.excluded ? excluded : rest).emplace_back(static_cast<int>(g), static_cast<int>(l));
        }
    if (excluded.size() > filler.size()) { error = "not enough filler for excluded locations"; return false; }
    if (excluded.size() + rest.size() != filler.size()) { error = "filler count does not match the empty locations"; return false; }
    rng.shuffle(rest);
    size_t f = 0;
    for (const auto &[g, l] : excluded) placement[static_cast<size_t>(g)][static_cast<size_t>(l)] = filler[f++];
    for (const auto &[g, l] : rest) placement[static_cast<size_t>(g)][static_cast<size_t>(l)] = filler[f++];

    // 4. verify by playing it through, a sphere at a time: everything reachable with the items
    // collected so far, then everything those locations hold
    std::vector<Inventory> have = zero_invs();
    std::vector<std::vector<char>> seen(ng);
    for (size_t g = 0; g < ng; ++g) seen[g].assign(placement[g].size(), 0);
    std::vector<SweepResult> s(ng);
    out.spheres.clear();
    while (true) {
        std::vector<std::pair<int, int>> sphere;
        for (size_t g = 0; g < ng; ++g) {
            s[g] = sweep(*w.games[g], have[g], nullptr, w.natives[g]);
            for (size_t l = 0; l < placement[g].size(); ++l)
                if (s[g].reach.loc[l] && !seen[g][l]) {
                    seen[g][l] = 1;
                    if (w.games[g]->locations[l].has_id) sphere.emplace_back(static_cast<int>(g), static_cast<int>(l));
                }
        }
        if (sphere.empty()) break;
        for (const auto &[g, l] : sphere) {
            const int p = placement[static_cast<size_t>(g)][static_cast<size_t>(l)];
            if (p >= 0) add(have, p, 1);
        }
        out.spheres.push_back(std::move(sphere));
    }
    for (size_t g = 0; g < ng; ++g) {
        const Game &game = *w.games[g];
        if (s[g].inventory[static_cast<size_t>(game.goal_item)] <= 0) { error = game.tag + ": goal not reachable"; return false; }
        for (size_t l = 0; l < placement[g].size(); ++l)
            if (game.locations[l].has_id && !s[g].reach.loc[l]) { error = game.tag + ": location unreachable: " + game.locations[l].name; return false; }
    }
    out.placement = std::move(placement);
    return true;
}

}  // namespace

// (fill.h) As generate(), for the joined world.
bool generate_multi(const World &w, uint64_t seed, MultiResult &out, std::string &error, int max_attempts) {
    for (size_t g = 0; g < w.games.size(); ++g)
        if (w.games[g]->uses_natives() && (!w.natives[g] || !*w.natives[g])) {
            error = w.games[g]->tag + " logic needs native rules that QuadM does not implement yet";
            return false;
        }
    if (w.games.size() > 0x7FFF) { error = "too many games"; return false; }
    Rng rng(seed);
    std::string last;
    for (int a = 1; a <= max_attempts; ++a) {
        try {
            if (attempt_multi(w, rng, out, last)) {
                out.attempts = a;
                return true;
            }
            if (std::getenv("QUADM_FILL_DEBUG")) std::fprintf(stderr, "multi attempt %d: %s\n", a, last.c_str());
        } catch (const std::exception &e) {
            error = e.what();
            return false;
        }
    }
    error = "no valid multi-world placement after " + std::to_string(max_attempts) + " attempts (last: " + last + ")";
    return false;
}

Json game_json_multi(const World &w, size_t gi, const MultiResult &r, const std::string &logic_file) {
    const Game &g = *w.games[gi];
    const Grants grants(w);
    Json game = Json::object();
    game.set("randomized", true);
    Json logic = Json::object();
    logic.set("file", logic_file);
    logic.set("world_version", g.world_version);
    game.set("logic", logic);
    Json placements = Json::object();
    for (size_t l = 0; l < g.locations.size(); ++l) {
        const Location &loc = g.locations[l];
        if (!loc.has_id) continue;
        Json p = Json::object();
        if (loc.locked >= 0) {
            p.set("game", g.tag);
            p.set("item", g.items[static_cast<size_t>(loc.locked)]);
        } else if (r.placement[gi][l] == kNothing) {   // a shared major's freed check
            p.set("game", "none");
            p.set("item", "Nothing");
        } else {
            int packed = r.placement[gi][l];
            const int group = grants.group(packed);
            if (group >= 0)   // a shared major: this game's own member when it has one
                for (int q : grants.of(packed))
                    if (static_cast<size_t>(item_game(q)) == gi) packed = q;
            const Game &owner = *w.games[static_cast<size_t>(item_game(packed))];
            p.set("game", owner.tag);
            p.set("item", owner.items[static_cast<size_t>(item_id(packed))]);
            // how another game draws it when it has no look-alike (AP's progression logo or not)
            if (owner.tag != g.tag) {
                bool prog = false;
                for (int q : grants.of(packed))
                    prog = prog || progression_items(*w.games[static_cast<size_t>(item_game(q))])[static_cast<size_t>(item_id(q))];
                if (prog) p.set("progression", true);
            }
            if (group >= 0) p.set("shared", w.shared[static_cast<size_t>(group)].name);
        }
        placements.set(loc.name, p);
    }
    game.set("placements", placements);
    return game;
}

}  // namespace quadm::fill
