// SPDX-License-Identifier: GPL-3.0-or-later
// Realistic-mode travel trigger (DECISIONS.md #11): notice when the player has just saved at their
// game's home station, so the hub can offer to travel.
//
// Detection is game-agnostic: a save is a change in the core's save RAM. Each game only supplies
// where in work RAM it keeps the current area and save-station index, and which pair is home.
#pragma once

#include "libretro_host.h"
#include "rom_verify.h"

#include <cstdint>
#include <string>

namespace quadm {

struct HomeSpec {
    bool mapped = false;          // false: this game's addresses are not known yet
    bool home_known = true;       // false: addresses known, home location still to be read in play
    bool bus_addresses = false;   // true: console bus addresses via memory maps (GBA);
                                  // false: offsets into RETRO_MEMORY_SYSTEM_RAM (SNES)
    const char *location_label = "station";   // what the second value is: save station or room
    uint32_t area_addr = 0;
    uint32_t station_addr = 0;
    unsigned location_width = 0;  // bytes for area/station if different from `width` (0 = same)
    uint32_t state_addr = 0;      // game state
    bool require_state = false;   // only count saves made while state == gameplay_state
    uint32_t gameplay_state = 0;
    unsigned width = 2;           // bytes per value (little-endian)
    uint32_t home_area = 0;
    uint32_t home_station = 0;
    uint32_t home_station_alt = 0xFFFFFFFF;   // optional second matching value
    const char *source = "";      // where the addresses come from
    // The part of save RAM that changes only when the game saves (default: all of it). Super
    // Metroid randomizers (VARIA) keep counters in save RAM that change at every door, so a save
    // there is a change in the three files and their checksums only.
    size_t save_begin = 0;
    size_t save_end = SIZE_MAX;
    // The game writes a save file as a new game starts (Zero Mission), so the write that creates a
    // file isn't the player saving. Not Super Metroid: its first station save creates the file.
    bool new_game_writes_file = false;
};

HomeSpec home_spec(GameId id);
bool is_finish_state(GameId id, uint32_t state);

// FNV-1a of the core's save RAM, or of its first `limit` bytes (0 if it exposes none).
uint64_t save_ram_hash(const LibretroCore &core, size_t limit = SIZE_MAX);
// FNV-1a of save RAM bytes [begin, end) (clipped to its size).
uint64_t save_ram_hash_range(const LibretroCore &core, size_t begin, size_t end);

// Size of the core's save RAM. mGBA reports 128 KB until the game first touches its save memory
// (type still being detected), then the real size, so compare snapshots over the recorded size.
size_t save_ram_size(const LibretroCore &core);

class TravelWatch {
public:
    // Call after a game loads: takes the save-RAM baseline so loading itself is not a "save".
    // Watches the part of save RAM `spec` names (save_begin..save_end).
    void reset(const LibretroCore &core, const HomeSpec &spec);

    // Call once per emulated frame. Returns true once when a save at home has completed
    // (save RAM changed, then stayed unchanged for kSettleFrames frames).
    bool poll(const LibretroCore &core, const HomeSpec &spec);

    // Latest readings, for the debug overlay.
    struct Readings {
        bool ram_ok = false;
        uint32_t area = 0, station = 0, state = 0;
        uint64_t save_hash = 0;
        unsigned saves_seen = 0;
        std::string last_event;
    };
    const Readings &readings() const { return r_; }

private:
    uint64_t hash_save_ram(const LibretroCore &core) const;
    size_t save_begin_ = 0, save_end_ = SIZE_MAX;

    static constexpr unsigned kSettleFrames = 30;
    // A save RAM change only counts once the game is "armed": in gameplay for kArmFrames in a row
    // since loading. Loading a file writes save RAM too (e.g. Fusion) right as gameplay starts;
    // that is absorbed. Once armed it stays armed through short non-gameplay stretches (pause
    // menus, message boxes, the SM ship's save sequence) and only disarms after kDisarmFrames
    // outside gameplay (title, file select, game over), so the next file load is absorbed again.
    static constexpr unsigned kArmFrames = 180;
    static constexpr unsigned kDisarmFrames = 300;
    unsigned idle_frames_ = 0;     // consecutive frames outside gameplay
    bool armed_ = false;
    uint64_t baseline_ = 0, last_hash_ = 0;
    unsigned stable_frames_ = 0;
    unsigned armed_frames_ = 0;    // consecutive frames in gameplay (or since load, if no state)
    bool pending_ = false;         // a change is settling
    bool pending_counts_ = false;  // ...and it began while armed
    bool have_baseline_ = false;
    Readings r_;
};

}  // namespace quadm
