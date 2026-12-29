// SPDX-License-Identifier: GPL-3.0-or-later
// Port of the seed-dependent part of the Super Metroid apworld's writer (Archipelago 0.6.8
// worlds/sm, VARIA randomizer rom/rompatcher.py, rom/ips.py, rom/rom.py; MIT / GPL-3.0).
#include "sm_patch.h"
#include "sm_title_art.h"
#include "sprites.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace quadm::sm {

namespace {

// Every error in the writer throws; the entry points catch it and report the message.
[[noreturn]] void fail(const std::string &msg) { throw std::runtime_error(msg); }

std::vector<uint8_t> read_file(const std::string &path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) fail("cannot read " + path);
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

// Bytes from a hex string (the template keeps small byte blocks that way).
std::vector<uint8_t> from_hex(const std::string &h) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i + 1 < h.size(); i += 2) out.push_back(static_cast<uint8_t>(std::stoi(h.substr(i, 2), nullptr, 16)));
    return out;
}

// ---------------------------------------------------------------- CPython random (MT19937)

// CPython's random.Random, bit for bit: MT19937 seeded the way random.seed(int) does
// (init_by_array over the seed's 32-bit words) and randrange's rejection sampling. VARIA
// makes some seed-dependent choices with Python's random, so QuadM must draw the same
// numbers to write the same ROM.
class PyRandom {
    uint32_t mt[624];
    int idx = 625;
    void init_genrand(uint32_t s) {
        mt[0] = s;
        for (int i = 1; i < 624; ++i) mt[i] = 1812433253u * (mt[i - 1] ^ (mt[i - 1] >> 30)) + static_cast<uint32_t>(i);
        idx = 624;
    }
    void init_by_array(const std::vector<uint32_t> &key) {
        init_genrand(19650218u);
        size_t i = 1, j = 0;
        size_t k = std::max<size_t>(624, key.size());
        for (; k; --k) {
            mt[i] = (mt[i] ^ ((mt[i - 1] ^ (mt[i - 1] >> 30)) * 1664525u)) + key[j] + static_cast<uint32_t>(j);
            ++i;
            ++j;
            if (i >= 624) {
                mt[0] = mt[623];
                i = 1;
            }
            if (j >= key.size()) j = 0;
        }
        for (k = 623; k; --k) {
            mt[i] = (mt[i] ^ ((mt[i - 1] ^ (mt[i - 1] >> 30)) * 1566083941u)) - static_cast<uint32_t>(i);
            ++i;
            if (i >= 624) {
                mt[0] = mt[623];
                i = 1;
            }
        }
        mt[0] = 0x80000000u;
    }

public:
    explicit PyRandom(uint64_t seed) {  // random.seed(int): key = 32-bit words of abs(seed)
        std::vector<uint32_t> key;
        if (seed == 0) key.push_back(0);
        while (seed) {
            key.push_back(static_cast<uint32_t>(seed & 0xFFFFFFFFu));
            seed >>= 32;
        }
        init_by_array(key);
    }
    uint32_t genrand() {
        if (idx >= 624) {
            for (int kk = 0; kk < 624; ++kk) {
                uint32_t y = (mt[kk] & 0x80000000u) | (mt[(kk + 1) % 624] & 0x7fffffffu);
                mt[kk] = mt[(kk + 397) % 624] ^ (y >> 1) ^ ((y & 1) ? 0x9908b0dfu : 0u);
            }
            idx = 0;
        }
        uint32_t y = mt[idx++];
        y ^= y >> 11;
        y ^= (y << 7) & 0x9d2c5680u;
        y ^= (y << 15) & 0xefc60000u;
        y ^= y >> 18;
        return y;
    }
    // A uniform number below n: the smallest number of random bits that covers n, redrawn
    // while too big (Python's _randbelow_with_getrandbits).
    uint32_t randbelow(uint32_t n) {  // _randbelow_with_getrandbits, n < 2^32
        int k = 0;
        for (uint64_t v = n; v; v >>= 1) ++k;
        uint32_t r;
        do r = k == 32 ? genrand() : genrand() >> (32 - k);
        while (r >= n);
        return r;
    }
};

// ---------------------------------------------------------------- rom/ips.py

// rom/ips.py: an IPS record (an address and its bytes, or an RLE byte and count).
struct Record {
    uint32_t address;
    bool rle = false;
    uint32_t rle_count = 0;
    std::vector<uint8_t> data;
};
using Patch = std::vector<Record>;

// Reads an IPS file: "PATCH", then records (3-byte address, 2-byte size, data; size 0
// means RLE: 2-byte count and one byte), until "EOF".
Patch load_ips(const std::string &path) {
    auto f = read_file(path);
    if (f.size() < 5 || std::memcmp(f.data(), "PATCH", 5) != 0) fail("Not a valid IPS patch file: " + path);
    Patch p;
    size_t i = 5;
    while (true) {
        if (i + 3 > f.size()) fail("IPS file ends early: " + path);
        if (std::memcmp(&f[i], "EOF", 3) == 0) break;
        Record r;
        r.address = (static_cast<uint32_t>(f[i]) << 16) | (f[i + 1] << 8) | f[i + 2];
        size_t len = (f.at(i + 3) << 8) | f.at(i + 4);
        i += 5;
        uint32_t rle_count = 0;
        if (len == 0) {
            rle_count = (f.at(i) << 8) | f.at(i + 1);
            i += 2;
            len = 1;
        }
        if (i + len > f.size()) fail("IPS file ends early: " + path);
        r.data.assign(f.begin() + static_cast<long>(i), f.begin() + static_cast<long>(i + len));
        i += len;
        if (rle_count > 0) {  // IPS_Patch.load: a zero RLE count reads as a 1-byte record
            r.rle = true;
            r.rle_count = rle_count;
        }
        p.push_back(std::move(r));
    }
    return p;
}

// IPS_Patch(patchDict): records per entry, split at 0xFFFF bytes
void add_dict_entry(Patch &p, uint32_t addr, const std::vector<uint8_t> &data) {
    const size_t max = 0xffff;
    size_t n = (data.size() + max - 1) / max;
    for (size_t i = 0; i < n; ++i) {
        size_t a = i * max, b = std::min((i + 1) * max, data.size());
        if (b > a) p.push_back({addr + static_cast<uint32_t>(a), false, 0,
                                std::vector<uint8_t>(data.begin() + static_cast<long>(a), data.begin() + static_cast<long>(b))});
    }
}

// FakeROM.ips(): contiguous runs of the direct writes, in address order
Patch direct_patch(const std::map<uint32_t, uint8_t> &direct) {
    Patch p;
    for (const auto &[a, v] : direct) {
        if (!p.empty() && p.back().address + p.back().data.size() == a) p.back().data.push_back(v);
        else p.push_back({a, false, 0, {v}});
    }
    return p;
}

// IPS_Patch.toDict over the merged records, then SMProcedurePatch's token writes
// VARIA merges all its patches into one address -> bytes dict before writing (a later
// record at the same address replaces the earlier one, or overwrites its start when
// shorter), then writes them in first-seen order with Python's bytearray slice semantics,
// which can grow the ROM. Reproduced exactly, since the order and overlaps matter.
void apply_merged(const std::vector<Patch> &patches, std::vector<uint8_t> &rom) {
    std::vector<std::pair<uint32_t, std::vector<uint8_t>>> ret;
    std::unordered_map<uint32_t, size_t> index;
    for (const Patch &p : patches)
        for (const Record &r : p) {
            std::vector<uint8_t> v = r.rle ? std::vector<uint8_t>(r.rle_count, r.data.at(0)) : r.data;
            auto it = index.find(r.address);
            if (it == index.end()) {
                index[r.address] = ret.size();
                ret.emplace_back(r.address, std::move(v));
            } else {
                std::vector<uint8_t> &cur = ret[it->second].second;
                if (cur.size() > v.size()) std::copy(v.begin(), v.end(), cur.begin());
                else cur = std::move(v);
            }
        }
    for (const auto &[addr, v] : ret) {  // bytearray slice assignment
        size_t s = std::min<size_t>(addr, rom.size()), e = std::min<size_t>(static_cast<size_t>(addr) + v.size(), rom.size());
        if (e < s) e = s;
        rom.erase(rom.begin() + static_cast<long>(s), rom.begin() + static_cast<long>(e));
        rom.insert(rom.begin() + static_cast<long>(s), v.begin(), v.end());
    }
}

