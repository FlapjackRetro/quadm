// SPDX-License-Identifier: GPL-3.0-or-later
// Direct-to-gameplay loads: when the player saves in a cartridge game, the hub snapshots the whole
// machine (retro_serialize). Entering that game later restores the snapshot instead of booting to
// the title screen and file select. The snapshot is only used while it still matches: same core
// build, and the save file on disk is the one written at that save.
#pragma once

#include "libretro_host.h"

#include <cstdint>
#include <string>
#include <vector>

namespace quadm {

struct ResumeState {
    uint64_t save_ram_hash = 0;   // save RAM right after the in-game save...
    uint64_t save_ram_size = 0;   // ...over this many bytes
    std::string core_name, core_version;
    std::vector<uint8_t> state;
};

bool write_resume(const std::string &path, const ResumeState &r);
bool read_resume(const std::string &path, ResumeState &r);

// Snapshot the running game (call right after an in-game save has settled).
bool capture_resume(const LibretroCore &core, ResumeState &out, size_t save_limit = SIZE_MAX);

// Restores `r` if it belongs to this core build and this save RAM. `why` explains a refusal.
bool apply_resume(LibretroCore &core, const ResumeState &r, std::string &why);

}  // namespace quadm
