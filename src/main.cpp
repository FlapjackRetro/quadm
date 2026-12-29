// SPDX-License-Identifier: GPL-3.0-or-later
// The QuadM hub: one window and one process for the four games. It opens on QuadM's title
// screen (New Game, save slots, options); each slot's seed decides which games are played and
// which are randomized. Zero Mission and Fusion run in mGBA and Super Metroid in bsnes, as
// libretro cores inside the hub; AM2R runs as its own program.
//
//   quadm [--m1 <rom>] [--m2 <AM2R.exe>] [--m3 <rom>] [--m4 <rom>] [--start m1|m2|m3|m4] ...
//   (all options: usage())
//
// Entering a cartridge game resumes at its last in-game save (a snapshot the hub takes when the
// game saves), skipping the title screen and file select. --vanillasaves boots to the title
// screen instead. A game with no snapshot yet boots normally.
//
// AM2R (m2) is installed by quadm-install-am2r: Community Updates in userdata/am2r when it's
// vanilla, Multisquared in userdata/am2r-multiworld plus the hub's TCP link (am2r.cpp) when
// it's randomized (--am2r-multiworld forces Multisquared). The hub hides while it runs and
// comes back when the player saves at the ship. Leaving AM2R for another game parks it (muted,
// hidden and frozen) instead of closing it, so coming back is instant; --am2r-close closes it.
//
// ROM paths are remembered in <data>/games.cfg, so later runs need no arguments.
// Saving at a game's home station offers travel (Realistic mode, DECISIONS.md #11); Esc or F1
// also opens the hub menu (Select+Start no longer does: it is part of Super Metroid's
// warp-to-start, DECISIONS.md #39), and so does L+R+Down+B held for two seconds on a controller
// (#52). F2 shows the debug overlay. Switching writes the current game's save RAM first, like
// turning the console off: progress since the last in-game save is lost.

#include "am2r.h"
#include "archipelago.h"
#include "netconn.h"
#include "delivery.h"
#include "hint.h"
#include "randomize.h"
#include "sm_setup.h"
#include "input.h"
#include "libretro_host.h"
#include "mf_patch.h"
#include "music.h"
#include "process.h"
#include "resume.h"
#include "seed.h"
#include "slots.h"
#include "rom_verify.h"
#include "tracker.h"
#include "terminal.h"
#include "travel.h"
#include "uat.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cctype>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace quadm;

namespace {

// ---------------------------------------------------------------------------------------------
// Games and configuration

struct GameSlot {
    GameId id;
    const char *tag;
    const char *core_name;   // libretro core file stem in the cores directory
    std::string rom;         // user's file; empty = not configured. For m2: AM2R.exe
    bool external;           // runs as its own program, not a libretro core
    float volume;            // hub gain for emulated games (games.cfg "m1.volume=0.5")
};

// Default volumes even out the games by ear (tentative, 2026-11-15; ARCHITECTURE.md, QoL): Fusion and Zero Mission are
// the loudest, Super Metroid a little quieter, AM2R (its own audio, not adjustable here) quietest.
std::array<GameSlot, 4> g_slots = {{
    {GameId::M1, "m1", "mgba_libretro", {}, false, 0.30f},
    {GameId::M2, "m2", nullptr, {}, true, 1.0f},
    {GameId::M3, "m3", "bsnes_libretro", {}, false, 0.40f},
    {GameId::M4, "m4", "mgba_libretro", {}, false, 0.30f},
}};

constexpr int kVolumeSteps = 20;   // 0.05 each

// A volume bar for the menus: "[######--------------]  30%".
std::string volume_text(float v) {
    const int n = int(std::lround(v * kVolumeSteps));
    // ten cells, a half-filled one for an odd step: fits a 40-column row (#47)
    std::string bar = std::string(size_t(n / 2), '#') + (n % 2 ? "+" : "") + std::string(size_t((kVolumeSteps - n) / 2), '-');
    char pct[8];
    std::snprintf(pct, sizeof pct, "%4d%%", n * 100 / kVolumeSteps);
    return bar + pct;
}

GameSlot *slot_for(const std::string &tag) {
    for (auto &s : g_slots)
        if (tag == s.tag) return &s;
    return nullptr;
}

struct Options {
    std::string data_dir = "userdata";
    std::string cores_dir;   // default: "cores" next to the executable, else ./cores
    std::string start;
    bool skip_verify = false;          // development only
    bool vanilla_saves = false;        // boot to title/file select instead of resuming
    bool widescreen = false;           // 16:9 hub and AM2R widescreen HUD (default 4:3)
    bool hub = false;                  // start at the hub menu instead of loading a game
    bool am2r_multiworld = false;      // AM2R via Multisquared + link (randomized; development)
    bool am2r_close = false;           // close AM2R on a game switch instead of parking it
    bool verbose = false;
    bool sphere_hints = false;
    std::map<std::string, std::string> roms;   // from the command line
};

void usage() {
    std::fprintf(stderr,
                 "usage: quadm [--m1 <rom>] [--m2 <AM2R.exe|runner>] [--m3 <rom>] [--m4 <rom>] [--start m1|m2|m3|m4]\n"
                 "             [--hub] [--am2r-multiworld] [--am2r-close] [--data <dir>] [--cores <dir>] [--vanillasaves]\n"
                 "             [--widescreen]\n"
                 "             [--skip-verify] [--verbose] [--sphere-hints]\n"
                 "--verbose: print routine game, delivery, and emulator diagnostics.\n"
                 "--sphere-hints: show the next-item hint in the travel hub for pooled seeds.\n"
                 "--widescreen: 16:9 window and AM2R's widescreen HUD (default: 4:3).\n"
                 "Without --start or --hub, QuadM opens on its title screen.\n"
                 "--start: go straight into that game (development).\n"
                 "--hub: open the development hub menu and pick a game there.\n"
                 "--am2r-multiworld: run AM2R as Multisquared with the hub's link (development;\n"
                 "    vanilla QuadM uses AM2R Community Updates).\n"
                 "--am2r-close: close AM2R when switching to another game (default: park it muted,\n"
                 "    hidden and frozen, and resume it on return).\n"
                 "--vanillasaves: boot games to their title screen instead of resuming at the last save.\n"
                 "ROM paths are saved to <data>/games.cfg and reused on later runs.\n");
}

bool parse_args(int argc, char **argv, Options &o) {
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&](std::string &dst) {
            if (i + 1 >= argc) return false;
            dst = argv[++i];
            return true;
        };
        if (a == "--m1" || a == "--m2" || a == "--m3" || a == "--m4") {
            if (!next(o.roms[a.substr(2)])) return false;
        } else if (a == "--start") { if (!next(o.start)) return false; }
        else if (a == "--data") { if (!next(o.data_dir)) return false; }
        else if (a == "--cores") { if (!next(o.cores_dir)) return false; }
        else if (a == "--skip-verify") { o.skip_verify = true; }
        else if (a == "--vanillasaves") { o.vanilla_saves = true; }
        else if (a == "--widescreen") { o.widescreen = true; }
        else if (a == "--hub") { o.hub = true; }
        else if (a == "--am2r-multiworld") { o.am2r_multiworld = true; }
        else if (a == "--am2r-close") { o.am2r_close = true; }
        else if (a == "--verbose") { o.verbose = true; }
        else if (a == "--sphere-hints") { o.sphere_hints = true; }
        else return false;
    }
    return true;
}

// QuadM's window size as a whole multiple of AM2R's screen (Options > Window size; 0: not chosen
// yet, the first start's default). games.cfg "window.scale=3".
int g_window_scale = 0;

// games.cfg: "tag=path" (ROM, or AM2R.exe for m2) and "tag.volume=0.5" (0-1 in steps of 0.05,
// emulated games; the user, 2026-11-18: at 1 they are already far louder than AM2R), and
// "window.scale=N".
void load_config(const fs::path &path) {
    std::ifstream f(path);
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq), value = line.substr(eq + 1);
        const auto dot = key.find('.');
        if (key == "window.scale") {
            g_window_scale = std::max(0, std::atoi(value.c_str()));
        } else if (dot != std::string::npos && key.substr(dot) == ".volume") {
            if (GameSlot *s = slot_for(key.substr(0, dot))) {
                const float v = std::strtof(value.c_str(), nullptr);
                if (v >= 0.0f) s->volume = std::min(v, 1.0f);
            }
        } else if (GameSlot *s = slot_for(key)) {
            s->rom = value;
        }
    }
}

void save_config(const fs::path &path) {
    std::ofstream f(path);
    for (const auto &s : g_slots)
        if (!s.rom.empty() && !s.external) f << s.tag << '=' << s.rom << '\n';   // AM2R's path is derived
    for (const auto &s : g_slots)
        if (!s.external) f << s.tag << ".volume=" << s.volume << '\n';
    if (g_window_scale > 0) f << "window.scale=" << g_window_scale << '\n';
}

// --- window size (DECISIONS.md #46) ------------------------------------------------------------
// QuadM's window and AM2R's are the same whole multiple of AM2R's own screen, 320x240 (426x240
// with --widescreen), in real pixels, so they stack exactly and nothing is stretched by a fraction.
constexpr int kWindowBaseH = 240;
int window_base_w(bool widescreen) { return widescreen ? 426 : 320; }

// The largest multiple that fits the display's usable area with room for a title bar.
int max_window_scale(SDL_DisplayID display, bool widescreen) {
    float dpi = SDL_GetDisplayContentScale(display);
    if (dpi <= 0.0f) dpi = 1.0f;
    SDL_Rect usable{};
    if (!SDL_GetDisplayUsableBounds(display, &usable) || usable.h <= 0) return 3;
    const int title_bar = int(40.0f * dpi + 0.5f);
    return std::max(1, std::min(usable.w / window_base_w(widescreen), (usable.h - title_bar) / kWindowBaseH));
}

// A first start's: 3x at 100% display scale (960x720), larger on a scaled display.
int default_window_scale(SDL_DisplayID display, bool widescreen) {
    float dpi = SDL_GetDisplayContentScale(display);
    if (dpi <= 0.0f) dpi = 1.0f;
    return std::clamp(int(3.0f * dpi + 0.25f), 1, max_window_scale(display, widescreen));
}

// Sizes the window's client area to exactly w x h pixels. QuadM is DPI-aware, so SDL's window
// units are pixels on Windows and X11; if a platform measures in points instead, convert.
void set_window_pixels(SDL_Window *window, int w, int h) {
    SDL_SetWindowSize(window, w, h);
    SDL_SyncWindow(window);
    int pw = 0, ph = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    if (pw > 0 && pw != w) {
        const float k = float(pw) / float(w);   // pixels per window unit
        SDL_SetWindowSize(window, int(float(w) / k + 0.5f), int(float(h) / k + 0.5f));
        SDL_SyncWindow(window);
    }
}

fs::path find_cores_dir(const Options &o) {
    if (!o.cores_dir.empty()) return o.cores_dir;
    if (const char *base = SDL_GetBasePath()) {
        for (fs::path p : {fs::path(base) / "cores", fs::path(base) / ".." / "cores"})
            if (fs::is_directory(p)) return p;
    }
    return "cores";
}

// QuadM's data (logic, patch templates) and the pinned apworlds scripts/setup fetched: next to the
// executable or one folder up (build/quadm in the repo), else the current directory. A player
// install will copy them next to the hub (TODO.md, "Bundle the writers' runtime data").
randomize::Dirs find_data_dirs() {
    std::vector<fs::path> bases;
    if (const char *base = SDL_GetBasePath()) bases = {fs::path(base), fs::path(base) / ".."};
    bases.push_back(fs::current_path());
    for (const auto &b : bases) {
        std::error_code ec;
        if (fs::is_regular_file(b / "data" / "logic" / "m1.json", ec)) {
            const fs::path root = fs::weakly_canonical(b, ec);
            return {(root / "data" / "logic").string(), (root / "data" / "patch").string(),
                    (root / "deps" / "src").string(), ""};
        }
    }
    return {};
}

// A helper program shipped beside the hub (quadm-sprites, quadm-install-am2r); "" if it isn't there.
fs::path tool_path(const char *stem) {
    const char *base = SDL_GetBasePath();
#if defined(_WIN32)
    const fs::path p = fs::path(base ? base : "") / (std::string(stem) + ".exe");
#else
    const fs::path p = fs::path(base ? base : "") / stem;
#endif
    std::error_code ec;
    return fs::is_regular_file(p, ec) ? p : fs::path();
}

