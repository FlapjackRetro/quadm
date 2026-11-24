// SPDX-License-Identifier: GPL-3.0-or-later
// quadm-sprites: builds the stand-in sprite bank (DECISIONS.md #31) from the user's own games.
//
//   quadm-sprites [--data DIR] [--m1 ROM] [--m3 ROM] [--m4 ROM] [--logic DIR] [--deps DIR]
//                 [--patch-data DIR] [--am2r DIR | --no-am2r]
//
// ROMs not given are taken from <data>/games.cfg (default data dir: userdata). Each ROM must pass
// QuadM's checksum check. Writes <data>/sprites/<game>/<item>.png and <data>/sprites/bank.json
// (which ROM each game's sprites came from). Nothing it writes belongs in the repo.
//
// AM2R (Multisquared, <data>/am2r-multiworld unless --am2r names another install), with the
// UndertaleModTool CLI scripts/setup fetched: its item sprites are exported into the bank
// (patches/am2r/sprites-export.csx), then the other games' sprites AM2R has no look-alike for are
// imported into its data file as stand-ins (patches/am2r/sprites-import.csx) and listed in the
// install's .quadm-standins. Reinstalling AM2R removes them: run quadm-sprites again.
#include "am2r.h"
#include "rom_verify.h"
#include "standins.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX   // libstdc++ defines it already
#define NOMINMAX
#endif
#include <windows.h>
#endif

using namespace quadm;
namespace fs = std::filesystem;