// The SNES header checksum over a ROM whose size isn't a power of two: the first
// power-of-two part summed, the rest summed recursively and mirrored up to that size.
uint32_t mirror_sum(const uint8_t *start, size_t length, size_t mask = 0x800000) {
    while (!(length & mask) && mask) mask >>= 1;
    uint32_t part1 = 0;
    for (size_t i = 0; i < std::min(mask, length); ++i) part1 += start[i];
    part1 &= 0xFFFF;
    uint64_t part2 = 0;
    size_t next = length - mask;
    if (next) {
        part2 = mirror_sum(start + mask, next, mask >> 1);
        while (next < mask) {
            next += next;
            part2 += part2;
        }
    }
    return static_cast<uint32_t>((part1 + part2) & 0xFFFF);
}

// ---------------------------------------------------------------- rom/rompatcher.py (seed part)

// A LoROM SNES address ($80-$FF banks, $8000-$FFFF) as a file offset; 0 if not in ROM.
uint32_t snes_to_pc(uint32_t b) {
    uint32_t b1 = b >> 16, b2 = b & 0xFFFF;
    if (b1 < 0x80 || b2 < 0x8000) return 0;
    uint32_t a1 = (b1 - 0x80) >> 1;
    uint32_t a2 = (b1 & 1) == 0 ? (b2 & 0x7FFF) : b2;
    return (a1 << 16) | a2;
}

// rompatcher.py: an item as VARIA describes it (name, type, category, class), its PLM id
// and the beam/equipment bits it sets.
struct Item {
    std::string name, type, category, cls;
    int id = -1;
    int beam_bits = 0, item_bits = 0;
};

// An item at a location (by VARIA's id), and whether it's a boss or progression item.
struct ItemLoc {
    Item item;
    std::string location;
    int loc_id = -1;
    bool boss = false;
    bool advancement = true;
};

// VARIA writes through a FakeROM that just records each byte written (address -> byte);
// those writes become one more patch, merged with the IPS files in apply_merged.
struct Writer {
    std::map<uint32_t, uint8_t> direct;
    uint32_t address = 0;
    void seek(uint32_t a) { address = a; }
    void write_byte(uint32_t v) { direct[address++] = static_cast<uint8_t>(v & 0xFF); }
    void write_word(uint32_t v) {
        write_byte(v & 0xFF);
        write_byte((v >> 8) & 0xFF);
    }
    // 16-bit words from `a` on (credits tiles).
    void patch_bytes(uint32_t a, const std::vector<int> &arr) {
        seek(a);
        for (int w : arr) {
            if (w < 0 || w > 0xFFFF) fail("credits character out of range");
            write_word(static_cast<uint32_t>(w));
        }
    }
    // A character of the credits' small font: the tile (letters from 'A', a few punctuation
    // tiles) with its palette in the high byte; space is tile 0x7F with no palette.
    static int credits_char(int color, char c) {
        int ib;
        switch (c) {
        case ' ': ib = 0x7f; break;
        case '!': ib = 0x1F; break;
        case ':': ib = 0x1E; break;
        case '\\': ib = 0x1D; break;
        case '_': ib = 0x1C; break;
        case ',': ib = 0x1B; break;
        case '.': ib = 0x1A; break;
        default: ib = static_cast<unsigned char>(c) - 0x41;
        }
        return ib == 0x7F ? 0x007F : (color << 8) + ib;
    }
    // A character of the credits' big font, drawn in two rows (top and bottom halves); upper
    // and lower case pick different tile ranges.
    static int credits_char_big(char c, bool top) {
        int ib = -1;
        if (c == ' ') ib = 0x7F;
        else if (c == '\'') ib = top ? 0x4A : 0x7F;
        else if (c == '"') ib = top ? 0x4B : 0x7F;
        else if (c == '.') ib = top ? 0x7F : 0x5A;
        else if (c == '%') ib = top ? 0x6A : 0x7A;
        int b = static_cast<unsigned char>(c);
        if (b >= 'A' && b <= 'P') ib = b - 0x21;
        else if (b >= 'Q' && b <= 'Z') ib = b - 0x11;
        else if (b >= 'a' && b <= 'p') ib = b - 0x31;
        else if (b >= 'q' && b <= 'z') ib = b - 0x21;
        else if (b >= '0' && b <= '9') ib = top ? b + 0x30 : b + 0x40;
        if (ib < 0) fail(std::string("no big credits character for '") + c + "'");
        return ib;
    }
    void credits_string(uint32_t a, int color, const std::string &s) {
        std::vector<int> arr;
        for (char c : s) arr.push_back(credits_char(color, c));
        patch_bytes(a, arr);
    }
    void credits_string_big(uint32_t a, const std::string &s, bool top) {
        std::vector<int> arr;
        for (char c : s) arr.push_back(credits_char_big(c, top));
        patch_bytes(a, arr);
    }
};

// printf into a string, for VARIA's %2d-style credits fields.
std::string fmt(const char *f, ...) __attribute__((format(printf, 1, 2)));
std::string fmt(const char *f, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof buf, f, ap);
    va_end(ap);
    return buf;
}

std::string upper(std::string s) {
    for (char &c : s)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    return s;
}

