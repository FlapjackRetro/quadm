// SPDX-License-Identifier: GPL-3.0-or-later
// Port of the MZM apworld patcher (MIT, lil David and NoiseCrush; lz10 after magical's nlzss, MIT).
// Section comments name the upstream module and function.
#include "mzm_patch.h"
#include "json.h"
#include "seed.h"
#include "sprites.h"

#include <bzlib.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace quadm::mzm {

namespace {

// Every error in the writer throws; patch_rom catches it and reports the message.
[[noreturn]] void fail(const std::string &msg) { throw std::runtime_error(msg); }

std::vector<uint8_t> read_file(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) fail("cannot read " + path);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void put16(std::vector<uint8_t> &v, uint32_t x) { v.push_back(x & 0xFF); v.push_back((x >> 8) & 0xFF); }
void put32(std::vector<uint8_t> &v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back((x >> (8 * i)) & 0xFF); }

}  // namespace

// ---------------------------------------------------------------- bsdiff4.patch (BSDIFF40)

// bsdiff's signed 64-bit integer: little-endian magnitude, sign in the top bit.
static int64_t offtin(const uint8_t *b) {
    uint64_t x = 0;
    for (int i = 7; i >= 0; --i) x = (x << 8) | b[i];
    if (x & (1ull << 63)) return -static_cast<int64_t>(x & ~(1ull << 63));
    return static_cast<int64_t>(x);
}

// A whole bzip2 stream; the output buffer starts at the expected size and doubles until
// it fits.
static std::vector<uint8_t> bunzip(const uint8_t *data, size_t size, size_t expect_hint) {
    std::vector<uint8_t> out(std::max<size_t>(expect_hint, 1 << 16));
    while (true) {
        unsigned int len = static_cast<unsigned int>(out.size());
        int r = BZ2_bzBuffToBuffDecompress(reinterpret_cast<char *>(out.data()), &len,
                                           const_cast<char *>(reinterpret_cast<const char *>(data)),
                                           static_cast<unsigned int>(size), 0, 0);
        if (r == BZ_OK) {
            out.resize(len);
            return out;
        }
        if (r != BZ_OUTBUFF_FULL) fail("bzip2 error " + std::to_string(r));
        out.resize(out.size() * 2);
    }
}

