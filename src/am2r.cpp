// SPDX-License-Identifier: GPL-3.0-or-later
// AM2R's side of the hub (am2r.h): reading the game's encrypted save files, staging QuadM's
// slots into AM2R's three save files, sharing controls between AM2R's two variants, and the
// TCP link to the multiworld build (the game listens on localhost; QuadM plays the client
// Multisquared would be: it sends the placement and the items the player has received).
#include "am2r.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
static const socket_t kBadSocket = INVALID_SOCKET;
static void close_socket(socket_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
using socket_t = int;
static const socket_t kBadSocket = -1;
static void close_socket(socket_t s) { ::close(s); }
#endif

namespace fs = std::filesystem;

namespace quadm::am2r {

namespace {
// A file's modification time in the file system's own resolution. libstdc++ on Windows
// (MinGW) reads it through _wstat64, in whole seconds, so two saves within a second would look
// the same; the Win32 call gives 100 ns.
int64_t file_mtime(const fs::path &p, std::error_code &ec) {
#if defined(_WIN32)
    WIN32_FILE_ATTRIBUTE_DATA a;
    if (!GetFileAttributesExW(p.wstring().c_str(), GetFileExInfoStandard, &a)) {
        ec = std::error_code(int(GetLastError()), std::system_category());
        return 0;
    }
    ec.clear();
    return int64_t((uint64_t(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime);
#else
    const auto t = fs::last_write_time(p, ec);
    return ec ? 0 : int64_t(t.time_since_epoch().count());
#endif
}
}  // namespace

// =============================================================================================
// Save files (docs/AM2R_SAVE.md)

namespace {

constexpr size_t kHeaderBytes = 34;   // 32-byte header line + CRLF
constexpr char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
// From the game's save code (scripts sv6_save / sv6_load call crypt(file, key, 2)).
constexpr char kCryptKey[] = "XOR_DFJykQ8xX3PuNnkLt6QviqALOLF8cxIDx1D63DAdph4KGQ4rOJ7";
constexpr int kCryptRate = 2;

// A base64 digit's value, or -1.
int b64_value(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// Decodes base64 text (with '=' padding). Returns nullopt on any invalid character.
std::optional<std::string> b64_decode(const std::string &in) {
    if (in.size() % 4) return std::nullopt;
    std::string out;
    for (size_t q = 0; q < in.size(); q += 4) {
        int v[4], pad = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = in[q + size_t(i)];
            if (c == '=' && i >= 2) { v[i] = 0; ++pad; continue; }
            if (pad) return std::nullopt;
            v[i] = b64_value(c);
            if (v[i] < 0) return std::nullopt;
        }
        const uint32_t n = (uint32_t(v[0]) << 18) | (uint32_t(v[1]) << 12) | (uint32_t(v[2]) << 6) | uint32_t(v[3]);
        out += char(n >> 16);
        if (pad < 2) out += char(n >> 8);
        if (pad < 1) out += char(n);
    }
    return out;
}

}  // namespace

// The game's crypt(): XORs every (rate+1)-th byte with a key stream built from the data.win's
// game ID and a fixed string. Its own inverse.
void crypt(std::vector<uint8_t> &file, uint32_t game_id) {
    const std::string id = std::to_string(game_id);
    std::string gmid = id;
    for (int i = 0; i < 5; ++i) gmid += gmid;
    const int count = int(id.size()) * 5;
    const int key_len = int(sizeof kCryptKey) - 1;
    std::vector<int> keys;
    int keypos = 0;
    for (int epos = 0; epos < count; ++epos) {
        // GML strings are 1-based: string_copy(gmid, 0, 2) reads from 1, string_char_at(key, 0)
        // is "" (only key 0 differs between readings, and it only touches the header's first byte).
        const int c1 = static_cast<unsigned char>(gmid[size_t(epos >= 1 ? epos - 1 : 0)]);
        const int c2 = keypos >= 1 ? static_cast<unsigned char>(kCryptKey[keypos - 1]) : 0;
        keys.push_back(c1 ^ (c2 - epos / 3));
        if (++keypos > key_len) keypos = 1;
    }
    const int last = count - 1;
    const long rate = std::lround(double(kCryptRate) * double(file.size()) / 10000.0);
    int k = 0;
    for (size_t p = 0; p < file.size(); p += size_t(1 + rate)) {
        file[p] ^= uint8_t(keys[size_t(k)] & 0xFF);
        if (++k > last) k = 1;
    }
}

// (am2r.h) The game ID from data.win's GEN8 chunk (it keys the save encryption): found by
// scanning the first 4 KB for the chunk name; 0 if absent.
uint32_t read_game_id(const std::string &data_win) {
    std::ifstream f(data_win, std::ios::binary);
    std::vector<uint8_t> head(4096);
    if (!f.read(reinterpret_cast<char *>(head.data()), std::streamsize(head.size())) && f.gcount() < 64) return 0;
    for (size_t i = 0; i + 32 < head.size(); ++i) {
        if (std::memcmp(&head[i], "GEN8", 4) != 0) continue;
        const size_t o = i + 8 + 20;   // flags(4) filename(4) config(4) last obj(4) last tile(4)
        return uint32_t(head[o]) | uint32_t(head[o + 1]) << 8 | uint32_t(head[o + 2]) << 16 |
               uint32_t(head[o + 3]) << 24;
    }
    return 0;
}

namespace {

// Bytes from a hex string, or nullopt on an odd length or a non-hex digit.
std::optional<std::vector<uint8_t>> hex_to_bytes(const std::string &h) {
    if (h.size() % 2) return std::nullopt;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    };
    std::vector<uint8_t> b(h.size() / 2);
    for (size_t i = 0; i < b.size(); ++i) {
        const int hi = nib(h[2 * i]), lo = nib(h[2 * i + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        b[i] = uint8_t(hi << 4 | lo);
    }
    return b;
}

// Little-endian reads from a byte buffer (ds_list dumps).
uint32_t rd32(const std::vector<uint8_t> &b, size_t o) {
    return uint32_t(b[o]) | uint32_t(b[o + 1]) << 8 | uint32_t(b[o + 2]) << 16 | uint32_t(b[o + 3]) << 24;
}

double rd_double(const std::vector<uint8_t> &b, size_t o) {
    uint64_t v = 0;
    for (int i = 7; i >= 0; --i) v = v << 8 | b[o + size_t(i)];
    double d;
    std::memcpy(&d, &v, sizeof d);
    return d;
}

// Reals from a ds_list_write() dump (strings are skipped).
std::optional<std::vector<double>> parse_ds_list_reals(const std::vector<uint8_t> &b) {
    if (b.size() < 8) return std::nullopt;
    const uint32_t count = rd32(b, 4);
    std::vector<double> out;
    size_t o = 8;
    for (uint32_t i = 0; i < count; ++i) {
        if (o + 8 > b.size()) return std::nullopt;
        const uint32_t kind = rd32(b, o);
        if (kind == 0) {
            if (o + 12 > b.size()) return std::nullopt;
            out.push_back(rd_double(b, o + 4));
            o += 12;
        } else {
            const uint32_t len = rd32(b, o + 4);
            out.push_back(0.0);
            o += 8 + size_t(len);
        }
    }
    return out;
}

}  // namespace

// (am2r.h) After the 34-byte header the file is decrypted; its first line is base64 of a
// hex dump of a GameMaker ds_list. Its first reals are the save point and (third) the
// play time in frames.
SaveInfo parse_save(std::vector<uint8_t> file, uint32_t game_id) {
    SaveInfo info;
    if (file.size() <= kHeaderBytes) {
        info.error = "save file too short";
        return info;
    }
    crypt(file, game_id);
    std::string line;
    for (size_t i = kHeaderBytes; i < file.size() && file[i] != '\r' && file[i] != '\n'; ++i)
        line += char(file[i]);
    auto text = b64_decode(line);
    if (!text) {
        info.error = "save line 1 is not base64 (wrong game ID?)";
        return info;
    }
    auto bytes = hex_to_bytes(*text);
    if (!bytes) {
        info.error = "save line 1 is not hex";
        return info;
    }
    auto list = parse_ds_list_reals(*bytes);
    if (!list || list->size() < 3) {
        info.error = "save list 0 is malformed";
        return info;
    }
    info.ok = true;
    info.save_point = int((*list)[0]);
    info.play_frames = (*list)[2];
    return info;
}

SaveInfo read_save(const std::string &path, uint32_t game_id) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        SaveInfo info;
        info.error = "cannot read " + path;
        return info;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parse_save(std::move(data), game_id);
}

std::vector<uint8_t> encode_save_for_test(const std::vector<double> &list0, uint32_t game_id) {
    std::vector<uint8_t> raw;
    auto put32 = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) raw.push_back(uint8_t(v >> (8 * i)));
    };
    put32(0x12E);
    put32(uint32_t(list0.size()));
    for (double d : list0) {
        put32(0);
        uint64_t v;
        std::memcpy(&v, &d, sizeof v);
        for (int i = 0; i < 8; ++i) raw.push_back(uint8_t(v >> (8 * i)));
    }
    static const char hexd[] = "0123456789ABCDEF";
    std::string hex;
    for (uint8_t c : raw) {
        hex += hexd[c >> 4];
        hex += hexd[c & 15];
    }
    std::string b64;
    for (size_t i = 0; i < hex.size(); i += 3) {
        uint32_t n = uint32_t(uint8_t(hex[i])) << 16;
        if (i + 1 < hex.size()) n |= uint32_t(uint8_t(hex[i + 1])) << 8;
        if (i + 2 < hex.size()) n |= uint32_t(uint8_t(hex[i + 2]));
        b64 += kB64[(n >> 18) & 63];
        b64 += kB64[(n >> 12) & 63];
        b64 += i + 1 < hex.size() ? kB64[(n >> 6) & 63] : '=';
        b64 += i + 2 < hex.size() ? kB64[n & 63] : '=';
    }
    std::vector<uint8_t> file(32, 'H');
    const std::string rest = "\r\n" + b64 + "\r\nMA==\r\n";
    file.insert(file.end(), rest.begin(), rest.end());
    crypt(file, game_id);
    return file;
}

// (am2r.h) Where AM2R's files are on each platform: AM2R.exe and data.win on Windows; the
// Linux runner with an assets folder (file names lower-cased there).
const char *executable_name() {
#if defined(_WIN32)
    return "AM2R.exe";
#else
    return "runner";
#endif
}

std::string data_file(const std::string &executable) {
    const fs::path dir = fs::path(executable).parent_path();
#if defined(_WIN32)
    return (dir / "data.win").string();
#else
    return (dir / "assets" / "game.unx").string();
#endif
}

std::string music_file(const std::string &executable, const std::string &name) {
    const fs::path dir = fs::path(executable).parent_path();
#if defined(_WIN32)
    return (dir / name).string();
#else
    std::string lower = name;
    for (char &c : lower) c = char(std::tolower(static_cast<unsigned char>(c)));
    return (dir / "assets" / lower).string();
#endif
}

// (am2r.h) Where GameMaker keeps the game's saves and settings: %LOCALAPPDATA%\<game name>
// on Windows, ~/.config/<game name> on Linux.
std::string game_data_dir() {
#if defined(_WIN32)
    const char *base = std::getenv("LOCALAPPDATA");
    if (!base || !*base) return {};
    return (fs::path(base) / kQuadmGameName).string();
#else
    // GameMaker Studio 1.4's Linux runner: ~/.config/<game name> (the Linux profiles' own
    // SaveLocation is ~/.config/AM2R/...).
    const char *home = std::getenv("HOME");
    if (!home || !*home) return {};
    return (fs::path(home) / ".config" / kQuadmGameName).string();
#endif
}

std::string save_dir(const std::string &root, bool multiworld) {
    if (root.empty()) return root;
    return multiworld ? (fs::path(root) / "multiworld").string() : root;
}

// (am2r.h) quadm_boot.ini, read by QuadM's patch to AM2R at start-up: connect to the
// hub, which save file to load, widescreen and window scale.
bool write_boot_file(const std::string &dir, int slot, bool widescreen, int scale, std::string &error,
                     bool dna_hints, const std::string &finish_file) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    std::ofstream f(fs::path(dir) / "quadm_boot.ini", std::ios::trunc);
    f << "[Boot]\r\nConnect=1\r\nSlot=" << slot << "\r\n"
      << "DnaHints=" << (dna_hints ? 1 : 0) << "\r\n"
      << "FinishFile=" << finish_file << "\r\n"
      << "[Display]\r\nWidescreen=" << (widescreen ? 1 : 0) << "\r\nScale=" << (scale < 1 ? 1 : scale) << "\r\n";
    if (!f) {
        error = "cannot write the AM2R boot file in " + dir;
        return false;
    }
    return true;
}

// The pause map may open between link polls. Give it the outstanding location IDs so it
// can subtract pickups already collected in-game. Publish all regions in one rename.
bool write_dna_hints(const std::string &dir, const std::map<std::string, std::vector<int>> &regions,
                     std::string &error) {
    const fs::path path = fs::path(dir) / "quadm_dna.ini";
    const fs::path tmp = path.string() + ".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << "[Hints]\r\n";   // valid INI even when every region has zero remaining
    for (const auto &[region, ids] : regions) {
        out << '[' << region << "]\r\nCount=" << ids.size() << "\r\n";
        for (size_t i = 0; i < ids.size(); ++i) out << i << '=' << ids[i] << "\r\n";
    }
    out.close();
    std::error_code ec;
    if (out) fs::rename(tmp, path, ec);
    if (out && !ec) return true;
    error = "cannot update " + path.string() + (ec ? ": " + ec.message() : "");
    fs::remove(tmp, ec);
    return false;
}

void remove_boot_file(const std::string &dir) {
    std::error_code ec;
    fs::remove(fs::path(dir) / "quadm_boot.ini", ec);
}

// (am2r.h) The save file (1-3) written last, or 0 when there is none.
int newest_save_slot(const std::string &dir) {
    int best = 0;
    int64_t best_time = 0;
    for (int i = 1; i <= 3; ++i) {
        std::error_code ec;
        const fs::path p = fs::path(dir) / ("save" + std::to_string(i));
        if (!fs::is_regular_file(p, ec)) continue;
        const int64_t t = file_mtime(p, ec);
        if (ec) continue;
        if (!best || t > best_time) {
            best = i;
            best_time = t;
        }
    }
    return best;
}

namespace {
// Names the QuadM slot store whose save is staged in AM2R's folder, so the next start
// knows whose save1 it is.
constexpr const char *kOwnerFile = "quadm_owner.txt";

fs::path store_path(const std::string &store) {
    return fs::absolute(store).lexically_normal();
}

// Copies through a temporary file and a rename, so a crash never leaves half a save.
bool copy_file_atomic(const fs::path &from, const fs::path &to, std::string &error) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    const fs::path tmp = to.string() + ".tmp";
    fs::copy_file(from, tmp, fs::copy_options::overwrite_existing, ec);
    if (!ec) fs::rename(tmp, to, ec);
    if (ec) {
        error = "cannot copy " + from.string() + " to " + to.string() + ": " + ec.message();
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

// A file's mtime, or the smallest value when it can't be read (older than anything).
int64_t mtime_of(const fs::path &p) {
    std::error_code ec;
    const int64_t t = file_mtime(p, ec);
    return ec ? INT64_MIN : t;
}
}  // namespace

std::string staged_store(const std::string &dir) {
    std::ifstream f(fs::path(dir) / kOwnerFile);
    std::string line;
    std::getline(f, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    return line;
}

// (am2r.h) Copies AM2R's newest save back to the slot's store if it's newer there.
bool capture_newest(const std::string &dir, const std::string &store, std::string &error) {
    const int k = newest_save_slot(dir);
    if (!k || store.empty() || staged_store(dir) != store_path(store)) return true;
    const fs::path p = fs::path(dir) / ("save" + std::to_string(k));
    return mtime_of(p) <= mtime_of(store) || capture_slot_save(dir, k, store, error);
}

bool capture_slot_save(const std::string &dir, int file, const std::string &store, std::string &error) {
    if (staged_store(dir) != store_path(store)) {
        error = "AM2R's staged save belongs to a different slot or installation";
        return false;
    }
    return copy_file_atomic(fs::path(dir) / ("save" + std::to_string(file)), store, error);
}

// (am2r.h) Recover this installation's staged progress, preserve foreign saves and
// migrate unmarked legacy saves. Then stage the selected slot as AM2R file 1.
bool stage_slot_save(const std::string &dir, int slot, const std::array<std::string, 3> &stores,
                     const std::string &backup_dir, int &resume, std::string &error) {
    if (slot < 1 || slot > 3) {
        error = "QuadM slot " + std::to_string(slot) + " out of range";
        return false;
    }
    const fs::path store = store_path(stores[size_t(slot - 1)]);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string owner = staged_store(dir);
    // A relative owner from an older release is ambiguous across installations.
    // Only recover staged progress automatically for one of our own absolute stores.
    const bool local_owner = std::any_of(stores.begin(), stores.end(), [&](const std::string &s) {
        return store_path(s) == owner;
    });
    if (local_owner) {
        if (!capture_newest(dir, owner, error)) return false;
    } else if (owner.empty()) {
        for (int k = 1; k <= 3; ++k) {   // QuadM slot k was AM2R file k
            const fs::path legacy = fs::path(dir) / ("save" + std::to_string(k));
            const std::string &to = stores[size_t(k - 1)];
            if (fs::is_regular_file(legacy) && !fs::exists(to) && !copy_file_atomic(legacy, to, error)) return false;
        }
    }
    for (int i = 1; i <= 3; ++i) {
        const fs::path p = fs::path(dir) / ("save" + std::to_string(i));
        if (!fs::exists(p)) continue;
        if (!local_owner) {   // preserve legacy files and saves belonging to another installation
            if (!copy_file_atomic(p, fs::path(backup_dir) / p.filename(), error)) return false;
        }
        fs::remove(p, ec);
        if (ec) {
            error = "cannot remove " + p.string() + ": " + ec.message();
            return false;
        }
    }
    resume = 0;
    // Record the new owner before installing save1 so an interrupted stage cannot
    // leave this slot's save labelled with the previous slot's owner.
    std::ofstream f(fs::path(dir) / kOwnerFile, std::ios::trunc);
    f << store.string() << "\n";
    f.close();
    if (!f) {
        error = "cannot write " + (fs::path(dir) / kOwnerFile).string();
        return false;
    }
    if (fs::is_regular_file(store)) {
        if (!copy_file_atomic(store, fs::path(dir) / "save1", error)) return false;
        resume = 1;
    }
    return true;
}

std::string config_path(const std::string &game_data_dir, bool multiworld) {
    if (game_data_dir.empty()) return {};
    return (multiworld ? fs::path(game_data_dir) / "multitroid" / "config.ini" : fs::path(game_data_dir) / "config.ini")
        .string();
}

std::vector<std::pair<std::string, std::string>> read_ini_section(const std::string &path, const std::string &section) {
    std::vector<std::pair<std::string, std::string>> out;
    std::ifstream f(path);
    std::string line;
    bool in = false;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && line[0] == '[') {
            in = line == "[" + section + "]";
            continue;
        }
        const size_t eq = line.find('=');
        if (in && eq != std::string::npos) out.emplace_back(line.substr(0, eq), line.substr(eq + 1));
    }
    return out;
}

namespace {
constexpr const char *kControl = "Control";

// [Control] minus JoystickID: on Linux AM2R picks the controller slot itself (a controller
// connecting, or the first press after keyboard input) and saves whichever it used last, so it is
// the device slot of that run, not a choice to carry over (AM2R 1.5.5 / Multisquared oControl).
std::vector<std::pair<std::string, std::string>> shared_controls(const std::string &path) {
    auto v = read_ini_section(path, kControl);
    v.erase(std::remove_if(v.begin(), v.end(), [](const auto &kv) { return kv.first == "JoystickID"; }), v.end());
    return v;
}

// Replaces the values of keys `values` names that [section] of `path` already has; the rest of
// the file is kept byte for byte (line endings included). Returns true if anything changed.
bool replace_ini_values(const std::string &path, const std::string &section,
                        const std::vector<std::pair<std::string, std::string>> &values) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    std::map<std::string, std::string> want(values.begin(), values.end());
    std::string out;
    bool inside = false, changed = false;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        const size_t end = nl == std::string::npos ? text.size() : nl + 1;
        std::string line = text.substr(pos, end - pos);
        pos = end;
        std::string body = line;
        std::string eol;
        while (!body.empty() && (body.back() == '\n' || body.back() == '\r')) {
            eol.insert(eol.begin(), body.back());
            body.pop_back();
        }
        if (!body.empty() && body[0] == '[') inside = body == "[" + section + "]";
        const size_t eq = body.find('=');
        if (inside && eq != std::string::npos) {
            const auto it = want.find(body.substr(0, eq));
            if (it != want.end() && body.substr(eq + 1) != it->second) {
                line = body.substr(0, eq + 1) + it->second + eol;
                changed = true;
            }
        }
        out += line;
    }
    if (!changed) return false;
    const std::string tmp = path + ".tmp";
    {
        std::ofstream o(tmp, std::ios::binary | std::ios::trunc);
        o << out;
        if (!o) return false;
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    return !ec;
}

bool write_master(const std::string &master, const std::vector<std::pair<std::string, std::string>> &values) {
    std::error_code ec;
    fs::create_directories(fs::path(master).parent_path(), ec);
    const std::string tmp = master + ".tmp";
    {
        std::ofstream o(tmp, std::ios::trunc);
        o << "; AM2R's controls as QuadM keeps them for both AM2R variants (DECISIONS.md #28).\n"
             "; Copied from AM2R's config.ini whenever you change them in AM2R's options.\n"
             "[" << kControl << "]\n";
        for (const auto &[k, v] : values) o << k << '=' << v << '\n';
        if (!o) return false;
    }
    fs::rename(tmp, master, ec);
    return !ec;
}
}  // namespace

