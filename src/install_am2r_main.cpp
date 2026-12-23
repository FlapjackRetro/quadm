// SPDX-License-Identifier: GPL-3.0-or-later
// quadm-install-am2r: installs AM2R for QuadM from the player's AM2R 1.1 zip (DECISIONS.md #43).
//
//   quadm-install-am2r [--zip AM2R_11.zip] [--data userdata] [--only vanilla|multiworld] [--force]
//
// QuadM's folder (deps.lock, patches/am2r, data/am2r, userdata) is the current folder if it has a
// deps.lock, else the program's own folder or the one above it (a release, or build/ in a checkout).
// Without --zip it looks there for AM2R_11.zip, then any AM2R*.zip. When the player's ROMs are
// already set, it then runs quadm-sprites (beside itself) so the stand-in sprites reach AM2R too.
// Started from Explorer (its own console window), it asks which AM2R versions to install (both,
// randomized only, vanilla only) and waits for Enter before closing.
#include "am2r_install.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <io.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

static void usage() {
    std::fprintf(stderr, "usage: quadm-install-am2r [--zip AM2R_11.zip] [--data DIR] [--only vanilla|multiworld] "
                         "[--force] [--no-sprites] [--no-pause]\n");
}

static fs::path exe_dir() {
#if defined(_WIN32)
    wchar_t buf[32768];
    const DWORD n = GetModuleFileNameW(nullptr, buf, sizeof buf / sizeof buf[0]);
    if (n > 0 && n < sizeof buf / sizeof buf[0]) return fs::path(std::wstring(buf, n)).parent_path();
#else
    std::error_code ec;
    const fs::path p = fs::read_symlink("/proc/self/exe", ec);
    if (!ec) return p.parent_path();
#endif
    return fs::current_path();
}

// Its own console (started from Explorer): keep the window open so the player can read the result.
static bool g_no_pause = false;

static void pause_if_own_console() {
#if defined(_WIN32)
    if (g_no_pause) return;
    DWORD ids[2];
    if (GetConsoleProcessList(ids, 2) == 1) {
        std::printf("\nPress Enter to close this window.");
        std::fflush(stdout);
        std::getchar();
    }
#endif
}

// Its own console (started from Explorer) and no --only: ask which versions to install (#45).
static bool own_console() {
#if defined(_WIN32)
    DWORD ids[2];
    return !g_no_pause && GetConsoleProcessList(ids, 2) == 1;
#else
    return false;
#endif
}

static std::string ask_which() {
    std::printf("Which AM2R do you want?\n"
                "  1. Both (vanilla AM2R for Vanilla games, Multisquared for the randomized modes)\n"
                "  2. Randomized only (Multisquared: every mode but Vanilla)\n"
                "  3. Vanilla only (AM2R Community Updates: Vanilla games only)\n");
    while (true) {
        std::printf("Choice [1]: ");
        std::fflush(stdout);
        char line[64];
        if (!std::fgets(line, sizeof line, stdin)) return "";
        const char c = line[0];
        if (c == '1' || c == '\n' || c == '\r') return "";
        if (c == '2') return "multiworld";
        if (c == '3') return "vanilla";
    }
}

static int finish(int code) {
    pause_if_own_console();
    return code;
}

static std::string find_zip(const fs::path &dir) {
    if (fs::is_regular_file(dir / "AM2R_11.zip")) return (dir / "AM2R_11.zip").string();
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(dir, ec)) {
        const std::string n = e.path().filename().string();
        if (e.is_regular_file() && n.size() > 8 && (n.compare(0, 4, "AM2R") == 0 || n.compare(0, 4, "am2r") == 0) &&
            n.compare(n.size() - 4, 4, ".zip") == 0)
            return e.path().string();
    }
    return "";
}

