// SPDX-License-Identifier: GPL-3.0-or-later
// Item sprites (sprites.h): 16x16 frames decoded from and encoded into GBA and SNES
// 4bpp tiles, kept as PNG strips in the sprite bank (one file per game and item) so each
// game can show the other games' items.
#include "sprites.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <filesystem>

#if defined(QUADM_HAVE_STB_IMAGE)
// stb's own declarations (the implementation is compiled in stb_image_impl.c). Never copies:
// stb 1.18 changed stbi_write_png's stride to ptrdiff_t, and a hand-written `int` declaration made
// it read garbage on Windows x64, where that argument is passed on the stack.
#define STBI_ONLY_PNG
#include QUADM_STB_IMAGE_FILE
#include QUADM_STB_IMAGE_WRITE_FILE
#else   // without the fetched stb headers (run scripts/setup) the bank can't be read or written
static unsigned char *stbi_load(const char *, int *, int *, int *, int) { return nullptr; }
static void stbi_image_free(void *) {}
static int stbi_write_png(const char *, int, int, int, const void *, ptrdiff_t) { return 0; }
#endif

namespace fs = std::filesystem;

namespace quadm::sprites {

uint32_t rgba(int r, int g, int b, int a) {
    return uint32_t(r & 255) | uint32_t(g & 255) << 8 | uint32_t(b & 255) << 16 | uint32_t(a & 255) << 24;
}

uint32_t from_bgr555(uint16_t c) {
    auto x = [](int v) { return (v << 3) | (v >> 2); };
    return rgba(x(c & 31), x((c >> 5) & 31), x((c >> 10) & 31));
}

uint16_t to_bgr555(uint32_t p) {
    const int r = int(p & 255), g = int((p >> 8) & 255), b = int((p >> 16) & 255);
    return uint16_t((r >> 3) | (g >> 3) << 5 | (b >> 3) << 10);
}

namespace {
// Where each of a 16x16 sprite's four 8x8 tiles sits: top-left, top-right, bottom-left,
// bottom-right.
constexpr int kQuad[4][2] = {{0, 0}, {8, 0}, {0, 8}, {8, 8}};
}

// (sprites.h) GBA 4bpp: 32 bytes per tile, two pixels per byte, low nibble first;
// colour 0 is transparent.
Sprite decode_gba(const uint8_t *tiles, int frames, const uint16_t palette[16]) {
    Sprite s;
    s.frames = frames;
    s.px.assign(size_t(frames) * 256, 0);
    for (int f = 0; f < frames; ++f)
        for (int q = 0; q < 4; ++q) {
            const uint8_t *t = tiles + (f * 4 + q) * 32;
            for (int i = 0; i < 64; ++i) {
                const int c = (i & 1) ? t[i / 2] >> 4 : t[i / 2] & 15;
                const int x = kQuad[q][0] + i % 8, y = kQuad[q][1] + i / 8;
                s.px[size_t(f) * 256 + size_t(y) * 16 + size_t(x)] = c ? from_bgr555(palette[c]) : 0;
            }
        }
    return s;
}

// (sprites.h) SNES 4bpp: bitplanes 0-1 interleaved in the tile's first 16 bytes, 2-3 in
// the next 16; each tile has its own palette row.
Sprite decode_snes(const uint8_t *tiles, int frames, const uint8_t *tile_rows, const uint16_t *cgram, int rows) {
    Sprite s;
    s.frames = frames;
    s.px.assign(size_t(frames) * 256, 0);
    for (int f = 0; f < frames; ++f)
        for (int q = 0; q < 4; ++q) {
            const int ti = f * 4 + q;
            const uint8_t *t = tiles + ti * 32;
            const int row = std::min<int>(tile_rows[ti], rows - 1);
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const int b = 7 - x;
                    const int c = ((t[2 * y] >> b) & 1) | ((t[2 * y + 1] >> b) & 1) << 1 | ((t[16 + 2 * y] >> b) & 1) << 2 |
                                  ((t[16 + 2 * y + 1] >> b) & 1) << 3;
                    s.px[size_t(f) * 256 + size_t(kQuad[q][1] + y) * 16 + size_t(kQuad[q][0] + x)] =
                        c ? from_bgr555(cgram[row * 16 + c]) : 0;
                }
        }
    return s;
}

