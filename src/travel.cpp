// SPDX-License-Identifier: GPL-3.0-or-later
#include "travel.h"

namespace quadm {

namespace {

uint32_t read_le(const uint8_t *ram, size_t size, uint32_t addr, unsigned width) {
    uint32_t v = 0;
    for (unsigned i = 0; i < width && addr + i < size; ++i) v |= uint32_t(ram[addr + i]) << (8 * i);
    return v;
}

// Reads `width` bytes at `addr` in the spec's address space; ok=false if unreadable.
uint32_t read_value(const LibretroCore &core, const HomeSpec &spec, uint32_t addr, unsigned width, bool &ok) {
    size_t avail = 0;
    if (spec.bus_addresses) {
        const uint8_t *p = core.map_address(addr, avail);
        ok = p && avail >= width;
        return ok ? read_le(p, avail, 0, width) : 0;
    }
    const uint8_t *ram = core.memory(RETRO_MEMORY_SYSTEM_RAM, avail);
    ok = ram && addr + width <= avail;
    return ok ? read_le(ram, avail, addr, width) : 0;
}

}  // namespace

// The same game-mode values used by the cartridge games' Archipelago clients.
bool is_finish_state(GameId id, uint32_t state) {
    switch (id) {
    case GameId::M1: return state == 7 || state == 8;       // Chozodia escape or credits
    case GameId::M3: return state == 0x26 || state == 0x27; // ending
    case GameId::M4: return state == 0x0B;                  // credits
    default: return false;
    }
}

HomeSpec home_spec(GameId id) {
    HomeSpec s;
    switch (id) {
    case GameId::M3:
        // Super Metroid work RAM ($7E:xxxx = offset xxxx), per P.JBoy's RAM map:
        //   $079F area index (0 = Crateria), $078B load station index, $0998 game state.
        // Home = the ship = Crateria load station 0. Verified in play 2026-11-15: ship save reads
        // area 0 / station 0, a Crateria station save reads area 0 / station 1, and both saves
        // happen in game state 0x0008 (main gameplay). Requiring that state keeps file-select
        // copy/erase (which also writes SRAM) from counting as a save at home.
        s.mapped = true;
        s.area_addr = 0x079F;
        s.station_addr = 0x078B;
        s.state_addr = 0x0998;
        s.width = 2;
        s.require_state = true;
        s.gameplay_state = 0x0008;
        s.home_area = 0;
        s.home_station = 0;
        s.source = "P.JBoy RAM map";
        // Checksums (0x0000-0x000F) and the three 0x65C-byte files from 0x0010 (slots.cpp). VARIA's
        // per-door statistics live further on in save RAM and are left out.
        s.save_begin = 0;
        s.save_end = 0x10 + 3 * 0x65C;
        break;
    case GameId::M1:
        // Zero Mission IWRAM symbols from the MZM AP patcher's extracted_symbols.json (built from the
        // metroidret/mzm decomp): gCurrentArea 0x03000054 (u8), gCurrentRoom 0x03000055 (u8),
        // gMainGameMode 0x03000C70 (u16). Home = the save station near the start in Brinstar
        // (DECISIONS.md #11). Verified in play 2026-11-15: saving there reads area 0, room 36,
        // game mode 4 (in game).
        s.mapped = true;
        s.bus_addresses = true;
        s.require_state = true;
        s.gameplay_state = 4;
        s.home_station = 36;
        s.new_game_writes_file = true;   // seen in play 2026-11-17: a travel prompt as a new game began
        s.location_label = "room";
        s.area_addr = 0x03000054;
        s.station_addr = 0x03000055;
        s.location_width = 1;
        s.state_addr = 0x03000C70;
        s.width = 2;
        s.home_area = 0;
        s.source = "MZM AP symbols";
        break;
    case GameId::M4:
        // Fusion IWRAM, from the Fusion apworld's data/memory.py: current area 0x0300002C (u8),
        // current room 0x0300002D (u8), game mode 0x03000BDE (u8, 0x01 = in game).
        // Home = the ship, in the Docking Bay Hangar = area 0, room 0 (room 63 is a second
        // Docking Bay Hangar entry in the apworld's room list).
        s.mapped = true;
        s.bus_addresses = true;
        s.location_label = "room";
        s.area_addr = 0x0300002C;
        s.station_addr = 0x0300002D;
        s.state_addr = 0x03000BDE;
        s.width = 1;
        s.require_state = true;
        s.gameplay_state = 0x01;
        s.home_area = 0;
        s.home_station = 0;
        s.home_station_alt = 63;
        s.source = "Fusion apworld memory.py";

        break;
    default:
        break;
    }
    return s;
}

uint64_t TravelWatch::hash_save_ram(const LibretroCore &core) const {
    return save_ram_hash_range(core, save_begin_, save_end_);
}

size_t save_ram_size(const LibretroCore &core) {
    size_t size = 0;
    return core.memory(RETRO_MEMORY_SAVE_RAM, size) ? size : 0;
}

uint64_t save_ram_hash(const LibretroCore &core, size_t limit) { return save_ram_hash_range(core, 0, limit); }

uint64_t save_ram_hash_range(const LibretroCore &core, size_t begin, size_t end) {
    size_t size = 0;
    const uint8_t *sram = core.memory(RETRO_MEMORY_SAVE_RAM, size);
    if (!sram || size == 0) return 0;
    if (end < size) size = end;
    uint64_t h = 1469598103934665603ull;   // FNV-1a
    for (size_t i = begin; i < size; ++i) {
        h ^= sram[i];
        h *= 1099511628211ull;
    }
    return h;
}

void TravelWatch::reset(const LibretroCore &core, const HomeSpec &spec) {
    save_begin_ = spec.save_begin;
    save_end_ = spec.save_end;
    r_ = Readings{};
    baseline_ = hash_save_ram(core);
    last_hash_ = baseline_;
    stable_frames_ = 0;
    armed_frames_ = 0;
    idle_frames_ = 0;
    armed_ = false;
    pending_ = pending_counts_ = false;
    have_baseline_ = true;
    r_.save_hash = baseline_;
}

bool TravelWatch::poll(const LibretroCore &core, const HomeSpec &spec) {
    r_.ram_ok = false;
    if (spec.mapped) {
        const unsigned lw = spec.location_width ? spec.location_width : spec.width;
        bool a = false, b = false, c = false;
        r_.area = read_value(core, spec, spec.area_addr, lw, a);
        r_.station = read_value(core, spec, spec.station_addr, lw, b);
        r_.state = read_value(core, spec, spec.state_addr, spec.width, c);
        r_.ram_ok = a && b && c;
    }

    // Armed = the game has been in gameplay long enough that a save RAM change is a real save,
    // not the game loading a file. Games without a known state use time since load instead.
    const bool in_gameplay = !spec.require_state || !spec.mapped || !r_.ram_ok ||
                             r_.state == spec.gameplay_state;
    if (in_gameplay) {
        idle_frames_ = 0;
        if (++armed_frames_ >= kArmFrames) armed_ = true;
    } else {
        armed_frames_ = 0;
        if (++idle_frames_ >= kDisarmFrames) armed_ = false;
    }
    const bool armed = armed_;

    // A game may write its save over several frames: wait until save RAM has been stable for
    // kSettleFrames after a change, then treat it as one save.
    const uint64_t h = hash_save_ram(core);
    r_.save_hash = h;
    if (!have_baseline_) return false;
    if (h != last_hash_) {
        if (!pending_) pending_counts_ = armed;
        pending_ = true;
        last_hash_ = h;
        stable_frames_ = 0;
        return false;
    }
    if (h == baseline_ || ++stable_frames_ < kSettleFrames) return false;
    baseline_ = h;
    pending_ = false;
    if (!pending_counts_) {
        r_.last_event = "save RAM change while loading ignored";
        return false;
    }
    ++r_.saves_seen;

    if (!spec.mapped || !r_.ram_ok) {
        r_.last_event = "save seen (home detection not mapped for this game)";
        return false;
    }
    if (spec.require_state && r_.state != spec.gameplay_state) {
        r_.last_event = "save outside gameplay ignored (state " + std::to_string(r_.state) + ")";
        return false;
    }
    const std::string where = "(area " + std::to_string(r_.area) + ", " + spec.location_label + " " +
                              std::to_string(r_.station) + ", state " + std::to_string(r_.state) + ")";
    if (!spec.home_known) {
        r_.last_event = "save seen " + where + " - home not set yet";
        return false;
    }
    const bool home = r_.area == spec.home_area &&
                      (r_.station == spec.home_station || r_.station == spec.home_station_alt);
    r_.last_event = std::string(home ? "save at HOME " : "save away from home ") + where;
    return home;
}

}  // namespace quadm