namespace {

// UndertaleModTool CLI as scripts/setup fetched it.
std::string utmt_path(const randomize::Dirs &dirs) {
    const fs::path tools = fs::path(dirs.deps).parent_path() / "tools";
#if defined(_WIN32)
    return (tools / "utmt" / "UndertaleModCli.exe").string();
#else
    return (tools / "utmt-linux" / "UndertaleModCli").string();
#endif
}

void set_env(const char *k, const std::string &v) {
#if defined(_WIN32)
    _putenv_s(k, v.c_str());
#else
    setenv(k, v.c_str(), 1);
#endif
}

bool run_utmt(const std::string &utmt, const std::string &data, const std::string &script, const std::string &out,
              std::string &error) {
    set_env("DOTNET_SYSTEM_GLOBALIZATION_INVARIANT", "1");
#if defined(_WIN32)
    const char *null_dev = "NUL";
#else
    const char *null_dev = "/dev/null";
#endif
    std::string cmd = "\"" + utmt + "\" load \"" + data + "\" -s \"" + script + "\"";
    if (!out.empty()) cmd += " -o \"" + out + "\" -f";
    cmd += std::string(" < ") + null_dev + " > " + null_dev;
#if defined(_WIN32)
    cmd = "\"" + cmd + "\"";   // cmd.exe strips one outer pair of quotes
#endif
    if (std::system(cmd.c_str()) != 0) {
        error = "UndertaleModTool failed running " + fs::path(script).filename().string();
        return false;
    }
    return true;
}

// AM2R's item names (its logic's) -> its pickup sprites.
const std::pair<const char *, const char *> kAm2rSprites[] = {
    {"Bombs", "sItemBomb"}, {"Spider Ball", "sItemSpiderBall"}, {"Spring Ball", "sItemJumpBall"},
    {"Hi Jump", "sItemHijump"}, {"Varia Suit", "sItemVariaSuit"}, {"Space Jump", "sItemSpaceJump"},
    {"Speed Booster", "sItemSpeedBooster"}, {"Screw Attack", "sItemScrewAttack"}, {"Gravity Suit", "sItemGravitySuit"},
    {"Charge Beam", "sItemChargeBeam"}, {"Ice Beam", "sItemIceBeam"}, {"Wave Beam", "sItemWaveBeam"},
    {"Spazer", "sItemSpazerBeam"}, {"Plasma Beam", "sItemPlasmaBeam"}, {"Missile", "sItemMissile"},
    {"Super Missile", "sItemSuperMissile"}, {"Energy Tank", "sItemEnergyTank"}, {"Power Bomb", "sItemPowerBomb"},
    {"Metroid", "sItemDNA"}, {"Morph Ball", "sItemMorphBall"}};

bool am2r_sprites(const randomize::Dirs &dirs, const std::string &install, const sprites::Bank &bank, int &exported,
                  std::string &error) {
    const std::string utmt = utmt_path(dirs);
    if (!fs::is_regular_file(utmt)) {
        error = "UndertaleModTool CLI not found (" + utmt + "; run scripts/setup or scripts/install-am2r)";
        return false;
    }
    const std::string data = am2r::data_file((fs::path(install) / am2r::executable_name()).string());
    const fs::path patches = fs::path(dirs.logic).parent_path().parent_path() / "patches" / "am2r";
    const fs::path work = fs::path(bank.dir()) / ".work";
    std::error_code ec;
    fs::remove_all(work, ec);

    // 1. AM2R's own sprites into the bank
    set_env("QUADM_SPRITES_OUT", (work / "export").string());
    if (!run_utmt(utmt, data, (patches / "sprites-export.csx").string(), "", error)) return false;
    exported = 0;
    for (const auto &[item, name] : kAm2rSprites) {
        sprites::Sprite s;
        for (int f = 0;; ++f) {
            sprites::Sprite frame;
            std::string ignore;
            if (!sprites::load_png((work / "export" / (std::string(name) + "_" + std::to_string(f) + ".png")).string(), frame, ignore))
                break;
            s.px.insert(s.px.end(), frame.px.begin(), frame.px.begin() + 256);
            ++s.frames;
        }
        if (!s.frames) continue;
        if (!bank.put("m2", item, s, error)) return false;
        ++exported;
    }
    std::printf("m2: %d sprites from AM2R\n", exported);

    // 2. stand-ins: every other game's banked item AM2R has no look-alike for
    std::vector<std::pair<std::string, sprites::Sprite>> standins;
    for (const char *tag : {"m1", "m3", "m4"}) {
        const fs::path d = fs::path(bank.dir()) / tag;
        if (!fs::is_directory(d)) continue;
        for (const auto &e : fs::directory_iterator(d)) {
            if (e.path().extension() != ".png") continue;
            const std::string item = e.path().stem().string();
            // every item: the game's own sprite is shown even where AM2R has a look-alike (#32)
            sprites::Sprite s;
            if (!bank.get(tag, item, s, error)) return false;
            standins.emplace_back(am2r::standin_sprite(tag, item), s);
        }
    }
    std::set<std::string> want;
    for (const auto &st : standins) want.insert(st.first);
    if (want == am2r::installed_standins(install)) {
        std::printf("m2: its %zu stand-ins are already in place\n", want.size());
        fs::remove_all(work, ec);
        return true;
    }
    // Progress through the import, flushed: a Windows-only crash in this step (TODO.md) shows
    // where it stops.
    auto step = [](const char *what) {
        std::fprintf(stderr, "m2: %s\n", what);
        std::fflush(stderr);
    };
    step("building the stand-in atlas");
    // one texture page, 16 frames to a row
    size_t frames = 0;
    for (const auto &st : standins) frames += size_t(st.second.frames);
    const int w = 256, h = int((frames + 15) / 16) * 16;
    std::vector<uint32_t> atlas(size_t(w) * size_t(h), 0);
    std::string listing;
    size_t k = 0;
    for (const auto &[name, s] : standins)
        for (int f = 0; f < s.frames; ++f, ++k) {
            const int x0 = int(k % 16) * 16, y0 = int(k / 16) * 16;
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 16; ++x) atlas[size_t(y0 + y) * w + size_t(x0 + x)] = s.at(f, x, y);
            listing += name + " " + std::to_string(f) + " " + std::to_string(x0) + " " + std::to_string(y0) + "\n";
        }
    step("creating the import folder");
    fs::create_directories(work / "import", ec);
    step("writing the atlas");
    if (!sprites::save_png_rgba((work / "import" / "atlas.png").string(), w, h, atlas, error)) return false;
    std::ofstream((work / "import" / "atlas.txt").string()) << listing;
    step("importing into AM2R (UndertaleModTool)");
    set_env("QUADM_STANDINS", (work / "import").string());
    const std::string patched = data + ".quadm";
    if (!run_utmt(utmt, data, (patches / "sprites-import.csx").string(), patched, error)) return false;
    if (!fs::is_regular_file(patched) || fs::file_size(patched) == 0) {
        error = "the stand-in import produced no data file";
        return false;
    }
    step("replacing data.win");
    fs::rename(patched, data, ec);
    if (ec) {
        error = "cannot replace " + data + ": " + ec.message();
        return false;
    }
    std::ofstream list(fs::path(install) / ".quadm-standins");
    for (const auto &n : want) list << n << "\n";
    std::printf("m2: %zu stand-ins imported into %s\n", want.size(), data.c_str());
    fs::remove_all(work, ec);
    return true;
}

}  // namespace