std::string lower_ext(const fs::path &p) {
    std::string e = p.extension().string();
    for (char &c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
    return e;
}

// The cartridge game a file is, by its SHA-1 (verify_rom); nullptr if none. Fills `sha1`.
GameSlot *identify_rom(const fs::path &p, std::string *sha1 = nullptr) {
    const std::string ext = lower_ext(p);
    if (ext != ".sfc" && ext != ".smc" && ext != ".gba") return nullptr;
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec || size < (256u << 10) || size > (64u << 20)) return nullptr;
    std::ifstream f(p, std::ios::binary);
    const std::vector<uint8_t> image((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    for (auto &g : g_slots) {
        if (g.external || (ext == ".gba") != (g.id != GameId::M3)) continue;
        std::vector<uint8_t> copy = image;   // verify_rom strips an SNES copier header
        const RomCheck check = verify_rom(g.id, copy);
        if (check.ok) {
            if (sha1) *sha1 = check.sha1;
            return &g;
        }
    }
    return nullptr;
}

// First run (DECISIONS.md #44): ROMs put in QuadM's folder, or a "roms" folder in it, are found by
// their SHA-1, so a new player gives no paths. Fills the games without a ROM (or whose file is gone)
// and returns their tags.
std::vector<std::string> discover_roms() {
    std::vector<std::string> found;
    auto missing = [](const GameSlot &g) {
        std::error_code ec;
        return !g.external && (g.rom.empty() || !fs::is_regular_file(g.rom, ec));
    };
    if (std::none_of(g_slots.begin(), g_slots.end(), missing)) return found;
    std::vector<fs::path> dirs;
    std::vector<fs::path> bases;
    if (const char *base = SDL_GetBasePath()) bases = {fs::path(base), fs::path(base) / ".."};
    bases.push_back(fs::current_path());
    for (const auto &b : bases)
        for (const fs::path &d : {b, b / "roms"}) {
            std::error_code ec;
            const fs::path c = fs::weakly_canonical(d, ec);
            if (!ec && fs::is_directory(c, ec) && std::find(dirs.begin(), dirs.end(), c) == dirs.end()) dirs.push_back(c);
        }
    for (const auto &d : dirs) {
        std::error_code ec;
        for (const auto &e : fs::directory_iterator(d, ec)) {
            if (!e.is_regular_file(ec)) continue;
            GameSlot *g = identify_rom(e.path());
            if (g && missing(*g)) {
                g->rom = e.path().string();
                found.push_back(g->tag);
                std::fprintf(stderr, "found %s: %s\n", game_name(g->id), g->rom.c_str());
            }
        }
    }
    return found;
}

// AM2R's program in the preferred variant's install (userdata/am2r-multiworld or userdata/am2r),
// else the other's; "" with neither installed (the player may install one or both, #45).
std::string installed_am2r(const fs::path &data_dir, bool multiworld_first) {
    std::error_code ec;
    for (bool mw : {multiworld_first, !multiworld_first}) {
        const fs::path exe = fs::absolute(data_dir / (mw ? "am2r-multiworld" : "am2r") / am2r::executable_name(), ec);
        if (fs::is_regular_file(exe, ec)) return exe.string();
    }
    return "";
}

fs::path core_path(const fs::path &dir, const GameSlot &s) {
#if defined(_WIN32)
    return dir / (std::string(s.core_name) + ".dll");
#elif defined(__APPLE__)
    return dir / (std::string(s.core_name) + ".dylib");
#else
    return dir / (std::string(s.core_name) + ".so");
#endif
}

SDL_PixelFormat to_sdl(retro_pixel_format f) {
    switch (f) {
    case RETRO_PIXEL_FORMAT_XRGB8888: return SDL_PIXELFORMAT_XRGB8888;
    case RETRO_PIXEL_FORMAT_RGB565:   return SDL_PIXELFORMAT_RGB565;
    default:                          return SDL_PIXELFORMAT_XRGB1555;
    }
}

// ---------------------------------------------------------------------------------------------
// Hub: owns the window, audio, input, and whichever game is running

class Hub {
public:
    Hub(SDL_Renderer *r, const Options &o, fs::path save_dir, fs::path system_dir, fs::path cores)
        : renderer_(r), opt_(o), save_dir_(std::move(save_dir)), system_dir_(std::move(system_dir)),
          cores_dir_(std::move(cores)) {
        input_.load(input_config_path().string());   // bindings from Options > Controls, if saved
        input_.open_connected();
        SDL_GetWindowSize(SDL_GetRenderWindow(renderer_), &hub_w_, &hub_h_);
        dirs_ = find_data_dirs();
        version_ = randomize::release_version(dirs_, QUADM_VERSION);
        dirs_.map_pools = (data_root() / "map-pools").string();
        dirs_.sprites = (save_dir_.parent_path() / "sprites").string();   // userdata/sprites
    }

    ~Hub() {
        // A close during generation lets the slot finish writing before its inputs are destroyed.
        if (seed_job_.valid()) seed_job_.wait();
        if (tool_) SDL_DestroyProcess(tool_);   // a helper still running finishes on its own
        if (external_running()) current_ = nullptr;   // closed below rather than parked
        unload();
        close_am2r();   // running or parked
        input_.close_all();
    }

    // `file_slot` (1-3): which in-game file to resume (QuadM slot N = file N in every game);
    // 0 = whichever file has the newest snapshot (development paths: --start, the F1 menu).
    bool load(GameSlot &slot, std::string &error, int file_slot = 0) {
        unload();
        screen_ = Screen::None;
        // The QuadM slot whose files this is: the one picked, or on development paths (the F1 menu)
        // the one being played.
        ctx_slot_ = file_slot ? file_slot : play_slot_;
        if (slot.external) return load_external(slot, error, file_slot);
        std::vector<uint8_t> image;
        if (own_files(slot, ctx_slot_)) {
            // A game this slot randomizes: its patched ROM, made from the verified original at New
            // Game (and remade from the seed file if it has gone missing).
            fs::path rom;
            if (!ensure_patched_rom(slot, ctx_slot_, rom, error)) return false;
            std::ifstream f(rom, std::ios::binary);
            image.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            if (slot.id == GameId::M4 && delivery_open(ctx_slot_)) {
                for (const auto &station : region_hints_.fusion_stations()) {
                    std::string why;
                    if (!mf::set_terminal_hint_dialogue(image, dirs_.deps + "/fusion-apworld/worlds/metroidfusion", station.first, why))
                        std::fprintf(stderr, "Fusion station dialogue: %s\n", why.c_str());
                }
            }
            terminal::detail("%s: randomized ROM %s\n", game_name(slot.id), rom.string().c_str());
        } else {
            std::ifstream f(slot.rom, std::ios::binary);
            if (!f) {
                error = "cannot read " + slot.rom;
                return false;
            }
            image.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            RomCheck check = verify_rom(slot.id, image);
            if (terminal::verbose || !check.ok)
                std::fprintf(stderr, "%s%s\n", check.message.c_str(),
                             check.stripped_header ? " (copier header removed)" : "");
            if (!check.ok && !opt_.skip_verify) {
                error = check.message;
                return false;
            }
        }

        HostCallbacks cb;
        cb.video = [this](const VideoFrame &f) { on_video(f); };
        cb.audio = [this](const int16_t *s, size_t frames) {
            if (audio_) SDL_PutAudioStreamData(audio_, s, int(frames * 2 * sizeof(int16_t)));
        };
        cb.poll_input = [] { SDL_PumpEvents(); };
        cb.joypad_pressed = [this](unsigned port, unsigned id) {
            return !menu_open_ && !prompt_open_ && input_.pressed(port, id);
        };
        // Cores can log heavily (mGBA logs every DMA at info level); writing that to a Windows
        // console stalls emulation, so only warnings and errors are shown unless --verbose.
        cb.log = [](retro_log_level lvl, const std::string &msg) {
            if (!terminal::verbose && lvl < RETRO_LOG_WARN) return;
            static const char *names[] = {"debug", "info", "warn", "error"};
            std::fprintf(stderr, "[core %s] %s\n", lvl <= RETRO_LOG_ERROR ? names[lvl] : "?",
                         msg.c_str());
        };

        // Cores get a stable name (<data>/run/m3.sfc) instead of the user's file name: bsnes reads
        // the image from that file and names its own save after it (saves/m3.srm), so renaming
        // the ROM never orphans a save. The run/ copy is the user's own data, in userdata only.
        const fs::path saves = saves_dir(slot, ctx_slot_);
        const fs::path run_dir = saves.parent_path() / "run";
        fs::create_directories(run_dir);
        fs::create_directories(saves);
        const std::string game_name_for_core =
            (run_dir / (std::string(slot.tag) + fs::path(slot.rom).extension().string())).string();
        const fs::path core = core_path(cores_dir_, slot);
        if (!core_.open(core.string(), system_dir_.string(), saves.string(), cb, error) ||
            !core_.load_game(game_name_for_core, std::move(image), error)) {
            core_.close();
            return false;
        }
        const auto &av = core_.av_info();
        // Sanity check: every supported ROM is a US release, so the core must report NTSC/GBA
        // timing. Anything else means the core did not run the image the hub verified.
        const double expected_fps = (slot.id == GameId::M3) ? 60.0988 : 59.7275;
        if (av.timing.fps < expected_fps - 1.0 || av.timing.fps > expected_fps + 1.0) {
            error = std::string(game_name(slot.id)) + ": core reports " + std::to_string(av.timing.fps) +
                    " fps, expected ~" + std::to_string(expected_fps) + " (wrong region or image)";
            core_.close();
            return false;
        }

        current_ = &slot;
        core_.load_save_ram(save_path(slot, ctx_slot_).string());
        // Shared save files: QuadM slot N is in-game file N. A randomized slot's files are its own,
        // so whichever in-game file was saved last is the one to resume.
        active_file_ = file_slot && !own_files(slot, ctx_slot_) ? file_slot : newest_resume_file(slot);
        resume_status_ = "vanilla saves: booted to title";
        if (!opt_.vanilla_saves) {
            ResumeState snap;
            std::string why;
            const std::string file = " (file " + std::to_string(active_file_) + ")";
            bool report = terminal::verbose;
            if (!read_resume(resume_path(slot, ctx_slot_, active_file_).string(), snap) &&
                !(active_file_ == 1 && read_resume(legacy_resume_path(slot, ctx_slot_).string(), snap)))
                resume_status_ = "no snapshot for this file yet: booted to title" + file;
            else if (apply_resume(core_, snap, why))
                resume_status_ = "resumed at last save" + file;
            else {
                resume_status_ = "snapshot not used (" + why + "): booted to title" + file;
                report = true;
            }
            if (report) std::fprintf(stderr, "%s: %s\n", game_name(slot.id), resume_status_.c_str());
        }
        home_ = home_spec(slot.id);
        SeedRecord record;
        maprando_running_ = slot.id == GameId::M3 && record_for(ctx_slot_, record) && record.sm_maprando;
        if (maprando_running_) {
            // stats.asm increments this word at a station or ship save. The
            // adjacent global play timer changes even while no save is in progress.
            home_.save_begin = 0x1E14;
            home_.save_end = 0x1E16;
            // The custom ship start uses its own load-station index. A save in
            // Landing Site itself can only be the ship.
            home_.station_addr = 0x079B;
            home_.home_station = 0x91F8;
            home_.location_label = "room";
        }
        watch_.reset(core_, home_);
        start_delivery(slot.tag);
        copy_save_ram(sram_copy_);
        saves_seen_ = 0;
        prompt_open_ = false;

        terminal::detail("%s: %s %s, %ux%u @ %.3f fps\n", game_name(slot.id),
                     core_.system_info().library_name, core_.system_info().library_version,
                     av.geometry.base_width, av.geometry.base_height, av.timing.fps);

        SDL_AudioSpec spec{SDL_AUDIO_S16, 2, int(av.timing.sample_rate)};
        audio_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (audio_) {
            SDL_SetAudioStreamGain(audio_, slot.volume);
            SDL_ResumeAudioStreamDevice(audio_);
        } else {
            std::fprintf(stderr, "no audio: %s\n", SDL_GetError());
        }

        frame_ns_ = 1e9 / (av.timing.fps > 0 ? av.timing.fps : 60.0);
        owed_ = 0;
        last_ = SDL_GetTicksNS();
        return true;
    }

    // AM2R: start the program, the TCP link it expects, and the save-file watch.
    bool load_external(GameSlot &slot, std::string &error, int file_slot) {
        const bool mw = am2r_multiworld_for(ctx_slot_);
        // A parked AM2R playing the same file of the same variant just carries on; otherwise it is
        // closed first.
        if (am2r_parked_) {
            if (process_.running() && am2r_mw_ == mw && ctx_slot_ == am2r_slot_)
                return unpark_am2r(slot);
            close_am2r();
        }
        const std::string exe = am2r_exe(mw).string();
        if (!fs::is_regular_file(exe)) {
            error = std::string("AM2R not installed: ") + exe + " (run scripts/install-am2r)";
            return false;
        }
        // Randomized slot: the seed's placement, sent through the link (DECISIONS.md #14, #17).
        std::string placement = am2r::test_placement_message();
        std::map<int, std::string> foreign_names;   // other games' items at AM2R locations
        std::map<int, std::string> foreign_sprites;  // ...and the sprites they show (DECISIONS.md #31)
        SeedRecord rec;
        if (mw && record_for(ctx_slot_, rec) && rec.is_randomized("m2")) {
            const std::set<std::string> standins = am2r::installed_standins(fs::path(exe).parent_path().string());
            Json seed, logic;
            if (!read_json_file(seed_file_path(ctx_slot_).string(), seed, error) ||
                // (any preset's file: they differ only in rules; ids and names come from m2.json)
                !read_json_file(dirs_.logic + "/m2.json", logic, error) ||
                !am2r::placement_from_seed(seed, logic, placement, error, &foreign_names, &foreign_sprites,
                                           &standins)) {
                error = "AM2R: " + error;
                return false;
            }
        }
        am2r_data_dir_ = am2r::game_data_dir();
        const std::string save_dir = am2r::save_dir(am2r_data_dir_, mw);
        if (save_dir.empty()) {
#if defined(_WIN32)
            error = "AM2R: LOCALAPPDATA is not set, so its saves can't be found";
#else
            error = "AM2R: HOME is not set, so its saves can't be found";
#endif
            return false;
        }
        const std::string data_file = am2r::data_file(exe);
        const uint32_t game_id = am2r::read_game_id(data_file);
        if (game_id == 0) {
            error = "AM2R: cannot read " + data_file;
            return false;
        }
        am2r_save_dir_ = save_dir;
        am2r_game_id_ = game_id;
        // A QuadM slot's AM2R save is the hub's (DECISIONS.md #25): only that slot's save is put in
        // AM2R's save folder, as save1, so AM2R's file select never shows another slot's game.
        // Development paths (no slot) use whatever is there, as before.
        int staged = 0;
        am2r_slot_ = ctx_slot_;
        if (ctx_slot_ > 0) {
            const std::string backup =
                (save_dir_.parent_path() / "am2r-backup" / (std::string(mw ? "multiworld-" : "vanilla-") + now_stamp()))
                    .string();
            const std::array<std::string, 3> stores = {am2r_store(1, mw).string(), am2r_store(2, mw).string(),
                                                       am2r_store(3, mw).string()};
            if (!am2r::stage_slot_save(save_dir, ctx_slot_, stores, backup, staged, error)) {
                error = "AM2R: " + error;
                return false;
            }
            terminal::detail("AM2R: slot %d's save %s\n", ctx_slot_,
                         staged ? "staged as save1" : "not made yet: AM2R starts at its title (new game)");
        }
        // AM2R's controls are kept for both variants (DECISIONS.md #28): a change made in either
        // carries over to the other.
        if (am2r::apply_controls(am2r::config_path(am2r_data_dir_, mw), am2r_controls_path().string()))
            terminal::detail("AM2R: controls set from QuadM's copy (%s)\n", am2r_controls_path().string().c_str());
        save_watch_.reset(save_dir, game_id);
        am2r_mw_ = mw;
        am2r_dna_active_ = false;
        am2r_finish_file_.clear();
        if (!mw && open_slot_ledger(ctx_slot_) && !ledger_.finished("m2")) {
            const auto launch = std::chrono::system_clock::now().time_since_epoch().count();
            am2r_finish_file_ = "quadm-finish-" + std::to_string(launch) + ".txt";
            am2r_next_finish_poll_ = 0;
        }
        if (mw) {   // vanilla has nothing to link
            if (!am2r::write_names_file(am2r_data_dir_, foreign_names, error, foreign_sprites)) return false;
            link_.start(placement, am2r::kDefaultPort, 1000, foreign_names);
            am2r_delivery_ = delivery_open(ctx_slot_) && read_json_file(dirs_.logic + "/m2.json", m2_logic_, error);
            if (am2r_delivery_) {
                m2_names_ = delivery::am2r_location_names(m2_logic_);
                am2r_delivery_tick();
                am2r_dna_active_ = region_hints_.am2r_dna_enabled() && publish_am2r_dna();
            }
        }
        // The boot file tells QuadM's AM2R patch to connect to the hub and, unless --vanillasaves,
        // to load a save file directly: the slot's (save1), or on development paths `file_slot`
        // (0: the most recently written one), if it exists.
        int resume_slot = 0;
        if (!opt_.vanilla_saves) {
            if (ctx_slot_ > 0) {
                resume_slot = staged;
            } else {
                resume_slot = file_slot ? file_slot : am2r::newest_save_slot(save_dir);
                if (resume_slot && !fs::exists(fs::path(save_dir) / ("save" + std::to_string(resume_slot))))
                    resume_slot = 0;
            }
        }
        resume_status_ = resume_slot ? "resuming slot " + std::to_string(resume_slot)
                                     : (opt_.vanilla_saves ? "vanilla saves: title screen" : "no save yet: title screen");
        SDL_Window *w = SDL_GetRenderWindow(renderer_);
        SDL_GetWindowPosition(w, &am2r_rect_.x, &am2r_rect_.y);
        SDL_GetWindowSize(w, &am2r_rect_.w, &am2r_rect_.h);
        // AM2R sizes its own window from this: the hub's multiple of AM2R's screen (#46). AM2R is
        // started DPI-aware (process.cpp), so its pixels are the hub's on a scaled display too.
        int am2r_scale = 1;
        {
            int pw = 0, ph = 0;
            SDL_GetWindowSizeInPixels(w, &pw, &ph);
            am2r_scale = std::max(1, ph / kWindowBaseH);
            terminal::detail("hub window: %dx%d (%dx%d pixels) at %d,%d, display scale %.2f; AM2R scale %d\n",
                         am2r_rect_.w, am2r_rect_.h, pw, ph, am2r_rect_.x, am2r_rect_.y,
                         double(SDL_GetWindowDisplayScale(w)), am2r_scale);
        }
        if (!am2r::write_boot_file(am2r_data_dir_, resume_slot, opt_.widescreen, am2r_scale, error,
                                   am2r_dna_active_, am2r_finish_file_)) {
            link_.stop();
            return false;
        }
        const std::vector<std::string> args;
        if (!process_.start(exe, args, fs::path(exe).parent_path().string(), error)) {
            am2r::remove_boot_file(am2r_data_dir_);
            link_.stop();
            return false;
        }
        current_ = &slot;
        prompt_open_ = false;
        link_seen_ = !mw;   // vanilla: nothing to wait for, so the hub hides straight away
        // GameMaker positions its window while starting up, so keep centring it over the hub for
        // a few seconds rather than once. (Only moved, never resized: see am2r::write_boot_file.)
        am2r_place_until_ = SDL_GetTicks() + 8000;
        am2r_next_place_ = 0;
        // The mixer may have kept a mute from a hub that died while AM2R was parked: clear it once
        // the game's audio stream exists.
        am2r_unmute_pending_ = true;
        am2r_unmute_at_ = SDL_GetTicks() + 2000;
        am2r_file_ = resume_slot;
        last_save_ = am2r::SaveInfo{};
        terminal::detail("AM2R: started %s; watching %s\n", exe.c_str(), save_dir.c_str());
        return true;
    }

    bool external_running() const { return current_ && current_->external; }

    // Keeps the hub and AM2R stacked (#46): whichever window the player moved, the other follows.
    // The hub was moved since the last look: AM2R is centred on it. Otherwise the hub goes to
    // wherever AM2R is (hidden or not, so it reappears in place). Windows drags the window in a
    // loop of its own, so the other one catches up when the drag ends.
    void follow_windows() {
        SDL_Window *w = SDL_GetRenderWindow(renderer_);
        int hx = 0, hy = 0, hw = 0, hh = 0;
        SDL_GetWindowPosition(w, &hx, &hy);
        SDL_GetWindowSize(w, &hw, &hh);
        int ax = 0, ay = 0, aw = 0, ah = 0;
        if (!process_.window_rect(ax, ay, aw, ah)) return;
        if (follow_valid_ && (hx != follow_hx_ || hy != follow_hy_)) {
            process_.center_window(hx, hy, hw, hh);
        } else {
            const int want_x = ax + (aw - hw) / 2, want_y = ay + (ah - hh) / 2;
            if (want_x != hx || want_y != hy) {
                SDL_SetWindowPosition(w, want_x, want_y);
                SDL_SyncWindow(w);
                SDL_GetWindowPosition(w, &hx, &hy);   // where it ended up (a window manager may adjust)
            }
        }
        follow_hx_ = hx;
        follow_hy_ = hy;
        follow_valid_ = true;
    }

    // Leaving AM2R for another game: mute it, hide its window and freeze it (the link keeps its
    // connection but stops asking). load_external() resumes it. Its unsaved progress is kept,
    // like a paused console.
    void park_am2r() {
        if (am2r_mw_) link_.park(true);
        const bool muted = process_.set_muted(true);
        const bool hidden = process_.hide_windows();
        const bool frozen = process_.suspend();
        am2r_parked_ = true;
        if (terminal::verbose || !frozen)
            std::fprintf(stderr, "AM2R parked:%s%s%s\n", muted ? " muted" : " (no audio stream to mute)",
                         hidden ? ", hidden" : ", (no window to hide)", frozen ? ", frozen" : ", (could not freeze)");
    }

    // Back into a parked AM2R: thaw, show and unmute it, and resume the link.
    bool unpark_am2r(GameSlot &slot) {
        process_.resume();
        process_.show_windows();
        process_.set_muted(false);
        if (am2r_mw_) link_.park(false);
        am2r_parked_ = false;
        save_watch_.reset(am2r_save_dir_, am2r_game_id_);   // saves from before parking never fire
        current_ = &slot;
        prompt_open_ = false;
        link_seen_ = !am2r_mw_ || link_.status().connected;
        // The window manager may have placed the shown window anywhere (X11 maps it afresh).
        am2r_place_until_ = SDL_GetTicks() + 2000;
        am2r_next_place_ = 0;
        resume_status_ = "resumed from parked";
        terminal::detail("AM2R resumed\n");
        return true;
    }

    // Ends AM2R, parked or running: like turning the console off, only in-game saves are kept.
    void close_am2r() {
        link_.stop();
        process_.terminate();   // unmutes, shows and resumes a parked game first
        std::string err;
        if (am2r_slot_ > 0 && !am2r_save_dir_.empty() &&
            !am2r::capture_newest(am2r_save_dir_, am2r_store(am2r_slot_, am2r_mw_).string(), err))
            std::fprintf(stderr, "AM2R: %s\n", err.c_str());
        if (!am2r_data_dir_.empty() &&
            am2r::capture_controls(am2r::config_path(am2r_data_dir_, am2r_mw_), am2r_controls_path().string()))
            terminal::detail("AM2R: controls changed; kept for both AM2R variants\n");
        if (!am2r_data_dir_.empty()) am2r::remove_boot_file(am2r_data_dir_);   // normally already gone
        if (!am2r_finish_file_.empty()) {
            std::error_code ec;
            fs::remove(fs::path(am2r_data_dir_) / am2r_finish_file_, ec);
            am2r_finish_file_.clear();
        }
        am2r_parked_ = false;
    }

    // Leave the current game: AM2R is parked (or closed with --am2r-close); a core game has
    // its pending checks recorded, its save RAM written and the core closed.
    void unload() {
        sample_play_clock(false);
        save_play_clock();
        if (external_running()) {
            if (!opt_.am2r_close && process_.running()) park_am2r();
            else close_am2r();
            current_ = nullptr;
            return;
        }
        // mGBA exposes save RAM and the hub writes it; bsnes saves its own file in retro_unload_game
        // (its memory interface returns nothing). Either way the save lands in saves/<tag>.srm.
        if (mw_client_ && core_.game_loaded()) delivery_tick();   // checks made since the last tick
        mw_client_.reset();
        if (current_ && core_.game_loaded()) core_.write_save_ram(save_path(*current_, ctx_slot_).string());
        core_.close();
        if (audio_) SDL_DestroyAudioStream(audio_);
        audio_ = nullptr;
        if (texture_) SDL_DestroyTexture(texture_);
        texture_ = nullptr;
        if (prescaled_) SDL_DestroyTexture(prescaled_);
        prescaled_ = nullptr;
        pre_w_ = pre_h_ = 0;
        current_ = nullptr;
    }

    // Returns false when the user quits.
    bool frame() {
        // Slot files belong to the worker until it publishes its result.
        if (screen_ != Screen::Generating) {
            tracker_tick();
            ap_pump();
        }
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            input_.handle_event(e);
            if (e.type == SDL_EVENT_QUIT) return false;
            if (ap_edit_ >= 0 && ap_text_event(e)) continue;
            if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) focused_ = false;
            if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) focused_ = true;
            if (e.type == SDL_EVENT_DROP_FILE && screen_ != Screen::Generating) drop_file(e.drop.data);
            if (screen_ == Screen::Bind) {   // rebinding: the next press is the new input
                bind_event(e);
                continue;
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && screen_ != Screen::None) {
                // The title screens always answer to these keys too, whatever the bindings, so a
                // bad mapping can't lock the player out of Options > Controls.
                switch (e.key.scancode) {
                case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: raw_select_ = true; break;
                case SDL_SCANCODE_UP: raw_up_ = true; break;
                case SDL_SCANCODE_DOWN: raw_down_ = true; break;
                case SDL_SCANCODE_LEFT: raw_left_ = true; break;
                case SDL_SCANCODE_RIGHT: raw_right_ = true; break;
                default: break;
                }
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) {
                if (e.key.scancode == SDL_SCANCODE_ESCAPE) {
                    if (screen_ == Screen::Title) return false;
                    if (screen_ == Screen::Working || screen_ == Screen::Generating) continue;   // a helper is running: wait for it
                    if (screen_ != Screen::None) {
                        esc_back_ = true;   // handled as B on the title screens
                        raw_back_ = true;
                    } else {
                        toggle_menu();   // in a game: Esc opens and closes the hub menu (#39)
                    }
                }
                if (e.key.scancode == SDL_SCANCODE_F1 && screen_ == Screen::None) toggle_menu();
                if (e.key.scancode == SDL_SCANCODE_F2) debug_overlay_ = !debug_overlay_;
            }
        }
        update_buttons();
        // The controller is also read while the hub is hidden behind AM2R (background events are
        // on, as a fallback in case Windows refuses the hub focus at the travel prompt), so the
        // hub ignores it unless it is showing something.
        const bool hub_hidden = external_running() && !window_shown_;
        if (hub_hidden) now_.fill(false), prev_.fill(false);
        if (esc_back_) {   // Esc on a title screen = B
            now_[RETRO_DEVICE_ID_JOYPAD_B] = true;
            prev_[RETRO_DEVICE_ID_JOYPAD_B] = false;
            esc_back_ = false;
        }
        menu_chord();
        update_title_music();
        poll_tool();
        if (screen_ != Screen::None) {
            sample_play_clock(false);
            if (!screen_input()) return false;
            raw_select_ = raw_up_ = raw_down_ = raw_left_ = raw_right_ = raw_back_ = false;
            if (menu_open_ && external_running()) poll_external();
            update_title_music();
            update_visibility();
            draw();
            return true;
        }
        if (menu_open_) {
            if (!menu_input()) return false;
            if (audio_) SDL_PauseAudioStreamDevice(audio_);
        } else if (prompt_open_) {
            prompt_input();
            if (audio_) SDL_PauseAudioStreamDevice(audio_);
        }
        // AM2R keeps running behind the prompt and the menu: keep watching it (it may save again,
        // or be closed). It used to be polled only with neither open, so a prompt left open stopped
        // the hub noticing anything more AM2R did.
        const bool playing = current_ && !menu_open_ && !prompt_open_ &&
                             (external_running() ? !window_shown_ && process_.has_focus() : focused_);
        sample_play_clock(playing);
        if (external_running()) {
            poll_external();
        } else if (current_ && !menu_open_ && !prompt_open_ && focused_) {
            if (audio_) SDL_ResumeAudioStreamDevice(audio_);
            run_due_frames();
        } else if (current_ && !focused_) {
            // The window is in the background: the emulated game pauses (the hub keeps running).
            // Restart the frame clock so it doesn't fast-forward on return.
            if (audio_) SDL_PauseAudioStreamDevice(audio_);
            last_ = SDL_GetTicksNS();
            owed_ = 0;
        }

        update_visibility();
        draw();
        if (!window_shown_) SDL_Delay(16);   // hidden: no vsync to pace the loop
        return true;
    }

    void open_menu() { screen_ = Screen::None; menu_open_ = true; menu_cursor_ = 0; hint_level_ = 0; }

    // L+R+Down+B (the bottom button) held for two seconds opens the hub menu in an emulated game
    // (DECISIONS.md #52): the controller's Esc. The buttons are the player's RetroPad bindings. It
    // fires once per hold; the game sees the buttons meanwhile, as with any input. In AM2R the hub
    // doesn't read the controller (its menu opens through Travel at a save).
    void menu_chord() {
        const bool held = now_[RETRO_DEVICE_ID_JOYPAD_L] && now_[RETRO_DEVICE_ID_JOYPAD_R] &&
                          now_[RETRO_DEVICE_ID_JOYPAD_DOWN] && now_[RETRO_DEVICE_ID_JOYPAD_B];
        if (!held || screen_ != Screen::None || !current_ || external_running() || menu_open_ || prompt_open_ ||
            !focused_) {
            if (!held) chord_fired_ = false;
            chord_since_ = 0;
            return;
        }
        const uint64_t now = SDL_GetTicksNS();
        if (chord_since_ == 0) chord_since_ = now;
        if (!chord_fired_ && now - chord_since_ >= 2'000'000'000ull) {
            chord_fired_ = true;
            toggle_menu();
        }
    }

    // --- volume (the emulated games; AM2R plays its own sound) ------------------------------------
    // Options starts with one volume row for each of the three emulated games.
    enum OptionsRow { ControlsRow = 3, WindowSizeRow, InstallAm2rRow, RefreshMapsRow };

    void open_options() {
        screen_ = Screen::Options;
        screen_cursor_ = ControlsRow;
    }

    // The i-th emulated game (Zero Mission, Super Metroid, Fusion).
    static GameSlot *volume_slot(int i) {
        for (auto &g : g_slots)
            if (!g.external && i-- == 0) return &g;
        return nullptr;
    }

    // Options > Window size (#46): "960 x 720 (3x)"; left/right steps through the multiples of
    // AM2R's screen that fit this display. The hub changes at once, AM2R the next time it starts.
    int window_scale() const {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(SDL_GetRenderWindow(renderer_), &pw, &ph);
        return std::max(1, ph / kWindowBaseH);
    }

    std::string window_size_note() const {
        const int n = window_scale();
        return "< " + std::to_string(window_base_w(opt_.widescreen) * n) + " x " + std::to_string(kWindowBaseH * n) +
               " (" + std::to_string(n) + "x) >\n(requires AM2R restart)";
    }

    void change_window_scale(int dir) {
        SDL_Window *w = SDL_GetRenderWindow(renderer_);
        const SDL_DisplayID display = SDL_GetDisplayForWindow(w);
        const int n = std::clamp(window_scale() + dir, 1, max_window_scale(display, opt_.widescreen));
        if (n == window_scale()) return;
        int cx = 0, cy = 0, ow = 0, oh = 0;   // keep the window's centre where it was
        SDL_GetWindowPosition(w, &cx, &cy);
        SDL_GetWindowSize(w, &ow, &oh);
        cx += ow / 2;
        cy += oh / 2;
        set_window_pixels(w, window_base_w(opt_.widescreen) * n, kWindowBaseH * n);
        SDL_GetWindowSize(w, &hub_w_, &hub_h_);
        SDL_Rect usable{};
        int x = cx - hub_w_ / 2, y = cy - hub_h_ / 2;
        if (SDL_GetDisplayUsableBounds(display, &usable)) {   // whole window on that display
            x = std::clamp(x, usable.x, std::max(usable.x, usable.x + usable.w - hub_w_));
            y = std::clamp(y, usable.y + 32, std::max(usable.y + 32, usable.y + usable.h - hub_h_));
        }
        SDL_SetWindowPosition(w, x, y);
        g_window_scale = n;
        save_config(data_root() / "games.cfg");
        terminal::detail("window size: %dx%d (%dx)\n", hub_w_, hub_h_, n);
        if (process_.running()) status_ = "AM2R takes the new size the next time it starts";
    }

    // One 0.05 step; the running game hears it at once, and games.cfg keeps it.
    void change_volume(GameSlot &g, int dir) {
        const int n = std::clamp(int(std::lround(g.volume * kVolumeSteps)) + dir, 0, kVolumeSteps);
        const float v = float(n) / kVolumeSteps;
        if (v == g.volume) return;
        g.volume = v;
        if (&g == current_ && audio_) SDL_SetAudioStreamGain(audio_, v);
        save_config(save_dir_.parent_path() / "games.cfg");
    }

    // --- next-item hint (DECISIONS.md #36, #56) -------------------------------------------------
    // A multi-world pool slot being played has a hint: soft (game and area) on the first press,
    // the item and its exact location on the second.
    bool hint_available() const {
        SeedRecord rec;
        return opt_.sphere_hints && play_slot_ > 0 && record_for(play_slot_, rec) && pooled(rec.mode);
    }

    // Fill the hint lines for the hub menu from the playing slot's seed and ledger.
    void show_hint() {
        if (!delivery_open(play_slot_)) {
            hint_lines_ = {"No hint: this slot's seed file can't be read."};
            hint_level_ = 2;
            return;
        }
        if (hints_slot_ != play_slot_) {
            std::string err;
            if (!hints_.load(dirs_.logic, mw_seed_, err)) {
                hint_lines_ = {"No hint: " + err};
                hint_level_ = 2;
                return;
            }
            hints_slot_ = play_slot_;
        }
        const hint::Hint h = hints_.next(mw_seed_, ledger_);
        if (h.key() != hint_key_) hint_level_ = 0;   // the hinted item was found since
        hint_key_ = h.key();
        hint_level_ = std::min(hint_level_ + 1, 2);
        if (h.state != hint::Hint::Next) hint_level_ = 2;
        hint_lines_ = {h.soft()};
        if (h.state == hint::Hint::Waiting) hint_lines_.push_back("Wait for it, or ask the room with !hint.");
        if (!ap_status_line().empty()) hint_lines_.insert(hint_lines_.begin(), ap_status_line());
        if (hint_level_ == 2 && h.state == hint::Hint::Next) {
            hint_lines_.push_back("Item:  " + labeled_item_name(h.owner, h.item));
            hint_lines_.push_back("Where: " + h.where());
        }
        std::fputs(hint::terminal_box({"hint (sphere " + std::to_string(h.sphere) + ", tier " +
                                      std::to_string(h.tier) + "): " + h.full()}).c_str(), stderr);
    }

    // QuadM's own title screen: placeholder art and "Press Start" (DECISIONS.md #9: no design yet).
    void open_title() {
        screen_ = Screen::Title;
        screen_cursor_ = 0;
        status_.clear();
    }

    // The title screen, making the stand-in sprites first when the bank lacks a game the player has
    // (a first run, new ROMs, or a fresh AM2R install): the one step after AM2R's install (#44).
    void start() {
        open_title();
        if (!update_sprites()) title_rom_note();
    }

