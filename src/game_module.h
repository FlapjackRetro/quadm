// SPDX-License-Identifier: GPL-3.0-or-later
// The semantic interface the hub uses to talk to a game (ARCHITECTURE.md, "v1 rules").
// The hub never touches raw addresses: each module maps these calls onto its own
// backend (a libretro core's memory in v1, a native port's structs in v2, IPC for AM2R).
#pragma once

#include "rom_verify.h"

#include <cstdint>
#include <string>
#include <vector>

namespace quadm {

using ItemId = uint32_t;       // QuadM-wide item id (seed data), mapped per game
using LocationId = uint32_t;   // QuadM-wide location id
using StationId = uint32_t;    // per-game save station index; 0 = the ship

struct ReturnPoint {
    StationId station = 0;
};

class GameModule {
public:
    virtual ~GameModule() = default;

    virtual GameId id() const = 0;

    // Lifecycle. `save_blob` is opaque to the hub (rule 5).
    virtual bool load(const std::vector<uint8_t> &save_blob, const ReturnPoint &spawn,
                      std::string &error) = 0;
    virtual void run_frame() = 0;
    virtual std::vector<uint8_t> save() = 0;
    virtual void unload() = 0;

    // Travel (Realistic mode in v1: only the ship).
    virtual bool at_travel_point(StationId &station) const = 0;

    // Item and location hooks (used from the randomized modes on; unused in Vanilla).
    virtual void give_item(ItemId item) = 0;
    virtual std::vector<ItemId> inventory() const = 0;
    virtual std::vector<LocationId> take_checked_locations() = 0;
};

}  // namespace quadm
