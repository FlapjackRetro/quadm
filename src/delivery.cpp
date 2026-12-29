// SPDX-License-Identifier: GPL-3.0-or-later
// Item delivery (delivery.h), the offline stand-in for an Archipelago server: the ledger
// of checked locations, the items each game is owed from it, and one client per emulated
// game that reads checks from and writes items into the running game's memory, ported
// from each apworld's own client.
#include "delivery.h"

#include "libretro_api.h"
#include "mzm_patch.h"
#include "seed.h"
#include "terminal.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <regex>
#include <sstream>

namespace quadm::delivery {

// ---------------------------------------------------------------- ledger

// (delivery.h) The slot's ledger file: checks as "tag:location" in the order found, and the
// games finished. False (empty ledger) when the file is missing or unreadable.
bool Ledger::load(const std::string &path) {
    checks_.clear();
    seen_.clear();
    Json doc;
    std::string err;
    received_.clear();
    server_items_ = 0;
    finished_.clear();
    archipelago_ = false;
    play_ms_ = 0;
    partial_time_ = false;
    if (!read_json_file(path, doc, err)) return false;
    // JSON numbers are doubles. Whole milliseconds are exact through 2^53 - 1.
    // A ledger from before timing began can only report time tracked since the update.
    const double ms = doc["play_ms"].as_number();
    if (ms > 0 && ms <= 9007199254740991.0) play_ms_ = static_cast<uint64_t>(ms);
    partial_time_ = !doc["play_ms"].is_number() || doc["partial_time"].as_bool();
    for (const Json &f : doc["finished"].items()) finish(f.as_string());
    auto split = [](const std::string &t, std::string &tag, std::string &loc) {
        const size_t colon = t.find(':');
        if (colon == std::string::npos) return false;
        tag = t.substr(0, colon);
        loc = t.substr(colon + 1);
        return true;
    };
    std::string tag, loc;
    for (const Json &c : doc["checks"].items())
        if (split(c.as_string(), tag, loc)) add_check(tag, loc);
    // Archipelago (#62): "tag:location" for a check, {"item", "player"} for an item sent
    if (doc["archipelago"].is_object()) {
        archipelago_ = true;
        const Json &ap = doc["archipelago"];
        server_items_ = int(ap["server_items"].as_int());
        for (const Json &r : ap["received"].items()) {
            if (r.is_string() && split(r.as_string(), tag, loc)) received_.push_back({tag, loc, "", ""});
            else if (r.is_object()) received_.push_back({"ap", "", r["item"].as_string(), r["player"].as_string()});
        }
    }
    return true;
}

bool Ledger::save(const std::string &path, std::string &error) const {
    Json doc = Json::object();
    doc.set("format", 1);
    doc.set("play_ms", static_cast<int64_t>(play_ms_));
    if (partial_time_) doc.set("partial_time", true);
    Json a = Json::array();
    for (const auto &[tag, loc] : checks_) a.push_back(tag + ":" + loc);
    doc.set("checks", a);
    Json f = Json::array();
    for (const auto &tag : finished_) f.push_back(tag);
    doc.set("finished", f);
    if (archipelago_) {
        Json ap = Json::object();
        ap.set("server_items", server_items_);
        Json r = Json::array();
        for (const Received &x : received_) {
            if (x.game != "ap") {
                r.push_back(x.game + ":" + x.location);
            } else {
                Json o = Json::object();
                o.set("item", x.item);
                o.set("player", x.player);
                r.push_back(o);
            }
        }
        ap.set("received", r);
        doc.set("archipelago", ap);
    }
    return write_json_file(path, doc, error);
}

// (delivery.h) False when the check was already recorded.
bool Ledger::add(const std::string &tag, const std::string &location) {
    if (!add_check(tag, location)) return false;
    if (archipelago_) received_.push_back({tag, location, "", ""});
    return true;
}

bool Ledger::add_check(const std::string &tag, const std::string &location) {
    if (!seen_.insert({tag, location}).second) return false;
    checks_.emplace_back(tag, location);
    return true;
}

// (delivery.h) One of this slot's own checks came back from the server: already received when
// the check was made here. Not made here (the server released or collected it): received now,
// as sent, so each game is given it rather than waiting to find it.
void Ledger::receive(const std::string &item, const std::string &player, const std::string &game,
                     const std::string &location) {
    ++server_items_;
    if (!game.empty() && has(game, location)) return;
    received_.push_back({"ap", "", item, player});
}

bool Ledger::has(const std::string &tag, const std::string &location) const { return seen_.count({tag, location}) != 0; }

// (delivery.h) Every item game `tag` has been sent, in check order: the placements its
// items sit at, plus its member of any shared major found.
std::vector<Owed> owed(const Json &seed, const Ledger &ledger, const std::string &tag) {
    std::vector<Owed> out;
    auto at = [&](const std::string &game, const std::string &loc) {
        const Json &p = seed["games"][game]["placements"][loc];
        if (!p.is_object()) return;
        if (p["game"].as_string() == tag) {
            out.push_back({p["item"].as_string(), game, loc, ""});
        } else if (p["shared"].is_string()) {   // a shared major: this game's member too (#41)
            const Json &mine = seed["shared_majors"][p["shared"].as_string()][tag];
            if (mine.is_string()) out.push_back({mine.as_string(), game, loc, ""});
        }
    };
    if (!ledger.archipelago()) {
        for (const auto &[game, loc] : ledger.checks()) at(game, loc);
        return out;
    }
    for (const Received &r : ledger.received()) {   // #62
        if (r.game != "ap") {
            at(r.game, r.location);
        } else {
            const std::string mine = own_item(seed, r.item, tag);
            if (!mine.empty()) out.push_back({mine, "ap", "", r.player});
        }
    }
    return out;
}

// (delivery.h) The apworld's names (apworld/quadm/data.py): "<item> (M1)", "<group> (Shared)".
std::string own_item(const Json &seed, const std::string &ap_name, const std::string &tag) {
    const size_t open = ap_name.rfind(" (");
    if (open == std::string::npos || ap_name.back() != ')') return "";
    const std::string base = ap_name.substr(0, open), label = ap_name.substr(open + 2, ap_name.size() - open - 3);
    if (label == "Shared") {
        const Json &mine = seed["shared_majors"][base][tag];
        return mine.is_string() ? mine.as_string() : "";
    }
    std::string t = label;
    for (char &c : t) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return t == tag ? base : "";
}

std::string source_name(const Owed &o) { return o.player.empty() ? game_title(o.found_in) : o.player; }

std::string found_item_label(const Json &placement) {
    const auto &shared = placement["shared"];
    if (shared.is_string()) return shared.as_string() + " (Shared)";
    const auto &owner = placement["game"].as_string();
    const auto &item = placement["item"].as_string();
    if (owner == "m3" && item == "Morph Ball") return labeled_item_name(owner, "Morphing Ball");
    return labeled_item_name(owner, item);
}

bool Ledger::finish(const std::string &tag) {
    if (finished(tag)) return false;
    finished_.push_back(tag);
    return true;
}

bool Ledger::finished(const std::string &tag) const {
    return std::find(finished_.begin(), finished_.end(), tag) != finished_.end();
}

bool Ledger::all_finished(const std::array<bool, 4> &played) const {
    bool any = false;
    for (size_t i = 0; i < played.size(); ++i) {
        if (!played[i]) continue;
        if (!finished(kGameTags[i])) return false;
        any = true;
    }
    return any;
}

// (delivery.h) Release (on unless the seed says off): finishing a game sends everything
// left in it.
bool release_on_goal(const Json &seed) { return seed["release"].as_string() != "off"; }

// (delivery.h) Mark a game finished and, with release on, check all its locations; the
// number of checks added.
int finish_game(const Json &seed, Ledger &ledger, const std::string &tag) {
    if (!ledger.finish(tag) || !release_on_goal(seed)) return 0;
    int n = 0;
    for (const auto &[loc, p] : seed["games"][tag]["placements"].members())
        if (p.is_object() && ledger.add(tag, loc)) ++n;
    return n;
}

const char *game_title(const std::string &tag) {
    if (tag == "m1") return "Zero Mission";
    if (tag == "m2") return "AM2R";
    if (tag == "m3") return "Super Metroid";
    if (tag == "m4") return "Fusion";
    return "QuadM";
}

namespace {

std::string slurp(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Little-endian access to a running game's memory by bus address (GBA) or into one region.
struct Mem {
    uint8_t *p = nullptr;
    size_t n = 0;
    bool ok(size_t off, size_t len) const { return p && off + len <= n; }
    uint32_t get(size_t off, size_t len) const {
        uint32_t v = 0;
        for (size_t i = 0; i < len; ++i) v |= uint32_t(p[off + i]) << (8 * i);
        return v;
    }
    void put(size_t off, size_t len, uint32_t v) {
        for (size_t i = 0; i < len; ++i) p[off + i] = uint8_t(v >> (8 * i));
    }
};

// Reads and writes at GBA bus addresses through the core's memory map; false (or ok
// cleared) where the address isn't mapped.
struct Bus {
    LibretroCore &core;
    bool read(uint32_t a, size_t len, uint32_t &v) const {
        size_t avail = 0;
        uint8_t *p = core.map_address(a, avail);
        if (!p || avail < len) return false;
        v = 0;
        for (size_t i = 0; i < len; ++i) v |= uint32_t(p[i]) << (8 * i);
        return true;
    }
    uint32_t r(uint32_t a, size_t len, bool &ok) const {
        uint32_t v = 0;
        if (!read(a, len, v)) ok = false;
        return v;
    }
    bool write(uint32_t a, size_t len, uint32_t v) const {
        size_t avail = 0;
        uint8_t *p = core.map_address(a, avail);
        if (!p || avail < len) return false;
        for (size_t i = 0; i < len; ++i) p[i] = uint8_t(v >> (8 * i));
        return true;
    }
    bool write_bytes(uint32_t a, const std::vector<uint8_t> &b) const {
        size_t avail = 0;
        uint8_t *p = core.map_address(a, avail);
        if (!p || avail < b.size()) return false;
        std::copy(b.begin(), b.end(), p);
        return true;
    }
};

// ---------------------------------------------------------------- Zero Mission (mzm client.py)

// Zero Mission: RAM addresses from the patcher's symbol file. Checks are one bit per
// location in each area's bitfield, in locations.py's table order. Items go through the
// basepatch's incoming-item slot, one per call, with a message box; tanks are owed by
// count against current capacity, so they never double.
class ZeroMission : public Client {
public:
    bool init(const Paths &paths, std::string &error) {
        data_dir_ = paths.deps + "/mzm-apworld/patcher/data";
        if (!mzm::ram_symbols(data_dir_, sym_, error)) return false;
        for (const char *n : {"gMainGameMode", "gSubGameMode1", "gDifficulty", "gEquipment", "gRandoEquipment",
                              "gRandoLocationBitfields", "gIncomingItem", "gIncomingMessage", "gDynamicMessageBuffer"})
            if (!sym_.count(n)) {
                error = std::string("Zero Mission symbol missing: ") + n;
                return false;
            }
        // locations.py: the client walks each area's table in order, one bit per entry
        const std::string text = slurp(paths.deps + "/mzm-apworld/locations.py");
        static const char *tables[] = {"brinstar", "kraid", "norfair", "ridley", "tourian", "crateria", "chozodia"};
        const std::regex entry(R"re(^\s*"([^"]+)":\s*LocationData\()re");
        for (int a = 0; a < 7; ++a) {
            const std::string head = std::string(tables[a]) + "_location_table = {";
            size_t p = text.find(head);
            if (p == std::string::npos) {
                error = "Zero Mission locations.py: no " + head;
                return false;
            }
            const size_t end = text.find("\n}", p);
            std::istringstream in(text.substr(p, end - p));
            for (std::string line; std::getline(in, line);) {
                std::smatch m;
                if (std::regex_search(line, m, entry)) bits_[a].push_back(m[1]);
            }
        }
        return true;
    }

    void read_checks(LibretroCore &core, std::vector<std::string> &out) override {
        Bus bus{core};
        bool ok = true;
        const uint32_t mode = bus.r(sym_["gMainGameMode"], 2, ok);
        if (!ok || mode != kInGame) return;   // the client reads locations only in game
        std::set<std::string> now;
        for (int a = 0; a < 7; ++a) {
            uint32_t flags = bus.r(sym_["gRandoLocationBitfields"] + 4u * uint32_t(a), 4, ok);
            if (!ok) return;
            for (const std::string &name : bits_[a]) {
                if (flags & 1) {
                    out.push_back(name);
                    now.insert(name);
                }
                flags >>= 1;
            }
        }
        local_checked_ = std::move(now);
    }

    void grant(LibretroCore &core, const std::vector<Owed> &all) override {
        // received_items: an item found in Zero Mission itself only counts while this save has
        // that location checked (reloading an older save must not hand it over)
        std::vector<Owed> owed;
        for (const Owed &o : all)
            if (o.found_in != "m1" || local_checked_.count(o.location)) owed.push_back(o);
        Bus bus{core};
        bool ok = true;
        const uint32_t mode = bus.r(sym_["gMainGameMode"], 2, ok), sub = bus.r(sym_["gSubGameMode1"], 2, ok);
        if (!ok || mode != kInGame || sub != kPlaying) return;
        if (bus.r(sym_["gIncomingMessage"], 4, ok) != 0 || !ok) return;
        const uint32_t difficulty = bus.r(sym_["gDifficulty"], 1, ok);
        const uint32_t eq = sym_["gEquipment"], req = sym_["gRandoEquipment"];
        const int energy = int(bus.r(eq + 0, 2, ok)), missiles = int(bus.r(eq + 2, 2, ok));
        const int supers = int(bus.r(eq + 4, 1, ok)), pbs = int(bus.r(eq + 5, 1, ok));
        const uint32_t beams = bus.r(eq + 12, 1, ok), majors = bus.r(eq + 14, 1, ok);
        const uint32_t customs = bus.r(req + 0, 1, ok), dna = bus.r(req + 1, 1, ok);
        if (!ok) return;
        static const int inc[3][4] = {{100, 5, 2, 2}, {100, 5, 2, 2}, {50, 2, 1, 1}};
        const int *step = inc[difficulty < 3 ? difficulty : 0];

        // tanks and Metroid DNA: owed count against what the equipment says
        struct Tank { const char *name; int current; const char *plural, *capacity; int amount; };
        const Tank tanks[] = {
            {"Energy Tank", (energy - 99) / step[0], "Energy Tanks received.", "Energy capacity increased by", step[0]},
            {"Missile Tank", missiles / step[1], "Missile Tanks received.", "Missile capacity increased by", step[1]},
            {"Super Missile Tank", supers / step[2], "Super Missile Tanks received.", "Super Missile capacity increased by", step[2]},
            {"Power Bomb Tank", pbs / step[3], "Power Bomb Tanks received.", "Power Bomb capacity increased by", step[3]},
            {"Metroid DNA", int(dna), "Metroid DNA received.", nullptr, 0},
        };
        for (const Tank &t : tanks) {
            int network = 0;
            const Owed *last = nullptr;
            for (const Owed &o : owed)
                if (o.item == t.name) {
                    ++network;
                    last = &o;
                }
            const int to_receive = network - t.current;
            if (to_receive <= 0) continue;
            mzm::ClientItem ci;
            if (!mzm::client_item(t.name, ci)) return;
            ci.bits = to_receive;
            const bool local = last->found_in == "m1";
            std::vector<uint8_t> msg;
            if (to_receive == 1) {
                if (!local) msg = received(std::string(t.name) == "Metroid DNA" ? "Metroid DNA " + std::to_string(network) : t.name, *last);
            } else if (t.capacity) {
                msg = message(t.plural, std::string(t.capacity) + " " + std::to_string(t.amount * to_receive) + ".");
            } else {
                msg = message(t.plural, std::to_string(to_receive) + " samples acquired.");
            }
            send(bus, ci, msg, to_receive == 1 && local);
            return;
        }

        // majors: the first one owed that the equipment lacks
        for (const Owed &o : owed) {
            mzm::ClientItem ci;
            if (!mzm::client_item(o.item, ci) || o.item == "Nothing") continue;
            uint32_t have;
            if (ci.type == kBeam) have = beams & uint32_t(ci.bits);
            else if (ci.type == kMajor) have = majors & uint32_t(ci.bits);
            else if (ci.type == kCustom) have = customs & uint32_t(ci.bits);
            else continue;
            if (have) continue;
            const bool local = o.found_in == "m1";
            send(bus, ci, local ? std::vector<uint8_t>() : received(o.item, o), local);
            return;
        }
    }

private:
    static constexpr uint32_t kInGame = 4, kPlaying = 2;
    static constexpr int kBeam = 5, kMajor = 6, kCustom = 7;   // patcher ItemType

    std::vector<uint8_t> message(const std::string &a, const std::string &b) {
        std::string err;
        auto m = mzm::item_message_bytes(data_dir_, a, b, err);
        if (m.empty()) std::fprintf(stderr, "delivery: %s\n", err.c_str());
        return m;
    }
    // make_received_message: "<item>" / "received from <player>" (QuadM: the game it was found in)
    std::vector<uint8_t> received(const std::string &item, const Owed &o) {
        return message(item, std::string("received from ") + source_name(o));
    }
    // send_message_and_item: gIncomingItem <BBH, then the message and gIncomingMessage <IHBB
    void send(const Bus &bus, const mzm::ClientItem &ci, const std::vector<uint8_t> &msg, bool single_line) {
        const uint32_t item = uint32_t(ci.type & 0xFF) | (uint32_t(!msg.empty()) << 8) | (uint32_t(ci.bits & 0xFFFF) << 16);
        if (!msg.empty()) {
            if (!bus.write_bytes(sym_["gDynamicMessageBuffer"], msg)) return;
            const uint32_t m = sym_["gIncomingMessage"];
            bus.write(m + 4, 2, uint32_t(ci.sound));
            bus.write(m + 6, 1, uint32_t(ci.acquisition));
            bus.write(m + 7, 1, single_line ? 1 : 0);
            bus.write(m, 4, sym_["gDynamicMessageBuffer"]);
        }
        bus.write(sym_["gIncomingItem"], 4, item);
    }

    std::string data_dir_;
    std::map<std::string, uint32_t> sym_;
    std::vector<std::string> bits_[7];
    std::set<std::string> local_checked_;
};

// ---------------------------------------------------------------- Super Metroid (sm Client.py)

// Super Metroid: the Archipelago basepatch's queues in save RAM, as SNI uses them.
// Location and item ids come from the m3 patch template.
class SuperMetroid : public Client {
public:
    bool init(const Paths &paths, std::string &error) {
        Json tmpl;
        if (!read_json_file(paths.patch + "/m3.json", tmpl, error)) return false;
        for (const auto &[name, l] : tmpl["locations"].members())
            if (l["id"].is_number()) names_[int(l["id"].as_int())] = name;
        for (const auto &[name, it] : tmpl["items"].members())
            if (it["id"].is_number()) ids_[name] = int(it["id"].as_int());
        return true;
    }

    // The basepatch's send queue: entries of 8 bytes at SRAM 0x2700, location row (id * 8) in
    // the word at +4; the hub moves the read count along as the client does.
    void read_checks(LibretroCore &core, std::vector<std::string> &out) override {
        Mem s;
        s.p = core.memory(RETRO_MEMORY_SAVE_RAM, s.n);
        if (!s.ok(0, kSendQueue + 8)) return;
        uint32_t r = s.get(kSendRead, 2);
        const uint32_t w = s.get(kSendWrite, 2);
        while (r < w && s.ok(kSendQueue + r * 8u, 8)) {
            const int loc = int(s.get(kSendQueue + r * 8u + 4, 2) >> 3);
            auto it = names_.find(loc);
            if (it != names_.end()) out.push_back(it->second);
            ++r;
        }
        s.put(kSendRead, 2, r);
    }

    // The receive queue: 4-byte entries at SRAM 0x2000 {player id, item id, location 0xFF}, write
    // count at 0x2602. Only items found in other games: Super Metroid grants its own pickups.
    void grant(LibretroCore &core, const std::vector<Owed> &owed) override {
        Mem s;
        s.p = core.memory(RETRO_MEMORY_SAVE_RAM, s.n);
        if (!s.ok(0, kRecvWrite + 2)) return;
        std::vector<int> list;
        for (const Owed &o : owed) {
            if (o.found_in == "m3") continue;
            auto it = ids_.find(o.item);
            if (it != ids_.end()) list.push_back(it->second);
        }
        uint32_t w = s.get(kRecvWrite, 2);
        while (w < list.size() && s.ok(kRecvQueue + w * 4u, 4) && kRecvQueue + w * 4u + 4 <= kRecvWrite) {
            s.put(kRecvQueue + w * 4u, 2, kQuadmPlayerId);
            s.put(kRecvQueue + w * 4u + 2, 1, uint32_t(list[w]));
            s.put(kRecvQueue + w * 4u + 3, 1, 0xFF);
            ++w;
        }
        s.put(kRecvWrite, 2, w);
    }

private:
    static constexpr uint32_t kRecvQueue = 0x2000, kRecvWrite = 0x2602, kSendRead = 0x2680, kSendWrite = 0x2682,
                              kSendQueue = 0x2700;
    static constexpr uint32_t kQuadmPlayerId = 2;   // sm_patch.cpp kQuadmPlayerIndex: "QUADM", id 2
    std::map<int, std::string> names_;
    std::map<std::string, int> ids_;
};

// MapRandomizer keeps vanilla pickup flags and equipment in WRAM. Its SRAM layout
// belongs to its own save system. The old AP send/receive queues do not exist here.
class MapRandoClient : public Client {
public:
    bool init(const Paths &paths, std::string &error) {
        Json data;
        if (!read_json_file(paths.patch + "/m3.json", data, error)) return false;
        for (const auto &[name, loc] : data["locations"].members())
            if (!loc["boss"].as_bool() && loc["id"].is_number()) ids_[name] = loc["id"].as_int();
        items_ = data["items"];
        return true;
    }
    void read_checks(LibretroCore &core, std::vector<std::string> &out) override {
        Mem ram = memory(core);
        if (!playing(ram)) return;
        for (const auto &[name, id] : ids_)
            if (checked(ram, id)) out.push_back(name);
    }
    void grant(LibretroCore &core, const std::vector<Owed> &owed) override {
        Mem ram = memory(core);
        if (!playing(ram)) return;
        std::map<std::string, unsigned> counts;
        for (const Owed &o : owed) {
            if (o.found_in == "m3") {
                // Death/loadback can undo a local pickup while its check stays in QuadM's ledger.
                auto loc = ids_.find(o.location);
                if (loc == ids_.end() || !checked(ram, loc->second)) continue;
            }
            ++counts[o.item];
            const Json &item = items_[o.item];
            equip(ram, 0x09A2, item["item_bits"].as_int(), false);
            equip(ram, 0x09A6, item["beam_bits"].as_int(), true);
        }
        // Remote grants bypass the pickup routines that install the two visor/tool HUD icons.
        // Check the live tilemap so an already-owned item can recover after a snapshot load.
        const unsigned equipped = ram.get(0x09A2, 2);
        if (equipped & 0x8000) install_hud_icon(ram, 0xC636, 0x3A, 5);  // X-Ray Scope
        if (equipped & 0x4000) install_hud_icon(ram, 0xC630, 0x38, 4);  // Grappling Beam
        const unsigned tanks = counts["Energy Tank"];
        const unsigned disabled = std::min(tanks, ram.get(0x09EC, 2));
        capacity(ram, 0x09C4, 0x09C2, 99 + (tanks - disabled) * 100);
        capacity(ram, 0x09C8, 0x09C6, counts["Missile"] * 5);
        capacity(ram, 0x09CC, 0x09CA, counts["Super Missile"] * 5);
        capacity(ram, 0x09D0, 0x09CE, counts["Power Bomb"] * 5);
        if (counts["Reserve Tank"] && ram.get(0x09D4, 2) == 0) ram.put(0x09C0, 2, 1);
        // A reserve pickup raises capacity without filling the reserve.
        if (counts["Reserve Tank"] * 100 > ram.get(0x09D4, 2))
            ram.put(0x09D4, 2, counts["Reserve Tank"] * 100);
    }
private:
    std::map<std::string, int> ids_;
    Json items_;
    static Mem memory(LibretroCore &core) {
        Mem ram;
        ram.p = core.memory(RETRO_MEMORY_SYSTEM_RAM, ram.n);
        return ram;
    }
    static bool playing(const Mem &ram) { return ram.ok(0, 0xD884) && ram.get(0x0998, 2) == 8; }
    static bool checked(const Mem &ram, int id) { return (ram.get(0xD870 + id / 8, 1) & (1u << (id % 8))) != 0; }
    static void install_hud_icon(Mem ram, unsigned top, unsigned tile, unsigned hud_index) {
        // As in SM's $80:9A4C, only fill an empty slot. Each row uses one tile and its
        // horizontal reflection. The game owns subsequent selection and palette changes.
        if ((ram.get(top, 2) & 0x03FF) != 0x0F) return;
        const unsigned attributes = ram.get(0x09D2, 2) == hud_index ? 0x3000 : 0x3400;
        ram.put(top,        2, attributes | tile);
        ram.put(top + 2,    2, attributes | 0x4000 | tile);
        ram.put(top + 0x40, 2, attributes | (tile + 1));
        ram.put(top + 0x42, 2, attributes | 0x4000 | (tile + 1));
    }
    static void capacity(Mem ram, int maximum, int current, unsigned target) {
        const unsigned before = ram.get(maximum, 2);
        if (target <= before) return;
        ram.put(maximum, 2, target);
        ram.put(current, 2, std::min(target, ram.get(current, 2) + target - before));
    }
    static void equip(Mem ram, int equipped, unsigned bits, bool beam) {
        const unsigned owned = ram.get(equipped + 2, 2);
        if (!(bits & ~owned)) return;
        unsigned active = ram.get(equipped, 2) | bits;
        if (beam && (active & 12) == 12) active &= ~(bits == 4 ? 8u : 4u);
        ram.put(equipped + 2, 2, owned | bits);
        ram.put(equipped, 2, active);
    }
};

// ---------------------------------------------------------------- Fusion (metroidfusion Client.py)

// Fusion: checks from the game's location bitfields (minor in EWRAM, major in IWRAM) in
// location_order; items written straight into the equipment and capacities.
class Fusion : public Client {
public:
    bool init(const Paths &paths, std::string &error) {
        Json tmpl;
        if (!read_json_file(paths.patch + "/m4.json", tmpl, error)) return false;
        const Json &inc = tmpl["patch"]["tank_increments"];
        missile_tank_ = int(inc["missile_tank"].as_int());
        pb_tank_ = int(inc["power_bomb_tank"].as_int());
        missile_data_ = int(inc["missile_data"].as_int());
        pb_data_ = int(inc["power_bomb_data"].as_int());
        const std::string dir = paths.deps + "/fusion-apworld/worlds/metroidfusion/data/";
        if (!order(dir + "minor_locations.py", minor_, error) || !order(dir + "major_locations.py", major_, error))
            return false;
        return true;
    }

    mf::HintStation used_hint_station(LibretroCore &core) override {
        // Fusion Client.py check_hints and data/memory.py: map mode and navigation pose on Main Deck.
        Bus bus{core};
        bool ok = true;
        auto station = mf::HintStation::None;
        if (bus.r(kIwram + kGameMode, 1, ok) == 0x03 && bus.r(kIwram + 0x1245, 1, ok) == 0x36 &&
            bus.r(kIwram + 0x2C, 1, ok) == 0) {
            const auto room = bus.r(kIwram + 0x2D, 1, ok);
            if (room == 16) station = mf::HintStation::Nexus;
            if (room == 32) station = mf::HintStation::OperationsDeck;
        }
        // Leaving dialogue clears the latch. A held-open station fires once, and opening
        // it again repeats the hint. A failed read leaves the previous latch intact.
        if (!ok || station == active_station_) return mf::HintStation::None;
        active_station_ = station;
        return station;
    }

    void read_checks(LibretroCore &core, std::vector<std::string> &out) override {
        Bus bus{core};
        bool ok = true;
        if (bus.r(kIwram + kGameMode, 1, ok) != kInGame || !ok) return;
        for (size_t i = 0; i < minor_.size(); ++i)
            if (bus.r(kEwram + kMinorStart + uint32_t(i / 8), 1, ok) & (1u << (i % 8))) out.push_back(minor_[i]);
        for (size_t i = 0; i < major_.size(); ++i) {
            if (major_[i] == "ARC Data Room 2 -- Unused") continue;
            if (bus.r(kIwram + kMajorStart + uint32_t(i / 8), 1, ok) & (1u << (i % 8))) out.push_back(major_[i]);
        }
        if (!ok) out.clear();
    }

    // State-based, like the apworld client's sync_upgrades, with no received-items counter
    // (DECISIONS.md #30): the inventory, keycards, Infant Metroid count and capacities follow the
    // whole owed list every time, so applying it twice changes nothing. Upstream keeps a counter
    // in save RAM (0x0E01FFFE), but under mGBA a resumed snapshot runs on a masked copy of save
    // RAM that the game writes back when it saves, so the counter rolled back and items were
    // handed over again (found in play 2026-11-17). Where a capacity grows, the current amount
    // grows by the same (a full refill for energy), as upstream's one-at-a-time path does.
    void grant(LibretroCore &core, const std::vector<Owed> &owed) override {
        Bus bus{core};
        bool ok = true;
        // Fusion enters in-game mode before it restores equipped upgrades. A grant during
        // file initialization can survive as owned while the game clears its equipped bit.
        if (bus.r(kIwram + kGameMode, 1, ok) != kInGame ||
            bus.r(kIwram + kSubGameMode, 2, ok) != kPlaying || !ok) return;
        sync(bus, owed);
    }

private:
    struct Upgrade { uint32_t inv, inv_bit, tog, tog_bit; };
    static const std::map<std::string, Upgrade> &upgrades() {
        static const std::map<std::string, Upgrade> u = {
            {"Morph Ball", {0x3D, 6, 0x131C, 6}}, {"Hi-Jump", {0x3D, 0, 0x131C, 0}},
            {"Speed Booster", {0x3D, 1, 0x131C, 1}}, {"Varia Suit", {0x3D, 4, 0x131C, 4}},
            {"Space Jump", {0x3D, 2, 0x131C, 2}}, {"Gravity Suit", {0x3D, 5, 0x131C, 5}},
            {"Screw Attack", {0x3D, 3, 0x131C, 3}}, {"Charge Beam", {0x3B, 0, 0x131A, 0}},
            {"Wide Beam", {0x3B, 1, 0x131A, 1}}, {"Plasma Beam", {0x3B, 2, 0x131A, 2}},
            {"Wave Beam", {0x3B, 3, 0x131A, 3}}, {"Ice Beam", {0x3B, 4, 0x131A, 4}},
            {"Missile Data", {0x3C, 0, 0x131B, 0}}, {"Super Missile", {0x3C, 1, 0x131B, 1}},
            {"Ice Missile", {0x3C, 2, 0x131B, 2}}, {"Diffusion Missile", {0x3C, 3, 0x131B, 3}},
            {"Bomb Data", {0x3C, 4, 0x131B, 4}}, {"Power Bomb Data", {0x3C, 5, 0x131B, 5}}};
        return u;
    }
    static int keycard_bit(const std::string &n) {
        if (n == "Level 1 Keycard") return 1;
        if (n == "Level 2 Keycard") return 2;
        if (n == "Level 3 Keycard") return 3;
        if (n == "Level 4 Keycard") return 4;
        return -1;
    }

    void sync(const Bus &bus, const std::vector<Owed> &owed) {
        bool ok = true;
        const uint32_t I = kIwram;
        int missile_max = missile_data_, energy_max = 99, pb_max = pb_data_, metroids = 0;
        uint32_t keycards = 0x01;
        bool any_keycard = false;
        std::map<uint32_t, uint32_t> inv, tog;
        std::vector<std::string> given;   // upgrades and keycards newly set, for the log
        bool beam = false;
        for (const Owed &o : owed) {
            const std::string &n = o.item;
            if (n == "Infant Metroid") {
                ++metroids;
            } else if (auto u = upgrades().find(n); u != upgrades().end()) {
                const Upgrade &g = u->second;
                if (!inv.count(g.inv)) inv[g.inv] = bus.r(I + g.inv, 1, ok);
                // Equip a newly acquired upgrade once. Later syncs must respect a player
                // who switched an owned upgrade off in Fusion's pause menu.
                if (!(inv[g.inv] & (1u << g.inv_bit))) {
                    if (!tog.count(g.tog)) tog[g.tog] = bus.r(I + g.tog, 1, ok);
                    tog[g.tog] |= 1u << g.tog_bit;
                    inv[g.inv] |= 1u << g.inv_bit;
                    given.push_back(n);
                    if (n.find("Beam") != std::string::npos) beam = true;
                }
            } else if (n == "Missile Tank") {
                missile_max += missile_tank_;
            } else if (n == "Energy Tank") {
                energy_max += 100;
            } else if (n == "Power Bomb Tank") {
                pb_max += pb_tank_;
            } else if (int kb = keycard_bit(n); kb >= 0) {
                keycards |= 1u << kb;
                any_keycard = true;
            }
        }
        missile_max = std::min(missile_max, 999);
        energy_max = std::min(energy_max, 2099);
        pb_max = std::min(pb_max, 99);
        const uint32_t old_keys = bus.r(I + kKeycards, 1, ok), old_metroids = bus.r(I + kMetroids, 1, ok);
        const uint32_t m_max = bus.r(I + kMissileMax, 2, ok), m_cur = bus.r(I + kMissileCur, 2, ok);
        const uint32_t e_max = bus.r(I + kEnergyMax, 2, ok);
        const uint32_t p_max = bus.r(I + kPbMax, 1, ok), p_cur = bus.r(I + kPbCur, 1, ok);
        if (!ok) return;
        for (const auto &[a, v] : inv) bus.write(I + a, 1, v);
        for (const auto &[a, v] : tog) bus.write(I + a, 1, v);
        if (beam) bus.write(I + kGraphicsReload, 1, 1);
        if (any_keycard && keycards != old_keys) {
            bus.write(I + kKeycards, 1, keycards);
            bus.write(I + kKeycardFlash, 1, keycards);
            given.push_back("keycards");
        }
        if (uint32_t(metroids) != old_metroids) bus.write(I + kMetroids, 1, uint32_t(metroids));
        if (uint32_t(missile_max) != m_max) {
            if (uint32_t(missile_max) > m_max) bus.write(I + kMissileCur, 2, std::min<uint32_t>(m_cur + uint32_t(missile_max) - m_max, 999));
            bus.write(I + kMissileMax, 2, uint32_t(missile_max));
            given.push_back("missile capacity " + std::to_string(missile_max));
        }
        if (uint32_t(energy_max) != e_max) {
            if (uint32_t(energy_max) > e_max) bus.write(I + kEnergyCur, 2, uint32_t(energy_max));
            bus.write(I + kEnergyMax, 2, uint32_t(energy_max));
            given.push_back("energy capacity " + std::to_string(energy_max));
        }
        if (uint32_t(pb_max) != p_max) {
            if (uint32_t(pb_max) > p_max) bus.write(I + kPbCur, 1, std::min<uint32_t>(p_cur + uint32_t(pb_max) - p_max, 99));
            bus.write(I + kPbMax, 1, uint32_t(pb_max));
            given.push_back("power bomb capacity " + std::to_string(pb_max));
        }
        if (terminal::verbose && !given.empty()) {
            std::string line;
            for (const auto &g : given) line += (line.empty() ? "" : ", ") + g;
            std::fprintf(stderr, "Fusion: delivered %s\n", line.c_str());
        }
    }

    // location_order from the apworld's data file: the bit order of the game's flags.
    static bool order(const std::string &path, std::vector<std::string> &out, std::string &error) {
        const std::string text = slurp(path);
        const size_t a = text.find("location_order = [");
        if (a == std::string::npos) {
            error = "Fusion client data: no location_order in " + path;
            return false;
        }
        const size_t b = text.find(']', a);
        const std::string body = text.substr(a, b - a);
        const std::regex item(R"re((["'])((?:(?!\1).)*)\1)re");
        for (auto it = std::sregex_iterator(body.begin(), body.end(), item); it != std::sregex_iterator(); ++it)
            out.push_back((*it)[2]);
        return !out.empty();
    }

    static constexpr uint32_t kIwram = 0x03000000, kEwram = 0x02000000;
    static constexpr uint32_t kGameMode = 0x0BDE, kInGame = 0x01, kMajorStart = 0x06B4, kMinorStart = 0x037200;
    static constexpr uint32_t kSubGameMode = 0x0BE0, kPlaying = 2;
    static constexpr uint32_t kMetroids = 0x003E, kKeycards = 0x131D, kKeycardFlash = 0x1C, kGraphicsReload = 0x5671;
    static constexpr uint32_t kMissileCur = 0x1314, kMissileMax = 0x1316, kEnergyCur = 0x1310, kEnergyMax = 0x1312,
                              kPbCur = 0x1318, kPbMax = 0x1319;
    int missile_tank_ = 5, pb_tank_ = 2, missile_data_ = 10, pb_data_ = 10;
    mf::HintStation active_station_ = mf::HintStation::None;
    std::vector<std::string> minor_, major_;
};

}  // namespace

// (delivery.h) The client for an emulated game; AM2R has its own link (am2r.cpp).
std::unique_ptr<Client> make_client(const std::string &tag, const Paths &paths, std::string &error, bool maprando) {
    if (tag == "m1") {
        auto c = std::make_unique<ZeroMission>();
        if (!c->init(paths, error)) return nullptr;
        return c;
    }
    if (tag == "m3") {
        if (maprando) {
            auto c = std::make_unique<MapRandoClient>();
            if (!c->init(paths, error)) return nullptr;
            return c;
        }
        auto c = std::make_unique<SuperMetroid>();
        if (!c->init(paths, error)) return nullptr;
        return c;
    }
    if (tag == "m4") {
        auto c = std::make_unique<Fusion>();
        if (!c->init(paths, error)) return nullptr;
        return c;
    }
    error = "no delivery client for " + tag;
    return nullptr;
}

// (delivery.h) AM2R's in-game location number to location name.
std::map<int, std::string> am2r_location_names(const Json &logic) {
    std::map<int, std::string> out;
    for (const auto &[name, l] : logic["locations"].members())
        if (l["game_id"].is_number()) out[int(l["game_id"].as_int())] = name;
    return out;
}

// (delivery.h) AM2R's in-game ids of the items it's owed from other games.
std::vector<int> am2r_extra_items(const std::vector<Owed> &owed, const Json &logic) {
    std::vector<int> out;
    const Json &ids = logic["items"]["game_ids"];
    for (const Owed &o : owed)
        if (o.found_in != "m2" && ids[o.item].is_number()) out.push_back(int(ids[o.item].as_int()));
    return out;
}

}  // namespace quadm::delivery