// The same controls, whatever order the file lists them in (each variant writes its own order).
bool same_controls(const std::vector<std::pair<std::string, std::string>> &a,
                   const std::vector<std::pair<std::string, std::string>> &b) {
    return std::map<std::string, std::string>(a.begin(), a.end()) == std::map<std::string, std::string>(b.begin(), b.end());
}

bool capture_controls(const std::string &config, const std::string &master) {
    const auto now = shared_controls(config);
    if (now.empty()) return false;   // no config.ini yet (AM2R never ran) or no [Control]
    if (same_controls(now, shared_controls(master))) return false;
    return write_master(master, now);
}

bool apply_controls(const std::string &config, const std::string &master) {
    if (!fs::is_regular_file(config)) return false;   // AM2R writes a full one on its first run
    if (!fs::is_regular_file(master)) {
        capture_controls(config, master);              // the first variant to run sets the master
        return false;
    }
    std::error_code ec1, ec2;
    if (file_mtime(config, ec1) > file_mtime(master, ec2) && !ec1 && !ec2 &&
        !same_controls(shared_controls(config), shared_controls(master))) {
        // Changed in AM2R after the master was written, and never captured (the hub didn't see
        // AM2R close): that change wins. But config.ini is also rewritten by every start (display
        // settings), so only keys that differ count, and the newest file decides.
        capture_controls(config, master);
        return false;
    }
    return replace_ini_values(config, kControl, shared_controls(master));
}

