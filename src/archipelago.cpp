// SPDX-License-Identifier: GPL-3.0-or-later
// The Archipelago client (archipelago.h): Archipelago's network protocol
// (github.com/ArchipelagoMW/Archipelago, docs/network protocol.md) over wsclient.h.
#include "archipelago.h"

#include "wsclient.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <random>
#include <thread>
#include <utility>

namespace quadm::ap {

namespace {

// The Archipelago version QuadM's client speaks (the apworld's minimum, deps.lock's pin).
constexpr int kVersion[3] = {0, 6, 8};
constexpr int kTimeoutMs = 10000;

std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string random_uuid() {
    std::random_device rd;
    char buf[40];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
    return buf;
}

// The next packet's commands, waiting at most until `deadline`.
bool next_packet(ws::Client &c, std::chrono::steady_clock::time_point deadline, Json &packet, std::string &error) {
    const int left = int(std::chrono::duration_cast<std::chrono::milliseconds>(
                             deadline - std::chrono::steady_clock::now()).count());
    std::string text;
    if (left <= 0 || !c.receive(text, left, error)) {
        if (error.empty()) error = "the server didn't answer";
        return false;
    }
    try {
        packet = Json::parse(text);
    } catch (const std::exception &) {
        error = "the server sent something that isn't Archipelago's protocol";
        return false;
    }
    if (!packet.is_array()) {
        error = "the server sent something that isn't Archipelago's protocol";
        return false;
    }
    return true;
}

}  // namespace

// (archipelago.h)
std::vector<std::string> server_urls(const std::string &address) {
    std::string a = trim(address);
    if (a.empty()) return {};
    if (a.rfind("ws://", 0) == 0 || a.rfind("wss://", 0) == 0) {
        ws::Url u;
        if (!ws::parse_url(a, u)) return {};
        // a URL without a port means Archipelago's, not the web's
        const std::string after = a.substr(a.find("://") + 3);
        const bool has_port = after[0] == '[' ? after.find("]:") != std::string::npos
                                              : after.substr(0, after.find('/')).find(':') != std::string::npos;
        if (!has_port) {
            const size_t slash = after.find('/');
            a = a.substr(0, a.find("://") + 3) + after.substr(0, slash) + ":" + std::to_string(kDefaultPort) +
                (slash == std::string::npos ? "" : after.substr(slash));
        }
        return {a};
    }
    if (a.find("://") != std::string::npos) return {};
    // host[:port]; a bare IPv6 address needs brackets to take a port
    bool has_port = false;
    if (a[0] == '[') has_port = a.find("]:") != std::string::npos;
    else if (std::count(a.begin(), a.end(), ':') == 1) has_port = true;
    else if (std::count(a.begin(), a.end(), ':') > 1) a = "[" + a + "]";
    if (!has_port) a += ":" + std::to_string(kDefaultPort);
    std::vector<std::string> out;
    for (const char *scheme : {"wss://", "ws://"}) {
        ws::Url u;
        if (ws::parse_url(scheme + a, u)) out.push_back(scheme + a);
    }
    return out;
}

// (archipelago.h) items_handling 7: the server sends every item, the slot's own included (the hub
// grants items itself, as offline).
Json connect_command(const std::string &slot, const std::string &password, const std::string &uuid) {
    Json version = Json::object();
    version.set("major", kVersion[0]);
    version.set("minor", kVersion[1]);
    version.set("build", kVersion[2]);
    version.set("class", "Version");
    Json c = Json::object();
    c.set("cmd", "Connect");
    c.set("password", password);
    c.set("game", "QuadM");
    c.set("name", slot);
    c.set("uuid", uuid);
    c.set("version", version);
    c.set("items_handling", 7);
    c.set("tags", Json::array());
    c.set("slot_data", true);
    return c;
}

// (archipelago.h)
std::string refusal_text(const Json &errors, const std::string &slot) {
    for (const Json &e : errors.items()) {
        const std::string code = e.as_string();
        if (code == "InvalidSlot") return "this room has no slot named \"" + slot + "\" (names are case-sensitive)";
        if (code == "InvalidGame") return "slot \"" + slot + "\" isn't a QuadM slot";
        if (code == "InvalidPassword") return "wrong password for this room";
        if (code == "IncompatibleVersion") return "the server needs a newer Archipelago client than this QuadM";
        if (code == "InvalidItemsHandling") return "the server refused QuadM's item settings";
    }
    return "the server refused the connection";
}

// (archipelago.h)
bool fetch_seed(const std::string &address, const std::string &slot, const std::string &password, Fetched &out,
                std::string &error) {
    const auto urls = server_urls(address);
    if (urls.empty()) {
        error = "\"" + address + "\" isn't a server address (host:port)";
        return false;
    }
    if (trim(slot).empty()) {
        error = "no slot name";
        return false;
    }
    std::string first_error;
    for (const std::string &url : urls) {
        ws::Url u;
        ws::parse_url(url, u);
        ws::Client c;
        if (!c.open(u, kTimeoutMs, error)) {
            if (first_error.empty()) first_error = error;
            continue;   // no scheme given: a plain server after a secure attempt
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2 * kTimeoutMs);
        Json packet;
        bool sent = false;
        while (next_packet(c, deadline, packet, error)) {
            for (const Json &cmd : packet.items()) {
                const std::string name = cmd["cmd"].as_string();
                if (name == "RoomInfo" && !sent) {
                    out.seed_name = cmd["seed_name"].as_string();
                    Json p = Json::array();
                    p.push_back(connect_command(slot, password, random_uuid()));
                    if (!c.send_text(p.dump(), error)) return false;
                    sent = true;
                } else if (name == "ConnectionRefused") {
                    error = refusal_text(cmd["errors"], slot);
                    return false;
                } else if (name == "Connected") {
                    const Json &sd = cmd["slot_data"];
                    if (!sd["seed"].is_object()) {
                        error = "slot \"" + slot + "\" has no QuadM seed (made by an older quadm.apworld?)";
                        return false;
                    }
                    if (sd["seed_format"].as_int() != 1) {
                        error = "this QuadM can't read the slot's seed (format " + sd["seed_format"].dump() + ")";
                        return false;
                    }
                    out.seed = sd["seed"];
                    out.url = url;
                    out.slot = cmd["slot"].as_int();
                    out.team = cmd["team"].as_int();
                    c.close();
                    return true;
                }
            }
        }
        return false;   // connected, then the conversation failed: don't retry another scheme
    }
    error = first_error;
    return false;
}

// --- Session (#62) ------------------------------------------------------------------------------

Session::Session(Options o) : s_(std::make_shared<Shared>()) {
    s_->o = std::move(o);
    std::thread(run, s_).detach();
}

Session::~Session() { s_->stop = true; }

Session::Status Session::status() const {
    std::lock_guard<std::mutex> l(s_->m);
    return s_->status;
}

void Session::check(const std::vector<std::string> &locations) {
    std::lock_guard<std::mutex> l(s_->m);
    s_->checks.insert(s_->checks.end(), locations.begin(), locations.end());
}

void Session::goal() {
    std::lock_guard<std::mutex> l(s_->m);
    s_->goal = true;
}

void Session::sync() {
    std::lock_guard<std::mutex> l(s_->m);
    s_->sync = true;
}

std::vector<NetItem> Session::take_items() {
    std::lock_guard<std::mutex> l(s_->m);
    return std::exchange(s_->items, {});
}

// Connect, and reconnect after drops: 5 seconds after a connection that worked, then doubling
// to a minute while the server can't be reached. Each URL of the address in turn (wss, then ws).
void Session::run(std::shared_ptr<Shared> sp) {
    Shared &s = *sp;
    int wait_s = 5;
    while (!s.stop) {
        const auto urls = server_urls(s.o.address);
        std::string error = urls.empty() ? "\"" + s.o.address + "\" isn't a server address" : "";
        bool fatal = urls.empty(), was_up = false;
        for (const auto &url : urls) {
            {
                std::lock_guard<std::mutex> l(s.m);
                s.status.state = Status::Connecting;
            }
            std::string e;
            bool up = false;
            converse(s, url, e, fatal, up);
            if (error.empty() || up) error = e;   // the first URL's failure, unless another got further
            was_up = was_up || up;
            if (fatal || up || s.stop) break;      // connected (then dropped): don't try the next scheme
        }
        if (s.stop) break;
        if (was_up) wait_s = 5;
        {
            std::lock_guard<std::mutex> l(s.m);
            s.status.state = fatal ? Status::Failed : Status::Waiting;
            s.status.text = error;
        }
        if (fatal) break;
        for (int i = 0; i < wait_s * 10 && !s.stop; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!was_up) wait_s = std::min(wait_s * 2, 60);
    }
}

// One connection, until it drops or the session stops. `up`: it got as far as Connected.
void Session::converse(Shared &s, const std::string &url, std::string &error, bool &fatal, bool &up) {
    ws::Url u;
    ws::parse_url(url, u);
    ws::Client c;
    if (!c.open(u, kTimeoutMs, error)) return;
    std::map<int64_t, std::string> item_names, location_names;   // this room's data package
    std::map<int, std::string> players;                             // slot -> name, this team
    int me = 0;
    bool connect_sent = false;
    auto send = [&](const Json &cmd) {
        Json p = Json::array();
        p.push_back(cmd);
        return c.send_text(p.dump(), error);
    };
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2 * kTimeoutMs);
    while (!s.stop) {
        // what the hub queued: new checks, the goal, a resync
        if (up) {
            std::vector<std::string> fresh;
            bool goal = false, sync = false;
            {
                std::lock_guard<std::mutex> l(s.m);
                fresh.assign(s.checks.begin() + long(s.sent), s.checks.end());
                s.sent = s.checks.size();
                goal = s.goal && !s.goal_sent;
                s.goal_sent = s.goal_sent || goal;
                sync = std::exchange(s.sync, false);
            }
            if (!fresh.empty()) {
                std::map<std::string, int64_t> ids;
                for (const auto &[id, name] : location_names) ids[name] = id;
                Json locs = Json::array();
                for (const auto &n : fresh) {
                    auto it = ids.find(n);
                    if (it != ids.end()) locs.push_back(Json(it->second));
                    else std::fprintf(stderr, "archipelago: no location \"%s\" in the room\n", n.c_str());
                }
                Json cmd = Json::object();
                cmd.set("cmd", "LocationChecks");
                cmd.set("locations", locs);
                if (!send(cmd)) return;
            }
            if (goal) {
                Json cmd = Json::object();
                cmd.set("cmd", "StatusUpdate");
                cmd.set("status", 30);   // ClientStatus.CLIENT_GOAL
                if (!send(cmd)) return;
            }
            if (sync) {
                Json cmd = Json::object();
                cmd.set("cmd", "Sync");
                if (!send(cmd)) return;
            }
        }
        std::string text;
        error.clear();
        if (!c.receive(text, 200, error)) {
            if (!error.empty()) return;   // dropped
            if (!up && std::chrono::steady_clock::now() > deadline) {
                error = "the server didn't answer";
                return;
            }
            continue;
        }
        Json packet;
        try {
            packet = Json::parse(text);
        } catch (const std::exception &) {
            continue;
        }
        for (const Json &cmd : packet.items()) {
            const std::string name = cmd["cmd"].as_string();
            if (name == "RoomInfo" && !connect_sent) {
                if (!s.o.seed_name.empty() && cmd["seed_name"].as_string() != s.o.seed_name) {
                    error = "this room is playing another seed (" + cmd["seed_name"].as_string() +
                            "); the slot was made from " + s.o.seed_name;
                    fatal = true;
                    return;
                }
                Json games = Json::array();
                games.push_back("QuadM");
                Json dp = Json::object();
                dp.set("cmd", "GetDataPackage");
                dp.set("games", games);
                // one packet: the server answers in order, so the data package (which names
                // everything below) is always here before Connected and the items
                Json p = Json::array();
                p.push_back(dp);
                Json conn = connect_command(s.o.slot, s.o.password, random_uuid());
                conn.set("slot_data", false);   // the seed is already in the slot
                p.push_back(conn);
                if (!c.send_text(p.dump(), error)) return;
                connect_sent = true;
            } else if (name == "DataPackage") {
                const Json &g = cmd["data"]["games"]["QuadM"];
                for (const auto &[n, id] : g["item_name_to_id"].members()) item_names[id.as_int()] = n;
                for (const auto &[n, id] : g["location_name_to_id"].members()) location_names[id.as_int()] = n;
            } else if (name == "ConnectionRefused") {
                error = refusal_text(cmd["errors"], s.o.slot);
                fatal = true;
                return;
            } else if (name == "Connected") {
                me = int(cmd["slot"].as_int());
                const int team = int(cmd["team"].as_int());
                for (const Json &p : cmd["players"].items())
                    if (p["team"].as_int() == team) {
                        const std::string alias = p["alias"].as_string();
                        players[int(p["slot"].as_int())] = alias.empty() ? p["name"].as_string() : alias;
                    }
                up = true;
                std::lock_guard<std::mutex> l(s.m);
                s.status = Status();
                s.status.state = Status::Connected;
                s.status.ever_connected = true;
                s.sent = 0;   // everything again: this connection's server may not have them
                s.goal_sent = false;
            } else if (name == "ReceivedItems") {
                const int first = int(cmd["index"].as_int());
                std::vector<NetItem> got;
                int k = 0;
                for (const Json &it : cmd["items"].items()) {
                    NetItem n;
                    n.index = first + k++;
                    const auto in = item_names.find(it["item"].as_int());
                    n.item = in != item_names.end() ? in->second : "item " + std::to_string(it["item"].as_int());
                    const int from = int(it["player"].as_int());
                    const auto pn = players.find(from);
                    // player 0 is the server itself (!getitem, starting inventory)
                    n.player = pn != players.end() ? pn->second : from == 0 ? "the server" : "player " + std::to_string(from);
                    n.own = from == me;   // from this slot's own world: the location says which check
                    if (n.own) {
                        const auto ln = location_names.find(it["location"].as_int());
                        if (ln != location_names.end()) n.location = ln->second;
                    }
                    got.push_back(std::move(n));
                }
                std::lock_guard<std::mutex> l(s.m);
                s.items.insert(s.items.end(), got.begin(), got.end());
            }
            // everything else (PrintJSON, RoomUpdate, Bounced...) isn't used yet: the games show
            // what they are given, and the room's messages aren't shown in the hub (TODO.md)
        }
    }
    c.close();
}

}  // namespace quadm::ap