// (sprites.h) `count` frames picked evenly from s's (a still sprite repeats).
Sprite resample(const Sprite &s, int count) {
    Sprite o;
    o.frames = count;
    o.px.resize(size_t(count) * 256);
    for (int f = 0; f < count; ++f) {
        const int src = s.frames <= 1 ? 0 : (f * s.frames) / count;
        std::copy_n(s.px.begin() + long(src) * 256, 256, o.px.begin() + long(f) * 256);
    }
    return o;
}

namespace {
// Weighted RGB distance between two BGR555 colours (green counts most).
int dist2(uint16_t a, uint16_t b) {
    const int dr = (a & 31) - (b & 31), dg = ((a >> 5) & 31) - ((b >> 5) & 31), db = ((a >> 10) & 31) - ((b >> 10) & 31);
    return 3 * dr * dr + 4 * dg * dg + 2 * db * db;
}
}  // namespace

// (sprites.h) A sprite with its own palette: the 15 most used opaque colours, every pixel
// mapped to the nearest of them.
void encode_gba(const Sprite &s, std::vector<uint8_t> &tiles, std::vector<uint8_t> &palette) {
    // colours by pixel count (opaque only; alpha below half is transparent)
    std::map<uint16_t, int> count;
    for (uint32_t p : s.px)
        if ((p >> 24) >= 128) ++count[to_bgr555(p)];
    std::vector<std::pair<int, uint16_t>> by;
    for (const auto &[c, n] : count) by.emplace_back(-n, c);
    std::sort(by.begin(), by.end());
    std::vector<uint16_t> pal = {0};
    for (const auto &[n, c] : by) {
        if (pal.size() == 16) break;
        pal.push_back(c);
    }
    auto index = [&](uint32_t p) {
        if ((p >> 24) < 128) return 0;
        const uint16_t c = to_bgr555(p);
        int best = 1, bd = 1 << 30;
        for (size_t i = 1; i < pal.size(); ++i) {
            const int d = dist2(c, pal[i]);
            if (d < bd) {
                bd = d;
                best = int(i);
            }
        }
        return best;
    };
    tiles.assign(size_t(s.frames) * 128, 0);
    for (int f = 0; f < s.frames; ++f)
        for (int q = 0; q < 4; ++q)
            for (int i = 0; i < 64; ++i) {
                const int x = kQuad[q][0] + i % 8, y = kQuad[q][1] + i / 8;
                const int c = index(s.at(f, x, y));
                uint8_t &b = tiles[size_t(f * 4 + q) * 32 + size_t(i / 2)];
                b = uint8_t((i & 1) ? (b & 0x0F) | (c << 4) : (b & 0xF0) | c);
            }
    pal.resize(16, 0);
    palette.clear();
    for (uint16_t c : pal) {
        palette.push_back(uint8_t(c & 0xFF));
        palette.push_back(uint8_t(c >> 8));
    }
}