private:
    // --- title screen, main menu, Load Game ------------------------------------------------------
    enum class Screen { None, Title, Main, NewPlay, ApConnect, ApWorking, ApSeed, ApJoin, NewMode, NewRegionHints, NewGames, NewRelease, NewMorph, NewFreed, NewSlot, ConfirmErase, ConfirmRestart, LoadSlot, LoadGame, Options, Controls, Bind, NewLogic,
                        ControllerTest, Generating, Working, InstallAm2r, RefreshMaps, Credits, MissionComplete };

    static const char *short_name(GameId id) {
        switch (id) {
        case GameId::M1: return "Zero Mission";
        case GameId::M2: return "AM2R";
        case GameId::M3: return "Super Metroid";
        case GameId::M4: return "Fusion";
        default: return "?";
        }
    }

    // The shortest names, for lists of games in a row (save slots): the user, 2026-11-20.
    static const char *tiny_name(GameId id) {
        switch (id) {
        case GameId::M1: return "MZM";
        case GameId::M2: return "AM2R";
        case GameId::M3: return "SM";
        case GameId::M4: return "Fusion";
        default: return "?";
        }
    }

    // A game can reach its ending without ever writing an in-game save.
    std::string slot_progress(int n) const {
        std::string out;
        for (const auto &g : g_slots)
            if (slot_state(g, n) == SlotState::Saved) out += (out.empty() ? "" : ", ") + std::string(tiny_name(g.id));
        if (out.empty() && fs::is_regular_file(slot_dir(n) / "checks.json")) return "recorded progress";
        return out;
    }

    // --- helper programs, run behind a "please wait" screen (DECISIONS.md #44) ---------------------
    // quadm-sprites and quadm-install-am2r run as child processes without a console window; their
    // output is shown a line at a time and copied to the hub's log. done(exit code) runs after.
    bool run_tool(const char *stem, std::vector<std::string> args, const std::string &title,
                  std::function<void(int)> done) {
        const fs::path exe = tool_path(stem);
        if (exe.empty()) {
            status_ = std::string(stem) + " is missing beside QuadM";
            return false;
        }
        args.insert(args.begin(), exe.string());
        std::vector<const char *> argv;
        for (const auto &a : args) argv.push_back(a.c_str());
        argv.push_back(nullptr);
        const SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetPointerProperty(props, SDL_PROP_PROCESS_CREATE_ARGS_POINTER, argv.data());
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDIN_NUMBER, SDL_PROCESS_STDIO_NULL);
        SDL_SetNumberProperty(props, SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER, SDL_PROCESS_STDIO_APP);
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN, true);
        SDL_SetBooleanProperty(props, SDL_PROP_PROCESS_CREATE_BACKGROUND_BOOLEAN, true);   // no console window
        tool_ = SDL_CreateProcessWithProperties(props);
        SDL_DestroyProperties(props);
        if (!tool_) {
            status_ = std::string("can't start ") + stem + ": " + SDL_GetError();
            return false;
        }
        std::fprintf(stderr, "running %s\n", exe.string().c_str());
        tool_title_ = title;
        tool_line_.clear();
        tool_partial_.clear();
        tool_done_ = std::move(done);
        tool_from_ = screen_;
        tool_cursor_ = screen_cursor_;
        screen_ = Screen::Working;
        status_.clear();
        return true;
    }

    // The helper's output so far, a line at a time: the last whole line is shown.
    void read_tool_output() {
        SDL_IOStream *out = SDL_GetProcessOutput(tool_);
        if (!out) return;
        char buf[4096];
        size_t n;
        while ((n = SDL_ReadIO(out, buf, sizeof buf)) > 0) {
            for (size_t i = 0; i < n; ++i) {
                if (buf[i] == '\r') continue;
                if (buf[i] != '\n') {
                    tool_partial_ += buf[i];
                    continue;
                }
                std::fprintf(stderr, "  %s\n", tool_partial_.c_str());
                if (!tool_partial_.empty()) tool_line_ = tool_partial_;
                tool_partial_.clear();
            }
        }
    }

    // Each frame while a helper runs: when it has exited, back to the screen it was started
    // from, with its last line as the status.
    void poll_tool() {
        if (!tool_) return;
        read_tool_output();
        int code = 0;
        if (!SDL_WaitProcess(tool_, false, &code)) return;
        read_tool_output();
        if (!tool_partial_.empty()) tool_line_ = tool_partial_;
        SDL_DestroyProcess(tool_);
        tool_ = nullptr;
        screen_ = tool_from_;
        screen_cursor_ = tool_cursor_;
        ignore_until_released_ = true;   // a press made while waiting doesn't carry over
        auto done = std::move(tool_done_);
        tool_done_ = nullptr;
        if (done) done(code);
    }

    fs::path data_root() const { return save_dir_.parent_path(); }

    // Whether the stand-in sprite bank (userdata/sprites/bank.json, quadm-sprites) lacks a game the
    // player has: a cartridge game with another ROM than it was made from, or AM2R's Multisquared
    // install without its stand-ins.
    bool sprites_stale() const {
        Json bank;
        std::string err;
        const bool have = read_json_file((data_root() / "sprites" / "bank.json").string(), bank, err);
        for (const auto &g : g_slots) {
            if (g.external || g.rom.empty()) continue;
            std::string sha1;
            if (!identify_rom(g.rom, &sha1)) continue;   // not a good ROM: quadm-sprites skips it too
            if (!have || bank[g.tag]["rom_sha1"].is_null() || bank[g.tag]["rom_sha1"].as_string() != sha1) return true;
        }
        std::error_code ec;
        return fs::is_regular_file(am2r_exe(true), ec) && (!have || !bank.contains("m2"));
    }

    // quadm-sprites' arguments: this hub's data, logic, deps and patch folders.
    std::vector<std::string> sprites_args() const {
        std::vector<std::string> a = {"--data", fs::absolute(data_root()).string()};
        if (!dirs_.logic.empty()) a.insert(a.end(), {"--logic", dirs_.logic});
        if (!dirs_.deps.empty()) a.insert(a.end(), {"--deps", dirs_.deps});
        if (!dirs_.patch.empty()) a.insert(a.end(), {"--patch-data", dirs_.patch});
        return a;
    }

    // Runs quadm-sprites when the bank is stale; false if it doesn't need to (or can't) run.
    bool update_sprites() {
        if (tool_ || !sprites_stale() || tool_path("quadm-sprites").empty()) return false;
        return run_tool("quadm-sprites", sprites_args(), "Making the stand-in sprites from your games", [this](int code) {
            if (code != 0) status_ = "Some stand-in sprites were skipped: " + tool_line_;
            else title_rom_note();
        });
    }

    // On the title screen: which games still have no ROM, and how to give them one.
    void title_rom_note() {
        std::string none;
        for (const auto &g : g_slots)
            if (!g.external && g.rom.empty()) none += (none.empty() ? "" : ", ") + std::string(short_name(g.id));
        if (!none.empty())
            status_ = "No ROM for " + none + ": drop it on this window, or put it in QuadM's folder";
    }

    // A file dropped on the window: a ROM QuadM knows takes its game's place (games.cfg), then the
    // stand-in sprites are brought up to date.
    void drop_file(const char *path) {
        if (!path || tool_ || menu_open_ || screen_ == Screen::None || screen_ == Screen::Bind || screen_ == Screen::ControllerTest)
            return;
        GameSlot *g = identify_rom(path);
        if (!g) {
            status_ = fs::path(path).filename().string() + " is not a ROM QuadM uses (checked by its SHA-1)";
            return;
        }
        g->rom = fs::absolute(path).string();
        save_config(data_root() / "games.cfg");
        std::fprintf(stderr, "%s: %s\n", game_name(g->id), g->rom.c_str());
        status_ = std::string(short_name(g->id)) + " ROM set";
        if (!update_sprites()) title_rom_note();
    }

    // Options > Install AM2R: quadm-install-am2r with the AM2R 1.1 zip in QuadM's folder; it then
    // updates the stand-in sprites itself.
    // Which AM2Rs are installed, short for the Options row's value column (#47).
    std::string am2r_install_note() const {
        std::error_code ec;
        const bool v = fs::is_regular_file(am2r_exe(false), ec), mw = fs::is_regular_file(am2r_exe(true), ec);
        if (v && mw) return "both installed";
        if (v || mw) return mw ? "randomized only" : "vanilla only";
        return tool_path("quadm-install-am2r").empty() ? "scripts/install-am2r" : "not installed";
    }

    // Options > Install AM2R > which (#45): 0 both, 1 randomized only, 2 vanilla only. An install
    // already up to date is left as it is; the one not chosen is kept if it is there.
    void install_am2r(int which) {
        std::vector<std::string> args = {"--data", fs::absolute(data_root()).string(), "--no-pause"};
        if (which == 1) args.insert(args.end(), {"--only", "multiworld"});
        if (which == 2) args.insert(args.end(), {"--only", "vanilla"});
        screen_ = Screen::Options, screen_cursor_ = InstallAm2rRow;   // where the player lands afterwards
        run_tool("quadm-install-am2r", args, "Installing AM2R", [this](int code) {
            if (GameSlot *m2 = slot_for("m2"); m2 && !opt_.roms.count("m2"))
                m2->rom = installed_am2r(data_root(), opt_.am2r_multiworld);
            status_ = code == 0 ? "AM2R installed" : "AM2R install failed: " + tool_line_;
        });
    }

    // The row the which-AM2R screen starts on: what is installed now (both when neither is).
    int installed_am2r_choice() const {
        std::error_code ec;
        const bool v = fs::is_regular_file(am2r_exe(false), ec), mw = fs::is_regular_file(am2r_exe(true), ec);
        return v == mw ? 0 : mw ? 1 : 2;
    }

    // --- New Game: which games (DECISIONS.md #40) ------------------------------------------------
    // Whether game g can be played in mode m here: a cartridge game needs its ROM; AM2R needs
    // the user's AM2R, and Multisquared too when it is randomized (every mode but Vanilla).
    // AM2R: the variant the mode runs, which the player may not have installed (#45).
    bool game_available(const GameSlot &g, Mode m) const {
        if (!g.external) return !g.rom.empty();
        std::error_code ec;
        return fs::is_regular_file(am2r_exe(m != Mode::Vanilla || opt_.am2r_multiworld), ec);
    }

    // Why game g can't be picked in mode m ("" if it can).
    std::string unavailable_note(const GameSlot &g, Mode m) const {
        if (game_available(g, m)) return "";
        if (!g.external) return "no ROM set";
        if (g.rom.empty()) return "install in Options";
        return m != Mode::Vanilla || opt_.am2r_multiworld ? "no Multisquared (Options)" : "no Community Updates";
    }

    int new_games_count() const { return int(new_games_[0]) + new_games_[1] + new_games_[2] + new_games_[3]; }
    // Multi-world needs two games to share a pool; the other modes one.
    int new_games_needed() const { return pooled(new_mode_) ? 2 : 1; }
    void open_new_games() {
        screen_ = Screen::NewGames;
        screen_cursor_ = 4;   // Continue, or the first available game
        if (new_games_count() < new_games_needed())
            for (size_t i = 0; i < g_slots.size(); ++i)
                if (game_available(g_slots[i], new_mode_)) { screen_cursor_ = int(i); break; }
    }
    // The modes with one pool across the games: multi-world and shared majors (#41).
    static bool pooled(Mode m) { return m == Mode::MultiWorldPool || m == Mode::SharedMajors; }
    // Shared majors asks where Morph Ball goes only when Zero Mission is played (#33, #41).
    // Zero Mission's Morph Ball: its own spot or any game's sphere 1, asked in the pooled modes that
    // mix the games' items when Zero Mission is played (DECISIONS.md #33, #41, #55)
    bool asks_morph() const {
        return (new_mode_ == Mode::SharedMajors || new_mode_ == Mode::MultiWorldPool) && new_games_[0];
    }
    // --- New Game: logic presets (DECISIONS.md #48-#50) ----------------------------------------
    // One screen per chosen game that has presets, in game order, after "choose the games"; a game
    // left out skips its screen. Zero Mission: Easy / Medium / Hard and the bosses goal; AM2R:
    // Medium / Hard (#57); Super Metroid: backend and presets; Fusion: Easy / Medium / Hard. Vanilla
    // randomizes nothing, so it has none.
    std::vector<size_t> logic_games() const {
        std::vector<size_t> v;
        if (new_mode_ == Mode::Vanilla) return v;
        for (size_t i = 0; i < g_slots.size(); ++i)
            if (new_games_[i] && !randomize::logic_presets(g_slots[i].tag).empty()) v.push_back(i);
        return v;
    }
    const std::vector<std::string> &logic_presets_here() const { return randomize::logic_presets(g_slots[logic_game_].tag); }
    // The row of the preset chosen (or the default) on this game's logic screen.
    int preset_row() const {
        const auto &p = logic_presets_here();
        std::string want = new_logic_[logic_game_].preset;
        if (want.empty()) want = randomize::default_preset(g_slots[logic_game_].tag);
        for (size_t i = 0; i < p.size(); ++i)
            if (p[i] == want) return int(i);
        return 0;
    }
    // The logic screen for one game.
    void open_logic(size_t game, bool from_next = false) {
        logic_game_ = game;
        screen_ = Screen::NewLogic;
        if (g_slots[game].id == GameId::M3) {
            sm_setup_.open(from_next);
            screen_cursor_ = from_next ? sm_setup_.rows() : 0;
        } else screen_cursor_ = from_next ? (logic_game_ == 0 ? 2 : 1) : 0;
    }
    // The screen after the logic screens (or "choose the games" without them).
    void after_logic() {
        if (pooled(new_mode_)) open_setting(Screen::NewRelease, new_release_ ? 0 : 1);
        else open_new_slots(1);
    }
    // From "choose the games": the first logic screen, or what follows them.
    void first_logic() {
        const auto g = logic_games();
        if (g.empty()) after_logic();
        else open_logic(g.front());
    }
    // A preset picked: the next game's logic screen, or what follows them.
    void next_logic() {
        for (size_t g : logic_games())
            if (g > logic_game_) return open_logic(g);
        after_logic();
    }
    // B on a logic screen: the previous one, or "choose the games".
    void previous_logic() {
        size_t prev = SIZE_MAX;
        for (size_t g : logic_games())
            if (g < logic_game_) prev = g;
        if (prev != SIZE_MAX) open_logic(prev, true);
        else screen_ = Screen::NewGames, screen_cursor_ = 4;
    }
    // The screen before the mode's own questions: the last logic screen, else the games.
    void back_to_logic() {
        const auto g = logic_games();
        if (!g.empty()) open_logic(g.back(), true);
        else screen_ = Screen::NewGames, screen_cursor_ = 4;
    }

    // The New Game screen before the slot screen, and the cursor on it.
    void back_from_slot() {
        if (new_ap_) {
            screen_ = Screen::ApSeed;
            screen_cursor_ = 0;
            return;
        }
        if (new_mode_ == Mode::SharedMajors) open_setting(Screen::NewFreed, new_freed_ammo_ ? 1 : 0);
        else if (new_mode_ == Mode::MultiWorldPool && asks_morph())
            open_setting(Screen::NewMorph, new_morph_anywhere_ ? 1 : 0);
        else if (new_mode_ == Mode::MultiWorldPool) open_setting(Screen::NewRelease, new_release_ ? 0 : 1);
        else back_to_logic();
    }

    // Whether the playing slot plays game g: the in-game menu hides the others. Development
    // paths (no slot) offer every game.
    bool slot_plays(const GameSlot &g) const {
        SeedRecord r;
        return play_slot_ <= 0 || !record_for(play_slot_, r) || r.is_played(g.tag);
    }

    // --- seed records (DECISIONS.md #16) ---------------------------------------------------------
    fs::path seed_path(int n) const { return save_dir_.parent_path() / "slots" / ("slot" + std::to_string(n) + ".cfg"); }

    // The travel mode in force: the playing slot's, or Realistic on development paths.
    Travel travel_now() const { return play_slot_ ? seed_.travel : Travel::Realistic; }

    struct SeedCreation {
        SeedRecord record;
        std::string error;
    };

    void begin_new_slot() {
        if (ledger_slot_ == load_slot_) ledger_slot_ = 0;
        status_.clear();
        try {
            seed_job_ = std::async(std::launch::async, &Hub::prepare_new_slot, this, load_slot_);
        } catch (const std::system_error &e) {
            status_ = std::string("Cannot start seed generation: ") + e.what();
            return;
        }
        seed_started_ = SDL_GetTicks();
        screen_ = Screen::Generating;
    }

    void poll_seed_creation() {
        if (seed_job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
        SeedCreation result = seed_job_.get();
        ignore_until_released_ = true;
        if (!result.error.empty()) {
            status_ = std::move(result.error);
            open_new_slots(load_slot_);
            return;
        }
        seed_ = std::move(result.record);
        record_slot_ = load_slot_;
        if (!new_ap_) {
            open_game_picker(true);
            return;
        }
        stop_ap_session();
        start_ap_session(load_slot_);
        ap_join_starting_ = true;
        screen_ = Screen::ApJoin;
        screen_cursor_ = 1;
    }

    // --- playing over Archipelago (DECISIONS.md #62) --------------------------------------------
    // Slot n's room, joined with its server and slot name and the password typed this run.
    void start_ap_session(int n) {
        SeedRecord r;
        if (!record_for(n, r) || !r.is_archipelago()) return;
        ap_session_ = std::make_unique<ap::Session>(
            ap::Session::Options{r.ap_server, r.ap_slot, ap_password_, r.ap_seed_name});
        ap_session_slot_ = n;
        ap_checks_sent_ = 0;   // a new session: it is given every check again
        ap_goal_sent_ = false;
        std::fprintf(stderr, "archipelago: slot %d joins %s as %s\n", n, r.ap_server.c_str(), r.ap_slot.c_str());
    }
    void stop_ap_session() {
        ap_session_.reset();
        ap_session_slot_ = 0;
    }
    // A line for the hub menu and the join screen: how the room's connection stands.
    std::string ap_status_line() const {
        if (!ap_session_) return "";
        const auto st = ap_session_->status();
        switch (st.state) {
        case ap::Session::Status::Connected: return "Archipelago: connected";
        case ap::Session::Status::Connecting: return "Archipelago: connecting...";
        case ap::Session::Status::Waiting: return "Archipelago: offline (" + st.text + "); trying again";
        case ap::Session::Status::Failed: return "Archipelago: " + st.text;
        }
        return "";
    }
    // Every frame: the ledger's new checks to the server, the server's items into the ledger,
    // and the goal once every game is finished.
    void ap_pump() {
        // only while the slot is played (the session holds what arrives meanwhile): its ledger is
        // the loaded one then, and nothing else wants another slot's
        if (!ap_session_ || play_slot_ != ap_session_slot_ || !delivery_open(ap_session_slot_) ||
            !ledger_.archipelago())
            return;
        const auto &checks = ledger_.checks();
        if (ap_checks_sent_ < checks.size()) {
            std::vector<std::string> names;
            for (size_t i = ap_checks_sent_; i < checks.size(); ++i)
                names.push_back(std::string(delivery::game_title(checks[i].first)) + " - " + checks[i].second);
            ap_session_->check(names);
            ap_checks_sent_ = checks.size();
        }
        bool grew = false;
        for (const ap::NetItem &it : ap_session_->take_items()) {
            if (it.index < ledger_.server_items()) continue;   // had it (a reconnect sends all again)
            if (it.index > ledger_.server_items()) {           // one went missing: the whole list again
                ap_session_->sync();
                break;
            }
            std::string tag, loc;
            if (it.own)
                for (const auto &g : g_slots) {
                    const std::string prefix = std::string(delivery::game_title(g.tag)) + " - ";
                    if (it.location.rfind(prefix, 0) == 0) tag = g.tag, loc = it.location.substr(prefix.size());
                }
            ledger_.receive(it.item, it.player, tag, loc);
            grew = true;
            if (!it.own) std::fprintf(stderr, "archipelago: %s from %s\n", it.item.c_str(), it.player.c_str());
        }
        if (grew) {
            std::string err;
            if (!ledger_.save((slot_dir(ledger_slot_) / "checks.json").string(), err))
                std::fprintf(stderr, "delivery: %s\n", err.c_str());
        }
        if (!ap_goal_sent_ && ledger_.all_finished(ledger_games_)) {
            ap_session_->goal();
            ap_goal_sent_ = true;
        }
    }

    // --- New Game > Archipelago (DECISIONS.md #61) -----------------------------------------------
    static std::string trim_copy(const std::string &t) {
        size_t a = 0, b = t.size();
        while (a < b && std::isspace(static_cast<unsigned char>(t[a]))) ++a;
        while (b > a && std::isspace(static_cast<unsigned char>(t[b - 1]))) --b;
        return t.substr(a, b - a);
    }
    std::string &ap_field(int i) { return i == 0 ? ap_server_ : i == 1 ? ap_slot_ : ap_password_; }
    // A field as shown: the password as stars, a cursor while typing
    std::string ap_field_text(int i) const {
        const std::string &v = i == 0 ? ap_server_ : i == 1 ? ap_slot_ : ap_password_;
        std::string shown = i == 2 ? std::string(v.size(), '*') : v;
        if (ap_edit_ == i) shown += "_";
        else if (shown.empty()) shown = i == 0 ? "(host:port)" : i == 2 ? "(none)" : "(your name in the room)";
        return shown;
    }
    fs::path ap_fields_path() const { return data_root() / "archipelago.cfg"; }
    // The server and slot name last connected with (never the password)
    void load_ap_fields() {
        if (!ap_server_.empty() || !ap_slot_.empty()) return;
        std::ifstream f(ap_fields_path());
        for (std::string line; std::getline(f, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("server=", 0) == 0) ap_server_ = line.substr(7);
            else if (line.rfind("slot=", 0) == 0) ap_slot_ = line.substr(5);
        }
    }
    void save_ap_fields() const {
        std::ofstream(ap_fields_path(), std::ios::trunc) << "# QuadM: the Archipelago room New Game last joined\n"
                                                          << "server=" << trim_copy(ap_server_) << "\nslot="
                                                          << trim_copy(ap_slot_) << "\n";
    }
    void begin_ap_edit(int field) {
        ap_edit_ = field;
        status_.clear();
        SDL_StartTextInput(SDL_GetRenderWindow(renderer_));
    }
    void end_ap_edit() {
        ap_edit_ = -1;
        SDL_StopTextInput(SDL_GetRenderWindow(renderer_));
        ignore_until_released_ = true;   // the key that ended it isn't also a press on the list
    }
    // Typing into a field; true when the event was the field's. Enter or Esc ends it, Tab goes
    // to the next field, Ctrl+V pastes.
    bool ap_text_event(const SDL_Event &e) {
        std::string &f = ap_field(ap_edit_);
        constexpr size_t kMax = 200;
        if (e.type == SDL_EVENT_TEXT_INPUT) {
            for (const char *p = e.text.text; *p && f.size() < kMax; ++p)
                if (static_cast<unsigned char>(*p) >= 0x20) f += *p;
            return true;
        }
        // key releases are the field's too: none of them should reach the menus while typing
        if (e.type != SDL_EVENT_KEY_DOWN) return e.type == SDL_EVENT_KEY_UP;
        const SDL_Scancode k = e.key.scancode;
        if (e.key.repeat && k != SDL_SCANCODE_BACKSPACE) return true;   // a held Enter that opened the field
        switch (k) {
        case SDL_SCANCODE_BACKSPACE:   // a whole UTF-8 character
            while (!f.empty() && (static_cast<unsigned char>(f.back()) & 0xC0) == 0x80) f.pop_back();
            if (!f.empty()) f.pop_back();
            break;
        case SDL_SCANCODE_RETURN: case SDL_SCANCODE_KP_ENTER: case SDL_SCANCODE_ESCAPE:
            end_ap_edit();
            break;
        case SDL_SCANCODE_TAB: {
            if (screen_ == Screen::ApJoin) {   // its one field
                end_ap_edit();
                break;
            }
            const int next = (ap_edit_ + 1) % 3;
            end_ap_edit();
            screen_cursor_ = next;
            begin_ap_edit(next);
            ignore_until_released_ = false;
            break;
        }
        case SDL_SCANCODE_V:
            if (e.key.mod & SDL_KMOD_CTRL) {
                if (char *clip = SDL_GetClipboardText()) {
                    for (const char *p = clip; *p && f.size() < kMax; ++p)
                        if (static_cast<unsigned char>(*p) >= 0x20) f += *p;   // one line: no newlines
                    SDL_free(clip);
                }
            }
            break;
        default:
            break;
        }
        return true;
    }

    // The connection runs on its own thread (it can take seconds); the screen polls for its answer.
    struct ApFetch {
        std::atomic<bool> done{false};
        bool ok = false;
        ap::Fetched got;
        std::string error;
    };
    void start_ap_fetch() {
        status_.clear();
        save_ap_fields();
        auto job = std::make_shared<ApFetch>();
        ap_fetch_ = job;
        const std::string server = trim_copy(ap_server_), slot = trim_copy(ap_slot_), password = ap_password_;
        std::thread([job, server, slot, password] {
            job->ok = ap::fetch_seed(server, slot, password, job->got, job->error);
            job->done = true;
        }).detach();
        screen_ = Screen::ApWorking;
    }
    void poll_ap_fetch() {
        if (!ap_fetch_ || !ap_fetch_->done) return;
        auto job = std::move(ap_fetch_);
        std::string why;
        if (job->ok && !ap_seed_usable(job->got.seed, why)) job->ok = false, job->error = why;
        if (job->ok) {
            ap_got_ = std::move(job->got);
            screen_ = Screen::ApSeed;
            screen_cursor_ = 0;
        } else {
            status_ = job->error;
            screen_ = Screen::ApConnect;
            screen_cursor_ = 3;
        }
    }
    // A downloaded seed this hub can play: a mode it knows, its games' logic files at hand.
    bool ap_seed_usable(const Json &seed, std::string &why) const {
        const std::string mode = seed["mode"].as_string();
        if (mode != "multi_world_pool" && mode != "shared_majors") {
            why = "the room's QuadM seed has a mode this QuadM doesn't know (" + mode + ")";
            return false;
        }
        int games = 0;
        for (const auto &g : g_slots) {
            const Json &gj = seed["games"][g.tag];
            if (!gj["randomized"].is_bool() || !gj["randomized"].as_bool()) continue;
            ++games;
            std::error_code ec;
            if (!fs::is_regular_file(fs::path(dirs_.logic) / randomize::seed_logic_file(seed, g.tag), ec)) {
                why = std::string(game_name(g.id)) + "'s logic file " + randomize::seed_logic_file(seed, g.tag) +
                      " is missing: update QuadM";
                return false;
            }
        }
        if (games == 0) {
            why = "the room's QuadM seed has no games";
            return false;
        }
        return true;
    }
    // "Super Metroid (veteran)": a game and the preset its logic file is (m3-veteran.json).
    std::string ap_game_line(const GameSlot &g) const {
        std::string file = randomize::seed_logic_file(ap_got_.seed, g.tag);
        file = file.substr(0, file.size() - 5);   // .json
        const bool bosses = file.size() > 7 && file.compare(file.size() - 7, 7, "-bosses") == 0;
        if (bosses) file.resize(file.size() - 7);
        const size_t dash = file.find('-');
        const std::string preset = dash == std::string::npos ? randomize::base_preset(g.tag) : file.substr(dash + 1);
        return std::string(short_name(g.id)) + (preset.empty() ? "" : " (" + preset + (bosses ? ", bosses" : "") + ")");
    }

    // A slot from the room's seed: the record (mode, games, the room), the seed file and the ROMs.
    SeedRecord ap_seed_record() const {
        const Json &seed = ap_got_.seed;
        const Mode mode = seed["mode"].as_string() == "shared_majors" ? Mode::SharedMajors : Mode::MultiWorldPool;
        SeedRecord rec = SeedRecord::fresh(mode, Travel::Permissive, version_);
        rec.seed = std::strtoull(seed["seed"].as_string().c_str(), nullptr, 16);
        std::array<bool, 4> played{};
        for (size_t i = 0; i < g_slots.size(); ++i) {
            const Json &r = seed["games"][g_slots[i].tag]["randomized"];
            played[i] = r.is_bool() && r.as_bool();
        }
        rec.set_played(played);
        rec.ap_server = trim_copy(ap_server_);
        rec.ap_slot = trim_copy(ap_slot_);
        rec.ap_seed_name = ap_got_.seed_name;
        return rec;
    }

    // Runs on the worker. Setup choices and ROM paths stay fixed on the wait screen;
    // publish the record only after the seed, spoiler and cartridge ROMs are ready.
    SeedCreation prepare_new_slot(int n) const {
        SeedCreation result;
        auto &rec = result.record;
        auto &error = result.error;
        try {
            fs::create_directories(seed_path(n).parent_path());
            bool ready;
            if (new_ap_) {
                rec = ap_seed_record();
                ready = slot_ready_for(rec, error) && write_slot_files(n, rec, ap_got_.seed, error);
            } else {
                rec = SeedRecord::fresh(new_mode_, Travel::Permissive, version_);
                rec.set_played(new_games_);
                ready = !rec.any_randomized() || randomize_slot(n, rec, error);
            }
            if (ready) {
                error.clear();
                if (!write_seed(seed_path(n).string(), rec)) error = "cannot write " + seed_path(n).string();
            } else if (error.empty()) {
                error = "could not prepare the seed";
            }
        } catch (const std::exception &e) {
            error = e.what();
        }
        if (!error.empty()) {
            std::error_code ec;
            fs::remove_all(slot_dir(n), ec);
            fs::remove(seed_file_path(n), ec);
            fs::remove(spoiler_path(n), ec);
            fs::remove(seed_file_path(n).string() + ".tmp", ec);
            fs::remove(seed_path(n).string() + ".tmp", ec);
            std::fprintf(stderr, "slot %d: %s\n", n, error.c_str());
        } else if (new_ap_) {
            std::fprintf(stderr, "slot %d: %s seed from Archipelago room %s (%s), slot %s\n", n, mode_label(rec.mode),
                         rec.ap_seed_name.c_str(), ap_got_.url.c_str(), rec.ap_slot.c_str());
        } else {
            std::fprintf(stderr, "slot %d: new %s seed %llu\n", n, mode_label(rec.mode),
                         static_cast<unsigned long long>(rec.seed));
        }
        return result;
    }

    // --- randomized slots (DECISIONS.md #22, #23) ---------------------------------------------------
    // --- delivery (DECISIONS.md #30) and check recording (#59) ----------------------------------
    // All slots keep clears. Randomized slots also use the ledger for checks and delivery.
    bool open_slot_ledger(int n) {
        if (n <= 0) return false;
        if (ledger_slot_ == n) return true;
        SeedRecord rec;
        if (!record_for(n, rec)) return false;
        std::string err;
        Json doc;
        if (rec.mode != Mode::Vanilla && !read_json_file(seed_file_path(n).string(), doc, err)) {
            std::fprintf(stderr, "delivery: %s\n", err.c_str());
            return false;
        }
        sample_play_clock(false);
        save_play_clock();
        mw_seed_ = std::move(doc);
        ledger_games_ = rec.played;
        ledger_ = delivery::Ledger();
        if (!ledger_.load((slot_dir(n) / "checks.json").string())) {
            for (const auto &game : g_slots)
                if (rec.is_played(game.tag) && slot_state(game, n) == SlotState::Saved)
                    ledger_.mark_partial_time();
        }
        ledger_slot_ = n;
        saved_play_ms_ = ledger_.play_ms();
        next_clock_save_ = SDL_GetTicks() + 30000;
        ledger_pooled_ = pooled(rec.mode);
        region_hints_ = {};
        if (ledger_pooled_ && !rec.is_archipelago() && !region_hints_.load(dirs_.logic, mw_seed_, err))
            std::fprintf(stderr, "Region hints unavailable: %s\n", err.c_str());
        if (rec.is_archipelago()) ledger_.set_archipelago(true);   // items from the server too (#62)
        terminal::detail("delivery: slot %d, %zu checks so far\n", n, ledger_.checks().size());
        return true;
    }

    bool delivery_open(int n) { return open_slot_ledger(n) && mw_seed_.is_object(); }

    void save_play_clock() {
        if (!ledger_slot_ || saved_play_ms_ == ledger_.play_ms()) return;
        std::error_code ec;
        fs::create_directories(slot_dir(ledger_slot_), ec);
        std::string error;
        if (ledger_.save((slot_dir(ledger_slot_) / "checks.json").string(), error))
            saved_play_ms_ = ledger_.play_ms();
        else
            std::fprintf(stderr, "Could not save slot %d play time: %s\n", ledger_slot_, error.c_str());
    }

    void sample_play_clock(bool playing) {
        // The previous sample owns the elapsed interval. Opening the hub counts the last
        // stretch of gameplay, then clears the sample so the next game starts a fresh interval.
        const uint64_t now = SDL_GetTicks();
        if (play_sample_ && ledger_slot_ && ledger_slot_ == ctx_slot_)
            ledger_.add_play_ms(now - play_sample_);
        play_sample_ = playing && ledger_slot_ && ledger_slot_ == ctx_slot_ && !ledger_.all_finished(ledger_games_)
                       ? now : 0;
        if (now >= next_clock_save_ && ledger_.play_ms() != saved_play_ms_) {
            save_play_clock();
            next_clock_save_ = now + 30000;
        }
    }

    // Entering a core game in a randomized seed: its delivery client (delivery.cpp).
    void start_delivery(const std::string &tag) {
        mw_client_.reset();
        mw_tick_ = 0;
        if (!delivery_open(ctx_slot_) || !mw_seed_["games"][tag]["randomized"].as_bool()) return;
        std::string err;
        mw_client_ = delivery::make_client(tag, {dirs_.patch, dirs_.deps}, err, mw_seed_["games"][tag]["maprando"].is_object());
        if (!mw_client_) std::fprintf(stderr, "delivery: %s\n", err.c_str());
        mw_tag_ = tag;
    }

    static void print_terminal_hints(const std::vector<std::string> &lines) {
        if (lines.empty()) return;
        std::vector<std::string> hints;
        for (const auto &line : lines) hints.push_back("Hint: " + line);
        std::fputs(hint::terminal_box(hints).c_str(), stderr);
    }

    // New checks into the ledger (only item locations of the seed), saved when it grows.
    void record_checks(const std::string &tag, const std::vector<std::string> &names) {
        bool grew = false;
        const Json &placements = mw_seed_["games"][tag]["placements"];
        for (const auto &n : names) {
            const Json &p = placements[n];
            if (!p.is_object() || !ledger_.add(tag, n)) continue;
            grew = true;
            const auto &hints = region_hints_.at(tag, n);
            const std::string label = randomize::location_label(mw_seed_, tag, n);
            if (p["game"].as_string() == "ap")   // another player's (#62)
                std::fprintf(stderr, "delivery: %s found %s's %s at %s\n", delivery::game_title(tag),
                             p["player"].as_string().c_str(), p["item"].as_string().c_str(), label.c_str());
            else if (!hints.empty() || p["shared"].is_string() || p["game"].as_string() != tag) {
                std::fprintf(stderr, "delivery: %s found %s at %s\n", delivery::game_title(tag),
                             delivery::found_item_label(p).c_str(), label.c_str());
            }
            // Keep the box directly below the check that triggered it, even for a native pickup.
            print_terminal_hints(hints);
        }
        if (grew) {
            std::string err;
            if (!ledger_.save((slot_dir(ledger_slot_) / "checks.json").string(), err))
                std::fprintf(stderr, "delivery: %s\n", err.c_str());
        }
    }

    // Every 20 frames in a randomized seed (and on leaving): new checks into the ledger,
    // and in a pooled seed the items this game is owed.
    void delivery_tick() {
        std::vector<std::string> names;
        mw_client_->read_checks(core_, names);
        record_checks(mw_tag_, names);
        // single-world: the games give their own items, so checks are only recorded (#59); a
        // finished game that released has every location "checked": nothing more to grant it
        if (ledger_pooled_ && !(ledger_.finished(mw_tag_) && delivery::release_on_goal(mw_seed_)))
            mw_client_->grant(core_, delivery::owed(mw_seed_, ledger_, mw_tag_));
    }

    // A game's goal reached (DECISIONS.md #38): noted in the ledger and, with release on, its
    // remaining items go to the other games as if found.
    bool game_finished(const std::string &tag) {
        if (!ctx_slot_ || ctx_slot_ != ledger_slot_ || ledger_.finished(tag)) return false;
        const auto game = std::find(kGameTags.begin(), kGameTags.end(), tag);
        if (game == kGameTags.end() || !ledger_games_[game - kGameTags.begin()]) return false;
        sample_play_clock(false);
        if (mw_client_) delivery_tick();
        // Save the clear and its released checks together before switching screens. If the
        // write fails, the live ledger still lets the ending trigger retry on the next poll.
        auto updated = ledger_;
        const int n = ledger_pooled_ ? delivery::finish_game(mw_seed_, updated, tag) : (updated.finish(tag), 0);
        std::error_code ec;
        fs::create_directories(slot_dir(ledger_slot_), ec);
        std::string err;
        if (!updated.save((slot_dir(ledger_slot_) / "checks.json").string(), err)) {
            std::fprintf(stderr, "Could not save %s clear: %s\n", tag.c_str(), err.c_str());
            return false;
        }
        ledger_ = std::move(updated);
        saved_play_ms_ = ledger_.play_ms();
        std::fprintf(stderr, "delivery: %s finished; %d location%s released\n", delivery::game_title(tag), n,
                     n == 1 ? "" : "s");
        prompt_open_ = false;
        owed_ = 0;
        last_ = SDL_GetTicksNS();
        ignore_until_released_ = true;
        if (ledger_.all_finished(ledger_games_)) {
            unload();
            if (am2r_parked_) close_am2r();
            menu_open_ = false;
            screen_ = Screen::Main;
            open_credits(true);
        } else {
            if (external_running()) unload();
            open_menu();
            const auto items = menu_items();
            for (size_t i = 0; i < items.size(); ++i) {
                if (items[i].kind == MenuItem::Game && !items[i].slot->rom.empty() && !ledger_.finished(items[i].slot->tag)) {
                    menu_cursor_ = int(i);
                    break;
                }
            }
        }
        return true;
    }

    bool publish_am2r_dna() {
        std::string err;
        if (!am2r::write_dna_hints(am2r_data_dir_, region_hints_.remaining_am2r_dna(ledger_), err)) {
            std::fprintf(stderr, "AM2R DNA hints: %s\n", err.c_str());
            return false;
        }
        am2r_dna_check_count_ = ledger_.checks().size();
        return true;
    }

    // AM2R's share of the same, over the link: checks it reports, items from other games (pooled).
    void am2r_delivery_tick(const std::vector<int> *checked = nullptr) {
        if (checked) {
            std::vector<std::string> names;
            for (int loc : *checked) {
                auto it = m2_names_.find(loc);
                if (it != m2_names_.end()) names.push_back(it->second);
            }
            record_checks("m2", names);
        }
        if (ledger_pooled_)
            link_.set_extra_items(delivery::am2r_extra_items(delivery::owed(mw_seed_, ledger_, "m2"), m2_logic_));
    }

    // --- tracker (DECISIONS.md #59) -------------------------------------------------------------
    fs::path tracker_src() const { return fs::path(dirs_.logic).parent_path() / "tracker"; }
    // QuadM.zip, as PopTracker packs come; a folder in builds without miniz
    fs::path tracker_pack() const {
        return data_root() / "tracker" / (tracker::Items::can_zip() ? "QuadM.zip" : "QuadM");
    }

    // The items list and the UAT server. A server that can't start (its port taken) only means no
    // tracker: the hub runs as before.
    void start_tracker() {
        tracker_started_ = true;
        std::string err;
        tracker_ok_ = tracker_items_.load(tracker_src().string(), dirs_.logic, err);
        if (!tracker_ok_) {
            std::fprintf(stderr, "tracker: %s\n", err.c_str());
            return;
        }
        if (uat_.start("QuadM", version_, err))
            terminal::detail("tracker: UAT on ws://localhost:%d\n", uat_.port());
        else
            std::fprintf(stderr, "tracker: %s\n", err.c_str());
    }

    // What the pack is written from: a change to any of it writes the pack again.
    std::string tracker_pack_stamp() const {
        std::string s = version_;
        for (const fs::path &p : {data_root() / "sprites" / "bank.json", tracker_src() / "items.json",
                                  tracker_src() / "scripts" / "init.lua", tracker_src() / "scripts" / "autotracking.lua",
                                  fs::path(dirs_.logic) / "shared_majors.json"}) {
            std::error_code ec;
            const auto t = fs::last_write_time(p, ec);
            s += "|" + (ec ? std::string("-") : std::to_string(t.time_since_epoch().count()));
        }
        return s;
    }

    // Twice a second: the pack brought up to date (not while quadm-sprites may be changing the
    // bank), and any connected tracker sent what the slot being played has.
    void tracker_tick() {
        if (!tracker_started_) start_tracker();
        if (!tracker_ok_) return;
        uat_.poll();
        const uint64_t now = SDL_GetTicks();
        if (now < tracker_next_) return;
        tracker_next_ = now + 500;
        if (!tool_) {
            const std::string stamp = tracker_pack_stamp();
            if (stamp != tracker_stamp_) {
                tracker_stamp_ = stamp;   // tried once per change, written or not
                const fs::path stamp_file = data_root() / "tracker" / "stamp.txt";
                std::string old;
                {
                    std::ifstream f(stamp_file);
                    std::getline(f, old);
                }
                std::string err;
                if (old == stamp && fs::exists(tracker_pack())) {
                    // up to date
                } else if (tracker_items_.write_pack(tracker_src().string(), sprites::Bank((data_root() / "sprites").string()),
                                                     tracker_pack().string(), version_, err)) {
                    std::ofstream(stamp_file) << stamp << "\n";
                    // the folder earlier versions wrote, once the zip replaces it
                    const fs::path old_folder = data_root() / "tracker" / "QuadM";
                    std::error_code ec;
                    if (tracker_pack() != old_folder && fs::is_regular_file(old_folder / "quadm-pack.txt"))
                        fs::remove_all(old_folder, ec);
                    terminal::detail("tracker: PopTracker pack written to %s\n", tracker_pack().string().c_str());
                } else {
                    std::fprintf(stderr, "tracker: %s\n", err.c_str());
                }
            }
        }
        if (!uat_.clients()) return;
        const bool open = delivery_open(play_slot_);
        uat_.set_all(tracker_items_.variables(open ? &mw_seed_ : nullptr, open ? &ledger_ : nullptr));
    }

    fs::path slot_dir(int n) const { return save_dir_.parent_path() / "slots" / ("slot" + std::to_string(n)); }
    fs::path seed_file_path(int n) const {
        return save_dir_.parent_path() / "slots" / ("slot" + std::to_string(n) + ".seed.json");
    }
    fs::path spoiler_path(int n) const {
        return save_dir_.parent_path() / "slots" / ("slot" + std::to_string(n) + ".spoiler.txt");
    }

    // Slot n's record: the open one (seed_) for the slot being picked or played, else from its file.
    bool record_for(int n, SeedRecord &r) const {
        if (n <= 0) return false;
        if (n == record_slot_) {
            r = seed_;
            return true;
        }
        return read_seed(seed_path(n).string(), r);
    }

    // Whether slot n keeps game g's files in its own folder: the cartridge games it randomizes.
    bool own_files(const GameSlot &g, int n) const {
        SeedRecord r;
        return !g.external && record_for(n, r) && r.is_randomized(g.tag);
    }

    // Which AM2R variant slot n plays: its record's (Multisquared when AM2R is randomized), or on
    // development paths --am2r-multiworld.
    bool am2r_multiworld_for(int n) const {
        SeedRecord r;
        if (record_for(n, r)) return r.am2r == "multisquared" || opt_.am2r_multiworld;
        return opt_.am2r_multiworld;
    }

    // The patched ROM for game g in slot n, made from the user's verified ROM and the slot's seed
    // file if it isn't there yet.
    bool ensure_patched_rom(const GameSlot &g, int n, fs::path &rom, std::string &error) {
        rom = slot_dir(n) / (std::string(g.tag) + fs::path(g.rom).extension().string());
        if (fs::is_regular_file(rom)) return true;
        Json seed;
        if (!read_json_file(seed_file_path(n).string(), seed, error)) {
            error = "slot " + std::to_string(n) + "'s seed file is missing (" + error + "); start a New Game there";
            return false;
        }
        return write_patched_rom(g, seed, rom, error);
    }

    // Patch the user's ROM with the seed and write it into the slot (through a .tmp file).
    bool write_patched_rom(const GameSlot &g, const Json &seed, const fs::path &rom, std::string &error) const {
        if (g.rom.empty()) {
            error = std::string(game_name(g.id)) + ": no ROM set (give it with --" + g.tag + ")";
            return false;
        }
        std::vector<uint8_t> image, out;
        {
            std::ifstream f(g.rom, std::ios::binary);
            if (!f) {
                error = "cannot read " + g.rom;
                return false;
            }
            image.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        }
        const RomCheck check = verify_rom(g.id, image);
        if (!check.ok) {
            error = check.message;
            return false;
        }
        const auto t0 = SDL_GetTicks();
        if (!randomize::patch_game(dirs_, g.tag, seed, image, out, error)) {
            error = std::string(game_name(g.id)) + ": " + error;
            return false;
        }
        std::error_code ec;
        fs::create_directories(rom.parent_path(), ec);
        const fs::path tmp = rom.string() + ".tmp";
        {
            std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
            if (!f.write(reinterpret_cast<const char *>(out.data()), std::streamsize(out.size()))) {
                error = "cannot write " + tmp.string();
                return false;
            }
        }
        fs::rename(tmp, rom, ec);
        if (ec) {
            error = "cannot write " + rom.string();
            return false;
        }
        terminal::detail("%s: wrote %s (%llu ms)\n", game_name(g.id), rom.string().c_str(),
                     static_cast<unsigned long long>(SDL_GetTicks() - t0));
        return true;
    }

    bool slot_ready_for(const SeedRecord &rec, std::string &error) const {
        for (const auto &g : g_slots) {
            if (!rec.is_randomized(g.tag)) continue;
            if (g.external) {
                const fs::path exe = am2r_exe(true);
                if (!fs::is_regular_file(exe)) {
                    error = "AM2R: Multisquared not installed (" + exe.string() + "; run scripts/install-am2r)";
                    return false;
                }
            } else if (g.rom.empty()) {
                error = std::string(game_name(g.id)) + ": no ROM set (give it with --" + g.tag + ")";
                return false;
            }
        }
        return true;
    }
    // The seed file, its spoiler log and each randomized cartridge game's ROM, into the slot.
    bool write_slot_files(int n, const SeedRecord &rec, const Json &seed, std::string &err) const {
        if (!write_json_file(seed_file_path(n).string(), seed, err)) return false;
        write_spoiler(n, seed);   // next to it (DECISIONS.md #35)
        for (const auto &g : g_slots) {
            if (g.external || !rec.is_randomized(g.tag)) continue;
            const fs::path rom = slot_dir(n) / (std::string(g.tag) + fs::path(g.rom).extension().string());
            if (!write_patched_rom(g, seed, rom, err)) return false;
        }
        return true;
    }

    bool randomize_slot(int n, SeedRecord &rec, std::string &err) const {
        if (!slot_ready_for(rec, err)) return false;
        Json seed;
        std::vector<std::string> log;
        const auto t0 = SDL_GetTicks();
        randomize::SharedOptions shared;   // DECISIONS.md #41
        shared.freed_ammo = new_freed_ammo_;
        const bool sm = rec.mode == Mode::SharedMajors;
        std::array<randomize::LogicChoice, 4> logic = new_logic_;   // #48, #49: only the games with screens
        logic[2] = sm_setup_.choice();
        for (size_t i = 0; i < logic.size(); ++i)
            if (!new_games_[i]) logic[i] = {};
        if (!randomize::make_seed_file(dirs_, rec.seed, rec.randomized, version_, seed, err, &log,
                                       pooled(rec.mode),
                                       (sm || rec.mode == Mode::MultiWorldPool) && new_morph_anywhere_,   // #55
                                       new_release_, rec.played,
                                       sm ? &shared : nullptr, logic)) {
            err = "seed generation failed: " + err;
            return false;
        }
        rec.sm_maprando = seed["games"]["m3"]["maprando"].is_object();
        if (pooled(rec.mode)) {
            seed.set("region_hints", new_item_hints_ != ItemHints::Off);
            if (new_item_hints_ == ItemHints::Precise) seed.set("hint_detail", "precise");
        }
        for (const auto &line : log) terminal::detail("slot %d: %s\n", n, line.c_str());
        if (!write_slot_files(n, rec, seed, err)) return false;
        terminal::detail("slot %d: randomized in %llu ms\n", n,
                     static_cast<unsigned long long>(SDL_GetTicks() - t0));
        return true;
    }

    // QuadM's master copy of AM2R's controls (DECISIONS.md #28).
    fs::path am2r_controls_path() const { return save_dir_.parent_path() / "am2r-controls.ini"; }

    // Slot n's own AM2R save (DECISIONS.md #25), one per variant (their saves don't mix).
    fs::path am2r_store(int n, bool multiworld) const {
        return slot_dir(n) / "am2r" / (multiworld ? "multiworld" : "vanilla") / "save";
    }

    static std::string now_stamp() {
        const std::time_t t = std::time(nullptr);
        std::tm tm{};
#if defined(_WIN32)
        localtime_s(&tm, &t);
#else
        localtime_r(&t, &tm);
#endif
        char buf[32];
        std::strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
        return buf;
    }

    // AM2R's program: the --m2 path if given, else the variant's install in userdata.
    fs::path am2r_exe(bool multiworld) const {
        if (opt_.roms.count("m2")) return opt_.roms.at("m2");
        return fs::absolute(save_dir_.parent_path() / (multiworld ? "am2r-multiworld" : "am2r") /
                            am2r::executable_name());
    }

    // Load Game: slot n's record; saves from before seed records get a Vanilla / Realistic one.
    // Slot n's spoiler log, from its seed file.
    void write_spoiler(int n, const Json &seed) const {
        std::string text, err;
        if (randomize::spoiler_text(dirs_, seed, text, err))
            std::ofstream(spoiler_path(n), std::ios::binary) << text;
        else
            std::fprintf(stderr, "slot %d: no spoiler log (%s)\n", n, err.c_str());
    }

    // A randomized slot from before spoiler logs (or whose log was deleted) gets one when loaded.
    void ensure_spoiler(int n) {
        std::error_code ec;
        if (!seed_.any_randomized() || fs::exists(spoiler_path(n), ec) || !fs::exists(seed_file_path(n), ec)) return;
        Json seed;
        std::string err;
        if (!read_json_file(seed_file_path(n).string(), seed, err)) return;
        write_spoiler(n, seed);
        std::fprintf(stderr, "slot %d: wrote its spoiler log\n", n);
    }

    // Read slot n's seed record into seed_. A slot with saves but no record (made before
    // records existed) is adopted as Vanilla.
    bool open_seed(int n) {
        record_slot_ = n;
        if (read_seed(seed_path(n).string(), seed_)) {
            ensure_spoiler(n);
            return true;
        }
        seed_ = SeedRecord::fresh(Mode::Vanilla, Travel::Realistic, version_);
        seed_.adopted = true;
        std::error_code ec;
        fs::create_directories(seed_path(n).parent_path(), ec);
        if (!write_seed(seed_path(n).string(), seed_)) {
            status_ = "cannot write " + seed_path(n).string();
            return false;
        }
        std::fprintf(stderr, "slot %d: no seed record; created a Vanilla / Realistic one\n", n);
        return true;
    }

    // New Game over a used slot: file n is erased in all four games, plus the hub's snapshots of it.
    // keep_seed (Load Game > Restart this seed): only the progress goes (saves, snapshots, AM2R's
    // saves, the multi-world checks); the seed record, seed file, spoiler and patched ROMs stay, so
    // the same seed plays again from the start.
    void erase_quadm_slot(int n, bool keep_seed = false) {
        if (ap_session_slot_ == n && !keep_seed) stop_ap_session();   // another seed: another room
        if (ap_session_slot_ == n && keep_seed) {   // the same room: the server re-sends its items,
            ap_checks_sent_ = 0;                    // which an empty ledger asks for (a skipped index)
            ap_goal_sent_ = false;
        }
        if (am2r_parked_) close_am2r();   // it may be playing file n, and would write it back
        for (const auto &g : g_slots) {
            if (g.external) {   // the slot's AM2R saves (in its folder, removed below) and their
                std::error_code ec;   // staged copies; from before per-slot saves: file n of each variant
                for (bool mw : {false, true}) {
                    const std::string dir = am2r::save_dir(am2r::game_data_dir(), mw);
                    if (dir.empty()) continue;
                    am2r::release_slot_save(dir, am2r_store(n, mw).string());
                    if (am2r::staged_store(dir).empty()) fs::remove(fs::path(dir) / ("save" + std::to_string(n)), ec);
                }
                continue;
            }
            if (own_files(g, n)) continue;   // the slot's own folder goes below
            std::vector<uint8_t> sram;
            {
                std::ifstream f(save_path(g, n), std::ios::binary);
                if (f) sram.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
            }
            if (!sram.empty() && erase_slot(g.id, sram, n)) {
                std::ofstream f(save_path(g, n), std::ios::binary | std::ios::trunc);
                f.write(reinterpret_cast<const char *>(sram.data()), std::streamsize(sram.size()));
            }
            std::error_code ec;
            fs::remove(resume_path(g, n, n), ec);
            if (n == 1) fs::remove(legacy_resume_path(g, n), ec);
        }
        std::error_code ec;
        if (keep_seed) {   // the slot's progress only: its ROMs and seed stay
            for (const char *d : {"saves", "am2r", "run"}) fs::remove_all(slot_dir(n) / d, ec);
            fs::remove(slot_dir(n) / "checks.json", ec);
        } else {
            fs::remove_all(slot_dir(n), ec);           // a randomized slot's ROMs, saves and snapshots
            fs::remove(seed_file_path(n), ec);
            fs::remove(spoiler_path(n), ec);
            fs::remove(seed_path(n), ec);
            if (record_slot_ == n) record_slot_ = 0;
        }
        if (ledger_slot_ == n) ledger_slot_ = 0;   // its checks went with the slot's folder
        if (hints_slot_ == n) hints_slot_ = 0;
        std::fprintf(stderr, keep_seed ? "QuadM slot %d restarted: progress erased, seed kept\n"
                                       : "QuadM slot %d erased in all four games\n", n);
    }

    struct Choice {
        std::string label, note;
        bool enabled;
    };

    // Single-setting pages keep the value independent of the highlighted row.
    const char *single_setting() const {
        switch (screen_) {
        case Screen::NewMorph: return "Morph Ball";
        case Screen::NewFreed: return "Freed checks";
        case Screen::NewRelease: return "Items";
        case Screen::ConfirmErase: return "Overwrite";
        default: return nullptr;
        }
    }

    void open_list(Screen screen, int row) {
        screen_ = screen;
        screen_cursor_ = row;
    }

    void open_new_slots(int slot) {
        screen_ = Screen::NewSlot;
        screen_cursor_ = slot - 1;
    }

    void open_setting(Screen screen, int value) {
        screen_ = screen;
        new_value_ = value;
        screen_cursor_ = 0;
    }

    bool setup_selectors() const {
        return single_setting() || screen_ == Screen::NewLogic;
    }

    static Choice selector(const std::string &label, const Choice &value) {
        return {label + "  < " + value.label + " >", value.note, value.enabled};
    }

    // The rows of the current title screen: label, value, and whether it can be chosen.
    std::vector<Choice> screen_choices(bool values_only = false) const {
        std::vector<Choice> c;
        switch (screen_) {
        case Screen::Main:
            // Credits (row 4) sits apart at the foot of the screen, past Quit Game (the user, 2026-11-20)
            c = {{"New Game", "", true}, {"Load Game", "", true}, {"Options", "", true}, {"Quit Game", "", true},
                 {"Credits", "", true}};
            break;
        case Screen::Options:
            for (const auto &g : g_slots)
                if (!g.external) c.push_back({std::string(short_name(g.id)) + " volume", volume_text(g.volume), true});
            c.push_back({"Controls", "remap, test", true});
            c.push_back({"Window size", window_size_note(), true});
            c.push_back({"Install AM2R", menu_open_ ? "main menu only" : am2r_install_note(),
                         !menu_open_ && !tool_path("quadm-install-am2r").empty()});
            c.push_back({"Refresh SM map pools", "MapRandomizer", !tool_path("quadm-maprando").empty()});
            break;
        case Screen::RefreshMaps:
            c = {{"Generate 64 maps", "16 each for Small, Familiar, Standard and Wild. Replaces your previous batch.", true},
                 {"Back", "Keep the current maps.", true}};
            break;
        case Screen::InstallAm2r:   // #45: the player may want only one of the two
            c = {{"Both", "vanilla AM2R for Vanilla games, Multisquared for the randomized modes", true},
                 {"Randomized only", "Multisquared: every mode but Vanilla", true},
                 {"Vanilla only", "AM2R Community Updates: Vanilla games only", true}};
            break;
        case Screen::Controls:
            for (const auto &b : console_buttons()) {
                const ButtonBinding &bb = input_.bindings[b.id];
                const char *key = bb.key == SDL_SCANCODE_UNKNOWN ? "" : SDL_GetScancodeName(bb.key);
                std::string name = b.name;   // "D-pad up" -> "Up": room for the key and pad columns
                if (name.rfind("D-pad ", 0) == 0) name = std::string(1, char(std::toupper(name[6]))) + name.substr(7);
                c.push_back({name, std::string(key && *key ? key : "-") + "\t" + bb.pad.label(), true});
            }
            c.push_back({"Test controller", "", true});
            c.push_back({"Reset to defaults", "", true});
            break;
        case Screen::NewPlay:   // the user, 2026-11-21: asked first, Local Play the default
            c = {{"Local Play", "a seed made here, played on this computer", true},
                 {"Archipelago", "join a multiworld room: QuadM's seed comes from its server", true}};
            break;
        case Screen::ApConnect:
            c = {{"Server", ap_field_text(0), true},
                 {"Slot name", ap_field_text(1), true},
                 {"Password", ap_field_text(2), true},
                 {"Connect", "", !trim_copy(ap_server_).empty() && !trim_copy(ap_slot_).empty()}};
            break;
        case Screen::ApSeed:
            c = {{"Continue", "", true}};
            break;
        case Screen::ApJoin: {   // Load Game of an Archipelago slot (#62)
            const auto st = ap_session_ ? ap_session_->status() : ap::Session::Status();
            const bool retrying = ap_session_ && st.state != ap::Session::Status::Failed;
            c = {{"Password", ap_field_text(2), true},
                 {retrying ? "Connecting..." : "Connect", "", !retrying},
                 {"Play offline", "checks are sent when it connects", true}};
            break;
        }
        case Screen::NewMode:   // ARCHITECTURE.md, "Randomization modes"
            c = {{"Vanilla", "every game as released", true},
                 {"Single-world pool", "shuffled within each game", true},
                 {"Multi-world pool", "shuffled across the games", true},
                 {"Shared majors", "a major works in every game", true}};
            break;
        case Screen::NewRegionHints: {
            const std::string details = " Fusion security terminals hint all four keycards. Ops Deck Navigation hints "
                                        "required Infant Metroids. Nexus Navigation near Sub-Zero Containment hints "
                                        "Power Bomb Data. AM2R's map arrow counts DNA left in your region.";
            c = {{"Simple", "Vanilla item spots hint the game and region." + details, true},
                 {"Precise", "Vanilla item spots give exact locations in the terminal." + details, true},
                 {"Off", "Turn off these hints for this seed.", true}};
            break;
        }
        case Screen::NewGames:   // rows 0-3: the games (A toggles), row 4: Continue (DECISIONS.md #40)
            for (size_t i = 0; i < g_slots.size(); ++i) {
                const GameSlot &g = g_slots[i];
                const std::string why = unavailable_note(g, new_mode_);
                c.push_back({short_name(g.id), why.empty() ? (new_games_[i] ? "[x] on" : "[ ] off") : "[ ] " + why,
                             why.empty()});
            }
            if (new_games_count() >= new_games_needed())
                c.push_back({"Continue", "", true});
            else
                c.push_back({"Continue", pooled(new_mode_) ? "turn on two or more games"
                                                                           : "turn on at least one game", false});
            break;
        case Screen::NewMorph:   // shared majors or multi-world pool with Zero Mission (DECISIONS.md #33, #41, #55)
            c = {{"Zero Mission's spot", "default: Brinstar Morph Ball, as in the original", true},
                 {"Any game's sphere 1", "Warning: If Morph Ball is in another game, starting in Zero Mission leaves you unable to reach a save station. Start in another game to avoid a softlock.", true}};
            break;
        case Screen::NewFreed:   // shared majors (DECISIONS.md #41)
            c = {{"Empty", "default: the checks the extra copies leave hold nothing", true},
                 {"Extra ammo", "that game's Missile, Super Missile or Power Bomb packs", true}};
            break;
        case Screen::NewLogic:   // DECISIONS.md #48-#50, #57; the description of the chosen row below
            if (g_slots[logic_game_].id == GameId::M1) {
                c = {{"Easy", "Simple logic, relaxed combat: no tricks; everything the way the game intends", true},
                     {"Medium", "Normal logic and combat: some tricks (enemy freezes, shortcuts, Power Bomb skips)", true},
                     {"Hard", "Advanced logic: every trick, infinite bomb jumps, hazard runs, wall jumps, tricky shinesparks",
                      true},
                     {new_logic_[0].bosses ? "On" : "Off",
                      "Mecha Ridley's door stays locked until Kraid, Ridley, Mother Brain and the Chozo Ghost are "
                      "defeated",
                      true}};
            } else if (g_slots[logic_game_].id == GameId::M2) {   // DECISIONS.md #57
                c = {{"Medium", "No hard tricks: The Tower's checks ask for Super Missiles, Energy Tanks and the "
                                "right way in",
                      true},
                     {"Hard", "The AM2R apworld's own logic, as before", true}};
            } else if (g_slots[logic_game_].id == GameId::M4) {   // DECISIONS.md #50
                c = {{"Easy", "No wall jump or shinespark tricks; generous Missiles and Energy Tanks for bosses", true},
                     {"Medium", "Beginner wall jumps and shinesparks; bosses with fewer Missiles and Energy Tanks",
                      true},
                     {"Hard", "Advanced wall jumps and shinesparks; expert combat: bosses with the bare minimum", true}};
            } else {
                for (int i = 0; i < sm_setup_.rows(); ++i)
                    c.push_back({sm_setup_.label(i), sm_setup_.detail(i), true});
                c.push_back({"Continue", "", true});
                break;
            }
            {
                const Choice difficulty = selector("Difficulty", c[size_t(preset_row())]);
                if (logic_game_ == 0) c = {difficulty, selector("Bosses required", c.back())};
                else c = {difficulty};
                c.push_back({"Continue", "", true});
            }
            break;
        case Screen::NewRelease:   // pooled modes only (DECISIONS.md #38)
            c = {{"Release", "default: its remaining items go to the other games", true},
                 {"Keep", "go back into a finished game for other games' items", true}};
            break;
        case Screen::NewSlot:
        case Screen::LoadSlot:
            for (int n = 1; n <= kSlots; ++n) {
                const std::string games = slot_progress(n);
                SeedRecord r;
                const bool has_seed = read_seed(seed_path(n).string(), r);
                std::string note = games.empty() ? "empty" : games;
                if (has_seed && !r.adopted) note = std::string(mode_label(r.mode)) + ": " + note;
                c.push_back({"Slot " + std::to_string(n), note, true});
            }
            break;
        case Screen::ConfirmRestart:
            c = {{"No, keep the progress", "", true},
                 {"Yes, restart slot " + std::to_string(load_slot_), "same seed, from the beginning", true}};
            break;
        case Screen::ConfirmErase:
            c = {{"No, keep slot " + std::to_string(load_slot_), "", true},
                 {"Yes, erase slot " + std::to_string(load_slot_), "", true}};
            break;
        case Screen::LoadGame:
            for (const auto &g : g_slots) {
                SeedRecord rec;
                if (record_for(load_slot_, rec) && !rec.is_played(g.tag)) {   // DECISIONS.md #40
                    c.push_back({short_name(g.id), "not in this playthrough", false});
                    continue;
                }
                const SlotState st = slot_state(g, load_slot_);
                const char *note = picker_ledger_.finished(g.tag) ? "cleared"
                                   : st == SlotState::Saved   ? "saved"
                                   : st == SlotState::Empty   ? (starting_ ? "start at title"
                                                                           : "no save: starts at its title screen")
                                   : g.external               ? "not installed"
                                                              : "no ROM set";
                c.push_back({short_name(g.id), note, st != SlotState::Unavailable});
            }
            if (!starting_ && !slot_progress(load_slot_).empty())   // row 4 (DECISIONS.md #42)
                c.push_back({"Restart this seed", "erase the progress, keep the seed", true});
            break;
        default:
            break;
        }
        if (!values_only && single_setting()) {
            const Choice &value = c.at(size_t(new_value_));
            // Keep the Morph Ball travel warning visible through confirmation.
            const bool warn = screen_ == Screen::NewMorph && new_value_ == 1;
            return {selector(single_setting(), value), {"Continue", warn ? value.note : "", value.enabled}};
        }
        return c;
    }

    void change_setup_value(int delta) {
        if (single_setting()) {
            const int count = int(screen_choices(true).size());
            new_value_ = (new_value_ + delta + count) % count;

        } else if (g_slots[logic_game_].id == GameId::M3) {
            sm_setup_.change(screen_cursor_, delta);
        } else if (screen_cursor_ == 0) {
            const auto &presets = logic_presets_here();
            const int count = int(presets.size());
            new_logic_[logic_game_].preset = presets[(preset_row() + delta + count) % count];
        } else {
            new_logic_[logic_game_].bosses = !new_logic_[logic_game_].bosses;
        }
    }

    enum class SlotState { Unavailable, Empty, Saved };

    // Whether game `g` has a save in its file `n` (QuadM slot n).
    SlotState slot_state(const GameSlot &g, int n) const {
        if (g.rom.empty()) return SlotState::Unavailable;
        if (g.external) {   // the slot's own AM2R save, or one from before per-slot saves (file n)
            const bool mw = am2r_multiworld_for(n);
            if (fs::exists(am2r_store(n, mw))) return SlotState::Saved;
            const std::string dir = am2r::save_dir(am2r::game_data_dir(), mw);
            return !dir.empty() && am2r::staged_store(dir).empty() &&
                           fs::exists(fs::path(dir) / ("save" + std::to_string(n)))
                       ? SlotState::Saved
                       : SlotState::Empty;
        }
        std::ifstream f(save_path(g, n), std::ios::binary);
        if (!f) return SlotState::Empty;
        const std::vector<uint8_t> sram((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (own_files(g, n)) {   // the slot's own save file: any in-game file counts
            SeedRecord rec;
            const bool maprando = g.id == GameId::M3 && record_for(n, rec) && rec.sm_maprando;
            for (int file = 1; file <= kSlots; ++file)
                if (slot_has_data(g.id, sram.data(), sram.size(), file, maprando)) return SlotState::Saved;
            return SlotState::Empty;
        }
        return slot_has_data(g.id, sram.data(), sram.size(), n) ? SlotState::Saved : SlotState::Empty;
    }

    // Hydro Station (AM2R's musArea2A.ogg, from the user's AM2R install) loops on all of QuadM's
    // title screens and stops only once a game has actually launched (load() leaves the screens).
    void update_title_music() {
        const bool want = screen_ != Screen::None && !menu_open_;
        if (!want) {
            if (music_.playing()) music_.stop();
            return;
        }
        if (music_.playing() || music_failed_) return;
        const GameSlot *m2 = slot_for("m2");
        if (!m2 || m2->rom.empty()) {
            music_failed_ = true;   // AM2R not installed: no title music
            return;
        }
        std::string error;
        if (!music_.play(am2r::music_file(m2->rom, "musArea2A.ogg"), 1.0f, error)) {
            std::fprintf(stderr, "title music: %s\n", error.c_str());
            music_failed_ = true;
        }
    }

    // The list of four games for slot load_slot_: to resume (Load Game) or to start in (New Game).
    void open_game_picker(bool starting) {
        picker_ledger_.load((slot_dir(load_slot_) / "checks.json").string());
        starting_ = starting;
        screen_ = Screen::LoadGame;
        screen_cursor_ = 0;
        const auto games = screen_choices();   // start on the first game that can be picked
        for (size_t i = 0; i < games.size(); ++i)
            if (games[i].enabled) { screen_cursor_ = int(i); break; }
    }

    // Returns false to quit QuadM.
    bool screen_input() {
        if (screen_ == Screen::Generating) {
            poll_seed_creation();
            return true;
        }
        if (screen_ == Screen::MissionComplete) {
            if (raw_back_) {   // a fresh press of the keyboard's Esc key
                screen_ = Screen::Main;
                screen_cursor_ = 0;
                ignore_until_released_ = true;
            }
            return true;
        }
        if (screen_ == Screen::Bind) return true;   // bind_event() does the work
        if (screen_ == Screen::Working) return true;   // poll_tool() does the work
        if (screen_ == Screen::ControllerTest) {
            // Every button is under test: leave with Esc, or Start + Select held for 2 seconds.
            const bool chord = now_[RETRO_DEVICE_ID_JOYPAD_START] && now_[RETRO_DEVICE_ID_JOYPAD_SELECT];
            if (!chord) test_chord_since_ = 0;
            else if (!test_chord_since_) test_chord_since_ = SDL_GetTicks();
            if (raw_back_ || (test_chord_since_ && SDL_GetTicks() - test_chord_since_ >= 2000)) {
                test_chord_since_ = 0;
                screen_ = Screen::Controls;
                screen_cursor_ = int(console_buttons().size());   // "Test controller"
                ignore_until_released_ = true;
            }
            return true;
        }
        if (waiting_for_release()) return true;
        if (ap_edit_ >= 0) {   // typing: keys are text, so only the controller's A or B ends it
            const bool a = input_.pad_only(RETRO_DEVICE_ID_JOYPAD_A), b = input_.pad_only(RETRO_DEVICE_ID_JOYPAD_B);
            if ((a && !pad_a_was_) || (b && !pad_b_was_)) end_ap_edit();
            pad_a_was_ = a;
            pad_b_was_ = b;
            return true;
        }
        const bool select = edge(RETRO_DEVICE_ID_JOYPAD_A) || edge(RETRO_DEVICE_ID_JOYPAD_START) || raw_select_;
        const bool back = edge(RETRO_DEVICE_ID_JOYPAD_B);
        if (select || back || raw_back_) notice_.clear();
        if (screen_ == Screen::ApJoin && ap_edit_ < 0 && ap_session_ &&
            ap_session_->status().state == ap::Session::Status::Connected) {   // joined: play
            if (open_seed(load_slot_)) {
                status_.clear();
                open_game_picker(std::exchange(ap_join_starting_, false));
                return true;
            }
        }
        if (screen_ == Screen::ApWorking) {   // connecting in the background; B gives up waiting
            if (back || raw_back_) {
                ap_fetch_.reset();   // the thread finishes on its own; its answer is dropped
                screen_ = Screen::ApConnect;
                screen_cursor_ = 3;
                status_ = "Connection cancelled";
            } else {
                poll_ap_fetch();
            }
            return true;
        }
        if (screen_ == Screen::Title) {
            if (select) {
                screen_ = Screen::Main;
                screen_cursor_ = 0;
            }
            return true;
        }
        if (screen_ == Screen::Credits) {   // B/Esc leaves; A or Start held runs the roll faster
            credits_fast_ = now_[RETRO_DEVICE_ID_JOYPAD_A] || now_[RETRO_DEVICE_ID_JOYPAD_START];
            if (back || raw_back_ || credits_done()) {
                if (credits_clear_time_.empty()) {
                    screen_ = Screen::Main;
                    screen_cursor_ = 4;
                } else {
                    screen_ = Screen::MissionComplete;
                    credits_start_ = SDL_GetTicks();
                }
            }
            return true;
        }
        const auto c = screen_choices();
        const int n = int(c.size());
        auto step = [&](int dir) {   // move to the next enabled choice
            for (int i = 0; i < n; ++i) {
                screen_cursor_ = (screen_cursor_ + dir + n) % n;
                if (c[size_t(screen_cursor_)].enabled) break;
            }
        };
        if (edge(RETRO_DEVICE_ID_JOYPAD_UP) || (raw_up_ && !now_[RETRO_DEVICE_ID_JOYPAD_UP])) step(-1);
        if (edge(RETRO_DEVICE_ID_JOYPAD_DOWN) || (raw_down_ && !now_[RETRO_DEVICE_ID_JOYPAD_DOWN])) step(1);
        if (setup_selectors() && screen_cursor_ < n - 1 && c[screen_cursor_].enabled) {
            const int delta = int(raw_right_ || edge(RETRO_DEVICE_ID_JOYPAD_RIGHT)) -
                              int(raw_left_ || edge(RETRO_DEVICE_ID_JOYPAD_LEFT));
            if (delta) {
                change_setup_value(delta);
                return true;
            }
        }
        if (screen_ == Screen::Options && screen_cursor_ == WindowSizeRow) {
            if (edge(RETRO_DEVICE_ID_JOYPAD_LEFT)) change_window_scale(-1);
            if (edge(RETRO_DEVICE_ID_JOYPAD_RIGHT)) change_window_scale(1);
        }
        if (screen_ == Screen::Options && screen_cursor_ < ControlsRow) {
            if (GameSlot *g = volume_slot(screen_cursor_)) {
                if (edge(RETRO_DEVICE_ID_JOYPAD_LEFT)) change_volume(*g, -1);
                if (edge(RETRO_DEVICE_ID_JOYPAD_RIGHT)) change_volume(*g, 1);
            }
        }
        if (back) {
            status_.clear();
            if (screen_ == Screen::Main) screen_ = Screen::Title, screen_cursor_ = 0;
            else if (screen_ == Screen::Options) {
                if (menu_open_) screen_ = Screen::None;   // return to Options in the travel hub
                else screen_ = Screen::Main, screen_cursor_ = 2;
            }
            else if (screen_ == Screen::RefreshMaps) screen_ = Screen::Options, screen_cursor_ = RefreshMapsRow;
            else if (screen_ == Screen::InstallAm2r) screen_ = Screen::Options, screen_cursor_ = InstallAm2rRow;
            else if (screen_ == Screen::Controls) screen_ = Screen::Options, screen_cursor_ = ControlsRow;
            else if (screen_ == Screen::NewPlay) screen_ = Screen::Main, screen_cursor_ = 0;
            else if (screen_ == Screen::NewMode || screen_ == Screen::ApConnect) {
                screen_cursor_ = screen_ == Screen::ApConnect ? 1 : 0;
                screen_ = Screen::NewPlay;
            }
            else if (screen_ == Screen::ApSeed) screen_ = Screen::ApConnect, screen_cursor_ = 3;
            else if (screen_ == Screen::ApJoin) {
                stop_ap_session();
                ap_join_starting_ = false;
                screen_ = Screen::LoadSlot;
                screen_cursor_ = load_slot_ - 1;
            }
            else if (screen_ == Screen::NewGames && pooled(new_mode_))
                open_list(Screen::NewRegionHints, static_cast<int>(new_item_hints_));
            else if (screen_ == Screen::NewRegionHints || screen_ == Screen::NewGames)
                open_list(Screen::NewMode, static_cast<int>(new_mode_));
            else if (screen_ == Screen::NewLogic) {
                if (g_slots[logic_game_].id == GameId::M3 && sm_setup_.back()) screen_cursor_ = sm_setup_.rows();
                else previous_logic();
            }
            else if (screen_ == Screen::NewRelease) back_to_logic();
            else if (screen_ == Screen::NewMorph) open_setting(Screen::NewRelease, new_release_ ? 0 : 1);
            else if (screen_ == Screen::NewFreed) {
                if (asks_morph()) open_setting(Screen::NewMorph, new_morph_anywhere_ ? 1 : 0);
                else open_setting(Screen::NewRelease, new_release_ ? 0 : 1);
            }
            else if (screen_ == Screen::NewSlot) back_from_slot();
            else if (screen_ == Screen::ConfirmErase) open_new_slots(load_slot_);
            else if (screen_ == Screen::ConfirmRestart) open_game_picker(false), screen_cursor_ = 4;
            else if (screen_ == Screen::LoadSlot) screen_ = Screen::Main, screen_cursor_ = 1;
            else if (screen_ == Screen::LoadGame) {
                if (starting_) open_new_slots(load_slot_);
                else screen_ = Screen::LoadSlot, screen_cursor_ = load_slot_ - 1;
            }
            return true;
        }
        if (!select || screen_cursor_ < 0 || screen_cursor_ >= n || !c[size_t(screen_cursor_)].enabled) return true;
        if (setup_selectors() && screen_cursor_ < n - 1) {
            screen_cursor_ = n - 1;
            return true;
        }
        switch (screen_) {
        case Screen::Main:
            if (screen_cursor_ == 3) return false;   // Quit Game
            if (screen_cursor_ == 0) {
                sm_setup_ = SmSetup{};
                new_mode_ = Mode::Vanilla;
                games_initialized_ = false;
                screen_ = Screen::NewPlay;
                screen_cursor_ = 0;
            } else if (screen_cursor_ == 1) screen_ = Screen::LoadSlot, screen_cursor_ = 0;
            else if (screen_cursor_ == 2) open_options();
            else if (screen_cursor_ == 4) open_credits();
            break;
        case Screen::Options:
            if (screen_cursor_ == ControlsRow) screen_ = Screen::Controls, screen_cursor_ = 0;
            else if (screen_cursor_ == InstallAm2rRow)
                screen_ = Screen::InstallAm2r, screen_cursor_ = installed_am2r_choice();
            else if (screen_cursor_ == RefreshMapsRow) {
                unsigned seconds = 0;
                std::ifstream timing(fs::path(dirs_.map_pools) / "last-refresh-seconds");
                refresh_estimate_ = timing >> seconds && seconds > 0
                    ? "Last refresh took " + std::to_string(seconds / 60) + " min " + std::to_string(seconds % 60) + " sec."
                    : "About 5 min on an RTX 5080.";
                screen_ = Screen::RefreshMaps;
                screen_cursor_ = 0;
            }
            break;
        case Screen::RefreshMaps: {
            const bool generate = screen_cursor_ == 0;
            screen_ = Screen::Options;
            screen_cursor_ = RefreshMapsRow;
            if (generate) {
                const fs::path root = fs::absolute(dirs_.logic).parent_path().parent_path();
                run_tool("quadm-maprando", {"refresh-pools", root.string(), fs::absolute(dirs_.map_pools).string()},
                         "Refreshing SM map pools", [this](int code) {
                             status_ = code == 0 ? "64 new SM maps ready" : tool_line_;
                         });
            }
            break;
        }
        case Screen::InstallAm2r:
            install_am2r(screen_cursor_);
            break;
        case Screen::Controls: {
            const auto &buttons = console_buttons();
            const int n_buttons = int(buttons.size());
            if (screen_cursor_ < n_buttons) {   // rebind this button
                bind_target_ = buttons[size_t(screen_cursor_)].id;
                bind_row_ = screen_cursor_;
                bind_started_ = SDL_GetTicks();
                input_.begin_capture();
                screen_ = Screen::Bind;
            } else if (screen_cursor_ == n_buttons) {
                screen_ = Screen::ControllerTest;
                test_chord_since_ = 0;
            } else {
                input_.reset_defaults();
                save_bindings("Controls reset to the defaults");
            }
            break;
        }
        case Screen::NewPlay:
            new_ap_ = screen_cursor_ == 1;
            if (!new_ap_) {
                open_list(Screen::NewMode, static_cast<int>(new_mode_));
            } else {
                load_ap_fields();
                screen_ = Screen::ApConnect;   // on the first field still empty, else Connect
                screen_cursor_ = trim_copy(ap_server_).empty() ? 0 : trim_copy(ap_slot_).empty() ? 1 : 3;
            }
            break;
        case Screen::ApConnect:
            if (screen_cursor_ < 3) begin_ap_edit(screen_cursor_);
            else start_ap_fetch();
            break;
        case Screen::ApSeed:
            open_new_slots(1);
            break;
        case Screen::ApJoin:
            if (screen_cursor_ == 0) {
                begin_ap_edit(2);
            } else if (screen_cursor_ == 1) {
                stop_ap_session();
                start_ap_session(load_slot_);
            } else if (open_seed(load_slot_)) {   // the session keeps trying meanwhile
                status_.clear();
                open_game_picker(std::exchange(ap_join_starting_, false));
            }
            break;
        case Screen::NewMode: {
            const Mode mode = static_cast<Mode>(screen_cursor_);
            if (!games_initialized_ || new_mode_ != mode) {
                new_mode_ = mode;
                for (size_t i = 0; i < g_slots.size(); ++i) new_games_[i] = game_available(g_slots[i], mode);
                new_release_ = true;
                new_morph_anywhere_ = false;
                new_freed_ammo_ = false;
                new_item_hints_ = ItemHints::Simple;
                games_initialized_ = true;
            }
            if (pooled(mode)) open_list(Screen::NewRegionHints, static_cast<int>(new_item_hints_));
            else open_new_games();
            break;
        }
        case Screen::NewRegionHints:
            new_item_hints_ = static_cast<ItemHints>(screen_cursor_);
            open_new_games();
            break;
        case Screen::NewGames:
            if (size_t(screen_cursor_) < g_slots.size()) new_games_[screen_cursor_] = !new_games_[screen_cursor_];
            else first_logic();
            break;
        case Screen::NewLogic:
            if (g_slots[logic_game_].id == GameId::M3 && sm_setup_.advance()) screen_cursor_ = 0;
            else next_logic();
            break;
        case Screen::NewMorph:
            new_morph_anywhere_ = new_value_ == 1;
            if (new_mode_ == Mode::SharedMajors) open_setting(Screen::NewFreed, new_freed_ammo_ ? 1 : 0);
            else open_new_slots(1);
            break;
        case Screen::NewFreed:
            new_freed_ammo_ = new_value_ == 1;
            open_new_slots(1);
            break;
        case Screen::NewRelease:
            new_release_ = new_value_ == 0;
            if (asks_morph()) open_setting(Screen::NewMorph, new_morph_anywhere_ ? 1 : 0);
            else if (new_mode_ == Mode::SharedMajors) open_setting(Screen::NewFreed, new_freed_ammo_ ? 1 : 0);
            else open_new_slots(1);
            break;
        case Screen::NewSlot:
            load_slot_ = screen_cursor_ + 1;
            if (!slot_progress(load_slot_).empty()) open_setting(Screen::ConfirmErase, 0);
            else begin_new_slot();
            break;
        case Screen::ConfirmErase:
            if (new_value_ == 1) {
                erase_quadm_slot(load_slot_);
                begin_new_slot();
            } else open_new_slots(load_slot_);
            break;
        case Screen::LoadSlot: {
            load_slot_ = screen_cursor_ + 1;
            SeedRecord r;
            if (record_for(load_slot_, r) && r.is_archipelago()) {   // join the room first (#62)
                ap_join_starting_ = false;
                if (ap_session_slot_ != load_slot_ || !ap_session_ ||
                    ap_session_->status().state == ap::Session::Status::Failed) {
                    stop_ap_session();
                    start_ap_session(load_slot_);
                }
                status_.clear();
                screen_ = Screen::ApJoin;
                screen_cursor_ = 1;
                break;
            }
            stop_ap_session();   // another slot: its room's connection ends
            if (open_seed(load_slot_)) open_game_picker(false);
            break;
        }
        case Screen::ConfirmRestart:
            if (screen_cursor_ == 1) {
                erase_quadm_slot(load_slot_, true);
                if (open_seed(load_slot_)) open_game_picker(true);   // then choose where to start
            } else {
                open_game_picker(false);
                screen_cursor_ = 4;
            }
            break;
        case Screen::LoadGame: {
            if (!starting_ && screen_cursor_ == 4) {   // Restart this seed: confirm first, default No
                screen_ = Screen::ConfirmRestart;
                screen_cursor_ = 0;
                break;
            }
            std::string error;
            GameSlot &g = g_slots[size_t(screen_cursor_)];
            if (load(g, error, load_slot_)) {
                play_slot_ = load_slot_;
                status_.clear();
            } else {
                screen_ = Screen::LoadGame;   // load() cleared it; stay here and show why
                status_ = error;
                std::fprintf(stderr, "%s\n", error.c_str());
            }
            break;
        }
        default:
            break;
        }
        return true;
    }

    // QuadM's own screens are laid out on AM2R's 320x240 screen (426x240 widescreen) and scaled by
    // the window's multiple of it (#46, #47): the same layout, crisp, at every window size.
    static float ui_scale(int out_h) { return float(std::max(1, out_h / kWindowBaseH)); }

    // Draw the current title screen (or credits, controls, the wait screen).
    void draw_screen(int out_w, int out_h) {
        // 8x8 debug font on a 320x240 canvas: 40 characters a line.
        const float scale = ui_scale(out_h);
        const float vw = float(out_w) / scale, vh = float(out_h) / scale;   // view size in "pixels"
        SDL_SetRenderScale(renderer_, scale, scale);
        // A line of text centred across the window; too long for it, it wraps at spaces onto more
        // centred lines. Returns the y below the last line.
        auto centered = [&](float y, const std::string &t, float size = 1.0f, bool measure_only = false) {
            if (!measure_only) SDL_SetRenderScale(renderer_, scale * size, scale * size);
            const size_t width = size_t(std::max(10.0f, (vw / size) * 0.94f / 8.0f));
            std::string rest = t;
            while (true) {
                std::string line = rest;
                if (rest.size() > width) {
                    size_t cut = rest.rfind(' ', width);
                    if (cut == std::string::npos || cut == 0) cut = width;   // one long word: split it
                    line = rest.substr(0, cut);
                    rest.erase(0, cut);
                    while (!rest.empty() && rest.front() == ' ') rest.erase(0, 1);
                } else {
                    rest.clear();
                }
                const float x = (vw / size - float(line.size()) * 8.0f) / 2.0f;
                if (!measure_only) SDL_RenderDebugText(renderer_, x, y / size, line.c_str());
                y += 12.0f * size;
                if (rest.empty()) break;
            }
            if (!measure_only) SDL_SetRenderScale(renderer_, scale, scale);
            return y;
        };
        if (screen_ == Screen::Credits) {
            draw_credits(out_w, out_h, vh, centered);
            SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
            return;
        }
        if (screen_ == Screen::MissionComplete) {
            draw_stars(vw, vh);
            const uint8_t light = uint8_t(std::min<uint64_t>(SDL_GetTicks() - credits_start_, kCreditsFade) * 255 / kCreditsFade);
            SDL_SetRenderDrawColor(renderer_, light, light, light, 255);
            const float size = vw >= 360.0f ? 2.0f : 1.5f;
            const float y = centered(vh * 0.5f - 18.0f, "See you next mission!", size);
            centered(y + 8.0f, credits_clear_time_);
            SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
            return;
        }
        if (screen_ == Screen::ControllerTest) {
            draw_controller_test(vw, vh, centered);
            SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
            return;
        }
        const bool controls = screen_ == Screen::Controls || screen_ == Screen::Bind;

        // Placeholder art, original to QuadM (no game assets): a fixed starfield, four bars (one per
        // game) and the name. Large on the title and main menu; small at the top of the others,
        // which need the room.
        draw_stars(vw, vh);
        const bool big = screen_ == Screen::Title || screen_ == Screen::Main;
        if (!controls) draw_banner(vw, big ? 30.0f : 4.0f, big, centered);
        const float heading_y = 38.0f;   // a screen's heading, under the small logo

        // The choices, one per row (#47): the label left-aligned, its value right-aligned at the
        // right margin; a value too long for the row wraps onto lines under it, still right-aligned.
        // A '\n' in a value starts its next line; a '\t' splits it into a column (Controls: the key)
        // and the right-aligned rest. `describe`: the values are descriptions instead, and only the
        // chosen row's is shown, centred under the list. Returns the y below what it drew.
        // `inline_notes`: the value follows the label a few spaces after it, left-aligned (the save
        // slots: the user, 2026-11-20).
        auto list = [&](float y, const std::vector<Choice> &c, bool describe = false, bool inline_notes = false) {
            const float kRow = controls ? 11.0f : 12.0f;   // Controls has 14 rows to fit
            constexpr float kLine = 10.0f, kChar = 8.0f;
            const float x = 8.0f, right = vw - 8.0f;
            const size_t width = size_t((right - x) / kChar);
            auto right_text = [&](float yy, const std::string &t) {
                SDL_RenderDebugText(renderer_, right - float(t.size()) * kChar, yy, t.c_str());
            };
            // Leave a blank row before Continue when the wrapped detail still fits above the footer.
            bool pad_continue = false;
            if (setup_selectors() || screen_ == Screen::ApSeed) {
                float detail_height = 0;
                for (const Choice &row : c)
                    if (!row.note.empty()) detail_height = std::max(detail_height, 8.0f + centered(0, row.note, 1, true));
                pad_continue = y + kRow * float(c.size() + 1) + detail_height <= vh - 12.0f;
            }
            std::string chosen_note;
            for (int i = 0; i < int(c.size()); ++i) {
                if ((pad_continue || screen_ == Screen::NewGames) && i == int(c.size()) - 1) y += kRow;
                if (screen_ == Screen::LoadGame && i == int(g_slots.size())) y += kRow;   // gap before Restart this seed
                if (screen_ == Screen::Options && i >= ControlsRow) y += kRow;
                const bool sel = i == (screen_ == Screen::Bind ? bind_row_ : screen_cursor_);
                if (!c[size_t(i)].enabled) SDL_SetRenderDrawColor(renderer_, 90, 90, 100, 255);
                else if (sel) SDL_SetRenderDrawColor(renderer_, 255, 200, 64, 255);
                else SDL_SetRenderDrawColor(renderer_, 210, 210, 220, 255);
                const std::string label = (sel ? "> " : "  ") + c[size_t(i)].label;
                SDL_RenderDebugText(renderer_, x, y, label.c_str());
                const std::string &note = c[size_t(i)].note;
                if (sel) chosen_note = note;
                float rows = 1.0f;
                if (inline_notes && !note.empty()) {
                    const size_t col = label.size() + 3;
                    const size_t room = width > col ? width - col : 1;
                    std::string rest = note;
                    float yy = y;
                    while (!rest.empty()) {
                        std::string part = rest;
                        if (part.size() > room) {
                            size_t cut = rest.rfind(' ', room);
                            if (cut == std::string::npos || cut == 0) cut = room;
                            part = rest.substr(0, cut);
                        }
                        rest.erase(0, part.size());
                        while (!rest.empty() && rest.front() == ' ') rest.erase(0, 1);
                        SDL_RenderDebugText(renderer_, x + float(col) * kChar, yy, part.c_str());
                        if (!rest.empty()) {
                            yy += kLine;
                            rows += 1.0f;
                        }
                    }
                } else if (!describe && !note.empty()) {
                    if (const size_t tab = note.find('\t'); tab != std::string::npos) {
                        SDL_RenderDebugText(renderer_, x + 10.0f * kChar, y, note.substr(0, tab).c_str());
                        right_text(y, note.substr(tab + 1));
                    } else {
                        // the value's lines: its own '\n's, then wrapped to the room left beside
                        // the label (first line) or the whole row less an indent (the rest)
                        std::vector<std::string> lines;
                        std::string rest = note;
                        while (!rest.empty()) {
                            const size_t room = lines.empty() ? (width > label.size() + 1 ? width - label.size() - 1 : 0)
                                                              : width - 4;
                            const size_t nl = rest.find('\n');
                            std::string part = rest.substr(0, nl);
                            if (part.size() > room && room > 0) {
                                size_t cut = part.rfind(' ', room);
                                if (cut == std::string::npos || cut == 0) cut = room;
                                lines.push_back(part.substr(0, cut));
                                rest.erase(0, cut);
                                while (!rest.empty() && rest.front() == ' ') rest.erase(0, 1);
                                continue;
                            }
                            if (room == 0 && lines.empty()) {   // no room beside the label at all
                                lines.push_back("");
                                continue;
                            }
                            lines.push_back(part);
                            rest = nl == std::string::npos ? "" : rest.substr(nl + 1);
                        }
                        for (size_t l = 0; l < lines.size(); ++l) right_text(y + float(l) * kLine, lines[l]);
                        rows = float(std::max<size_t>(1, lines.size()));
                    }
                }
                y += kRow + (rows - 1.0f) * kLine;
            }
            if (describe && !chosen_note.empty()) {
                if (screen_ == Screen::NewMorph && new_value_ == 1) SDL_SetRenderDrawColor(renderer_, 255, 170, 90, 255);
                else SDL_SetRenderDrawColor(renderer_, 170, 170, 190, 255);
                y = centered(y + 8.0f, chosen_note);
            }
            return y;
        };

        switch (screen_) {
        case Screen::Title:
            if ((SDL_GetTicks() / 600) % 2 == 0) {
                SDL_SetRenderDrawColor(renderer_, 230, 230, 240, 255);
                centered(vh * 0.62f, "PRESS START");
            }
            break;
        case Screen::Main: {
            auto c = screen_choices();
            const Choice credits = c.back();
            c.pop_back();
            list(104.0f, c);
            const bool sel = screen_cursor_ == 4;
            SDL_SetRenderDrawColor(renderer_, sel ? 255 : 150, sel ? 200 : 150, sel ? 64 : 165, 255);
            centered(vh - 44.0f, (sel ? "> " : "") + credits.label + (sel ? " <" : ""));
            break;
        }
        case Screen::NewPlay:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, "New Game: how to play") + 6.0f, screen_choices(), true);
            break;
        case Screen::ApConnect: {
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            const float end = list(centered(heading_y, "New Game: join an Archipelago room") + 6.0f, screen_choices());
            SDL_SetRenderDrawColor(renderer_, 140, 140, 160, 255);
            float y = end + 10.0f;
            if (ap_edit_ >= 0) {
                y = centered(y, "Type on the keyboard. Enter: done   Tab: next field");
                centered(y, "Ctrl+V: paste");
            } else {
                y = centered(y, "e.g. archipelago.gg:38281. Without ws:// or wss://, a secure");
                y = centered(y, "connection is tried first. Default port: 38281.");
                if (!net::tls_available()) {
                    SDL_SetRenderDrawColor(renderer_, 255, 170, 90, 255);
                    centered(y + 4.0f, "This build has no TLS: plain ws:// only");
                }
            }
            break;
        }
        case Screen::ApWorking: {
            SDL_SetRenderDrawColor(renderer_, 230, 230, 240, 255);
            const int dots = int(SDL_GetTicks() / 400 % 4);
            float y = centered(vh * 0.52f, "Connecting to " + trim_copy(ap_server_) + std::string(size_t(dots), '.') +
                                                std::string(size_t(3 - dots), ' '));
            SDL_SetRenderDrawColor(renderer_, 150, 150, 170, 255);
            centered(y + 8.0f, "B: cancel");
            break;
        }
        case Screen::ApSeed: {
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            float y = centered(heading_y, "New Game: the room's QuadM seed") + 6.0f;
            SDL_SetRenderDrawColor(renderer_, 210, 210, 220, 255);
            const Mode mode = ap_got_.seed["mode"].as_string() == "shared_majors" ? Mode::SharedMajors
                                                                                   : Mode::MultiWorldPool;
            y = centered(y, "Slot " + trim_copy(ap_slot_) + " (player " + std::to_string(ap_got_.slot) + ")");
            y = centered(y, "Room " + ap_got_.seed_name);
            y = centered(y, std::string("Mode: ") + mode_label(mode));
            for (const auto &g : g_slots) {
                const Json &r = ap_got_.seed["games"][g.tag]["randomized"];
                if (r.is_bool() && r.as_bool()) y = centered(y, ap_game_line(g));
            }
            list(y + 8.0f, screen_choices());
            break;
        }
        case Screen::ApJoin: {
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            SeedRecord r;
            record_for(load_slot_, r);
            float y = centered(heading_y, std::string(ap_join_starting_ ? "New Game" : "Load Game") +
                                              ": joining the Archipelago room");
            SDL_SetRenderDrawColor(renderer_, 140, 140, 160, 255);
            y = centered(y + 2.0f, r.ap_slot + " at " + r.ap_server);
            const auto st = ap_session_ ? ap_session_->status() : ap::Session::Status();
            const bool failed = !ap_session_ || st.state == ap::Session::Status::Failed;
            if (failed) SDL_SetRenderDrawColor(renderer_, 255, 170, 90, 255);
            else SDL_SetRenderDrawColor(renderer_, 230, 230, 240, 255);
            const int dots = int(SDL_GetTicks() / 400 % 4);
            const std::string line = !ap_session_ ? "Not connected"
                                     : st.state == ap::Session::Status::Connecting
                                         ? "Connecting" + std::string(size_t(dots), '.') + std::string(size_t(3 - dots), ' ')
                                         : ap_status_line();
            y = centered(y + 6.0f, line);
            list(y + 8.0f, screen_choices());
            break;
        }
        case Screen::NewMode:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, "New Game: choose a mode") + 6.0f, screen_choices(), true);
            break;
        case Screen::NewRegionHints:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, "Item hints") + 6.0f, screen_choices(), true);
            break;
        case Screen::NewGames:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, std::string("New Game (") + mode_label(new_mode_) + "): choose the games") + 6.0f,
                 screen_choices());
            break;
        case Screen::NewLogic:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, g_slots[logic_game_].id == GameId::M3 ? sm_setup_.heading() :
                                   std::string("New Game: ") + short_name(g_slots[logic_game_].id) + "'s logic") + 6.0f,
                 screen_choices(), true);
            break;
        case Screen::NewRelease:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, "New Game: when you finish a game") + 6.0f, screen_choices(), true);
            break;
        case Screen::NewMorph: {
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            const float top = centered(heading_y, new_mode_ == Mode::SharedMajors
                                                      ? "New Game: where Morph Ball goes (one copy for every game)"
                                                      : "New Game: Zero Mission's Morph Ball") + 6.0f;
            list(top, screen_choices(), true);
            break;
        }
        case Screen::NewFreed:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, "New Game: checks left by the extra copies of shared items") + 6.0f, screen_choices(),
                 true);
            break;
        case Screen::NewSlot:
        case Screen::LoadSlot:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, screen_ == Screen::NewSlot ? "New Game: choose a slot" : "Load Game: choose a slot") +
                     6.0f,
                 screen_choices(), false, true);
            break;
        case Screen::ConfirmRestart: {
            SDL_SetRenderDrawColor(renderer_, 255, 170, 90, 255);
            SeedRecord rec;
            const bool seeded = record_for(load_slot_, rec) && rec.any_randomized();
            float y = centered(heading_y, "Restart slot " + std::to_string(load_slot_) + " (" + mode_label(rec.mode) +
                                               ")? This clears its saves and recorded progress.");
            y = centered(y, seeded ? "The seed stays: the same items in the same places, from the start."
                                   : "The slot stays " + std::string(mode_label(rec.mode)) + ".");
            list(y + 8.0f, screen_choices());
            break;
        }
        case Screen::ConfirmErase: {
            SDL_SetRenderDrawColor(renderer_, 255, 170, 90, 255);
            float y = centered(heading_y, "Slot " + std::to_string(load_slot_) + " progress: " + slot_progress(load_slot_));
            y = centered(y, "Overwrite it? This erases file " + std::to_string(load_slot_) + " in all four games.");
            list(y + 8.0f, screen_choices());
            break;
        }
        case Screen::RefreshMaps: {
            SDL_SetRenderDrawColor(renderer_, 200, 200, 220, 255);
            float y = centered(heading_y, "Refresh SM map pools");
            y = centered(y + 6, refresh_estimate_);
            y = centered(y, "Slower GPUs can take longer.");
            y = centered(y, "NVIDIA GPU and Docker or native setup.");
            y = centered(y, "First setup downloads several GB.");
            list(y + 8, screen_choices(), true);
            break;
        }
        case Screen::InstallAm2r:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, "Install AM2R: which versions") + 6.0f, screen_choices(), true);
            break;
        case Screen::Generating: {
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            const float y = centered(heading_y, "New Game: Slot " + std::to_string(load_slot_));
            const size_t dots = 1 + ((SDL_GetTicks() - seed_started_) / 350) % 3;
            const std::string label = new_ap_ ? "Preparing Archipelago seed" : "Seed generation in progress";
            centered(y + 8.0f, label + std::string(dots, '.') + std::string(3 - dots, ' '));
            break;
        }
        case Screen::Working: {
            SDL_SetRenderDrawColor(renderer_, 230, 230, 240, 255);
            const int dots = int(SDL_GetTicks() / 400 % 4);
            float y = centered(vh * 0.52f, tool_title_ + std::string(size_t(dots), '.') + std::string(size_t(3 - dots), ' '));
            SDL_SetRenderDrawColor(renderer_, 150, 150, 170, 255);
            centered(y + 8.0f, tool_line_);
            break;
        }
        case Screen::Options:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, "Options") + 6.0f, screen_choices());
            break;
        case Screen::Controls:
        case Screen::Bind: {
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            float y = centered(6.0f, "Controls (QuadM, SM, ZM, Fusion)");
            const auto names = input_.controller_names();
            SDL_SetRenderDrawColor(renderer_, 140, 140, 160, 255);
            y = centered(y, names.empty() ? std::string("no controller: keyboard only")
                                                       : "controller: " + names.front() +
                                                             (names.size() > 1 ? " (+" + std::to_string(names.size() - 1) + ")" : ""));
            const auto c = screen_ == Screen::Bind ? [&] {
                const auto saved = screen_;
                screen_ = Screen::Controls;   // same list, drawn under the prompt
                auto list_c = screen_choices();
                screen_ = saved;
                return list_c;
            }() : screen_choices();
            SDL_SetRenderDrawColor(renderer_, 120, 120, 135, 255);   // the two columns' names
            SDL_RenderDebugText(renderer_, 8.0f + 10.0f * 8.0f, y + 2.0f, "key");
            SDL_RenderDebugText(renderer_, vw - 8.0f - 10.0f * 8.0f, y + 2.0f, "controller");
            const float end = list(y + 14.0f, c);
            if (screen_ == Screen::Bind) {
                const float y = end + 4.0f;
                SDL_SetRenderDrawColor(renderer_, 255, 200, 64, 255);
                std::string name;
                for (const auto &b : console_buttons())
                    if (b.id == bind_target_) name = b.name;
                centered(y, "Press a button, or a key, for " + name + "   (Esc: cancel)");
            }
            break;
        }
        case Screen::LoadGame:
            SDL_SetRenderDrawColor(renderer_, 180, 180, 200, 255);
            list(centered(heading_y, "Slot " + std::to_string(load_slot_) +
                                         (starting_ ? ": choose a game to start in" : ": choose a game to resume")) +
                     6.0f,
                 screen_choices());
            break;
        default:
            break;
        }
        SDL_SetRenderDrawColor(renderer_, 120, 120, 135, 255);
        const float footer_y = vh - (screen_ == Screen::Main ? 23.0f : 12.0f);
        centered(footer_y, (screen_ == Screen::Working || screen_ == Screen::Generating) ? "Please wait"
                             : screen_ == Screen::Title ? "Enter / Start"
                             : screen_ == Screen::Bind ? "Binding an input another button has swaps the two"
                             : setup_selectors() ? "L/R: change  A/Enter: next  B: back"
                                                        : "A/Start: select   B: back");
        if (screen_ == Screen::Main) {
            const std::string release = "v" + version_;
            SDL_RenderDebugText(renderer_, vw - 6.0f - float(release.size()) * 8.0f, vh - 11.0f, release.c_str());
        }
        // A message above the footer, growing upward when it wraps, so it never covers it.
        const std::string &message = status_.empty() ? notice_ : status_;
        if (!message.empty()) {
            const size_t width = size_t(std::max(10.0f, vw * 0.94f / 8.0f));   // as centered() wraps
            int lines = 1;
            for (std::string rest = message; rest.size() > width; ++lines) {
                size_t cut = rest.rfind(' ', width);
                if (cut == std::string::npos || cut == 0) cut = width;
                rest.erase(0, cut);
                while (!rest.empty() && rest.front() == ' ') rest.erase(0, 1);
            }
            if (status_.empty()) SDL_SetRenderDrawColor(renderer_, 120, 230, 140, 255);
            else SDL_SetRenderDrawColor(renderer_, 255, 96, 96, 255);
            centered(footer_y - 12.0f * float(lines), message);
        }
        SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
    }

    // --- credits roll (data/credits/credits.txt; the user, 2026-11-20) --------------------------------
    // The title banner leads the roll over the starfield.
    // The file: "= " a section (METROID FUSION), "- " a source, "~ " a role within it,
    // "# " a comment, any other line a name; blank lines are space.
    struct CreditLine {
        char kind;   // '=', '-', '~', 'n' (name), ' ' (blank)
        std::string text;
    };
    std::vector<CreditLine> credits_;
    std::string credits_clear_time_;  // present only for a seed's ending
    uint64_t credits_start_ = 0;      // SDL_GetTicks when Credits was chosen
    double credits_scroll_ = 0.0;     // view pixels scrolled so far
    uint64_t credits_last_ = 0;       // ticks at the last frame drawn
    bool credits_fast_ = false;
    float credits_height_ = 0.0f;
    float credits_vh_ = 0.0f;
    static constexpr uint64_t kCreditsFade = 900;
    static constexpr uint64_t kClearBlackMs = 3000, kClearStarFadeMs = 3000;
    static constexpr double kCreditsSpeed = 22.0;  // view pixels a second (x5 while A is held)

    // The debug font is ASCII: accented Latin letters lose their accent (Torbjorn, Andreas).
    static std::string ascii_fold(const std::string &s) {
        static const std::pair<const char *, const char *> map[] = {
            {"á", "a"}, {"à", "a"}, {"â", "a"}, {"ä", "a"}, {"ã", "a"}, {"å", "a"}, {"æ", "ae"}, {"ç", "c"},
            {"é", "e"}, {"è", "e"}, {"ê", "e"}, {"ë", "e"}, {"í", "i"}, {"ì", "i"}, {"î", "i"}, {"ï", "i"},
            {"ñ", "n"}, {"ó", "o"}, {"ò", "o"}, {"ô", "o"}, {"ö", "o"}, {"õ", "o"}, {"ø", "o"}, {"ú", "u"},
            {"ù", "u"}, {"û", "u"}, {"ü", "u"}, {"ý", "y"}, {"ß", "ss"}, {"Á", "A"}, {"À", "A"}, {"Ä", "A"},
            {"Å", "A"}, {"Æ", "AE"}, {"Ç", "C"}, {"É", "E"}, {"Í", "I"}, {"Ñ", "N"}, {"Ó", "O"}, {"Ö", "O"},
            {"Ø", "O"}, {"Ú", "U"}, {"Ü", "U"}};
        std::string out;
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = static_cast<unsigned char>(s[i]);
            if (c < 0x80) {
                out += s[i++];
                continue;
            }
            bool done = false;
            for (const auto &[from, to] : map) {
                const size_t n = std::strlen(from);
                if (s.compare(i, n, from) == 0) {
                    out += to;
                    i += n;
                    done = true;
                    break;
                }
            }
            if (done) continue;
            out += '?';   // another character: skip its UTF-8 bytes
            ++i;
            while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0) == 0x80) ++i;
        }
        return out;
    }

    // Load data/credits/credits.txt and start the roll.
    void open_credits(bool seed_clear = false) {
        credits_clear_time_.clear();
        if (seed_clear) {
            const unsigned long long seconds = ledger_.play_ms() / 1000;
            char time[80];
            std::snprintf(time, sizeof time, "%s  %02llu:%02llu:%02llu",
                          ledger_.partial_time() ? "Time tracked since update" : "Clear time",
                          seconds / 3600, seconds / 60 % 60, seconds % 60);
            credits_clear_time_ = time;
        }
        credits_.clear();
        const fs::path file = fs::path(dirs_.logic).parent_path() / "credits" / "credits.txt";
        std::ifstream f(file);
        if (!f) {
            status_ = "Can't read " + file.string();
            if (seed_clear) {
                screen_ = Screen::MissionComplete;
                credits_start_ = SDL_GetTicks();
            }
            return;
        }
        for (std::string line; std::getline(f, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.rfind("# ", 0) == 0 || line == "#") continue;
            if (line.empty()) credits_.push_back({' ', ""});
            else if (line.size() > 2 && line[1] == ' ' && (line[0] == '=' || line[0] == '-' || line[0] == '~'))
                credits_.push_back({line[0], ascii_fold(line.substr(2))});
            else credits_.push_back({'n', ascii_fold(line)});
        }
        screen_ = Screen::Credits;
        screen_cursor_ = 4;
        status_.clear();
        if (seed_clear) update_title_music();
        credits_start_ = SDL_GetTicks();
        // The seed ending plays music during the black screen and star fade. Anchor the
        // first scroll interval to the end of that intro so the banner enters from the bottom.
        credits_last_ = credits_start_ + (seed_clear ? kClearBlackMs + kClearStarFadeMs : 0);
        credits_scroll_ = 0.0;
        credits_fast_ = false;
        credits_height_ = 0.0f;
    }

    // The last line has left the screen.
    bool credits_done() const {
        return credits_height_ > 0.0f && credits_scroll_ > double(credits_height_ + credits_vh_ + 24.0f);
    }

    // How many lines centered() wraps `t` onto at text size `size` in a view `vw` wide.
    static int wrapped_lines(const std::string &t, float size, float vw) {
        const size_t width = size_t(std::max(10.0f, (vw / size) * 0.94f / 8.0f));
        std::string rest = t;
        int n = 0;
        while (true) {
            ++n;
            if (rest.size() <= width) break;
            size_t cut = rest.rfind(' ', width);
            if (cut == std::string::npos || cut == 0) cut = width;
            rest.erase(0, cut);
            while (!rest.empty() && rest.front() == ' ') rest.erase(0, 1);
            if (rest.empty()) break;
        }
        return n;
    }

    // `t` broken at spaces into lines of at most `width` characters (a word longer than that is cut).
    static std::vector<std::string> wrap_to(const std::string &t, size_t width) {
        width = std::max<size_t>(width, 8);
        std::vector<std::string> out;
        std::string rest = t;
        while (rest.size() > width) {
            size_t cut = rest.rfind(' ', width);
            if (cut == std::string::npos || cut == 0) cut = width;
            out.push_back(rest.substr(0, cut));
            rest.erase(0, cut);
            while (!rest.empty() && rest.front() == ' ') rest.erase(0, 1);
        }
        if (!rest.empty() || out.empty()) out.push_back(rest);
        return out;
    }

    // The title screens' fixed starfield (the render scale already set).
    void draw_stars(float vw, float vh, float brightness = 1.0f) {
        uint32_t seed = 12345;
        auto rnd = [&seed] { seed = seed * 1103515245u + 12345u; return (seed >> 8) & 0xFFFF; };
        for (int i = 0; i < 120; ++i) {
            const float x = float(rnd() % 1000) / 1000.0f * vw, y = float(rnd() % 1000) / 1000.0f * vh;
            const uint8_t b = uint8_t(float(80 + rnd() % 160) * brightness);
            SDL_SetRenderDrawColor(renderer_, b, b, b, 255);
            SDL_RenderPoint(renderer_, x, y);
        }
    }

    template <typename Centered>
    void draw_banner(float vw, float y, bool big, Centered &centered) {
        constexpr SDL_Color bars[] = {{220, 120, 40, 255}, {80, 200, 90, 255}, {200, 60, 70, 255}, {70, 140, 230, 255}};
        const float bw = big ? 20.0f : 10.0f, gap = big ? 6.0f : 4.0f, bx = (vw - (4 * bw + 3 * gap)) / 2.0f;
        for (int i = 0; i < 4; ++i) {
            SDL_SetRenderDrawColor(renderer_, bars[i].r, bars[i].g, bars[i].b, 255);
            SDL_FRect r{bx + float(i) * (bw + gap), y, bw, big ? 4.0f : 2.0f};
            SDL_RenderFillRect(renderer_, &r);
        }
        SDL_SetRenderDrawColor(renderer_, 240, 240, 255, 255);
        centered(y + (big ? 10.0f : 6.0f), "QuadM", big ? 4.0f : 2.0f);
    }

    template <typename Centered>
    void draw_credits(int out_w, int out_h, float vh, Centered &centered) {
        const uint64_t now = SDL_GetTicks(), t = now - credits_start_;
        const float scale = ui_scale(out_h);
        SDL_SetRenderScale(renderer_, scale, scale);
        const float vw = float(out_w) / scale;
        const bool seed_clear = !credits_clear_time_.empty();
        const uint64_t intro = seed_clear ? kClearBlackMs + kClearStarFadeMs : 0;
        if (t < intro) {
            if (t > kClearBlackMs) draw_stars(vw, vh, float(t - kClearBlackMs) / float(kClearStarFadeMs));
            return;
        }
        draw_stars(vw, vh);
        if (seed_clear || t >= kCreditsFade)
            credits_scroll_ += double(now - credits_last_) / 1000.0 * kCreditsSpeed * (credits_fast_ ? 5.0 : 1.0);
        credits_last_ = now;
        credits_vh_ = vh;
        const float top = vh - float(credits_scroll_);
        const float banner_y = seed_clear ? top : top - vh * 0.6f;
        float y = banner_y + vh * 0.6f;   // keep the first credit the same distance behind the banner
        if (banner_y > -50.0f) draw_banner(vw, banner_y, true, centered);
        for (const auto &l : credits_) {
            // off-screen lines only advance y (centered() would draw them)
            // a long line (the special thanks) wraps onto more, as centered() wraps it
            const float lines = float(wrapped_lines(l.text, l.kind == '=' ? 2.0f : 1.0f, vw));
            const float h = l.kind == '=' ? 24.0f * lines + 10.0f : l.kind == ' ' ? 12.0f
                          : l.kind == '-' ? 12.0f * lines + 6.0f : 12.0f * lines;
            if (y + h < -40.0f || y > vh + 10.0f) {
                y += h;
                continue;
            }
            switch (l.kind) {
            case '=':
                SDL_SetRenderDrawColor(renderer_, 240, 240, 255, 255);
                centered(y + 6.0f, l.text, 2.0f);
                break;
            case '-':
                SDL_SetRenderDrawColor(renderer_, 255, 200, 64, 255);
                centered(y + 4.0f, l.text);
                break;
            case '~':
                SDL_SetRenderDrawColor(renderer_, 140, 170, 220, 255);
                centered(y, l.text);
                break;
            case 'n':
                SDL_SetRenderDrawColor(renderer_, 215, 215, 225, 255);
                centered(y, l.text);
                break;
            default:
                break;
            }
            y += h;
        }
        credits_height_ = y - top;
        if (t - intro < kCreditsFade + 6000) {   // the controls, briefly, then the names alone
            SDL_SetRenderDrawColor(renderer_, 90, 90, 105, 255);
            if (seed_clear) centered(4.0f, "B: skip   hold A: faster");
            else centered(vh - 12.0f, "B: back   hold A: faster");
        }
    }

    // Shown over an emulated game while the window is in the background (DECISIONS.md #27).
    void draw_paused(int out_w, int out_h) {
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 140);
        SDL_FRect full{0, 0, float(out_w), float(out_h)};
        SDL_RenderFillRect(renderer_, &full);
        const float scale = ui_scale(out_h);
        SDL_SetRenderScale(renderer_, scale, scale);
        const char *t = "Paused";
        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
        SDL_RenderDebugText(renderer_, (float(out_w) / scale - 8.0f * float(std::strlen(t))) / 2.0f,
                            float(out_h) / scale / 2.0f - 4.0f, t);
        SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
    }

    // --- controls (Options > Controls, DECISIONS.md #26) -----------------------------------------
    fs::path input_config_path() const { return save_dir_.parent_path() / "input.cfg"; }

    void save_bindings(const std::string &what) {
        std::string err;
        status_ = input_.save(input_config_path().string(), err) ? what : err;
        std::fprintf(stderr, "controls: %s\n", status_.c_str());
    }

    // Screen::Bind: the next fresh press becomes bind_target_'s key or controller input. An input
    // another button already has is swapped onto that button, so nothing is left unbound.
    void bind_event(const SDL_Event &e) {
        auto back_to_list = [&] {
            screen_ = Screen::Controls;
            screen_cursor_ = bind_row_;
            ignore_until_released_ = true;   // the press that bound it is still held
        };
        if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && e.key.scancode == SDL_SCANCODE_ESCAPE) {
            status_ = "unchanged";
            back_to_list();
            return;
        }
        if (SDL_GetTicks() - bind_started_ < 250) return;   // the press that opened it
        SDL_Scancode key;
        PadInput pad;
        if (!input_.capture(e, key, pad)) return;
        ButtonBinding &target = input_.bindings[bind_target_];
        std::string target_name, swapped;
        for (const auto &b : console_buttons()) {
            if (b.id == bind_target_) {
                target_name = b.name;
                continue;
            }
            ButtonBinding &other = input_.bindings[b.id];
            if (key != SDL_SCANCODE_UNKNOWN && other.key == key) {
                other.key = target.key;
                swapped = b.name;
            }
            if (pad.kind != PadInput::Kind::None && other.pad == pad) {
                other.pad = target.pad;
                swapped = b.name;
            }
        }
        std::string what;
        if (key != SDL_SCANCODE_UNKNOWN) {
            target.key = key;
            what = std::string("key ") + SDL_GetScancodeName(key);
        } else {
            target.pad = pad;
            what = pad.label();
        }
        save_bindings(target_name + ": " + what + (swapped.empty() ? "" : " (swapped with " + swapped + ")"));
        back_to_list();
    }

    // Input viewer: wireframes of a SNES controller and a first-generation GBA; each console
    // button lights up while pressed (through the bindings). The GBA has no X or Y.
    template <typename Centered>
    void draw_controller_test(float vw, float vh, Centered &centered) {
        auto on = [&](unsigned id) { return now_[id]; };
        const SDL_Color line{170, 175, 195, 255}, lit{255, 200, 64, 255}, label{230, 230, 240, 255};
        auto color = [&](SDL_Color c) { SDL_SetRenderDrawColor(renderer_, c.r, c.g, c.b, c.a); };
        auto rect = [&](float x, float y, float w, float h, bool fill) {
            SDL_FRect r{x, y, w, h};
            if (fill) SDL_RenderFillRect(renderer_, &r);
            else SDL_RenderRect(renderer_, &r);
        };
        // A circle, outline or filled (a triangle fan).
        auto circle = [&](float cx, float cy, float r, bool fill, float from = 0.0f, float to = 6.2831853f) {
            const int n = 32;
            if (fill) {
                std::vector<SDL_Vertex> v;
                SDL_FColor c;
                SDL_GetRenderDrawColorFloat(renderer_, &c.r, &c.g, &c.b, &c.a);
                for (int i = 0; i < n; ++i) {
                    const float a0 = from + (to - from) * float(i) / float(n);
                    const float a1 = from + (to - from) * float(i + 1) / float(n);
                    v.push_back({{cx, cy}, c, {0, 0}});
                    v.push_back({{cx + r * std::cos(a0), cy + r * std::sin(a0)}, c, {0, 0}});
                    v.push_back({{cx + r * std::cos(a1), cy + r * std::sin(a1)}, c, {0, 0}});
                }
                SDL_RenderGeometry(renderer_, nullptr, v.data(), int(v.size()), nullptr, 0);
            } else {
                std::vector<SDL_FPoint> pts;
                for (int i = 0; i <= n; ++i) {
                    const float a = from + (to - from) * float(i) / float(n);
                    pts.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
                }
                SDL_RenderLines(renderer_, pts.data(), int(pts.size()));
            }
        };
        auto text = [&](float cx, float cy, const char *t) {
            color(label);
            SDL_RenderDebugText(renderer_, cx - 4.0f * float(std::strlen(t)), cy - 4.0f, t);
        };
        // A button: lit (filled) while pressed, outlined otherwise.
        auto round_button = [&](float cx, float cy, float r, unsigned id, const char *name) {
            color(on(id) ? lit : line);
            circle(cx, cy, r, on(id));
            if (!on(id)) text(cx, cy, name);
        };
        auto rect_button = [&](float x, float y, float w, float h, unsigned id) {
            color(on(id) ? lit : line);
            rect(x, y, w, h, on(id));
        };
        auto dpad = [&](float cx, float cy, float arm) {   // a cross of three-by-three cells
            const float a = arm;
            color(line);
            rect(cx - a / 2, cy - a / 2, a, a, false);
            rect_button(cx - a / 2, cy - a * 1.5f, a, a, RETRO_DEVICE_ID_JOYPAD_UP);
            rect_button(cx - a / 2, cy + a / 2, a, a, RETRO_DEVICE_ID_JOYPAD_DOWN);
            rect_button(cx - a * 1.5f, cy - a / 2, a, a, RETRO_DEVICE_ID_JOYPAD_LEFT);
            rect_button(cx + a / 2, cy - a / 2, a, a, RETRO_DEVICE_ID_JOYPAD_RIGHT);
        };

        color({180, 180, 200, 255});
        float ty = centered(vh * 0.04f, "Controller test");
        centered(ty, "Press buttons to light them up. The GBA has no X or Y.");

        // --- SNES controller: a "dog bone" body, two round ends joined by a bar ---------------------
        // Sized for a 480-wide view; scaled to this one (text stays its own size).
        const float k = std::min(1.0f, vw / 400.0f);
        auto S = [k](float v) { return v * k; };
        const float sx = vw * 0.27f, sy = vh * 0.47f, end_r = S(36.0f), half = S(46.0f);
        color(line);
        circle(sx - half, sy, end_r, false, 1.5707963f, 4.712389f);           // left end
        circle(sx + half, sy, end_r, false, -1.5707963f, 1.5707963f);         // right end
        SDL_RenderLine(renderer_, sx - half, sy - end_r, sx + half, sy - end_r);
        SDL_RenderLine(renderer_, sx - half, sy + end_r, sx + half, sy + end_r);
        rect_button(sx - half - S(30.0f), sy - end_r - S(7.0f), S(40.0f), S(6.0f), RETRO_DEVICE_ID_JOYPAD_L);
        rect_button(sx + half - S(10.0f), sy - end_r - S(7.0f), S(40.0f), S(6.0f), RETRO_DEVICE_ID_JOYPAD_R);
        dpad(sx - half, sy, S(11.0f));
        rect_button(sx - S(17.0f), sy + S(6.0f), S(13.0f), S(5.0f), RETRO_DEVICE_ID_JOYPAD_SELECT);
        rect_button(sx + S(4.0f), sy + S(6.0f), S(13.0f), S(5.0f), RETRO_DEVICE_ID_JOYPAD_START);
        const float fx = sx + half, fy = sy, fd = S(15.0f), fr = S(7.5f);
        round_button(fx, fy - fd, fr, RETRO_DEVICE_ID_JOYPAD_X, "X");
        round_button(fx + fd, fy, fr, RETRO_DEVICE_ID_JOYPAD_A, "A");
        round_button(fx, fy + fd, fr, RETRO_DEVICE_ID_JOYPAD_B, "B");
        round_button(fx - fd, fy, fr, RETRO_DEVICE_ID_JOYPAD_Y, "Y");
        color(label);
        SDL_RenderDebugText(renderer_, sx - 4.0f * 4, sy + end_r + S(10.0f), "SNES");

        // --- Game Boy Advance (first generation): wide body, screen in the middle ------------------
        const float gx = vw * 0.73f, gy = vh * 0.47f, g_end = S(40.0f), g_half = S(52.0f);
        color(line);
        circle(gx - g_half, gy, g_end, false, 1.5707963f, 4.712389f);
        circle(gx + g_half, gy, g_end, false, -1.5707963f, 1.5707963f);
        SDL_RenderLine(renderer_, gx - g_half, gy - g_end, gx + g_half, gy - g_end);
        SDL_RenderLine(renderer_, gx - g_half, gy + g_end, gx + g_half, gy + g_end);
        rect(gx - S(36.0f), gy - S(26.0f), S(72.0f), S(48.0f), false);                      // the screen
        rect_button(gx - g_half - S(30.0f), gy - g_end - S(7.0f), S(40.0f), S(6.0f), RETRO_DEVICE_ID_JOYPAD_L);
        rect_button(gx + g_half - S(10.0f), gy - g_end - S(7.0f), S(40.0f), S(6.0f), RETRO_DEVICE_ID_JOYPAD_R);
        dpad(gx - g_half - S(10.0f), gy - S(8.0f), S(10.0f));
        round_button(gx - g_half - S(18.0f), gy + S(20.0f), S(3.5f), RETRO_DEVICE_ID_JOYPAD_START, "");
        round_button(gx - g_half - S(18.0f), gy + S(30.0f), S(3.5f), RETRO_DEVICE_ID_JOYPAD_SELECT, "");
        round_button(gx + g_half + S(16.0f), gy - S(14.0f), S(8.0f), RETRO_DEVICE_ID_JOYPAD_A, "A");
        round_button(gx + g_half + S(1.0f), gy + S(2.0f), S(8.0f), RETRO_DEVICE_ID_JOYPAD_B, "B");
        color(label);
        SDL_RenderDebugText(renderer_, gx - 4.0f * 3, gy + g_end + S(10.0f), "GBA");

        // Which console buttons are down right now, by name (also covers X and Y for the GBA).
        std::string down;
        for (const auto &b : console_buttons())
            if (on(b.id)) down += std::string(down.empty() ? "" : "  ") + b.name;
        color(down.empty() ? SDL_Color{120, 120, 135, 255} : lit);
        centered(vh * 0.80f, down.empty() ? std::string("(nothing pressed)") : down);
        color({120, 120, 135, 255});
        centered(vh - 12.0f, "Esc, or Start+Select 2 s: back");
    }

    // --- AM2R (separate program) ---------------------------------------------------------------
    void poll_external() {
        const uint64_t now = SDL_GetTicks();
        if (am2r_mw_) {   // vanilla (Community Updates) has no link
            const auto st = link_.status();
            if (st.connected) link_seen_ = true;
            const bool new_clear = st.game_completed && !ledger_.finished("m2");
            if (am2r_delivery_ && (now >= am2r_next_delivery_ || new_clear)) {
                am2r_next_delivery_ = now + 1000;
                am2r_delivery_tick(&st.checked);
                if (am2r_dna_active_ && am2r_dna_check_count_ != ledger_.checks().size()) publish_am2r_dna();
            }
            if (new_clear && game_finished("m2")) return;
            const bool link_error = !st.last_error.empty() && st.last_error != "game not listening yet";
            std::string link_state;
            if (!st.connected) link_state = "not connected: " + st.last_error;
            else if (link_error) link_state = st.last_error;
            else link_state = st.seed_received ? "connected, placement sent" : "connected";
            if (link_state != last_link_state_) {   // console log for diagnosing connection problems
                if (terminal::verbose || link_error) std::fprintf(stderr, "AM2R link: %s\n", link_state.c_str());
                last_link_state_ = link_state;
            }
        } else if (!am2r_finish_file_.empty() && now >= am2r_next_finish_poll_) {
            am2r_next_finish_poll_ = now + 100;
            const fs::path marker = fs::path(am2r_data_dir_) / am2r_finish_file_;
            if (std::ifstream(marker).get() == '1' && game_finished("m2")) {
                std::error_code ec;
                fs::remove(marker, ec);
                am2r_finish_file_.clear();
                return;
            }
        }
        if (!process_.running()) {
            terminal::detail("AM2R exited\n");
            close_am2r();
            current_ = nullptr;
            prompt_open_ = false;
            open_menu();
            return;
        }
        if (now < am2r_place_until_ && now >= am2r_next_place_) {   // match the hub's window
            SDL_Window *w = SDL_GetRenderWindow(renderer_);
            SDL_GetWindowPosition(w, &am2r_rect_.x, &am2r_rect_.y);   // where the hub is now
            SDL_GetWindowSize(w, &am2r_rect_.w, &am2r_rect_.h);
            process_.center_window(am2r_rect_.x, am2r_rect_.y, am2r_rect_.w, am2r_rect_.h);
            am2r_next_place_ = now + 250;
            follow_valid_ = false;
        } else if (now >= am2r_place_until_ && now >= next_follow_) {
            next_follow_ = now + 50;
            follow_windows();
        }
        if (am2r_unmute_pending_ && now >= am2r_unmute_at_) {
            // Done once a stream of the game was found (and unmuted), or after ~10 tries.
            if (process_.set_muted(false) || now > am2r_unmute_at_ + 10000) am2r_unmute_pending_ = false;
            else am2r_unmute_at_ = now + 1000;
        }
        am2r::SaveInfo info;
        int slot = 0;
        if (save_watch_.poll(SDL_GetTicks(), info, slot)) {
            last_save_ = info;
            last_save_slot_ = slot;
            am2r_file_ = slot;
            if (am2r_slot_ > 0) {   // copy it back to the QuadM slot's own AM2R save
                std::string err;
                if (!am2r::capture_slot_save(am2r_save_dir_, slot, am2r_store(am2r_slot_, am2r_mw_).string(), err))
                    std::fprintf(stderr, "AM2R: %s\n", err.c_str());
            }
            if (terminal::verbose || !info.ok)
                std::fprintf(stderr, "AM2R: saved in slot %d at save point %d%s%s\n", slot, info.save_point,
                             info.ok ? "" : (" (" + info.error + ")").c_str(),
                             info.new_file ? " (new file: a new game starting, no travel)" : "");
            // A new game writes its file right away (at the ship): that isn't the player saving.
            if (info.ok && !info.new_file && save_offers_travel(travel_now(), info.save_point == am2r::kShipSavePoint)) {
                open_prompt();
            }
        }
    }

    // While AM2R runs the hub window is hidden, except to show the connect hint (until the game
    // first connects), the travel prompt, or the menu.
    void update_visibility() {
        const bool want = !external_running() || !link_seen_ || menu_open_ || prompt_open_;
        SDL_Window *w = SDL_GetRenderWindow(renderer_);
        if (want != window_shown_) {
            if (want) {
                SDL_ShowWindow(w);
                // Some X11 window managers re-size a window that is shown again; keep ours.
                int cw = 0, ch = 0;
                SDL_GetWindowSize(w, &cw, &ch);
                if (hub_w_ > 0 && (cw != hub_w_ || ch != hub_h_)) {
                    terminal::detail("hub window came back %dx%d; restoring %dx%d\n", cw, ch, hub_w_, hub_h_);
                    SDL_SetWindowSize(w, hub_w_, hub_h_);
                }
                raise_tries_ = 20;   // keep asking for focus for ~2 s (every 100 ms) until we have it
                next_raise_ = 0;
            } else {
                SDL_HideWindow(w);
                raise_tries_ = 0;
            }
            window_shown_ = want;
        }
        // Windows may refuse focus to a background process (AM2R had it, or the hub was started
        // from a launcher or console that kept it): retry until we get it.
        if (window_shown_ && raise_tries_ > 0 && (external_running() || starting_up_ || menu_open_ || screen_ == Screen::Credits)) {
            const bool focused = (SDL_GetWindowFlags(w) & SDL_WINDOW_INPUT_FOCUS) != 0;
            const uint64_t now = SDL_GetTicks();
            if (focused) {
                raise_tries_ = 0;
                starting_up_ = false;
            } else if (now >= next_raise_) {
                SDL_RaiseWindow(w);
#if defined(_WIN32)
                force_foreground(SDL_GetPointerProperty(SDL_GetWindowProperties(w),
                                                        SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
#else
                force_foreground(reinterpret_cast<void *>(static_cast<uintptr_t>(SDL_GetNumberProperty(
                    SDL_GetWindowProperties(w), SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0))));
#endif
                --raise_tries_;
                next_raise_ = now + 100;
            }
        }
        if (raise_tries_ == 0) starting_up_ = false;   // launch only: after that, as before
    }

    // --- timing --------------------------------------------------------------------------------
    void run_due_frames() {
        uint64_t now = SDL_GetTicksNS();
        owed_ += double(now - last_);
        last_ = now;
        int ran = 0;
        while (owed_ >= frame_ns_ && ran < 4) {   // cap catch-up after stalls
            core_.run_frame();
            owed_ -= frame_ns_;
            ++ran;
            const auto &stations = region_hints_.fusion_stations();
            if (mw_client_ && current_->id == GameId::M4 && !stations.empty()) {
                auto it = stations.find(mw_client_->used_hint_station(core_));
                if (it != stations.end()) print_terminal_hints(it->second);
            }
            if (mw_client_ && ++mw_tick_ % 20 == 0) delivery_tick();
            const bool home = watch_.poll(core_, home_);
            if (watch_.readings().saves_seen != saves_seen_) {   // any in-game save: snapshot it
                saves_seen_ = watch_.readings().saves_seen;
                const bool new_file = snapshot();
                // Offer travel per the slot's travel mode (Realistic: only at home). Starting a new
                // game (Zero Mission writes its file right away) is not the player saving; in Super
                // Metroid the first station save creates the file, so this is per game.
                if (new_file && home_.new_game_writes_file) {
                    terminal::detail("%s: file %d created (a new game starting): no travel\n",
                                 game_name(current_->id), active_file_);
                } else if (save_offers_travel(travel_now(), home)) {
                    open_prompt();
                    owed_ = 0;
                }
            }
            const auto &reading = watch_.readings();
            if (reading.ram_ok && is_finish_state(current_->id, reading.state) && game_finished(current_->tag)) break;
            if (prompt_open_) break;
        }
        if (ran == 4) owed_ = 0;
    }

    // Snapshots the save just made. Returns true if it created its file (the file had no data
    // before: a new game starting), which is not a save to offer travel for.
    bool snapshot() {
        if (!current_) return false;
        // Which file the game just saved to: the one whose region of save RAM changed.
        std::vector<uint8_t> now;
        copy_save_ram(now);
        // MapRandomizer records the most recent rotating file at $70:1FEC.
        const int file = maprando_running_ && now.size() > 0x1FED && now[0x1FEC] < kSlots
            ? 1 + now[0x1FEC] : changed_slot(current_->id, sram_copy_.data(), sram_copy_.size(), now.data(), now.size());
        const bool new_file = file && !slot_has_data(current_->id, sram_copy_.data(), sram_copy_.size(), file, maprando_running_);
        if (file) active_file_ = file;
        if (active_file_ < 1) active_file_ = 1;
        sram_copy_ = std::move(now);
        if (opt_.vanilla_saves || !current_) return new_file;
        ResumeState snap;
        // Only the save files identify a MapRandomizer resume. Its global play
        // timer and optional quick saves continue changing after we take it.
        const bool saved = capture_resume(core_, snap, maprando_running_ ? 0x1E10 : SIZE_MAX) &&
                           write_resume(resume_path(*current_, ctx_slot_, active_file_).string(), snap);
        if (saved)
            resume_status_ = "snapshot taken at last save (file " + std::to_string(active_file_) + ")";
        else
            resume_status_ = "snapshot failed (core can't save state?)";
        if (!saved || terminal::verbose)
            std::fprintf(stderr, "%s: %s\n", game_name(current_->id), resume_status_.c_str());
        return new_file;
    }

    // The running core's save RAM, copied (empty when it has none).
    void copy_save_ram(std::vector<uint8_t> &out) const {
        size_t size = 0;
        const uint8_t *p = core_.memory(RETRO_MEMORY_SAVE_RAM, size);
        out.assign(p, p ? p + size : p);
    }

    // The file whose snapshot was written last (1 if none).
    int newest_resume_file(const GameSlot &s) const {
        int best = 1;
        fs::file_time_type best_t{};
        for (int n = 1; n <= kSlots; ++n) {
            std::error_code ec;
            const auto t = fs::last_write_time(resume_path(s, ctx_slot_, n), ec);
            if (!ec && (best_t == fs::file_time_type{} || t > best_t)) {
                best = n;
                best_t = t;
            }
        }
        return best;
    }

    // --- menu ----------------------------------------------------------------------------------
    struct MenuItem {
        enum Kind { Game, Options, Hint, Quit } kind;
        std::string label;
        GameSlot *slot = nullptr;
    };

    // The hub stays open under Options and its submenus so Back returns to the same game session.
    std::vector<MenuItem> menu_items() const {
        std::vector<MenuItem> items;
        for (auto &s : g_slots) {
            if (!slot_plays(s)) continue;   // not in this playthrough (DECISIONS.md #40)
            std::string label = std::string(s.tag) + "  " + game_name(s.id);
            if (s.rom.empty()) label += s.external ? "  (not installed)" : "  (no ROM set)";
            else if (ledger_slot_ && ledger_slot_ == play_slot_ && ledger_.finished(s.tag)) label += "  (cleared)";
            else if (&s == current_) label += "  (running)";
            else if (s.external && am2r_parked_) label += "  (parked)";
            items.push_back({MenuItem::Game, label, &s});
        }
        items.push_back({MenuItem::Options, "Options"});
        if (hint_available())
            items.push_back({MenuItem::Hint, hint_level_ == 0 ? "Hint: next item" : hint_level_ == 1 ? "Hint: show the exact item"
                                                                                                     : "Hint: shown"});
        items.push_back({MenuItem::Quit, "Quit QuadM"});
        return items;
    }

    void toggle_menu() {
        if (menu_open_ && current_) menu_open_ = false;
        else open_menu();
        last_ = SDL_GetTicksNS();   // don't fast-forward after the pause
        owed_ = 0;
    }

    // This frame's RetroPad buttons, keeping last frame's for edge().
    void update_buttons() {
        for (unsigned i = 0; i < kRetroPadButtons; ++i) {
            prev_[i] = now_[i];
            now_[i] = input_.pressed(0, i);
        }
    }
    bool edge(unsigned id) const { return now_[id] && !prev_[id]; }

    bool waiting_for_release() {
        if (ignore_until_released_)
            ignore_until_released_ = std::find(now_.begin(), now_.end(), true) != now_.end();
        return ignore_until_released_;
    }

    // The hub menu's controls: up/down to move, B to close.
    bool menu_input() {
        if (waiting_for_release()) return true;
        auto items = menu_items();
        const int n = int(items.size());
        if (edge(RETRO_DEVICE_ID_JOYPAD_UP)) menu_cursor_ = (menu_cursor_ + n - 1) % n;
        if (edge(RETRO_DEVICE_ID_JOYPAD_DOWN)) menu_cursor_ = (menu_cursor_ + 1) % n;
        if (edge(RETRO_DEVICE_ID_JOYPAD_B) && current_) {
            menu_open_ = false;
            return true;
        }
        if (edge(RETRO_DEVICE_ID_JOYPAD_A) || (edge(RETRO_DEVICE_ID_JOYPAD_START) &&
                                                !now_[RETRO_DEVICE_ID_JOYPAD_SELECT])) {
            const MenuItem &it = items[menu_cursor_];
            if (it.kind == MenuItem::Quit) return false;
            if (it.kind == MenuItem::Options) {
                open_options();
            } else if (it.kind == MenuItem::Hint) {
                show_hint();
            } else if (it.slot == current_) {
                menu_open_ = false;
            } else if (!it.slot->rom.empty()) {
                std::string error;
                if (load(*it.slot, error)) {
                    menu_open_ = false;
                    status_.clear();
                } else {
                    status_ = error;
                    std::fprintf(stderr, "%s\n", error.c_str());
                }
            }
        }
        return true;
    }

    // --- video ---------------------------------------------------------------------------------
    void on_video(const VideoFrame &f) {
        if (!f.data) return;   // dupe: keep last texture
        SDL_PixelFormat fmt = to_sdl(f.format);
        if (!texture_ || tex_w_ != int(f.width) || tex_h_ != int(f.height) || tex_fmt_ != fmt) {
            if (texture_) SDL_DestroyTexture(texture_);
            texture_ = SDL_CreateTexture(renderer_, fmt, SDL_TEXTUREACCESS_STREAMING, f.width, f.height);
            SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_NEAREST);
            tex_w_ = f.width;
            tex_h_ = f.height;
            tex_fmt_ = fmt;
        }
        SDL_UpdateTexture(texture_, nullptr, f.data, int(f.pitch));
    }

    // The render target for the sharp prescale in draw(): w x h, linear when drawn to the window.
    bool prescale_target(int w, int h) {
        if (prescaled_ && pre_w_ == w && pre_h_ == h) return true;
        if (prescaled_) SDL_DestroyTexture(prescaled_);
        prescaled_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        pre_w_ = prescaled_ ? w : 0;
        pre_h_ = prescaled_ ? h : 0;
        if (prescaled_) SDL_SetTextureScaleMode(prescaled_, SDL_SCALEMODE_LINEAR);
        return prescaled_ != nullptr;
    }

    // One frame: a title screen, or the game (scaled to fill the window) with any menu,
    // prompt or overlay on top.
    void draw() {
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
        SDL_RenderClear(renderer_);
        int out_w = 0, out_h = 0;
        SDL_GetCurrentRenderOutputSize(renderer_, &out_w, &out_h);

        if (screen_ != Screen::None) {
            draw_screen(out_w, out_h);
            SDL_RenderPresent(renderer_);
            return;
        }
        if (texture_ && current_) {
            // Fill the window in the game's own shape, sharp (DECISIONS.md #51): Super Metroid at its
            // TV shape (4:3, so it fills a 4:3 window), the GBA games at 3:2 (full width, thin bars).
            // The frame is first enlarged by a whole multiple at least as large as the target
            // (nearest), then smoothed down to the target, so pixels stay crisp and even, with only
            // their edges blended.
            const float aspect = current_->id == GameId::M3 ? 4.0f / 3.0f : float(tex_w_) / float(std::max(1, tex_h_));
            float w = float(out_w), h = w / aspect;
            if (h > float(out_h)) {
                h = float(out_h);
                w = h * aspect;
            }
            SDL_FRect dst{std::floor((float(out_w) - w) / 2.0f), std::floor((float(out_h) - h) / 2.0f), std::round(w),
                          std::round(h)};
            const int k = std::clamp(int(std::ceil(std::max(dst.w / float(std::max(1, tex_w_)),
                                                           dst.h / float(std::max(1, tex_h_))))), 1, 16);
            if (k > 1 && prescale_target(tex_w_ * k, tex_h_ * k)) {
                SDL_SetRenderTarget(renderer_, prescaled_);
                SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
                SDL_RenderTexture(renderer_, texture_, nullptr, nullptr);
                SDL_SetRenderTarget(renderer_, nullptr);
                SDL_RenderTexture(renderer_, prescaled_, nullptr, &dst);
            } else {
                SDL_RenderTexture(renderer_, texture_, nullptr, &dst);
            }
        }

        if (external_running() && !menu_open_ && !prompt_open_) draw_external_status(out_h);
        if (menu_open_) draw_menu(out_w, out_h);
        else if (prompt_open_) draw_prompt(out_w, out_h);
        if (debug_overlay_) draw_debug();
        if (current_ && !external_running() && !focused_ && !menu_open_ && !prompt_open_) draw_paused(out_w, out_h);
        SDL_RenderPresent(renderer_);
    }

    // Placeholder hub menu using SDL's built-in 8x8 debug font (DECISIONS.md #9: no design yet).
    void draw_menu(int out_w, int out_h) {
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 200);
        SDL_FRect full{0, 0, float(out_w), float(out_h)};
        SDL_RenderFillRect(renderer_, &full);

        const float scale = ui_scale(out_h);
        SDL_SetRenderScale(renderer_, scale, scale);
        float x = 16, y = 16;
        const float vw = float(out_w) / scale;   // the menu's width in 8-pixel characters, less margins
        auto chars = [&](float left) { return size_t(std::max(8.0f, (vw - left - 8.0f) / 8.0f)); };
        auto text = [&](float left, const std::string &t) {   // wrapped at the window's right edge
            for (const auto &l : wrap_to(t, chars(left))) {
                SDL_RenderDebugText(renderer_, left, y, l.c_str());
                y += 12;
            }
        };
        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
        SDL_RenderDebugText(renderer_, x, y, "QuadM - hub");
        y += 20;
        auto items = menu_items();
        for (int i = 0; i < int(items.size()); ++i) {
            const bool after_games = i > 0 && items[i - 1].kind == MenuItem::Game && items[i].kind != MenuItem::Game;
            if (after_games || items[i].kind == MenuItem::Quit) y += 12;
            const bool sel = (i == menu_cursor_);
            if (sel) SDL_SetRenderDrawColor(renderer_, 255, 200, 64, 255);
            else SDL_SetRenderDrawColor(renderer_, 200, 200, 200, 255);
            SDL_RenderDebugText(renderer_, x, y, ((sel ? "> " : "  ") + items[i].label).c_str());
            y += 12;
            if (items[i].kind == MenuItem::Hint && hint_level_ > 0) {
                SDL_SetRenderDrawColor(renderer_, 120, 220, 255, 255);
                for (const auto &line : hint_lines_) text(x + 32, line);
            }
        }
        y += 12;
        SDL_SetRenderDrawColor(renderer_, 150, 150, 150, 255);
        text(x, "A/Start: select   B/Esc: back   Esc/F1: menu   F2: debug");
        text(x, "Switching keeps only in-game saves.");
        if (!status_.empty()) {
            y += 4;
            SDL_SetRenderDrawColor(renderer_, 255, 96, 96, 255);
            text(x, status_);
        }
        SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
    }

    void draw_external_status(int out_h) {
        const auto st = link_.status();
        const float scale = ui_scale(out_h);
        SDL_SetRenderScale(renderer_, scale, scale);
        float y = 16;
        auto line = [&](const std::string &t) {
            SDL_RenderDebugText(renderer_, 16, y, t.c_str());
            y += 12;
        };
        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
        line("AM2R is running in its own window.");
        y += 8;
        SDL_SetRenderDrawColor(renderer_, 200, 200, 200, 255);
        if (!am2r_mw_) {
            line("Community Updates 1.5.5 (vanilla).");
        } else if (!st.connected) {
            line("Waiting for AM2R to connect...");
            line("If it doesn't (AM2R installed before QuadM's patch), choose");
            line("  Options > Multiworld > Connect to python client");
            line("in AM2R's main menu, or reinstall: scripts/install-am2r --force.");
        } else {
            line(std::string("Connected") + (st.slot_name.empty() ? "" : " as " + st.slot_name) +
                 (st.seed_received ? ", placement sent." : ", sending placement..."));
        }
        SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
    }

    // --- travel prompt (shown after a save at home) ---------------------------------------
    // The travel prompt always opens on Stay (the user, 2026-11-16): a press meant for the game
    // (mashing through a save message) must never switch games. Travel takes a deliberate move.
    void open_prompt() {
        const int cursor = 1;   // Stay
        raise_tries_ = 20;   // bring the hub forward even if it was already shown (behind AM2R)
        next_raise_ = 0;
        prompt_open_ = true;
        prompt_cursor_ = cursor;
        prompt_armed_ = false;
        prompt_opened_at_ = SDL_GetTicks();
    }

    // The travel prompt's controls.
    void prompt_input() {
        // Ignore the controller until 0.5 s have passed and every button has been released, so a
        // press already in progress (or meant for the game) can't pick an option.
        if (!prompt_armed_) {
            bool any = false;
            for (bool b : now_) any |= b;
            if (any || SDL_GetTicks() - prompt_opened_at_ < 500) return;
            prompt_armed_ = true;
        }
        if (edge(RETRO_DEVICE_ID_JOYPAD_UP) || edge(RETRO_DEVICE_ID_JOYPAD_DOWN))
            prompt_cursor_ = 1 - prompt_cursor_;
        if (edge(RETRO_DEVICE_ID_JOYPAD_B)) prompt_cursor_ = 1, prompt_open_ = false;
        if (edge(RETRO_DEVICE_ID_JOYPAD_A) || edge(RETRO_DEVICE_ID_JOYPAD_START)) {
            prompt_open_ = false;
            if (prompt_cursor_ == 0) {
                if (external_running()) unload();   // parks (or closes) it; it has just saved
                open_menu();
            }
        }
        if (!prompt_open_) {
            last_ = SDL_GetTicksNS();
            owed_ = 0;
        }
    }

    void draw_prompt(int out_w, int out_h) {
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 170);
        SDL_FRect full{0, 0, float(out_w), float(out_h)};
        SDL_RenderFillRect(renderer_, &full);
        const float scale = ui_scale(out_h);
        SDL_SetRenderScale(renderer_, scale, scale);
        float x = 16, y = 16;
        SDL_SetRenderDrawColor(renderer_, 255, 255, 255, 255);
        SDL_RenderDebugText(renderer_, x, y, "Saved at home.");
        y += 20;
        const char *opts[2] = {"Travel (open hub)", "Stay"};
        for (int i = 0; i < 2; ++i) {
            if (i == prompt_cursor_) SDL_SetRenderDrawColor(renderer_, 255, 200, 64, 255);
            else SDL_SetRenderDrawColor(renderer_, 200, 200, 200, 255);
            SDL_RenderDebugText(renderer_, x, y, (std::string(i == prompt_cursor_ ? "> " : "  ") + opts[i]).c_str());
            y += 12;
        }
        SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
    }

    // F2: live readings used to verify each game's home mapping.
    void draw_debug() {
        const auto &r = watch_.readings();
        char buf[160];
        SDL_SetRenderScale(renderer_, 2.0f, 2.0f);
        SDL_SetRenderDrawColor(renderer_, 0, 255, 128, 255);
        float y = 4;
        auto line = [&](const char *t) { SDL_RenderDebugText(renderer_, 4, y, t); y += 10; };
        if (external_running()) {
            const auto st = link_.status();
            if (am2r_mw_)
                std::snprintf(buf, sizeof buf, "m2 multiworld  link:%s  seed:%s  checked %d  items sent %d  done:%s",
                              st.connected ? "up" : "down", st.seed_received ? "yes" : "no",
                              st.locations_checked, st.items_sent, st.game_completed ? "yes" : "no");
            else
                std::snprintf(buf, sizeof buf, "m2 vanilla (Community Updates)");
            line(buf);
            if (last_save_slot_)
                std::snprintf(buf, sizeof buf, "last save: slot %d  point %d  frames %.0f%s", last_save_slot_,
                              last_save_.save_point, last_save_.play_frames, last_save_.ok ? "" : "  (unreadable)");
            else
                std::snprintf(buf, sizeof buf, "no save seen since launch");
            line(buf);
            if (!st.last_error.empty()) line(st.last_error.c_str());
            line(resume_status_.c_str());
            SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
            return;
        }
        if (am2r_parked_) {
            std::snprintf(buf, sizeof buf, "m2 parked (file %d)%s", am2r_file_,
                          process_.suspended() ? "" : "  not frozen");
            line(buf);
        }
        std::snprintf(buf, sizeof buf, "%s  ram:%s  map:%s", current_ ? current_->tag : "-",
                      r.ram_ok ? "ok" : "none", home_.mapped ? home_.source : "not mapped");
        line(buf);
        if (home_.mapped) {
            if (home_.home_known)
                std::snprintf(buf, sizeof buf, "area %u  %s %u  state 0x%04X  (home %u/%u)", r.area,
                              home_.location_label, r.station, r.state, home_.home_area, home_.home_station);
            else
                std::snprintf(buf, sizeof buf, "area %u  %s %u  state 0x%04X  (home not set)", r.area,
                              home_.location_label, r.station, r.state);
            line(buf);
        }
        std::snprintf(buf, sizeof buf, "saves seen %u  sram %016llX", r.saves_seen,
                      static_cast<unsigned long long>(r.save_hash));
        line(buf);
        if (!r.last_event.empty()) line(r.last_event.c_str());
        line(resume_status_.c_str());
        if (play_slot_) {
            std::snprintf(buf, sizeof buf, "slot %d  %s  travel %s (logic %s)  seed %llu", play_slot_,
                          mode_label(seed_.mode), travel_label(seed_.travel), travel_label(seed_.logic_travel),
                          static_cast<unsigned long long>(seed_.seed));
            line(buf);
            std::string games;
            for (size_t i = 0; i < kGameTags.size(); ++i)
                if (seed_.randomized[i]) games += std::string(games.empty() ? "" : " ") + kGameTags[i];
            line(("randomized: " + (games.empty() ? std::string("none") : games) + "  am2r: " + seed_.am2r).c_str());
        }
        SDL_SetRenderScale(renderer_, 1.0f, 1.0f);
    }

    // Where game s's saves and snapshots for QuadM slot `qslot` live (DECISIONS.md #23): the shared
    // saves folder, or for a game that slot randomizes, the slot's own folder (its patched ROM's
    // save layout may differ, and two seeds must not share a file). In either, QuadM slot N is the
    // game's in-game file N.
    fs::path saves_dir(const GameSlot &s, int qslot) const {
        return own_files(s, qslot) ? slot_dir(qslot) / "saves" : save_dir_;
    }
    fs::path save_path(const GameSlot &s, int qslot) const { return saves_dir(s, qslot) / (std::string(s.tag) + ".srm"); }
    // Each in-game file (1-3) has its own snapshot.
    fs::path resume_path(const GameSlot &s, int qslot, int file) const {
        return saves_dir(s, qslot) / (std::string(s.tag) + ".file" + std::to_string(file) + ".resume");
    }
    // Before per-file snapshots there was one per game; it is used for file 1 if file 1 has none.
    fs::path legacy_resume_path(const GameSlot &s, int qslot) const {
        return saves_dir(s, qslot) / (std::string(s.tag) + ".resume");
    }

    SDL_Renderer *renderer_;
    const Options &opt_;
    fs::path save_dir_, system_dir_, cores_dir_;
    Input input_;
    LibretroCore core_;
    GameSlot *current_ = nullptr;
    SDL_AudioStream *audio_ = nullptr;
    SDL_Texture *texture_ = nullptr;
    int tex_w_ = 0, tex_h_ = 0;
    SDL_Texture *prescaled_ = nullptr;   // the frame at a whole multiple, smoothed to the window (#51)
    int pre_w_ = 0, pre_h_ = 0;
    SDL_PixelFormat tex_fmt_ = SDL_PIXELFORMAT_UNKNOWN;
    double frame_ns_ = 1e9 / 60.0, owed_ = 0;
    uint64_t last_ = 0;
    bool menu_open_ = false;
    bool prompt_open_ = false;
    int prompt_cursor_ = 0;
    bool prompt_armed_ = false;
    uint64_t prompt_opened_at_ = 0;
    bool debug_overlay_ = false;
    HomeSpec home_;
    TravelWatch watch_;
    ChildProcess process_;       // AM2R
    am2r::Link link_;
    am2r::SaveWatch save_watch_;
    am2r::SaveInfo last_save_;
    int last_save_slot_ = 0;
    bool maprando_running_ = false;
    bool link_seen_ = false;
    bool window_shown_ = true;
    int raise_tries_ = 20;      // at start too: the window may open without focus (the user, 2026-11-22)
    bool starting_up_ = true;   // those first tries: no AM2R yet
    uint64_t next_raise_ = 0;
    unsigned saves_seen_ = 0;
    int active_file_ = 1;                 // in-game save file (1-3) being played
    std::vector<uint8_t> sram_copy_;      // save RAM at load / last save, to see which file changed
    std::string resume_status_;
    std::string am2r_data_dir_;
    std::string am2r_save_dir_;
    std::string am2r_finish_file_;   // Community Updates reports its ending to this launch only
    uint64_t am2r_next_finish_poll_ = 0;
    randomize::Dirs dirs_;           // logic, patch templates and pinned apworlds (find_data_dirs)
    std::string version_;
    int ctx_slot_ = 0;               // QuadM slot of the game loaded (0: development path, shared files)
    // multi-world delivery (DECISIONS.md #30)
    delivery::Ledger ledger_;
    delivery::Ledger picker_ledger_;
    std::array<bool, 4> ledger_games_{};
    hint::RegionHints region_hints_;
    bool am2r_dna_active_ = false;
    size_t am2r_dna_check_count_ = 0;
    int ledger_slot_ = 0;            // whose ledger is loaded (0: none)
    uint64_t play_sample_ = 0, saved_play_ms_ = 0, next_clock_save_ = 0;
    bool ledger_pooled_ = false;     // its seed pools items (grants and release); else checks only
    hint::Hints hints_;              // the next-item hint's playthrough, for hints_slot_
    int hints_slot_ = 0;
    int hint_level_ = 0;             // 0: not asked (this menu opening), 1: soft, 2: full
    std::string hint_key_;           // the location hinted last
    std::vector<std::string> hint_lines_;
    Json mw_seed_;
    std::unique_ptr<delivery::Client> mw_client_;
    std::string mw_tag_;
    int mw_tick_ = 0;
    // the PopTracker pack and UAT server (DECISIONS.md #59)
    tracker::Items tracker_items_;
    bool tracker_started_ = false, tracker_ok_ = false;
    uat::Server uat_;
    uint64_t tracker_next_ = 0;      // SDL_GetTicks of the next update
    std::string tracker_stamp_;      // what the pack was last checked against
    bool am2r_delivery_ = false;
    uint64_t am2r_next_delivery_ = 0;
    Json m2_logic_;
    std::map<int, std::string> m2_names_;
    int record_slot_ = 0;            // which slot seed_ belongs to (0: none)
    bool am2r_mw_ = false;           // the running/parked AM2R is Multisquared
    int am2r_slot_ = 0;              // QuadM slot whose AM2R save is staged (0: development path)
    int hub_w_ = 0, hub_h_ = 0;      // the hub window's size, kept when it is shown again
    uint32_t am2r_game_id_ = 0;
    bool am2r_parked_ = false;        // AM2R muted, hidden and frozen while another game runs
    int am2r_file_ = 0;               // AM2R save file (1-3) it is playing; 0 = unknown
    bool am2r_unmute_pending_ = false;
    uint64_t am2r_unmute_at_ = 0;
    std::string last_link_state_;
    SDL_Rect am2r_rect_{};          // hub window's client area when AM2R started
    uint64_t am2r_place_until_ = 0;   // keep AM2R's window matched to it until then (ms)
    uint64_t am2r_next_place_ = 0;
    uint64_t next_follow_ = 0;        // follow_windows(): next look (ms)
    bool follow_valid_ = false;       // follow_hx_/hy_: the hub's position at the last look
    int follow_hx_ = 0, follow_hy_ = 0;
    int menu_cursor_ = 0;
    Screen screen_ = Screen::None;
    bool esc_back_ = false;
    bool focused_ = true;            // the hub window has keyboard focus (emulation pauses without it)
    bool raw_back_ = false, raw_select_ = false, raw_up_ = false, raw_down_ = false;   // keys the screens always obey
    bool raw_left_ = false, raw_right_ = false;
    unsigned bind_target_ = 0;       // console button being rebound (Screen::Bind)
    int bind_row_ = 0;
    uint64_t bind_started_ = 0;
    uint64_t test_chord_since_ = 0;  // controller test: Start + Select held since (ms)
    bool ignore_until_released_ = false;
    int screen_cursor_ = 0;
    int new_value_ = 0;
    bool games_initialized_ = false;
    int load_slot_ = 1;
    std::future<SeedCreation> seed_job_;
    uint64_t seed_started_ = 0;
    bool starting_ = false;   // game picker opened from New Game
    Mode new_mode_ = Mode::Vanilla;
    enum class ItemHints { Simple, Precise, Off };
    ItemHints new_item_hints_ = ItemHints::Simple;
    // New Game > Archipelago (DECISIONS.md #61)
    bool new_ap_ = false;            // this New Game's seed comes from a room
    std::string ap_server_, ap_slot_, ap_password_;
    int ap_edit_ = -1;               // the field being typed in: 0 server, 1 slot name, 2 password
    bool pad_a_was_ = false, pad_b_was_ = false;
    std::shared_ptr<ApFetch> ap_fetch_;
    std::unique_ptr<ap::Session> ap_session_;   // the playing slot's room (#62)
    int ap_session_slot_ = 0;
    size_t ap_checks_sent_ = 0;                 // the ledger's checks given to the session
    bool ap_goal_sent_ = false;
    bool ap_join_starting_ = false;             // the join screen leads to New Game's first game
    ap::Fetched ap_got_;
    bool new_release_ = true;        // New Game, multi-world: a finished game releases its checks
    bool new_morph_anywhere_ = false;   // New Game: Morph Ball in any game's sphere 1 (#41, #55)
    bool new_freed_ammo_ = false;       // New Game, shared majors: freed checks hold ammo, not nothing
    std::array<bool, 4> new_games_{true, true, true, true};   // New Game: the games played (#40)
    std::array<randomize::LogicChoice, 4> new_logic_{};   // New Game: each game's logic preset (#48, #49)
    SmSetup sm_setup_;
    std::string refresh_estimate_;
    size_t logic_game_ = 0;                               // the game the logic screen is for
    SeedRecord seed_;         // the playing slot's record
    int play_slot_ = 0;       // QuadM slot being played; 0 = development path (no record)
    Music music_;
    bool music_failed_ = false;
    std::string status_;
    std::string notice_;   // like status_, but good news: drawn in green, gone at the next press
    std::array<bool, kRetroPadButtons> now_{}, prev_{};
    uint64_t chord_since_ = 0;    // menu_chord: when L+R+Down+B started being held (#52)
    bool chord_fired_ = false;    // ...and whether this hold already opened the menu
    SDL_Process *tool_ = nullptr;    // helper program running behind Screen::Working (run_tool)
    std::string tool_title_, tool_line_, tool_partial_;
    std::function<void(int)> tool_done_;
    Screen tool_from_ = Screen::Title;
    int tool_cursor_ = 0;
};

}  // namespace

