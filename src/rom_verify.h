// SPDX-License-Identifier: GPL-3.0-or-later
// Identifies the user's game files by SHA-1. QuadM ships no game data.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace quadm {

std::string sha1_hex(const uint8_t *data, size_t size);

enum class GameId { M1, M2, M3, M4, Unknown };

const char *game_name(GameId id);
GameId game_from_tag(const std::string &tag);   // "m1".."m4"

struct RomCheck {
    bool ok = false;
    bool stripped_header = false;   // SNES 512-byte copier header removed
    std::string sha1;
    std::string message;
};

// Verifies a ROM image against the expected hash for `game`.
// Removes a 512-byte copier header from SNES images before hashing.
RomCheck verify_rom(GameId game, std::vector<uint8_t> &rom);

}  // namespace quadm
