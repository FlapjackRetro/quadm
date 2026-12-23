// SPDX-License-Identifier: GPL-3.0-or-later
// Stand-in sprites (DECISIONS.md #31): every QuadM item's pickup sprite, exported from the user's
// own games and kept in a sprite bank in userdata (never in the repo), converted at randomization
// time into another game's format where that game has no look-alike.
//
// A sprite is a strip of 16x16 RGBA frames. The bank is userdata/sprites/<tag>/<item>.png (frames
// side by side) plus bank.json, which records what each game's sprites were made from.
#pragma once

#include "json.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace quadm::sprites {

constexpr int kSize = 16;

struct Sprite {
    int frames = 0;
    std::vector<uint32_t> px;   // frames * 256 pixels, frame after frame, row-major; 0xAABBGGRR
    uint32_t at(int f, int x, int y) const { return px[size_t(f) * 256 + size_t(y) * 16 + size_t(x)]; }
};

uint32_t rgba(int r, int g, int b, int a = 255);
uint32_t from_bgr555(uint16_t c);   // GBA / SNES colour, opaque
uint16_t to_bgr555(uint32_t rgba);

// Tiles: 4bpp 8x8, four to a frame in the order top-left, top-right, bottom-left, bottom-right.
// Colour 0 is transparent.
Sprite decode_gba(const uint8_t *tiles, int frames, const uint16_t palette[16]);
// SNES planar 4bpp; each tile names its own 16-colour row of `cgram` (row * 16 + colour).
Sprite decode_snes(const uint8_t *tiles, int frames, const uint8_t *tile_rows, const uint16_t *cgram, int rows);

// `count` frames of `s`, evenly spread over its own (a still sprite repeats).
Sprite resample(const Sprite &s, int count);

// GBA 4bpp in the order above: colour 0 transparent, at most 15 colours (fewer kept as they are,
// more reduced to the 15 that cover the most pixels, each pixel to its nearest). `palette` gets
// 16 BGR555 colours (32 bytes).
void encode_gba(const Sprite &s, std::vector<uint8_t> &tiles, std::vector<uint8_t> &palette);

// Into a palette the game already has: each opaque pixel becomes the nearest of the colours
// `allowed` marks (bit i = colour i, 1-15), transparent ones colour 0. Returns the total error
// (to pick the best of several palettes).
long encode_gba_fixed(const Sprite &s, const uint16_t palette[16], uint16_t allowed, std::vector<uint8_t> &tiles);
// SNES planar 4bpp. Each 8x8 quadrant uses the best allowed CGRAM row across all frames;
// tile_rows repeats those four rows for each frame, as required by the PLM graphics loader.
long encode_snes(const Sprite &s, const uint16_t *cgram, int rows, const uint16_t *allowed, std::vector<uint8_t> &tiles,
                 std::vector<uint8_t> &tile_rows);

bool save_png(const std::string &path, const Sprite &s, std::string &error);
bool save_png_rgba(const std::string &path, int w, int h, const std::vector<uint32_t> &px, std::string &error);
bool load_png(const std::string &path, Sprite &s, std::string &error);   // 16*n x 16

// Missile expansions (the user, 2026-11-17): every game has a look-alike for them, so when a game
// runs short of room for converted sprites they are the first to show the look-alike instead.
bool is_missile_expansion(const std::string &tag, const std::string &item);

// The bank in userdata/sprites.
class Bank {
public:
    explicit Bank(std::string dir = "") : dir_(std::move(dir)) {}
    const std::string &dir() const { return dir_; }
    std::string path(const std::string &tag, const std::string &item) const;
    bool has(const std::string &tag, const std::string &item) const;
    bool get(const std::string &tag, const std::string &item, Sprite &s, std::string &error) const;
    bool put(const std::string &tag, const std::string &item, const Sprite &s, std::string &error) const;

private:
    std::string dir_;
};

}  // namespace quadm::sprites