// VARIA's credits string for an item name (left-aligned in 32 columns) or a location
// (right-aligned after a dotted leader): upper case, only the characters the font has,
// at most 30 of them.
std::string prepare_string(const std::string &in, bool is_item) {
    std::string s;
    for (char c : upper(in)) {  // regex [^A-Z0-9\.,'!: ]+ removed
        bool keep = (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == ',' || c == '\'' || c == '!' ||
                    c == ':' || c == ' ';
        if (keep) s += c;
    }
    size_t a = s.find_first_not_of(' '), b = s.find_last_not_of(' ');
    s = a == std::string::npos ? "" : s.substr(a, b - a + 1);  // str.strip() (only spaces remain)
    std::string head = s.substr(0, 30);
    if (is_item) {
        s = " " + head;
        if (s.size() < 32) s += std::string(32 - s.size(), ' ');
    } else {
        std::string t = " " + head + " ";
        if (t.size() < 31) t = std::string(31 - t.size(), '.') + t;
        s = " " + t;
    }
    return s;
}

// VARIA's spoiler in the credits (at $DE:D240): each major item and the first Missile,
// Super and Power Bomb with where it was placed, two lines per item. Items on the
// progression path come first, lettered A, B, ... in the order they are needed; blank
// lines fill the rest of the table.
void write_spoiler(Writer &w, const std::vector<ItemLoc> &item_locs, const std::vector<ItemLoc> &prog_locs) {
    std::vector<const ItemLoc *> f;
    for (const ItemLoc &il : item_locs) {
        const std::string &c = il.item.category;
        if (c != "Ammo" && c != "Nothing" && c != "Energy" && c != "Boss") f.push_back(&il);
    }
    for (const char *t : {"Missile", "Super", "PowerBomb"}) {
        const ItemLoc *found = nullptr;
        for (const ItemLoc &il : prog_locs)
            if (il.item.type == t) {
                found = &il;
                break;
            }
        if (!found)
            for (const ItemLoc &il : item_locs)
                if (il.item.type == t) {
                    found = &il;
                    break;
                }
        if (found) f.push_back(found);
    }
    std::map<std::string, std::string> locs;
    for (const ItemLoc *il : f) locs[il->item.name] = il->location;

    const uint32_t start = snes_to_pc(0xded240);
    uint32_t address = start;
    std::vector<std::string> items = {"Missile", "Super Missile", "Power Bomb", "Charge Beam", "Ice Beam", "Wave Beam",
                                      "Spazer", "Plasma Beam", "Varia Suit", "Gravity Suit", "Morph Ball", "Bomb",
                                      "Spring Ball", "Screw Attack", "Hi-Jump Boots", "Space Jump", "Speed Booster",
                                      "Grappling Beam", "X-Ray Scope"};
    std::map<std::string, std::string> display;
    std::vector<std::string> prog_names;
    for (const ItemLoc &il : prog_locs)
        if (il.item.category != "Boss") prog_names.push_back(il.item.name);
    size_t idx = 0;
    for (size_t i = 0; i < prog_names.size(); ++i) {
        const std::string &item = prog_names[i];
        auto it = std::find(items.begin(), items.end(), item);
        if (it != items.end() && !display.count(item)) {
            items.erase(it);
            items.insert(items.begin() + static_cast<long>(idx), item);
            display[item] = std::string(1, static_cast<char>('A' + i)) + ": " + item;
            ++idx;
        }
    }
    for (const std::string &item : items) {
        auto l = locs.find(item);
        if (l == locs.end()) continue;
        auto d = display.find(item);
        w.credits_string(address, 0x04, prepare_string(d != display.end() ? d->second : item, true));
        w.credits_string(address + 0x40, 0x18, prepare_string(l->second, false));
        address += 0x80;
    }
    while (address < start + items.size() * 0x80) {
        w.credits_string(address, 0x04, prepare_string("", true));
        w.credits_string(address + 0x40, 0x18, prepare_string("", true));
        address += 0x80;
    }
    w.patch_bytes(address, {0, 0, 0, 0});
}

// VARIA's settings page in the credits (at $CE:B6C0 and $CE:BC40): location and item
// counts, ammo and tank counts, the options QuadM sets (suits restriction, morph
// placement, super fun), the ammo distribution and the share of ammo and energy against
// the vanilla totals (66 packs, 18 tanks).
void write_rando_settings(Writer &w, const Json &rs, const std::vector<ItemLoc> &item_locs) {
    auto qty = [&](const char *t) {
        int n = 0;
        for (const ItemLoc &il : item_locs)
            if (il.item.type == t) ++n;
        return n;
    };
    double q[3];
    const char *minors[3] = {"Missile", "Super", "PowerBomb"};
    double min_qty = 100;
    for (int i = 0; i < 3; ++i) {
        q[i] = std::max(qty(minors[i]), 1);
        if (q[i] < min_qty) min_qty = q[i];
    }
    double prop[3];
    for (int i = 0; i < 3; ++i) prop[i] = q[i] / min_qty;
    double total_ammo = q[0] + q[1] + q[2];
    int total_item_locs = 0, total_nothing = 0;
    for (const ItemLoc &il : item_locs) {
        if (!il.boss) ++total_item_locs;
        if (il.item.category == "Nothing") ++total_nothing;
    }
    int total_energy = qty("ETank") + qty("Reserve");
    double total_majors = std::max(total_item_locs - total_energy - total_ammo - total_nothing, 0.0);
    uint32_t a = snes_to_pc(0xceb6c0);
    std::string v = fmt("%2d", total_item_locs);
    w.credits_string_big(a, " ITEM LOCATIONS              " + v + " ", true);
    a += 0x40;
    w.credits_string_big(a, " item locations ............ " + v + " ", false);
    a += 0x40;
    std::string maj = fmt("%2d", static_cast<int>(total_majors)), ht = fmt("%2d", total_energy),
                ammo = fmt("%2d", static_cast<int>(total_ammo)), blank = fmt("%2d", total_nothing);
    w.credits_string_big(a, "  MAJ " + maj + " EN " + ht + " AMMO " + ammo + " BLANK " + blank + " ", true);
    a += 0x40;
    w.credits_string_big(a, "  maj " + maj + " en " + ht + " ammo " + ammo + " blank " + blank + " ", false);
    a += 0x40;
    std::string pbs = fmt("%2d", static_cast<int>(q[2])), miss = fmt("%2d", static_cast<int>(q[0])),
                sup = fmt("%2d", static_cast<int>(q[1]));
    w.credits_string_big(a, " AMMO PACKS  MI " + miss + " SUP " + sup + " PB " + pbs + " ", true);
    a += 0x40;
    w.credits_string_big(a, " ammo packs  mi " + miss + " sup " + sup + " pb " + pbs + " ", false);
    a += 0x40;
    std::string et = fmt("%2d", qty("ETank")), res = fmt("%2d", qty("Reserve"));
    w.credits_string_big(a, " HEALTH TANKS         E " + et + " R " + res + " ", true);
    a += 0x40;
    w.credits_string_big(a, " health tanks ......  e " + et + " r " + res + " ", false);
    a += 0x80;
    auto rjust = [](const std::string &s, size_t n, char c) { return s.size() >= n ? s : std::string(n - s.size(), c) + s; };
    std::string na = " NA";
    w.credits_string(a, 0x04, " PROGRESSION SPEED ...." + rjust(na, 8, '.') + " ");
    a += 0x40;
    w.credits_string(a, 0x04, " PROGRESSION DIFFICULTY " + rjust(na, 7, '.') + " ");
    a += 0x80;
    w.credits_string(a, 0x04, std::string(" SUITS RESTRICTION ........") + (rs["suits_restriction"].as_bool() ? ". ON" : " OFF"));
    a += 0x40;
    w.credits_string(a, 0x04, " MORPH PLACEMENT ....." + rjust(" " + upper(rs["morph"].as_string()), 9, '.'));
    a += 0x40;
    auto fun = [&](const char *k) {
        for (const Json &f : rs["super_fun"].items())
            if (f.as_string() == k) return true;
        return false;
    };
    for (const auto &[label, key] : std::vector<std::pair<const char *, const char *>>{
             {" SUPER FUN COMBAT .........", "Combat"}, {" SUPER FUN MOVEMENT .......", "Movement"}, {" SUPER FUN SUITS ..........", "Suits"}}) {
        w.credits_string(a, 0x04, std::string(label) + (fun(key) ? ". ON" : " OFF"));
        a += 0x40;
    }
    std::string dist = fmt("%.1f %.1f %.1f", prop[0], prop[1], prop[2]);
    w.credits_string_big(a, " AMMO DISTRIBUTION  " + dist + " ", true);
    a += 0x40;
    w.credits_string_big(a, " ammo distribution  " + dist + " ", false);
    a = snes_to_pc(0xcebc40);
    int ammo_pct = static_cast<int>(100 * total_ammo / 66), energy_pct = static_cast<int>(100.0 * total_energy / 18);
    w.credits_string_big(a, fmt(" AVAILABLE AMMO %3d%% ENERGY %3d%%", ammo_pct, energy_pct), true);
    a += 0x40;
    w.credits_string_big(a, fmt(" available ammo %3d%% energy %3d%%", ammo_pct, energy_pct), false);
}

// The Morph Ball's eye door (Torizo-style) opens when Samus has the item at Morph Ball's
// location: VARIA rewrites its check (two copies of the code) to test that item: its
// counter or bit field, compare or bit test, and the value.
void patch_morph_ball_eye(Writer &w, const Item &item) {
    bool ammo = item.category == "Ammo", beam = item.beam_bits != 0;
    uint32_t cat;
    if (beam) cat = 0xA8;
    else if (item.type == "ETank") cat = 0xC4;
    else if (item.type == "Reserve") cat = 0xD4;
    else if (item.type == "Missile") cat = 0xC8;
    else if (item.type == "Super") cat = 0xCC;
    else if (item.type == "PowerBomb") cat = 0xD0;
    else cat = 0xA4;
    uint32_t comp, branch;
    if (item.category == "Energy" || ammo) {
        comp = 0xC9;
        branch = 0x30;
    } else {
        comp = 0x89;
        branch = 0xF0;
    }
    uint32_t operand;
    if (item.type == "ETank") operand = 0x65;
    else if (item.type == "Reserve" || ammo) operand = 0x1;
    else if (beam) operand = static_cast<uint32_t>(item.beam_bits);
    else operand = static_cast<uint32_t>(item.item_bits);
    for (uint32_t off : {snes_to_pc(0xa890e6), snes_to_pc(0xa8e8b2)}) {
        w.seek(off);
        w.write_byte(cat);
        w.seek(off + 2);
        w.write_byte(comp);
        w.write_word(operand);
        w.write_byte(branch);
    }
}

}  // namespace

