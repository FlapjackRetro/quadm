// SPDX-License-Identifier: GPL-3.0-or-later
// Resume snapshots (resume.h): a core's save state kept when leaving a game, used on return
// only while the core and the game's save RAM are the same as when it was taken.
// File: "QDMR", version, save RAM hash and size, core name and version, then the state.
#include "resume.h"

#include "travel.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace quadm {

namespace {

constexpr char kMagic[4] = {'Q', 'D', 'M', 'R'};
constexpr uint32_t kVersion = 2;   // 2: records the save RAM size

void put32(std::vector<uint8_t> &b, uint32_t v) {
    for (int i = 0; i < 4; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
void put64(std::vector<uint8_t> &b, uint64_t v) {
    for (int i = 0; i < 8; ++i) b.push_back(uint8_t(v >> (8 * i)));
}
void put_str(std::vector<uint8_t> &b, const std::string &s) {
    put32(b, uint32_t(s.size()));
    b.insert(b.end(), s.begin(), s.end());
}

// Little-endian reads that clear ok instead of reading past the end.
struct Reader {
    const std::vector<uint8_t> &b;
    size_t o = 0;
    bool ok = true;
    uint64_t get(int bytes) {
        if (o + size_t(bytes) > b.size()) { ok = false; return 0; }
        uint64_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= uint64_t(b[o + size_t(i)]) << (8 * i);
        o += size_t(bytes);
        return v;
    }
    std::string str() {
        const size_t n = size_t(get(4));
        if (!ok || o + n > b.size()) { ok = false; return {}; }
        std::string s(b.begin() + long(o), b.begin() + long(o + n));
        o += n;
        return s;
    }
};

}  // namespace

bool write_resume(const std::string &path, const ResumeState &r) {
    std::vector<uint8_t> b(kMagic, kMagic + 4);
    put32(b, kVersion);
    put64(b, r.save_ram_hash);
    put64(b, r.save_ram_size);
    put_str(b, r.core_name);
    put_str(b, r.core_version);
    put32(b, uint32_t(r.state.size()));
    b.insert(b.end(), r.state.begin(), r.state.end());
    // Write beside the target, then replace it, so a crash never leaves half a file.
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f.write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size()))) return false;
    }
    std::remove(path.c_str());
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}

// (resume.h) False for another version or a short or malformed file.
bool read_resume(const std::string &path, ResumeState &r) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    const std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 8 || !std::equal(kMagic, kMagic + 4, b.begin())) return false;
    Reader rd{b};
    rd.o = 4;
    if (rd.get(4) != kVersion) return false;
    r.save_ram_hash = rd.get(8);
    r.save_ram_size = rd.get(8);
    r.core_name = rd.str();
    r.core_version = rd.str();
    const size_t n = size_t(rd.get(4));
    if (!rd.ok || rd.o + n != b.size()) return false;
    r.state.assign(b.begin() + long(rd.o), b.end());
    return true;
}

bool capture_resume(const LibretroCore &core, ResumeState &out, size_t save_limit) {
    out.save_ram_size = std::min(save_ram_size(core), save_limit);
    out.save_ram_hash = save_ram_hash(core, out.save_ram_size);
    out.core_name = core.system_info().library_name ? core.system_info().library_name : "";
    out.core_version = core.system_info().library_version ? core.system_info().library_version : "";
    return core.save_state(out.state);
}

bool apply_resume(LibretroCore &core, const ResumeState &r, std::string &why) {
    const std::string name = core.system_info().library_name ? core.system_info().library_name : "";
    const std::string ver = core.system_info().library_version ? core.system_info().library_version : "";
    if (r.core_name != name || r.core_version != ver) {
        why = "snapshot is from " + r.core_name + " " + r.core_version + ", not " + name + " " + ver;
        return false;
    }
    // Compare only the bytes the snapshot covered: right after loading, mGBA may still report a
    // larger, not-yet-detected save area with the save file loaded at its start.
    if (save_ram_size(core) < r.save_ram_size || r.save_ram_hash != save_ram_hash(core, size_t(r.save_ram_size))) {
        why = "the save file changed since the snapshot";
        return false;
    }
    if (!core.load_state(r.state)) {
        why = "the core rejected the snapshot";
        return false;
    }
    return true;
}

}  // namespace quadm
