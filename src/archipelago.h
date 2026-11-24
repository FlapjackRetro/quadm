// SPDX-License-Identifier: GPL-3.0-or-later
// The Archipelago client. New Game: connect to a room and download the slot's QuadM seed, which
// the apworld puts in slot_data (apworld/quadm, DECISIONS.md #60, #61), so it needs only the
// server's address, the slot name and the room's password. Playing (#62): a Session stays
// connected while the slot is played, sends the checks the games make and takes the items the
// server sends.
#pragma once

#include "json.h"

#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace quadm::ap {

constexpr int kDefaultPort = 38281;   // Archipelago's default

// The URLs to try for what the player typed: "host", "host:port", "ws://..." or "wss://...".
// Without a scheme, secure first, then plain (as Archipelago's own clients do). Empty when it
// can't be a server address.
std::vector<std::string> server_urls(const std::string &address);

// The Connect command for a QuadM slot (asking for slot_data).
Json connect_command(const std::string &slot, const std::string &password, const std::string &uuid);

// What a ConnectionRefused's error codes mean for the player.
std::string refusal_text(const Json &errors, const std::string &slot);

struct Fetched {
    Json seed;               // the seed file (docs/LOGIC_FORMAT.md)
    std::string url;         // the URL that answered
    std::string seed_name;   // the room's seed (RoomInfo)
    int slot = 0, team = 0;
};

// Connect, log in as `slot` and take the seed from slot_data, then disconnect. Blocking (up to
// about 20 seconds when nothing answers): run it off the main thread.
bool fetch_seed(const std::string &address, const std::string &slot, const std::string &password, Fetched &out,
                std::string &error);

// An item the server sent (ReceivedItems), named with the room's data package.
struct NetItem {
    int index = 0;                     // its place in the server's list for this slot
    std::string item;                  // "Charge Beam (M1)", "Varia Suit (Shared)", "Nothing"
    std::string player;                // the sender's name in the room
    bool own = false;                  // found in this slot's own world
    std::string location;              // own: its name, "Zero Mission - Brinstar Morph Ball"
};

// The connection for the slot being played (#62), on its own thread. Checks are kept and sent
// again each time it connects (the server ignores repeats); after a drop it reconnects on its own.
// A refusal (wrong password, no such slot) or another room's seed stops it: `failed`.
class Session {
public:
    struct Options {
        std::string address, slot, password;
        std::string seed_name;   // the room the slot was made from; another room's is refused
    };
    struct Status {
        // Connecting: trying now. Connected: logged in. Waiting: not reachable or dropped, trying
        // again soon. Failed: refused or the wrong room; it won't try again (a new Session will).
        enum State { Connecting, Connected, Waiting, Failed } state = Connecting;
        std::string text;        // why it is waiting or failed
        bool ever_connected = false;
    };

    explicit Session(Options o);
    ~Session();   // disconnects at once (the thread finishes on its own)
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    Status status() const;
    // Locations checked, by their Archipelago names ("Zero Mission - Brinstar Morph Ball").
    void check(const std::vector<std::string> &locations);
    void goal();   // every game finished: tells the server (StatusUpdate, CLIENT_GOAL)
    void sync();   // asks for the whole item list again (an index was skipped)
    std::vector<NetItem> take_items();   // what arrived since the last call, in order

private:
    // Everything the connection's thread uses, shared with it: a Session that goes away leaves
    // the thread to finish on its own (a connect can take seconds to give up) instead of waiting.
    struct Shared {
        Options o;
        std::mutex m;
        Status status;
        std::vector<std::string> checks;   // every location this session knows of, in order
        size_t sent = 0;                   // how many of them went out on this connection
        bool goal = false, goal_sent = false, sync = false;
        std::vector<NetItem> items;
        std::atomic<bool> stop{false};
    };
    static void run(std::shared_ptr<Shared> s);
    static void converse(Shared &s, const std::string &url, std::string &error, bool &fatal, bool &up);
    std::shared_ptr<Shared> s_;
};

}  // namespace quadm::ap
