// SPDX-License-Identifier: GPL-3.0-or-later
// The seed record (seed.h): each save slot's seed.txt, a key=value file with the seed
// number, mode, games and travel; plus the names used for modes, travel and items.
#include "seed.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <map>
#include <random>

namespace quadm {

namespace {

// The enum value whose key() is k; false when none matches.
template <typename E, size_t N>
bool from_key(const std::string &k, const E (&values)[N], const char *(*key)(E), E &out) {
    for (E v : values)
        if (k == key(v)) {
            out = v;
            return true;
        }
    return false;
}

const Mode kModes[] = {Mode::Vanilla, Mode::SingleWorldPool, Mode::MultiWorldPool, Mode::SharedMajors};
const Travel kTravels[] = {Travel::Realistic, Travel::Permissive, Travel::Speed};

// Local time as 2026-01-31T12:00:00, for the record's created= line.
std::string now_iso() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%S", &tm);
    return buf;
}

}  // namespace

// (seed.h) "Missile (M3)": an item named with its game, as the spoiler and hints show it.
std::string labeled_item_name(const std::string &tag, const std::string &item) {
    if (tag == "none") return item;   // a shared majors check that holds nothing (DECISIONS.md #41)
    std::string label = tag;
    for (char &c : label)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return item + " (" + label + ")";
}

// Keys are what seed.txt stores; labels are what the menus show.
const char *mode_key(Mode m) {
    switch (m) {
    case Mode::Vanilla: return "vanilla";
    case Mode::SingleWorldPool: return "single-world-pool";
    case Mode::MultiWorldPool: return "multi-world-pool";
    case Mode::SharedMajors: return "shared-majors";
    }
    return "vanilla";
}

const char *mode_label(Mode m) {
    switch (m) {
    case Mode::Vanilla: return "Vanilla";
    case Mode::SingleWorldPool: return "Single-world pool";
    case Mode::MultiWorldPool: return "Multi-world pool";
    case Mode::SharedMajors: return "Shared majors";
    }
    return "Vanilla";
}

const char *travel_key(Travel t) {
    switch (t) {
    case Travel::Realistic: return "realistic";
    case Travel::Permissive: return "permissive";
    case Travel::Speed: return "speed";
    }
    return "realistic";
}

const char *travel_label(Travel t) {
    switch (t) {
    case Travel::Realistic: return "Realistic";
    case Travel::Permissive: return "Permissive";
    case Travel::Speed: return "Speed";
    }
    return "Realistic";
}

int game_index(const std::string &tag) {
    for (size_t i = 0; i < kGameTags.size(); ++i)
        if (tag == kGameTags[i]) return int(i);
    return -1;
}

// Every game randomized except in Vanilla (how format 1 records read).
std::array<bool, 4> default_randomized(Mode mode) {
    const bool on = mode != Mode::Vanilla;
    return {on, on, on, on};
}

bool SeedRecord::is_randomized(const std::string &tag) const {
    const int i = game_index(tag);
    return i >= 0 && randomized[size_t(i)];
}

bool SeedRecord::is_played(const std::string &tag) const {
    const int i = game_index(tag);
    return i >= 0 && played[size_t(i)];
}

// (seed.h) A game not played is not randomized either; AM2R's variant follows: the
// multisquared build when randomized, Community Updates otherwise.
void SeedRecord::set_played(const std::array<bool, 4> &games) {
    played = games;
    for (size_t i = 0; i < played.size(); ++i) randomized[i] = randomized[i] && played[i];
    am2r = randomized[1] ? "multisquared" : "community-updates";
}

// (seed.h) A new seed with a random number. Logic assumes Realistic travel unless Speed
// was chosen, so travel can later move between Realistic and Permissive.
SeedRecord SeedRecord::fresh(Mode mode, Travel travel, const std::string &version) {
    SeedRecord r;
    std::random_device rd;
    r.seed = (uint64_t(rd()) << 32) ^ uint64_t(rd());
    r.mode = mode;
    r.randomized = default_randomized(mode);
    r.am2r = r.randomized[1] ? "multisquared" : "community-updates";
    r.travel = travel;
    r.logic_travel = travel == Travel::Speed ? Travel::Speed : Travel::Realistic;   // see travel_switch_check
    r.created = now_iso();
    r.quadm_version = version;
    return r;
}