// (sm_patch.h) The first `count` values of random.seed(seed); randint(0, 0xFFFF), for tests.
std::vector<uint32_t> python_randint16(uint64_t seed, int count) {
    PyRandom r(seed);
    std::vector<uint32_t> out;
    for (int i = 0; i < count; ++i) out.push_back(r.randbelow(0x10000));
    return out;
}

// ---------------------------------------------------------------- another QuadM game's items

// Another QuadM game's item at a Super Metroid location: whose, which, whether it's
// progression, and the bank sprite to convert if available.
struct Foreign {
    int loc_id = -1;
    std::string owner, item;
    bool progression = false;
    std::string png;
};

// QuadM's row in the ROM's player tables, after upstream's Archipelago (0) and own player (1).
constexpr uint8_t kQuadmPlayerIndex = 2;

// A text file, whole.
std::string read_text(const std::string &path) {
    auto f = read_file(path);
    return std::string(f.begin(), f.end());
}

// The Super Metroid item another game's item looks like (its id), or -1. QuadM's own table: the
// same item under another name, as the Zero Mission apworld's look-alikes do.
// Looks the item up in QuadM's table, then its Super Metroid id in the template.
int sm_lookalike(const std::string &owner, const std::string &item, const Json &items) {
    static const std::map<std::string, std::map<std::string, std::string>> table = {
        {"m1", {{"Energy Tank", "Energy Tank"}, {"Missile Tank", "Missile"}, {"Super Missile Tank", "Super Missile"},
                {"Power Bomb Tank", "Power Bomb"}, {"Charge Beam", "Charge Beam"}, {"Ice Beam", "Ice Beam"},
                {"Wave Beam", "Wave Beam"}, {"Plasma Beam", "Plasma Beam"}, {"Bomb", "Bomb"}, {"Varia Suit", "Varia Suit"},
                {"Gravity Suit", "Gravity Suit"}, {"Morph Ball", "Morph Ball"}, {"Speed Booster", "Speed Booster"},
                {"Hi-Jump", "Hi-Jump Boots"}, {"Screw Attack", "Screw Attack"}, {"Space Jump", "Space Jump"}}},
        {"m2", {{"Bombs", "Bomb"}, {"Charge Beam", "Charge Beam"}, {"Energy Tank", "Energy Tank"},
                {"Gravity Suit", "Gravity Suit"}, {"Hi Jump", "Hi-Jump Boots"}, {"Ice Beam", "Ice Beam"},
                {"Missile", "Missile"}, {"Plasma Beam", "Plasma Beam"}, {"Power Bomb", "Power Bomb"},
                {"Screw Attack", "Screw Attack"}, {"Space Jump", "Space Jump"}, {"Spazer", "Spazer"},
                {"Speed Booster", "Speed Booster"}, {"Spring Ball", "Spring Ball"}, {"Super Missile", "Super Missile"},
                {"Varia Suit", "Varia Suit"}, {"Wave Beam", "Wave Beam"}, {"Morph Ball", "Morph Ball"}}},
        {"m4", {{"Energy Tank", "Energy Tank"}, {"Missile Tank", "Missile"}, {"Power Bomb Tank", "Power Bomb"},
                {"Morph Ball", "Morph Ball"}, {"Charge Beam", "Charge Beam"}, {"Bomb Data", "Bomb"},
                {"Hi-Jump", "Hi-Jump Boots"}, {"Speed Booster", "Speed Booster"}, {"Varia Suit", "Varia Suit"},
                {"Wide Beam", "Spazer"}, {"Space Jump", "Space Jump"}, {"Plasma Beam", "Plasma Beam"},
                {"Gravity Suit", "Gravity Suit"}, {"Wave Beam", "Wave Beam"}, {"Screw Attack", "Screw Attack"},
                {"Ice Beam", "Ice Beam"}}}};
    auto g = table.find(owner);
    if (g == table.end()) return -1;
    auto it = g->second.find(item);
    if (it == g->second.end()) return -1;
    const Json &j = items[it->second];
    return j.is_object() && j["id"].is_number() ? static_cast<int>(j["id"].as_int()) : -1;
}

// Super Metroid's form of an item's labeled name: its font has no parentheses (the user,
// 2026-11-17): "CHARGE BEAM - M1".
std::string sm_label(const std::string &owner, const std::string &item) {
    if (owner == "none") return item;   // a shared majors check that holds nothing (#41)
    std::string label = owner;
    for (char &c : label) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return item + " - " + label;
}

// The apworld's convertToROMItemName: upper case, 26 columns centred, framed by 3 '_' each side,
// each character a 16-bit tile from its char map (unknown characters are blank).
std::vector<uint8_t> rom_item_name(std::string name) {
    static const std::map<char, uint16_t> cm = [] {
        std::map<char, uint16_t> m;
        for (int i = 0; i < 26; ++i) m[static_cast<char>('A' + i)] = static_cast<uint16_t>(0x3CE0 + i);
        for (int i = 0; i < 9; ++i) m[static_cast<char>('1' + i)] = static_cast<uint16_t>(0x3C00 + i);
        m['0'] = 0x3C09; m[' '] = 0x3C4E; m['!'] = 0x3CFF; m['?'] = 0x3CFE; m['\''] = 0x3CFD; m[','] = 0x3CFB;
        m['.'] = 0x3CFA; m['-'] = 0x3CCF; m['_'] = 0x000E; m['%'] = 0x3C0A;
        return m;
    }();
    for (char &c : name) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (name.size() > 26) name.resize(26);
    const size_t a = name.find_first_not_of(" \t\n\r"), b = name.find_last_not_of(" \t\n\r");
    name = a == std::string::npos ? std::string() : name.substr(a, b - a + 1);
    // Python's str.center(26): left = pad / 2 + (pad & 26 & 1), so the odd space goes right
    const size_t pad = 26 - name.size();
    const size_t left = pad / 2;
    name = std::string(left, ' ') + name + std::string(pad - left, ' ');
    name = "___" + name + "___";
    std::vector<uint8_t> out;
    for (char c : name) {
        auto it = cm.find(c);
        const uint16_t w = it == cm.end() ? 0x3C4E : it->second;
        out.push_back(static_cast<uint8_t>(w & 0xFF));
        out.push_back(static_cast<uint8_t>(w >> 8));
    }
    return out;
}


// ---------------------------------------------------------------- item colours, stand-ins