namespace {
// OKLab (Bjorn Ottosson) of a BGR555 colour: a perceptual space, where distance follows how
// different two colours look
struct Lab {
    double L, a, b;
};
Lab oklab(uint16_t c) {
    auto lin = [](int v5) {
        const double v = double(v5) / 31.0;
        return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    };
    const double r = lin(c & 31), g = lin((c >> 5) & 31), b = lin((c >> 10) & 31);
    const double l = std::cbrt(0.4122214708 * r + 0.5363325363 * g + 0.0514459929 * b);
    const double m = std::cbrt(0.2119034982 * r + 0.6806995451 * g + 0.1073969566 * b);
    const double s = std::cbrt(0.0883024619 * r + 0.2817188376 * g + 0.6299787005 * b);
    return {0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s,
            0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s};
}

// Nearest allowed colour to pixel p, and the distance used to compare palettes and rows (always
// the RGB one, so which palette a stand-in gets is unchanged). A strongly coloured pixel (OKLab
// chroma above 0.15, e.g. Super Metroid's yellow-green missile tips) takes the colour that looks
// closest rather than the RGB-closest, which can be another hue (an olive yellow for that green,
// DECISIONS.md #58); greys and darks keep the RGB choice.
int nearest(uint32_t p, const uint16_t *pal, uint16_t allowed, long &d) {
    const uint16_t c = to_bgr555(p);
    int best = 0;
    long bd = LONG_MAX;   // not 1L << 40: long is 32 bits on Windows
    for (int i = 1; i < 16; ++i) {
        if (!(allowed >> i & 1)) continue;
        const long di = dist2(c, pal[i]);
        if (di < bd) {
            bd = di;
            best = i;
        }
    }
    d = best ? bd : 1L << 20;
    const Lab lc = oklab(c);
    if (best && std::hypot(lc.a, lc.b) > 0.15) {
        double bo = 1e9;
        for (int i = 1; i < 16; ++i) {
            if (!(allowed >> i & 1)) continue;
            const Lab li = oklab(pal[i]);
            const double di = (lc.L - li.L) * (lc.L - li.L) + (lc.a - li.a) * (lc.a - li.a) + (lc.b - li.b) * (lc.b - li.b);
            if (di < bo) {
                bo = di;
                best = i;
            }
        }
    }
    return best;
}
}  // namespace

// (sprites.h) Into an existing palette, using only the `allowed` entries (bit per
// entry); returns the total colour error, so callers can compare palettes.
long encode_gba_fixed(const Sprite &s, const uint16_t palette[16], uint16_t allowed, std::vector<uint8_t> &tiles) {
    long total = 0;
    tiles.assign(size_t(s.frames) * 128, 0);
    for (int f = 0; f < s.frames; ++f)
        for (int q = 0; q < 4; ++q)
            for (int i = 0; i < 64; ++i) {
                const uint32_t p = s.at(f, kQuad[q][0] + i % 8, kQuad[q][1] + i / 8);
                int c = 0;
                if ((p >> 24) >= 128) {
                    long d;
                    c = nearest(p, palette, allowed, d);
                    total += d;
                }
                uint8_t &b = tiles[size_t(f * 4 + q) * 32 + size_t(i / 2)];
                b = uint8_t((i & 1) ? (b & 0x0F) | (c << 4) : (b & 0xF0) | c);
            }
    return total;
}

// Score each quadrant across the whole animation so an unchanged pixel keeps its colour.
long encode_snes(const Sprite &s, const uint16_t *cgram, int rows, const uint16_t *allowed, std::vector<uint8_t> &tiles,
                 std::vector<uint8_t> &tile_rows) {
    long total = 0;
    tiles.assign(size_t(s.frames) * 128, 0);
    tile_rows.assign(size_t(s.frames) * 4, 0);
    for (int q = 0; q < 4; ++q) {
        int best_row = 0;
        long best = -1;
        for (int r = 0; r < rows; ++r) {
            if (!(allowed[r] & 0xfffe)) continue;
            long e = 0;
            for (int f = 0; f < s.frames; ++f)
                for (int i = 0; i < 64; ++i) {
                    const uint32_t p = s.at(f, kQuad[q][0] + i % 8, kQuad[q][1] + i / 8);
                    if ((p >> 24) < 128) continue;
                    long d;
                    nearest(p, cgram + r * 16, allowed[r], d);
                    e += d;
                }
            if (best < 0 || e < best) {
                best = e;
                best_row = r;
            }
        }
        total += best;
        for (int f = 0; f < s.frames; ++f) {
            const size_t ti = size_t(f * 4 + q);
            tile_rows[ti] = uint8_t(best_row);
            uint8_t *t = &tiles[ti * 32];
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const uint32_t p = s.at(f, kQuad[q][0] + x, kQuad[q][1] + y);
                    long d;
                    const int c = (p >> 24) >= 128 ? nearest(p, cgram + best_row * 16, allowed[best_row], d) : 0;
                    const int b = 7 - x;
                    t[2 * y] |= uint8_t((c & 1) << b);
                    t[2 * y + 1] |= uint8_t(((c >> 1) & 1) << b);
                    t[16 + 2 * y] |= uint8_t(((c >> 2) & 1) << b);
                    t[16 + 2 * y + 1] |= uint8_t(((c >> 3) & 1) << b);
                }
        }
    }
    return total;
}