// (seed.h) Written to a .tmp file and renamed over the old one, so a crash never leaves
// a half-written record.
bool write_seed(const std::string &path, const SeedRecord &r) {
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::trunc);
        f << "# QuadM save slot: seed record (docs/DECISIONS.md #16)\n"
          << "format=" << SeedRecord{}.format << '\n'   // always the current format
          << "seed=" << r.seed << '\n'
          << "mode=" << mode_key(r.mode) << '\n'
          << "randomized=" << [&] {
                 std::string list;   // game tags, comma-separated; empty = none
                 for (size_t i = 0; i < kGameTags.size(); ++i)
                     if (r.randomized[i]) list += (list.empty() ? "" : ",") + std::string(kGameTags[i]);
                 return list;
             }() << '\n'
          << "games=" << [&] {
                 std::string list;   // the games played (DECISIONS.md #40)
                 for (size_t i = 0; i < kGameTags.size(); ++i)
                     if (r.played[i]) list += (list.empty() ? "" : ",") + std::string(kGameTags[i]);
                 return list;
             }() << '\n'
          << "travel=" << travel_key(r.travel) << '\n'
          << "logic_travel=" << travel_key(r.logic_travel) << '\n'
          << "am2r=" << r.am2r << '\n'
          << "created=" << r.created << '\n'
          << "quadm=" << r.quadm_version << '\n';
        if (r.adopted) f << "adopted=1\n";
        if (r.sm_maprando) f << "sm_backend=maprando\n";
        if (r.is_archipelago())
            f << "ap_server=" << r.ap_server << '\n' << "ap_slot=" << r.ap_slot << '\n'
              << "ap_seed=" << r.ap_seed_name << '\n';
        if (!f) return false;
    }
    std::remove(path.c_str());
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

// (seed.h) Reads any format so far: missing keys take their older meaning. False when
// seed or mode is missing or a value isn't known.
bool read_seed(const std::string &path, SeedRecord &r) {
    std::ifstream f(path);
    if (!f) return false;
    std::map<std::string, std::string> kv;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq != std::string::npos) kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    if (!kv.count("seed") || !kv.count("mode")) return false;
    SeedRecord out;
    out.format = std::atoi(kv["format"].c_str());
    out.seed = std::strtoull(kv["seed"].c_str(), nullptr, 10);
    if (!from_key(kv["mode"], kModes, mode_key, out.mode)) return false;
    // a comma-separated list of game tags; false for a game this QuadM doesn't know
    auto tag_list = [](const std::string &list, std::array<bool, 4> &flags) {
        flags = {};
        size_t start = 0;
        while (start <= list.size()) {
            size_t end = list.find(',', start);
            if (end == std::string::npos) end = list.size();
            const std::string tag = list.substr(start, end - start);
            if (!tag.empty()) {
                const int i = game_index(tag);
                if (i < 0) return false;
                flags[size_t(i)] = true;
            }
            start = end + 1;
        }
        return true;
    };
    if (kv.count("randomized")) {
        if (!tag_list(kv["randomized"], out.randomized)) return false;
    } else {
        out.randomized = default_randomized(out.mode);   // format 1
    }
    if (kv.count("games")) {   // format 3; before it every game is played
        if (!tag_list(kv["games"], out.played)) return false;
        for (size_t i = 0; i < out.played.size(); ++i) out.randomized[i] = out.randomized[i] && out.played[i];
    }
    if (kv.count("travel")) from_key(kv["travel"], kTravels, travel_key, out.travel);
    if (kv.count("logic_travel")) from_key(kv["logic_travel"], kTravels, travel_key, out.logic_travel);
    if (kv.count("am2r")) out.am2r = kv["am2r"];
    out.created = kv["created"];
    out.quadm_version = kv["quadm"];
    out.adopted = kv["adopted"] == "1";
    out.sm_maprando = kv["sm_backend"] == "maprando";
    out.ap_server = kv["ap_server"];
    out.ap_slot = kv["ap_slot"];
    out.ap_seed_name = kv["ap_seed"];
    r = out;
    return true;
}

// (seed.h) Why travel can't change to `to`, or "" when it can.
std::string travel_switch_check(const SeedRecord &r, Travel to) {
    if (to == r.travel) return "";
    if (r.travel == Travel::Speed || to == Travel::Speed || r.logic_travel == Travel::Speed)
        return "Speed travel is fixed for the whole seed";
    if (to == Travel::Realistic && r.logic_travel != Travel::Realistic)
        return "this seed's logic assumes Permissive travel, so Realistic could strand you";
    return "";
}

// (seed.h) Travel is offered at a game's home save, or at any save unless travel is
// Realistic.
bool save_offers_travel(Travel t, bool at_home) { return at_home || t != Travel::Realistic; }

}  // namespace quadm
