// SPDX-License-Identifier: GPL-3.0-or-later
// quadm-patch: write a randomized ROM from a QuadM seed file and the user's own ROM.
//
//   quadm-patch --seed FILE --rom FILE --out FILE [--logic DIR] [--deps DIR] [--patch-data DIR] m1|m3|m4
//
// Zero Mission (m1), Super Metroid (m3) and Fusion (m4). --deps is where scripts/setup put the pinned apworlds
// (default: deps/src); --patch-data holds data/patch/m3.json and m4.json (default: data/patch).
#include "json.h"
#include "randomize.h"
#include "rom_verify.h"

#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

using namespace quadm;

static bool read_all(const std::string &path, std::vector<uint8_t> &out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return true;
}

int main(int argc, char **argv) {
    std::string seed_path, rom_path, out_path, logic_dir = "data/logic", deps_dir = "deps/src", patch_dir = "data/patch", sprites_dir,
                                                game;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--seed") seed_path = next();
        else if (a == "--rom") rom_path = next();
        else if (a == "--out") out_path = next();
        else if (a == "--logic") logic_dir = next();
        else if (a == "--deps") deps_dir = next();
        else if (a == "--patch-data") patch_dir = next();
        else if (a == "--sprites") sprites_dir = next();
        else if (a == "-h" || a == "--help") {
            std::printf("usage: quadm-patch --seed FILE --rom FILE --out FILE [--logic DIR] [--deps DIR] [--patch-data DIR] [--sprites DIR] m1|m3|m4\n");
            return 0;
        } else game = a;
    }
    if (seed_path.empty() || rom_path.empty() || out_path.empty() || game.empty()) {
        std::fprintf(stderr, "usage: quadm-patch --seed FILE --rom FILE --out FILE [--logic DIR] [--deps DIR] [--patch-data DIR] m1|m3|m4\n");
        return 2;
    }
    if (game != "m1" && game != "m3" && game != "m4") {
        std::fprintf(stderr, "seed writers so far: m1 (Zero Mission), m3 (Super Metroid), m4 (Fusion)\n");
        return 2;
    }
    std::string err;
    Json seed;
    if (!read_json_file(seed_path, seed, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 2;
    }
    std::vector<uint8_t> rom;
    if (!read_all(rom_path, rom)) {
        std::fprintf(stderr, "cannot read %s\n", rom_path.c_str());
        return 2;
    }
    RomCheck check = verify_rom(game_from_tag(game), rom);
    if (!check.ok) {
        std::fprintf(stderr, "%s\n", check.message.c_str());
        return 2;
    }
    std::vector<uint8_t> out;
    randomize::Dirs dirs{logic_dir, patch_dir, deps_dir, sprites_dir};
    if (!randomize::patch_game(dirs, game, seed, rom, out, err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    std::ofstream f(out_path, std::ios::binary);
    if (!f.write(reinterpret_cast<const char *>(out.data()), static_cast<std::streamsize>(out.size()))) {
        std::fprintf(stderr, "cannot write %s\n", out_path.c_str());
        return 1;
    }
    std::printf("wrote %s (%zu bytes)\n", out_path.c_str(), out.size());
    return 0;
}
