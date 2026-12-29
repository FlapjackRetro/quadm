// SPDX-License-Identifier: GPL-3.0-or-later
// Seed generation (randomize.h): picks each game's logic file, runs the fill (one game at
// a time, or all together for multi-world pool and shared majors), writes the seed file
// the hub keeps in the slot, the spoiler log, and each ROM through its game's writer.
#include "randomize.h"

#include "fill.h"
#include "logic.h"
#include "maprando.h"
#include "sm_room_table.h"
#include "mf_patch.h"
#include "mzm_patch.h"
#include "seed.h"
#include "sm_patch.h"
#include "varia_bosses.h"

#include <chrono>
#include <cctype>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <memory>
#include <cstdio>

namespace quadm::randomize {

std::string release_version(const Dirs &dirs, const std::string &build_version) {
    if (dirs.logic.empty()) return build_version;
    std::ifstream file(std::filesystem::path(dirs.logic) / ".." / "quadm-version.txt");
    std::string version;
    std::getline(file, version);
    if (!version.empty() && version.back() == '\r') version.pop_back();
    return version.empty() ? build_version : version;
}

// (randomize.h) A fill seed per game (or "multi") from the slot's seed: in a single-world
// seed each game's items depend only on its own logic choice.
uint64_t game_seed(uint64_t seed, const std::string &tag) {
    uint64_t h = seed ^ 0xCBF29CE484222325ull;   // FNV-1a over the tag
    for (unsigned char c : tag) h = (h ^ c) * 0x100000001B3ull;
    return h;
}

namespace {

// One game's logic, with VARIA's boss rules when it has native ones.
struct LoadedGame {
    logic::Game game;
    varia::Bosses bosses;
    logic::NativeFn native;
};

// A logic file by name from dirs.logic, with its boss rules when it uses natives.
bool load_logic(const Dirs &dirs, const std::string &file, LoadedGame &lg, std::string &err) {
    if (!logic::load_game_file(dirs.logic + "/" + file, lg.game, err)) return false;
    const std::string tag = lg.game.tag;
    if (lg.game.uses_natives()) {
        if (!lg.bosses.load(lg.game.native, lg.game, err)) {
            err = tag + ": " + err;
            return false;
        }
        lg.native = lg.bosses.native_fn();
    }
    return true;
}

// The shared-majors table for the games in `world`: groups with two or more members present.
bool load_shared(const Dirs &dirs, fill::World &world, Json &table, std::string &err) {
    Json doc;
    if (!read_json_file(dirs.logic + "/shared_majors.json", doc, err)) return false;
    table = Json::object();
    for (const auto &[name, members] : doc["groups"].members()) {
        fill::World::Shared sh;
        sh.name = name;
        Json present = Json::object();
        for (size_t g = 0; g < world.games.size(); ++g) {
            const logic::Game &game = *world.games[g];
            const Json &item = members[game.tag];
            if (!item.is_string()) continue;
            auto it = game.item_ids.find(item.as_string());
            if (it == game.item_ids.end()) {
                err = "shared_majors.json: " + game.tag + " has no item '" + item.as_string() + "'";
                return false;
            }
            sh.members.emplace_back(static_cast<int>(g), it->second);
            present.set(game.tag, item.as_string());
        }
        if (sh.members.size() < 2) continue;   // only one game here has it: an ordinary item
        world.shared.push_back(std::move(sh));
        table.set(name, present);
    }
    world.ammo.assign(world.games.size(), {});
    for (size_t g = 0; g < world.games.size(); ++g)
        for (const auto &[item, weight] : doc["ammo"][world.games[g]->tag].members()) {
            auto it = world.games[g]->item_ids.find(item);
            if (it == world.games[g]->item_ids.end()) {
                err = "shared_majors.json: " + world.games[g]->tag + " has no ammo item '" + item + "'";
                return false;
            }
            world.ammo[g].emplace_back(it->second, weight.as_number());
        }
    return true;
}

// Every randomized game filled together: their logic, the shared-majors table when
// `shared` is given, then the placements and spheres written into games_json/spheres.
bool fill_multi(const Dirs &dirs, uint64_t seed, const std::array<bool, 4> &randomized, Json &games_json,
                std::vector<std::vector<std::string>> &spheres, std::string &err, std::vector<std::string> *log,
                bool early_anywhere, const SharedOptions *shared, Json *shared_table,
                const std::array<LogicChoice, 4> &logic, const Json &maprando) {
    std::vector<std::unique_ptr<LoadedGame>> loaded;
    std::vector<std::string> files;
    fill::World world;
    if (early_anywhere) world.own_early.clear();
    for (size_t gi = 0; gi < kGameTags.size(); ++gi) {
        const std::string tag = kGameTags[gi];
        if (!randomized[gi]) continue;   // make_seed_file writes it
        loaded.push_back(std::make_unique<LoadedGame>());
        files.push_back(logic_file(tag, logic[gi]));
        if (tag == "m3" && maprando.is_object()) {
            if (!logic::load_game(maprando["logic"], loaded.back()->game, err)) return false;
        } else if (!load_logic(dirs, files.back(), *loaded.back(), err)) return false;
    }
    for (auto &lg : loaded) {
        world.games.push_back(&lg->game);
        world.natives.push_back(lg->game.uses_natives() ? &lg->native : nullptr);
    }
    if (shared) {
        if (!load_shared(dirs, world, *shared_table, err)) return false;
        world.freed_ammo = shared->freed_ammo;
    }
    fill::MultiResult r;
    const auto t0 = std::chrono::steady_clock::now();
    if (!fill::generate_multi(world, game_seed(seed, "multi"), r, err)) return false;
    if (log) {
        size_t nloc = 0;
        for (auto &lg : loaded) nloc += lg->game.location_ids.size();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        char line[160];
        std::snprintf(line, sizeof line, shared ? "shared majors: placed %zu locations in %zu spheres (%d attempt%s, %.0f ms)"
                                                : "multi-world pool: placed %zu locations in %zu spheres (%d attempt%s, %.0f ms)",
                      nloc, r.spheres.size(), r.attempts, r.attempts == 1 ? "" : "s", ms);
        log->push_back(line);
    }
    for (size_t g = 0; g < loaded.size(); ++g)
        games_json.set(loaded[g]->game.tag, fill::game_json_multi(world, g, r, files[g]));
    for (const auto &sphere : r.spheres) {
        std::vector<std::string> v;
        for (const auto &[g, l] : sphere)
            v.push_back(loaded[static_cast<size_t>(g)]->game.tag + ":" +
                        loaded[static_cast<size_t>(g)]->game.locations[static_cast<size_t>(l)].name);
        spheres.push_back(std::move(v));
    }
    return true;
}

}  // namespace

// (randomize.h) The logic presets a game offers, easiest first (none: one logic file).
const std::vector<std::string> &logic_presets(const std::string &tag) {
    static const std::vector<std::string> m1 = {"easy", "medium", "hard"};   // DECISIONS.md #48
    static const std::vector<std::string> m3 = {"Basic", "Medium", "Hard", "Very Hard", "Expert", "Extreme"};
    static const std::vector<std::string> m4 = {"easy", "medium", "hard"};   // #50
    static const std::vector<std::string> m2 = {"medium", "hard"};           // #57
    static const std::vector<std::string> none;
    return tag == "m1" ? m1 : tag == "m2" ? m2 : tag == "m3" ? m3 : tag == "m4" ? m4 : none;
}

const std::vector<std::string> &sm_progression_presets() {
    static const std::vector<std::string> presets = {"Normal", "Tricky", "Technical", "Challenge"};
    return presets;
}

// (randomize.h) The preset New Game starts on.
std::string default_preset(const std::string &tag) {
    return tag == "m1" || tag == "m2" || tag == "m4" ? "medium" : tag == "m3" ? "Basic" : "";
}

// The preset in <tag>.json: the logic the game had before it had presets, so a seed that names
// <tag>.json keeps meaning what it was filled with. Fusion's default moved to Medium (#50) while
// m4.json stays Easy; AM2R's is Medium (#57) while m2.json stays the apworld's own, Hard.
std::string base_preset(const std::string &tag) {
    return tag == "m4" ? "easy" : tag == "m2" ? "hard" : tag == "m3" ? "regular" : default_preset(tag);
}

// (randomize.h) The file for a choice: <tag>[-preset][-bosses].json, with the preset left
// out when it's the one in <tag>.json.
std::string logic_file(const std::string &tag, const LogicChoice &c) {
    if (logic_presets(tag).empty()) return tag + ".json";
    const std::string preset = c.preset.empty() ? default_preset(tag) : c.preset;
    if (tag == "m3") {
        static const std::vector<std::string> varia = {"newbie", "casual", "regular", "veteran", "expert", "master"};
        if (std::find(varia.begin(), varia.end(), preset) == varia.end()) return {};
    }
    return tag + (preset == base_preset(tag) ? "" : "-" + preset) + (tag == "m1" && c.bosses ? "-bosses" : "") +
           ".json";
}

// (randomize.h) The logic file a seed's game was filled with (older seeds: <tag>.json).
std::string seed_logic_file(const Json &seed, const std::string &tag) {
    if (tag == "m3" && seed["games"][tag]["maprando"].is_object()) return {};
    const Json &f = seed["games"][tag]["logic"]["file"];
    return f.is_string() && !f.as_string().empty() ? f.as_string() : tag + ".json";
}

std::string location_label(const Json &seed, const std::string &tag, const std::string &location) {
    if (tag != "m3") return location;
    struct Labels { std::string varia, maprando; };
    static const auto labels = [] {
        const Json table = Json::parse(kSmRoomTable);
        std::map<int, int> pickups;
        for (const auto &entry : table.members()) ++pickups[entry.second["room_address"].as_int()];
        std::map<std::string, Labels> out;
        for (const auto &entry : table.members()) {
            const Json &row = entry.second;
            const auto &key = row["name"].as_string();
            Labels names{row["varia_room"].as_string(), row["maprando_room"].as_string()};
            if (pickups[row["room_address"].as_int()] > 1) {
                names.varia += " / " + key;
                names.maprando += " / " + row["maprando_node"].as_string();
            }
            out.emplace(key, std::move(names));
        }
        return out;
    }();
    const auto it = labels.find(location);
    if (it == labels.end()) return location;
    return seed["games"]["m3"]["maprando"].is_object() ? it->second.maprando : it->second.varia;
}

bool read_seed_logic(const std::string &dir, const Json &seed, const std::string &tag, Json &doc, std::string &err) {
    const Json &embedded = seed["games"][tag]["maprando"]["logic"];
    if (tag == "m3" && embedded.is_object()) { doc = embedded; return true; }
    return read_json_file(dir + "/" + seed_logic_file(seed, tag), doc, err);
}

// (randomize.h) Builds the seed document: settings, every game's placements (or
// randomized: false, and played: false for games left out), and the spheres.
bool make_seed_file(const Dirs &dirs, uint64_t seed, const std::array<bool, 4> &randomized,
                    const std::string &quadm_version, Json &doc, std::string &err, std::vector<std::string> *log,
                    bool multi_world, bool early_anywhere, bool release_on_goal, const std::array<bool, 4> &played,
                    const SharedOptions *shared, const std::array<LogicChoice, 4> &logic) {
    if (shared && !multi_world) {
        err = "shared majors is a multi-world pool";
        return false;
    }
    std::array<bool, 4> rand = randomized;   // an off game is never randomized
    for (size_t i = 0; i < rand.size(); ++i) rand[i] = rand[i] && played[i];
    char seed_text[32];
    std::snprintf(seed_text, sizeof seed_text, "%016llX", static_cast<unsigned long long>(seed));
    doc = Json::object();
    doc.set("format", 1);
    doc.set("seed", seed_text);
    doc.set("mode", shared ? "shared_majors" : multi_world ? "multi_world_pool" : "single_world_pool");
    doc.set("travel_logic", "realistic");
    doc.set("quadm_version", quadm_version);
    Json games_json = Json::object();
    Json mr;
    const std::string sm_choice = logic[2].preset.empty() ? default_preset("m3") : logic[2].preset;
    if (rand[2] && logic_file("m3", logic[2]).empty()) {
        // The first experiment exposed two Basic profiles via --m3-logic.
        const std::string skill = sm_choice == "maprando" || sm_choice == "maprando-technical" ? "Basic" : sm_choice;
        const std::string progression = logic[2].progression.empty()
            ? (sm_choice == "maprando-technical" ? "Technical" : "Normal") : logic[2].progression;
        if (!maprando::generate(dirs, seed_text, skill, progression, logic[2].map, mr, err)) return false;
        if (log) log->push_back("Super Metroid: MapRandomizer, " + logic[2].map.layout + " map, " + skill + " skill, " + progression + " progression");
    }
    const bool only_maprando = mr.is_object() && !rand[0] && !rand[1] && !rand[3];
    std::vector<std::vector<std::string>> spheres;
    if (multi_world) {
        Json shared_table = Json::object();
        if (!only_maprando && !fill_multi(dirs, seed, rand, games_json, spheres, err, log, early_anywhere, shared, &shared_table, logic, mr))
            return false;
        doc.set("early_items", early_anywhere ? "anywhere" : "own_game_m1");
        doc.set("release", release_on_goal ? "on_goal" : "off");
        if (shared) {   // DECISIONS.md #41
            doc.set("freed_checks", shared->freed_ammo ? "ammo" : "empty");
            doc.set("shared_majors", shared_table);
        }
    }

    if (!multi_world || only_maprando) {
        for (size_t gi = 0; gi < kGameTags.size(); ++gi) {
            const std::string tag = kGameTags[gi];
            if (!rand[gi]) continue;   // written below
            if (tag == "m3" && mr.is_object()) {
                Json game = Json::object();
                game.set("randomized", true);
                game.set("placements", mr["placements"]);
                games_json.set(tag, game);
                for (size_t i = 0; i < mr["spheres"].size(); ++i) {
                    if (spheres.size() <= i) spheres.resize(i + 1);
                    for (const auto &ref : mr["spheres"][i].items()) spheres[i].push_back(ref.as_string());
                }
                continue;
            }
            logic::Game g;
            const std::string file = logic_file(tag, logic[gi]);
            if (!logic::load_game_file(dirs.logic + "/" + file, g, err)) return false;
            varia::Bosses bosses;
            logic::NativeFn native;
            if (g.uses_natives()) {
                if (!bosses.load(g.native, g, err)) {
                    err = tag + ": " + err;
                    return false;
                }
                native = bosses.native_fn();
            }
            fill::Result r;
            const auto t0 = std::chrono::steady_clock::now();
            if (!fill::generate(g, game_seed(seed, tag), &native, r, err)) {
                err = tag + ": " + err;
                return false;
            }
            if (log) {
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                char line[160];
                std::snprintf(line, sizeof line, "%s: placed %zu locations in %zu spheres (%d attempt%s, %.0f ms)",
                              tag.c_str(), static_cast<size_t>(g.location_ids.size()), r.spheres.size(), r.attempts,
                              r.attempts == 1 ? "" : "s", ms);
                log->push_back(line);
            }
            games_json.set(tag, fill::game_json(g, r, file));
            for (size_t s = 0; s < r.spheres.size(); ++s) {
                if (spheres.size() <= s) spheres.resize(s + 1);
                for (int l : r.spheres[s]) spheres[s].push_back(tag + ":" + g.locations[static_cast<size_t>(l)].name);
            }
        }
    }
    // the unrandomized games, in tag order like the rest
    Json all = Json::object();
    for (size_t gi = 0; gi < kGameTags.size(); ++gi) {
        const std::string tag = kGameTags[gi];
        if (rand[gi]) {
            Json &game = all.set(tag, games_json[tag]);
            if (tag == "m3" && mr.is_object()) {
                Json backend = Json::object();
                for (const char *key : {"revision", "settings", "plan", "logic"}) backend.set(key, mr[key]);
                backend.set("quality_preset", logic[2].map.quality);
                game.set("maprando", backend);
                Json descriptor = Json::object();
                descriptor.set("backend", "maprando");
                descriptor.set("world_version", mr["logic"]["source"]["world_version"]);
                game.set("logic", descriptor);
            }
            continue;
        }
        Json g = Json::object();
        g.set("randomized", false);
        if (!played[gi]) g.set("played", false);   // DECISIONS.md #40
        all.set(tag, g);
    }
    doc.set("games", all);
    Json sp = Json::array();
    for (const auto &s : spheres) {
        Json a = Json::array();
        for (const auto &n : s) a.push_back(n);
        sp.push_back(a);
    }
    doc.set("spheres", sp);
    return true;
}

// (randomize.h) The spoiler log: settings, the progression items sphere by sphere, then
// every location of every randomized game.
bool spoiler_text(const Dirs &dirs, const Json &seed, std::string &out, std::string &err) {
    static const std::map<std::string, std::string> titles = {
        {"m1", "Metroid: Zero Mission"}, {"m2", "AM2R"}, {"m3", "Super Metroid"}, {"m4", "Metroid Fusion"}};
    const bool shared = seed["mode"].as_string() == "shared_majors";
    const bool multi = seed["mode"].as_string() == "multi_world_pool" || shared;
    // progression items per game, from its logic
    std::map<std::string, std::set<std::string>> prog;
    for (const auto &[tag, g] : seed["games"].members()) {
        if (!g["randomized"].as_bool()) continue;
        logic::Game game;
        Json doc;
        if (!read_seed_logic(dirs.logic, seed, tag, doc, err) || !logic::load_game(doc, game, err)) return false;
        const auto flags = logic::progression_items(game);
        for (size_t i = 0; i < flags.size(); ++i)
            if (flags[i]) prog[tag].insert(game.items[i]);
    }
    auto label = [&](const std::string &tag) {
        std::string l = tag;
        for (char &c : l) c = char(std::toupper(static_cast<unsigned char>(c)));
        return l;
    };
    auto item_text = [&](const Json &p) {
        if (p["shared"].is_string()) return p["shared"].as_string() + " (shared)";   // DECISIONS.md #41
        return multi ? labeled_item_name(p["game"].as_string(), p["item"].as_string()) : p["item"].as_string();
    };
    std::string o;
    o += "QuadM spoiler log\n";
    o += "Seed: " + seed["seed"].as_string() + "\n";
    o += std::string("Mode: ") + (shared ? "Shared majors" : multi ? "Multi-world pool" : "Single-world pool") + "\n";
    // each game's logic preset (DECISIONS.md #48): "M1 logic: hard, bosses required"
    for (const auto &[tag, g] : seed["games"].members()) {
        if (!g["randomized"].as_bool()) continue;
        if (g["maprando"].is_object()) {
            const auto &settings = g["maprando"]["settings"];
            o += "M3 logic: MapRandomizer (" + settings["skill_assumption_settings"]["preset"].as_string() +
                 " / " + settings["item_progression_settings"]["preset"].as_string() +
                 ", " + settings["map_settings"]["preset"].as_string() + " map, " + settings["quality_of_life_settings"]["item_markers"].as_string() + " item markers)\n";
            const auto &quality = g["maprando"]["quality_preset"];
            o += "  Quality of life: " + (quality.is_string() ? quality.as_string() : std::string("Default")) +
                 ", objectives: " + settings["objective_settings"]["preset"].as_string() +
                 ", doors: " + settings["doors_settings"]["preset"].as_string() +
                 ", start: " + settings["start_location_settings"]["mode"].as_string() +
                 ", save the animals: " + settings["save_animals"].as_string() + "\n";
            continue;
        }
        std::string f = seed_logic_file(seed, tag);
        f = f.substr(tag.size(), f.size() - tag.size() - 5);   // "-hard-bosses"
        std::string preset = base_preset(tag), goal;
        for (size_t p = 0; p < f.size();) {
            const size_t n = f.find('-', p + 1);
            const std::string part = f.substr(p + 1, n == std::string::npos ? std::string::npos : n - p - 1);
            if (part == "bosses") goal = ", bosses required";
            else if (!part.empty()) preset = part;
            p = n == std::string::npos ? f.size() : n;
        }
        if (!logic_presets(tag).empty()) o += label(tag) + " logic: " + preset + goal + "\n";
    }
    if (shared) {
        o += std::string("Freed checks: ") +
             (seed["freed_checks"].as_string() == "ammo" ? "extra ammo of that game" : "empty (Nothing)") + "\n";
        o += "Shared:";
        for (const auto &[name, members] : seed["shared_majors"].members()) {
            o += "\n  " + name + ":";
            for (const auto &[tag, item] : members.members()) {
                std::string l = tag;
                for (char &c : l) c = char(std::toupper(static_cast<unsigned char>(c)));
                o += " " + l + (item.as_string() == name ? "" : " (" + item.as_string() + ")");
            }
        }
        o += "\n";
    }
    if (seed["early_items"].is_string())
        o += "Early items: " +
             std::string(seed["early_items"].as_string() == "anywhere" ? "any game's sphere 1"
                                                                      : "Zero Mission's Morph Ball at Brinstar Morph Ball") +
             "\n";
    if (multi)   // seeds from before the setting release (DECISIONS.md #38)
        o += std::string("Finished games: ") +
             (seed["release"].as_string() == "off" ? "keep other games' items (go back for them)"
                                                   : "release their remaining items to the other games") +
             "\n";
    // The fill always assumes the strictest mode the slot may play in (DECISIONS.md #16), so the
    // travel mode chosen at New Game (or switched to later) isn't part of the seed.
    o += "Logic assumes travel: " + seed["travel_logic"].as_string() +
         (seed["travel_logic"].as_string() == "realistic" ? " (the stricter mode: holds for Permissive play too)" : "") +
         "\n";
    o += "QuadM version: " + seed["quadm_version"].as_string() + "\n";
    o += "Games: ";
    bool first = true;
    std::string off;
    for (const auto &[tag, g] : seed["games"].members()) {
        if (g["played"].is_bool() && !g["played"].as_bool()) {   // DECISIONS.md #40
            off += (off.empty() ? "" : ", ") + label(tag) + " " + titles.at(tag);
            continue;
        }
        o += (first ? "" : ", ") + label(tag) + " " + titles.at(tag) + (g["randomized"].as_bool() ? "" : " (vanilla)");
        first = false;
    }
    if (!off.empty()) o += "\nNot played: " + off;
    o += "\n\nPlaythrough (progression items, sphere by sphere: each sphere is what the previous ones open up)\n";
    int n = 0;
    for (const Json &sphere : seed["spheres"].items()) {
        ++n;
        std::string lines;
        for (const Json &ref : sphere.items()) {
            const std::string r = ref.as_string();
            const size_t c = r.find(':');
            const std::string tag = r.substr(0, c), loc = r.substr(c + 1);
            const Json &p = seed["games"][tag]["placements"][loc];
            if (!p.is_object() || !prog[p["game"].as_string()].count(p["item"].as_string())) continue;
            lines += "  " + label(tag) + "  " + location_label(seed, tag, loc) + ": " + item_text(p) + "\n";
        }
        if (!lines.empty()) o += "\nSphere " + std::to_string(n) + "\n" + lines;
    }
    o += "\n\nAll locations\n";
    for (const auto &[tag, g] : seed["games"].members()) {
        if (!g["randomized"].as_bool()) continue;
        o += "\n" + label(tag) + " " + titles.at(tag) + "\n";
        for (const auto &[loc, p] : g["placements"].members()) o += "  " + location_label(seed, tag, loc) + ": " + item_text(p) + "\n";
    }
    out = std::move(o);
    return true;
}

// (randomize.h) Games patched here; AM2R gets its items over the link (am2r.cpp).
bool has_writer(const std::string &tag) { return tag == "m1" || tag == "m3" || tag == "m4"; }

// (randomize.h) A game's ROM with the seed written in, by that game's writer.
bool patch_game(const Dirs &dirs, const std::string &tag, const Json &seed, const std::vector<uint8_t> &rom,
                std::vector<uint8_t> &out, std::string &err) {
    if (tag == "m1") {
        Json logic;
        if (!read_json_file(dirs.logic + "/" + seed_logic_file(seed, "m1"), logic, err)) return false;
        mzm::PatchInput input;
        return mzm::input_from_seed(seed, logic, input, err, dirs.deps + "/mzm-apworld", dirs.sprites) &&
               mzm::patch_rom(rom, dirs.deps + "/mzm-apworld/patcher/data", input, out, err);
    }
    if (tag == "m3") {
        if (seed["games"][tag]["maprando"].is_object())
            return maprando::patch(dirs, seed, rom, out, err);
        Json tmpl;
        return read_json_file(dirs.patch + "/m3.json", tmpl, err) &&
               sm::patch_rom(rom, dirs.deps + "/archipelago/worlds/sm", seed, tmpl, out, err, dirs.sprites);
    }
    if (tag == "m4") {
        Json tmpl, patch;
        return read_json_file(dirs.patch + "/m4.json", tmpl, err) && mf::patch_from_seed(seed, tmpl, patch, err, dirs.sprites) &&
               mf::patch_rom(rom, dirs.deps + "/fusion-apworld/worlds/metroidfusion", patch, tmpl, out, err);
    }
    err = "no seed writer for " + tag + " (m1, m3 and m4 have one)";
    return false;
}

}  // namespace quadm::randomize
