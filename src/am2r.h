// SPDX-License-Identifier: GPL-3.0-or-later
// AM2R (Multisquared) support: the game runs as its own process. The hub talks to it two ways:
//   - Link: the TCP client Multisquared expects on 127.0.0.1:64197 (JSON lines; the client
//     writes first, the game answers each line). Protocol from the AM2R apworld's Client.py.
//   - SaveWatch: reads the slot save files to see where the player saved (docs/AM2R_SAVE.md).
#pragma once

#include "json.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace quadm::am2r {

constexpr int kDefaultPort = 64197;
constexpr int kShipSavePoint = 0;
// patches/am2r/quadm.csx renames the game to this, so GameMaker keeps its files in
// %LOCALAPPDATA%/QuadM-AM2R (Linux: ~/.config/QuadM-AM2R) instead of sharing AM2R's own folder
// with other installs.
constexpr const char *kQuadmGameName = "QuadM-AM2R";

// --- install layout (scripts/install-am2r.sh) -------------------------------------------------
// Windows: <dir>/AM2R.exe, <dir>/data.win, music in <dir>.
// Linux (the AM2RLauncher's Linux layout): <dir>/runner (GameMaker's Linux runner),
// <dir>/assets/game.unx, music in <dir>/assets with lowercase names.
const char *executable_name();                                  // "AM2R.exe" / "runner"
std::string data_file(const std::string &executable);           // data.win / assets/game.unx
std::string music_file(const std::string &executable, const std::string &name);   // e.g. "musArea2A.ogg"

// --- save files ------------------------------------------------------------------------------

struct SaveInfo {
    bool ok = false;
    int save_point = -1;       // list 0 index 0; 0 = ship
    double play_frames = 0;    // list 0 index 2; probably play time in frames
    bool new_file = false;     // SaveWatch: this write created the file (a new game starting), not a save
    std::string error;
};

// The game's save obfuscation (its crypt() script); applying it twice restores the file.
// `game_id` is the GEN8 game ID of the data.win that wrote the save.
void crypt(std::vector<uint8_t> &file, uint32_t game_id);

// GEN8 game ID of a data.win (0 if unreadable).
uint32_t read_game_id(const std::string &data_win);

// Decodes the first data list of a save file image. The other lists are not needed yet.
SaveInfo parse_save(std::vector<uint8_t> file, uint32_t game_id);
SaveInfo read_save(const std::string &path, uint32_t game_id);

// Builds a save file image in the game's format from list 0's values, so the decoder can be
// tested without a real save.
std::vector<uint8_t> encode_save_for_test(const std::vector<double> &list0, uint32_t game_id);

// QuadM's AM2R folder, %LOCALAPPDATA%/QuadM-AM2R on Windows, $HOME/.config/QuadM-AM2R on Linux
// (where GameMaker's Linux runner keeps a game's files; empty if the variable is unset), shared by both
// variants without clashing: Community Updates (vanilla QuadM) keeps save1..3 and config.ini at
// its top level; Multisquared (randomized) keeps them in multiworld/ and multitroid/.
std::string game_data_dir();
std::string save_dir(const std::string &game_data_dir, bool multiworld);

// Boot file read once by QuadM's AM2R patch (patches/am2r/quadm.csx): display settings (applied
// through AM2R's own options code, which saves them to its config.ini), then at the title screen:
// connect to the hub (Multisquared) and load `slot` (1-3) directly if it has a save (0 = title).
// Widescreen lays the HUD out for 16:9 (on) or 4:3 (off); the window is (320 or 426) x 240 times
// `scale`. AM2R must size its own window: GameMaker only resizes its drawing surface when the
// game does it, so resizing the window from outside crops the picture. QuadM never writes AM2R's
// config.ini itself: a partial file stops AM2R writing its defaults (controller mappings included).
bool write_boot_file(const std::string &game_data_dir, int slot, bool widescreen, int scale,
                     std::string &error, bool dna_hints = false, const std::string &finish_file = {});
bool write_dna_hints(const std::string &dir, const std::map<std::string, std::vector<int>> &regions,
                     std::string &error);
void remove_boot_file(const std::string &game_data_dir);

// Slot (1-3) whose save file was written most recently; 0 if there are none.
int newest_save_slot(const std::string &dir);

// --- AM2R saves kept per QuadM slot (DECISIONS.md #25) ----------------------------------------
// AM2R keeps one file per save (`save1`..`save3` in its save folder; the rest of the folder is
// settings). QuadM keeps each QuadM slot's AM2R save as a file of its own (the slot's "store") and
// only lends it to AM2R while that slot plays: staged as `save1`, with `quadm_owner.txt` naming the
// absolute store path it came from. Every save AM2R makes is copied back to the store.