int main(int argc, char **argv) {
    Options opt;
    if (!parse_args(argc, argv, opt)) {
        usage();
        return 2;
    }

    terminal::verbose = opt.verbose;
    const fs::path data_dir = opt.data_dir;
    const fs::path system_dir = data_dir / "system";
    const fs::path save_dir = data_dir / "saves";
    const fs::path config = data_dir / "games.cfg";
    fs::create_directories(system_dir);
    fs::create_directories(save_dir);

    load_config(config);
    for (const auto &[tag, rom] : opt.roms) slot_for(tag)->rom = rom;
    const bool found_roms = !discover_roms().empty();   // ROMs in QuadM's folder (#44)
    // AM2R lives where its installer puts the variants (--m2 overrides, not saved). Either one marks
    // AM2R as installed; which modes it can play is game_available's question (#45).
    if (GameSlot *m2 = slot_for("m2"); opt.roms.count("m2") == 0)
        m2->rom = installed_am2r(data_dir, opt.am2r_multiworld);
    // Rewrite games.cfg when ROMs are given, or once to add the volume lines so they can be edited.
    bool has_volume_lines = false;
    {
        std::ifstream f(config);
        std::string line;
        while (std::getline(f, line)) has_volume_lines |= line.find(".volume=") != std::string::npos;
    }
    if (!opt.roms.empty() || found_roms || !has_volume_lines) save_config(config);

    // Fallback for the AM2R travel prompt: let the controller drive it even if Windows doesn't
    // give the hub focus. While the hub is hidden it ignores the controller (Hub::frame).
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
#if defined(__linux__)
    // AM2R (GameMaker's Linux runner) is an X11 program, and the hub moves its window over its
    // own and hides it while parked: both need the hub on X11 too (XWayland on a Wayland desktop;
    // Wayland gives programs no window positions). SDL_VIDEO_DRIVER in the environment still wins.
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");
#endif
#ifdef SDL_HINT_FORCE_RAISEWINDOW
    // AM2R's ship save brings the hidden hub back; Windows only lets that take focus if forced.
    SDL_SetHint(SDL_HINT_FORCE_RAISEWINDOW, "1");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *window = nullptr;
    SDL_Renderer *renderer = nullptr;
    // 4:3 by default (Super Metroid fills it; AM2R runs with its widescreen option off); 16:9 with
    // --widescreen. AM2R's window is matched to the hub's, so its HUD fits; the other games keep
    // their own aspect ratio inside it.
    // 960x720 / 1280x720 match AM2R at scale 3 (960x720, or 1278x720 widescreen), times the
    // display scale: QuadM is DPI-aware (sizes are real pixels), AM2R isn't (Windows enlarges it).
    // Whole multiples of AM2R's screen only (DECISIONS.md #46): Options > Window size, saved in
    // games.cfg; a first start picks 3x at 100% display scale (more on a scaled display).
    float dpi = SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay());
    if (dpi <= 0.0f) dpi = 1.0f;
    const int scale = g_window_scale > 0
                          ? std::min(g_window_scale, max_window_scale(SDL_GetPrimaryDisplay(), opt.widescreen))
                          : default_window_scale(SDL_GetPrimaryDisplay(), opt.widescreen);
    const int win_w = window_base_w(opt.widescreen) * scale, win_h = kWindowBaseH * scale;
    // Not resizable by dragging: only Options > Window size changes it, for the hub and AM2R both.
    if (!SDL_CreateWindowAndRenderer("QuadM", win_w, win_h, 0, &window, &renderer)) {
        std::fprintf(stderr, "window creation failed: %s\n", SDL_GetError());
        return 1;
    }
    set_window_pixels(window, win_w, win_h);
    SDL_SetRenderVSync(renderer, 1);
    {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        terminal::detail("video driver %s; hub window asked %dx%d, got %dx%d pixels; display scale %.2f\n",
                     SDL_GetCurrentVideoDriver(), win_w, win_h, pw, ph, double(dpi));
    }

    int rc = 0;
    {
        Hub hub(renderer, opt, save_dir, system_dir, find_cores_dir(opt));

        // Default: QuadM's title screen. --hub: the development menu. --start <game>: that game.
        if (opt.hub) {
            hub.open_menu();
        } else if (opt.start.empty()) {
            hub.start();
        } else {
            GameSlot *start = slot_for(opt.start);
            std::string error;
            if (!start || start->rom.empty() || !hub.load(*start, error)) {
                if (!error.empty()) std::fprintf(stderr, "%s\n", error.c_str());
                hub.open_menu();
            }
        }

        while (hub.frame()) {}
    }   // Hub destructor writes the running game's save RAM

    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return rc;
}