// (sprites.h) A sprite as a 16-pixel-high PNG, frames side by side.
bool save_png(const std::string &path, const Sprite &s, std::string &error) {
    const int w = 16 * s.frames;
    std::vector<uint8_t> img(size_t(w) * 16 * 4);
    for (int f = 0; f < s.frames; ++f)
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) {
                const uint32_t p = s.at(f, x, y);
                uint8_t *o = &img[(size_t(y) * size_t(w) + size_t(f * 16 + x)) * 4];
                o[0] = uint8_t(p);
                o[1] = uint8_t(p >> 8);
                o[2] = uint8_t(p >> 16);
                o[3] = uint8_t(p >> 24);
            }
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    if (!stbi_write_png(path.c_str(), w, 16, 4, img.data(), w * 4)) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

bool save_png_rgba(const std::string &path, int w, int h, const std::vector<uint32_t> &px, std::string &error) {
    std::vector<uint8_t> img(size_t(w) * size_t(h) * 4);
    for (size_t i = 0; i < size_t(w) * size_t(h) && i < px.size(); ++i)
        for (int k = 0; k < 4; ++k) img[i * 4 + size_t(k)] = uint8_t(px[i] >> (8 * k));
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    if (!stbi_write_png(path.c_str(), w, h, 4, img.data(), w * 4)) {
        error = "cannot write " + path;
        return false;
    }
    return true;
}

// (sprites.h) The reverse: the PNG must be 16 high and a multiple of 16 wide.
bool load_png(const std::string &path, Sprite &s, std::string &error) {
    int w = 0, h = 0, comp = 0;
    unsigned char *d = stbi_load(path.c_str(), &w, &h, &comp, 4);
    if (!d) {
        error = "cannot read " + path;
        return false;
    }
    if (h != 16 || w % 16 != 0 || w == 0) {
        stbi_image_free(d);
        error = path + ": not a strip of 16x16 frames";
        return false;
    }
    s.frames = w / 16;
    s.px.resize(size_t(s.frames) * 256);
    for (int f = 0; f < s.frames; ++f)
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x) {
                const unsigned char *p = d + (size_t(y) * size_t(w) + size_t(f * 16 + x)) * 4;
                s.px[size_t(f) * 256 + size_t(y) * 16 + size_t(x)] = rgba(p[0], p[1], p[2], p[3]);
            }
    stbi_image_free(d);
    return true;
}

// (sprites.h) The missile pickups each game has a look-alike for.
bool is_missile_expansion(const std::string &tag, const std::string &item) {
    if (tag == "m1") return item == "Missile Tank" || item == "Super Missile Tank";
    if (tag == "m2" || tag == "m3") return item == "Missile" || item == "Super Missile";
    if (tag == "m4") return item == "Missile Tank";
    return false;
}

std::string Bank::path(const std::string &tag, const std::string &item) const {
    return (fs::path(dir_) / tag / (item + ".png")).string();
}

bool Bank::has(const std::string &tag, const std::string &item) const {
    return !dir_.empty() && fs::is_regular_file(path(tag, item));
}

bool Bank::get(const std::string &tag, const std::string &item, Sprite &s, std::string &error) const {
    return load_png(path(tag, item), s, error);
}

bool Bank::put(const std::string &tag, const std::string &item, const Sprite &s, std::string &error) const {
    return save_png(path(tag, item), s, error);
}

}  // namespace quadm::sprites