// (am2r.h) After AM2R closes: clears its save files, if they are still this slot's.
void release_slot_save(const std::string &dir, const std::string &store) {
    if (dir.empty() || staged_store(dir) != store_path(store)) return;
    std::error_code ec;
    for (int i = 1; i <= 3; ++i) fs::remove(fs::path(dir) / ("save" + std::to_string(i)), ec);
    fs::remove(fs::path(dir) / kOwnerFile, ec);
}

// Remembers each save file's size and mtime as already reported.
void SaveWatch::reset(const std::string &dir, uint32_t game_id) {
    dir_ = dir;
    game_id_ = game_id;
    for (int i = 0; i < 3; ++i) {
        FileState &f = files_[i];
        f = FileState{};
        std::error_code ec;
        const fs::path p = fs::path(dir_) / ("save" + std::to_string(i + 1));
        if (fs::exists(p, ec)) {
            f.size = int64_t(fs::file_size(p, ec));
            f.mtime = file_mtime(p, ec);
        }
        f.reported_mtime = f.mtime;
        f.reported_size = f.size;
    }
}

// Reports a save file once its size and mtime have stopped changing for settle_ms (the
// game writes in several steps); one file per call.
bool SaveWatch::poll(uint64_t now_ms, SaveInfo &out, int &slot) {
    if (dir_.empty()) return false;
    for (int i = 0; i < 3; ++i) {
        FileState &f = files_[i];
        std::error_code ec;
        const fs::path p = fs::path(dir_) / ("save" + std::to_string(i + 1));
        if (!fs::exists(p, ec)) continue;
        const int64_t size = int64_t(fs::file_size(p, ec));
        if (ec) continue;
        const int64_t mtime = file_mtime(p, ec);
        if (ec) continue;
        if (size != f.size || mtime != f.mtime) {
            f.size = size;
            f.mtime = mtime;
            f.changed_at = now_ms;
            continue;
        }
        const bool unreported = size != f.reported_size || mtime != f.reported_mtime;
        if (unreported && now_ms - f.changed_at >= settle_ms) {
            const bool created = f.reported_size < 0;   // absent at reset, or since
            f.reported_size = size;
            f.reported_mtime = mtime;
            out = read_save(p.string(), game_id_);
            out.new_file = created;
            slot = i + 1;
            return true;
        }
    }
    return false;
}