namespace {

// Super Metroid's LZ format (tileset palettes): command byte, 0xFF ends.
// The command's top 3 bits pick: 0 copy literal bytes, 1 repeat a byte, 2 alternate two
// bytes, 3 an incrementing byte, 4/5 copy (5 inverted) from an absolute output offset,
// 6/7 copy (7 inverted) from a relative one; 0xE0 commands carry a 10-bit length.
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

// States with item PLMs in QuadM's pinned Super Metroid base patch (bank $8F).
// Read each state's actual tileset and PLM list from the merged ROM. The PLM argument
// is the location ID, including where multiple states expose the same pickup.
std::map<int, std::set<int>> pickup_tilesets(const std::vector<uint8_t> &rom) {
    static constexpr uint16_t states[] = {
        0x93B7, 0x940B, 0x960C, 0x9668, 0x9787, 0x981B, 0x9835, 0x991A, 0x99CA, 0x9A06, 0x9ABC,
        0x9AE6, 0x9B68, 0x9BD5, 0x9C14, 0x9D26, 0x9E1E, 0x9E5F, 0x9EB1, 0x9ECB, 0x9F76, 0x9F90,
        0xA01E, 0xA05E, 0xA0DF, 0xA114, 0xA168, 0xA1E5, 0xA2DB, 0xA389, 0xA3BB, 0xA454, 0xA4BE,
        0xA4E7, 0xA6EF, 0xA795, 0xA89D, 0xA905, 0xA99F, 0xA9B9, 0xA9F2, 0xAA1B, 0xAA4E, 0xAAEB,
        0xAB48, 0xAB9C, 0xAC38, 0xAC67, 0xAC90, 0xACC0, 0xACFD, 0xAD28, 0xADBA, 0xADEB, 0xB295,
        0xB2AF, 0xB417, 0xB51D, 0xB567, 0xB5E2, 0xB663, 0xB6A5, 0xB6CE, 0xB6FB, 0xC9BA, 0xCADA,
        0xCB08, 0xCB22, 0xCC53, 0xCDD4, 0xCE1D, 0xCE6C, 0xCFD6, 0xD062, 0xD148, 0xD1EA, 0xD2B7,
        0xD4FC, 0xD52B, 0xD5B4, 0xD6DD, 0xD7A1, 0xD7BB, 0xD7F1, 0xD9B7};
    std::map<int, std::set<int>> result;
    auto word = [&](size_t p) { return rom.at(p) | (rom.at(p + 1) << 8); };
    for (uint16_t addr : states) {
        const size_t state = snes_to_pc(0x8F0000 | addr);
        const int set = rom.at(state + 3), list = word(state + 20);
        if (set >= 29 || list < 0x8000) fail("unexpected Super Metroid pickup room state");
        for (size_t p = snes_to_pc(0x8F0000 | list); word(p); p += 6) {
            const int type = word(p);
            if (type == 0xFC20 || type == 0xFC24 || type == 0xFC28)   // visible, Chozo, hidden
                result[word(p + 4)].insert(set);
        }
    }
    return result;
}

struct PickupPalette {
    std::array<uint16_t, 128> colors{};
    std::array<uint16_t, 8> allowed{};
};

PickupPalette pickup_palette(const std::vector<uint8_t> &rom, const std::set<int> &sets, uint32_t tileset_pointers) {
    // A pickup has the same tile data in every room state. A palette index is safe
    // for that pickup only if all its tilesets put the same colour at that index.
    PickupPalette palette;
    palette.allowed.fill(0xFFFE);   // colour zero is transparent
    for (int set : sets) {
        const size_t index = snes_to_pc(tileset_pointers) + 2 * set;
        const size_t p = snes_to_pc(0x8F0000 | rom.at(index) | rom.at(index + 1) << 8) + 6;
        const uint32_t addr = rom.at(p) | rom.at(p + 1) << 8 | uint32_t(rom.at(p + 2)) << 16;
        const auto bytes = sm_decompress(rom, snes_to_pc(addr));
        for (size_t c = 0; c < palette.colors.size(); ++c) {
            const uint16_t color = uint16_t(bytes.at(2 * c) | bytes.at(2 * c + 1) << 8);
            if (set == *sets.begin()) palette.colors[c] = color;
            else if (palette.colors[c] != color) palette.allowed[c / 16] &= ~(1u << (c % 16));
        }
    }
    return palette;
}

PickupPalette maprando_pickup_palette(const std::vector<uint8_t> &rom, const std::set<int> &sets) {
    auto palette = pickup_palette(rom, sets, 0x8FFD00);
    // MapRandomizer's map_area.asm sets these BG colors after decompressing the
    // tileset. The explored-map pair varies by area, even in the same tileset.
    palette.allowed[0] &= ~0x0600u;  // entries 9 and 10
    auto fixed = [&](unsigned index, uint16_t color) {
        palette.colors[index] = color;
        palette.allowed[index / 16] |= 1u << (index % 16);
    };
    fixed(0x0B, 0x7FFF);  // explored white
    const auto tank = snes_to_pc(0x82FFFE);
    fixed(0x0D, uint16_t(rom.at(tank) | rom.at(tank + 1) << 8));
    // Slot E can still take the tileset target color during a door transition.
    if (palette.colors[0x0E] != 0x7FFF) palette.allowed[0] &= ~(1u << 14);
    fixed(0x1D, 0x294A);  // unexplored map gray, light gray and white
    fixed(0x1E, 0x4631);
    fixed(0x1F, 0x7FFF);
    return palette;
}

void encode_pickup(const std::string &png, const PickupPalette &palette, std::vector<uint8_t> &tiles,
                   std::vector<uint8_t> &rows) {
    sprites::Sprite sprite;
    std::string err;
    if (!sprites::load_png(png, sprite, err)) fail(err);
    sprites::encode_snes(sprites::resample(sprite, 2), palette.colors.data(), 8, palette.allowed.data(), tiles, rows);
}

// The basepatch chooses graphics 21 + word 3 of the location record. Keep its first 23
// entries and append one PLM graphics entry per (sprite, room palette).
void write_standins(std::vector<uint8_t> &rom, const std::vector<Foreign> &foreign, uint32_t location_table) {
    if (std::none_of(foreign.begin(), foreign.end(), [](const Foreign &f) { return !f.png.empty(); })) return;
    const auto locations = pickup_tilesets(rom);
    std::map<std::set<int>, PickupPalette> palettes;
    std::map<std::pair<std::string, std::set<int>>, size_t> variants;
    constexpr uint32_t kEntries = 0x84F000, kTable = 0xB88800, kNewTable = 0xB88900;
    constexpr size_t kFirstBankCount = (0x10000 - 0xAF00) / 256;
    std::vector<uint8_t> table(rom.begin() + snes_to_pc(kTable), rom.begin() + snes_to_pc(kTable) + 46);
    auto write_free = [&](uint32_t addr, const std::vector<uint8_t> &data) {
        const auto p = snes_to_pc(addr);
        for (size_t i = 0; i < data.size(); ++i)
            if (rom.at(p + i) != 0xFF) fail("no free space for Super Metroid pickup graphics");
        std::copy(data.begin(), data.end(), rom.begin() + p);
    };
    for (const auto &f : foreign) {
        if (f.png.empty()) continue;
        const auto loc = locations.find(f.loc_id);
        if (loc == locations.end()) fail("no room palette for Super Metroid location " + std::to_string(f.loc_id));
        const auto &sets = loc->second;
        const auto [it, fresh] = variants.emplace(std::make_pair(f.png, sets), variants.size());
        const size_t k = it->second;
        if (fresh) {
            if (k >= 100) fail("too many Super Metroid pickup graphics");   // 100 pickup locations
            auto pal = palettes.find(sets);
            if (pal == palettes.end()) pal = palettes.emplace(sets, pickup_palette(rom, sets, 0x8FE7A7)).first;
            std::vector<uint8_t> tiles, rows;
            encode_pickup(f.png, pal->second, tiles, rows);
            const uint32_t gfx = k < kFirstBankCount ? 0x89AF00 + uint32_t(k) * 256
                                                     : 0xB89000 + uint32_t(k - kFirstBankCount) * 256;
            const uint32_t entry = kEntries + uint32_t(k) * 10;
            std::vector<uint8_t> record = {uint8_t(gfx), uint8_t(gfx >> 8)};
            record.insert(record.end(), rows.begin(), rows.end());
            write_free(gfx, tiles);
            write_free(entry, record);
            table.push_back(uint8_t(entry));
            table.push_back(uint8_t(entry >> 8));
        }
        const size_t word3 = location_table + f.loc_id * 8 + 6;
        rom.at(word3) = uint8_t(2 + k);
        rom.at(word3 + 1) = 0;
    }
    if (variants.size() > kFirstBankCount) {
        // The vanilla PLM loader queues DMA from bank $89. Y points to the graphics
        // entry even on room reload: only entries $F32A..F3E7 use the spill area in $B8.
        // CPY #first / BCC native / CPY #end / BCS native / LDA #$00B8 / RTS / native: LDA #$0089 / RTS.
        constexpr uint16_t first = uint16_t(kEntries + 10 * kFirstBankCount);
        constexpr uint16_t end = uint16_t(kEntries + 10 * 100);
        write_free(0x84F400, {0xC0, uint8_t(first), uint8_t(first >> 8), 0x90, 9,
                              0xC0, uint8_t(end), uint8_t(end >> 8), 0xB0, 4,
                              0xA9, 0xB8, 0x00, 0x60, 0xA9, 0x89, 0x00, 0x60});
        const size_t p = snes_to_pc(0x848794);
        if (rom.at(p) != 0xA9 || rom.at(p + 1) != 0x89 || rom.at(p + 2) != 0) fail("unexpected PLM graphics bank");
        rom[p] = 0x20;   // JSR $F400
        rom[p + 1] = 0;
        rom[p + 2] = 0xF4;
    }
    write_free(kNewTable, table);
    for (uint32_t addr : {0x84FDECu, 0xB8887Au}) {
        const size_t p = snes_to_pc(addr);
        if (rom.at(p) != 0xBF || rom.at(p + 1) != 0 || rom.at(p + 2) != 0x88 || rom.at(p + 3) != 0xB8)
            fail("unexpected Super Metroid item graphics table");
        rom[p + 2] = uint8_t(kNewTable >> 8);
    }
}

}  // namespace

