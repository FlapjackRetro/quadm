// SPDX-License-Identifier: GPL-3.0-or-later
// quadm-seed: generate a seed file from QuadM's logic files.
//
//   quadm-seed [--logic DIR] [--seed N] [--out FILE] [--multi | --shared [--freed-ammo]] [game ...]
//
// Games are m1, m2, m3, m4 (default: every logic file found). Each game's items stay in that
// game (ARCHITECTURE.md "Randomization modes": single-world pool), or with --multi the games
// share one pool (multi-world pool), or with --shared a pool where a major found in any game
// counts in every game that has it (shared majors, DECISIONS.md #41). Prints a short summary. With --out, a spoiler log is
// written next to the seed file (seed.json -> seed.spoiler.txt) unless --spoiler names another
// file or --no-spoiler is given.
#include "hint.h"
#include "randomize.h"
#include "seed.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#ifndef QUADM_VERSION
#define QUADM_VERSION "dev"
#endif

using namespace quadm;

static std::string preset_key(std::string name) {
    for (char &c : name) c = c == ' ' ? '-' : char(std::tolower(static_cast<unsigned char>(c)));
    return name;
}

int main(int argc, char **argv) {
    randomize::Dirs dirs;
    std::string out_path, spoiler_path, from_path, hint_checks;
    uint64_t seed = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());
    std::vector<std::string> games;
    bool multi = false, early_anywhere = false, no_spoiler = false, release = true, shared = false;
    randomize::SharedOptions shared_opts;
    std::array<randomize::LogicChoice, 4> logic{};   // DECISIONS.md #48 (index 0: m1)
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--logic" && i + 1 < argc) dirs.logic = argv[++i];
        else if (a == "--seed" && i + 1 < argc) seed = std::strtoull(argv[++i], nullptr, 0);
        else if (a == "--out" && i + 1 < argc) out_path = argv[++i];
        else if (a == "--multi") multi = true;
        else if (a == "--shared") multi = shared = true;   // shared majors: a multi-world pool too
        else if (a == "--freed-ammo") shared_opts.freed_ammo = true;   // shared: freed checks hold ammo
        else if (a == "--spoiler" && i + 1 < argc) spoiler_path = argv[++i];
        else if (a == "--from" && i + 1 < argc) from_path = argv[++i];   // an existing seed file
        else if (a == "--hint" && i + 1 < argc) hint_checks = argv[++i];   // with --from: a slot's checks.json
        else if (a == "--no-spoiler") no_spoiler = true;
        else if (a == "--m1-logic" && i + 1 < argc) logic[0].preset = argv[++i];   // easy | medium | hard
        else if (a == "--m1-bosses") logic[0].bosses = true;   // Mecha Ridley needs the bosses
        else if (a == "--m2-logic" && i + 1 < argc) logic[1].preset = argv[++i];   // medium | hard (#57)
        else if (a == "--m3-logic" && i + 1 < argc) logic[2].preset = argv[++i];
        else if (a == "--m3-skill" || a == "--m3-progression" || a == "--m3-qol" ||
                 a == "--m3-map-source" || a == "--m3-layout" || a == "--m3-objectives" || a == "--m3-doors" || a == "--m3-start" || a == "--m3-animals") {
            auto &sm = logic[2];
            std::string *target;
            std::vector<std::string> options;
            if (a == "--m3-skill") { target = &sm.preset; options = randomize::logic_presets("m3"); }
            else if (a == "--m3-progression") { target = &sm.progression; options = randomize::sm_progression_presets(); }
            else if (a == "--m3-map-source") { target = &sm.map.source; options = {"Local", "Fresh"}; }
            else if (a == "--m3-layout") { target = &sm.map.layout; options = {"Vanilla", "Small", "Familiar", "Standard", "Wild"}; }
            else if (a == "--m3-qol") { target = &sm.map.quality; options = {"Off", "Low", "Default", "High", "Max"}; }
            else if (a == "--m3-objectives") {
                target = &sm.map.objectives; options = {"None", "Bosses", "Minibosses", "Chozos", "Pirates", "Metroids", "Random"};
            } else if (a == "--m3-doors") { target = &sm.map.doors; options = {"Blue", "Ammo", "Beam"}; }
            else if (a == "--m3-start") { target = &sm.map.start; options = {"Ship", "Random"}; }
            else { target = &sm.map.animals; options = {"No", "Yes", "Random"}; }
            const auto value = i + 1 < argc ? preset_key(argv[++i]) : "";
            const auto it = std::find_if(options.begin(), options.end(), [&](const auto &name) { return preset_key(name) == value; });
            if (it == options.end()) {
                std::fprintf(stderr, "Invalid %s preset. Choose one of", a.c_str());
                for (const auto &name : options) std::fprintf(stderr, " %s", preset_key(name).c_str());
                std::fprintf(stderr, "\n");
                return 2;
            }
            *target = *it;
        }
        else if (a == "--m4-logic" && i + 1 < argc) logic[3].preset = argv[++i];   // easy | medium | hard (#50)
        else if (a == "--no-release") release = false;   // multi: finished games keep other games' items
        else if (a == "--early-anywhere") early_anywhere = true;   // multi: ZM's Morph Ball in any game too
        else if (a == "-h" || a == "--help") {
            std::printf("usage: quadm-seed [--logic DIR] [--seed N] [--out FILE] [--spoiler FILE | --no-spoiler] [--multi | --shared [--freed-ammo]] [--early-anywhere] [--no-release] [--m1-logic easy|medium|hard] [--m1-bosses] [--m2-logic medium|hard] [--m3-logic newbie|casual|regular|veteran|expert|master] [--m3-layout vanilla|small|familiar|standard|wild] [--m3-map-source local|fresh] [--m3-qol off|low|default|high|max] [--m3-objectives none|bosses|minibosses|chozos|pirates|metroids|random] [--m3-doors blue|ammo|beam] [--m3-start ship|random] [--m3-animals no|yes|random] [--m3-skill basic|medium|hard|very-hard|expert|extreme] [--m3-progression normal|tricky|technical|challenge] [--m4-logic easy|medium|hard] [m1 m2 m3 m4]\n       quadm-seed --from SEEDFILE --spoiler FILE\n       quadm-seed --from SEEDFILE --hint CHECKS.json\n");
            return 0;
        } else games.push_back(a);
    }
    // The games to randomize: those named, or every game with a logic file. The rest stay vanilla.
    std::array<bool, 4> randomized{};
    for (size_t i = 0; i < kGameTags.size(); ++i) {
        const std::string tag = kGameTags[i];
        randomized[i] = games.empty() ? std::filesystem::exists(dirs.logic + "/" + tag + ".json")
                                      : std::find(games.begin(), games.end(), tag) != games.end();
    }
    for (const auto &g : games)
        if (game_index(g) < 0) {
            std::fprintf(stderr, "unknown game %s (m1, m2, m3, m4)\n", g.c_str());
            return 2;
        }

    if (logic[2].map.source == "Fresh" &&
        (logic[2].map.layout == "Vanilla" || !randomize::logic_file("m3", logic[2]).empty() || !randomized[2])) {
        std::fprintf(stderr, "Fresh maps require a shuffled layout and the MapRandomizer Super Metroid backend.\n");
        return 2;
    }

    Json doc;
    std::string err;
    std::vector<std::string> log;
    if (!from_path.empty() && !hint_checks.empty()) {   // the hub's next-item hint for a slot
        hint::Hints hints;
        delivery::Ledger ledger;
        if (!read_json_file(from_path, doc, err) || !ledger.load(hint_checks) || !hints.load(dirs.logic, doc, err)) {
            std::fprintf(stderr, "%s\n", err.empty() ? "cannot read the checks file" : err.c_str());
            return 1;
        }
        const hint::Hint h = hints.next(doc, ledger);
        std::printf("%zu checks\nsoft: %s\nfull: %s\n", ledger.checks().size(), h.soft().c_str(), h.full().c_str());
        if (h.state == hint::Hint::Next) std::printf("(sphere %d, tier %d)\n", h.sphere, h.tier);
        return 0;
    }
    if (!from_path.empty()) {   // only the spoiler of an existing seed file
        std::string text;
        if (!read_json_file(from_path, doc, err) || !randomize::spoiler_text(dirs, doc, text, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        if (spoiler_path.empty()) std::fputs(text.c_str(), stdout);
        else std::ofstream(spoiler_path, std::ios::binary) << text;
        return 0;
    }
    const bool ok = randomize::make_seed_file(dirs, seed, randomized, randomize::release_version(dirs, QUADM_VERSION),
                                              doc, err, &log, multi, early_anywhere,
                                              release, {true, true, true, true}, shared ? &shared_opts : nullptr,
                                              logic);
    for (const auto &line : log) std::printf("%s\n", line.c_str());
    if (!ok) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    if (!out_path.empty()) {
        if (!write_json_file(out_path, doc, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 2;
        }
        std::printf("seed %s written to %s\n", doc["seed"].as_string().c_str(), out_path.c_str());
    }
    // A spoiler log with every seed file (DECISIONS.md #35): seed.json -> seed.spoiler.txt, the
    // hub's slotN.seed.json -> slotN.spoiler.txt naming.
    if (spoiler_path.empty() && !out_path.empty() && !no_spoiler) {
        std::filesystem::path p(out_path);
        std::string stem = p.stem().string();
        if (stem.size() > 5 && stem.compare(stem.size() - 5, 5, ".seed") == 0) stem.resize(stem.size() - 5);
        spoiler_path = (p.parent_path() / (stem + ".spoiler.txt")).string();
    }
    if (!spoiler_path.empty() && !no_spoiler) {
        std::string text;
        if (!randomize::spoiler_text(dirs, doc, text, err)) {
            std::fprintf(stderr, "%s\n", err.c_str());
            return 1;
        }
        std::ofstream(spoiler_path, std::ios::binary) << text;
        std::printf("spoiler written to %s\n", spoiler_path.c_str());
    }
    return 0;
}