// Stages QuadM slot `slot`'s save, `stores[slot - 1]` (may not exist yet: a new game), into `dir`.
// `stores` are QuadM slots 1-3's stores for this AM2R variant. Whatever save files are in `dir`
// first: staged by this install (absolute owner matches one of its stores) -> the newest is copied back if
// it is newer, then removed; not QuadM's (no owner file: from before per-slot saves, when QuadM slot
// k was AM2R file k) -> each save<k> is adopted as slot k's store if that doesn't exist yet, and all
// are moved into `backup_dir`. Foreign and older relative owners are backed up without adoption.
// `resume` = 1 if a save was staged, else 0.
bool stage_slot_save(const std::string &dir, int slot, const std::array<std::string, 3> &stores,
                     const std::string &backup_dir, int &resume, std::string &error);

// Copies `dir`/save<file> to `store` (the slot's AM2R save).
bool capture_slot_save(const std::string &dir, int file, const std::string &store, std::string &error);

// The newest save file in `dir` copied to `store` if it is newer (AM2R closing, or a missed save).
bool capture_newest(const std::string &dir, const std::string &store, std::string &error);

// The store whose save is staged in `dir` ("" if none / not QuadM's).
std::string staged_store(const std::string &dir);

// Removes the staged files from `dir` if they belong to `store` (its slot is being erased).
void release_slot_save(const std::string &dir, const std::string &store);

// --- AM2R's controls, shared by both variants (DECISIONS.md #28) ------------------------------
// AM2R keeps its key and controller map in the [Control] section of its config.ini (Community
// Updates: <game data>/config.ini; Multisquared: <game data>/multitroid/config.ini). QuadM keeps a
// master copy (`master`: an ini with that section only). Values only ever replace keys the
// variant's file already has: QuadM never creates or trims config.ini (a partial file makes AM2R
// read its controller mappings back wrong).
std::string config_path(const std::string &game_data_dir, bool multiworld);

// After AM2R ran: if its controls differ from the master (or there is no master yet), the player
// changed them, and they become the master. Returns true if the master changed.
bool capture_controls(const std::string &config, const std::string &master);

// Before AM2R starts: a change the player made last time that wasn't captured (config newer than
// the master) is captured first; then the master's values are written into `config`. Returns true
// if `config` was changed.
bool apply_controls(const std::string &config, const std::string &master);

// [section] key -> value of an ini file, in file order (exposed for tests).
std::vector<std::pair<std::string, std::string>> read_ini_section(const std::string &path, const std::string &section);

// Watches save1..save3 in a folder. A file counts as saved once its size and modification time
// stop changing for `settle_ms`; then it is decoded once.
class SaveWatch {
public:
    // Snapshot the current files; earlier saves never fire.
    void reset(const std::string &dir, uint32_t game_id);
    // Returns true when a settled new save was decoded into `out`.
    bool poll(uint64_t now_ms, SaveInfo &out, int &slot);
    static constexpr uint64_t settle_ms = 500;

private:
    struct FileState {
        int64_t mtime = 0;
        int64_t size = -1;
        int64_t reported_mtime = 0;
        int64_t reported_size = -1;
        uint64_t changed_at = 0;
    };
    std::string dir_;
    uint32_t game_id_ = 0;
    FileState files_[3];
};

// --- TCP link --------------------------------------------------------------------------------

struct LinkStatus {
    bool connected = false;
    bool parked = false;          // the game is frozen (hub travel): connection kept, nothing sent
    bool seed_received = false;
    bool game_completed = false;
    int locations_checked = 0;
    std::vector<int> checked;     // the game's checked locations (its numbers), from the last reply
    int items_sent = 0;           // length of the last {"cmd":"items"} list
    std::string slot_name;
    std::string last_reply;
    std::string last_error;
};

// Throwaway placement for --am2r-multiworld on development paths (no randomized slot): each major
// location keeps its own major, other item locations get Missile Tanks, Metroid locations Metroids.
std::string test_placement_message(int metroids_required = 41);