void write_maprando_sprites(std::vector<uint8_t> &rom, const Json &game, const Json &tilesets,
                            const std::string &bank_dir) {
    const sprites::Bank bank(bank_dir);
    const auto &locations = game["maprando"]["logic"]["locations"];
    std::map<std::set<int>, PickupPalette> palettes;
    std::map<std::pair<std::string, std::set<int>>, std::vector<uint8_t>> variants;

    // Bank FF in the pinned vanilla Mosaic build is empty expansion ROM. Each check
    // gets a 16-byte descriptor slot. Unique two-frame sprites start at FF:9000.
    auto write_unused = [&](uint32_t address, const std::vector<uint8_t> &bytes, uint8_t empty) {
        const size_t p = snes_to_pc(address);
        for (size_t i = 0; i < bytes.size(); ++i)
            if (rom.at(p + i) != empty) fail("MapRandomizer pickup graphics overlap existing ROM data");
        std::copy(bytes.begin(), bytes.end(), rom.begin() + p);
    };
    for (const auto &[name, placement] : game["placements"].members()) {
        const auto owner = placement["game"].as_string(), item = placement["item"].as_string();
        if (owner == "m3" || owner == "none" || !bank.has(owner, item)) continue;
        const auto &id = locations[name]["id"];
        if (!id.is_number() || id.as_int() < 0 || id.as_int() > 255) fail("Invalid MapRandomizer pickup ID at " + name);
        std::set<int> sets;
        for (const auto &set : tilesets[std::to_string(id.as_int())].items()) sets.insert(set.as_int());
        if (sets.empty()) fail("Missing MapRandomizer pickup room at " + name);
        const auto png = bank.path(owner, item);
        if (variants.empty()) {
            // Unassigned slots must retain a null pointer for the Q fallback.
            const auto table = rom.begin() + snes_to_pc(0xFF8000);
            if (std::any_of(table, table + 0x1000, [](uint8_t v) { return v != 0; }))
                fail("MapRandomizer pickup descriptor space is occupied");
        }
        auto [variant, fresh] = variants.try_emplace({png, sets});
        if (fresh) {
            if (variants.size() > 100) fail("Too many MapRandomizer pickup sprites");
            auto pal = palettes.find(sets);
            if (pal == palettes.end()) pal = palettes.emplace(sets, maprando_pickup_palette(rom, sets)).first;
            std::vector<uint8_t> tiles, rows;
            encode_pickup(png, pal->second, tiles, rows);
            const uint32_t gfx = 0xFF9000 + uint32_t(variants.size() - 1) * 256;
            write_unused(gfx, tiles, 0);
            auto &record = variant->second;
            record = {uint8_t(gfx), uint8_t(gfx >> 8)};
            record.insert(record.end(), rows.begin(), rows.end());
        }
        write_unused(0xFF8000 + id.as_int() * 16, variant->second, 0);
    }
    if (variants.empty()) return;

    auto replace = [&](uint32_t address, const std::vector<uint8_t> &before, const std::vector<uint8_t> &after) {
        const size_t p = snes_to_pc(address);
        if (!std::equal(before.begin(), before.end(), rom.begin() + p)) fail("Unexpected MapRandomizer PLM graphics loader");
        std::copy(after.begin(), after.end(), rom.begin() + p);
    };
    // The three foreign PLMs start with the vanilla load instruction and ten
    // inline bytes. Select a descriptor by room argument, then resume the exact
    // exposed/orb/shot-block script after those ten bytes. Zero means use its Q.
    for (uint32_t addr : {0x84F00Cu, 0x84F03Au, 0x84F075u})
        replace(addr, {0x64, 0x87, 0x00, 0x91}, {0xE2, 0xF0});
    write_unused(0x84F0E2, {
        0xDA, 0xBD,0xC7,0x1D, 0x0A,0x0A,0x0A,0x0A, 0xAA, // PHX / LDA room argument,X / x16 / TAX
        0xBF,0x00,0x80,0xFF, 0xF0,0x12,                  // LDA FF:8000,X / BEQ fallback
        0x8A,0x09,0x00,0x40,0xFA,0x5A,0xA8,0x20,0x64,0x87, // TXA / ORA #4000 / PLX / PHY / TAY / JSR load
        0x7A,0x98,0x18,0x69,0x0A,0x00,0xA8,0x60,        // PLY / Y += 10 / RTS
        0xFA,0x4C,0x64,0x87                             // fallback: PLX / JMP load
    }, 0xFF);

    // The vanilla loader remembers Y for VRAM reloads after pausing or a door.
    // QuadM tokens occupy 4000..4FFF. Preserve both native ROM pointers and
    // uninitialized VRAM slots. Handle the tile pointer and all eight rows.
    for (uint32_t addr : {0x84878Fu, 0x8487B0u})
        replace(addr, {0xB9,0x00,0x00}, {0x20,0x08,0xF1});
    write_unused(0x84F108, {
        0xC0,0x00,0x40, 0x90,0x0D, 0xC0,0x00,0x50,0xB0,0x08, // CPY #4000 / BCC native / CPY #5000 / BCS native
        0xDA,0xBB,0xBF,0x00,0x40,0xFF,0xFA,0x60,        // PHX / TYX / LDA FF:4000,X / PLX / RTS
        0xB9,0x00,0x00,0x60                             // native: LDA 0000,Y / RTS
    }, 0xFF);
    replace(0x848794, {0xA9,0x89,0x00}, {0x20,0x20,0xF1});
    write_unused(0x84F120, {
        0xC0,0x00,0x40, 0x90,0x09, 0xC0,0x00,0x50,0xB0,0x04, // choose native outside 4000..4FFF
        0xA9,0xFF,0x00,0x60, 0xA9,0x89,0x00,0x60        // LDA #00FF or #0089 / RTS
    }, 0xFF);

    const uint16_t sum = uint16_t(mirror_sum(rom.data(), rom.size()));
    rom[0x7FDC] = uint8_t(~sum); rom[0x7FDD] = uint8_t((sum >> 8) ^ 0xFF);
    rom[0x7FDE] = uint8_t(sum);  rom[0x7FDF] = uint8_t(sum >> 8);
}