// =============================================================================================
// TCP link

namespace {
// Wrong Warp destinations (rooms 21-393 minus the ones the client never picks); the game expects
// the list even when the seed has no traps.
std::string trap_rooms() {
    static const int evil[] = {129, 236, 237, 243, 244, 245, 351, 357, 358, 380, 381, 385, 391, 392};
    std::string rooms;
    int n = 0;
    for (int r = 21; r <= 393 && n < 100; ++r) {
        bool bad = false;
        for (int e : evil) bad |= (r == e);
        if (bad) continue;
        if (n++) rooms += ',';
        rooms += std::to_string(r);
    }
    return rooms;
}
}  // namespace

namespace {
// An item's labeled name, "Charge Beam (M1)".
std::string labeled(const std::string &tag, const std::string &item) {
    if (tag == "none") return item;   // a shared majors check that holds nothing (#41)
    std::string label = tag;
    for (char &c : label) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return item + " (" + label + ")";
}
}  // namespace

// AM2R's look-alike for another QuadM game's item (QuadM's table: the same item, or the nearest).
const char *lookalike(const std::string &owner, const std::string &item) {
    static const std::map<std::string, std::map<std::string, const char *>> table = {
        {"m1", {{"Bomb", "Bombs"}, {"Charge Beam", "Charge Beam"}, {"Energy Tank", "Energy Tank"},
                {"Gravity Suit", "Gravity Suit"}, {"Hi-Jump", "Hi Jump"}, {"Ice Beam", "Ice Beam"},
                {"Missile Tank", "Missile"}, {"Plasma Beam", "Plasma Beam"}, {"Power Bomb Tank", "Power Bomb"},
                {"Screw Attack", "Screw Attack"}, {"Space Jump", "Space Jump"}, {"Speed Booster", "Speed Booster"},
                {"Super Missile Tank", "Super Missile"}, {"Varia Suit", "Varia Suit"}, {"Wave Beam", "Wave Beam"}}},
        {"m3", {{"Bomb", "Bombs"}, {"Charge Beam", "Charge Beam"}, {"Energy Tank", "Energy Tank"},
                {"Gravity Suit", "Gravity Suit"}, {"Hi-Jump Boots", "Hi Jump"}, {"Ice Beam", "Ice Beam"},
                {"Missile", "Missile"}, {"Plasma Beam", "Plasma Beam"}, {"Power Bomb", "Power Bomb"},
                {"Screw Attack", "Screw Attack"}, {"Space Jump", "Space Jump"}, {"Spazer", "Spazer"},
                {"Speed Booster", "Speed Booster"}, {"Spring Ball", "Spring Ball"}, {"Super Missile", "Super Missile"},
                {"Varia Suit", "Varia Suit"}, {"Wave Beam", "Wave Beam"}}},
        {"m4", {{"Bomb Data", "Bombs"}, {"Charge Beam", "Charge Beam"}, {"Energy Tank", "Energy Tank"},
                {"Gravity Suit", "Gravity Suit"}, {"Hi-Jump", "Hi Jump"}, {"Ice Beam", "Ice Beam"},
                {"Missile Tank", "Missile"}, {"Plasma Beam", "Plasma Beam"}, {"Power Bomb Tank", "Power Bomb"},
                {"Screw Attack", "Screw Attack"}, {"Space Jump", "Space Jump"}, {"Speed Booster", "Speed Booster"},
                {"Varia Suit", "Varia Suit"}, {"Wave Beam", "Wave Beam"}, {"Wide Beam", "Spazer"},
                {"Infant Metroid", "Metroid"}}}};
    auto g = table.find(owner);
    if (g == table.end()) return nullptr;
    auto it = g->second.find(item);
    return it == g->second.end() ? nullptr : it->second;
}

