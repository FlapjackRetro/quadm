// SPDX-License-Identifier: GPL-3.0-or-later
// Port of the MARS patcher for Metroid Fusion (mars_patcher 0.18.1 as bundled in the Fusion
// apworld; MetroidAdvRandomizerSystem, GPL-3.0). Section comments name the upstream module.
#include "mf_patch.h"
#include "seed.h"
#include "sprites.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace quadm::mf {

namespace {

// Every error in the writer throws; patch_mf catches it and reports the message.
[[noreturn]] void fail(const std::string &msg) { throw std::runtime_error(msg); }

// Whole file as bytes, or fail.
std::vector<uint8_t> read_file(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) fail("cannot read " + path);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

std::string read_text(const std::string &path) {
    auto v = read_file(path);
    return std::string(v.begin(), v.end());
}

// Code points of a UTF-8 string (lenient: assumes well-formed input, as Python's str does).
std::vector<uint32_t> utf8(const std::string &s) {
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

// Standard CRC-32 (zlib's polynomial, reflected), as BPS files use; the table is built once.
uint32_t crc32(const uint8_t *data, size_t size) {
    static uint32_t table[256];
    static bool init = false;
    if (!init) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        init = true;
    }
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < size; ++i) c = table[(c ^ data[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// GBA cartridge space starts at 0x08000000: ROM pointers are file offsets plus this.
constexpr uint32_t ROM_OFFSET = 0x8000000;

// ---------------------------------------------------------------- rom.py

// The ROM being patched, with rom.py's helpers: little-endian reads and writes, pointers
// (file offset + ROM_OFFSET), and MARS's free-space allocator. New data goes into the
// 128 KB reserved at 0x7D0000 (PATCHER_FREE_SPACE_ADDR), or into a hole left where data
// was repointed away from (free_spaces, first fit, kept in insertion order like the
// Python dict, so allocations land exactly where MARS's would).
class Rom {
public:
    std::vector<uint8_t> data;
    uint32_t free_space_addr = 0x7D0000;                     // PATCHER_FREE_SPACE_ADDR
    static constexpr uint32_t FREE_SPACE_END = 0x7D0000 + 0x20000;
    std::vector<std::pair<uint32_t, uint32_t>> free_spaces;  // insertion-ordered dict

    uint32_t read8(uint32_t a) const { return data.at(a); }
    uint32_t read16(uint32_t a) const { return data.at(a) | (data.at(a + 1) << 8); }
    uint32_t read32(uint32_t a) const {
        return data.at(a) | (data.at(a + 1) << 8) | (data.at(a + 2) << 16) | (static_cast<uint32_t>(data.at(a + 3)) << 24);
    }
    uint32_t read_ptr(uint32_t a) const {
        uint32_t v = read32(a);
        if (v < ROM_OFFSET) fail("invalid pointer");
        return v - ROM_OFFSET;
    }
    void write8(uint32_t a, uint32_t v) { data.at(a) = static_cast<uint8_t>(v & 0xFF); }
    void write16(uint32_t a, uint32_t v) {
        write8(a, v);
        write8(a + 1, (v >> 8) & 0xFF);
    }
    void write32(uint32_t a, uint32_t v) {
        for (int i = 0; i < 4; ++i) write8(a + static_cast<uint32_t>(i), (v >> (8 * i)) & 0xFF);
    }
    void write_ptr(uint32_t a, uint32_t v) {
        if (v >= ROM_OFFSET) fail("pointer too large");
        write32(a, v + ROM_OFFSET);
    }
    void write_bytes(uint32_t a, const std::vector<uint8_t> &v) {
        if (a + v.size() > data.size()) fail("write past the end of the ROM");
        std::copy(v.begin(), v.end(), data.begin() + a);
    }
    std::vector<uint8_t> read_bytes(uint32_t a, size_t n) const {
        return std::vector<uint8_t>(data.begin() + a, data.begin() + static_cast<long>(a + n));
    }
    static uint32_t align4(uint32_t n) { return n % 4 ? n + 4 - n % 4 : n; }
    // `size` bytes: the first freed hole big enough (its 4-aligned remainder stays free),
    // else the next 4-aligned bytes of the reserved region.
    uint32_t reserve_free_space(uint32_t size) {
        for (size_t i = 0; i < free_spaces.size(); ++i) {
            if (size <= free_spaces[i].second) {
                auto [addr, fsize] = free_spaces[i];
                free_spaces.erase(free_spaces.begin() + static_cast<long>(i));
                uint32_t faddr = align4(addr + size);
                int64_t rest = static_cast<int64_t>(fsize) - (faddr - addr);
                if (rest >= 4) set_free(faddr, static_cast<uint32_t>(rest));
                return addr;
            }
        }
        free_space_addr = align4(free_space_addr);
        uint32_t a = free_space_addr;
        free_space_addr += size;
        if (free_space_addr > FREE_SPACE_END) fail("ran out of reserved free space");
        return a;
    }
    void set_free(uint32_t addr, uint32_t size) {  // dict assignment: replace in place, else append
        for (auto &e : free_spaces)
            if (e.first == addr) {
                e.second = size;
                return;
            }
        free_spaces.emplace_back(addr, size);
    }
    // Writes `v` over the data at `addr` (prev_size bytes long) if it fits; otherwise writes it
    // to free space, points every pointer in `pointers` at the new copy and frees the old
    // place. Each pointer must point at `addr` already, a check against moved data.
    uint32_t write_repointable_data(uint32_t addr, uint32_t prev_size, const std::vector<uint8_t> &v,
                                    const std::vector<uint32_t> &pointers) {
        for (uint32_t p : pointers)
            if (read_ptr(p) != addr) fail("pointer does not point to the data being repointed");
        uint32_t wa = addr;
        if (v.size() > prev_size) {
            wa = reserve_free_space(static_cast<uint32_t>(v.size()));
            for (uint32_t p : pointers) write_ptr(p, wa);
            uint32_t faddr = align4(addr);
            set_free(faddr, prev_size - (faddr - addr));
        }
        write_bytes(wa, v);
        return wa;
    }
    // New data in free space, with `pointers` pointed at it.
    uint32_t write_data_with_pointers(const std::vector<uint8_t> &v, const std::vector<uint32_t> &pointers) {
        uint32_t a = reserve_free_space(static_cast<uint32_t>(v.size()));
        for (uint32_t p : pointers) write_ptr(p, a);
        write_bytes(a, v);
        return a;
    }
};

// ReservedPointersMF: RANDO_POINTERS_ADDR + 4 * index
// MARS's assembly reads its settings through a table of pointers at 0x7FF000 (one word each).
enum Reserved : uint32_t {
    MINOR_LOCS_TABLE_ADDR = 0, MINOR_LOCS_ARRAY_ADDR, MAJOR_LOCS_POINTER_ADDR, TANK_INC_ADDR, METROID_PARAMETERS_ADDR,
    STARTING_LOCATION_ADDR, CREDITS_PARAMETERS_ADDR, HINT_SECURITY_LEVELS_ADDR, ENVIRONMENTAL_HAZARD_DAMAGE_ADDR,
    MISSILE_LIMIT_ADDR, ROOM_NAMES_TABLE_ADDR, REVEAL_HIDDEN_TILES_ADDR, TITLE_SCREEN_TEXT_POINTERS_POINTER_ADDR,
    DEFAULT_STEREO_FLAG_POINTER_ADDR, INSTANT_MORPH_FLAG_POINTER_ADDR, USE_ALTERNATIVE_HUD_DISPLAY,
    GADORA_BEAMS_TABLE_POINTER, ZAZABI_ADDITIONAL_DELAY_POINTER, YAKUZA_ROUNDS_POINTER,
    USE_TOGGLE_FOR_SECONDARY_WEAPON_SELECTION,
};
constexpr uint32_t reserved(Reserved r) { return 0x7FF000 + 4 * static_cast<uint32_t>(r); }

// Addresses of the vanilla game's tables (North American ROM).
// game_data.py, Fusion (U)
constexpr uint32_t AREA_ROOM_ENTRY_PTRS = 0x79B8BC;
constexpr uint32_t TILESET_ENTRIES = 0x3BF888;
constexpr uint32_t AREA_DOORS_PTRS = 0x79B894;
constexpr uint32_t AREA_CONNECTIONS = 0x3C8B90;
constexpr uint32_t AREA_CONNECTIONS_COUNT = 0x22;
constexpr uint32_t SPRITESET_PTRS = 0x79ADD8;
constexpr uint32_t CHARACTER_WIDTHS = 0x576234;
constexpr uint32_t MINIMAP_PTRS = 0x79BE5C;
constexpr uint32_t FILE_SCREEN_TEXT_PTRS = 0x79EC68;
constexpr uint32_t NAVIGATION_TEXT_PTRS = 0x79C0F0;
constexpr uint32_t MESSAGE_TABLE_LOOKUP_ADDR = 0x79CDF4;
constexpr int FIRST_CUSTOM_MESSAGE_ID = 0x39;
constexpr int LANGUAGE_COUNT = 7;  // text.Language: JAPANESE_KANJI .. SPANISH
constexpr int LANG_ENGLISH = 2;

// ---------------------------------------------------------------- patching.py

// Applies a BPS patch (MARS's base patch: its assembly and data) to the vanilla ROM.
// BPS: "BPS1", varint source/target/metadata sizes, then commands (varint: length - 1 << 2 |
// action): 0 copy from the source at the same offset, 1 literal bytes from the patch,
// 2 copy from a moving source offset, 3 copy from a moving target offset (relative,
// signed by the low bit). A footer holds the CRC-32s of source, target and patch. Error
// messages match MARS's (a wrong or already patched ROM is told apart).
std::vector<uint8_t> bps_apply(const std::vector<uint8_t> &patch, const std::vector<uint8_t> &source) {
    size_t idx = 0;
    auto read8 = [&]() -> uint32_t {
        if (idx >= patch.size()) fail("Invalid BPS file");
        return patch[idx++];
    };
    auto read32 = [&](size_t i) {
        return patch[i] | (patch[i + 1] << 8) | (patch[i + 2] << 16) | (static_cast<uint32_t>(patch[i + 3]) << 24);
    };
    auto decode = [&]() {
        uint64_t num = 0, shift = 1;
        while (true) {
            uint32_t x = read8();
            num += (x & 0x7F) * shift;
            if (x & 0x80) return num;
            shift <<= 7;
            num += shift;
        }
    };
    if (patch.size() < 4 || std::memcmp(patch.data(), "BPS1", 4) != 0) fail("Invalid BPS file");
    idx = 4;
    uint64_t source_size = decode(), target_size = decode(), metadata_size = decode();
    idx += static_cast<size_t>(metadata_size);
    if (patch.size() < idx + 12) fail("Invalid BPS file");
    size_t footer = patch.size() - 12;
    uint32_t src_crc = read32(footer), tgt_crc = read32(footer + 4), patch_crc = read32(footer + 8);
    if (crc32(patch.data(), patch.size() - 4) != patch_crc) fail("Invalid BPS file");
    uint32_t src_actual = crc32(source.data(), source.size());
    if (source_size != source.size() || src_crc != src_actual) {
        if (source.size() == target_size && src_actual == tgt_crc) fail("File already patched");
        fail("Invalid source file (is this the North American Metroid Fusion?)");
    }
    std::vector<uint8_t> target;
    target.reserve(static_cast<size_t>(target_size));
    uint64_t out = 0;
    int64_t source_off = 0, target_off = 0;
    while (idx < footer) {
        uint64_t num = decode();
        uint64_t length = (num >> 2) + 1;
        if (out + length > target_size) fail("Invalid BPS file");
        switch (num & 3) {
        case 0:
            for (uint64_t k = 0; k < length; ++k) target.push_back(source.at(static_cast<size_t>(out++)));
            break;
        case 1:
            for (uint64_t k = 0; k < length; ++k, ++out) target.push_back(static_cast<uint8_t>(read8()));
            break;
        case 2: {
            uint64_t off = decode();
            source_off += (off & 1 ? -1 : 1) * static_cast<int64_t>(off >> 1);
            for (uint64_t k = 0; k < length; ++k, ++out) target.push_back(source.at(static_cast<size_t>(source_off++)));
            break;
        }
        default: {
            uint64_t off = decode();
            target_off += (off & 1 ? -1 : 1) * static_cast<int64_t>(off >> 1);
            for (uint64_t k = 0; k < length; ++k, ++out) target.push_back(target.at(static_cast<size_t>(target_off++)));
            break;
        }
        }
    }
    if (idx > footer) fail("Invalid BPS file");
    if (crc32(target.data(), target.size()) != tgt_crc) fail("Invalid BPS file");
    return target;
}

// Applies an IPS patch in place: "PATCH", then records (3-byte offset, 2-byte size, data;
// size 0 means an RLE record: 2-byte count and one byte), until "EOF".
void ips_apply(const std::vector<uint8_t> &p, std::vector<uint8_t> &t) {
    if (p.size() < 8 || std::memcmp(p.data(), "PATCH", 5) != 0) fail("Invalid IPS file");
    size_t idx = 5;
    while (idx + 2 < p.size()) {
        if (std::memcmp(&p[idx], "EOF", 3) == 0) return;
        size_t addr = (p[idx] << 16) | (p[idx + 1] << 8) | p[idx + 2];
        idx += 3;
        if (idx + 1 >= p.size()) fail("Abrupt end to IPS file");
        size_t size = (p[idx] << 8) | p[idx + 1];
        idx += 2;
        if (size == 0) {
            if (idx + 1 >= p.size()) fail("Abrupt end to IPS file");
            size_t rle = (p[idx] << 8) | p[idx + 1];
            if (addr + rle > t.size()) fail("IPS patch past end of file");
            idx += 2;
            if (idx >= p.size()) fail("Abrupt end to IPS file");
            uint8_t b = p[idx++];
            std::fill(t.begin() + static_cast<long>(addr), t.begin() + static_cast<long>(addr + rle), b);
        } else {
            if (idx + size > p.size()) fail("Abrupt end to IPS file");
            if (addr + size > t.size()) fail("IPS patch past end of file");
            std::copy(p.begin() + static_cast<long>(idx), p.begin() + static_cast<long>(idx + size), t.begin() + static_cast<long>(addr));
            idx += size;
        }
    }
    fail("Improperly terminated IPS file");
}

// ---------------------------------------------------------------- compress.py

// Fusion's RLE format (compress.py): two passes, the even bytes then the odd ones. Each
// pass starts with its count width (1 or 2 bytes), then runs: a count with the top bit set
// repeats the next byte, without it copies that many bytes, 0 ends the pass. Returns the
// data and how many input bytes were read.
std::pair<std::vector<uint8_t>, size_t> decomp_rle(const std::vector<uint8_t> &in, size_t idx) {
    size_t start = idx;
    std::vector<uint8_t> passes;
    size_t half = 0;
    for (int p = 0; p < 2; ++p) {
        if (p == 1) half = passes.size();
        uint32_t num_bytes = in.at(idx++);
        while (true) {
            uint32_t amount, compare;
            if (num_bytes == 1) {
                amount = in.at(idx);
                compare = 0x80;
            } else {
                amount = (in.at(idx) << 8) | in.at(idx + 1);
                compare = 0x8000;
            }
            idx += num_bytes;
            if (amount == 0) break;
            if (amount & compare) {
                amount %= compare;
                uint8_t v = in.at(idx++);
                passes.insert(passes.end(), amount, v);
            } else {
                for (uint32_t k = 0; k < amount; ++k) passes.push_back(in.at(idx++));
            }
        }
    }
    if (passes.size() != half * 2) fail("RLE passes are not equal length");
    std::vector<uint8_t> out(passes.size());
    for (size_t i = 0; i < half; ++i) {
        out[i * 2] = passes[i];
        out[i * 2 + 1] = passes[half + i];
    }
    return {out, idx - start};
}

// GBA BIOS LZ77 (type 0x10): 3-byte decompressed size, then groups of 8 items behind a
// flag byte (MSB first); flag 0 is a literal byte, 1 a back-reference (4 bits length - 3,
// 12 bits distance - 1). Returns the data and how many input bytes were read.
std::pair<std::vector<uint8_t>, size_t> decomp_lz77(const std::vector<uint8_t> &in, size_t idx) {
    if (in.at(idx) != 0x10) fail("Missing 0x10 flag");
    int64_t remain = in.at(idx + 1) | (in.at(idx + 2) << 8) | (in.at(idx + 3) << 16);
    std::vector<uint8_t> out(static_cast<size_t>(remain), 0);
    if (remain == 0) fail("Invalid data size");
    size_t start = idx, dst = 0;
    idx += 4;
    while (true) {
        uint32_t cflag = in.at(idx++);
        for (int k = 0; k < 8; ++k) {
            if ((cflag & 0x80) == 0) {
                out.at(dst++) = in.at(idx++);
                remain -= 1;
            } else {
                size_t amount = (in.at(idx) >> 4) + 3;
                size_t window = ((in.at(idx) & 0xF) << 8) + in.at(idx + 1) + 1;
                idx += 2;
                remain -= static_cast<int64_t>(amount);
                for (size_t c = 0; c < amount; ++c, ++dst) out.at(dst) = out.at(dst - window);
            }
            if (remain <= 0) {
                if (remain < 0) fail("Too many bytes copied at end");
                return {out, idx - start};
            }
            cflag = (cflag << 1) & 0xFFFFFFFFu;
        }
    }
}

}  // namespace

// The inverse of decomp_rle, as compress.py writes it: for each pass (even, odd bytes)
// both count widths are tried and the shorter output kept. Runs of 3+ (4+ with 2-byte
// counts) become repeats; everything else is gathered into literal blocks.
std::vector<uint8_t> rle_compress(const std::vector<uint8_t> &in) {
    auto write_len = [](std::vector<uint8_t> &arr, uint32_t v, int size) {
        if (size == 0) arr.push_back(static_cast<uint8_t>(v));
        else {
            arr.push_back(static_cast<uint8_t>(v >> 8));
            arr.push_back(static_cast<uint8_t>(v & 0xFF));
        }
    };
    std::vector<uint8_t> output;
    for (size_t p = 0; p < 2; ++p) {
        std::vector<uint8_t> values;
        std::vector<uint32_t> counts;
        uint8_t prev = in.at(p);
        values.push_back(prev);
        uint32_t count = 1;
        for (size_t i = p + 2; i < in.size(); i += 2) {
            uint8_t v = in[i];
            if (v == prev) ++count;
            else {
                values.push_back(v);
                counts.push_back(count);
                prev = v;
                count = 1;
            }
        }
        counts.push_back(count);
        std::optional<std::vector<uint8_t>> shortest;
        for (int r = 0; r < 2; ++r) {
            std::vector<uint8_t> temp, unique;
            uint32_t min_run = 3 + static_cast<uint32_t>(r);
            uint32_t flag = 0x80u << (8 * r);
            uint32_t max_run = flag - 1;
            auto add_unique = [&]() {
                write_len(temp, static_cast<uint32_t>(unique.size()), r);
                temp.insert(temp.end(), unique.begin(), unique.end());
                unique.clear();
            };
            temp.push_back(static_cast<uint8_t>(r + 1));
            for (size_t i = 0; i < values.size(); ++i) {
                uint32_t c = counts[i];
                if (c >= min_run) {
                    if (!unique.empty()) add_unique();
                    while (c > 0) {
                        uint32_t cur = std::min(c, max_run);
                        write_len(temp, cur + flag, r);
                        temp.push_back(values[i]);
                        c -= cur;
                    }
                } else {
                    if (unique.size() + c > max_run) add_unique();
                    unique.insert(unique.end(), c, values[i]);
                }
            }
            if (!unique.empty()) add_unique();
            temp.push_back(0);
            if (r == 1) temp.push_back(0);
            if (!shortest || temp.size() < shortest->size()) shortest = temp;
        }
        output.insert(output.end(), shortest->begin(), shortest->end());
    }
    return output;
}

// BIOS LZ77, matching compress.py byte for byte: the longest earlier match (3-18 bytes,
// within 4096 bytes) is found per position through a table of the 3-byte sequences seen,
// checking at most the 64 most recent; then matches are taken greedily.
std::vector<uint8_t> lz77_compress(const std::vector<uint8_t> &in) {
    const int64_t MAX_MATCH = 18, MAX_WINDOW = 4096, MAX_CHECKS = 64;
    int64_t length = static_cast<int64_t>(in.size());
    // _find_longest_matches
    std::unordered_map<uint32_t, std::vector<int64_t>> triplets;
    std::unordered_map<int64_t, std::pair<int64_t, int64_t>> longest;
    for (int64_t i = 0; i < length - 2; ++i) {
        uint32_t trip = in[static_cast<size_t>(i)] | (in[static_cast<size_t>(i + 1)] << 8) | (in[static_cast<size_t>(i + 2)] << 16);
        auto it = triplets.find(trip);
        if (it == triplets.end()) {
            triplets[trip] = {i};
            continue;
        }
        std::vector<int64_t> &indexes = it->second;
        int64_t window_start = std::max<int64_t>(i - MAX_WINDOW, 0);
        int64_t max_size = std::min<int64_t>(MAX_MATCH, length - i);
        int64_t longest_len = 0, longest_idx = -1;
        int64_t j = static_cast<int64_t>(indexes.size()) - 1;
        if (indexes[static_cast<size_t>(j)] >= i - 1) --j;
        int64_t stop = std::max<int64_t>(j - MAX_CHECKS, -1);
        for (; j > stop; --j) {
            int64_t idx = indexes[static_cast<size_t>(j)];
            if (idx < window_start) break;
            if (longest_len > 0 && in[static_cast<size_t>(idx + longest_len)] != in[static_cast<size_t>(i + longest_len)]) continue;
            int64_t ml = 3;
            while (ml < max_size && in[static_cast<size_t>(idx + ml)] == in[static_cast<size_t>(i + ml)]) ++ml;
            if (ml > longest_len) {
                longest_len = ml;
                longest_idx = idx;
                if (longest_len == max_size) break;
            }
        }
        indexes.push_back(i);
        if (longest_len >= 3) longest[i] = {longest_idx, longest_len};
    }
    std::vector<uint8_t> out = {0x10, static_cast<uint8_t>(length & 0xFF), static_cast<uint8_t>((length >> 8) & 0xFF),
                                static_cast<uint8_t>(length >> 16)};
    int64_t idx = 0;
    while (idx < length) {
        size_t flag = out.size();
        out.push_back(0);
        for (int i = 0; i < 8; ++i) {
            auto it = longest.find(idx);
            if (it != longest.end()) {
                int64_t off = idx - it->second.first - 1;
                out.push_back(static_cast<uint8_t>(((it->second.second - 3) << 4) | (off >> 8)));
                out.push_back(static_cast<uint8_t>(off & 0xFF));
                out[flag] |= static_cast<uint8_t>(0x80 >> i);
                idx += it->second.second;
            } else {
                out.push_back(in[static_cast<size_t>(idx)]);
                ++idx;
            }
            if (idx >= length) return out;
        }
    }
    fail("LZ77 compression error");
}

namespace {

// ---------------------------------------------------------------- room_entry.py, tileset.py, tilemap.py

// One of a room's block layers (BG1, BG2 or clipdata): width and height bytes, then the
// 16-bit blocks RLE-compressed. set() changes a block; write() recompresses and writes it
// back, repointing the room entry if it grew.
struct BlockLayer {
    Rom &rom;
    uint32_t pointer;
    int width, height;
    std::vector<uint8_t> block;
    uint32_t data_size;
    BlockLayer(Rom &r, uint32_t ptr) : rom(r), pointer(ptr) {
        uint32_t addr = rom.read_ptr(ptr);
        width = static_cast<int>(rom.read8(addr));
        height = static_cast<int>(rom.read8(addr + 1));
        auto [d, comp] = decomp_rle(rom.data, addr + 2);
        block = std::move(d);
        data_size = static_cast<uint32_t>(comp + 2);
    }
    void set(int x, int y, uint32_t v) {
        size_t i = static_cast<size_t>((y * width + x) * 2);
        if (i >= block.size()) fail("block coordinate out of bounds");
        block[i] = v & 0xFF;
        block[i + 1] = static_cast<uint8_t>(v >> 8);
    }
    void write() {
        std::vector<uint8_t> d = {static_cast<uint8_t>(width), static_cast<uint8_t>(height)};
        auto c = rle_compress(block);
        d.insert(d.end(), c.begin(), c.end());
        uint32_t addr = rom.read_ptr(pointer);
        rom.write_repointable_data(addr, data_size, d, {pointer});
        data_size = static_cast<uint32_t>(d.size());
    }
};

// A room's 0x3C-byte entry in its area's room table: tileset, layer pointers and the
// default sprite layout and spriteset (room_entry.py).
struct RoomEntry {
    Rom &rom;
    uint32_t addr;
    RoomEntry(Rom &r, int area, int room)
        : rom(r), addr(r.read_ptr(AREA_ROOM_ENTRY_PTRS + 4 * static_cast<uint32_t>(area)) + 0x3C * static_cast<uint32_t>(room)) {}
    uint32_t bg1_ptr() const { return addr + 0xC; }
    uint32_t bg2_ptr() const { return addr + 0x10; }
    uint32_t clip_ptr() const { return addr + 0x14; }
    uint32_t tileset() const { return rom.read8(addr); }
    uint32_t default_sprite_layout_addr() const { return rom.read_ptr(addr + 0x20); }
    uint32_t default_spriteset() const { return rom.read8(addr + 0x24); }
};

// An LZ77-compressed 32-wide tilemap (here the minimaps): entries are tile | palette << 12,
// with 0x400 / 0x800 for horizontal / vertical flip.
struct Tilemap {  // TilemapType.MISC (minimaps)
    Rom &rom;
    uint32_t pointer;
    std::vector<uint16_t> data;
    uint32_t data_size;
    Tilemap(Rom &r, uint32_t ptr) : rom(r), pointer(ptr) {
        auto [d, size] = decomp_lz77(rom.data, rom.read_ptr(ptr));
        if (d.size() % 2) fail("tilemap length is odd");
        for (size_t i = 0; i < d.size(); i += 2) data.push_back(static_cast<uint16_t>(d[i] | (d[i + 1] << 8)));
        data_size = static_cast<uint32_t>(size);
    }
    static Tilemap minimap(Rom &r, int id) { return Tilemap(r, MINIMAP_PTRS + 4 * static_cast<uint32_t>(id)); }
    void set(int x, int y, uint32_t tile, uint32_t palette, bool hflip = false, bool vflip = false) {
        size_t idx = static_cast<size_t>(y * 32 + x);
        if (idx >= data.size()) fail("tile coordinate not within tilemap");
        uint32_t v = tile | (palette << 12);
        if (hflip) v |= 0x400;
        if (vflip) v |= 0x800;
        data[idx] = static_cast<uint16_t>(v);
    }
    void write() {
        std::vector<uint8_t> bytes;
        for (uint16_t v : data) {
            bytes.push_back(v & 0xFF);
            bytes.push_back(static_cast<uint8_t>(v >> 8));
        }
        auto c = lz77_compress(bytes);
        uint32_t addr = rom.read_ptr(pointer);
        rom.write_repointable_data(addr, data_size, c, {pointer});
    }
};

bool truthy(const Json &v) {  // Python bool(): base_minimap_edits.json writes h_flip as the string "True"
    if (v.is_bool()) return v.as_bool();
    if (v.is_number()) return v.as_number() != 0;
    if (v.is_string()) return !v.as_string().empty();
    if (v.is_array() || v.is_object()) return v.size() > 0;
    return false;
}

// MARS's minimap fixes (base_minimap_edits.json and the patch's own): {map id: [{x, y,
// tile, palette, h_flip, v_flip}]}, each map rewritten once.
void apply_minimap_edits(Rom &rom, const Json &edits) {
    for (const auto &[map_id, changes] : edits.members()) {
        Tilemap m = Tilemap::minimap(rom, std::stoi(map_id));
        for (const Json &c : changes.items())
            m.set(c["x"].as_int(), c["y"].as_int(), static_cast<uint32_t>(c["tile"].as_int()),
                  static_cast<uint32_t>(c["palette"].as_int()), truthy(c["h_flip"]), truthy(c["v_flip"]));
        m.write();
    }
}

// ---------------------------------------------------------------- text.py

// Fusion's text is 16-bit values: characters below 0x8000 (widths in a ROM table), control
// codes above it. SPACE_TAG + n is a space n pixels wide; NEXT starts a new text box,
// NEWLINE a new line, END ends the string; ADAM / SAMUS / FEDERATION switch the speaker.
constexpr uint32_t SPACE_CHAR = 0x40, SPACE_TAG = 0x8000, NEXT = 0xFD00, NEWLINE = 0xFE00, END = 0xFF00;
constexpr uint32_t ADAM = 0xE200, SAMUS = 0xE201, FEDERATION = 0xE202;
constexpr int MAX_LINE_WIDTH = 224;
constexpr int MAX_CONTINUOUS_LINES = 2;
// How text.py wraps a message: one line only, at most two lines (a pickup message), or
// any length in boxes of two lines (continuous).
enum class MessageType { ONE_LINE, TWO_LINE, CONTINUOUS };

// MARS's text encoder (text.py): turns a UTF-8 string with [MARKUP] tags into Fusion's
// 16-bit text, word-wrapping to the pixel width with the ROM's character widths.
struct Text {
    std::unordered_map<std::string, uint32_t> char_map;  // UTF-8 key -> value

    // The North American character map from char_map_mf.json (character or [TAG] -> value).
    void load(const std::string &path) {
        Json sections = Json::parse(read_text(path));
        for (const Json &sec : sections.items()) {
            bool us = false;
            for (const Json &r : sec["regions"].items())
                if (r.as_string() == "U") us = true;
            if (!us) continue;
            for (const auto &[k, v] : sec["chars"].members()) char_map[k] = static_cast<uint32_t>(v.as_int());
        }
        char_map["\n"] = NEWLINE;
    }
    static std::string cp_to_utf8(uint32_t cp) {
        std::string s;
        if (cp < 0x80) s += static_cast<char>(cp);
        else if (cp < 0x800) {
            s += static_cast<char>(0xC0 | (cp >> 6));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            s += static_cast<char>(0xE0 | (cp >> 12));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            s += static_cast<char>(0xF0 | (cp >> 18));
            s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            s += static_cast<char>(0x80 | (cp & 0x3F));
        }
        return s;
    }
    // A character's value; unknown characters become '?'.
    uint32_t lookup(uint32_t cp) const {
        auto it = char_map.find(cp_to_utf8(cp));
        return it == char_map.end() ? char_map.at("?") : it->second;
    }
    // Pixel width of a value: control codes are 0, characters come from the ROM's width table.
    static int width(const Rom &rom, uint32_t v) {
        if (v >= 0x8000) return 0;
        if (v < 0x4A0) return static_cast<int>(rom.read8(CHARACTER_WIDTHS + v));
        return 10;
    }
    // A tag with a value, e.g. [COLOR=3] or [WAIT=20]: the control code with the value (hex)
    // in its low bits; is_value false for a plain tag such as [NEWLINE].
    static uint32_t value_tag(const std::string &tag, bool &is_value) {
        size_t eq = tag.find('=');
        is_value = false;
        if (eq == std::string::npos) return 0;
        static const std::map<std::string, std::pair<uint32_t, int>> tags = {
            {"SPACE", {SPACE_TAG, 8}}, {"COLOR", {0x8100, 8}}, {"SPEED", {0x8200, 8}}, {"INDENT", {0x8300, 8}},
            {"PLAY_SOUND", {0x9000, 12}}, {"STOP_SOUND", {0xA000, 12}}, {"WAIT", {0xE100, 8}}};
        auto it = tags.find(tag.substr(0, eq));
        if (it == tags.end()) fail("Invalid value markup tag '" + tag + "'");
        long value = std::stol(tag.substr(eq + 1), nullptr, 16);
        if (value < 0 || value >= (1L << it->second.second)) fail("bad markup tag value");
        is_value = true;
        return it->second.first | static_cast<uint32_t>(value);
    }
    // Centres each line by putting a SPACE_TAG of half the leftover width at its start.
    static void center(const Rom &rom, std::vector<uint32_t> &t, int max_width) {
        size_t line_start = 0, index = 0;
        int line_width = 0;
        while (index < t.size()) {
            uint32_t v = t[index];
            ++index;
            line_width += width(rom, v);
            if (v == NEXT || v == NEWLINE || index == t.size()) {
                if (line_width > 0) {
                    if (line_width > max_width) fail("Line exceeds maximum width");
                    t.insert(t.begin() + static_cast<long>(line_start), SPACE_TAG + static_cast<uint32_t>((max_width - line_width) / 2));
                    ++index;
                    line_width = 0;
                }
                line_start = index;
            }
        }
    }
    // The encoder proper: tags are looked up (\ escapes a bracket), words wrap at the last
    // space when a line would exceed max_width (replacing that space with the break), a
    // speaker change or [NEXT] restarts the box. ONE_LINE fails if it doesn't fit; TWO_LINE
    // stops after two lines and always has a NEWLINE; CONTINUOUS inserts NEXT every two
    // lines. Ends with END; returned as little-endian bytes.
    std::vector<uint8_t> encode(const Rom &rom, MessageType type, const std::string &str, int max_width = MAX_LINE_WIDTH,
                                bool centered = false) const {
        std::vector<uint32_t> text;
        int line_width = 0, line_number = 0, width_since_break = 0;
        uint32_t speaker = ADAM;
        std::optional<size_t> prev_break;
        bool escaped = false;
        std::optional<std::vector<uint32_t>> tag;
        auto is_newline = [](uint32_t v) { return v == NEXT || v == NEWLINE; };
        for (uint32_t ch : utf8(str)) {
            if (!escaped) {
                if (ch == '\\') {
                    if (tag) fail("Escaped character in markup tag");
                    escaped = true;
                    continue;
                }
                if (!tag) {
                    if (ch == '[') {
                        tag = std::vector<uint32_t>();
                        continue;
                    }
                } else {
                    if (ch == ']') {
                        std::string ts;
                        for (uint32_t c : *tag) ts += cp_to_utf8(c);
                        bool is_value;
                        uint32_t v = value_tag(ts, is_value);
                        if (!is_value) {
                            auto it = char_map.find("[" + ts + "]");
                            if (it == char_map.end()) fail("Invalid markup tag '" + ts + "'");
                            v = it->second;
                        }
                        bool speaker_changed = false;
                        if ((v == ADAM || v == SAMUS || v == FEDERATION) && v != speaker) {
                            speaker_changed = true;
                            speaker = v;
                        }
                        if (is_newline(v) || speaker_changed) {
                            prev_break = text.size();
                            width_since_break = 0;
                            line_width = 0;
                            if (v == NEXT || speaker_changed) line_number = 0;
                            else ++line_number;
                        }
                        text.push_back(v);
                        tag.reset();
                    } else {
                        tag->push_back(ch);
                    }
                    continue;
                }
            } else {
                escaped = false;
            }
            uint32_t v = lookup(ch);
            int w = width(rom, v);
            line_width += w;
            width_since_break += w;
            if (v == SPACE_CHAR || is_newline(v)) {
                prev_break = text.size();
                width_since_break = 0;
                if (is_newline(v)) {
                    line_width = 0;
                    ++line_number;
                }
            }
            std::optional<uint32_t> extra;
            if (line_width > max_width) {
                if (type == MessageType::ONE_LINE) fail("String does not fit on one line: " + str);
                if (width_since_break > max_width) break;
                line_width = width_since_break;
                ++line_number;
                extra = NEWLINE;
            }
            if (type == MessageType::CONTINUOUS) {
                if (line_number == MAX_CONTINUOUS_LINES) {
                    line_number = 0;
                    extra = NEXT;
                }
            } else if (type == MessageType::TWO_LINE) {
                if (line_number == 2) break;
            }
            if (extra) {
                if (prev_break) {
                    if (text.size() <= *prev_break) {
                        text.push_back(*extra);
                        continue;
                    }
                    text[*prev_break] = *extra;
                    prev_break.reset();
                } else {
                    text.push_back(*extra);
                }
            }
            text.push_back(v);
        }
        if (tag) fail("Unclosed markup tag: " + str);
        bool has_nl = std::find(text.begin(), text.end(), NEWLINE) != text.end();
        if (type == MessageType::ONE_LINE && (has_nl || std::find(text.begin(), text.end(), NEXT) != text.end()))
            fail("String cannot have newlines: " + str);
        if (centered) center(rom, text, max_width);
        if (type == MessageType::TWO_LINE && std::find(text.begin(), text.end(), NEWLINE) == text.end())
            text.push_back(NEWLINE);
        text.push_back(END);
        std::vector<uint8_t> out;
        for (uint32_t c : text) {
            out.push_back(c & 0xFF);
            out.push_back(static_cast<uint8_t>((c >> 8) & 0xFF));
        }
        return out;
    }
};

// ---------------------------------------------------------------- mf/constants/items.py, mf/locations.py

// Major locations (bosses, data rooms, cores) in MARS's order: an index is the source id.
const std::vector<std::string> kMajorSources = {
    "MAIN_DECK_DATA", "ARACHNUS", "CHARGE_CORE_X", "LEVEL_1", "TRO_DATA", "ZAZABI", "SERRIS", "LEVEL_2",
    "PYR_DATA", "MEGA_X", "LEVEL_3", "ARC_DATA_1", "WIDE_CORE_X", "ARC_DATA_2", "YAKUZA", "NETTORI",
    "NIGHTMARE", "LEVEL_4", "AQA_DATA", "WAVE_CORE_X", "RIDLEY", "BOILER", "ANIMALS", "AUXILIARY_POWER"};
// MARS's item ids and minor-location sprite ids: the index of a name is its value in the ROM.
const std::vector<std::string> kItemTypes = {  // ItemType, from NONE = 0
    "NONE", "LEVEL_0", "MISSILES", "MORPH_BALL", "CHARGE_BEAM", "LEVEL_1", "BOMBS", "HI_JUMP", "SPEED_BOOSTER",
    "LEVEL_2", "SUPER_MISSILES", "VARIA_SUIT", "LEVEL_3", "ICE_MISSILES", "WIDE_BEAM", "POWER_BOMBS", "SPACE_JUMP",
    "PLASMA_BEAM", "GRAVITY_SUIT", "LEVEL_4", "DIFFUSION_MISSILES", "WAVE_BEAM", "SCREW_ATTACK", "ICE_BEAM",
    "MISSILE_TANK", "ENERGY_TANK", "POWER_BOMB_TANK", "ICE_TRAP", "INFANT_METROID"};
const std::vector<std::string> kItemSprites = {  // ItemSprite, from EMPTY = 0
    "EMPTY", "LEVEL_0", "MISSILES", "MORPH_BALL", "CHARGE_BEAM", "LEVEL_1", "BOMBS", "HI_JUMP", "SPEED_BOOSTER",
    "LEVEL_2", "SUPER_MISSILES", "VARIA_SUIT", "LEVEL_3", "ICE_MISSILES", "WIDE_BEAM", "POWER_BOMBS", "SPACE_JUMP",
    "PLASMA_BEAM", "GRAVITY_SUIT", "LEVEL_4", "DIFFUSION_MISSILES", "WAVE_BEAM", "SCREW_ATTACK", "ICE_BEAM",
    "MISSILE_TANK", "ENERGY_TANK", "POWER_BOMB_TANK", "ANONYMOUS", "SHINY_MISSILE_TANK", "SHINY_POWER_BOMB_TANK",
    "INFANT_METROID", "SAMUS_HEAD", "WALLJUMP_BOOTS", "RANDOVANIA", "ARCHIPELAGO_COLOR", "ARCHIPELAGO_MONOCHROME"};

// Index of `name` in one of those lists, or fail naming the kind ("item", "sprite").
int enum_index(const std::vector<std::string> &names, const std::string &name, const char *what) {
    for (size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return static_cast<int>(i);
    fail(std::string("unknown ") + what + " '" + name + "'");
}

// The message a pickup shows: a custom text per language (written to the ROM, each distinct
// one once) or the id of a message already in the game. Ordered, to share custom ones.
struct Messages {  // item_messages.py ItemMessages
    bool custom = false;
    std::map<int, std::string> by_lang;  // Language value -> text
    bool centered = true;
    int message_id = 0;
    bool operator<(const Messages &o) const {
        return std::tie(custom, by_lang, centered, message_id) < std::tie(o.custom, o.by_lang, o.centered, o.message_id);
    }
    static Messages from_json(const Json &j) {
        static const std::map<std::string, int> langs = {{"JAPANESE_KANJI", 0}, {"JAPANESE_HIRAGANA", 1}, {"ENGLISH", 2},
                                                         {"GERMAN", 3}, {"FRENCH", 4}, {"ITALIAN", 5}, {"SPANISH", 6}};
        Messages m;
        std::string kind = j["kind"].as_string();
        if (kind == "CUSTOM_MESSAGE") {
            m.custom = true;
            for (const auto &[l, text] : j["languages"].members()) m.by_lang[langs.at(l)] = text.as_string();
            if (j["centered"].is_bool()) m.centered = j["centered"].as_bool();
        } else if (kind == "MESSAGE_ID") {
            m.message_id = j["message_id"].as_int();
        } else {
            fail("unknown item message kind " + kind);
        }
        return m;
    }
};

// A major location (boss, data room, core) and what the patch puts there; -1 keeps the
// original item. jingle: 0 minor, 1 major.
struct MajorLoc {
    int area = 0, room = 0, source = 0, orig = 0;
    int new_item = -1;
    std::optional<Messages> messages;
    int jingle = 1;
};
// A minor location (a tank block in a room) and what the patch puts there; sprite -1 keeps
// the item's own sprite (QuadM's stand-ins are sprite numbers 36 and up).
struct MinorLoc {
    int area = 0, room = 0, block_x = 0, block_y = 0;
    bool hidden = false;
    int orig = 0;
    int new_item = -1, sprite = -1;
    std::optional<Messages> messages;
    int jingle = 0;
};

// The patch's jingle name as MARS's value.
int jingle_value(const std::string &j) {
    if (j == "MINOR") return 0;
    if (j == "MAJOR") return 1;
    fail("unknown jingle " + j);
}

// ---------------------------------------------------------------- mf/item_patcher.py

// MARS's minor-location index: per area, 16 sorted room numbers followed by 16 starting
// indexes into the location array. Returns the address of `room`'s number, or -1.
int binary_search_rooms(const Rom &rom, uint32_t start, int room) {
    int lo = 0, hi = 16;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        int v = static_cast<int>(rom.read8(start + static_cast<uint32_t>(mid)));
        if (v < room) lo = mid + 1;
        else if (v > room) hi = mid;
        else return static_cast<int>(start) + mid;
    }
    return -1;
}

// item_patcher.py: places every item. A minor location gets its tank block in the clipdata
// (one of three tank clip values: up to three tanks per room, hidden ones with their own
// values) and, unless hidden, the tank graphic in BG1 (found in the room's tileset); then
// its 16-byte record in MARS's location array gets the item (+5), sprite (+6), message
// (+7) and jingle (+8). A major location's 4-byte record holds item, message (0xFF:
// automatic) and jingle. Custom messages get ids from 0x39 up, one per distinct text and
// language. The number of Infant Metroids placed is written for MARS's goal check.
void write_items(Rom &rom, const Text &text, std::vector<MajorLoc> &majors, std::vector<MinorLoc> &minors) {
    const int TANK_CLIP[3] = {0x62, 0x63, 0x68}, HIDDEN_TANK_CLIP[3] = {0x64, 0x65, 0x69}, TANK_TILE[3] = {0x50, 0x54, 0x58};
    const uint32_t TANK_BG1_START = 0x40;
    int custom_id = FIRST_CUSTOM_MESSAGE_ID;
    uint32_t message_tables[LANGUAGE_COUNT];
    for (int l = 0; l < LANGUAGE_COUNT; ++l) message_tables[l] = rom.read_ptr(MESSAGE_TABLE_LOOKUP_ADDR + 4 * static_cast<uint32_t>(l));
    uint32_t minor_array = rom.read_ptr(reserved(MINOR_LOCS_ARRAY_ADDR));
    std::pair<int, int> prev = {-1, -1};
    int room_tank_count = 0, total_metroids = 0;
    std::map<Messages, int> seen;
    const int INFANT_METROID = enum_index(kItemTypes, "INFANT_METROID", "item");

    // A new custom message: the id into the item record, the text into every language's
    // message table (English where a language has no text).
    auto write_custom = [&](uint32_t item_addr, const Messages &m, bool major) {
        if (custom_id >= 0xFF) fail("too many custom messages");
        rom.write8(item_addr + (major ? 1 : 7), static_cast<uint32_t>(custom_id));
        for (int l = 0; l < LANGUAGE_COUNT; ++l) {
            auto it = m.by_lang.find(l);
            const std::string &s = it != m.by_lang.end() ? it->second : m.by_lang.at(LANG_ENGLISH);
            auto enc = text.encode(rom, MessageType::TWO_LINE, s, MAX_LINE_WIDTH, m.centered);
            rom.write_data_with_pointers(enc, {message_tables[l] + 4 * static_cast<uint32_t>(custom_id)});
        }
    };
    // The item's message: a custom one already written is reused by id.
    auto handle_messages = [&](uint32_t item_addr, const std::optional<Messages> &m, bool major) {
        if (!m) return false;
        uint32_t off = major ? 1 : 7;
        if (m->custom) {
            auto it = seen.find(*m);
            if (it != seen.end()) rom.write8(item_addr + off, static_cast<uint32_t>(it->second));
            else {
                write_custom(item_addr, *m, major);
                seen[*m] = custom_id;
                ++custom_id;
            }
        } else {
            rom.write8(item_addr + off, static_cast<uint32_t>(m->message_id));
        }
        return true;
    };

    for (MinorLoc &loc : minors) {
        if (loc.new_item == INFANT_METROID) ++total_metroids;
        std::pair<int, int> ar = {loc.area, loc.room};
        if (ar == prev) ++room_tank_count;
        else {
            room_tank_count = 1;
            prev = ar;
        }
        int slot = room_tank_count - 1;
        if (slot > 2) fail("too many tanks in one room");
        RoomEntry room(rom, loc.area, loc.room);
        {
            BlockLayer clip(rom, room.clip_ptr());
            clip.set(loc.block_x, loc.block_y, static_cast<uint32_t>(loc.hidden ? HIDDEN_TANK_CLIP[slot] : TANK_CLIP[slot]));
            clip.write();
        }
        if (!loc.hidden) {
            uint32_t addr = rom.read_ptr(TILESET_ENTRIES + 0x14 * room.tileset() + 0xC) + 2 + TANK_BG1_START * 8;
            int idx = -1;
            for (int i = 0; i < 16; ++i)
                if (static_cast<int>(rom.read8(addr + 8 * static_cast<uint32_t>(i))) == TANK_TILE[slot]) {
                    idx = i;
                    break;
                }
            if (idx < 0) fail("tank tile not found in tileset");
            BlockLayer bg1(rom, room.bg1_ptr());
            bg1.set(loc.block_x, loc.block_y, TANK_BG1_START + static_cast<uint32_t>(idx));
            bg1.write();
        }
        uint32_t area_addr = rom.read_ptr(reserved(MINOR_LOCS_TABLE_ADDR)) + 4 * static_cast<uint32_t>(loc.area);
        uint32_t rooms_list = rom.read_ptr(area_addr);
        int entry = binary_search_rooms(rom, rooms_list, loc.room);
        if (entry < 0) fail("minor location room not found");
        uint32_t room_index = rom.read8(static_cast<uint32_t>(entry) + 16);
        uint32_t item_addr = 0;
        for (uint32_t k = 0;; ++k) {
            item_addr = minor_array + (room_index + k) * 0x10;
            if (static_cast<int>(rom.read8(item_addr)) != loc.area || static_cast<int>(rom.read8(item_addr + 1)) != loc.room)
                fail("minor location table mismatch");
            if (static_cast<int>(rom.read8(item_addr + 3)) == loc.block_x && static_cast<int>(rom.read8(item_addr + 4)) == loc.block_y)
                break;
        }
        if (loc.new_item != -1) {
            rom.write8(item_addr + 5, static_cast<uint32_t>(loc.new_item));
            if (loc.sprite != -1) rom.write8(item_addr + 6, static_cast<uint32_t>(loc.sprite));
        }
        handle_messages(item_addr, loc.messages, false);
        rom.write8(item_addr + 8, static_cast<uint32_t>(loc.jingle));
    }
    for (MajorLoc &loc : majors) {
        if (loc.new_item == -1) continue;
        if (loc.new_item == INFANT_METROID) ++total_metroids;
        uint32_t addr = rom.read_ptr(reserved(MAJOR_LOCS_POINTER_ADDR)) + 4 * static_cast<uint32_t>(loc.source);
        rom.write8(addr, static_cast<uint32_t>(loc.new_item));
        if (!handle_messages(addr, loc.messages, true)) rom.write8(addr + 1, 0xFF);  // AUTO_MESSAGE_ID
        rom.write8(addr + 2, static_cast<uint32_t>(loc.jingle));
    }
    rom.write8(rom.read_ptr(reserved(METROID_PARAMETERS_ADDR)), static_cast<uint32_t>(total_metroids));
}

// ---------------------------------------------------------------- mf/starting.py

// starting.py: the index of the first door in `room` (the game spawns Samus at a door).
int find_door_in_room(const Rom &rom, int area, int room) {
    uint32_t door_addr = rom.read_ptr(AREA_DOORS_PTRS + 4 * static_cast<uint32_t>(area));
    for (int d = 0; d < 256; ++d) {
        if (rom.read8(door_addr) == 0) break;
        if (static_cast<int>(rom.read8(door_addr + 1)) == room) return d;
        door_addr += 0xC;
    }
    fail("no door found for the starting room");
}

// Where a save pad stands in the room, in sub-pixels: the spriteset slot holding sprite
// 0x1F (save pad), then the room's sprite layout entry using that slot.
std::optional<std::pair<uint32_t, uint32_t>> find_save_pad(Rom &rom, int area, int room) {
    RoomEntry re(rom, area, room);
    uint32_t ss_addr = rom.read_ptr(SPRITESET_PTRS + 4 * re.default_spriteset());
    int ss_idx = -1;
    for (int i = 0; i < 15; ++i) {
        uint32_t id = rom.read8(ss_addr);
        if (id == 0) break;
        if (id == 0x1F) {
            ss_idx = i;
            break;
        }
        ss_addr += 2;
    }
    if (ss_idx < 0) return std::nullopt;
    uint32_t layout = re.default_sprite_layout_addr();
    for (int i = 0; i < 24; ++i) {
        uint32_t y = rom.read8(layout), x = rom.read8(layout + 1), prop = rom.read8(layout + 2);
        if (x == 0xFF && y == 0xFF && prop == 0xFF) break;
        if (static_cast<int>(prop & 0xF) - 1 == ss_idx) return std::make_pair(x * 64 + 32, y * 64 + 9);
        layout += 3;
    }
    return std::nullopt;
}

// The start area, room, door and position (on the save pad when the room has one, else at
// the given block) into MARS's starting-location record; area 0 room 0 is the default.
void set_starting_location(Rom &rom, const Json &d) {
    int area = d["area"].as_int(), room = d["room"].as_int();
    if (area == 0 && room == 0) return;
    int door = find_door_in_room(rom, area, room);
    uint32_t x, y;
    if (auto pos = find_save_pad(rom, area, room)) {
        x = pos->first;
        y = pos->second;
    } else {
        x = static_cast<uint32_t>(d["block_x"].as_int() * 64 + 31);
        y = static_cast<uint32_t>(d["block_y"].as_int() * 64 + 63);
    }
    uint32_t a = rom.read_ptr(reserved(STARTING_LOCATION_ADDR));
    rom.write8(a, static_cast<uint32_t>(area));
    rom.write8(a + 1, static_cast<uint32_t>(room));
    rom.write8(a + 2, static_cast<uint32_t>(door));
    rom.write16(a + 4, x);
    rom.write16(a + 6, y);
}

// ---------------------------------------------------------------- mf/connections.py

// connections.py: the elevator doors MARS can rewire (area, door number). in_list marks the
// ones the elevator list shuffles; the others are fixed ends.
struct Elevator {
    const char *name;
    int area, door;
    bool in_list;
};
const Elevator kTops[] = {
    {"OPERATIONS_DECK_TOP", 0, 0x1A, false}, {"MAIN_HUB_TO_SECTOR_1", 0, 0x43, true},
    {"MAIN_HUB_TO_SECTOR_2", 0, 0x44, true}, {"MAIN_HUB_TO_SECTOR_3", 0, 0x45, true},
    {"MAIN_HUB_TO_SECTOR_4", 0, 0x46, true}, {"MAIN_HUB_TO_SECTOR_5", 0, 0x47, true},
    {"MAIN_HUB_TO_SECTOR_6", 0, 0x48, true}, {"MAIN_HUB_TOP", 0, 0x5E, false},
    {"HABITATION_DECK_TOP", 0, 0xB2, false}, {"SECTOR_1_TO_RESTRICTED_LAB", 1, 0x41, true}};
const Elevator kBottoms[] = {
    {"OPERATIONS_DECK_BOTTOM", 0, 0x19, false}, {"MAIN_HUB_BOTTOM", 0, 0x32, false},
    {"RESTRICTED_LAB_TO_SECTOR_1", 0, 0x9A, true}, {"HABITATION_DECK_BOTTOM", 0, 0xB1, false},
    {"SECTOR_1_TO_MAIN_HUB", 1, 0x00, true}, {"SECTOR_2_TO_MAIN_HUB", 2, 0x00, true},
    {"SECTOR_3_TO_MAIN_HUB", 3, 0x00, true}, {"SECTOR_4_TO_MAIN_HUB", 4, 0x00, true},
    {"SECTOR_5_TO_MAIN_HUB", 5, 0x00, true}, {"SECTOR_6_TO_MAIN_HUB", 6, 0x00, true}};

// The elevator called `name` in `list`, or fail.
template <size_t N> const Elevator &elevator(const Elevator (&list)[N], const std::string &name) {
    for (const Elevator &e : list)
        if (name == e.name) return e;
    fail("unknown elevator " + name);
}

// connections.py: rewires elevators and the sector shortcuts. Doors are 12-byte records
// per area (type in the low nibble of byte 0: 1 to another area, 2 within the area;
// destination door at +6). The area-connection list (3 bytes: area, door, destination
// area) is what the game uses to load another area; it is moved to free space with room
// for 8 more entries before elevators are rewired.
struct Connections {
    Rom &rom;
    const std::string &data_dir;
    uint32_t conns_addr = AREA_CONNECTIONS;
    uint32_t conns_count = AREA_CONNECTIONS_COUNT;
    Connections(Rom &r, const std::string &dd) : rom(r), data_dir(dd) {}

    // Door `src_door` of `src_area` now leads to `dst_door` of `dst_area`.
    void connect_doors(int src_area, int src_door, int dst_area, int dst_door) {
        uint32_t addr = rom.read_ptr(AREA_DOORS_PTRS + 4 * static_cast<uint32_t>(src_area)) + 0xC * static_cast<uint32_t>(src_door);
        uint32_t props = rom.read8(addr);
        rom.write8(addr, (props & 0xF0) | (src_area != dst_area ? 1u : 2u));
        rom.write8(addr + 6, static_cast<uint32_t>(dst_door));
    }
    // Keeps the area-connection list in step: a listed door gets its new destination area (or
    // its entry cleared when it now stays in its area); an unlisted one that now leaves its
    // area gets an entry added.
    void connect_areas(int src_area, int src_door, int dst_area, bool in_list) {
        bool same = src_area == dst_area;
        if (in_list) {
            for (uint32_t i = 0; i < conns_count; ++i) {
                uint32_t a = conns_addr + 3 * i;
                if (static_cast<int>(rom.read8(a)) == src_area && static_cast<int>(rom.read8(a + 1)) == src_door) {
                    if (same) {
                        rom.write8(a, 0);
                        rom.write8(a + 1, 0);
                        rom.write8(a + 2, 0);
                    } else {
                        rom.write8(a + 2, static_cast<uint32_t>(dst_area));
                    }
                    return;
                }
            }
            fail("area connection not found");
        } else if (!same) {
            uint32_t a = conns_addr + 3 * conns_count;
            rom.write8(a, static_cast<uint32_t>(src_area));
            rom.write8(a + 1, static_cast<uint32_t>(src_door));
            rom.write8(a + 2, static_cast<uint32_t>(dst_area));
            ++conns_count;
        }
    }
    template <size_t N, size_t M>
    // Each pair in the patch, {from: to}, by elevator name.
    void connect_elevators(const Elevator (&src)[N], const Elevator (&dst)[M], const Json &pairs) {
        for (const auto &[s, d] : pairs.members()) {
            const Elevator &a = elevator(src, s), &b = elevator(dst, d.as_string());
            connect_doors(a.area, a.door, b.area, b.door);
            connect_areas(a.area, a.door, b.area, a.in_list);
        }
    }
    // elevator_tops / elevator_bottoms from the patch, then the Main Hub signs and minimap
    // numbers updated to match.
    void set_elevator_connections(const Json &data) {
        uint32_t size = conns_count * 3;
        auto ac = rom.read_bytes(conns_addr, size);
        ac.insert(ac.end(), 8 * 3, 0);
        conns_addr = rom.write_repointable_data(conns_addr, size, ac, {0x6945C});
        connect_elevators(kTops, kBottoms, data["elevator_tops"]);
        connect_elevators(kBottoms, kTops, data["elevator_bottoms"]);
        fix_main_hub_tiles();
        Tilemap m = Tilemap::minimap(rom, 0);
        const int nums[][2] = {{0x2, 0x11}, {0x3, 0x10}, {0x4, 0x0F}, {0x8, 0x0F}, {0x9, 0x10}, {0xA, 0x11}};
        for (const auto &n : nums) m.set(n[0], n[1], 0xA0, 0);
        m.write();
    }
    // Writes the small sector numbers on the Main Hub's BG2 (the signs by each elevator) for
    // the sectors the elevators now lead to; even and odd areas use different blocks.
    void write_small_nums(BlockLayer &bg2, const std::vector<std::optional<std::pair<int, int>>> &coords,
                          const std::vector<int> &ele_areas) {
        for (size_t area = 0; area < coords.size(); ++area) {
            if (!coords[area]) continue;
            uint32_t block = 0x1B5 + static_cast<uint32_t>(ele_areas[area]) * 0x10;
            if (area % 2 == 0) block += 2;
            auto [x, y] = *coords[area];
            bg2.set(x, y, block);
            bg2.set(x + 1, y, block + 1);
        }
    }
    // Redraws the Main Hub's elevator signs from the area-connection list: MARS's replacement
    // graphics and tilemap (main_hub.gfx.lz, main_hub_tilemap.bin), then the small numbers in
    // the central room and each elevator room and the large number in each elevator room.
    void fix_main_hub_tiles() {
        const int ELE_DOORS[6] = {0x43, 0x44, 0x45, 0x46, 0x47, 0x48};
        const int ELE_ROOMS[6] = {0x1C, 0x19, 0x1D, 0x1A, 0x1E, 0x1B};
        const uint32_t LARGE[7] = {0x118, 0x113, 0x114, 0x115, 0x133, 0x134, 0x135};
        using C = std::optional<std::pair<int, int>>;
        const std::vector<C> CENTER1 = {C({0x12, 0x0F}), C({0x1D, 0x0F}), C({0x12, 0x10}), C({0x1D, 0x10}), C({0x12, 0x11}), C({0x1D, 0x11})};
        const std::vector<C> CENTER2 = {C({0x0A, 0x10}), C({0x25, 0x10}), C({0x08, 0x10}), C({0x27, 0x10}), C({0x06, 0x10}), C({0x29, 0x10})};
        const std::vector<std::vector<C>> ROOMS = {
            {std::nullopt, C({0x0D, 0x05}), C({0x04, 0x06}), C({0x0D, 0x06}), C({0x04, 0x07}), C({0x0D, 0x07})},
            {C({0x04, 0x05}), std::nullopt, C({0x04, 0x06}), C({0x0D, 0x06}), C({0x04, 0x07}), C({0x0D, 0x07})},
            {C({0x0D, 0x04}), C({0x0D, 0x05}), std::nullopt, C({0x0D, 0x06}), C({0x04, 0x06}), C({0x0D, 0x07})},
            {C({0x04, 0x05}), C({0x04, 0x04}), C({0x04, 0x06}), std::nullopt, C({0x04, 0x07}), C({0x0D, 0x06})},
            {C({0x0D, 0x05}), C({0x0D, 0x06}), C({0x0D, 0x04}), C({0x0D, 0x07}), std::nullopt, C({0x0D, 0x08})},
            {C({0x04, 0x06}), C({0x04, 0x05}), C({0x04, 0x07}), C({0x04, 0x04}), C({0x04, 0x08}), std::nullopt}};
        std::vector<int> ele_areas(6, 0);
        for (uint32_t i = 0; i < conns_count; ++i) {
            uint32_t a = conns_addr + 3 * i;
            if (rom.read8(a) != 0) continue;
            int door = static_cast<int>(rom.read8(a + 1));
            for (int j = 0; j < 6; ++j)
                if (door == ELE_DOORS[j]) {
                    ele_areas[static_cast<size_t>(j)] = static_cast<int>(rom.read8(a + 2));
                    break;
                }
        }
        rom.write_bytes(0x42011C, read_file(data_dir + "/main_hub.gfx.lz"));
        rom.write_bytes(0x45DCD0 + 2, read_file(data_dir + "/main_hub_tilemap.bin"));
        {
            RoomEntry re(rom, 0, 0x18);
            BlockLayer bg2(rom, re.bg2_ptr());
            write_small_nums(bg2, CENTER1, ele_areas);
            write_small_nums(bg2, CENTER2, ele_areas);
            bg2.write();
        }
        for (size_t i = 0; i < 6; ++i) {
            RoomEntry re(rom, 0, ELE_ROOMS[i]);
            BlockLayer bg2(rom, re.bg2_ptr());
            write_small_nums(bg2, ROOMS[i], ele_areas);
            uint32_t block = LARGE[ele_areas[i]];
            bg2.set(0x09, 0x06, block);
            bg2.set(0x09, 0x07, block + 0x10);
            bg2.write();
        }
    }
    // The sector shortcuts (left_areas / right_areas: sector n's left or right shortcut leads
    // to that sector), with the signs in their rooms.
    void set_shortcut_connections(const Json &data) {
        const auto &left = data["left_areas"].items();
        for (size_t i = 0; i < left.size(); ++i) connect_shortcut(static_cast<int>(i) + 1, left[i].as_int(), true);
        const auto &right = data["right_areas"].items();
        for (size_t i = 0; i < right.size(); ++i) connect_shortcut(static_cast<int>(i) + 1, right[i].as_int(), false);
    }
    // One shortcut door, both ways in the area list, and the two sector numbers shown on BG1
    // in the shortcut room (left area at x 6, right at x 9).
    void connect_shortcut(int area, int dst_area, bool left) {
        const int LEFT[6] = {0x6B, 0x7F, 0x59, 0x6C, 0x02, 0x51}, RIGHT[6] = {0x68, 0x82, 0x56, 0x6A, 0x53, 0x54};
        const uint32_t BLOCKS[6] = {0x101, 0x104, 0xE5, 0xE6, 0xE7, 0xE8};
        const int *src = left ? LEFT : RIGHT, *dst = left ? RIGHT : LEFT;
        int x = left ? 6 : 9, y = 3;
        int left_area = left ? dst_area : area, right_area = left ? area : dst_area;
        int door = src[area - 1], dst_door = dst[dst_area - 1];
        connect_doors(area, door, dst_area, dst_door);
        connect_areas(area, door, dst_area, true);
        uint32_t addr = rom.read_ptr(AREA_DOORS_PTRS + 4 * static_cast<uint32_t>(area)) + 0xC * static_cast<uint32_t>(door);
        RoomEntry re(rom, area, static_cast<int>(rom.read8(addr + 1)));
        BlockLayer bg1(rom, re.bg1_ptr());
        uint32_t block = BLOCKS[left_area - 1];
        bg1.set(x, y, block);
        bg1.set(x, y + 1, block + 0x10);
        block = BLOCKS[right_area - 1];
        x += 3;
        bg1.set(x, y, block);
        bg1.set(x, y + 1, block + 0x10);
        bg1.write();
    }
};

// ---------------------------------------------------------------- mf/navigation_text.py, room_names.py

// navigation_text.py: the navigation rooms, numbered from 1.
const std::vector<std::string> kNavRooms = {  // NavRoom, from MAIN_DECK_WEST = 1
    "MAIN_DECK_WEST", "MAIN_DECK_EAST", "OPERATIONS_DECK", "SECTOR_1_ENTRANCE", "SECTOR_5_ENTRANCE",
    "SECTOR_2_ENTRANCE", "SECTOR_4_ENTRANCE", "SECTOR_3_ENTRANCE", "SECTOR_6_ENTRANCE", "AUXILIARY_POWER",
    "RESTRICTED_LABS"};

uint32_t navigation_table(const Rom &rom, const std::string &language) {
    static const std::map<std::string, int> langs = {{"JAPANESE_KANJI", 0}, {"JAPANESE_HIRAGANA", 1}, {"ENGLISH", 2},
                                                     {"GERMAN", 3}, {"FRENCH", 4}, {"ITALIAN", 5}, {"SPANISH", 6}};
    return rom.read_ptr(NAVIGATION_TEXT_PTRS + 4 * static_cast<uint32_t>(langs.at(language)));
}

uint32_t terminal_entry(uint32_t table, const std::string &room) {
    return table + 8 * static_cast<uint32_t>(1 + enum_index(kNavRooms, room, "navigation room"));
}

// The ship's opening and confirm texts and each navigation terminal's text, per language.
// Each message is written to free space and both of its pointers are set.
void write_navigation_text(Rom &rom, const Text &text, const Json &nav) {
    for (const auto &[lang, lt] : nav.members()) {
        uint32_t base = navigation_table(rom, lang);
        for (const auto &[k, v] : lt["ship_text"].members()) {
            int place = k == "INITIAL_TEXT" ? 0 : k == "CONFIRM_TEXT" ? 1 : -1;
            if (place < 0) fail("unknown ship text " + k);
            std::string s = v.as_string();
            if (place == 0 && s.rfind("[GAME_START]", 0) != 0) s = "[GAME_START]" + s;
            uint32_t ptr = base + 4 * static_cast<uint32_t>(place);
            rom.write_data_with_pointers(text.encode(rom, MessageType::CONTINUOUS, s), {ptr, ptr + 4});
        }
        for (const auto &[k, v] : lt["navigation_terminals"].members()) {
            uint32_t ptr = terminal_entry(base, k);
            rom.write_data_with_pointers(text.encode(rom, MessageType::CONTINUOUS, v.as_string()), {ptr, ptr + 4});
        }
    }
}

// The security level each navigation room's hint needs (a hatch colour, OPEN or LOCKED),
// one byte per room in MARS's table; rooms not listed are open.
void apply_hint_security(Rom &rom, const Json &locks) {
    static const std::map<std::string, uint32_t> types = {{"OPEN", 0xFF}, {"LOCKED", 0x05}, {"GREY", 0x00}, {"BLUE", 0x01},
                                                          {"GREEN", 0x02}, {"YELLOW", 0x03}, {"RED", 0x04}};
    uint32_t base = rom.read_ptr(reserved(HINT_SECURITY_LEVELS_ADDR));
    for (size_t i = 0; i < kNavRooms.size(); ++i) {
        uint32_t v = 0xFF;
        if (locks.contains(kNavRooms[i])) v = types.at(locks[kNavRooms[i]].as_string());
        rom.write8(base + static_cast<uint32_t>(i) + 1, v);
    }
}

// room_names.py: the name shown when entering a room, per area and room, through MARS's
// room-name table.
void write_room_names(Rom &rom, const Text &text, const Json &names) {
    uint32_t table = rom.read_ptr(reserved(ROOM_NAMES_TABLE_ADDR));
    std::set<std::pair<int, int>> seen;
    for (const Json &e : names.items()) {
        int area = e["area"].as_int(), room = e["room"].as_int();
        if (!seen.insert({area, room}).second) fail("Duplicate room name provided.");
        uint32_t ptr = rom.read_ptr(table + 4 * static_cast<uint32_t>(area)) + 4 * static_cast<uint32_t>(room);
        rom.write_data_with_pointers(text.encode(rom, MessageType::TWO_LINE, e["name"].as_string(), MAX_LINE_WIDTH), {ptr});
    }
}

// ---------------------------------------------------------------- credits.py, mf/credits.py

// credits.py: a credits line is 36 bytes: type, blank lines after it, then ASCII text.
struct CreditsLine {
    int type;
    int blank;
    std::optional<std::string> text;
    bool centered = true;
};

// A credits LineType name as its value.
int line_type(const std::string &name) {
    static const std::map<std::string, int> t = {{"BLUE", 0}, {"RED", 1}, {"WHITE_BIG", 2}, {"WHITE", 3}, {"BLANK", 5},
                                                 {"END", 6}, {"COPYRIGHT1", 10}, {"COPYRIGHT2", 11},
                                                 {"COPYRIGHT3", 12}, {"COPYRIGHT4", 13}};
    auto it = t.find(name);
    if (it == t.end()) fail("unknown credits line type " + name);
    return it->second;
}

// mf/constants/credits_lines.py: three lists of (LineType.X, blank_lines, "text" | None)
std::map<std::string, std::vector<CreditsLine>> load_credits_lines(const std::string &path) {
    std::string src = read_text(path);
    std::map<std::string, std::vector<CreditsLine>> out;
    std::regex list_re(R"(^([A-Z_]+) = \[)");
    std::regex line_re(R"re(^\s*\(LineType\.([A-Z_0-9]+), (\d+), (None|"((?:[^"\\]|\\.)*)")\),\s*$)re");
    std::string current;
    size_t pos = 0;
    while (pos < src.size()) {
        size_t nl = src.find('\n', pos);
        if (nl == std::string::npos) nl = src.size();
        std::string line = src.substr(pos, nl - pos);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        pos = nl + 1;
        std::smatch m;
        if (std::regex_search(line, m, list_re)) current = m[1];
        else if (line.rfind("]", 0) == 0) current.clear();
        else if (!current.empty() && std::regex_match(line, m, line_re)) {
            CreditsLine c{line_type(m[1]), std::stoi(m[2]), std::nullopt, true};
            if (m[3] != "None") c.text = m[4].str();
            out[current].push_back(c);
        } else if (!current.empty() && line.find("LineType") != std::string::npos) {
            fail("cannot read credits line: " + line);
        }
    }
    return out;
}

// Rewrites the credits at 0x74B0B0 (0x2B98 bytes available): MARS's and Randovania's
// credits, then the patch's own lines (QuadM's), then Fusion's staff; text centred in 30
// characters unless a line says otherwise.
void write_credits(Rom &rom, const std::string &lines_path, const Json &custom) {
    const size_t FULL = 36, WIDTH = 30, CREDITS_LEN = 0x2B98;
    auto lists = load_credits_lines(lines_path);
    std::vector<uint8_t> data;
    auto write_lines = [&](const std::vector<CreditsLine> &lines) {
        for (const CreditsLine &l : lines) {
            std::vector<uint8_t> ld = {static_cast<uint8_t>(l.type), static_cast<uint8_t>(l.blank)};
            bool text_type = l.type == 0 || l.type == 1 || l.type == 2 || l.type == 3;
            if (text_type && l.text && !l.text->empty()) {
                std::string t = *l.text;
                if (l.centered && t.size() < WIDTH) t = std::string((WIDTH - t.size()) / 2, ' ') + t;
                for (char ch : t) {
                    if (static_cast<unsigned char>(ch) >= 0x80) fail("credits text must be ASCII");
                    ld.push_back(static_cast<uint8_t>(ch));
                }
            }
            if (ld.size() > FULL) fail("credits line too long");
            data.insert(data.end(), ld.begin(), ld.end());
            data.insert(data.end(), FULL - ld.size(), 0);
        }
    };
    for (const char *name : {"MARS_CREDITS", "RDV_CREDITS"}) write_lines(lists.at(name));
    std::vector<CreditsLine> lines;
    for (const Json &d : custom.items()) {
        CreditsLine c{line_type(d["line_type"].as_string()), d["blank_lines"].is_number() ? d["blank_lines"].as_int() : 0,
                      std::nullopt, true};
        if (d["text"].is_string()) c.text = d["text"].as_string();
        if (d["centered"].is_bool()) c.centered = d["centered"].as_bool();
        lines.push_back(c);
    }
    write_lines(lines);
    write_lines(lists.at("FUSION_STAFF_LINES"));
    if (data.size() > CREDITS_LEN) fail("Credits exceeded existing space");
    rom.write_bytes(0x74B0B0, data);
}

// ---------------------------------------------------------------- text.py write_seed_hash, title_screen_text.py

// The seed hash centred on the file-select screen's first line, in every language.
void write_seed_hash(Rom &rom, const Text &text, const std::string &hash) {
    for (int l = 0; l < LANGUAGE_COUNT; ++l) {
        uint32_t text_ptrs = rom.read_ptr(FILE_SCREEN_TEXT_PTRS + 4 * static_cast<uint32_t>(l));
        uint32_t addr = rom.read_ptr(text_ptrs);
        int line_len = -1;
        for (int i = 0; i < 20; ++i)
            if (rom.read16(addr + 2 * static_cast<uint32_t>(i)) == NEWLINE) {
                line_len = i;
                break;
            }
        if (line_len < 0) fail("Invalid file screen text data");
        int pad_left = (line_len - 8) / 2, pad_right = line_len - 8 - pad_left;  // Python floor division
        if (line_len - 8 < 0) fail("file screen line too short");
        std::string s = std::string(static_cast<size_t>(pad_left), ' ') + hash + std::string(static_cast<size_t>(pad_right), ' ');
        auto cps = utf8(s);
        for (size_t i = 0; i < cps.size(); ++i) {
            auto it = text.char_map.find(Text::cp_to_utf8(cps[i]));
            if (it == text.char_map.end()) fail("seed hash character not in the character map");
            rom.write16(addr + 2 * static_cast<uint32_t>(i), it->second);
        }
    }
}

// title_screen_text.py: up to 30 ASCII characters on numbered title-screen lines.
void write_title_text(Rom &rom, const Json &lines) {
    std::set<int> seen;
    uint32_t ptrs = rom.read_ptr(reserved(TITLE_SCREEN_TEXT_POINTERS_POINTER_ADDR));
    for (const Json &l : lines.items()) {
        int n = l["line_num"].as_int();
        if (!seen.insert(n).second) fail("title screen text line given twice");
        std::string t = l["text"].as_string();
        if (t.size() > 30) fail("title screen text line exceeds 30 characters");
        rom.write_bytes(rom.read_ptr(ptrs + 4 * static_cast<uint32_t>(n)), std::vector<uint8_t>(t.begin(), t.end()));
    }
}

// A patch option that may be absent (then `def`), read as Python's bool() would.
bool flag(const Json &p, const char *key, bool def = false) {
    return p.contains(key) ? truthy(p[key]) : def;
}

}  // namespace

// ---------------------------------------------------------------- QuadM stand-ins (DECISIONS.md #31)

namespace {

// MARS draws a minor location's item from its sprite number: 512 bytes (four 16x16 frames) at
// @TankTiles + number * 512, coloured with the common background row 0 or, when @TankPalettes
// has 1 for it, the alternate tank palette (mars-fusion-asm tank-majors.s). Both tables hold
// MARS's 36 sprites and its code stops at the last. QuadM copies them past the end of the ROM
// with the stand-ins after them (numbers 36 and up), points the code's literal pools at the
// copies and raises the two "last sprite" checks to 127 (LoadTankGfx adds number >> 7 to its
// VRAM address, so numbers stay below 128). Addresses measured on the pinned MARS (0.18.1) and
// checked before writing.
// Stand-ins drawn with the alternate (green) tank palette whatever the overall match says: the
// user preferred their green to their blue trim (DECISIONS.md #58). The common palette has no
// green, so Super Metroid's Speed Booster chevron came out yellow there.
const std::pair<const char *, const char *> kAltPalette[] = {{"m3", "Speed Booster"}};

void add_standins(Rom &rom, const Json &list) {
    constexpr uint32_t kTiles = 0x104DCC, kFlags = 0x1095CC, kCommonBg = 0x40805C, kAlt = 0x46F134 + 0xD * 32;
    constexpr uint32_t kTileLits[] = {0x69AF8, 0x104CF8}, kFlagLits[] = {0x104CEC, 0x104D5C};
    constexpr uint32_t kCmpLoad = 0x104CBE, kCmpAnim = 0x69ACC;   // cmp r4, #35 / cmp r0, #35
    const int base = int(kItemSprites.size());
    const int total = base + int(list.size());
    if (total > 127) fail("too many stand-in sprites for Fusion");
    for (uint32_t a : kTileLits)
        if (rom.read32(a) != 0x08000000u + kTiles) fail("MARS's item sprites are not where QuadM expects");
    for (uint32_t a : kFlagLits)
        if (rom.read32(a) != 0x08000000u + kFlags) fail("MARS's item palettes are not where QuadM expects");
    if (rom.read16(kCmpLoad) != 0x2C00u + uint32_t(base - 1) || rom.read16(kCmpAnim) != 0x2800u + uint32_t(base - 1))
        fail("MARS's item sprite checks are not where QuadM expects");
    uint16_t common[16], alt[16];
    for (int i = 0; i < 16; ++i) {
        common[i] = uint16_t(rom.read16(kCommonBg + 2u * uint32_t(i)));
        alt[i] = uint16_t(rom.read16(kAlt + 2u * uint32_t(i)));
    }
    std::vector<uint8_t> tiles(rom.data.begin() + kTiles, rom.data.begin() + kTiles + 512u * uint32_t(base));
    std::vector<uint8_t> flags(rom.data.begin() + kFlags, rom.data.begin() + kFlags + uint32_t(base));
    for (const Json &e : list.items()) {
        sprites::Sprite spr;
        std::string err;
        if (!sprites::load_png(e[2].as_string(), spr, err)) fail(err);
        spr = sprites::resample(spr, 4);
        std::vector<uint8_t> a, b;
        const long ea = sprites::encode_gba_fixed(spr, common, 0xFFFE, a), eb = sprites::encode_gba_fixed(spr, alt, 0xFFFE, b);
        // the palette nearer the sprite's colours overall, unless kAltPalette says otherwise
        bool use_alt = eb < ea;
        for (const auto &[tag, item] : kAltPalette)
            if (e[0].as_string() == tag && e[1].as_string() == item) use_alt = true;
        tiles.insert(tiles.end(), (use_alt ? b : a).begin(), (use_alt ? b : a).end());
        flags.push_back(use_alt ? 1 : 0);
    }
    // past the end of the 8 MB ROM, 4-byte aligned
    uint32_t at = uint32_t(rom.data.size());
    at = (at + 3) & ~3u;
    const uint32_t new_tiles = at, new_flags = at + uint32_t(tiles.size());
    rom.data.resize(((new_flags + flags.size()) + 0xFFFF) & ~size_t(0xFFFF), 0xFF);   // whole 64 KB
    std::copy(tiles.begin(), tiles.end(), rom.data.begin() + new_tiles);
    std::copy(flags.begin(), flags.end(), rom.data.begin() + new_flags);
    for (uint32_t a : kTileLits) rom.write32(a, 0x08000000u + new_tiles);
    for (uint32_t a : kFlagLits) rom.write32(a, 0x08000000u + new_flags);
    rom.write16(kCmpLoad, 0x2C00u + 127);
    rom.write16(kCmpAnim, 0x2800u + 127);
}

}  // namespace

// ---------------------------------------------------------------- mf/patcher.py patch_mf

// patcher.py patch_mf, in MARS's order: the base patch (MARS's assembly), item locations,
// the goal's Metroid count, start location, tank amounts, elevator and shortcut rewiring,
// texts (navigation, hint locks, room names, credits), the misc options, the minimap
// fixes, the seed hash and title text, then QuadM's stand-in sprites and the ROM name and
// version. Options QuadM doesn't produce fail loudly rather than being skipped.
bool patch_rom(const std::vector<uint8_t> &vanilla, const std::string &apworld_dir, const Json &p, const Json &tmpl,
               std::vector<uint8_t> &out, std::string &error) {
    try {
        const std::string data_dir = apworld_dir + "/mars_patcher/mf/data";
        const std::string asm_dir = data_dir + "/patches/mf_u/asm";
        if (vanilla.size() != 0x800000) fail("ROM should be 8MB");
        // MARS's base patch: its assembly hooks and the reserved-pointer table they read.
        Rom rom;
        rom.data = bps_apply(read_file(asm_dir + "/m4rs.bps"), vanilla);
        Text text;
        text.load(data_dir + "/char_map_mf.json");

        if (p.contains("palettes")) fail("palette randomization is not supported by QuadM's Fusion writer");

        // locations
        {
            // Every location from MARS's table, then the patch's assignments onto them by source
            // (majors) or by area, room and block (minors).
            Json locs = Json::parse(read_text(data_dir + "/locations.json"));
            std::vector<MajorLoc> majors;
            std::vector<MinorLoc> minors;
            for (const Json &e : locs["major_locations"].items()) {
                MajorLoc m;
                m.area = e["area"].as_int();
                m.room = e["room"].as_int();
                m.source = enum_index(kMajorSources, e["source"].as_string(), "major source");
                m.orig = enum_index(kItemTypes, e["original"].as_string(), "item");
                majors.push_back(m);
            }
            for (const Json &e : locs["minor_locations"].items()) {
                MinorLoc m;
                m.area = e["area"].as_int();
                m.room = e["room"].as_int();
                m.block_x = e["block_x"].as_int();
                m.block_y = e["block_y"].as_int();
                m.hidden = e["hidden"].as_bool();
                m.orig = enum_index(kItemTypes, e["original"].as_string(), "item");
                minors.push_back(m);
            }
            const Json &assign = p["locations"];
            for (const Json &e : assign["major_locations"].items()) {
                int src = enum_index(kMajorSources, e["source"].as_string(), "major source");
                auto it = std::find_if(majors.begin(), majors.end(), [&](const MajorLoc &m) { return m.source == src; });
                if (it == majors.end()) fail("no major location for " + e["source"].as_string());
                it->new_item = enum_index(kItemTypes, e["item"].as_string(), "item");
                if (e.contains("item_messages")) it->messages = Messages::from_json(e["item_messages"]);
                it->jingle = jingle_value(e["jingle"].as_string());
            }
            for (const Json &e : assign["minor_locations"].items()) {
                int area = e["area"].as_int(), room = e["room"].as_int(), bx = e["block_x"].as_int(), by = e["block_y"].as_int();
                auto it = std::find_if(minors.begin(), minors.end(), [&](const MinorLoc &m) {
                    return m.area == area && m.room == room && m.block_x == bx && m.block_y == by;
                });
                if (it == minors.end()) fail("invalid minor location");
                it->new_item = enum_index(kItemTypes, e["item"].as_string(), "item");
                if (e.contains("item_sprite")) {
                    const std::string sp = e["item_sprite"].as_string();
                    it->sprite = sp.rfind("QUADM_", 0) == 0 ? int(kItemSprites.size()) + std::stoi(sp.substr(6))
                                                            : enum_index(kItemSprites, sp, "item sprite");
                }
                if (e.contains("item_messages")) it->messages = Messages::from_json(e["item_messages"]);
                it->jingle = jingle_value(e["jingle"].as_string());
            }
            write_items(rom, text, majors, minors);
        }
        // The goal: how many Infant Metroids must be collected.
        rom.write8(rom.read_ptr(reserved(METROID_PARAMETERS_ADDR)) + 1, static_cast<uint32_t>(p["required_metroid_count"].as_int()));

        if (p.contains("music_replacement") && p["music_replacement"].size() > 0)
            fail("music randomization is not supported by QuadM's Fusion writer");
        if (p.contains("starting_location")) set_starting_location(rom, p["starting_location"]);
        if (p.contains("starting_items")) fail("Fusion starting items are not supported by QuadM's writer yet");
        // How much each tank or data pickup gives (missile, energy, power bomb tanks; Missile and
        // Power Bomb Data).
        if (p.contains("tank_increments")) {
            const Json &t = p["tank_increments"];
            uint32_t a = rom.read_ptr(reserved(TANK_INC_ADDR));
            rom.write16(a, static_cast<uint32_t>(t["missile_tank"].as_int()));
            rom.write16(a + 2, static_cast<uint32_t>(t["energy_tank"].as_int()));
            rom.write16(a + 4, static_cast<uint32_t>(t["power_bomb_tank"].as_int()));
            rom.write16(a + 6, static_cast<uint32_t>(t["missile_data"].as_int()));
            rom.write16(a + 8, static_cast<uint32_t>(t["power_bomb_data"].as_int()));
        }
        std::optional<Connections> conns;
        if (p.contains("elevator_connections")) {
            conns.emplace(rom, data_dir);
            conns->set_elevator_connections(p["elevator_connections"]);
        }
        if (p.contains("sector_shortcuts")) {
            if (!conns) conns.emplace(rom, data_dir);
            conns->set_shortcut_connections(p["sector_shortcuts"]);
        }
        if (p["navigation_text"].is_object() && p["navigation_text"].size() > 0) write_navigation_text(rom, text, p["navigation_text"]);
        if (p["nav_station_locks"].is_object() && p["nav_station_locks"].size() > 0) apply_hint_security(rom, p["nav_station_locks"]);
        if (p["room_names"].is_array() && p["room_names"].size() > 0) write_room_names(rom, text, p["room_names"]);
        if (p["credits_text"].is_array() && p["credits_text"].size() > 0)
            write_credits(rom, apworld_dir + "/mars_patcher/mf/constants/credits_lines.py", p["credits_text"]);

        // misc_patches.py
        // misc_patches.py: single-byte switches and small code edits.
        if (flag(p, "disable_demos")) rom.write16(0x87436, 0xE013);
        if (flag(p, "instant_unmorph")) rom.write8(rom.read_ptr(reserved(INSTANT_MORPH_FLAG_POINTER_ADDR)), 1);
        if (flag(p, "skip_door_transitions")) {
            rom.write32(0x69500, 0x3000BDE);
            rom.write8(0x694E2, 0xC);
        }
        if (flag(p, "stereo_default", true)) rom.write8(rom.read_ptr(reserved(DEFAULT_STEREO_FLAG_POINTER_ADDR)), 1);
        if (flag(p, "disable_music") || flag(p, "disable_sound_effects") || p.contains("environmental_damage") ||
            p.contains("missile_limit") || p.contains("rng") || p.contains("level_edits") || p.contains("minimap_edits") ||
            p.contains("door_locks"))
            fail("the patch uses a MARS feature QuadM's Fusion writer does not port yet");
        if (flag(p, "nerf_gerons")) ips_apply(read_file(asm_dir + "/nerf_geron_weakness.ips"), rom.data);
        if (flag(p, "use_alternative_hud_health_layout")) rom.write8(rom.read_ptr(reserved(USE_ALTERNATIVE_HUD_DISPLAY)), 1);
        if (flag(p, "use_toggle_for_secondary_weapon_selection"))
            rom.write8(rom.read_ptr(reserved(USE_TOGGLE_FOR_SECONDARY_WEAPON_SELECTION)), 1);
        if (flag(p, "unexplored_map")) {
            ips_apply(read_file(asm_dir + "/unhidden_map.ips"), rom.data);
            if (!flag(p, "hide_doors_on_minimap")) ips_apply(read_file(asm_dir + "/unhidden_map_doors.ips"), rom.data);
        }
        if (flag(p, "reveal_hidden_tiles")) rom.write8(rom.read_ptr(reserved(REVEAL_HIDDEN_TILES_ADDR)), 1);

        apply_minimap_edits(rom, Json::parse(read_text(data_dir + "/base_minimap_edits.json")));

        write_seed_hash(rom, text, p["seed_hash"].as_string());
        if (p["title_text"].is_array() && p["title_text"].size() > 0) write_title_text(rom, p["title_text"]);

        if (p.contains("quadm_standins")) add_standins(rom, p["quadm_standins"]);

        // Rom.py call_mars, after MARS: ROM name and version bytes (QuadM writes the 3 version
        // bytes in place; upstream's 2-byte slices grow the ROM, DECISIONS.md #19)
        {
            std::string name = p["rom_name"].as_string().substr(0, 20);
            std::vector<uint8_t> nb(name.begin(), name.end());
            nb.resize(20, 0);
            rom.write_bytes(static_cast<uint32_t>(tmpl["rom_name_addr"].as_int()), nb);
            std::vector<uint8_t> ver;
            std::string v = tmpl["source"]["world_version"].as_string();
            size_t a = 0;
            while (a <= v.size()) {
                size_t b = v.find('.', a);
                if (b == std::string::npos) b = v.size();
                ver.push_back(static_cast<uint8_t>(std::stoi(v.substr(a, b - a))));
                a = b + 1;
            }
            rom.write_bytes(static_cast<uint32_t>(tmpl["generation_version_addr"].as_int()), ver);
            rom.write_bytes(static_cast<uint32_t>(tmpl["patching_version_addr"].as_int()), ver);
        }
        out = std::move(rom.data);
    } catch (const std::exception &e) {
        error = std::string("Fusion patch: ") + e.what();
        return false;
    }
    return true;
}

// Apply at launch so existing slots get the dialogue without rebuilding their seeded ROM.
// Appending leaves all other messages and offsets used by existing saves and snapshots intact.
bool set_terminal_hint_dialogue(std::vector<uint8_t> &image, const std::string &apworld_dir, HintStation station,
                                std::string &error) {
    if (station == HintStation::None) return true;
    Rom rom;
    rom.data.swap(image);
    try {
        const bool nexus = station == HintStation::Nexus;
        const uint32_t entry = terminal_entry(navigation_table(rom, "ENGLISH"), nexus ? "MAIN_DECK_WEST" : "OPERATIONS_DECK");
        if (size_t(entry) + 8 > rom.data.size()) fail("invalid Fusion navigation table");
        Text text;
        text.load(apworld_dir + "/mars_patcher/mf/data/char_map_mf.json");
        const auto message = text.encode(rom, MessageType::CONTINUOUS, nexus ? "Check your terminal for the Power Bomb Data location."
                                                                             : "Check your terminal for Infant Metroid locations.");
        // Randomized Fusion ROMs are word-aligned and the GBA cartridge window is 32 MiB.
        const auto offset = rom.data.size();
        const size_t padded = (message.size() + 3) & ~size_t(3);
        if (offset % 4 || offset + padded > 0x2000000) fail("unexpected Fusion ROM size");
        rom.data.resize(offset + padded);
        std::copy(message.begin(), message.end(), rom.data.begin() + offset);
        rom.write_ptr(entry, static_cast<uint32_t>(offset));
        rom.write_ptr(entry + 4, static_cast<uint32_t>(offset));
    } catch (const std::exception &e) {
        rom.data.swap(image);
        error = e.what();
        return false;
    }
    rom.data.swap(image);
    return true;
}

// ---------------------------------------------------------------- QuadM seed file -> MARS patch dict

// The apworld's generate_output for QuadM's seed: each Fusion location's item as MARS
// names it (with sprite, jingle and pickup text), and the template's fixed options. Items
// from other games get a look-alike sprite or QuadM's stand-in (#31) and their labeled
// name as the message.
bool patch_from_seed(const Json &seed, const Json &tmpl, Json &patch, std::string &error, const std::string &bank_dir) {
    const sprites::Bank bank(bank_dir);
    Json standins = Json::array();   // [owner, item, png path] per stand-in, by number
    constexpr size_t kMaxStandins = 127 - 36;   // sprite numbers stay below 128 (add_standins)
    bool missiles_native = false;   // more different items than room: missiles keep their look-alike
    {
        std::set<std::string> distinct;
        for (const auto &[name, pl] : seed["games"]["m4"]["placements"].members())
            if (pl["game"].as_string() != "m4" && !tmpl["locations"][name]["major"].as_bool() &&
                bank.has(pl["game"].as_string(), pl["item"].as_string()))
                distinct.insert(pl["game"].as_string() + "/" + pl["item"].as_string());
        missiles_native = distinct.size() > kMaxStandins;
    }
    const Json &game = seed["games"]["m4"];
    if (!game.is_object()) {
        error = "the seed has no Fusion entry";
        return false;
    }
    auto escape = [](const std::string &s) {  // Locations.escape_string
        std::string o;
        for (char c : s) {
            if (c == '\\' || c == '[' || c == ']') o += '\\';
            o += c;
        }
        return o;
    };
    Json majors = Json::array(), minors = Json::array();
    const Json &locs = tmpl["locations"], &items = tmpl["items"], &off = tmpl["offworld"];
    for (const auto &[name, pl] : game["placements"].members()) {
        const Json &loc = locs[name];
        if (!loc.is_object()) {
            error = "unknown Fusion location '" + name + "'";
            return false;
        }
        const std::string owner = pl["game"].as_string(), item_name = pl["item"].as_string();
        std::string mars, sprite, jingle;
        Json message;
        if (owner == "m4") {
            const Json &it = items[item_name];
            if (!it.is_object()) {
                error = "unknown Fusion item '" + item_name + "'";
                return false;
            }
            mars = it["mars"].as_string();
            sprite = it["sprite"].as_string();
            jingle = it["jingle"].as_string();
        } else {
            // another QuadM game's item: the apworld's look-alike sprite when it has one (QuadM's own
            // table for AM2R, which the apworld doesn't know), else the AP logo for its
            // classification; the pickup text is its labeled name
            static const std::map<std::string, std::string> am2r = {
                {"Bombs", "BOMBS"}, {"Charge Beam", "CHARGE_BEAM"}, {"Energy Tank", "ENERGY_TANK"},
                {"Gravity Suit", "GRAVITY_SUIT"}, {"Hi Jump", "HI_JUMP"}, {"Ice Beam", "ICE_BEAM"},
                {"Metroid", "INFANT_METROID"}, {"Missile", "MISSILE_TANK"}, {"Plasma Beam", "PLASMA_BEAM"},
                {"Power Bomb", "POWER_BOMB_TANK"}, {"Screw Attack", "SCREW_ATTACK"}, {"Space Jump", "SPACE_JUMP"},
                {"Spazer", "WIDE_BEAM"}, {"Speed Booster", "SPEED_BOOSTER"}, {"Spring Ball", "HI_JUMP"},
                {"Super Missile", "SUPER_MISSILES"}, {"Varia Suit", "VARIA_SUIT"}, {"Wave Beam", "WAVE_BEAM"},
                {"Morph Ball", "MORPH_BALL"}};
            const bool prog = pl["progression"].is_bool() && pl["progression"].as_bool();
            mars = "NONE";
            jingle = off[prog || !off["jingle_filler"].is_string() ? "jingle" : "jingle_filler"].as_string();
            const std::string ap_game = off["ap_games"][owner].is_string() ? off["ap_games"][owner].as_string() : owner;
            const Json &s = off["sprites"][ap_game][item_name];
            auto a = am2r.find(item_name);
            size_t k = 0;   // one stand-in per item
            while (k < standins.size() && !(standins[k][0].as_string() == owner && standins[k][1].as_string() == item_name)) ++k;
            if (!loc["major"].as_bool() && bank.has(owner, item_name) &&
                !(missiles_native && sprites::is_missile_expansion(owner, item_name)) &&
                (k < standins.size() || standins.size() < kMaxStandins)) {   // its own sprite, converted (#31, #32)
                if (k == standins.size()) {
                    Json st = Json::array();
                    st.push_back(owner);
                    st.push_back(item_name);
                    st.push_back(bank.path(owner, item_name));
                    standins.push_back(st);
                }
                sprite = "QUADM_" + std::to_string(k);
            }
            else if (s.is_string()) sprite = s.as_string();
            else if (owner == "m2" && a != am2r.end()) sprite = a->second;
            else if (owner == "m1" && item_name == "Hi-Jump") sprite = "HI_JUMP";   // upstream's table says "Hi-Jump Boots"
            else sprite = off[prog || !off["default_sprite_filler"].is_string() ? "default_sprite" : "default_sprite_filler"].as_string();
            message = Json::object();
            Json langs = Json::object();
            langs.set("ENGLISH", escape(labeled_item_name(owner, item_name)));
            message.set("languages", langs);
            message.set("kind", "CUSTOM_MESSAGE");
        }
        Json e = Json::object();
        if (loc["major"].as_bool()) {
            e.set("source", loc["source"]);
            e.set("item", mars);
            e.set("jingle", jingle);
        } else {
            for (const char *k : {"area", "room", "block_x", "block_y"}) e.set(k, loc[k]);
            e.set("item", mars);
            e.set("item_sprite", sprite);
            e.set("jingle", jingle);
        }
        if (!message.is_null()) e.set("item_messages", message);
        (loc["major"].as_bool() ? majors : minors).push_back(e);
    }
    patch = Json::object();
    const std::string seed_hex = seed["seed"].as_string();
    patch.set("seed_hash", seed_hex.size() >= 8 ? seed_hex.substr(seed_hex.size() - 8) : seed_hex);
    Json l = Json::object();
    l.set("major_locations", majors);
    l.set("minor_locations", minors);
    patch.set("locations", l);
    for (const auto &[k, v] : tmpl["patch"].members()) patch.set(k, v);
    patch.set("rom_name", "QDM" + seed_hex);
    if (standins.size()) patch.set("quadm_standins", standins);
    return true;
}

}  // namespace quadm::mf