// VARIA replaces the copyright spritemap, edits the gold logo and repacks the
// title sprites. Restore those title resources from the player's unheadered ROM.
// Its ROM has no bank $E9 for MapRandomizer's repacked graphics. Overlay just
// the two rows of QUADM tiles in the title's WRAM buffer before the vanilla DMA.
static void install_varia_title(std::vector<uint8_t> &rom, const std::vector<uint8_t> &vanilla) {
    const size_t header = vanilla.size() % 0x400 == 0x200 ? 0x200 : 0;
    auto restore = [&](uint32_t address, size_t size) {
        const size_t pc = snes_to_pc(address);
        if (pc + size > rom.size() || header + pc + size > vanilla.size()) fail("truncated title resources");
        std::copy_n(vanilla.begin() + header + pc, size, rom.begin() + pc);
    };
    restore(0x9580D8, 0xA5E1 - 0x80D8);  // compressed title OBJ graphics
    restore(0x8CE1E9, 512);              // title palette
    restore(0x8C87A0, 3);                // first sprite in the original logo
    restore(0x8BA0E3, 2);                // copyright, initial and steady frames
    restore(0x8BA0E9, 2);

    auto put = [&](uint32_t address, std::initializer_list<uint8_t> bytes) {
        std::copy(bytes.begin(), bytes.end(), rom.begin() + snes_to_pc(address));
    };
    auto reserve = [&](uint32_t address, size_t size) {
        const auto start = rom.begin() + snes_to_pc(address);
        if (!std::all_of(start, start + size, [](uint8_t b) { return b == 0xFF; }))
            fail("VARIA title patch overlaps occupied ROM space");
    };
    reserve(0x8BFC00, 512);
    reserve(0x8BFF00, 0x60);
    reserve(0x8CFF00, 22);
    auto hook = [&](uint32_t address, std::initializer_list<uint8_t> expected,
                    std::initializer_list<uint8_t> replacement) {
        if (!std::equal(expected.begin(), expected.end(), rom.begin() + snes_to_pc(address)))
            fail("unexpected VARIA title initializer");
        put(address, replacement);
    };
    for (uint32_t address : {0x8B9B26, 0x8B9EBF})  // full intro and Start skip
        hook(address, {0xA9,0,4,0x99,0xBD,0x1A}, {0x20,0,0xFF,0xEA,0xEA,0xEA});
    // Set the gold logo's palette, then spawn the subtitle as a second cinematic object.
    put(0x8BFF00, {0xA9,0,4,0x99,0xBD,0x1A, 0x5A,0xA0,0x10,0xFF,0x20,0x8A,0x93,0x7A,0x60});
    put(0x8BFF10, {0x20,0xFF,0xD9,0x93,0x34,0xFF});
    put(0x8BFF20, {0xA9,0x80,0,0x99,0x7D,0x1A, 0xA9,0x30,0,0x99,0x9D,0x1A,
                   0xA9,0,8,0x99,0xBD,0x1A,0x60});
    put(0x8BFF34, {1,0,0,0xFF,0xBC,0x94,0x34,0xFF});  // draw $8C:FF00 and loop
    put(0x8CFF00, {4,0});
    for (int i = 0; i < 4; ++i) {
        const uint16_t x = 0x8000 | ((98 + i * 16 - 128) & 0x1FF);
        put(0x8CFF02 + i * 5, {uint8_t(x), uint8_t(x >> 8), 37, uint8_t(0xA0 + i * 2), 0x28});
    }

    // $7F:5000 holds decompressed OBJ tiles. Copy the two 256-byte rows to
    // tile $A0 and $B0, preserving X and replaying the displaced graphics-bank load.
    hook(0x8B9BD9, {0xA9,0,0x95,0x85,0x48}, {0x20,0x40,0xFF,0xEA,0xEA});
    put(0x8BFF40, {0xDA,0xA2,0xFE,0x00,             // PHX / LDX #$00FE
                   0xBF,0x00,0xFC,0x8B,0x9F,0x00,0x64,0x7F,
                   0xBF,0x00,0xFD,0x8B,0x9F,0x00,0x66,0x7F,
                   0xCA,0xCA,0x10,0xEC,             // DEX / DEX / BPL loop
                   0xFA,0xA9,0,0x95,0x85,0x48,0x60});
    std::array<uint8_t, 512> tiles{};
    static_assert(std::size(sm_title_rows) <= 16);
    for (size_t y = 0; y < std::size(sm_title_rows); ++y) {
        const auto row = sm_title_rows[y];
        if (row.size() != 64) fail("invalid QuadM title row width");
        for (size_t x = 0; x < row.size(); ++x) {
            if (row[x] == '.') continue;
            const auto ink = std::string_view("LMHs").find(row[x]);
            if (ink == std::string_view::npos) fail("unknown QuadM title color");
            const size_t tile = (y / 8) * 8 + x / 8;
            for (int plane = 0; plane < 4; ++plane)
                tiles[tile * 32 + (plane / 2) * 16 + (y % 8) * 2 + plane % 2] |=
                    (((11 + ink) >> plane) & 1) << (7 - x % 8);
        }
    }
    std::copy(tiles.begin(), tiles.end(), rom.begin() + snes_to_pc(0x8BFC00));
    // OBJ palette 4, entries B through E, in the same order as the MapRandomizer subtitle.
    put(0x8CE1E9 + 2 * 0xCB, {0x4E,0x4E,0x59,0x6B,0xDE,0x73,0x62,0x10});
}