// The {"cmd":"locations"} message for a seed file's AM2R placement (games.m2.placements), the way
// the apworld's Client.py builds it: each location's game number (m2.json locations.<L>.game_id)
// -> its item's game number (items.game_ids); `metroids` = the logic's MetroidsRequired; no traps,
// so `trapseed` is only the room list the game expects. Another QuadM game's item (multi-world
// pool) is shown as its AM2R look-alike (QuadM's table) or, with none, the AP item (100
// progression, 101 not), and its location gets an entry in `names` ("Charge Beam (M1)"), which
// the hub hands the game in quadm_names.ini (write_names_file); the link never grants it.
//
// With `sprites`, such an item with no AM2R item number to borrow gets a sprite by name instead:
// AM2R's own when it has one (Morph Ball), or the stand-in quadm-sprites imported (DECISIONS.md
// #31) when `standins` lists it.
bool placement_from_seed(const Json &seed, const Json &m2_logic, std::string &message, std::string &error,
                         std::map<int, std::string> *names = nullptr, std::map<int, std::string> *sprites = nullptr,
                         const std::set<std::string> *standins = nullptr);

// AM2R's item (logic name) that another game's item looks like, or nullptr.
const char *lookalike(const std::string &owner, const std::string &item);
// The data-file sprite name of game `owner`'s stand-in for `item` ("sQuadM_m3_Grappling_Beam").
std::string standin_sprite(const std::string &owner, const std::string &item);
// The stand-ins quadm-sprites imported into the AM2R install in `dir` (its .quadm-standins file).
std::set<std::string> installed_standins(const std::string &install_dir);

// quadm_names.ini in the game's data folder: [Names] <location number>=<pickup text> and
// [Sprites] <location number>=<sprite name>, read by QuadM's patch when an item is created
// (patches/am2r/quadm.csx, 4). Both empty removes it.
bool write_names_file(const std::string &game_data_dir, const std::map<int, std::string> &names, std::string &error,
                      const std::map<int, std::string> &sprites = {});

// Location -> item numbers (Multisquared's own numbering) of a {"cmd":"locations"} message.
std::map<int, int> parse_placement(const std::string &placement_message);

// The location numbers in a reply's "Items" list (the locations the game has checked), in order.
std::vector<int> parse_checked(const std::string &reply_line);

// Multisquared only grants what its client sends back: {"cmd":"items","items":[...]} is the full,
// append-only list of items received, and the game gives the ones past the count it has already
// given. ReceivedItems turns checked locations into that list: each newly checked location adds
// its item from the placement, once, in the order first seen. Locations without an item in the
// placement (another game's item, later) add nothing.
class ReceivedItems {
public:
    explicit ReceivedItems(std::map<int, int> placement = {}) : placement_(std::move(placement)) {}
    // Locations holding another game's item: checking them adds nothing here.
    void set_foreign(const std::map<int, std::string> &names) {
        for (const auto &n : names) placement_.erase(n.first);
    }
    // Returns true if the list grew.
    bool update(const std::vector<int> &checked);
    const std::vector<int> &items() const { return items_; }
    std::string message() const;   // {"cmd":"items","items":[...]}
    // ...with `extra` appended: AM2R's own items found in other QuadM games (multi-world pool).
    // Multisquared counts the whole list each time, so where they go in it doesn't matter.
    std::string message(const std::vector<int> &extra) const;

private:
    std::map<int, int> placement_;
    std::vector<bool> seen_;
    std::vector<int> items_;
};

// Runs the client loop on a background thread, reconnecting until stop().
class Link {
public:
    ~Link() { stop(); }
    // Sends `placement_message` until the game has it, then answers each reply with the items its
    // checked locations hold in that placement (ReceivedItems).
    // `foreign`: locations with another game's item (placement_from_seed's names).
    void start(std::string placement_message, int port = kDefaultPort, int interval_ms = 1000,
               std::map<int, std::string> foreign = {});
    void stop();
    // Parked: the game is frozen, so the client keeps the connection but sends nothing (a request
    // would only time out and drop it). Unpark when the game runs again.
    void park(bool parked);
    // AM2R's items found in the other games (item numbers), sent after its own from now on.
    void set_extra_items(std::vector<int> items);
    LinkStatus status() const;

private:
    void run();
    std::string placement_;
    std::map<int, std::string> foreign_;
    std::vector<int> extra_;   // guarded by mu_
    int port_ = kDefaultPort;
    int interval_ms_ = 1000;
    std::atomic<bool> stop_{false};
    std::atomic<bool> parked_{false};
    std::thread thread_;
    mutable std::mutex mu_;
    LinkStatus status_;
};

// Pulls fields out of one reply line (exposed for tests).
bool parse_reply(const std::string &line, LinkStatus &into);

}  // namespace quadm::am2r