// (am2r.h) The sprite name QuadM's AM2R patch gives a stand-in: sQuadM_<game>_<item>, with
// anything not alphanumeric as '_'.
std::string standin_sprite(const std::string &owner, const std::string &item) {
    std::string n = "sQuadM_" + owner + "_";
    for (char c : item) n += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    return n;
}

// (am2r.h) The stand-in sprites quadm-sprites put in this AM2R install (.quadm-standins,
// one name per line).
std::set<std::string> installed_standins(const std::string &dir) {
    std::set<std::string> out;
    std::ifstream f(fs::path(dir) / ".quadm-standins");
    for (std::string line; std::getline(f, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.insert(line);
    }
    return out;
}

bool write_names_file(const std::string &dir, const std::map<int, std::string> &names, std::string &error,
                      const std::map<int, std::string> &sprites) {
    std::error_code ec;
    const fs::path path = fs::path(dir) / "quadm_names.ini";
    if (names.empty() && sprites.empty()) {
        fs::remove(path, ec);
        return true;
    }
    fs::create_directories(dir, ec);
    std::ofstream f(path, std::ios::trunc);
    f << "[Names]\r\n";
    for (const auto &[loc, text] : names) f << loc << '=' << text << "\r\n";
    f << "[Sprites]\r\n";
    for (const auto &[loc, name] : sprites) f << loc << '=' << name << "\r\n";
    if (!f) {
        error = "cannot write the AM2R names file in " + dir;
        return false;
    }
    return true;
}

bool placement_from_seed(const Json &seed, const Json &logic, std::string &message, std::string &error,
                         std::map<int, std::string> *names, std::map<int, std::string> *sprites,
                         const std::set<std::string> *standins) {
    if (names) names->clear();
    if (sprites) sprites->clear();
    const Json &game = seed["games"]["m2"];
    if (!game["randomized"].as_bool()) {
        error = "the seed doesn't randomize AM2R";
        return false;
    }
    const Json &ids = logic["items"]["game_ids"];
    const Json &locs = logic["locations"];
    if (!ids.is_object() || !locs.is_object()) {
        error = "m2.json has no items.game_ids (regenerate it: tools/logic/regen.sh)";
        return false;
    }
    std::string items;
    int count = 0;
    for (const auto &[loc_name, p] : game["placements"].members()) {
        const Json &loc = locs[loc_name];
        if (!loc["game_id"].is_number()) {
            error = "AM2R location without a game number: " + loc_name;
            return false;
        }
        if (p["game"].as_string() != "m2") {
            const std::string owner = p["game"].as_string(), item = p["item"].as_string();
            const char *look = lookalike(owner, item);
            const bool prog = p["progression"].is_bool() && p["progression"].as_bool();
            const int game_item = look && ids[look].is_number() ? int(ids[look].as_int()) : (prog ? 100 : 101);
            const int where = int(loc["game_id"].as_int());
            if (count++) items += ',';
            items += '"' + std::to_string(where) + "\":" + std::to_string(game_item);
            if (names) (*names)[where] = labeled(owner, item);
            if (sprites) {   // its own sprite (imported stand-in) when there is one, else AM2R's Morph Ball
                if (standins && standins->count(standin_sprite(owner, item))) (*sprites)[where] = standin_sprite(owner, item);
                else if (!look && item == "Morph Ball") (*sprites)[where] = "sItemMorphBall";
            }
            continue;
        }
        const Json &id = ids[p["item"].as_string()];
        if (!id.is_number()) {
            error = "AM2R item without a game number: " + p["item"].as_string();
            return false;
        }
        if (count++) items += ',';
        items += '"' + std::to_string(loc["game_id"].as_int()) + "\":" + std::to_string(id.as_int());
    }
    const Json &metroids = logic["source"]["options"]["MetroidsRequired"];
    message = "{\"cmd\":\"locations\",\"items\":{" + items + "},\"metroids\":" +
              std::to_string(metroids.is_number() ? metroids.as_int() : 46) + ",\"trapseed\":[" + trap_rooms() + "]}";
    return true;
}

// (am2r.h) A vanilla-like placement for testing the link: majors at their own locations,
// Missiles elsewhere, a Metroid at each Metroid location.
std::string test_placement_message(int metroids_required) {
    std::vector<int> locations = {0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    for (auto [lo, hi] : {std::pair{50, 60}, {100, 112}, {150, 163}, {200, 215}, {250, 259}, {300, 309}})
        for (int l = lo; l <= hi; ++l) locations.push_back(l);
    std::string items;
    auto add = [&](int loc, int item) {
        if (!items.empty()) items += ',';
        items += '"' + std::to_string(loc) + "\":" + std::to_string(item);
    };
    for (int loc : locations) add(loc, loc <= 14 ? loc : 15);   // majors keep their own; else Missile
    for (int loc = 310; loc <= 355; ++loc) add(loc, 19);         // Metroid
    return "{\"cmd\":\"locations\",\"items\":{" + items + "},\"metroids\":" +
           std::to_string(metroids_required) + ",\"trapseed\":[" + trap_rooms() + "]}";
}

namespace {

// Finds `"key"` followed by a colon; returns the index just past the colon, or npos.
size_t find_value(const std::string &s, const char *key) {
    const std::string k = std::string("\"") + key + "\"";
    size_t p = s.find(k);
    if (p == std::string::npos) return p;
    p = s.find(':', p + k.size());
    if (p == std::string::npos) return p;
    ++p;
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
    return p;
}

// A JSON number or boolean field by key, without a JSON parser (the game's messages are
// flat and small); nullopt if absent or not a number.
std::optional<double> number_field(const std::string &s, const char *key) {
    const size_t p = find_value(s, key);
    if (p == std::string::npos || p >= s.size()) return std::nullopt;
    if (s.compare(p, 4, "true") == 0) return 1.0;
    if (s.compare(p, 5, "false") == 0) return 0.0;
    char *end = nullptr;
    const double v = std::strtod(s.c_str() + p, &end);
    if (end == s.c_str() + p) return std::nullopt;
    return v;
}

}  // namespace

// (am2r.h) The {"location": item} map from a placement message.
std::map<int, int> parse_placement(const std::string &msg) {
    std::map<int, int> out;
    size_t p = find_value(msg, "items");
    if (p == std::string::npos || p >= msg.size() || msg[p] != '{') return out;
    const size_t end = msg.find('}', p);
    if (end == std::string::npos) return out;
    ++p;
    while (p < end) {
        const size_t q1 = msg.find('"', p);
        if (q1 == std::string::npos || q1 >= end) break;
        const size_t q2 = msg.find('"', q1 + 1);
        const size_t colon = q2 == std::string::npos ? q2 : msg.find(':', q2);
        if (colon == std::string::npos || colon >= end) break;
        char *num_end = nullptr;
        const long loc = std::strtol(msg.c_str() + q1 + 1, &num_end, 10);
        const long item = std::strtol(msg.c_str() + colon + 1, nullptr, 10);
        if (num_end == msg.c_str() + q2) out[int(loc)] = int(item);
        p = colon + 1;
    }
    return out;
}

// (am2r.h) The checked location ids from the game's reply (its "Items" array).
std::vector<int> parse_checked(const std::string &line) {
    std::vector<int> out;
    const size_t p = find_value(line, "Items");
    if (p == std::string::npos || p >= line.size() || line[p] != '[') return out;
    const size_t e = line.find(']', p);
    if (e == std::string::npos) return out;
    const char *s = line.c_str() + p + 1;
    const char *end = line.c_str() + e;
    while (s < end) {
        char *next = nullptr;
        const double v = std::strtod(s, &next);   // the game writes numbers as reals ("53.000000")
        if (next == s) {
            ++s;
            continue;
        }
        if (next > end) break;
        out.push_back(int(std::lround(v)));
        s = next;
    }
    return out;
}

// Adds the items at newly checked locations; true if any were new.
bool ReceivedItems::update(const std::vector<int> &checked) {
    const size_t before = items_.size();
    for (int loc : checked) {
        if (loc < 0 || loc > 100000) continue;
        if (size_t(loc) >= seen_.size()) seen_.resize(size_t(loc) + 1, false);
        if (seen_[size_t(loc)]) continue;
        seen_[size_t(loc)] = true;
        const auto it = placement_.find(loc);
        if (it != placement_.end()) items_.push_back(it->second);
    }
    return items_.size() != before;
}

std::string ReceivedItems::message() const { return message({}); }

// The items command: every item received so far, then `extra` (items from other games).
std::string ReceivedItems::message(const std::vector<int> &extra) const {
    std::string m = "{\"cmd\":\"items\",\"items\":[";
    bool first = true;
    for (const auto *list : {&items_, &extra})
        for (int item : *list) {
            if (!first) m += ',';
            first = false;
            m += std::to_string(item);
        }
    return m + "]}";
}

// (am2r.h) The game's status line: seed received, game completed, slot name and checked
// locations; false if it isn't one.
bool parse_reply(const std::string &line, LinkStatus &into) {
    const auto seed = number_field(line, "SeedReceived");
    if (!seed) return false;
    into.seed_received = *seed != 0.0;
    if (auto done = number_field(line, "GameCompleted")) into.game_completed = *done != 0.0;
    size_t p = find_value(line, "SlotName");
    if (p != std::string::npos && p < line.size() && line[p] == '"') {
        const size_t e = line.find('"', p + 1);
        if (e != std::string::npos) into.slot_name = line.substr(p + 1, e - p - 1);
    }
    if (find_value(line, "Items") != std::string::npos) into.locations_checked = int(parse_checked(line).size());
    into.last_reply = line;
    return true;
}

// (am2r.h) Starts the link thread, replacing any running one.
void Link::start(std::string placement_message, int port, int interval_ms, std::map<int, std::string> foreign) {
    stop();
    placement_ = std::move(placement_message);
    foreign_ = std::move(foreign);
    port_ = port;
    interval_ms_ = interval_ms;
    stop_ = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        status_ = LinkStatus{};
    }
    thread_ = std::thread([this] { run(); });
}

void Link::stop() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    parked_ = false;
}

