// SPDX-License-Identifier: GPL-3.0-or-later
// ROM checks (rom_verify.h): the user's ROMs must match the US releases' SHA-1, the
// version every patch and logic file is built for.
#include "rom_verify.h"

#include <cstdio>
#include <cstring>

namespace quadm {

namespace {

uint32_t rol(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

struct Expected {
    GameId id;
    const char *sha1;
};

// US versions only (see docs/SOURCES.md). M2 (AM2R) is a zip, verified separately.
constexpr Expected kExpected[] = {
    {GameId::M1, "5de8536afe1f0078ee6fe1089f890e8c7aa0a6e8"},   // Zero Mission (US)
    {GameId::M3, "da957f0d63d14cb441d215462904c4fa8519c613"},   // Super Metroid (US, unheadered)
    {GameId::M4, "ca33f4348c2c05dd330d37b97e2c5a69531dfe87"},   // Fusion (US)
};

}  // namespace

// SHA-1 (FIPS 180-4) of a whole buffer, as lowercase hex.
std::string sha1_hex(const uint8_t *data, size_t size) {
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};

    const uint64_t bit_len = static_cast<uint64_t>(size) * 8;
    size_t padded = ((size + 8) / 64 + 1) * 64;
    std::vector<uint8_t> msg(padded, 0);
    if (size) std::memcpy(msg.data(), data, size);
    msg[size] = 0x80;
    for (int i = 0; i < 8; ++i) msg[padded - 1 - i] = static_cast<uint8_t>(bit_len >> (8 * i));

    uint32_t w[80];
    for (size_t chunk = 0; chunk < padded; chunk += 64) {
        for (int i = 0; i < 16; ++i) {
            const uint8_t *p = &msg[chunk + 4 * i];
            w[i] = (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3];
        }
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20)      { f = (b & c) | (~b & d);           k = 0x5A827999; }
            else if (i < 40) { f = b ^ c ^ d;                    k = 0x6ED9EBA1; }
            else if (i < 60) { f = (b & c) | (b & d) | (c & d);  k = 0x8F1BBCDC; }
            else             { f = b ^ c ^ d;                    k = 0xCA62C1D6; }
            uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    }

    char out[41];
    for (int i = 0; i < 5; ++i) std::snprintf(out + 8 * i, 9, "%08x", h[i]);
    return std::string(out, 40);
}

const char *game_name(GameId id) {
    switch (id) {
    case GameId::M1: return "Metroid: Zero Mission";
    case GameId::M2: return "AM2R";
    case GameId::M3: return "Super Metroid";
    case GameId::M4: return "Metroid Fusion";
    default:         return "unknown";
    }
}

GameId game_from_tag(const std::string &tag) {
    if (tag == "m1") return GameId::M1;
    if (tag == "m2") return GameId::M2;
    if (tag == "m3") return GameId::M3;
    if (tag == "m4") return GameId::M4;
    return GameId::Unknown;
}

// (rom_verify.h) A Super Metroid ROM with a 512-byte copier header has it stripped first.
RomCheck verify_rom(GameId game, std::vector<uint8_t> &rom) {
    RomCheck r;
    const char *expected = nullptr;
    for (const auto &e : kExpected)
        if (e.id == game) expected = e.sha1;
    if (!expected) {
        r.message = std::string("no ROM hash known for ") + game_name(game);
        return r;
    }

    if (game == GameId::M3 && rom.size() % 1024 == 512) {
        rom.erase(rom.begin(), rom.begin() + 512);
        r.stripped_header = true;
    }

    r.sha1 = sha1_hex(rom.data(), rom.size());
    r.ok = (r.sha1 == expected);
    r.message = r.ok ? std::string("verified ") + game_name(game)
                     : std::string("SHA-1 mismatch for ") + game_name(game) + ": got " + r.sha1 +
                           ", expected " + expected + " (US version required)";
    return r;
}

}  // namespace quadm
