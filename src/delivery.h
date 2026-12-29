// SPDX-License-Identifier: GPL-3.0-or-later
// Multi-world pool delivery (DECISIONS.md #30): an item found in one game reaches its own game.
// The hub plays the part of each apworld's client, offline: it reads the checks a running game
// makes, keeps them per slot (the ledger), and grants each game the items owed to it the way
// that game's AP client does (Zero Mission: gIncomingItem; Super Metroid: the basepatch's receive
// queue; Fusion: inventory writes and the received-items counter; AM2R: the link's items list).
#pragma once

#include "json.h"
#include "libretro_host.h"
#include "mf_patch.h"

#include <array>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace quadm::delivery {

// One item received over Archipelago (DECISIONS.md #62), in the order it came: a check made in
// one of this slot's games ({tag, location}, which the seed's placements name), or an item the
// server sent from elsewhere ({"ap", "", its Archipelago name, the sender's name}).
struct Received {
    std::string game, location;
    std::string item, player;
};

// Every location checked in a slot, in the order the hub saw them: {game tag, location name}.
// Append-only, so lists built from it keep their order (Super Metroid and Fusion count what they
// were given). An Archipelago slot's ledger also keeps what it received (#62): its games are owed
// those, in their order, instead of what the checks alone hold.
class Ledger {
public:
    bool load(const std::string &path);   // a missing file is an empty ledger
    bool save(const std::string &path, std::string &error) const;
    bool add(const std::string &tag, const std::string &location);   // true if it is new
    bool has(const std::string &tag, const std::string &location) const;
    const std::vector<std::pair<std::string, std::string>> &checks() const { return checks_; }
    // Games whose goal was reached (DECISIONS.md #38), in the order they were finished.
    bool finish(const std::string &tag);   // true if it is new
    bool finished(const std::string &tag) const;
    bool all_finished(const std::array<bool, 4> &played) const;
    uint64_t play_ms() const { return play_ms_; }
    void add_play_ms(uint64_t elapsed) { play_ms_ += elapsed; }
    bool partial_time() const { return partial_time_; }
    void mark_partial_time() { partial_time_ = true; }
    const std::vector<std::string> &finished_games() const { return finished_; }

    // Archipelago (#62). On, each new check is also received, at once: what it holds for this
    // slot's own games doesn't wait for the server.
    void set_archipelago(bool on) { archipelago_ = on; }
    bool archipelago() const { return archipelago_; }
    // The server's next item (its index is server_items()): `game` and `location` when it comes
    // from one of this slot's own checks, which a check made here already received; else it is
    // received as the server names it.
    void receive(const std::string &item, const std::string &player, const std::string &game,
                 const std::string &location);
    int server_items() const { return server_items_; }
    const std::vector<Received> &received() const { return received_; }

private:
    bool add_check(const std::string &tag, const std::string &location);
    bool archipelago_ = false;
    uint64_t play_ms_ = 0;
    bool partial_time_ = false;  // the slot already had progress when timing was introduced
    int server_items_ = 0;   // how many of the server's items (its ReceivedItems order) were taken
    std::vector<Received> received_;
    std::vector<std::string> finished_;
    std::vector<std::pair<std::string, std::string>> checks_;
    std::set<std::pair<std::string, std::string>> seen_;
};

struct Owed {
    std::string item;       // the item's name in its own game
    std::string found_in;   // tag of the game whose location held it; "ap": sent by the server
    std::string location;   // that location's name
    std::string player;     // "ap": who sent it
};

// Where an item came from, for "received from ...": the player over Archipelago, else the game.
std::string source_name(const Owed &o);

// Player-facing label in the terminal when a QuadM item is found.
std::string found_item_label(const Json &placement);

// An Archipelago item name ("Charge Beam (M1)", "Varia Suit (Shared)") as game `tag`'s own item,
// or "" when it isn't one of tag's (another game's, Nothing).
std::string own_item(const Json &seed, const std::string &ap_name, const std::string &tag);

// Game `tag`'s items at every checked location (its own locations included), in ledger order. In
// shared majors a shared major found anywhere is owed to every game in its group (DECISIONS.md #41).
std::vector<Owed> owed(const Json &seed, const Ledger &ledger, const std::string &tag);

// Display names of the games, for "received from ...".
const char *game_title(const std::string &tag);

// One cartridge game's client. Calls happen between frames.
class Client {
public:
    virtual ~Client() = default;
    // Locations (names in the game's logic) the running game has checked; may repeat old ones.
    virtual void read_checks(LibretroCore &core, std::vector<std::string> &out) = 0;
    // Grants what `owed` holds and the game doesn't have yet (at most one step per call where the
    // AP client does one at a time).
    virtual void grant(LibretroCore &core, const std::vector<Owed> &owed) = 0;
    // Fires once each time a Fusion hint station's navigation dialogue opens.
    virtual mf::HintStation used_hint_station(LibretroCore &) { return mf::HintStation::None; }
};

// Paths the clients read: QuadM's patch templates and the pinned apworlds (deps/src).
struct Paths {
    std::string patch = "data/patch";
    std::string deps = "deps/src";
};

// A multi-world seed's rule for finished games: true (the default, also for seeds from before the
// setting) releases a finished game's unchecked locations to the other games.
bool release_on_goal(const Json &seed);

// Marks `tag` finished in the ledger; with release on, its unchecked item locations become
// checks, so the other games are owed what they hold. Returns how many were released.
int finish_game(const Json &seed, Ledger &ledger, const std::string &tag);

// The client for m1, m3 or m4; null with `error` set if its data can't be read.
std::unique_ptr<Client> make_client(const std::string &tag, const Paths &paths, std::string &error, bool maprando = false);

// AM2R (through the link): its checked location numbers -> location names, and the item numbers
// of AM2R items found in the other games.
std::map<int, std::string> am2r_location_names(const Json &m2_logic);
std::vector<int> am2r_extra_items(const std::vector<Owed> &owed, const Json &m2_logic);

}  // namespace quadm::delivery