void Link::park(bool parked) {
    parked_ = parked;
    std::lock_guard<std::mutex> lock(mu_);
    status_.parked = parked;
}

void Link::set_extra_items(std::vector<int> items) {
    std::lock_guard<std::mutex> lock(mu_);
    extra_ = std::move(items);
}

LinkStatus Link::status() const {
    std::lock_guard<std::mutex> lock(mu_);
    return status_;
}

// The link thread: connect to the game on localhost (retrying while it starts), send the
// placement until the game confirms it has the seed, then every interval send the items
// received (and the other games' extra items) and read the game's reply line (5 s at most);
// while parked (the game frozen), send nothing. Reconnects when the connection drops.
void Link::run() {
#if defined(_WIN32)
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        std::lock_guard<std::mutex> lock(mu_);
        status_.last_error = "WSAStartup failed";
        return;
    }
#endif
    using namespace std::chrono;
    auto nap = [this](int ms) {
        for (int t = 0; t < ms && !stop_; t += 50) std::this_thread::sleep_for(milliseconds(50));
    };
    auto set_error = [this](const std::string &e) {
        std::lock_guard<std::mutex> lock(mu_);
        status_.connected = false;
        status_.last_error = e;
    };

    // Survives reconnects: the game keeps counting what it was given.
    ReceivedItems received(parse_placement(placement_));
    received.set_foreign(foreign_);
    while (!stop_) {
        socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == kBadSocket) {
            set_error("socket() failed");
            nap(2000);
            continue;
        }
        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(uint16_t(port_));
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0) {
            close_socket(s);
            set_error("game not listening yet");
            nap(1000);
            continue;
        }
        // Replies arrive within a frame or two; a short timeout keeps stop() responsive.
