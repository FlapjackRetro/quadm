// SPDX-License-Identifier: GPL-3.0-or-later
// Stand-in sprite export (standins.h, DECISIONS.md #31): reads each item's pickup
// graphics and colours out of the user's own ROMs (patched with a throwaway seed, so the
// randomizers' item art is there too) into the sprite bank.
#include "standins.h"

#include "json.h"
#include "seed.h"

#include <cstdio>

namespace quadm::standins {

namespace {

// A SNES LoROM bus address to its ROM file offset.
uint32_t pc_lorom(uint32_t a) { return ((a & 0x7F0000) >> 1) | (a & 0x7FFF); }

// Little-endian reads that give 0 past the end of the ROM.
uint32_t rd32(const std::vector<uint8_t> &r, size_t a) {
    return a + 4 <= r.size() ? uint32_t(r[a]) | uint32_t(r[a + 1]) << 8 | uint32_t(r[a + 2]) << 16 | uint32_t(r[a + 3]) << 24 : 0;
}
uint16_t rd16(const std::vector<uint8_t> &r, size_t a) { return a + 2 <= r.size() ? uint16_t(r[a] | r[a + 1] << 8) : 0; }

// Super Metroid's LZ format (tileset palettes): command byte, 0xFF ends.
std::vector<uint8_t> sm_decompress(const std::vector<uint8_t> &rom, size_t p) {
    std::vector<uint8_t> out;
    while (p < rom.size()) {
        uint8_t b = rom[p++];
        if (b == 0xFF) break;
        int cmd, len;
        if ((b & 0xE0) == 0xE0) {
            cmd = (b >> 2) & 7;
            len = (((b & 3) << 8) | rom.at(p++)) + 1;
        } else {
            cmd = b >> 5;
            len = (b & 0x1F) + 1;
        }
        switch (cmd) {
        case 0: for (int i = 0; i < len; ++i) out.push_back(rom.at(p++)); break;
        case 1: { uint8_t v = rom.at(p++); out.insert(out.end(), size_t(len), v); break; }
        case 2: { uint8_t a = rom.at(p), c = rom.at(p + 1); p += 2; for (int i = 0; i < len; ++i) out.push_back(i % 2 ? c : a); break; }
        case 3: { uint8_t v = rom.at(p++); for (int i = 0; i < len; ++i) out.push_back(uint8_t(v + i)); break; }
        case 4: case 5: {
            size_t src = rom.at(p) | rom.at(p + 1) << 8;
            p += 2;
            for (int i = 0; i < len; ++i) out.push_back(uint8_t(out.at(src + size_t(i)) ^ (cmd == 5 ? 0xFF : 0)));
            break;
        }
        default: {
            size_t src = out.size() - rom.at(p++);
            for (int i = 0; i < len; ++i) out.push_back(uint8_t(out.at(src + size_t(i)) ^ (cmd == 7 ? 0xFF : 0)));
        }
        }
    }
    return out;
}

// Into the bank, with a log line.
bool put(const sprites::Bank &bank, const std::string &tag, const std::string &item, const sprites::Sprite &s,
         std::vector<std::string> *log, std::string &error) {
    if (!bank.put(tag, item, s, error)) return false;
    if (log) log->push_back(tag + ": " + item + " (" + std::to_string(s.frames) + " frames)");
    return true;
}

// A one-game single-world seed, only to patch the ROM the sprites are read from.
bool patched(const randomize::Dirs &dirs, const std::string &tag, const std::vector<uint8_t> &rom,
             std::vector<uint8_t> &out, std::string &error) {
    std::array<bool, 4> only{};
    only[size_t(game_index(tag))] = true;
    Json seed;
    return randomize::make_seed_file(dirs, 1, only, "sprites", seed, error) &&
           randomize::patch_game(dirs, tag, seed, rom, out, error);
}

// Zero Mission: the patcher's sRando<Item>Sprite records (graphics and palette pointers)
// in the patched ROM, four frames each.
bool export_m1(const randomize::Dirs &dirs, const std::vector<uint8_t> &rom, const sprites::Bank &bank,
               std::vector<std::string> *log, std::string &error) {
    std::vector<uint8_t> out;
    if (!patched(dirs, "m1", rom, out, error)) return false;
    Json syms;
    if (!read_json_file(dirs.deps + "/mzm-apworld/patcher/data/extracted_symbols.json", syms, error)) return false;
    auto sym = [&](const std::string &name) -> uint32_t {
        for (const auto &[sec, m] : syms.members())
            if (m[name].is_number()) return uint32_t(m[name].as_number());
        return 0;
    };
    // the item's sprite in the apworld's tables; the "unknown" ones are the ROM's own statue art
    static const std::pair<const char *, const char *> items[] = {
        {"Energy Tank", "EnergyTank"}, {"Missile Tank", "MissileTank"}, {"Super Missile Tank", "SuperMissileTank"},
        {"Power Bomb Tank", "PowerBombTank"}, {"Long Beam", "LongBeam"}, {"Charge Beam", "ChargeBeam"},
        {"Ice Beam", "IceBeam"}, {"Wave Beam", "WaveBeam"}, {"Plasma Beam", "UnknownPlasmaBeam"}, {"Bomb", "Bomb"},
        {"Varia Suit", "VariaSuit"}, {"Gravity Suit", "UnknownGravitySuit"}, {"Morph Ball", "MorphBall"},
        {"Speed Booster", "SpeedBooster"}, {"Hi-Jump", "HiJump"}, {"Screw Attack", "ScrewAttack"},
        {"Space Jump", "UnknownSpaceJump"}, {"Power Grip", "PowerGrip"}};
    for (const auto &[item, key] : items) {
        const uint32_t s = sym(std::string("sRando") + key + "Sprite");
        if (!s) {
            error = std::string("Zero Mission: no sprite symbol for ") + item;
            return false;
        }
        const uint32_t gfx = rd32(out, s & 0x1FFFFFF) & 0x1FFFFFF, pal = rd32(out, (s & 0x1FFFFFF) + 4) & 0x1FFFFFF;
        if (gfx + 512 > out.size() || pal + 32 > out.size()) {
            error = std::string("Zero Mission: bad sprite pointers for ") + item;
            return false;
        }
        uint16_t p[16];
        for (int i = 0; i < 16; ++i) p[i] = rd16(out, pal + 2u * uint32_t(i));
        if (!put(bank, "m1", item, sprites::decode_gba(&out[gfx], 4, p), log, error)) return false;
    }
    return true;
}

// Super Metroid: the PLM item graphics with the room palettes they appear in, and the
// tanks' and ammo's background blocks.
bool export_m3(const randomize::Dirs &dirs, std::vector<uint8_t> rom, const sprites::Bank &bank,
               std::vector<std::string> *log, std::string &error) {
    if (rom.size() % 0x400 == 0x200) rom.erase(rom.begin(), rom.begin() + 0x200);
    // the colours: each of the eight background rows' most common value per colour, over the
    // tilesets (tileset table $8F:E6A2, 9 bytes each: tile table, tiles, palette)
    std::vector<std::map<uint16_t, int>> votes(128);
    for (int t = 0; t < 29; ++t) {
        const size_t e = pc_lorom(0x8FE6A2) + size_t(t) * 9;
        const uint32_t p = rom.at(e + 6) | rom.at(e + 7) << 8 | uint32_t(rom.at(e + 8)) << 16;
        const auto pal = sm_decompress(rom, pc_lorom(p));
        for (size_t c = 0; c < 128 && 2 * c + 1 < pal.size(); ++c) ++votes[c][uint16_t(pal[2 * c] | pal[2 * c + 1] << 8)];
    }
    uint16_t cgram[128];
    for (size_t c = 0; c < 128; ++c) {
        int best = -1;
        for (const auto &[v, n] : votes[c])
            if (n > best) {
                best = n;
                cgram[c] = v;
            }
    }
    Json tmpl;
    if (!read_json_file(dirs.patch + "/m3.json", tmpl, error)) return false;
    // vanilla PLM item graphics entries ($84, by item id 4-20): graphics in bank $89 (8 tiles: two
    // 16x16 frames) and a palette row per tile. Items 0-3 (tanks, ammo) have none: below.
    static const uint16_t entries[] = {0xE12F, 0xE15D, 0xE18B, 0xE1B9, 0xE1E7, 0xE215, 0xE243, 0xE271, 0xE2A3,
                                       0xE2D8, 0xE30D, 0xE33A, 0xE368, 0xE395, 0xE3C3, 0xE3F1, 0xE41F};
    for (const auto &[item, it] : tmpl["items"].members()) {
        if (!it["id"].is_number()) continue;
        const int id = int(it["id"].as_int());
        if (id < 4 || id > 20) continue;
        const size_t e = pc_lorom(0x840000u | entries[id - 4]);
        const uint16_t gfx = rd16(rom, e);
        const size_t g = pc_lorom(0x890000u | gfx);
        if (gfx < 0x8000 || g + 0x100 > rom.size()) {
            error = "Super Metroid: unexpected item graphics for " + item;
            return false;
        }
        if (!put(bank, "m3", item, sprites::decode_snes(&rom[g], 2, &rom[e + 2], cgram, 8), log, error)) return false;
    }
    // Tanks and ammo (ids 0-3), so they show their own game's look too (the user, 2026-11-19).
    // They have no item graphics entry: their PLMs draw background blocks (bank $84 log: energy
    // tank $E099 animates draw instructions $A2DF/$A2E5, which place blocks $B04A/$B04B; missile
    // $B04C/$B04D, super missile $B04E/$B04F, power bomb $B050/$B051), metatiles $04A-$051 of the
    // common room elements (CRE), which every room loads: tiles at $B9:8000 and tile table at
    // $B9:A09D (both compressed), the tiles at background tile numbers $280-$3FF. Each metatile
    // is four tilemap words (top-left, top-right, bottom-left, bottom-right: tile number, palette
    // row in bits 10-12, h/v flip in bits 14/15). The CRE addresses aren't in the bank logs QuadM
    // has, so they are checked here; if anything is off, the four are skipped (look-alikes).
    {
        const auto cre_tiles = sm_decompress(rom, pc_lorom(0xB98000));
        const auto cre_table = sm_decompress(rom, pc_lorom(0xB9A09D));
        std::string why;
        if (cre_tiles.size() < 0x180 * 32) why = "CRE tiles are " + std::to_string(cre_tiles.size()) + " bytes";
        else if (cre_table.size() < 0x52 * 8) why = "CRE tile table is " + std::to_string(cre_table.size()) + " bytes";
        static const std::pair<const char *, int> tanks[] = {
            {"Energy Tank", 0x4A}, {"Missile", 0x4C}, {"Super Missile", 0x4E}, {"Power Bomb", 0x50}};
        std::vector<std::pair<std::string, sprites::Sprite>> out;
        for (const auto &[item, meta] : tanks) {
            if (!why.empty()) break;
            sprites::Sprite spr;
            spr.frames = 2;
            spr.px.assign(2 * 256, 0);
            for (int f = 0; f < 2 && why.empty(); ++f)
                for (int q = 0; q < 4; ++q) {
                    const size_t w = size_t(meta + f) * 8 + size_t(q) * 2;
                    const uint16_t word = uint16_t(cre_table[w] | cre_table[w + 1] << 8);
                    const int tile = word & 0x3FF, row = (word >> 10) & 7;
                    const bool hf = word & 0x4000, vf = word & 0x8000;
                    if (tile < 0x280) {
                        why = std::string(item) + " uses tile " + std::to_string(tile) + ", not a CRE tile";
                        break;
                    }
                    const uint8_t *t = &cre_tiles[size_t(tile - 0x280) * 32];
                    for (int y = 0; y < 8; ++y)
                        for (int x = 0; x < 8; ++x) {
                            const int sx = hf ? 7 - x : x, sy = vf ? 7 - y : y, b = 7 - sx;
                            const int c = ((t[2 * sy] >> b) & 1) | ((t[2 * sy + 1] >> b) & 1) << 1 |
                                          ((t[16 + 2 * sy] >> b) & 1) << 2 | ((t[16 + 2 * sy + 1] >> b) & 1) << 3;
                            spr.px[size_t(f) * 256 + size_t((q / 2) * 8 + y) * 16 + size_t((q % 2) * 8 + x)] =
                                c ? sprites::from_bgr555(cgram[row * 16 + c]) : 0;
                        }
                }
            out.emplace_back(item, std::move(spr));
        }
        if (!why.empty()) {
            std::fprintf(stderr, "m3: tanks and ammo skipped (%s); other games show their look-alikes\n", why.c_str());
        } else {
            for (const auto &[item, spr] : out)
                if (!put(bank, "m3", item, spr, log, error)) return false;
        }
    }
    return true;
}

// Fusion: MARS's tank and major sprites with their palettes.
bool export_m4(const randomize::Dirs &dirs, const std::vector<uint8_t> &rom, const sprites::Bank &bank,
               std::vector<std::string> *log, std::string &error) {
    std::vector<uint8_t> out;
    if (!patched(dirs, "m4", rom, out, error)) return false;
    // Where MARS's base patch (m4rs.bps of the pinned Fusion apworld, MARS 0.18.1) puts its item
    // sprites (mars-fusion-asm tank-majors.s: @TankTiles, 512 bytes = four 16x16 frames each, and
    // @TankPalettes, 1 = the alternate tank palette); measured from the patched ROM 2026-11-17.
    // The colours: the common background palette's row 0 for normal tanks, the alternate tank
    // palette (written into tileset 08's row 0xD) otherwise.
    constexpr uint32_t kTiles = 0x104DCC, kFlags = 0x1095CC, kCommonBg = 0x40805C, kAlt = 0x46F134 + 0xD * 32;
    static const char *names[] = {
        "EMPTY", "LEVEL_0", "MISSILES", "MORPH_BALL", "CHARGE_BEAM", "LEVEL_1", "BOMBS", "HI_JUMP", "SPEED_BOOSTER",
        "LEVEL_2", "SUPER_MISSILES", "VARIA_SUIT", "LEVEL_3", "ICE_MISSILES", "WIDE_BEAM", "POWER_BOMBS",
        "SPACE_JUMP", "PLASMA_BEAM", "GRAVITY_SUIT", "LEVEL_4", "DIFFUSION_MISSILES", "WAVE_BEAM", "SCREW_ATTACK",
        "ICE_BEAM", "MISSILE_TANK", "ENERGY_TANK", "POWER_BOMB_TANK", "ANONYMOUS", "SHINY_MISSILE_TANK",
        "SHINY_POWER_BOMB_TANK", "INFANT_METROID", "SAMUS_HEAD", "WALLJUMP_BOOTS", "RANDOVANIA",
        "ARCHIPELAGO_COLOR", "ARCHIPELAGO_MONOCHROME"};
    constexpr int n = int(sizeof names / sizeof names[0]);
    // sanity: the code's pointer to the sprites, and flags that are 0 or 1
    bool lit = false;
    for (size_t a = 0; a + 4 <= out.size() && !lit; a += 4) lit = rd32(out, a) == 0x08000000u + kTiles;
    bool flags = kFlags + n <= out.size();
    for (int i = 0; flags && i < n; ++i) flags = out[kFlags + size_t(i)] <= 1;
    if (!lit || !flags || kTiles + 512u * n > out.size()) {
        error = "Fusion: MARS's item sprites are not where QuadM expects (a different MARS version?)";
        return false;
    }
    uint16_t common[16], alt[16];
    for (int i = 0; i < 16; ++i) {
        common[i] = rd16(out, kCommonBg + 2u * uint32_t(i));
        alt[i] = rd16(out, kAlt + 2u * uint32_t(i));
    }
    Json tmpl;
    if (!read_json_file(dirs.patch + "/m4.json", tmpl, error)) return false;
    for (const auto &[item, it] : tmpl["items"].members()) {
        const std::string sprite = it["sprite"].as_string();
        int k = 0;
        while (k < n && sprite != names[k]) ++k;
        if (k == n || sprite == "EMPTY") continue;
        const auto s = sprites::decode_gba(&out[kTiles + 512u * uint32_t(k)], 4, out[kFlags + size_t(k)] ? alt : common);
        if (!put(bank, "m4", item, s, log, error)) return false;
    }
    return true;
}

}  // namespace

bool export_game(const randomize::Dirs &dirs, const std::string &tag, const std::vector<uint8_t> &rom,
                 const sprites::Bank &bank, std::vector<std::string> *log, std::string &error) {
    try {
        if (tag == "m1") return export_m1(dirs, rom, bank, log, error);
        if (tag == "m3") return export_m3(dirs, rom, bank, log, error);
        if (tag == "m4") return export_m4(dirs, rom, bank, log, error);
    } catch (const std::exception &e) {
        error = tag + " sprites: " + e.what();
        return false;
    }
    error = "no sprite export for " + tag;
    return false;
}

}  // namespace quadm::standins