// Applies a BSDIFF40 patch (the apworld's base patch is one, as the Python bsdiff4 module
// writes them): a header of three lengths, then bzip2'd control, diff and extra blocks.
// Each control triple (x, y, z) adds x diff bytes to the old file's bytes, copies y extra
// bytes, then moves the old position by z.
bool bsdiff_patch(const std::vector<uint8_t> &src, const std::vector<uint8_t> &p, std::vector<uint8_t> &out,
                  std::string &error) {
    try {
        if (p.size() < 32 || std::memcmp(p.data(), "BSDIFF40", 8) != 0) fail("not a BSDIFF40 patch");
        int64_t len_ctrl = offtin(&p[8]), len_diff = offtin(&p[16]), new_size = offtin(&p[24]);
        if (len_ctrl < 0 || len_diff < 0 || new_size < 0 || 32 + len_ctrl + len_diff > static_cast<int64_t>(p.size()))
            fail("corrupt bsdiff header");
        auto ctrl = bunzip(&p[32], static_cast<size_t>(len_ctrl), 1 << 16);
        auto diff = bunzip(&p[32 + len_ctrl], static_cast<size_t>(len_diff), static_cast<size_t>(new_size));
        size_t extra_off = static_cast<size_t>(32 + len_ctrl + len_diff);
        auto extra = bunzip(&p[extra_off], p.size() - extra_off, 1 << 20);
        out.assign(static_cast<size_t>(new_size), 0);
        int64_t old_pos = 0, new_pos = 0;
        size_t ci = 0, di = 0, ei = 0;
        while (new_pos < new_size) {
            if (ci + 24 > ctrl.size()) fail("bsdiff control data ends early");
            int64_t x = offtin(&ctrl[ci]), y = offtin(&ctrl[ci + 8]), z = offtin(&ctrl[ci + 16]);
            ci += 24;
            if (x < 0 || y < 0 || new_pos + x + y > new_size || di + x > diff.size() || ei + y > extra.size())
                fail("corrupt bsdiff control data");
            for (int64_t i = 0; i < x; ++i) {
                int64_t o = old_pos + i;
                uint8_t s = (o >= 0 && o < static_cast<int64_t>(src.size())) ? src[static_cast<size_t>(o)] : 0;
                out[static_cast<size_t>(new_pos + i)] = static_cast<uint8_t>(diff[di + static_cast<size_t>(i)] + s);
            }
            di += static_cast<size_t>(x);
            new_pos += x;
            old_pos += x;
            std::memcpy(&out[static_cast<size_t>(new_pos)], &extra[ei], static_cast<size_t>(y));
            ei += static_cast<size_t>(y);
            new_pos += y;
            old_pos += z;
        }
    } catch (const std::exception &e) {
        error = e.what();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- lz10.py

// GBA BIOS LZ77 (type 0x10), as lz10.py: 3-byte size, then 8 items per flag byte (MSB
// first), a set bit meaning a back-reference (4 bits length - 3, 12 bits distance - 1).
std::vector<uint8_t> lz10_decompress(const uint8_t *data, size_t size) {
    if (size < 4 || data[0] != 0x10) fail("not lzss-compressed data");
    size_t out_size = data[1] | (data[2] << 8) | (data[3] << 16);
    std::vector<uint8_t> out;
    out.reserve(out_size);
    size_t i = 4;
    auto next = [&]() -> uint8_t {
        if (i >= size) fail("lzss data ends early");
        return data[i++];
    };
    while (out.size() < out_size) {
        uint8_t flags = next();
        for (int bit = 7; bit >= 0; --bit) {
            if (!((flags >> bit) & 1)) {
                out.push_back(next());
            } else {
                uint32_t sh = static_cast<uint32_t>(next()) << 8;
                sh |= next();
                size_t count = (sh >> 12) + 3, disp = (sh & 0xFFF) + 1;
                if (disp > out.size()) fail("lzss displacement out of range");
                for (size_t k = 0; k < count; ++k) out.push_back(out[out.size() - disp]);
            }
            if (out.size() >= out_size) break;
        }
    }
    if (out.size() != out_size) fail("decompressed size does not match the expected size");
    return out;
}

// lz10.py's compressor (after magical's nlzss), byte for byte: the longest match within
// 4096 bytes (distance at least 2, length 3-18) through per-byte position lists, taken
// greedily; the output is padded to a multiple of 4.
std::vector<uint8_t> lz10_compress(const std::vector<uint8_t> &data) {
    // nlzss SlidingWindow: window of 4096 positions, per-byte position lists, disp >= 2, match 3..18
    const size_t window = 4096, disp_min = 2, match_min = 3, match_max = 18;
    std::vector<std::deque<size_t>> hash(256);
    size_t start = 0, stop = 0, index = 0;
    bool full = false;
    auto next = [&]() {
        if (full) hash[data[start]].pop_front();
        hash[data[stop]].push_back(stop);
        ++stop;
        ++index;
        if (full) ++start;
        else if (window <= stop) full = true;
    };
    auto match = [&](size_t s, size_t bufstart) -> size_t {
        size_t sz = index - s;
        if (sz == 0) return 0;
        size_t n = 0, lim = std::min(data.size() - bufstart, match_max);
        for (size_t k = 0; k < lim; ++k) {
            if (data[s + (k % sz)] == data[bufstart + k]) ++n;
            else break;
        }
        return n;
    };

    struct Token {
        bool is_match;
        size_t count, disp;
        uint8_t byte;
    };
    std::vector<Token> tokens;
    size_t i = 0;
    while (i < data.size()) {
        size_t best_len = 0, best_disp = 0;
        bool found = false;
        for (size_t pos : hash[data[index]]) {
            size_t len = match(pos, index);
            if (len >= match_min) {
                size_t disp = index - pos;
                if (disp >= disp_min) {
                    if (!found || len > best_len) {  // max() keeps the first of equals
                        best_len = len;
                        best_disp = disp;
                        found = true;
                    }
                    if (len >= match_max) {  // returns this one immediately
                        best_len = len;
                        best_disp = disp;
                        break;
                    }
                }
            }
        }
        if (found) {
            tokens.push_back({true, best_len, best_disp, 0});
            for (size_t k = 0; k < best_len; ++k) next();
            i += best_len;
        } else {
            tokens.push_back({false, 0, 0, data[i]});
            next();
            ++i;
        }
    }

    std::vector<uint8_t> out;
    put32(out, static_cast<uint32_t>((data.size() << 8) + 0x10));
    size_t length = 0;
    for (size_t t = 0; t < tokens.size(); t += 8) {
        size_t n = std::min<size_t>(8, tokens.size() - t);
        uint8_t flags = 0;
        for (size_t k = 0; k < 8; ++k) {
            flags <<= 1;
            if (k < n && tokens[t + k].is_match) flags |= 1;
        }
        out.push_back(flags);
        length += 1;
        for (size_t k = 0; k < n; ++k) {
            const Token &tk = tokens[t + k];
            if (tk.is_match) {
                uint32_t sh = static_cast<uint32_t>(((tk.count - 3) << 12) | (tk.disp - 1));
                out.push_back(static_cast<uint8_t>(sh >> 8));
                out.push_back(static_cast<uint8_t>(sh & 0xFF));
                length += 2;
            } else {
                out.push_back(tk.byte);
                length += 1;
            }
        }
    }
    size_t padding = 4 - (length % 4 == 0 ? 4 : length % 4);
    out.insert(out.end(), padding, 0xFF);
    return out;
}

// ---------------------------------------------------------------- rle.py

// Zero Mission's RLE (rle.py), as Fusion's: two passes, the low bytes then the high ones.
// Each pass starts with its count width (1 or 2 bytes); a count with the top bit set
// repeats the next byte, without it copies that many bytes, 0 ends the pass.
std::vector<uint8_t> rle_decompress(const uint8_t *data, size_t size) {
    size_t i = 0;
    auto next = [&]() -> uint32_t {
        if (i >= size) fail("rle data ends early");
        return data[i++];
    };
    std::vector<uint8_t> planes[2];
    for (int plane = 0; plane < 2; ++plane) {
        int read_length = static_cast<int>(next()) - 1;
        if (read_length != 0 && read_length != 1) fail("bad rle read length");
        auto read_count = [&]() { return read_length == 0 ? next() : (next() << 8 | next()); };
        uint32_t count = read_count();
        while (count > 0) {
            uint32_t flag = 0x80u << (read_length * 8);
            if (count & flag) {
                uint8_t copied = static_cast<uint8_t>(next());
                planes[plane].insert(planes[plane].end(), count & (flag - 1), copied);
            } else {
                for (uint32_t k = 0; k < count; ++k) planes[plane].push_back(static_cast<uint8_t>(next()));
            }
            count = read_count();
        }
    }
    if (planes[0].size() != planes[1].size()) fail("rle planes differ in length");
    std::vector<uint8_t> out;
    for (size_t k = 0; k < planes[0].size(); ++k) {
        out.push_back(planes[0][k]);
        out.push_back(planes[1][k]);
    }
    return out;
}

// rle.py's compressor, byte for byte: per plane, both count widths are tried and the
// shorter kept; runs become repeats, the rest literal blocks.
std::vector<uint8_t> rle_compress(const std::vector<uint8_t> &data) {
    std::vector<uint8_t> compressed;
    for (int p = 0; p < 2; ++p) {
        std::vector<uint8_t> plane;
        for (size_t k = static_cast<size_t>(p); k < data.size(); k += 2) plane.push_back(data[k]);
        if (plane.empty()) fail("empty rle plane");
        // runs of equal values
        std::vector<std::pair<uint8_t, size_t>> runs;
        size_t count = 1;
        for (size_t k = 1; k < plane.size(); ++k) {
            if (plane[k - 1] == plane[k]) ++count;
            else {
                runs.emplace_back(plane[k - 1], count);
                count = 1;
            }
        }
        runs.emplace_back(plane.back(), count);
        std::vector<uint8_t> buffers[2];
        for (int read_length = 0; read_length < 2; ++read_length) {
            std::vector<uint8_t> &buffer = buffers[read_length];
            long min_run = 3 + read_length;
            long flag = 0x80L << (8 * read_length);
            long max_run = flag - 1;
            std::vector<uint8_t> unique;
            buffer.push_back(static_cast<uint8_t>(read_length + 1));
            auto put_len = [&](long v) {
                if (read_length == 1) buffer.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
                buffer.push_back(static_cast<uint8_t>(v & 0xFF));
            };
            auto flush_unique = [&]() {
                put_len(static_cast<long>(unique.size()));
                buffer.insert(buffer.end(), unique.begin(), unique.end());
                unique.clear();
            };
            for (const auto &[value, len] : runs) {
                long run = static_cast<long>(len);
                while (run > 0) {
                    if (run >= min_run) {
                        if (!unique.empty()) flush_unique();
                        put_len(flag | std::min(run, max_run));
                        buffer.push_back(value);
                    } else {
                        if (static_cast<long>(unique.size()) + run > max_run) flush_unique();
                        unique.insert(unique.end(), static_cast<size_t>(run), value);
                    }
                    run -= max_run;
                }
            }
            if (!unique.empty()) flush_unique();
            put_len(0);
        }
        // min(buffers, key=len): the first on a tie
        const std::vector<uint8_t> &shorter = buffers[1].size() < buffers[0].size() ? buffers[1] : buffers[0];
        compressed.insert(compressed.end(), shorter.begin(), shorter.end());
    }
    return compressed;
}

// ---------------------------------------------------------------- patcher state

namespace {

// GBA cartridge space starts at 0x08000000. RC_COUNT: the randomizer's location count (100
// locations and the Ruins Test, id 100). PIXEL_SIZE: the game's sub-pixel units per pixel
// (positions and speeds are in quarter pixels), used to scale the elevator speed option.
constexpr uint32_t ROM_START = 0x8000000;
constexpr int RC_COUNT = 101;
constexpr int RUINS_TEST_LOCATION_ID = 100;
constexpr int LANGUAGE_ENGLISH = 2;
constexpr int PIXEL_SIZE = 4;

// items.py: how the base patch's code gives an item (which counter or bit field it raises).
enum ItemType { IT_NONE = 0, IT_ENERGY_TANK, IT_MISSILE_TANK, IT_SUPER_MISSILE_TANK, IT_POWER_BOMB_TANK, IT_BEAM, IT_MAJOR, IT_CUSTOM, IT_METROID_DNA };

// One item: its type, its acquisition id (the bit or counter it sets), its bits within
// that field, its sprite name, its pickup message (nullptr: the base patch's own) and the
// sound it plays.
struct ItemData {
    int type, acquisition, bits;
    const char *sprite;
    const char *message;  // nullptr: defer to the base patch
    int sound;
};

constexpr int SOUND_ARMING_WEAPON = 0x84;

// items.py item_data_table (order kept)
const std::vector<std::pair<std::string, ItemData>> &item_table() {
    static const std::vector<std::pair<std::string, ItemData>> t = {
        {"Nothing", {IT_CUSTOM, 0, 0, "Nothing", "Nothing acquired.", SOUND_ARMING_WEAPON}},
        {"Energy Tank", {IT_ENERGY_TANK, 1, 1, "Energy Tank", nullptr, 0x87}},
        {"Missile Tank", {IT_MISSILE_TANK, 2, 1, "Missile Tank", nullptr, SOUND_ARMING_WEAPON}},
        {"Super Missile Tank", {IT_SUPER_MISSILE_TANK, 4, 1, "Super Missile Tank", nullptr, SOUND_ARMING_WEAPON}},
        {"Power Bomb Tank", {IT_POWER_BOMB_TANK, 6, 1, "Power Bomb Tank", nullptr, SOUND_ARMING_WEAPON}},
        {"Long Beam", {IT_BEAM, 8, 1 << 0, "Long Beam", nullptr, 0xC9}},
        {"Charge Beam", {IT_BEAM, 9, 1 << 4, "Charge Beam", nullptr, 0xF0}},
        {"Ice Beam", {IT_BEAM, 10, 1 << 1, "Ice Beam", nullptr, 0xCA}},
        {"Wave Beam", {IT_BEAM, 11, 1 << 2, "Wave Beam", nullptr, 0xCC}},
        {"Plasma Beam", {IT_BEAM, 12, 1 << 3, "Plasma Beam", "Plasma Beam", 0xD0}},
        {"Bomb", {IT_BEAM, 13, 1 << 7, "Bomb", nullptr, 0xFF}},
        {"Varia Suit", {IT_MAJOR, 14, 1 << 4, "Varia Suit", nullptr, 0x7D}},
        {"Gravity Suit", {IT_MAJOR, 15, 1 << 5, "Gravity Suit", "Gravity Suit", 0x75}},
        {"Morph Ball", {IT_MAJOR, 16, 1 << 6, "Morph Ball", nullptr, 0x77}},
        {"Speed Booster", {IT_MAJOR, 17, 1 << 1, "Speed Booster", nullptr, 0x8D}},
        {"Hi-Jump", {IT_MAJOR, 18, 1 << 0, "Hi-Jump", nullptr, 0x6A}},
        {"Screw Attack", {IT_MAJOR, 19, 1 << 3, "Screw Attack", nullptr, 0x6C}},
        {"Space Jump", {IT_MAJOR, 20, 1 << 2, "Space Jump", "Space Jump", 0x6B}},
        {"Power Grip", {IT_MAJOR, 21, 1 << 7, "Power Grip", nullptr, 0x7B}},
        {"Fully Powered Suit", {IT_CUSTOM, 32, 1 << 7, "Fully Powered Suit", nullptr, 0x1D3}},
        {"Wall Jump", {IT_CUSTOM, 0, 1 << 0, "Wall Jump", "Wall Jump", 0x76}},
        {"Spring Ball", {IT_CUSTOM, 0, 1 << 1, "Spring Ball", "Spring Ball", 0x70}},
        {"Metroid DNA", {IT_METROID_DNA, 0, 1, "Metroid DNA", nullptr, 0x172}},
    };
    return t;
}

// An item by name, or fail.
const ItemData &item(const std::string &name) {
    for (const auto &[n, d] : item_table())
        if (n == name) return d;
    fail("unknown Zero Mission item '" + name + "'");
}

// The ROM being patched. Addresses come from the base patch's symbol table
// (data/extracted_symbols.json: names to GBA addresses). New data goes after the end of
// the 8 MB ROM (extra_space, 4-aligned), so the ROM grows, as the apworld's does.
class Rom {
public:
    std::vector<uint8_t> data;
    uint32_t extra_space = 0;
    std::map<std::string, uint32_t> symbols;

    uint32_t symbol(const std::string &name) const {
        auto it = symbols.find(name);
        if (it == symbols.end()) fail("unknown symbol " + name);
        return it->second;
    }
    // local_rom.get_rom_address
    uint32_t addr(const std::string &sym, uint32_t offset = 0) const { return addr(symbol(sym), offset); }
    uint32_t addr(uint32_t ptr, uint32_t offset = 0) const {
        uint32_t a = ptr + offset;
        if (!(a & ROM_START)) fail("address not in ROM");
        return a & (ROM_START - 1);
    }
    // `size` new bytes at the end of the ROM; returns their file offset.
    uint32_t alloc(size_t size) {
        if (extra_space % 4 != 0) extra_space += 4 - extra_space % 4;
        uint32_t a = extra_space;
        extra_space += static_cast<uint32_t>(size);
        return a;
    }
    void write(uint32_t address, const std::vector<uint8_t> &bytes) {
        if (address > data.size()) fail("write out of range");
        if (address + bytes.size() > data.size()) data.resize(address + bytes.size());
        std::copy(bytes.begin(), bytes.end(), data.begin() + address);
    }
    void write8(uint32_t a, uint8_t v) { write(a, {v}); }
    void write32(uint32_t a, uint32_t v) {
        std::vector<uint8_t> b;
        put32(b, v);
        write(a, b);
    }
    uint32_t read8(uint32_t a) const { return data.at(a); }
    uint32_t read32(uint32_t a) const {
        return data.at(a) | (data.at(a + 1) << 8) | (data.at(a + 2) << 16) | (static_cast<uint32_t>(data.at(a + 3)) << 24);
    }
    // Writes `bytes` at the end of the ROM; returns their GBA address (for pointers).
    uint32_t append(const std::vector<uint8_t> &bytes) {
        uint32_t a = alloc(bytes.size());
        write(a, bytes);
        return a | ROM_START;
    }
    std::vector<uint8_t> decompress_lzss(uint32_t address) const {
        return lz10_decompress(data.data() + address, data.size() - address);
    }
};

// ---------------------------------------------------------------- text.py

// text.py: Zero Mission's 16-bit text. The character map comes from the apworld's
// charmap.txt; widths from text.py. 0x8000 + n is a space n pixels wide, 0x8105 sets the
// message colour, NEWLINE and TERMINATOR as in Fusion.
struct Text {
    std::unordered_map<uint32_t, uint32_t> charmap;  // code point -> encoded character
    static constexpr uint32_t SPACE = 0x0040, NEWLINE = 0xFE00, TERMINATOR = 0xFF00;
    static constexpr int LINE_WIDTH = 224;

    // charmap.txt lines look like 'a' = 0041 (character in quotes, hex value); apostrophe and
    // newline are added by hand, as text.py does.
    void load(const std::string &path) {
        std::vector<uint8_t> raw = read_file(path);
        std::string text(raw.begin(), raw.end());
        std::istringstream in(text);
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t eq = line.rfind('=');
            if (eq == std::string::npos) continue;
            std::string ch = trim(line.substr(0, eq)), enc = trim(line.substr(eq + 1));
            if (ch.find('\'') == std::string::npos || ch.size() < 2) continue;
            std::string inner = ch.substr(1, ch.size() - 2);
            std::vector<uint32_t> cps = utf8(inner);
            if (cps.size() != 1) continue;
            charmap[cps[0]] = static_cast<uint32_t>(std::stoul(enc, nullptr, 16));
        }
        charmap['\''] = 0x0047;
        charmap['\n'] = 0xFE00;
    }
    static std::string trim(const std::string &s) {
        size_t a = s.find_first_not_of(" \t\n\r\f\v"), b = s.find_last_not_of(" \t\n\r\f\v");
        return a == std::string::npos ? "" : s.substr(a, b - a + 1);
    }
    static std::vector<uint32_t> utf8(const std::string &s) {
        std::vector<uint32_t> out;
        for (size_t i = 0; i < s.size();) {
            uint8_t c = static_cast<uint8_t>(s[i]);
            uint32_t cp;
            int n;
            if (c < 0x80) { cp = c; n = 1; }
            else if ((c >> 5) == 6) { cp = c & 0x1F; n = 2; }
            else if ((c >> 4) == 14) { cp = c & 0x0F; n = 3; }
            else { cp = c & 0x07; n = 4; }
            for (int k = 1; k < n && i + static_cast<size_t>(k) < s.size(); ++k)
                cp = (cp << 6) | (static_cast<uint8_t>(s[i + static_cast<size_t>(k)]) & 0x3F);
            out.push_back(cp);
            i += static_cast<size_t>(n);
        }
        return out;
    }
    // A string as characters; anything not in the map becomes a space.
    std::vector<uint32_t> encode(const std::string &s) const {
        std::vector<uint32_t> out;
        uint32_t space = charmap.at(' ');
        for (uint32_t cp : utf8(s)) {
            auto it = charmap.find(cp);
            out.push_back(it == charmap.end() ? space : it->second);
        }
        return out;
    }
    static int width(uint32_t c);
    static int display_width(const std::vector<uint32_t> &m) {
        int w = 0;
        for (uint32_t c : m) w += width(c);
        return w;
    }
    // Cuts the message at the first character that would pass max_width (keeping the
    // terminator).
    static void trim_to_max_width(std::vector<uint32_t> &m, int max_width = LINE_WIDTH) {
        if (m.empty()) return;
        int total = 0;
        std::vector<uint32_t> buf;
        for (uint32_t c : m) {
            int next = total + width(c);
            if (next > max_width) break;
            buf.push_back(c);
            total = next;
        }
        if (m.back() == TERMINATOR && (buf.empty() || buf.back() != TERMINATOR)) buf.push_back(TERMINATOR);
        m = buf;
    }
    // Centres a line with a leading space of half the leftover width (& 0xFF as text.py does,
    // which wraps a negative pad).
    static void center_align(std::vector<uint32_t> &m, int line_width = LINE_WIDTH) {
        int d = line_width - display_width(m);
        int pad = (d >= 0 ? d / 2 : -((-d + 1) / 2)) & 0xFF;  // Python floor division, then & 0xFF
        m.insert(m.begin(), 0x8000u | static_cast<uint32_t>(pad));
    }
    static std::vector<uint8_t> bytes(const std::vector<uint32_t> &m) {
        std::vector<uint8_t> out;
        for (uint32_t c : m) put16(out, c);
        return out;
    }
    // A two-line pickup message: the first line coloured and centred, the second centred.
    std::vector<uint32_t> item_message(const std::string &first, const std::string &second) const {
        std::vector<uint32_t> a = encode(first);
        trim_to_max_width(a);
        a.insert(a.begin(), 0x8105);
        center_align(a);
        a.push_back(NEWLINE);
        std::vector<uint32_t> b = encode(second);
        trim_to_max_width(b);
        center_align(b);
        b.push_back(TERMINATOR);
        a.insert(a.end(), b.begin(), b.end());
        return a;
    }
};

// text.py character_widths, read from the pinned apworld at patch time
// Character widths by value (text.py's character_widths list, parsed from the pinned
// apworld so they're never copied by hand).
std::vector<int> g_widths;

void load_widths(const std::string &text_py) {
    std::vector<uint8_t> raw = read_file(text_py);
    std::string s(raw.begin(), raw.end());
    size_t a = s.find("character_widths = [");
    if (a == std::string::npos) fail("character_widths not found in " + text_py);
    size_t b = s.find(']', a);
    g_widths.clear();
    std::string num;
    for (size_t i = s.find('[', a) + 1; i <= b; ++i) {
        char ch = s[i];
        if (ch >= '0' && ch <= '9') num += ch;
        else if (!num.empty()) {
            g_widths.push_back(std::stoi(num));
            num.clear();
        }
    }
}

int Text::width(uint32_t c) {
    if ((c & 0xFF00) == 0x8000) return static_cast<int>(c & 0xFF);
    if ((c & 0xFF00) == 0x8100) return 0;
    if (c == TERMINATOR) return 0;
    if (c >= 1184) return 10;
    if (c >= g_widths.size()) return 0;
    return g_widths[c];
}

// patch.py split_text: greedy word wrap at LINE_WIDTH
std::vector<std::string> split_text(const Text &text, const std::string &s) {
    const int space_width = Text::width(Text::SPACE);
    std::vector<std::string> lines = {""};
    size_t i = 0;
    int width = 0;
    while (i < s.size()) {
        size_t next_space = s.find(' ', i);
        if (next_space == std::string::npos) next_space = s.size();
        std::string word = s.substr(i, next_space - i);
        int word_width = Text::display_width(text.encode(word));
        if (width + space_width + word_width <= Text::LINE_WIDTH) {
            lines.back() += word + " ";
            width += space_width + word_width;
        } else {
            if (!lines.back().empty()) lines.back().pop_back();
            lines.push_back(word + " ");
            width = word_width;
        }
        i = next_space + 1;
    }
    if (!lines.back().empty()) lines.back().pop_back();
    return lines;
}

// The Chozodia ruins' text that hints the Plasma Beam: Zero Suit Samus's line, then
// "Could I find the Plasma Beam <where>?" in at most four lines, shortening the location
// word by word until it fits.
std::string plasma_hint_text(const Text &text, std::string location_text, const std::string &player_text) {
    std::string zss = "With Mother Brain taken down, I needed\nto get my suit back in the ruins.\n";
    auto make = [&]() { return split_text(text, "Could I find the Plasma Beam " + location_text + player_text + "?"); };
    std::vector<std::string> lines = make();
    while (lines.size() > 4) {
        size_t sp = location_text.rfind(' ');
        location_text = sp == std::string::npos ? std::string() : location_text.substr(0, sp);
        lines = make();
    }
    if (lines.size() < 4) zss += "\n";
    for (size_t k = 0; k < lines.size(); ++k) zss += (k ? "\n" : "") + lines[k];
    return zss;
}

// ---------------------------------------------------------------- backgrounds.py

// backgrounds.py: the clipdata (collision) values the layout patches use.
enum Clipdata : uint16_t {
    AIR = 0x00, SOLID = 0x10, STEEP_SLOPE_RISING = 0x11, LOWER_SLIGHT_SLOPE_FALLING = 0x16, ELEVATOR_UP = 0x29,
    VERY_DUSTY_GROUND = 0x2D, GRAY_DOOR = 0x30, BLUE_DOOR = 0x36, BEAM_BLOCK_NEVER_REFORM = 0x52,
    LARGE_BEAM_BLOCK_NW_NO_REFORM = 0x53, LARGE_BEAM_BLOCK_NE_NO_REFORM = 0x54, BEAM_BLOCK_NO_REFORM = 0x55,
    PITFALL_BLOCK = 0x56, BOMB_BLOCK_NEVER_REFORM = 0x57, SPEED_BOOSTER_BLOCK_NO_REFORM = 0x5A, ENERGY_TANK = 0x5C,
    BEAM_BLOCK_REFORM = 0x62, LARGE_BEAM_BLOCK_SW_NO_REFORM = 0x63, LARGE_BEAM_BLOCK_SE_NO_REFORM = 0x64,
    PITFALL_BLOCK_SLOW = 0x66, BOMB_BLOCK_REFORM = 0x67,
};

enum Area { BRINSTAR = 0, KRAID, NORFAIR, RIDLEY, TOURIAN, CRATERIA, CHOZODIA };

// A room's background layer: properties byte (compression etc.) and its GBA pointer.
struct BackgroundInfo {
    uint8_t properties = 0;
    uint32_t ptr = 0;
    uint32_t rom_address() const { return ptr & (ROM_START - 1); }
};

// A room entry (60 bytes): BG0-BG3 and clipdata pointers (BG3's pointer comes after the
// clipdata's), plus the default sprite layout.
struct RoomInfo {
    BackgroundInfo bg[4];
    BackgroundInfo clipdata;
    uint32_t default_sprites = 0;
    uint32_t address = 0;
    uint32_t tilemap_ptr_address(int index) const { return address + 8 + 4 * static_cast<uint32_t>(index); }
    uint32_t bg_ptr_address(int bg) const { return tilemap_ptr_address(bg == 3 ? 4 : bg); }
    uint32_t clipdata_ptr_address() const { return tilemap_ptr_address(3); }
};

// Reads room `room` of `area` from sAreaRoomEntryPointers.
RoomInfo get_backgrounds(const Rom &rom, int area, int room) {
    uint32_t arr_ptr = rom.addr("sAreaRoomEntryPointers");
    uint32_t room_entry_array = rom.read32((arr_ptr + 4 * static_cast<uint32_t>(area)) & (ROM_START - 1));
    uint32_t entry = (room_entry_array + 60 * static_cast<uint32_t>(room)) & (ROM_START - 1);
    RoomInfo r;
    r.address = entry;
    for (int i = 0; i < 4; ++i) r.bg[i].properties = static_cast<uint8_t>(rom.read8(entry + 1 + static_cast<uint32_t>(i)));
    r.bg[0].ptr = rom.read32(entry + 8);
    r.bg[1].ptr = rom.read32(entry + 12);
    r.bg[2].ptr = rom.read32(entry + 16);
    r.clipdata.ptr = rom.read32(entry + 20);
    r.clipdata.properties = 0x10;  // RLE_COMPRESSED
    r.bg[3].ptr = rom.read32(entry + 24);
    r.default_sprites = rom.read32(entry + 32);
    return r;
}

// A background or clipdata layer, decompressed for editing: RLE (clipdata and BG layers
// flagged 0x10: width, height, then RLE) or LZ77 (flagged 0x40: a size byte, 32 or 64
// tiles per side). `compressed_size` is the space the vanilla data has, so a rewrite that
// grows past it moves to the end of the ROM (write) or is refused (write_in_place).
struct Tilemap {
    int width = 0, height = 0;
    bool rle = false;
    uint32_t bg_size = 0;
    std::vector<uint8_t> decompressed;
    size_t compressed_size = 0;

    Tilemap(const Rom &rom, const BackgroundInfo &info, size_t vanilla_size) : compressed_size(vanilla_size) {
        const uint8_t *d = rom.data.data() + info.rom_address();
        size_t avail = rom.data.size() - info.rom_address();
        if (info.properties & 0x10) {
            width = d[0];
            height = d[1];
            rle = true;
            decompressed = rle_decompress(d + 2, avail - 2);
        } else if (info.properties & 0x40) {
            bg_size = d[0];
            width = height = 256 / 8;
            if (bg_size & 1) width *= 2;
            if (bg_size & 2) height *= 2;
            decompressed = lz10_decompress(d + 4, avail - 4);
        } else {
            fail("invalid background properties");
        }
    }
    uint16_t get(int x, int y) const {
        size_t i = static_cast<size_t>((y * width + x) * 2);
        return static_cast<uint16_t>(decompressed.at(i) | (decompressed.at(i + 1) << 8));
    }
    // Sets a tile; with `original`, fails unless the tile was that value (catches a ROM or
    // base patch that isn't the one expected).
    void set(int x, int y, uint16_t tile, int original = -1) {
        size_t i = static_cast<size_t>((y * width + x) * 2);
        if (original >= 0 && get(x, y) != original) fail("unexpected tile in Zero Mission room data");
        decompressed.at(i) = tile & 0xFF;
        decompressed.at(i + 1) = static_cast<uint8_t>(tile >> 8);
    }
    std::vector<uint8_t> compressed() const {
        std::vector<uint8_t> out;
        if (rle) {
            out = {static_cast<uint8_t>(width), static_cast<uint8_t>(height)};
            auto c = rle_compress(decompressed);
            out.insert(out.end(), c.begin(), c.end());
        } else {
            put32(out, bg_size);
            auto c = lz10_compress(decompressed);
            out.insert(out.end(), c.begin(), c.end());
        }
        return out;
    }
    // Back to where it was; it must still fit.
    void write_in_place(Rom &rom, uint32_t address) const {
        auto d = compressed();
        if (d.size() > compressed_size) fail("recompressed room data overflows its buffer");
        rom.write(address, d);
    }
    // Back where it was if it fits, else appended to the ROM with the room's pointer moved.
    void write(Rom &rom, uint32_t ptr_address, uint32_t data_address) const {
        auto d = compressed();
        if (d.size() > compressed_size) rom.write32(ptr_address, rom.append(d));
        else rom.write(data_address, d);
    }
};

void write_background(Rom &rom, const RoomInfo &room, int bg, const Tilemap &t) {
    t.write(rom, room.bg_ptr_address(bg), room.bg[bg].rom_address());
}
void write_clipdata(Rom &rom, const RoomInfo &room, const Tilemap &t) {
    t.write(rom, room.clipdata_ptr_address(), room.clipdata.rom_address());
}

// backgrounds.py: where each item's tank block sits: its clipdata byte offset and its BG1
// tile offset in the room (-1 when there's none to change).
struct ClipGfx {
    int area, room;
    int clip, bg1;  // -1: none
};

// backgrounds.py item_clipdata_and_gfx (area, room, index order kept)
const std::vector<std::vector<ClipGfx>> &item_clipdata_and_gfx() {
    static const std::vector<std::vector<ClipGfx>> t = {
        {{0, 1, 0x26, 0x54}}, {{0, 2, 0xE, -1}}, {{0, 12, 0x34, 0x154}}, {{0, 14, 0x97, 0x122}},
        {{0, 15, 0x1E, 0x9E}}, {{0, 19, 0xE6, -1}, {0, 19, 0x68, 0x134}}, {{0, 21, 0x35, 0x110}},
        {{0, 23, 0x10B, 0x220}}, {{0, 25, 0x1A, 0x44}}, {{0, 29, 0x30, 0x63}}, {{0, 40, 0x17, 0x36}},
        {{0, 41, 0x5E, 0x10D}, {0, 41, 0x9B, 0x184}},
        {{1, 1, 0x1B, 0xC5}}, {{1, 2, 0x10F, 0x1E3}}, {{1, 4, 0x21, 0x5A}}, {{1, 7, 0x69, 0x166}},
        {{1, 8, 0x17E, 0x3A8}}, {{1, 9, 0x3D, 0xCC}}, {{1, 10, 0x69, 0xA2}}, {{1, 17, 0x14, -1}},
        {{1, 21, 0x16, 0x78}}, {{1, 26, 0x33, 0x6C}}, {{1, 38, 0xC, 0x35}},
        {{2, 1, 0x85, 0x154}}, {{2, 3, 0x46, 0xB7}}, {{2, 4, 0xC1, 0x16C}},
        {{2, 5, 0x3E6, 0x6B7}, {2, 5, 0x5D4, 0x9AF}}, {{2, 10, 0x34, 0x60}}, {{2, 17, 0x17, 0x53}},
        {{2, 28, 0x3C, -1}, {2, 28, 0x55, 0xA7}}, {{2, 32, 0x4f, 0xC2}, {2, 32, 0x30, 0x8D}},
        {{2, 37, 0x10, -1}}, {{2, 38, 0x29, 0x87}}, {{2, 42, 0x26, -1}}, {{2, 46, 0x25, -1}},
        {{2, 47, 0x11, -1}}, {{2, 55, 0x6F, 0xF6}, {2, 55, 0xD6, 0x1D9}},
        {{3, 4, 0x2B, 0x4C}}, {{3, 6, 0x111, 0x1BC}}, {{3, 9, 0x23, 0x2F}}, {{3, 10, 0x86, 0x18C}, {3, 10, 0x35, -1}},
        {{3, 13, 0x3D, 0x78}}, {{3, 14, 0x7C, 0x10C}}, {{3, 16, 0x3A, 0xB8}}, {{3, 17, 0x13C, -1}},
        {{3, 18, 0x66, 0x21E}}, {{3, 19, 0x9C, 0x14C}}, {{3, 22, 0x16, -1}, {3, 22, 0x58, 0xC1}},
        {{3, 23, 0x8, 0x2D}, {3, 23, 0x7B, 0xC9}}, {{3, 29, 0xA, 0x2E}, {3, 29, 0x118, 0x198}},
        {{3, 30, 0x103, 0x152}}, {{3, 31, 0x30, 0x96}},
        {{4, 7, 0x24, 0x48}}, {{4, 8, 0x27A, -1}},
        {{5, 0, -1, 0x1AC}}, {{5, 5, 0xD5, 0x1AC}}, {{5, 7, 0x1C8, -1}}, {{5, 9, 0x3D, 0x92}, {5, 9, 0x1CA, 0x3B4}},
        {{5, 14, 0x46, 0xC0}},
        {{6, 10, 0x8, -1}}, {{6, 14, 0x10, 0x43}}, {{6, 24, 0x55, 0x9E}}, {{6, 26, 0x14, 0x4B}}, {{6, 34, 0x3C, -1}},
        {{6, 41, -1, 0x2EE}, {6, 41, -1, 0x4BC}}, {{6, 47, 0x45, 0xB1}}, {{6, 49, 0x17, 0x52}},
        {{6, 54, 0xE4, 0x295}}, {{6, 65, 0x6, -1}}, {{6, 66, 0x18, -1}}, {{6, 71, 0xA9, 0x1C7}}, {{6, 73, 0x3B, -1}},
        {{6, 78, 0x47, 0xBC}}, {{6, 87, 0x2B, -1}}, {{6, 89, 0x7C, -1}}, {{6, 90, 0x107, 0x307}, {6, 90, 0x1E2, 0x4D5}},
        {{6, 95, 0x12, 0x3A}},
    };
    return t;
}

// Gives every item block its own clipdata value and graphic, as the apworld does: the n-th
// item in a room becomes ENERGY_TANK + n (keeping the hidden / under-block behaviour bits)
// and its BG1 tile 0x49 - n, so the game can tell a room's items apart.
void write_item_clipdata_and_gfx(Rom &rom) {
    for (const auto &room_items : item_clipdata_and_gfx()) {
        for (size_t i = 0; i < room_items.size(); ++i) {
            const ClipGfx &c = room_items[i];
            RoomInfo bgs = get_backgrounds(rom, c.area, c.room);
            if (c.clip >= 0) {
                uint32_t a = bgs.clipdata.rom_address() + static_cast<uint32_t>(c.clip);
                int clipdata = static_cast<int>(rom.read8(a));
                int behavior = (clipdata - ENERGY_TANK) & 0xF0;
                if (behavior != 0x00 && behavior != 0x10 && behavior != 0x20) fail("expected tank clipdata");
                rom.write8(a, static_cast<uint8_t>(ENERGY_TANK + static_cast<int>(i) + behavior));
            }
            if (c.bg1 >= 0)
                rom.write8(bgs.bg[1].rom_address() + static_cast<uint32_t>(c.bg1), static_cast<uint8_t>(0x49 - static_cast<int>(i)));
        }
    }
}

// Two Chozodia rooms' BG0 lose their palette bits (& 0x0FFF), removing the spotlight
// effect that hides items there, as the apworld does.
void patch_chozodia_spotlight(Rom &rom) {
    const std::pair<int, size_t> rooms[] = {{10, 320}, {25, 356}};
    for (const auto &[room, size] : rooms) {
        BackgroundInfo bg0 = get_backgrounds(rom, CHOZODIA, room).bg[0];
        Tilemap t(rom, bg0, size);
        int rows = static_cast<int>(t.decompressed.size() / 2) / t.width;  // to_halfword_matrix rows
        for (int y = 0; y < rows; ++y)
            for (int x = 0; x < t.width; ++x) t.set(x, y, t.get(x, y) & 0x0FFF);
        t.write_in_place(rom, bg0.rom_address());
    }
}

// Three Crateria doors swapped between grey (locked until an event) and blue, so the
// randomized Crateria can be entered and left: rooms 1, 8 and 16.
void fix_crateria_door_locks(Rom &rom) {
    auto door = [](int start, int k) { return static_cast<uint16_t>(start + 0x10 * k); };
    {
        RoomInfo r = get_backgrounds(rom, CRATERIA, 1);
        Tilemap bg1(rom, r.bg[1], 1608), clip(rom, r.clipdata, 672);
        for (int k = 0; k < 4; ++k) {
            bg1.set(0x2D, 0x24 + k, door(6, k), door(8, k));
            clip.set(0x2D, 0x24 + k, GRAY_DOOR, BLUE_DOOR);
        }
        bg1.write_in_place(rom, r.bg[1].rom_address());
        clip.write_in_place(rom, r.clipdata.rom_address());
    }
    {
        RoomInfo r = get_backgrounds(rom, CRATERIA, 8);
        Tilemap bg1(rom, r.bg[1], 744), clip(rom, r.clipdata, 230);
        for (int k = 0; k < 4; ++k) {
            bg1.set(3, 7 + k, door(9, k), door(7, k));
            clip.set(3, 7 + k, BLUE_DOOR, GRAY_DOOR);
        }
        bg1.write_in_place(rom, r.bg[1].rom_address());
        clip.write_in_place(rom, r.clipdata.rom_address());
    }
    {
        RoomInfo r = get_backgrounds(rom, CRATERIA, 16);
        Tilemap bg1(rom, r.bg[1], 759), clip(rom, r.clipdata, 241);
        for (int k = 0; k < 4; ++k) {
            bg1.set(30, 7 + k, door(8, k), door(6, k));
            clip.set(30, 7 + k, BLUE_DOOR, SOLID);
        }
        bg1.write_in_place(rom, r.bg[1].rom_address());
        clip.write_in_place(rom, r.clipdata.rom_address());
    }
}

// ---------------------------------------------------------------- layout_patches.py

// layout_patches.py: the apworld's room edits that remove softlocks or required tricks
// (each block names its upstream patch); every tile change checks the vanilla value.
void apply_layout_patches(Rom &rom) {
    {  // brinstar_long_beam_hall
        RoomInfo r = get_backgrounds(rom, BRINSTAR, 4);
        Tilemap clip(rom, r.clipdata, 142);
        for (int x = 29; x < 32; ++x) clip.set(x, 8, BEAM_BLOCK_NEVER_REFORM, BEAM_BLOCK_NO_REFORM);
        write_clipdata(rom, r, clip);
    }
    {  // brinstar_top
        RoomInfo r = get_backgrounds(rom, BRINSTAR, 29);
        Tilemap clip(rom, r.clipdata, 113), bg1(rom, r.bg[1], 287);
        clip.set(14, 5, STEEP_SLOPE_RISING, AIR);
        bg1.set(14, 5, 0x009E, 0x0106);
        bg1.set(14, 6, 0x00AE, 0x0116);
        clip.set(15, 4, STEEP_SLOPE_RISING, SOLID);
        bg1.set(15, 4, 0x009E, 0x0092);
        bg1.set(15, 5, 0x00AE, 0x0107);
        bg1.set(15, 6, 0x005F, 0x0117);
        write_background(rom, r, 1, bg1);
        write_clipdata(rom, r, clip);
    }
    {  // brinstar_bridge
        RoomInfo r = get_backgrounds(rom, BRINSTAR, 14);
        Tilemap clip(rom, r.clipdata, 287);
        clip.set(0xC, 0x17, BOMB_BLOCK_NEVER_REFORM, BOMB_BLOCK_REFORM);
        write_clipdata(rom, r, clip);
    }
    {  // kraid_speed_jump
        RoomInfo r = get_backgrounds(rom, KRAID, 9);
        Tilemap clip(rom, r.clipdata, 83);
        clip.set(0x3D, 0x9, AIR, SOLID);
        clip.set(0x3D, 0xA, PITFALL_BLOCK, SOLID);
        for (int x = 0x3A; x < 0x3E; ++x) clip.set(x, 0xB, AIR, SOLID);
        write_clipdata(rom, r, clip);
    }
    {  // kraid_map_ballcannon
        RoomInfo r = get_backgrounds(rom, KRAID, 13);
        Tilemap clip(rom, r.clipdata, 284);
        clip.set(0x9, 0x1B, BEAM_BLOCK_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        write_clipdata(rom, r, clip);
    }
    {  // kraid_right_shaft
        RoomInfo r = get_backgrounds(rom, KRAID, 27);
        Tilemap clip(rom, r.clipdata, 520);
        clip.set(0xA, 0x37, LARGE_BEAM_BLOCK_NW_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        clip.set(0xB, 0x37, LARGE_BEAM_BLOCK_NE_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        clip.set(0xA, 0x38, LARGE_BEAM_BLOCK_SW_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        clip.set(0xB, 0x38, LARGE_BEAM_BLOCK_SE_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        write_clipdata(rom, r, clip);
    }
    {  // norfair_brinstar_elevator
        RoomInfo r = get_backgrounds(rom, NORFAIR, 0);
        Tilemap clip(rom, r.clipdata, 238), bg1(rom, r.bg[1], 501);
        const uint16_t elevator[3][5] = {{0x01D0, 0x01D1, 0x01D2, 0x01D3, 0x01D4},
                                         {0x01E0, 0x01E1, 0x01E2, 0x01E3, 0x01E4},
                                         {0, 0, 0, 0, 0}};
        const uint16_t ground[3][5] = {{0, 0, 0, 0, 0},
                                       {0x009B, 0x006B, 0x009E, 0x009C, 0x009D},
                                       {0x00AB, 0x0000, 0x00AE, 0x00AC, 0x00AD}};
        clip.set(9, 16, SOLID, ELEVATOR_UP);
        clip.set(9, 29, ELEVATOR_UP, SOLID);
        for (int x : {7, 11}) clip.set(x, 26, AIR, SOLID);
        for (int y = 0; y < 3; ++y)
            for (int x = 0; x < 5; ++x) {
                bg1.set(x + 7, y + 15, ground[y][x], elevator[y][x]);
                bg1.set(x + 7, y + 28, elevator[y][x], ground[y][x]);
            }
        // SpriteData(y, x, spriteset index) packed as y, x, 17 + index; terminator 255, 255, 255
        std::vector<uint8_t> sprites = {28, 9, 17 + 4, 23, 6, 17 + 2, 23, 12, 17 + 2, 255, 255, 255};
        write_clipdata(rom, r, clip);
        write_background(rom, r, 1, bg1);
        rom.write(rom.addr(r.default_sprites), sprites);
    }
    {  // norfair_larvae_room
        RoomInfo r = get_backgrounds(rom, NORFAIR, 42);
        Tilemap clip(rom, r.clipdata, 187);
        for (int x = 6; x < 8; ++x) clip.set(x, 8, BEAM_BLOCK_NO_REFORM, VERY_DUSTY_GROUND);
        write_clipdata(rom, r, clip);
    }
    {  // norfair_behind_superdoor
        RoomInfo r = get_backgrounds(rom, NORFAIR, 32);
        Tilemap clip(rom, r.clipdata, 193);
        clip.set(0x24, 0x2, BEAM_BLOCK_NO_REFORM, SOLID);
        write_clipdata(rom, r, clip);
    }
    {  // ridley_ballcannon
        RoomInfo r = get_backgrounds(rom, RIDLEY, 23);
        Tilemap clip(rom, r.clipdata, 186), bg1(rom, r.bg[1], 488);
        for (int x = 3; x < 5; ++x) clip.set(x, 0xD, AIR, PITFALL_BLOCK);
        bg1.set(0x3, 0xD, 0x0000, 0x00A6);
        bg1.set(0x4, 0xD, 0x0000, 0x00A7);
        clip.set(4, 0xF, PITFALL_BLOCK_SLOW, AIR);
        bg1.set(0x4, 0xF, 0x00B9, 0x0000);
        write_clipdata(rom, r, clip);
        write_background(rom, r, 1, bg1);
    }
    {  // crateria_moat
        RoomInfo r = get_backgrounds(rom, CRATERIA, 9);
        Tilemap clip(rom, r.clipdata, 645), bg1(rom, r.bg[1], 1539);
        for (int x = 9; x < 12; ++x) clip.set(x, 39, BEAM_BLOCK_NO_REFORM, SOLID);
        bg1.set(10, 38, 0x0000, 0x0064);
        bg1.set(10, 39, 0x0072, 0x0074);
        write_clipdata(rom, r, clip);
        write_background(rom, r, 1, bg1);
    }
    {  // crateria_water_speedway
        RoomInfo r = get_backgrounds(rom, CRATERIA, 11);
        Tilemap clip(rom, r.clipdata, 150);
        clip.set(0x11, 0xA, LARGE_BEAM_BLOCK_NW_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        clip.set(0x12, 0xA, LARGE_BEAM_BLOCK_NE_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        clip.set(0x11, 0xB, LARGE_BEAM_BLOCK_SW_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        clip.set(0x12, 0xB, LARGE_BEAM_BLOCK_SE_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        clip.set(0x13, 0xB, BEAM_BLOCK_NO_REFORM, SPEED_BOOSTER_BLOCK_NO_REFORM);
        write_clipdata(rom, r, clip);
        // both landing site rooms are read before either is written, as upstream does
        RoomInfo site0 = get_backgrounds(rom, CRATERIA, 0), site5 = get_backgrounds(rom, CRATERIA, 5);
        const std::pair<RoomInfo, size_t> sites[] = {{site0, 664}, {site5, 712}};
        for (const auto &[room, size] : sites) {
            Tilemap c(rom, room.clipdata, size), b(rom, room.bg[1], 1429);
            c.set(0x42, 0x44, LOWER_SLIGHT_SLOPE_FALLING, AIR);
            b.set(0x42, 0x44, 0x69, 0xCF);
            write_clipdata(rom, room, c);
            write_background(rom, room, 1, b);
        }
    }
    {  // crateria_left_of_grip
        RoomInfo r = get_backgrounds(rom, CRATERIA, 15);
        Tilemap clip(rom, r.clipdata, 237), bg1(rom, r.bg[1], 510);
        clip.set(0x6, 0xD, BEAM_BLOCK_REFORM, SOLID);
        clip.set(0x7, 0xD, BEAM_BLOCK_REFORM, SOLID);
        const int tiles[][4] = {{0x6, 0xD, 0x0130, 0x00A9}, {0x7, 0xD, 0x0130, 0x00AA}, {0x6, 0xE, 0x00A9, 0x00B9},
                                {0x7, 0xE, 0x00AA, 0x00BA}, {0x6, 0xF, 0x00B9, 0x00C9}, {0x7, 0xF, 0x00BA, 0x00CA},
                                {0x6, 0x10, 0x00C9, 0x00D9}, {0x7, 0x10, 0x00CA, 0x00DA}, {0x6, 0x11, 0x00D9, 0x00E9},
                                {0x7, 0x11, 0x00DA, 0x00EA}};
        for (const auto &t : tiles) bg1.set(t[0], t[1], static_cast<uint16_t>(t[2]), t[3]);
        write_clipdata(rom, r, clip);
        write_background(rom, r, 1, bg1);
    }
}

// ---------------------------------------------------------------- sprites.py

// sprites.py: one 8x8 4bpp tile (32 bytes) from a 32-tile-wide sheet.
std::vector<uint8_t> get_tile(const std::vector<uint8_t> &t, int x, int y) {
    size_t off = static_cast<size_t>(0x20 * x + 0x400 * y);
    if (off >= t.size()) return {};
    return std::vector<uint8_t>(t.begin() + static_cast<long>(off), t.begin() + static_cast<long>(std::min(t.size(), off + 0x20)));
}

// `sprites` 16x16 sprites (2x`rows` tiles each) side by side, from tile (sx, sy) on.
std::vector<uint8_t> get_sprites(const std::vector<uint8_t> &tileset, int sx, int sy, int sprites, int rows = 2) {
    std::vector<uint8_t> out;
    for (int t = 0; t < sprites; ++t)
        for (int y = sy; y < sy + rows; ++y)
            for (int x = sx; x < sx + 2; ++x) {
                auto tile = get_tile(tileset, 2 * t + x, y);
                out.insert(out.end(), tile.begin(), tile.end());
            }
    return out;
}

std::vector<uint8_t> four_frames(std::vector<uint8_t> d) {
    std::vector<uint8_t> middle(d.begin() + std::min<long>(0x80, static_cast<long>(d.size())),
                                d.begin() + std::min<long>(0x100, static_cast<long>(d.size())));
    d.insert(d.end(), middle.begin(), middle.end());
    return d;
}

std::vector<uint8_t> slice(const std::vector<uint8_t> &v, size_t a, size_t b) {
    a = std::min(a, v.size());
    b = std::min(b, v.size());
    return a < b ? std::vector<uint8_t>(v.begin() + static_cast<long>(a), v.begin() + static_cast<long>(b)) : std::vector<uint8_t>{};
}

// The base patch shows items from uncompressed sprite slots (sRando<Item>Gfx); this fills
// them from the game's own Chozo statue graphics, as sprites.py does, shifting the ones
// drawn off-centre in the statue and building the rest (Charge Beam, Morph Ball, Power
// Grip) by hand.
void write_decompressed_item_sprites(Rom &rom) {
    const std::pair<const char *, const char *> chozo[] = {
        {"LongBeam", "LongBeam"}, {"IceBeam", "IceBeam"}, {"WaveBeam", "WaveBeam"}, {"Bombs", "Bomb"},
        {"Varia", "VariaSuit"}, {"Speedbooster", "SpeedBooster"}, {"HighJump", "HiJump"}, {"ScrewAttack", "ScrewAttack"}};
    for (const auto &[statue, name] : chozo) {
        auto gfx = rom.decompress_lzss(rom.addr(std::string("sChozoStatue") + statue + "Gfx"));
        rom.write(rom.addr(std::string("sRando") + name + "Gfx"), four_frames(get_sprites(gfx, 4, 4, 3)));
    }
    const std::pair<const char *, size_t> unknown[] = {{"PlasmaBeam", 4}, {"GravitySuit", 2}, {"SpaceJump", 2}};
    for (const auto &[name, y_offset] : unknown) {
        auto gfx = rom.decompress_lzss(rom.addr(std::string("sChozoStatue") + name + "Gfx"));
        auto tiles = get_sprites(gfx, 4, 4, 2);
        size_t b = y_offset * 4;
        std::vector<uint8_t> shifted;
        for (const auto &[a1, a2, c1, c2] : std::vector<std::array<size_t, 4>>{
                 {b, 0x20, 0x40, 0x40 + b}, {0x20 + b, 0x40, 0x60, 0x60 + b},
                 {0x40 + b, 0x60, 0x80, 0x80 + b}, {0x60 + b, 0x80, 0xA0, 0xA0 + b}}) {
            auto p = slice(tiles, a1, a2), q = slice(tiles, c1, c2);
            shifted.insert(shifted.end(), p.begin(), p.end());
            shifted.insert(shifted.end(), q.begin(), q.end());
        }
        std::vector<uint8_t> item_gfx;
        for (int k = 0; k < 4; ++k) item_gfx.insert(item_gfx.end(), shifted.begin(), shifted.end());
        rom.write(rom.addr(std::string("sRandoUnknown") + name + "Gfx"), item_gfx);
    }
    {  // Charge Beam
        auto charge = rom.decompress_lzss(rom.addr("sChargeBeamGfx"));
        auto c1 = get_sprites(charge, 18, 0, 1), c2 = get_sprites(charge, 20, 0, 1);
        auto c3 = c1;
        auto t = get_tile(charge, 22, 0);
        for (size_t k = 0; k < 0x20 && k < t.size() && 0x20 + k < c3.size(); ++k) c3[0x20 + k] = t[k];
        std::vector<uint8_t> out;
        for (auto *p : {&c1, &c2, &c3, &c2}) out.insert(out.end(), p->begin(), p->end());
        rom.write(rom.addr("sRandoChargeBeamGfx"), out);
    }
    {  // Morph Ball
        auto morph = rom.decompress_lzss(rom.addr("sMorphBallGfx"));
        auto core = get_sprites(morph, 0, 0, 3), glass = get_sprites(morph, 6, 0, 1);
        std::vector<uint8_t> comp(core.size(), 0);
        for (size_t t = 0; t < 3; ++t)
            for (size_t y = 0; y < 2; ++y)
                for (size_t i = 0; i < 0x40; ++i) {
                    uint8_t g = glass[i + 0x40 * y], ball = core[i + 0x40 * y + 0x80 * t];
                    uint8_t gl = g & 0xF, gr = g >> 4, bl = ball & 0xF, br = ball >> 4;
                    if (gl != 0) bl = gl;
                    if (gr != 0) br = gr;
                    comp[i + 0x40 * y + 0x80 * t] = static_cast<uint8_t>(br << 4 | bl);
                }
        rom.write(rom.addr("sRandoMorphBallGfx"), four_frames(comp));
    }
    {  // Power Grip
        auto grip = rom.decompress_lzss(rom.addr("sPowerGripGfx"));
        rom.write(rom.addr("sRandoPowerGripGfx"), four_frames(get_sprites(grip, 0, 0, 3)));
    }
}

}  // namespace

// ---------------------------------------------------------------- patch_rom

// patch.py patch_rom, in the apworld's order: symbols, base patch, seed config (difficulty,
// options, goal), item sprites, item placement, start inventory, item blocks and the
// fixed room edits, optional layout patches, the warp-to-start menu text, story text.
bool patch_rom(const std::vector<uint8_t> &vanilla, const std::string &data_dir, const PatchInput &in,
               std::vector<uint8_t> &out, std::string &error) {
    try {
        Rom rom;
        // symbols.py: RAM symbols, then ROM symbols (ROM wins on a name clash)
        Json syms;
        if (!read_json_file(data_dir + "/extracted_symbols.json", syms, error)) return false;
        for (const char *sec : {"ewram", "iwram", ".rodata", ".data", "rando_data"})
            for (const auto &[name, v] : syms[sec].members()) rom.symbols[name] = static_cast<uint32_t>(v.as_number());
        Text text;
        text.load(data_dir + "/charmap.txt");
        load_widths(data_dir + "/../text.py");
        auto file = [&](const std::string &rel) { return read_file(data_dir + "/" + rel); };

        // apply_basepatch (US ROM only; QuadM verifies the ROM before this)
        if (!bsdiff_patch(vanilla, file("basepatch.bsdiff"), rom.data, error)) return false;
        rom.extra_space = rom.addr("sRandoExtraData");

        // The base patch's settings block (sRandoSeed): player and seed names (64 bytes each),
        // then one byte per option in the order the assembly reads them.
        // write_seed_config
        const Config &c = in.config;
        {
            std::vector<uint8_t> info(128, 0);
            std::copy_n(in.player_name.begin(), std::min<size_t>(64, in.player_name.size()), info.begin());
            std::copy_n(in.seed_name.begin(), std::min<size_t>(64, in.seed_name.size()), info.begin() + 64);
            int diff = c.difficulty == "normal" ? 1 : c.difficulty == "hard" ? 2 : 3;
            for (int b : {diff, int(c.remove_gravity_heat_resistance), int(c.power_bombs_without_bomb),
                          int(c.buff_power_bomb_drops), int(c.separate_hijump_springball), int(c.skip_chozodia_stealth),
                          int(c.start_with_maps), int(c.reveal_maps), int(c.reveal_hidden_blocks),
                          int(c.skip_tourian_opening_cutscenes), 2 * PIXEL_SIZE * c.elevator_speed,
                          c.goal == "metroid_dna" ? c.metroid_dna_required : 0})
                info.push_back(static_cast<uint8_t>(b));
            rom.write(rom.addr("sRandoSeed"), info);
            if (c.goal == "bosses") {   // write_seed_config: Mecha Ridley's door locks until Mother Brain dies
                constexpr uint8_t kMotherBrainKilled = 0x27;   // constants.py Event.MOTHER_BRAIN_KILLED
                rom.write(rom.addr("sHatchLockEventsChozodia", 8 * 15 + 1), std::vector<uint8_t>{kMotherBrainKilled});
                std::vector<uint8_t> v;
                put16(v, 16);
                rom.write(rom.addr("sNumberOfHatchLockEventsPerArea", 2 * CHOZODIA), v);
            } else if (c.goal != "vanilla") {
                fail("QuadM's Zero Mission writer supports the vanilla and bosses goals");
            }
            if (c.chozodia_requires_mother_brain) {
                std::vector<uint8_t> v;
                put16(v, 4);
                rom.write(rom.addr("sNumberOfHatchLockEventsPerArea", 2 * CRATERIA), v);
            }
            if (c.reveal_maps) rom.write(rom.addr("sMinimapTilesPal"), file("pause_screen/revealed_map_tile.pal"));
        }

        write_decompressed_item_sprites(rom);

        // place_items
        {
            std::map<std::pair<std::string, std::string>, uint32_t> message_ptrs;
            // Each distinct two-line message is written once.
            auto message = [&](const std::string &a, const std::string &b) {
                auto key = std::make_pair(a, b);
                auto it = message_ptrs.find(key);
                if (it != message_ptrs.end()) return it->second;
                uint32_t p = rom.append(Text::bytes(text.item_message(a, b)));
                message_ptrs[key] = p;
                return p;
            };
            // Each sprite or palette file from the apworld is appended once.
            std::map<std::string, uint32_t> file_ptrs;
            auto sprite_file = [&](const std::string &name) {
                auto it = file_ptrs.find(name);
                if (it != file_ptrs.end()) return it->second;
                uint32_t p = rom.append(file("item_sprites/" + name));
                file_ptrs[name] = p;
                return p;
            };
            // Sprite name -> GBA address of its {graphics, palette} pointer pair: the base patch's
            // own, plus imported ones (built on first use from the files or symbols below).
            std::map<std::string, uint32_t> sprite_ptrs = {
                {"Energy Tank", rom.symbol("sRandoEnergyTankSprite")}, {"Missile Tank", rom.symbol("sRandoMissileTankSprite")},
                {"Super Missile Tank", rom.symbol("sRandoSuperMissileTankSprite")},
                {"Power Bomb Tank", rom.symbol("sRandoPowerBombTankSprite")}, {"Long Beam", rom.symbol("sRandoLongBeamSprite")},
                {"Charge Beam", rom.symbol("sRandoChargeBeamSprite")}, {"Ice Beam", rom.symbol("sRandoIceBeamSprite")},
                {"Wave Beam", rom.symbol("sRandoWaveBeamSprite")},
                {"Unknown Plasma Beam", rom.symbol("sRandoUnknownPlasmaBeamSprite")}, {"Bomb", rom.symbol("sRandoBombSprite")},
                {"Varia Suit", rom.symbol("sRandoVariaSuitSprite")},
                {"Unknown Gravity Suit", rom.symbol("sRandoUnknownGravitySuitSprite")},
                {"Morph Ball", rom.symbol("sRandoMorphBallSprite")}, {"Speed Booster", rom.symbol("sRandoSpeedBoosterSprite")},
                {"Hi-Jump", rom.symbol("sRandoHiJumpSprite")}, {"Screw Attack", rom.symbol("sRandoScrewAttackSprite")},
                {"Unknown Space Jump", rom.symbol("sRandoUnknownSpaceJumpSprite")},
                {"Power Grip", rom.symbol("sRandoPowerGripSprite")}};
            struct Src { std::string file; uint32_t ptr; };  // file name, or a pointer when file is empty
            auto f = [](const char *n) { return Src{n, 0}; };
            auto s = [&](const char *n) { return Src{"", rom.symbol(n)}; };
            const std::map<std::string, std::pair<Src, Src>> imports = {
                {"Plasma Beam", {f("plasma_beam.gfx"), f("plasma_beam.pal")}},
                {"Gravity Suit", {f("gravity_suit.gfx"), f("gravity_suit.pal")}},
                {"Space Jump", {f("space_jump.gfx"), f("space_jump.pal")}},
                {"Nothing", {f("nothing.gfx"), f("nothing.pal")}},
                {"Item Sphere", {f("item_sphere.gfx"), f("item_sphere.pal")}},
                {"Fully Powered Suit", {f("fully_powered_suit.gfx"), f("fully_powered_suit.pal")}},
                {"Metroid DNA", {f("metroid_dna.gfx"), s("sCommonTilesPal")}},
                {"AP Logo", {f("ap_logo.gfx"), f("ap_logo.pal")}},
                {"AP Progression", {f("ap_logo_progression.gfx"), f("ap_logo.pal")}},
                {"AP Useful", {f("ap_logo_useful.gfx"), f("ap_logo.pal")}},
                {"Spazer", {f("spazer_beam.gfx"), f("spazer_beam.pal")}},
                {"Grapple Beam", {f("grapple_beam.gfx"), f("grapple_beam.pal")}},
                {"Spring Ball", {f("spring_ball.gfx"), f("spring_ball.pal")}},
                {"X-Ray Scope", {f("xray_scope.gfx"), f("xray_scope.pal")}},
                {"Reserve Tank", {f("reserve_tank.gfx"), s("sCommonTilesPal")}},
                {"Wall Jump", {s("sRandoHiJumpGfx"), f("wall_jump.pal")}},
                {"Power Beam", {f("power_beam.gfx"), f("power_beam.pal")}},
                {"Spider Ball", {f("spider_ball.gfx"), f("spider_ball.pal")}},
            };
            auto sprite = [&](const std::string &name) {
                auto it = sprite_ptrs.find(name);
                if (it != sprite_ptrs.end()) return it->second;
                auto im = imports.find(name);
                if (im == imports.end()) fail("unknown Zero Mission sprite '" + name + "'");
                uint32_t g = im->second.first.file.empty() ? im->second.first.ptr : sprite_file(im->second.first.file);
                uint32_t p = im->second.second.file.empty() ? im->second.second.ptr : sprite_file(im->second.second.file);
                std::vector<uint8_t> v;
                put32(v, g);
                put32(v, p);
                uint32_t ptr = rom.append(v);
                sprite_ptrs[name] = ptr;
                return ptr;
            };
            auto lines = [](const std::string &m) {
                std::vector<std::string> out;  // str.splitlines() for \n-separated text
                size_t a = 0;
                while (a < m.size()) {
                    size_t b = m.find('\n', a);
                    if (b == std::string::npos) b = m.size();
                    out.push_back(m.substr(a, b - a));
                    a = b + 1;
                }
                return out;
            };
            // A location's 16-byte record in sPlacedItems: type, bits, sprite pair pointer, message
            // pointer (0: the base patch's), sound, acquisition id and whether the message is one line.
            auto entry = [&](int id, const ItemData &d, uint32_t sprite_ptr, uint32_t msg_ptr, int sound, bool one_line) {
                std::vector<uint8_t> v = {static_cast<uint8_t>(d.type), 0};
                put16(v, static_cast<uint32_t>(d.bits));
                put32(v, sprite_ptr);
                put32(v, msg_ptr);
                put16(v, static_cast<uint32_t>(sound));
                v.push_back(static_cast<uint8_t>(d.acquisition));
                v.push_back(one_line ? 1 : 0);
                rom.write(rom.addr("sPlacedItems", 16 * static_cast<uint32_t>(id)), v);
            };
            // The seed's placements; a QuadM stand-in carries its own 4-frame graphics and palette,
            // written once per distinct sprite. Locations the seed leaves out get "Nothing".
            std::vector<bool> placed(RC_COUNT, false);
            std::map<std::vector<uint8_t>, uint32_t> standin_ptrs;
            for (const PlacedItem &loc : in.locations) {
                if (loc.location_id < 0 || loc.location_id >= RC_COUNT) fail("invalid Zero Mission location id");
                const ItemData &d = item(loc.item);
                uint32_t sp;
                if (loc.custom_gfx.size() == 512 && loc.custom_pal.size() == 32) {   // QuadM stand-in, once per sprite
                    std::vector<uint8_t> key = loc.custom_gfx;
                    key.insert(key.end(), loc.custom_pal.begin(), loc.custom_pal.end());
                    auto it = standin_ptrs.find(key);
                    if (it == standin_ptrs.end()) {
                        std::vector<uint8_t> v;
                        put32(v, rom.append(loc.custom_gfx));
                        put32(v, rom.append(loc.custom_pal));
                        it = standin_ptrs.emplace(key, rom.append(v)).first;
                    }
                    sp = it->second;
                } else {
                    sp = sprite(loc.sprite.empty() ? d.sprite : loc.sprite);
                }
                std::optional<std::string> msg = loc.message;
                uint32_t mp = 0;
                bool one_line = true;
                if (!msg && d.message) msg = std::string(d.message);
                if (msg) {
                    auto ls = lines(*msg);
                    one_line = ls.size() <= 1;
                    mp = message(ls.size() > 0 ? ls[0] : "", ls.size() > 1 ? ls[1] : "");
                }
                int sound = loc.location_id == RUINS_TEST_LOCATION_ID ? 0x4A : d.sound;
                entry(loc.location_id, d, sp, mp, sound, one_line);
                placed[static_cast<size_t>(loc.location_id)] = true;
            }
            for (int i = 0; i < RC_COUNT; ++i) {
                if (placed[static_cast<size_t>(i)]) continue;
                const ItemData d = item("Nothing");
                uint32_t sp = sprite(d.sprite);
                entry(i, d, sp, message(d.message, ""), d.sound, true);
            }
        }

        // The start inventory record: energy, missile, super and power bomb tank counts, then the
        // beam, suit/misc and custom (wall jump, spring ball) bit fields.
        // write_start_inventory
        {
            int pickups[4] = {0, 0, 0, 0};
            int beams = 0, misc = 0, custom = 0;
            for (const auto &[name, value] : in.start_inventory) {
                const ItemData &d = item(name);
                if (value <= 0) continue;
                if (d.type == IT_BEAM) beams |= d.bits;
                else if (d.type == IT_MAJOR) misc |= d.bits;
                else if (d.type == IT_CUSTOM) custom |= d.bits;
                else if (d.type <= IT_POWER_BOMB_TANK) pickups[d.type - 1] = value;
            }
            std::vector<uint8_t> v = {static_cast<uint8_t>(pickups[0]), 0};
            put16(v, static_cast<uint32_t>(pickups[1]));
            for (int x : {pickups[2], pickups[3], beams, misc, custom}) v.push_back(static_cast<uint8_t>(x));
            rom.write(rom.addr("sRandoStartingInventory"), v);
        }

        write_item_clipdata_and_gfx(rom);
        patch_chozodia_spotlight(rom);
        fix_crateria_door_locks(rom);
        if (in.all_layout_patches) apply_layout_patches(rom);

        auto table = [&](const char *group) {
            return rom.read32(rom.addr(std::string("s") + group + "TextPointers") + 4 * LANGUAGE_ENGLISH);
        };

        // write_warp_to_start_cosmetics
        {
            auto names = rom.decompress_lzss(rom.addr("sMenuNamesEnglishGfx"));
            std::vector<uint8_t> edited = slice(names, 0, 0x20);
            auto warp = file("pause_screen/warp.gfx");
            edited.insert(edited.end(), warp.begin(), warp.end());
            auto rest = slice(names, 0x80, names.size());
            edited.insert(edited.end(), rest.begin(), rest.end());
            auto comp = lz10_compress(edited);
            if (comp.size() > names.size()) fail("warp menu graphics do not fit");
            rom.write(rom.addr("sMenuNamesEnglishGfx"), comp);
            const char *const lines[] = {"Warp to start?", "You will be returned to your starting",
                                         "location, and your progress will be", "reset to your last save."};
            std::vector<uint32_t> m[4];
            for (int k = 0; k < 4; ++k) {
                m[k] = text.encode(lines[k]);
                Text::center_align(m[k]);
            }
            std::vector<uint32_t> l1 = m[0], l2 = m[2];
            l1.push_back(Text::NEWLINE);
            l1.insert(l1.end(), m[1].begin(), m[1].end());
            l1.push_back(Text::TERMINATOR);
            l2.push_back(Text::NEWLINE);
            l2.insert(l2.end(), m[3].begin(), m[3].end());
            l2.push_back(Text::TERMINATOR);
            uint32_t p1 = rom.append(Text::bytes(l1)), p2 = rom.append(Text::bytes(l2));
            std::vector<uint8_t> v;
            put32(v, p1);
            put32(v, p2);
            rom.write(rom.addr(table("Message"), 4 * 36), v);
        }

        // write_text (Story group)
        {
            std::map<std::string, std::string> story = in.story_text;
            if (in.plasma_hint) story["Escape 2"] = plasma_hint_text(text, in.plasma_hint->first, in.plasma_hint->second);
            // upstream writes in the patch.json's order, which is Intro, then Escape 2
            const std::pair<const char *, int> indices[] = {{"Intro", 0}, {"Escape 1", 1}, {"Escape 2", 2}};
            for (const auto &[name, msg] : story)
                if (name != "Intro" && name != "Escape 1" && name != "Escape 2") fail("unknown story text " + name);
            for (const auto &idx : indices) {
                auto it = story.find(idx.first);
                if (it == story.end()) continue;
                const std::string &msg = it->second;
                auto enc = text.encode(msg);
                enc.push_back(Text::TERMINATOR);
                uint32_t p = rom.append(Text::bytes(enc));
                rom.write32(rom.addr(table("Story"), 4 * static_cast<uint32_t>(idx.second)), p);
            }
        }
        out = std::move(rom.data);
    } catch (const std::exception &e) {
        error = std::string("Zero Mission patch: ") + e.what();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- QuadM seed file -> patch input

namespace {

// The apworld's "match series" look-alikes (item_sprites.py compatible_games, sprite names from
// patcher/sprites.py): {AP game name: {item name: Zero Mission sprite name}}. Read from the pinned
// apworld, not copied. Empty when the files are missing.
// Parses two Python files with regexes: the Sprite enum (member = "value") and the
// compatible_games dict ("Game": { "Item": Sprite.MEMBER, ... }).
std::map<std::string, std::map<std::string, std::string>> read_compatible_sprites(const std::string &apworld) {
    std::map<std::string, std::map<std::string, std::string>> out;
    auto slurp = [](const std::string &path, std::string &text) {
        std::ifstream f(path, std::ios::binary);
        if (!f) return false;
        std::stringstream ss;
        ss << f.rdbuf();
        text = ss.str();
        return true;
    };
    std::string enums, table;
    if (apworld.empty() || !slurp(apworld + "/patcher/sprites.py", enums) || !slurp(apworld + "/item_sprites.py", table))
        return out;
    std::map<std::string, std::string> sprite_names;   // enum member -> value
    const std::regex member(R"re(^\s+(\w+)\s*=\s*"([^"]*)")re");
    const std::regex game_line(R"re(^    "([^"]+)":\s*\{)re"), item_line(R"re(^\s+"([^"]+)":\s*Sprite\.(\w+),?\s*$)re");
    std::istringstream es(enums);
    for (std::string line; std::getline(es, line);) {
        std::smatch m;
        if (std::regex_search(line, m, member)) sprite_names[m[1]] = m[2];
    }
    std::istringstream ts(table);
    bool in_table = false;
    std::string game;
    for (std::string line; std::getline(ts, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("compatible_games", 0) == 0) { in_table = true; continue; }
        if (!in_table) continue;
        if (line == "}") break;
        std::smatch m;
        if (std::regex_search(line, m, game_line)) { game = m[1]; continue; }
        if (!game.empty() && std::regex_match(line, m, item_line)) {
            auto it = sprite_names.find(m[2]);
            if (it != sprite_names.end()) out[game][m[1]] = it->second;
        }
    }
    return out;
}

}  // namespace

std::string offworld_sprite(const std::string &apworld, const std::string &owner, const std::string &item,
                            bool progression) {
    // QuadM's games as the apworld knows them. AM2R has no entry upstream; QuadM's own table
    // matches its items to the nearest Zero Mission sprite.
    static const std::map<std::string, std::string> ap_games = {{"m3", "Super Metroid"}, {"m4", "Metroid Fusion"}};
    static const std::map<std::string, std::string> am2r = {
        {"Bombs", "Bomb"}, {"Charge Beam", "Charge Beam"}, {"Energy Tank", "Energy Tank"},
        {"Gravity Suit", "Gravity Suit"}, {"Hi Jump", "Hi-Jump"}, {"Ice Beam", "Ice Beam"},
        {"Metroid", "Metroid DNA"}, {"Missile", "Missile Tank"}, {"Plasma Beam", "Plasma Beam"},
        {"Power Bomb", "Power Bomb Tank"}, {"Screw Attack", "Screw Attack"}, {"Space Jump", "Space Jump"},
        {"Spazer", "Spazer"}, {"Speed Booster", "Speed Booster"}, {"Spider Ball", "Spider Ball"},
        {"Spring Ball", "Spring Ball"}, {"Super Missile", "Super Missile Tank"}, {"Varia Suit", "Varia Suit"},
        {"Wave Beam", "Wave Beam"}, {"Morph Ball", "Morph Ball"}};
    if (owner == "m2") {
        auto it = am2r.find(item);
        if (it != am2r.end()) return it->second;
    } else if (auto g = ap_games.find(owner); g != ap_games.end()) {
        static std::map<std::string, std::map<std::string, std::map<std::string, std::string>>> cache;
        auto c = cache.find(apworld);
        if (c == cache.end()) c = cache.emplace(apworld, read_compatible_sprites(apworld)).first;
        auto gt = c->second.find(g->second);
        if (gt != c->second.end()) {
            auto it = gt->second.find(item);
            if (it != gt->second.end()) return it->second;
        }
    }
    return progression ? "AP Progression" : "AP Logo";   // the apworld's fallback (no "useful" tier in QuadM)
}

bool input_from_seed(const Json &seed, const Json &logic, PatchInput &in, std::string &error,
                     const std::string &apworld, const std::string &bank_dir) {
    const sprites::Bank bank(bank_dir);
    static const std::map<std::string, std::string> game_names = {
        {"m1", "Zero Mission"}, {"m2", "AM2R"}, {"m3", "Super Metroid"}, {"m4", "Fusion"}};
    const Json &game = seed["games"]["m1"];
    if (!game.is_object()) {
        error = "the seed has no Zero Mission entry";
        return false;
    }
    const std::string seed_name = seed["seed"].as_string();
    in = PatchInput();
    in.player_name = "QuadM";
    in.seed_name = seed_name;
    const Json &locs = logic["locations"];
    bool randomized = !game["randomized"].is_bool() || game["randomized"].as_bool();
    if (randomized) {
        for (const auto &[name, p] : game["placements"].members()) {
            const Json &loc = locs[name];
            if (!loc["id"].is_number()) {
                error = "unknown Zero Mission location '" + name + "'";
                return false;
            }
            PlacedItem pi;
            pi.location_id = loc["id"].as_int();
            const std::string owner = p["game"].as_string(), item_name = p["item"].as_string();
            if (owner == "m1") {
                pi.item = item_name;
            } else if (owner == "none") {   // a shared majors check that holds nothing: ZM's own
                pi.item = "Nothing";          // Nothing item (DECISIONS.md #41)
            } else {  // another game's item: its look-alike sprite, its labeled name as the text
                pi.item = "Nothing";
                pi.sprite = offworld_sprite(apworld, owner, item_name, p["progression"].is_bool() && p["progression"].as_bool());
                pi.message = labeled_item_name(owner, item_name);
                // the item's own sprite from the bank, converted (DECISIONS.md #31, #32); the
                // look-alike or AP logo above only without one
                if (bank.has(owner, item_name)) {
                    sprites::Sprite spr;
                    std::string why;
                    if (bank.get(owner, item_name, spr, why))
                        sprites::encode_gba(sprites::resample(spr, 4), pi.custom_gfx, pi.custom_pal);
                }
            }
            in.locations.push_back(pi);
        }
    } else {
        // vanilla game: every location keeps its own item. Never needed: Zero Mission is randomized
        // whenever the writers run (Vanilla mode plays the original ROMs; DECISIONS.md #53).
        error = "the Zero Mission writer only writes a randomized Zero Mission";
        return false;
    }
    bool plasma_at_start = false;
    for (const Json &it : logic["start"]["inventory"].items()) {
        in.start_inventory[it.as_string()] = 1;
        if (it.as_string() == "Plasma Beam") plasma_at_start = true;
    }
    // the goal the logic was made for (DECISIONS.md #48): patch.py's GOAL_TO_CONFIG_NAME and goal_texts
    const std::string goal = logic["source"]["options"]["goal"].is_string() ? logic["source"]["options"]["goal"].as_string()
                                                                            : "mecha_ridley";
    if (goal == "bosses") {
        in.config.goal = "bosses";
    } else if (goal != "mecha_ridley") {
        error = "unsupported Zero Mission goal '" + goal + "'";
        return false;
    }
    std::string world_version = game["logic"]["world_version"].as_string();
    in.story_text["Intro"] = "QuadM " + seed_name + "\nZero Mission\nQuadM " + seed["quadm_version"].as_string() +
                             " / World version: " + world_version + "\n\nYOUR MISSION: " +
                             (goal == "bosses" ? "Exterminate all Metroid\norganisms and defeat Mother Brain."
                                               : "Infiltrate and destroy\nthe Space Pirates' mother ship.");
    // Plasma Beam hint (on by default upstream): where the m1 Plasma Beam was placed
    if (!plasma_at_start) {
        for (const auto &[tag, g] : seed["games"].members()) {
            for (const auto &[name, p] : g["placements"].members()) {
                if (p["game"].as_string() != "m1" || p["item"].as_string() != "Plasma Beam") continue;
                if (tag == "m1") {
                    in.plasma_hint = std::make_pair(locs[name]["region"].as_string(), std::string());
                } else {
                    auto gn = game_names.find(tag);
                    in.plasma_hint = std::make_pair("at " + name, " in " + (gn == game_names.end() ? tag : gn->second));
                }
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------- the client's side (hub delivery)

bool client_item(const std::string &name, ClientItem &out) {
    for (const auto &[n, d] : item_table())
        if (n == name) {
            out.type = d.type;
            out.acquisition = d.acquisition;
            out.bits = d.bits;
            out.sound = d.sound;
            return true;
        }
    return false;
}

// (mzm_patch.h) The character map and widths are loaded once per data folder and kept for
// later messages.
std::vector<uint8_t> item_message_bytes(const std::string &data_dir, const std::string &first, const std::string &second,
                                        std::string &error) {
    static std::string loaded;
    static Text text;
    try {
        if (loaded != data_dir) {
            text = Text();
            text.load(data_dir + "/charmap.txt");
            load_widths(data_dir + "/../text.py");
            loaded = data_dir;
        }
        return Text::bytes(text.item_message(first, second));
    } catch (const std::exception &e) {
        loaded.clear();
        error = std::string("Zero Mission message: ") + e.what();
        return {};
    }
}

bool ram_symbols(const std::string &data_dir, std::map<std::string, uint32_t> &out, std::string &error) {
    Json syms;
    if (!read_json_file(data_dir + "/extracted_symbols.json", syms, error)) return false;
    out.clear();
    for (const char *sec : {"ewram", "iwram"})
        for (const auto &[name, v] : syms[sec].members()) out[name] = static_cast<uint32_t>(v.as_number());
    return true;
}

}  // namespace quadm::mzm