#if defined(_WIN32)
// A crash report for the Windows-only crash in the stand-in import (TODO.md): the exception, where
// it happened (module and offset into it) and the stack words that point into quadm-sprites.exe,
// as offsets that `objdump -d` / `addr2line` on the same build turn into functions. Nothing on a
// normal run.
LONG WINAPI report_crash(EXCEPTION_POINTERS *e) {
    auto module_of = [](const void *addr, uintptr_t &base, char *name, DWORD n) {
        HMODULE m = nullptr;
        name[0] = 0;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCSTR>(addr), &m))
            return false;
        base = reinterpret_cast<uintptr_t>(m);
        GetModuleFileNameA(m, name, n);
        return true;
    };
    const EXCEPTION_RECORD *rec = e->ExceptionRecord;
    char name[MAX_PATH];
    uintptr_t base = 0;
    std::fprintf(stderr, "crash: exception 0x%08lX at %p", static_cast<unsigned long>(rec->ExceptionCode), rec->ExceptionAddress);
    if (module_of(rec->ExceptionAddress, base, name, MAX_PATH))
        std::fprintf(stderr, " = %s + 0x%llx", name,
                     static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(rec->ExceptionAddress) - base));
    if (rec->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && rec->NumberParameters >= 2)
        std::fprintf(stderr, " (%s %p)", rec->ExceptionInformation[0] == 1 ? "writing" : "reading",
                     reinterpret_cast<void *>(rec->ExceptionInformation[1]));
    std::fprintf(stderr, "\n");
    // return addresses on the stack that point into this program
    const uintptr_t exe = reinterpret_cast<uintptr_t>(GetModuleHandleA(nullptr));
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(exe);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS *>(exe + uintptr_t(dos->e_lfanew));
    const uintptr_t exe_end = exe + nt->OptionalHeader.SizeOfImage;
    const auto *sp = reinterpret_cast<const uintptr_t *>(e->ContextRecord->Rsp);
    std::fprintf(stderr, "crash: stack (offsets into quadm-sprites.exe):");
    MEMORY_BASIC_INFORMATION mi;
    const uintptr_t *stack_end = sp;   // the committed stack above the stack pointer
    if (VirtualQuery(sp, &mi, sizeof mi) && mi.State == MEM_COMMIT)
        stack_end = reinterpret_cast<const uintptr_t *>(static_cast<const char *>(mi.BaseAddress) + mi.RegionSize);
    int shown = 0;
    for (const uintptr_t *w = sp; w < stack_end && w < sp + 8192 && shown < 24; ++w) {
        const uintptr_t v = *w;
        if (v > exe && v < exe_end) {
            std::fprintf(stderr, " 0x%llx", static_cast<unsigned long long>(v - exe));
            ++shown;
        }
    }
    std::fprintf(stderr, "\n");
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

int main(int argc, char **argv) {
#if defined(_WIN32)
    SetUnhandledExceptionFilter(report_crash);
#endif
    randomize::Dirs dirs;
    std::string data = "userdata";
    std::map<std::string, std::string> roms;
    std::string am2r_dir;
    bool am2r = true;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--data") data = next();
        else if (a == "--m1" || a == "--m3" || a == "--m4") roms[a.substr(2)] = next();
        else if (a == "--logic") dirs.logic = next();
        else if (a == "--deps") dirs.deps = next();
        else if (a == "--patch-data") dirs.patch = next();
        else if (a == "--am2r") am2r_dir = next();
        else if (a == "--no-am2r") am2r = false;
        else {
            std::printf("usage: quadm-sprites [--data DIR] [--m1 ROM] [--m3 ROM] [--m4 ROM] [--logic DIR] [--deps DIR] [--patch-data DIR] [--am2r DIR | --no-am2r]\n");
            return a == "-h" || a == "--help" ? 0 : 2;
        }
    }
    {   // games.cfg: "tag=path"
        std::ifstream f(fs::path(data) / "games.cfg");
        for (std::string line; std::getline(f, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            const size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            const std::string tag = line.substr(0, eq);
            if ((tag == "m1" || tag == "m3" || tag == "m4") && !roms.count(tag)) roms[tag] = line.substr(eq + 1);
        }
    }
    const sprites::Bank bank((fs::path(data) / "sprites").string());
    Json manifest = Json::object();
    {
        Json old;
        std::string ignore;
        if (read_json_file(bank.dir() + "/bank.json", old, ignore)) manifest = old;
    }
    int failed = 0;
    for (const char *tag : {"m1", "m3", "m4"}) {
        auto it = roms.find(tag);
        if (it == roms.end() || it->second.empty()) {
            std::printf("%s: no ROM (give it with --%s), skipped\n", tag, tag);
            continue;
        }
        std::ifstream f(it->second, std::ios::binary);
        std::vector<uint8_t> rom((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        RomCheck check = verify_rom(game_from_tag(tag), rom);
        if (!check.ok) {
            std::fprintf(stderr, "%s: %s\n", tag, check.message.c_str());
            ++failed;
            continue;
        }
        std::vector<std::string> log;
        std::string err;
        if (!standins::export_game(dirs, tag, rom, bank, &log, err)) {
            std::fprintf(stderr, "%s: %s\n", tag, err.c_str());
            ++failed;
            continue;
        }
        Json g = Json::object();
        g.set("rom_sha1", check.sha1);
        g.set("sprites", int(log.size()));
        manifest.set(tag, g);
        std::printf("%s: %zu sprites from %s\n", tag, log.size(), game_name(game_from_tag(tag)));
    }
    if (am2r) {
        if (am2r_dir.empty()) am2r_dir = (fs::path(data) / "am2r-multiworld").string();
        std::string err;
        int n = 0;
        if (!fs::is_regular_file(fs::path(am2r_dir) / am2r::executable_name())) {
            std::printf("m2: no Multisquared install in %s, skipped\n", am2r_dir.c_str());
        } else if (!am2r_sprites(dirs, am2r_dir, bank, n, err)) {
            std::fprintf(stderr, "m2: %s\n", err.c_str());
            ++failed;
        } else {
            Json g = Json::object();
            g.set("sprites", n);
            manifest.set("m2", g);
        }
    }
    manifest.set("format", 1);
    std::string err;
    if (!write_json_file(bank.dir() + "/bank.json", manifest, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::printf("sprite bank: %s\n", bank.dir().c_str());
    return failed ? 1 : 0;
}