#if defined(_WIN32)
        DWORD tv = 1000;
#else
        timeval tv{1, 0};
#endif
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof tv);
        {
            std::lock_guard<std::mutex> lock(mu_);
            status_.connected = true;
            status_.last_error.clear();
        }

        std::string buffer;
        bool seed = false;
        while (!stop_) {
            if (parked_) {   // the game is frozen: keep the connection, ask nothing
                nap(100);
                continue;
            }
            std::vector<int> extra;
            {
                std::lock_guard<std::mutex> lock(mu_);
                extra = extra_;
            }
            const std::string msg = (seed ? received.message(extra) : placement_) + "\n";
            if (send(s, msg.data(), int(msg.size()), 0) != int(msg.size())) {
                set_error("send failed");
                break;
            }
            // Read one reply line, allowing up to 5 s.
            std::string line;
            bool got = false, lost = false;
            for (int waited = 0; waited < 5000 && !stop_ && !got;) {
                const size_t nl = buffer.find('\n');
                if (nl != std::string::npos) {
                    line = buffer.substr(0, nl);
                    buffer.erase(0, nl + 1);
                    got = true;
                    break;
                }
                char chunk[4096];
                const int n = int(recv(s, chunk, sizeof chunk, 0));
                if (n > 0) buffer.append(chunk, size_t(n));
                else if (n == 0) { lost = true; break; }
                else waited += 1000;   // timeout
            }
            if (stop_) break;
            if (!got) {
                set_error(lost ? "game closed the connection" : "no reply from game");
                break;
            }
            if (!line.empty() && line.back() == '\r') line.pop_back();
            {
                std::lock_guard<std::mutex> lock(mu_);
                if (!parse_reply(line, status_)) status_.last_error = "unrecognised reply";
                else status_.last_error.clear();
                seed = status_.seed_received;
            }
            if (seed) {
                const std::vector<int> checked = parse_checked(line);
                received.update(checked);
                std::lock_guard<std::mutex> lock(mu_);
                status_.items_sent = int(received.items().size() + extra_.size());
                status_.checked = checked;
            }
            nap(interval_ms_);
        }
        close_socket(s);
        if (!stop_) nap(1000);
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        status_.connected = false;
    }
#if defined(_WIN32)
    WSACleanup();
#endif
}

}  // namespace quadm::am2r