// rompatcher.py's seed-dependent part plus QuadM's additions. Builds VARIA's item list
// from the seed (other games' items aside), applies the template's patches in the
// apworld's order (IPS files, inline records, sprite slices, the multiworld location table
// and ROM name), QuadM's names and player entry for other games' items, the stand-in
// sprites, VARIA's direct writes (Morph Ball eye, seed bytes, spoiler and settings in the
// credits), merges and applies everything, then fixes the SNES checksum.
bool patch_rom(const std::vector<uint8_t> &vanilla, const std::string &apworld_dir, const Json &seed, const Json &tmpl,
               std::vector<uint8_t> &out, std::string &error, const std::string &bank_dir) {
    const sprites::Bank bank(bank_dir);
    try {
        const Json &game = seed["games"]["m3"];
        if (!game.is_object()) fail("the seed has no Super Metroid entry");
        const std::string seed_hex = seed["seed"].as_string();
        const uint64_t seed_int = std::stoull(seed_hex, nullptr, 16);
        const Json &items = tmpl["items"], &locs = tmpl["locations"];

        // the apworld's view of the placements (seed order), then the locked boss items
        std::vector<ItemLoc> item_locs;
        std::map<std::string, int> counts;
        const std::map<std::string, int> limits = {{"Missile", 3}, {"Super", 2}, {"PowerBomb", 3}};
        // An Item from the template's item table.
        auto make_item = [&](const std::string &name) {
            const Json &j = items[name];
            if (!j.is_object()) fail("unknown Super Metroid item '" + name + "'");
            Item it;
            it.name = name;
            it.type = j["type"].as_string();
            it.category = j["category"].as_string();
            it.cls = j["class"].as_string();
            it.id = j["id"].is_number() ? j["id"].as_int() : -1;
            it.beam_bits = j["beam_bits"].as_int();
            it.item_bits = j["item_bits"].as_int();
            return it;
        };
        std::vector<Foreign> foreign;
        for (const auto &[name, p] : game["placements"].members()) {
            if (p["game"].as_string() != "m3") {
                const Json &l = locs[name];
                if (!l.is_object() || !l["id"].is_number()) fail("unknown Super Metroid location '" + name + "'");
                Foreign f;
                f.loc_id = l["id"].as_int();
                f.owner = p["game"].as_string();
                f.item = p["item"].as_string();
                f.progression = p["progression"].is_bool() && p["progression"].as_bool();
                if (bank.has(f.owner, f.item)) f.png = bank.path(f.owner, f.item);
                foreign.push_back(f);
                continue;
            }
            const Json &l = locs[name];
            if (!l.is_object()) fail("unknown Super Metroid location '" + name + "'");
            ItemLoc il;
            il.item = make_item(p["item"].as_string());
            if (il.item.category == "Nothing") fail("Nothing items are not supported by QuadM's Super Metroid writer");
            il.location = name;
            il.loc_id = l["id"].is_number() ? l["id"].as_int() : -1;
            il.boss = l["boss"].as_bool();
            auto lim = limits.find(il.item.type);
            if (lim != limits.end()) il.advancement = ++counts[il.item.type] <= lim->second;
            item_locs.push_back(il);
        }
        // The boss "items" (Kraid, Phantoon, ...) at their locked locations, as VARIA lists them.
        for (const auto &[name, l] : locs.members()) {
            if (!l["boss"].as_bool() || game["placements"].contains(name) || !items.contains(name)) continue;
            if (items[name]["class"].as_string() != "Boss") continue;
            ItemLoc il;
            il.item = make_item(name);
            il.location = name;
            il.loc_id = l["id"].is_number() ? l["id"].as_int() : -1;
            il.boss = true;
            item_locs.push_back(il);
        }
        std::vector<ItemLoc> prog_locs;
        for (const ItemLoc &il : item_locs)
            if (il.advancement) prog_locs.push_back(il);

        // IPS patches in the apworld's order
        std::vector<Patch> patches;
        for (const Json &p : tmpl["patches"].items()) {
            Patch patch;
            if (p.contains("file")) {
                patch = load_ips(apworld_dir + "/" + p["file"].as_string());
            } else if (p.contains("records")) {
                for (const Json &r : p["records"].items()) {
                    Record rec;
                    rec.address = static_cast<uint32_t>(r[0].as_int());
                    rec.data = from_hex(r[2].as_string());
                    if (r[1].is_number()) {
                        rec.rle = true;
                        rec.rle_count = static_cast<uint32_t>(r[1].as_int());
                    }
                    patch.push_back(rec);
                }
            } else if (p.contains("file_slices")) {
                for (const Json &s : p["file_slices"].items()) {
                    auto f = read_file(apworld_dir + "/" + s["file"].as_string());
                    size_t a = static_cast<size_t>(s["start"].as_int()), b = static_cast<size_t>(s["end"].as_int());
                    if (b > f.size()) fail("offworld sprite file too short");
                    add_dict_entry(patch, static_cast<uint32_t>(s["address"].as_int()),
                                   std::vector<uint8_t>(f.begin() + static_cast<long>(a), f.begin() + static_cast<long>(b)));
                }
            } else if (p["seed"].as_string() == "MultiWorldLocations") {
                const uint32_t table = static_cast<uint32_t>(tmpl["rando_item_table"].as_int());
                const uint32_t own = static_cast<uint32_t>(tmpl["own_player_index"].as_int());
                for (const ItemLoc &il : item_locs) {
                    if (il.boss || il.item.cls == "Boss") continue;
                    std::vector<uint8_t> v = {0, 0, static_cast<uint8_t>(il.item.id & 0xFF), static_cast<uint8_t>(il.item.id >> 8),
                                              static_cast<uint8_t>(own), 0, static_cast<uint8_t>(il.advancement ? 0 : 1), 0};
                    add_dict_entry(patch, table + static_cast<uint32_t>(il.loc_id) * 8, v);
                }
                // Another QuadM game's item (QuadM, not upstream): destination type 1 (someone
                // else's item: a message box, nothing granted), its own message-name entry
                // ("CHARGE BEAM - M1", ids 21 and up as upstream), sent to QuadM's player entry.
                // The basepatch draws an off-world item with graphics 21 + word 3 of the entry
                // (upstream: 0 progression, 1 not), so word 3 = native id - 21 shows the native
                // look-alike; with none, the AP sprites as upstream.
                for (size_t k = 0; k < foreign.size(); ++k) {
                    const Foreign &f = foreign[k];
                    const int id = 21 + static_cast<int>(k);
                    const int native = sm_lookalike(f.owner, f.item, items);
                    const int word3 = native >= 0 ? ((native - 21) & 0xFFFF) : (f.progression ? 0 : 1);
                    std::vector<uint8_t> v = {1, 0, static_cast<uint8_t>(id & 0xFF), static_cast<uint8_t>(id >> 8),
                                              static_cast<uint8_t>(kQuadmPlayerIndex), 0,
                                              static_cast<uint8_t>(word3 & 0xFF), static_cast<uint8_t>(word3 >> 8)};
                    add_dict_entry(patch, table + static_cast<uint32_t>(f.loc_id) * 8, v);
                }
            } else if (p["seed"].as_string() == "ROMName") {
                std::string n = ("QDM" + seed_hex).substr(0, 21);
                std::vector<uint8_t> name(n.begin(), n.end());
                name.resize(21, 0);
                add_dict_entry(patch, 0x1C4F00, name);
                add_dict_entry(patch, 0x007FC0, name);
            } else {
                fail("unknown seed patch " + p["seed"].as_string());
            }
            patches.push_back(std::move(patch));
        }

        // the names and QuadM's player entry for other games' items; in a multi-world pool the
        // entry also names who sent the items the hub delivers ("FROM QUADM")
        if (!foreign.empty() || seed["mode"].as_string() == "multi_world_pool" ||
            seed["mode"].as_string() == "shared_majors") {
            const Json syms = Json::parse(read_text(apworld_dir + "/data/SMBasepatch_prebuilt/sm-basepatch-symbols.json"));
            auto sym = [&](const char *name) {
                const Json &v = syms[name];
                if (!v.is_string()) fail(std::string("basepatch symbol ") + name + " missing");
                const std::string t = v.as_string();
                const size_t c = t.find(':');
                const uint32_t a = (static_cast<uint32_t>(std::stoul(t.substr(0, c), nullptr, 16)) << 16) |
                                   static_cast<uint32_t>(std::stoul(t.substr(c + 1), nullptr, 16));
                return snes_to_pc(a);
            };
            Patch patch;
            const uint32_t names = sym("message_item_names");
            for (size_t k = 0; k < foreign.size(); ++k)
                add_dict_entry(patch, names + static_cast<uint32_t>(21 + k) * 64,
                               rom_item_name(sm_label(foreign[k].owner, foreign[k].item)));
            const std::string player = "     QUADM      ";   // "QUADM".center(16), as upstream writes player names
            add_dict_entry(patch, sym("rando_player_name_table") + kQuadmPlayerIndex * 16,
                           std::vector<uint8_t>(player.begin(), player.end()));
            add_dict_entry(patch, sym("rando_player_id_table") + kQuadmPlayerIndex * 2, {kQuadmPlayerIndex, 0});
            patches.push_back(std::move(patch));
        }

        // direct writes: VARIA's constant ones, then the seed-dependent functions
        Writer w;
        for (const Json &r : tmpl["direct"].items()) {
            uint32_t a = static_cast<uint32_t>(r[0].as_int());
            for (uint8_t b : from_hex(r[1].as_string())) w.direct[a++] = b;
        }
        for (const ItemLoc &il : item_locs)
            if (!il.boss && il.location == "Morphing Ball" && il.item.category != "Nothing") patch_morph_ball_eye(w, il.item);
        // VARIA writes two random words from Python's random, seeded with the seed, at $DF:FF00.
        {  // writeSeed
            PyRandom r(seed_int);
            uint32_t a = r.randbelow(0x10000), b = r.randbelow(0x10000);
            w.seek(snes_to_pc(0xdfff00));
            w.write_word(a);
            w.write_word(b);
        }
        write_spoiler(w, item_locs, prog_locs);
        write_rando_settings(w, tmpl["rando_settings"], item_locs);
        patches.push_back(direct_patch(w.direct));

        std::vector<uint8_t> rom = vanilla;
        if (rom.size() % 0x400 == 0x200) rom.erase(rom.begin(), rom.begin() + 0x200);
        apply_merged(patches, rom);
        write_standins(rom, foreign, static_cast<uint32_t>(tmpl["rando_item_table"].as_int()));
        install_varia_title(rom, vanilla);
        // The SNES header checksum and its complement at $00:FFDC (LoROM, so file 0x7FDC).
        uint32_t crc = mirror_sum(rom.data(), rom.size());
        uint32_t inv = crc ^ 0xFFFF;
        if (rom.size() < 0x7FE0) fail("ROM too small");
        rom[0x7FDC] = inv & 0xFF;
        rom[0x7FDD] = static_cast<uint8_t>(inv >> 8);
        rom[0x7FDE] = crc & 0xFF;
        rom[0x7FDF] = static_cast<uint8_t>(crc >> 8);
        out = std::move(rom);
    } catch (const std::exception &e) {
        error = std::string("Super Metroid patch: ") + e.what();
        return false;
    }
    return true;
}

}  // namespace quadm::sm