int main(int argc, char **argv) {
    quadm::am2r_install::Options opt;
    bool sprites = true;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) {
                usage();
                std::exit(2);
            }
            return argv[++i];
        };
        if (a == "--zip") opt.zip = next();
        else if (a == "--data") opt.data = next();
        else if (a == "--only") opt.only = next();
        else if (a == "--root") opt.root = next();
        else if (a == "--force") opt.force = true;
        else if (a == "--no-sprites") sprites = false;
        else if (a == "--no-pause") g_no_pause = true;   // run by the hub or a script
        else if (a == "-h" || a == "--help") {
            usage();
            return 0;
        } else {
            usage();
            return 2;
        }
    }
    const fs::path bin = exe_dir();
    if (opt.root == ".") {
        for (const fs::path &d : {fs::current_path(), bin, bin.parent_path()})
            if (fs::is_regular_file(d / "deps.lock")) {
                opt.root = d.string();
                break;
            }
    }
    if (!opt.zip.empty()) opt.zip = fs::absolute(opt.zip).string();
    std::error_code ec;
    fs::current_path(opt.root, ec);   // userdata and quadm-sprites' paths are relative to it
    if (ec || !fs::is_regular_file("deps.lock")) {
        std::fprintf(stderr, "quadm-install-am2r: can't find QuadM's folder (no deps.lock here or beside the program)\n");
        return finish(1);
    }
    opt.root = ".";
    if (opt.zip.empty()) opt.zip = find_zip(".");
    if (opt.only.empty() && own_console() && !opt.zip.empty()) opt.only = ask_which();
    if (opt.zip.empty()) {
        std::fprintf(stderr,
                     "quadm-install-am2r: no AM2R zip found. Put your AM2R 1.1 zip (AM2R_11.zip) in QuadM's folder,\n"
                     "or give it with --zip.\n");
        return finish(1);
    }
    size_t progress_width = 0;
    auto end_progress = [&] {
        if (progress_width) {
            std::puts("");
            std::fflush(stdout);
            progress_width = 0;
        }
    };
    opt.log = [&](const std::string &s) {
        end_progress();
        std::printf("quadm-install-am2r: %s\n", s.c_str());
        std::fflush(stdout);
    };
#if defined(_WIN32)
    const bool terminal = _isatty(_fileno(stdout)) != 0;
#else
    const bool terminal = isatty(fileno(stdout)) != 0;
#endif
    opt.progress = [&](const std::string &s) {
        if (terminal) {
            std::printf("\r%-*s", static_cast<int>(progress_width), s.c_str());
            progress_width = s.size();
        } else {
            std::puts(s.c_str());   // the hub displays the latest complete line
        }
        std::fflush(stdout);
    };
    std::string error;
    const bool installed = quadm::am2r_install::install(opt, error);
    end_progress();
    if (!installed) {
        std::fprintf(stderr, "quadm-install-am2r: %s\n", error.c_str());
        return finish(1);
    }
    if (!sprites) return finish(0);
    if (!fs::is_regular_file(fs::path(opt.data) / "games.cfg")) {
        std::printf("quadm-install-am2r: done. Put your ROMs in QuadM's folder and start QuadM: it finds them and makes the sprites.\n");
        return finish(0);
    }
#if defined(_WIN32)
    const std::string tool = (bin / "quadm-sprites.exe").string();
#else
    const std::string tool = (bin / "quadm-sprites").string();
#endif
    if (!fs::is_regular_file(tool)) return finish(0);
    std::printf("quadm-install-am2r: updating the stand-in sprites\n");
    std::fflush(stdout);
    std::string cmd = "\"" + tool + "\" --data \"" + opt.data + "\"";
#if defined(_WIN32)
    cmd = "\"" + cmd + "\"";
#endif
    if (std::system(cmd.c_str()) != 0) {
        std::printf("quadm-install-am2r: AM2R is installed; some stand-in sprites were skipped (see above)\n");
        return finish(1);
    }
    std::printf("quadm-install-am2r: done.\n");
    return finish(0);
}
