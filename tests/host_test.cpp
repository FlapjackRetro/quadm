// SPDX-License-Identifier: GPL-3.0-or-later
// Headless tests for the libretro host and ROM verification. No SDL, no real ROMs.
//   quadm_tests <path to fake core library>
#include "../src/libretro_host.h"
#include "../src/rom_verify.h"
#include "../src/travel.h"
#include "../src/am2r.h"
#include "../src/hint.h"
#include "../src/resume.h"
#include "../src/slots.h"
#include "../src/seed.h"
#include "../src/json.h"
#include "../src/logic.h"
#include "../src/fill.h"
#include "../src/varia_bosses.h"
#include "../src/mzm_patch.h"
#include "../src/delivery.h"
#include "../src/sprites.h"
#include "../src/mf_patch.h"
#include "../src/sm_patch.h"
#include "../src/process.h"
#include "../src/randomize.h"
#include "../src/sm_setup.h"
#include "../src/sha256.h"
#include "../src/tracker.h"
#include "../src/uat.h"
#include "../src/archipelago.h"
#include "../src/wsclient.h"
#if defined(QUADM_HAVE_AM2R_INSTALL)
#include "../src/am2r_install.h"
#include "miniz.h"
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <thread>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <csignal>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

using namespace quadm;

static int g_failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                        \
        }                                                                        \
    } while (0)

// Keep existing deterministic fixtures on their original seed rules.
static bool make_varia_fixture(const randomize::Dirs &dirs, uint64_t seed, const std::array<bool, 4> &games,
                               const std::string &version, Json &doc, std::string &error,
                               std::vector<std::string> *log = nullptr, bool multi = false, bool anywhere = false,
                               bool release = true, const std::array<bool, 4> &played = {true, true, true, true},
                               const randomize::SharedOptions *shared = nullptr) {
    std::array<randomize::LogicChoice, 4> choices{};
    choices[2].preset = "regular";
    return randomize::make_seed_file(dirs, seed, games, version, doc, error, log, multi, anywhere, release, played, shared, choices);
}

static void test_sha256() {
    auto h = [](const char *t) { return sha256_hex(reinterpret_cast<const uint8_t *>(t), std::strlen(t)); };
    CHECK(h("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(h("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(h("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
          "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    Sha256 split;   // fed in pieces across the 64-byte blocks
    const std::string million(1000000, 'a');
    for (size_t i = 0; i < million.size(); i += 777)
        split.update(reinterpret_cast<const uint8_t *>(million.data()) + i, std::min<size_t>(777, million.size() - i));
    CHECK(split.hex() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

#if defined(QUADM_HAVE_AM2R_INSTALL)
// The AM2R installer's pieces (DECISIONS.md #44): deps.lock by platform, the CU manifest, zips.
static void test_am2r_install() {
    namespace ai = quadm::am2r_install;
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "quadm-test-am2r-install";
    {
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::create_directories(dir);
    std::ofstream(dir / "deps.lock") << "# comment\n"
                                     << "utmt\tfile\twindows\thttps://w\t0.9\tabc\n"
                                     << "utmt-linux\tfile\tlinux\thttps://l\t0.9\tdef\n"
                                     << "miniz\tgit\tall\thttps://m\t3.0.2\t293d\n";
    std::map<std::string, ai::LockEntry> lock;
    std::string err;
    CHECK(ai::read_lock((dir / "deps.lock").string(), "windows", lock, err));
    CHECK(lock.size() == 2 && lock.count("utmt") && lock.count("miniz") && lock["utmt"].pin == "abc");

    std::ofstream(dir / "m.sha256") << std::string(64, 'a') << "  data/x.xdelta\r\n"
                                    << std::string(64, 'b') << " *profile.xml\n";
    std::vector<std::pair<std::string, std::string>> files;
    CHECK(ai::read_manifest((dir / "m.sha256").string(), files, err));
    CHECK(files.size() == 2 && files[0].second == "data/x.xdelta" && files[1].second == "profile.xml");
    std::ofstream(dir / "bad.sha256") << "abc  file\n";
    files.clear();
    CHECK(!ai::read_manifest((dir / "bad.sha256").string(), files, err));

    // A zip with a top folder (as GitHub's archives have) and one name that would leave the folder.
    mz_zip_archive z{};
    CHECK(mz_zip_writer_init_file(&z, (dir / "a.zip").string().c_str(), 0));
    mz_zip_writer_add_mem(&z, "top/", "", 0, MZ_DEFAULT_COMPRESSION);
    mz_zip_writer_add_mem(&z, "top/data/a.txt", "hello", 5, MZ_DEFAULT_COMPRESSION);
    mz_zip_writer_add_mem(&z, "other.txt", "x", 1, MZ_DEFAULT_COMPRESSION);
    mz_zip_writer_finalize_archive(&z);
    mz_zip_writer_end(&z);
    CHECK(ai::extract_zip((dir / "a.zip").string(), (dir / "out").string(), "top/", err));
    std::string text;
    {   // closed before the folder is removed: Windows won't delete an open file
        std::ifstream a(dir / "out" / "data" / "a.txt");
        std::getline(a, text);
    }
    CHECK(text == "hello" && !fs::exists(dir / "out" / "other.txt"));
    z = mz_zip_archive{};
    CHECK(mz_zip_writer_init_file(&z, (dir / "evil.zip").string().c_str(), 0));
    mz_zip_writer_add_mem(&z, "../escape.txt", "x", 1, MZ_DEFAULT_COMPRESSION);
    mz_zip_writer_finalize_archive(&z);
    mz_zip_writer_end(&z);
    CHECK(!ai::extract_zip((dir / "evil.zip").string(), (dir / "out2").string(), "", err));
    CHECK(!fs::exists(dir / "escape.txt"));

    std::ofstream(dir / "quadm.csx") << "x";
    CHECK(ai::stamp("Multisquared 1.4.3", (dir / "quadm.csx").string(), "0.9.2.0") ==
          "Multisquared 1.4.3 + QuadM patch 11f6ad8ec52a (UTMT 0.9.2.0)");
    std::error_code ec;
    fs::remove_all(dir, ec);
}
#endif

static void test_sha1() {
    CHECK(sha1_hex(reinterpret_cast<const uint8_t *>(""), 0) ==
          "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    const char *abc = "abc";
    CHECK(sha1_hex(reinterpret_cast<const uint8_t *>(abc), 3) ==
          "a9993e364706816aba3e25717850c26c9cd0d89d");
    const char *two_blocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    CHECK(sha1_hex(reinterpret_cast<const uint8_t *>(two_blocks), std::strlen(two_blocks)) ==
          "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    std::vector<uint8_t> million(1000000, 'a');
    CHECK(sha1_hex(million.data(), million.size()) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

static void test_verify() {
    std::vector<uint8_t> junk(1024, 0);
    RomCheck r = verify_rom(GameId::M1, junk);
    CHECK(!r.ok);
    CHECK(!r.stripped_header);

    std::vector<uint8_t> headered(1024 + 512, 0);
    r = verify_rom(GameId::M3, headered);
    CHECK(r.stripped_header);
    CHECK(headered.size() == 1024);

    CHECK(game_from_tag("m4") == GameId::M4);
    CHECK(game_from_tag("x") == GameId::Unknown);
}

static void test_host(const std::string &core_path) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "quadm_host_test";
    fs::create_directories(dir);
    const std::string save = (dir / "fake.srm").string();
    fs::remove(save);

    unsigned video_frames = 0, last_w = 0;
    size_t audio_frames = 0;
    bool right_held = true;

    HostCallbacks cb;
    cb.video = [&](const VideoFrame &f) {
        ++video_frames;
        last_w = f.width;
        CHECK(f.format == RETRO_PIXEL_FORMAT_XRGB8888);
    };
    cb.audio = [&](const int16_t *, size_t n) { audio_frames += n; };
    cb.poll_input = [] {};
    cb.joypad_pressed = [&](unsigned port, unsigned id) {
        return port == 0 && id == RETRO_DEVICE_ID_JOYPAD_RIGHT && right_held;
    };

    // Pass 1: run 10 frames, write save RAM.
    {
        LibretroCore core;
        std::string err;
        CHECK(core.open(core_path, dir.string(), dir.string(), cb, err));
        if (!core.is_open()) {
            std::fprintf(stderr, "open failed: %s\n", err.c_str());
            return;
        }
        LibretroCore second;
        std::string err2;
        CHECK(!second.open(core_path, dir.string(), dir.string(), cb, err2));   // one core at a time

        CHECK(core.load_game("test.bin", std::vector<uint8_t>(256, 1), err));
        CHECK(core.av_info().geometry.base_width == 160);
        for (int i = 0; i < 10; ++i) core.run_frame();
        CHECK(video_frames == 10);
        CHECK(last_w == 160);
        CHECK(audio_frames == 10 * 546);

        size_t size = 0;
        uint8_t *sys = core.memory(RETRO_MEMORY_SYSTEM_RAM, size);
        CHECK(sys && size == 0x20000);
        if (sys) CHECK(sys[0] == (1u << RETRO_DEVICE_ID_JOYPAD_RIGHT));

        uint8_t *sram = core.memory(RETRO_MEMORY_SAVE_RAM, size);
        CHECK(sram && size == 64 && sram[0] == 10);
        CHECK(core.write_save_ram(save));
        CHECK(core.pixel_format() == RETRO_PIXEL_FORMAT_XRGB8888);
        core.close();
        CHECK(!core.is_open());
        // A closed host must not leak the previous core's settings into the next one.
        CHECK(core.pixel_format() == RETRO_PIXEL_FORMAT_0RGB1555);
        CHECK(core.av_info().geometry.base_width == 0);
    }

    // Pass 2: reopen (proves unload/reload works, as game switching needs), restore save RAM.
    {
        LibretroCore core;
        std::string err;
        CHECK(core.open(core_path, dir.string(), dir.string(), cb, err));
        CHECK(core.load_game("test.bin", std::vector<uint8_t>(256, 1), err));
        size_t size = 0;
        uint8_t *sram = core.memory(RETRO_MEMORY_SAVE_RAM, size);
        if (sram) sram[0] = 0;
        CHECK(core.load_save_ram(save));
        if (sram) CHECK(sram[0] == 10);
        right_held = false;
        core.run_frame();
        uint8_t *sys = core.memory(RETRO_MEMORY_SYSTEM_RAM, size);
        if (sys) CHECK(sys[0] == 0);
        if (sram) CHECK(sram[0] == 11);
    }
}

// Cores that need a real file (bsnes) must get the hub's image written to the given path.
static void test_fullpath(const std::string &core_path) {
    namespace fs = std::filesystem;
#if defined(_WIN32)
    _putenv("QUADM_FAKE_FULLPATH=1");
#else
    setenv("QUADM_FAKE_FULLPATH", "1", 1);
#endif
    const fs::path img = fs::temp_directory_path() / "quadm_host_test" / "m3.sfc";
    fs::create_directories(img.parent_path());
    fs::remove(img);
    HostCallbacks cb;
    LibretroCore core;
    std::string err;
    CHECK(core.open(core_path, ".", ".", cb, err));
    CHECK(core.system_info().need_fullpath);
    CHECK(core.load_game(img.string(), std::vector<uint8_t>(77, 2), err));
    CHECK(fs::exists(img) && fs::file_size(img) == 77);
    size_t size = 0;
    uint8_t *sys = core.memory(RETRO_MEMORY_SYSTEM_RAM, size);
    if (sys) CHECK(sys[1] == 77);
    core.close();
#if defined(_WIN32)
    _putenv("QUADM_FAKE_FULLPATH=");
#else
    unsetenv("QUADM_FAKE_FULLPATH");
#endif
}

// Direct-to-gameplay: a snapshot taken after a save restores that moment on the next load, and is
// refused when the save file has changed since.
static void test_resume(const std::string &core_path) {
    namespace fs = std::filesystem;
    const fs::path file = fs::temp_directory_path() / "quadm_host_test" / "m1.resume";
    fs::create_directories(file.parent_path());
    HostCallbacks cb;
    unsigned last_frame = 0;
    cb.video = [&](const VideoFrame &f) {
        if (f.data) last_frame = static_cast<const uint32_t *>(f.data)[0];
    };
    std::string err, why;
    {
        LibretroCore core;
        CHECK(core.open(core_path, ".", ".", cb, err));
        CHECK(core.load_game("game.gb", std::vector<uint8_t>(16, 1), err));
        for (int i = 0; i < 50; ++i) core.run_frame();
        ResumeState snap;
        CHECK(capture_resume(core, snap));
        CHECK(write_resume(file.string(), snap));
        core.close();
    }
    ResumeState back;
    CHECK(read_resume(file.string(), back));
    {
        LibretroCore core;
        CHECK(core.open(core_path, ".", ".", cb, err));
        CHECK(core.load_game("game.gb", std::vector<uint8_t>(16, 1), err));
        // The fake core's save RAM counts frames, so put it back to what the save had.
        size_t size = 0;
        uint8_t *sram = core.memory(RETRO_MEMORY_SAVE_RAM, size);
        CHECK(sram && size > 0);
        if (sram) {
            ResumeState probe = back;
            CHECK(!apply_resume(core, probe, why));            // save RAM differs: refused
            CHECK(why.find("save file") != std::string::npos);
            sram[0] = 50;                                      // matches the snapshot's save RAM
            CHECK(apply_resume(core, back, why));
            core.run_frame();
            CHECK(last_frame == 51);                           // carried on from frame 50
        }
        // Like mGBA before it detects the save type: the core reports a bigger save area than
        // the snapshot covered (file loaded at the start, the rest filler). Only the covered
        // bytes count.
        if (sram && size > 32) {
            CHECK(core.load_state(back.state));
            ResumeState partial;
            CHECK(capture_resume(core, partial, 32) && partial.save_ram_size == 32);
            sram[40] ^= 0x5A;                                  // outside the covered bytes
            CHECK(apply_resume(core, partial, why));
            partial.save_ram_size = size + 1;                  // more than the core has: refused
            CHECK(!apply_resume(core, partial, why));
        }
        back.core_version = "other";
        CHECK(!apply_resume(core, back, why));                 // another core build: refused
        core.close();
    }
    CHECK(!read_resume((file.string() + ".missing"), back));
    fs::remove(file);
}

// Save-at-home detection: a save RAM change that settles, read against work RAM.
static void test_travel(const std::string &core_path) {
    HostCallbacks cb;
    LibretroCore core;
    std::string err;
    CHECK(core.open(core_path, ".", ".", cb, err));
    CHECK(core.load_game("t.bin", std::vector<uint8_t>(16, 0), err));
    size_t ssize = 0, wsize = 0;
    uint8_t *sram = core.memory(RETRO_MEMORY_SAVE_RAM, ssize);
    uint8_t *wram = core.memory(RETRO_MEMORY_SYSTEM_RAM, wsize);
    if (!sram || !wram) { CHECK(false); return; }

    // The real cartridge memory maps report the clear on the first ending frame, without a save.
    auto ending = [&](GameId game, unsigned offset, unsigned mode) {
        HomeSpec spec = home_spec(game);
        TravelWatch watch;
        watch.reset(core, spec);
        wram[offset] = static_cast<uint8_t>(mode);
        watch.poll(core, spec);
        CHECK(watch.readings().ram_ok);
        return is_finish_state(game, watch.readings().state);
    };
    CHECK(!ending(GameId::M1, 0x0C70, 4));
    CHECK(ending(GameId::M1, 0x0C70, 7));
    CHECK(ending(GameId::M1, 0x0C70, 8));
    CHECK(!ending(GameId::M3, 0x0998, 8));
    CHECK(ending(GameId::M3, 0x0998, 0x26));
    CHECK(ending(GameId::M3, 0x0998, 0x27));
    CHECK(!ending(GameId::M4, 0x0BDE, 1));
    CHECK(ending(GameId::M4, 0x0BDE, 0x0B));

    HomeSpec spec;
    spec.mapped = true;
    spec.area_addr = 2;
    spec.station_addr = 3;
    spec.state_addr = 4;
    spec.width = 1;
    spec.home_area = 0;
    spec.home_station = 0;

    TravelWatch w;
    w.reset(core, spec);
    auto settle = [&] {   // poll until the watch has had time to settle; count triggers
        int hits = 0;
        for (int i = 0; i < 40; ++i) hits += w.poll(core, spec) ? 1 : 0;
        return hits;
    };

    // A save RAM write right after loading (the game loading its file) must not trigger,
    // even at home.
    sram[9] ^= 0xFF;
    CHECK(settle() == 0);
    CHECK(w.readings().saves_seen == 0);
    for (int i = 0; i < 200; ++i) w.poll(core, spec);   // play for a while: now armed
    CHECK(settle() == 0);                       // nothing written: no save

    wram[2] = 1; wram[3] = 4;                   // away from home
    sram[10] ^= 0xFF;
    CHECK(settle() == 0);
    CHECK(w.readings().saves_seen == 1);

    wram[2] = 0; wram[3] = 0;                   // at home, save written over two "frames"
    sram[11] ^= 0xFF;
    w.poll(core, spec);
    sram[12] ^= 0xFF;
    CHECK(settle() == 1);                       // exactly one trigger
    CHECK(w.readings().saves_seen == 2);

    CHECK(settle() == 0);                       // no further triggers without a new save

    // Bus addresses through the core's memory map (the GBA path): 0x03000002 = wram[2].
    size_t avail = 0;
    CHECK(core.map_address(0x03000002, avail) == wram + 2 && avail == 0x8000 - 2);
    CHECK(core.map_address(0x02000000, avail) == nullptr);
    HomeSpec bus = spec;
    bus.bus_addresses = true;
    bus.area_addr = 0x03000002;
    bus.station_addr = 0x03000003;
    bus.state_addr = 0x03000004;
    bus.home_station = 9;
    bus.home_station_alt = 63;
    TravelWatch wb;
    wb.reset(core, bus);
    for (int i = 0; i < 200; ++i) wb.poll(core, bus);
    wram[2] = 0; wram[3] = 63;                  // alternate home room counts
    sram[15] ^= 0xFF;
    {
        int hits = 0;
        for (int i = 0; i < 40; ++i) hits += wb.poll(core, bus) ? 1 : 0;
        CHECK(hits == 1);
    }
    bus.home_known = false;                     // addresses known, home not set: never triggers
    sram[16] ^= 0xFF;
    {
        int hits = 0;
        for (int i = 0; i < 40; ++i) hits += wb.poll(core, bus) ? 1 : 0;
        CHECK(hits == 0);
        CHECK(wb.readings().last_event.find("home not set") != std::string::npos);
    }
    wram[3] = 0;                                // back at the SNES-style home for the next checks
    w.reset(core, spec);
    for (int i = 0; i < 200; ++i) w.poll(core, spec);

    spec.require_state = true;                  // saves outside gameplay (file select) ignored
    spec.gameplay_state = 8;
    wram[4] = 1;
    sram[13] ^= 0xFF;
    CHECK(settle() == 0);
    for (int i = 0; i < 400; ++i) w.poll(core, spec);   // a while on the title / file select
    wram[4] = 8;                                // entering gameplay: a write right away is a load
    sram[14] ^= 0xFF;
    CHECK(settle() == 0);
    for (int i = 0; i < 200; ++i) w.poll(core, spec);
    sram[17] ^= 0xFF;                           // later write in gameplay at home: a real save
    CHECK(settle() == 1);

    // Once armed, a brief non-gameplay stretch (SM's ship save sequence, a message box) right
    // before the save must not disarm it.
    wram[4] = 0x0E;
    for (int i = 0; i < 60; ++i) w.poll(core, spec);
    sram[18] ^= 0xFF;
    for (int i = 0; i < 5; ++i) w.poll(core, spec);
    wram[4] = 8;
    CHECK(settle() == 1);

    // A long stay outside gameplay (title / file select) disarms; the next load is absorbed.
    wram[4] = 1;
    for (int i = 0; i < 400; ++i) w.poll(core, spec);
    wram[4] = 8;
    sram[19] ^= 0xFF;
    CHECK(settle() == 0);

    // Only the watched part of save RAM counts (Super Metroid: VARIA's per-door counters lie
    // outside the three files): a change past save_end is not a save, one inside still is.
    spec.save_begin = 0;
    spec.save_end = 24;
    w.reset(core, spec);
    for (int i = 0; i < 200; ++i) w.poll(core, spec);
    const unsigned seen = w.readings().saves_seen;
    sram[30] ^= 0xFF;
    CHECK(settle() == 0 && w.readings().saves_seen == seen);
    sram[20] ^= 0xFF;
    CHECK(settle() == 1 && w.readings().saves_seen == seen + 1);
    core.close();
}

// --- AM2R -------------------------------------------------------------------------------------

static std::vector<double> am2r_list0(double save_point, double frames) {
    std::vector<double> v(63, 0.0);
    v[0] = save_point;
    v[1] = 1;
    v[2] = frames;
    v[9] = 41;
    return v;
}

static void test_am2r_save() {
    const uint32_t ids[] = {971912648u, 1u, 123456u, 4000000000u};
    for (uint32_t id : ids) {
        for (int i = 0; i < 7; ++i) {
            const double frames = 148.0 + i * 977;
            auto file = am2r::encode_save_for_test(am2r_list0(double(i), frames), id);
            auto info = am2r::parse_save(file, id);
            CHECK(info.ok);
            CHECK(info.save_point == i);
            CHECK(info.play_frames == frames);
        }
    }
    // crypt() is its own inverse.
    std::vector<uint8_t> bytes(30000);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = uint8_t(i * 7);
    auto twice = bytes;
    am2r::crypt(twice, 971912648u);
    CHECK(twice != bytes);
    am2r::crypt(twice, 971912648u);
    CHECK(twice == bytes);
    // Wrong game ID: the text no longer decodes.
    CHECK(!am2r::parse_save(am2r::encode_save_for_test(am2r_list0(0, 1), 971912648u), 5u).ok);
    CHECK(!am2r::parse_save(std::vector<uint8_t>(20, 'x'), 1u).ok);
}

static void test_am2r_reply() {
    // A real reply from Multisquared 1.4.3 (the line is cut off in the game's own output).
    const std::string line = "{ \"SeedReceived\": 1.000000, \"GameCompleted\": 0.000000, \"Deathlinked\": false, "
                             "\"SlotName\": \"FlapjackAM2R\", \"Items\": [ 53.000000, 0.000000 ], \"SlotPass\": \"\" }";
    am2r::LinkStatus st;
    CHECK(am2r::parse_reply(line, st));
    CHECK(st.seed_received);
    CHECK(!st.game_completed);
    CHECK(am2r::parse_reply(R"({"SeedReceived":1,"GameCompleted":1})", st) && st.game_completed);
    CHECK(st.slot_name == "FlapjackAM2R");
    CHECK(st.locations_checked == 2);
    CHECK(!am2r::parse_reply("{\"nope\":1}", st));
    CHECK((am2r::parse_checked(line) == std::vector<int>{53, 0}));

    // Placement -> received items: each checked location adds its item once, in order first seen.
    const auto placement = am2r::parse_placement(am2r::test_placement_message());
    CHECK(placement.size() == 14 + 74 + 46);
    CHECK(placement.at(0) == 0 && placement.at(14) == 14 && placement.at(53) == 15 && placement.at(310) == 19);
    am2r::ReceivedItems rx(placement);
    CHECK(rx.message() == "{\"cmd\":\"items\",\"items\":[]}");
    CHECK(rx.update({53, 0}));
    CHECK((rx.items() == std::vector<int>{15, 0}));
    CHECK(!rx.update({0, 53}));                  // nothing new
    CHECK(rx.update({0, 53, 310, 9999}));        // 9999: not in the placement, adds nothing
    CHECK(rx.message() == "{\"cmd\":\"items\",\"items\":[15,0,19]}");
    CHECK(am2r::test_placement_message().find("\"cmd\":\"locations\"") != std::string::npos);
}

// AM2R's placement from a real seed: every item location, AM2R's own item numbers, 51 Metroids.
static void test_am2r_seed_placement() {
    randomize::Dirs dirs;
    dirs.logic = std::string(QUADM_SOURCE_DIR) + "/data/logic";
    Json seed, logic;
    std::string err, msg;
    CHECK(make_varia_fixture(dirs, 42, {false, true, false, false}, "test", seed, err));
    CHECK(!seed["games"]["m1"]["randomized"].as_bool() && seed["games"]["m2"]["randomized"].as_bool());
    CHECK(read_json_file(dirs.logic + "/m2.json", logic, err));
    CHECK(am2r::placement_from_seed(seed, logic, msg, err));
    const auto placement = am2r::parse_placement(msg);
    CHECK(placement.size() == 134);
    int metroids = 0;
    for (const auto &[loc, item] : placement) {
        CHECK(loc >= 0 && loc <= 355);
        CHECK(item >= 0 && item <= 19 && item != 1);
        metroids += item == 19;
    }
    CHECK(metroids == 46 + 5);   // the pool's 46 plus the five locked in A6 (add_metroids_no_A6)
    CHECK(msg.find("\"metroids\":46") != std::string::npos);
    // The five A6 Metroids are locked in place (m2.json); locations 351-355 in the game's numbering.
    for (int l = 351; l <= 355; ++l) CHECK(placement.count(l) && placement.at(l) == 19);
    Json vanilla = seed;
    Json games = vanilla["games"];
    Json off = Json::object();
    off.set("randomized", false);
    games.set("m2", off);
    vanilla.set("games", games);
    CHECK(!am2r::placement_from_seed(vanilla, logic, msg, err));

    // Multi-world pool: other games' items get look-alikes or the AP item, and a name each; the
    // link never grants them.
    Json multi;
    CHECK(make_varia_fixture(dirs, 42, {true, true, true, true}, "test", multi, err, nullptr, true));
    std::map<int, std::string> names;
    CHECK(am2r::placement_from_seed(multi, logic, msg, err, &names));
    const auto mp = am2r::parse_placement(msg);
    CHECK(mp.size() == 134 && names.size() > 20);
    for (const auto &[loc, name] : names) {
        CHECK(mp.count(loc));
        CHECK(name.size() > 5 && name.compare(name.size() - 5, 2, " (") == 0 && name.find("(M2)") == std::string::npos);
        const int item = mp.at(loc);
        CHECK((item >= 0 && item <= 19) || item == 100 || item == 101);
    }
    am2r::ReceivedItems ri(mp);
    ri.set_foreign(names);
    std::vector<int> all;
    for (const auto &kv : mp) all.push_back(kv.first);
    ri.update(all);
    CHECK(ri.items().size() == mp.size() - names.size());
    const std::string tmp = (std::filesystem::temp_directory_path() / "quadm_names_test").string();
    CHECK(am2r::write_names_file(tmp, names, err));
    CHECK(std::filesystem::exists(tmp + "/quadm_names.ini"));
    CHECK(am2r::write_names_file(tmp, {}, err) && !std::filesystem::exists(tmp + "/quadm_names.ini"));
}

static void test_am2r_watch() {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "quadm_am2r_watch";
    fs::remove_all(dir);
    fs::create_directories(dir);
    auto write = [&](const char *name, double point) {
        auto file = am2r::encode_save_for_test(am2r_list0(point, 500), 77u);
        std::ofstream(dir / name, std::ios::binary).write(reinterpret_cast<const char *>(file.data()),
                                                          std::streamsize(file.size()));
    };
    write("save1", 2);   // existed before the game started: never reported
    am2r::SaveWatch w;
    w.reset(dir.string(), 77u);
    am2r::SaveInfo info;
    int slot = 0;
    CHECK(!w.poll(0, info, slot));
    CHECK(!w.poll(10000, info, slot));
    write("save2", 0);
    CHECK(!w.poll(20000, info, slot));          // just changed: wait for it to settle
    CHECK(!w.poll(20100, info, slot));
    CHECK(w.poll(20000 + am2r::SaveWatch::settle_ms, info, slot));
    CHECK(slot == 2 && info.ok && info.save_point == am2r::kShipSavePoint);
    CHECK(info.new_file);                       // save2 didn't exist: a new game writing its file
    CHECK(!w.poll(30000, info, slot));          // reported once
    std::this_thread::sleep_for(std::chrono::milliseconds(20));   // a new modification time
    write("save2", 3);                          // the same file saved again: a real save
    CHECK(!w.poll(40000, info, slot));
    CHECK(w.poll(40000 + am2r::SaveWatch::settle_ms, info, slot));
    CHECK(slot == 2 && !info.new_file && info.save_point == 3);
    write("save1", 0);                          // existed before the game started: a real save too
    CHECK(!w.poll(50000, info, slot));
    CHECK(w.poll(50000 + am2r::SaveWatch::settle_ms, info, slot));
    CHECK(slot == 1 && !info.new_file);
    fs::remove_all(dir);
}

#if defined(_WIN32)
using test_socket = SOCKET;
static void close_test_socket(test_socket s) { closesocket(s); }
#else
using test_socket = int;
static void close_test_socket(test_socket s) { ::close(s); }
#endif

// AM2R saves per QuadM slot: staging, adopting saves from before, copying back, erasing.
static void test_am2r_slot_saves() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "quadm_am2r_slots";
    fs::remove_all(root);
    const fs::path dir = root / "game";   // AM2R's save folder
    const std::array<std::string, 3> stores = {(root / "s1" / "save").string(), (root / "s2" / "save").string(),
                                              (root / "s3" / "save").string()};
    auto put = [](const fs::path &p, const std::string &text) {
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary | std::ios::trunc) << text;
    };
    auto read = [](const fs::path &p) {
        std::ifstream f(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    // Before per-slot saves: QuadM slot k was AM2R file k.
    put(dir / "save1", "one");
    put(dir / "save3", "three");
    put(dir / "config.ini", "settings");
    int resume = -1;
    std::string err;
    CHECK(am2r::stage_slot_save(dir.string(), 2, stores, (root / "backup").string(), resume, err));
    CHECK(resume == 0);                                       // slot 2 has no AM2R save yet: new game
    CHECK(read(stores[0]) == "one" && read(stores[2]) == "three");   // the others adopted
    CHECK(read(root / "backup" / "save1") == "one" && read(root / "backup" / "save3") == "three");
    CHECK(!fs::exists(dir / "save1") && !fs::exists(dir / "save3"));
    CHECK(read(dir / "config.ini") == "settings");           // settings untouched
    CHECK(am2r::staged_store(dir.string()) == stores[1]);

    put(dir / "save2", "new game");                           // AM2R saves (the player picked file 2)
    CHECK(am2r::capture_slot_save(dir.string(), 2, stores[1], err) && read(stores[1]) == "new game");

    // Slot 1 next: slot 2's newest save is copied back first (here: already), then slot 1 staged.
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    put(dir / "save2", "saved again, not copied back");      // e.g. the hub died before copying
    CHECK(am2r::stage_slot_save(dir.string(), 1, stores, (root / "backup2").string(), resume, err));
    CHECK(read(stores[1]) == "saved again, not copied back");
    CHECK(resume == 1 && read(dir / "save1") == "one" && !fs::exists(dir / "save2"));
    CHECK(!fs::exists(root / "backup2"));                     // QuadM's own copies aren't backed up
    CHECK(am2r::staged_store(dir.string()) == stores[0]);

    // Erasing slot 3 leaves slot 1's staged save alone; erasing slot 1 removes it.
    am2r::release_slot_save(dir.string(), stores[2]);
    CHECK(fs::exists(dir / "save1"));
    am2r::release_slot_save(dir.string(), stores[0]);
    CHECK(!fs::exists(dir / "save1") && am2r::staged_store(dir.string()).empty());

    // Two extracted releases use the same relative userdata paths and AM2R working folder.
    const auto original_cwd = fs::current_path();
    const std::array<std::string, 3> relative = {"userdata/s1/save", "userdata/s2/save", "userdata/s3/save"};
    const auto first = root / "release-a", second = root / "release-b";
    fs::create_directory(first);
    fs::create_directory(second);
    fs::current_path(first);
    CHECK(am2r::stage_slot_save(dir.string(), 1, relative, "backup", resume, err) && resume == 0);
    CHECK(fs::path(am2r::staged_store(dir.string())) == first / relative[0]);
    put(dir / "save1", "A's progress");
    CHECK(am2r::capture_slot_save(dir.string(), 1, relative[0], err));
    fs::current_path(second);
    am2r::release_slot_save(dir.string(), relative[0]);
    CHECK(!am2r::capture_slot_save(dir.string(), 1, relative[0], err));
    CHECK(am2r::stage_slot_save(dir.string(), 1, relative, "foreign-backup", resume, err) && resume == 0);
    CHECK(read("foreign-backup/save1") == "A's progress" && !fs::exists(relative[0]) && !fs::exists(dir / "save1"));

    // Upgrade from the relative marker written by 0.5.0. It can't identify either release.
    put(dir / "quadm_owner.txt", relative[0] + "\n");
    put(dir / "save1", "old staged progress");
    CHECK(am2r::stage_slot_save(dir.string(), 1, relative, "old-backup", resume, err) && resume == 0);
    CHECK(read("old-backup/save1") == "old staged progress" && !fs::exists(relative[0]));
    fs::current_path(first);
    CHECK(am2r::stage_slot_save(dir.string(), 1, relative, "backup", resume, err) && resume == 1);
    CHECK(read(dir / "save1") == "A's progress");
    fs::current_path(original_cwd);
    fs::remove_all(root);
}

// AM2R's controls kept for both variants: captured from one config.ini, applied to the other,
// only replacing values the file already has.
static void test_am2r_controls() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "quadm_am2r_controls";
    fs::remove_all(root);
    fs::create_directories(root / "multitroid");
    const std::string cu = am2r::config_path(root.string(), false), ms = am2r::config_path(root.string(), true);
    const std::string master = (root / "am2r-controls.ini").string();
    CHECK(ms == (root / "multitroid" / "config.ini").string());
    auto put = [](const std::string &p, const std::string &text) { std::ofstream(p, std::ios::binary | std::ios::trunc) << text; };
    auto read = [](const std::string &p) {
        std::ifstream f(p, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    };
    put(cu, "[Extras]\r\nController=\"0.000000\"\r\n[Control]\r\nKeyboardButtonA=\"90.000000\"\r\nJoystickButtonA=\"3.000000\"\r\n"
             "[Sound]\r\nMusicVolume=\"70.000000\"\r\n");
    const std::string ms_text = "[Control]\r\nJoystickButtonA=\"3.000000\"\r\nKeyboardButtonA=\"90.000000\"\r\n"
                                "[Screen]\r\nCoreXItemDisplay=\"1.000000\"\r\n";
    put(ms, ms_text);
    CHECK(!fs::exists(master));
    CHECK(!am2r::apply_controls(cu, master));             // first run: CU's controls become the master
    CHECK(fs::exists(master));
    // The player swaps A in Community Updates; AM2R closes: captured.
    put(cu, read(cu).replace(read(cu).find("JoystickButtonA=\"3"), 26, "JoystickButtonA=\"4.000000\""));
    CHECK(am2r::capture_controls(cu, master));
    CHECK(!am2r::capture_controls(cu, master));           // nothing new
    // Multisquared next: its older file gets the change, and only that value.
    fs::last_write_time(ms, fs::last_write_time(master) - std::chrono::seconds(10));
    CHECK(am2r::apply_controls(ms, master));
    CHECK(read(ms) == "[Control]\r\nJoystickButtonA=\"4.000000\"\r\nKeyboardButtonA=\"90.000000\"\r\n"
                      "[Screen]\r\nCoreXItemDisplay=\"1.000000\"\r\n");
    CHECK(!am2r::apply_controls(ms, master));             // already the same
    // JoystickID (the controller slot AM2R picked in that run) is never carried over.
    put(cu, read(cu) + "");
    {
        std::string t = read(ms);
        t.replace(t.find("[Control]\r\n") + 11, 0, "JoystickID=\"1.000000\"\r\n");
        put(ms, t);
        std::string c = read(cu);
        c.replace(c.find("[Control]\r\n") + 11, 0, "JoystickID=\"0.000000\"\r\n");
        put(cu, c);
    }
    CHECK(!am2r::capture_controls(cu, master));           // only JoystickID differs: no change
    fs::last_write_time(ms, fs::last_write_time(master) - std::chrono::seconds(10));
    CHECK(!am2r::apply_controls(ms, master));
    CHECK(read(ms).find("JoystickID=\"1.000000\"") != std::string::npos);
    // A variant without a config.ini yet is left alone (AM2R writes a full one itself).
    fs::remove(ms);
    CHECK(!am2r::apply_controls(ms, master) && !fs::exists(ms));
    fs::remove_all(root);
}

// Pretends to be Multisquared: answers SeedReceived 0 until it gets a placement.
static void test_am2r_link() {
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    test_socket srv = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(srv, reinterpret_cast<sockaddr *>(&addr), sizeof addr) == 0);
    CHECK(listen(srv, 1) == 0);
    socklen_t len = sizeof addr;
    getsockname(srv, reinterpret_cast<sockaddr *>(&addr), &len);
    const int port = ntohs(addr.sin_port);

    std::string first_cmd, later_cmd;
    std::thread game([&] {
        test_socket c = accept(srv, nullptr, nullptr);
        std::string buf;
        bool seeded = false;
        for (int replies = 0; replies < 3;) {
            char chunk[65536];
            const int n = int(recv(c, chunk, sizeof chunk, 0));
            if (n <= 0) break;
            buf.append(chunk, size_t(n));
            size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                const std::string line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                if (replies == 0) first_cmd = line;
                else later_cmd = line;
                if (line.find("\"locations\"") != std::string::npos) seeded = true;
                const std::string reply = std::string("{ \"SeedReceived\": ") + (seeded ? "1.0" : "0.0") +
                                          ", \"GameCompleted\": 0.0, \"SlotName\": \"T\", \"Items\": [ " +
                                          (seeded ? "3.000000, 310.000000" : "") + " ] }\n";
                send(c, reply.data(), int(reply.size()), 0);
                ++replies;
            }
        }
        close_test_socket(c);
    });

    am2r::Link link;
    link.start(am2r::test_placement_message(), port, 10);
    bool seeded = false;
    for (int i = 0; i < 300 && !seeded; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        seeded = link.status().seed_received && !later_cmd.empty();
    }
    game.join();
    link.stop();
    close_test_socket(srv);
    CHECK(seeded);
    CHECK(first_cmd.find("\"cmd\":\"locations\"") != std::string::npos);
    CHECK(later_cmd == "{\"cmd\":\"items\",\"items\":[3,19]}");   // Space Jump's own item, a Metroid
    CHECK(link.status().slot_name == "T");
    CHECK(link.status().items_sent == 2);
#if defined(_WIN32)
    WSACleanup();
#endif
}

// A parked link keeps its connection but sends nothing; unparked, it asks again.
static void test_am2r_link_park() {
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    test_socket srv = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    CHECK(bind(srv, reinterpret_cast<sockaddr *>(&addr), sizeof addr) == 0);
    CHECK(listen(srv, 1) == 0);
    socklen_t len = sizeof addr;
    getsockname(srv, reinterpret_cast<sockaddr *>(&addr), &len);
    const int port = ntohs(addr.sin_port);

    std::atomic<int> lines{0}, accepts{0};
    std::atomic<bool> done{false};
    std::thread game([&] {
        test_socket c = accept(srv, nullptr, nullptr);
        ++accepts;
#if defined(_WIN32)
        DWORD tv = 100;
#else
        timeval tv{0, 100000};
#endif
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof tv);
        std::string buf;
        while (!done) {
            char chunk[65536];
            const int n = int(recv(c, chunk, sizeof chunk, 0));
            if (n == 0) break;
            if (n < 0) continue;   // timeout
            buf.append(chunk, size_t(n));
            size_t nl;
            while ((nl = buf.find('\n')) != std::string::npos) {
                buf.erase(0, nl + 1);
                ++lines;
                const std::string reply = "{ \"SeedReceived\": 1.0, \"GameCompleted\": 0.0, \"SlotName\": \"T\", \"Items\": [ ] }\n";
                send(c, reply.data(), int(reply.size()), 0);
            }
        }
        close_test_socket(c);
    });

    am2r::Link link;
    link.start(am2r::test_placement_message(), port, 10);
    for (int i = 0; i < 300 && lines < 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(lines >= 3);
    link.park(true);
    CHECK(link.status().parked);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));   // a request in flight finishes
    const int at_park = lines;
    std::this_thread::sleep_for(std::chrono::milliseconds(400));
    CHECK(lines == at_park);
    CHECK(link.status().connected);
    link.park(false);
    CHECK(!link.status().parked);
    for (int i = 0; i < 300 && lines < at_park + 3; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    CHECK(lines >= at_park + 3);
    CHECK(accepts == 1);   // same connection throughout
    done = true;
    link.stop();
    game.join();
    close_test_socket(srv);
#if defined(_WIN32)
    WSACleanup();
#endif
}

#if !defined(_WIN32)
static char proc_state(int pid) {   // R, S, T (stopped), Z, ... ; 0 = gone
    std::ifstream f("/proc/" + std::to_string(pid) + "/stat");
    std::string stat;
    std::getline(f, stat);
    const size_t p = stat.rfind(')');
    return p == std::string::npos || p + 2 >= stat.size() ? 0 : stat[p + 2];
}

// Waits until `pid` has exec'd /bin/sleep (so its PR_SET_PDEATHSIG is set and it is idle).
static bool wait_for_sleep(int pid) {
    for (int i = 0; i < 200; ++i) {
        std::ifstream f("/proc/" + std::to_string(pid) + "/comm");
        std::string comm;
        std::getline(f, comm);
        if (comm == "sleep" && proc_state(pid) == 'S') return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

// Parking freezes and thaws a child; a child dies with the process that started it.
static void test_child_process() {
    {
        ChildProcess child;
        std::string err;
        CHECK(child.start("/bin/sleep", {"30"}, "", err));
        // The child's pid isn't exposed; find it as our only /bin/sleep child.
        int pid = 0;
        for (const auto &e : std::filesystem::directory_iterator("/proc")) {
            const std::string name = e.path().filename().string();
            if (name.find_first_not_of("0123456789") != std::string::npos) continue;
            std::ifstream st(e.path() / "stat");
            std::string line;
            std::getline(st, line);
            const size_t p = line.rfind(')');
            if (p == std::string::npos) continue;
            int ppid = 0;
            char state = 0;
            if (std::sscanf(line.c_str() + p + 2, "%c %d", &state, &ppid) == 2 && ppid == getpid()) pid = std::stoi(name);
        }
        CHECK(pid > 0);
        CHECK(wait_for_sleep(pid));
        CHECK(child.suspend() && child.suspended());
        for (int i = 0; i < 100 && proc_state(pid) != 'T'; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        CHECK(proc_state(pid) == 'T');
        CHECK(child.running());   // stopped is still running
        CHECK(child.resume() && !child.suspended());
        for (int i = 0; i < 100 && proc_state(pid) == 'T'; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const char thawed = proc_state(pid);
        if (thawed != 'S' && thawed != 'R') std::fprintf(stderr, "thawed child %d state %c\n", pid, thawed ? thawed : '0');
        CHECK(thawed == 'S' || thawed == 'R');
        CHECK(child.suspend());
        child.terminate(1000);    // resumes it so SIGTERM is delivered
        CHECK(!child.running());
        CHECK(proc_state(pid) == 0);
    }
    {
        ChildProcess bad;
        std::string err;
        CHECK(!bad.start("/nonexistent/quadm-runner", {}, "", err));
        CHECK(err.find("No such file") != std::string::npos);
        CHECK(!bad.running());
    }
    // PR_SET_PDEATHSIG: a middle process starts a child and dies without cleaning up.
    int fds[2];
    CHECK(pipe(fds) == 0);
    const pid_t middle = fork();
    if (middle == 0) {
        ChildProcess child;
        std::string err;
        child.start("/bin/sleep", {"30"}, "", err);
        // Report the grandchild: it is this process's only child.
        int gc = 0;
        for (const auto &e : std::filesystem::directory_iterator("/proc")) {
            const std::string name = e.path().filename().string();
            if (name.find_first_not_of("0123456789") != std::string::npos) continue;
            std::ifstream st(e.path() / "stat");
            std::string line;
            std::getline(st, line);
            const size_t p = line.rfind(')');
            int ppid = 0;
            char state = 0;
            if (p != std::string::npos && std::sscanf(line.c_str() + p + 2, "%c %d", &state, &ppid) == 2 &&
                ppid == getpid())
                gc = std::stoi(name);
        }
        if (gc) wait_for_sleep(gc);
        child.suspend();   // parked children die too
        if (write(fds[1], &gc, sizeof gc) != sizeof gc) _exit(2);
        _exit(0);   // no destructors: the hub crashing
    }
    int gc = 0;
    CHECK(read(fds[0], &gc, sizeof gc) == sizeof gc);
    close(fds[0]);
    close(fds[1]);
    waitpid(middle, nullptr, 0);
    CHECK(gc > 0);
    char st = 'S';
    for (int i = 0; i < 200 && (st = proc_state(gc)) != 0 && st != 'Z'; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (!(st == 0 || st == 'Z')) std::fprintf(stderr, "grandchild %d state %c\n", gc, st);
    CHECK(st == 0 || st == 'Z');
    if (st != 0 && st != 'Z') kill(gc, SIGKILL);
}
#endif

// QuadM slots: which in-game file a save changed, and which files hold saves.
static void test_slots() {
    std::vector<uint8_t> before(0x8000, 0xFF), after;
    CHECK(!slot_has_data(GameId::M4, before.data(), before.size(), 1));
    after = before;
    after[0x200 + 0x2400 * 1 + 5] = 0x42;   // Fusion file 2
    CHECK(changed_slot(GameId::M4, before.data(), before.size(), after.data(), after.size()) == 2);
    CHECK(slot_has_data(GameId::M4, after.data(), after.size(), 2));
    CHECK(!slot_has_data(GameId::M4, after.data(), after.size(), 1));
    after[0x200 + 0x1200 + 3] = 0x10;       // Fusion file 1's backup copy: not a file change
    after[0x200 + 0x2400 * 1 + 5] = 0xFF;
    CHECK(changed_slot(GameId::M4, before.data(), before.size(), after.data(), after.size()) == 0);

    std::vector<uint8_t> sm(0x2000, 0), sm2;
    sm2 = sm;
    sm2[0x10 + 0x65C * 2 + 100] = 7;        // Super Metroid file 3
    sm2[0x0004] = 1;                        // its checksum, outside the files
    CHECK(changed_slot(GameId::M3, sm.data(), sm.size(), sm2.data(), sm2.size()) == 3);
    CHECK(slot_has_data(GameId::M3, sm2.data(), sm2.size(), 3));
    sm2 = sm;
    sm2[0x1410] = 7;   // third rotating MapRandomizer file
    CHECK(slot_has_data(GameId::M3, sm2.data(), sm2.size(), 3, true));
    CHECK(!slot_has_data(GameId::M3, sm2.data(), sm2.size(), 2, true));

    // mGBA before save-type detection: the "before" image is 128 KB, the new one 32 KB.
    std::vector<uint8_t> big(0x20000, 0xFF), small(0x8000, 0xFF);
    small[128 + 4640 * 0 + 1] = 'E';        // Zero Mission file 1
    CHECK(changed_slot(GameId::M1, big.data(), big.size(), small.data(), small.size()) == 1);
    CHECK(changed_slot(GameId::M2, big.data(), big.size(), small.data(), small.size()) == 0);
    CHECK(slot_layout(GameId::M2) == nullptr);

    // Erasing: file and backup blanked, the other files untouched.
    std::vector<uint8_t> zm(0x8000, 0xFF);
    for (int f = 0; f < 3; ++f) {
        zm[128 + 4640 * size_t(f)] = 'Z';     // file f
        zm[14048 + 4640 * size_t(f)] = 'Z';   // its backup
    }
    CHECK(erase_slot(GameId::M1, zm, 2));
    CHECK(!slot_has_data(GameId::M1, zm.data(), zm.size(), 2) && zm[14048 + 4640] == 0xFF);
    CHECK(slot_has_data(GameId::M1, zm.data(), zm.size(), 1) && slot_has_data(GameId::M1, zm.data(), zm.size(), 3));
    std::vector<uint8_t> fu(0x8000, 0xFF);
    fu[0x200 + 0x2400 * 2 + 9] = 1;
    fu[0x200 + 0x1200 + 0x2400 * 2 + 9] = 1;
    CHECK(erase_slot(GameId::M4, fu, 3));
    CHECK(fu[0x200 + 0x2400 * 2 + 9] == 0xFF && fu[0x200 + 0x1200 + 0x2400 * 2 + 9] == 0xFF);
    std::vector<uint8_t> smx(0x2000, 0);
    smx[0x10 + 5] = 3;
    smx[0] = 0x97, smx[1] = 0xEE, smx[0x1FF0] = 0x97, smx[0x1FF1] = 0xEE;
    CHECK(erase_slot(GameId::M3, smx, 1));
    CHECK(smx[0x10 + 5] == 0 && smx[0] == 0xFF && smx[1] == 0xFF && smx[0x1FF0] == 0xFF && smx[0x1FF9] == 0xFF);
    CHECK(!erase_slot(GameId::M2, smx, 1));
}

// Seed records: round trip, and the travel-mode switching rule (DECISIONS.md #16).
static void test_seed() {
    namespace fs = std::filesystem;
    const fs::path p = fs::temp_directory_path() / "quadm_seed_test.cfg";
    SeedRecord a = SeedRecord::fresh(Mode::Vanilla, Travel::Realistic, "0.4.0");
    CHECK(a.logic_travel == Travel::Realistic && !a.created.empty());
    SeedRecord b = SeedRecord::fresh(Mode::Vanilla, Travel::Realistic, "0.4.0");
    CHECK(a.seed != b.seed);   // 64 random bits each
    a.travel = Travel::Permissive;
    a.am2r = "multisquared";
    CHECK(write_seed(p.string(), a));
    SeedRecord r;
    CHECK(read_seed(p.string(), r));
    CHECK(r.seed == a.seed && r.mode == Mode::Vanilla && r.travel == Travel::Permissive &&
          r.logic_travel == Travel::Realistic && r.am2r == "multisquared" && r.created == a.created && !r.adopted);
    CHECK(r.format == 3 && !r.any_randomized());   // Vanilla: no game randomized
    CHECK(r.played_count() == 4);                  // every game played by default
    fs::remove(p);
    CHECK(!read_seed(p.string(), r));

    // Per-game randomized flags: defaults per mode, round trip, format-1 records, unknown tags.
    SeedRecord pool = SeedRecord::fresh(Mode::SingleWorldPool, Travel::Realistic, "0.4.0");
    CHECK(pool.is_randomized("m1") && pool.is_randomized("m2") && pool.is_randomized("m3") &&
          pool.is_randomized("m4") && !pool.is_randomized("m5") && pool.am2r == "multisquared");
    pool.randomized = {false, true, false, true};   // AM2R and Fusion only
    CHECK(write_seed(p.string(), pool));
    {
        std::ifstream f(p);
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(text.find("\nrandomized=m2,m4\n") != std::string::npos);
    }
    CHECK(read_seed(p.string(), r));
    CHECK((r.randomized == std::array<bool, 4>{false, true, false, true}) && r.mode == Mode::SingleWorldPool);
    pool.randomized = {};                           // a randomized mode with every game vanilla
    CHECK(write_seed(p.string(), pool) && read_seed(p.string(), r) && !r.any_randomized());
    auto write_text = [&](const char *text) { std::ofstream(p, std::ios::trunc) << text; };
    write_text("format=1\nseed=5\nmode=single-world-pool\n");   // before per-game flags
    CHECK(read_seed(p.string(), r) && r.format == 1 && r.is_randomized("m1") && r.is_randomized("m4"));
    write_text("format=1\nseed=5\nmode=vanilla\n");
    CHECK(read_seed(p.string(), r) && !r.any_randomized());
    write_text("format=2\nseed=5\nmode=vanilla\nrandomized=m1,m9\n");
    CHECK(!read_seed(p.string(), r));               // a game this QuadM doesn't know

    // Games played (DECISIONS.md #40): any combination; an off game is never randomized.
    SeedRecord some = SeedRecord::fresh(Mode::MultiWorldPool, Travel::Realistic, "0.4.0");
    some.set_played({true, false, true, false});    // Zero Mission and Super Metroid only
    CHECK(some.is_randomized("m1") && !some.is_randomized("m2") && some.am2r == "community-updates");
    CHECK(write_seed(p.string(), some));
    {
        std::ifstream f(p);
        const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        CHECK(text.find("\ngames=m1,m3\n") != std::string::npos && text.find("\nrandomized=m1,m3\n") != std::string::npos);
    }
    CHECK(read_seed(p.string(), r) && r.played_count() == 2 && r.is_played("m3") && !r.is_played("m4"));
    write_text("format=2\nseed=5\nmode=single-world-pool\nrandomized=m1,m2\n");   // before #40: all four
    CHECK(read_seed(p.string(), r) && r.played_count() == 4);
    write_text("format=3\nseed=5\nmode=single-world-pool\nrandomized=m1,m2\ngames=m1\n");
    CHECK(read_seed(p.string(), r) && r.is_randomized("m1") && !r.is_randomized("m2"));   // off: not randomized
    write_text("format=3\nseed=5\nmode=vanilla\ngames=m1,m7\n");
    CHECK(!read_seed(p.string(), r));
    fs::remove(p);

    SeedRecord s;   // Realistic logic: switch freely between Realistic and Permissive
    CHECK(travel_switch_check(s, Travel::Permissive).empty());
    s.travel = Travel::Permissive;
    CHECK(travel_switch_check(s, Travel::Realistic).empty());
    CHECK(!travel_switch_check(s, Travel::Speed).empty());   // Speed is fixed per seed
    s.logic_travel = Travel::Permissive;                     // Permissive logic: no way back
    CHECK(!travel_switch_check(s, Travel::Realistic).empty());
    SeedRecord sp = SeedRecord::fresh(Mode::Vanilla, Travel::Speed, "0.4.0");
    CHECK(sp.logic_travel == Travel::Speed && !travel_switch_check(sp, Travel::Permissive).empty());

    CHECK(save_offers_travel(Travel::Realistic, true) && !save_offers_travel(Travel::Realistic, false));
    CHECK(save_offers_travel(Travel::Permissive, false) && save_offers_travel(Travel::Speed, false));
}

static void test_json() {
    Json j = Json::parse(R"({"a": [1, 2.5, "x\u00e9\n"], "b": {"c": true, "d": null}, "e": -3})");
    CHECK(j["a"].size() == 3);
    CHECK(j["a"][1].as_number() == 2.5);
    CHECK(j["a"][2].as_string() == "x\xc3\xa9\n");
    CHECK(j["b"]["c"].as_bool());
    CHECK(j["b"]["d"].is_null());
    CHECK(j["missing"].is_null());
    CHECK(j.members()[2].first == "e");  // key order kept
    Json back = Json::parse(j.dump(1));
    CHECK(back.dump() == j.dump());
    bool threw = false;
    try { Json::parse("{\"a\": }"); } catch (const std::exception &) { threw = true; }
    CHECK(threw);
}

// Zero Mission writer codecs: output must equal the upstream Python lz10/rle (vectors from
// tools/patch: the same generator run through the apworld's patcher.lz10 / patcher.rle).
static std::vector<uint8_t> codec_input(size_t n) {
    uint32_t x = 12345;
    std::vector<uint8_t> out;
    while (out.size() < n) {
        x = (x * 1103515245u + 12345u) & 0x7fffffff;
        uint32_t r = (x >> 16) & 0xff;
        if (r < 64) {
            out.insert(out.end(), r % 23 + 1, static_cast<uint8_t>(r & 7));
        } else if (r < 128 && out.size() > 40) {
            size_t back = r % 40 + 1, len = std::min<size_t>(r % 17 + 3, back);
            std::vector<uint8_t> copy(out.end() - static_cast<long>(back), out.end() - static_cast<long>(back) + static_cast<long>(len));
            out.insert(out.end(), copy.begin(), copy.end());
        } else {
            out.push_back(static_cast<uint8_t>(r & 0x3f));
        }
    }
    out.resize(n);
    return out;
}

// Zero Mission's sprites for other games' items (the apworld's look-alikes, when fetched).
static void test_mzm_offworld_sprites() {
    const std::string apworld = std::string(QUADM_SOURCE_DIR) + "/deps/src/mzm-apworld";
    CHECK(mzm::offworld_sprite(apworld, "m2", "Metroid", true) == "Metroid DNA");
    CHECK(mzm::offworld_sprite(apworld, "m2", "Hi Jump", true) == "Hi-Jump");
    CHECK(mzm::offworld_sprite("", "m4", "Level 1 Keycard", true) == "AP Progression");
    CHECK(mzm::offworld_sprite("", "m3", "Missile", false) == "AP Logo");
    if (!std::filesystem::exists(apworld + "/item_sprites.py")) return;
    CHECK(mzm::offworld_sprite(apworld, "m3", "Grappling Beam", true) == "Grapple Beam");
    CHECK(mzm::offworld_sprite(apworld, "m3", "Missile", true) == "Missile Tank");
    CHECK(mzm::offworld_sprite(apworld, "m4", "Wide Beam", true) == "Spazer");
    CHECK(mzm::offworld_sprite(apworld, "m4", "Level 1 Keycard", false) == "AP Logo");
}

// Logic presets (DECISIONS.md #48-#50, #57): each game's file names, defaults and the files that
// keep old seeds' meaning (<tag>.json); every preset's file loads.
static void test_logic_presets() {
    using randomize::LogicChoice;
    CHECK(randomize::logic_file("m2", LogicChoice{}) == "m2-medium.json");   // the default
    CHECK(randomize::logic_file("m2", LogicChoice{"hard"}) == "m2.json");    // as before presets
    CHECK(randomize::logic_file("m4", LogicChoice{}) == "m4-medium.json" && randomize::logic_file("m4", LogicChoice{"easy"}) == "m4.json");
    CHECK(randomize::logic_file("m3", LogicChoice{}).empty() && randomize::logic_file("m1", LogicChoice{}) == "m1.json");
    CHECK(randomize::logic_file("m3", LogicChoice{"regular"}) == "m3.json");
    const std::string dir = std::string(QUADM_SOURCE_DIR) + "/data/logic/";
    for (const char *tag : {"m1", "m2", "m3", "m4"}) {
        const std::vector<std::string> presets = randomize::logic_presets(tag);
        for (const auto &p : presets) {
            const std::string f = dir + randomize::logic_file(tag, LogicChoice{p});
            if (!std::filesystem::is_regular_file(f)) continue;
            logic::Game g;
            std::string err;
            CHECK(logic::load_game_file(f, g, err));
        }
    }
    // AM2R Medium: The Tower's Xander needs a Super Missile there, not in Hard
    if (!std::filesystem::exists(dir + "m2-medium.json")) return;
    logic::Game med, hard;
    std::string err;
    CHECK(logic::load_game_file(dir + "m2-medium.json", med, err) && logic::load_game_file(dir + "m2.json", hard, err));
    auto reach_with = [](const logic::Game &g, std::initializer_list<const char *> items) {
        logic::Inventory inv(g.items.size(), 0);
        for (const char *i : items) inv[static_cast<size_t>(g.item_ids.at(i))] += 1;
        const auto r = logic::sweep(g, inv, nullptr, nullptr);
        return bool(r.reach.loc[static_cast<size_t>(g.location_ids.at("The Tower: Xander"))]);
    };
    CHECK(reach_with(hard, {"Space Jump"}) && !reach_with(med, {"Space Jump"}) && reach_with(med, {"Space Jump", "Super Missile"}));
}

static void test_maprando_delivery(const std::string &core_path) {
    delivery::Paths paths;
    paths.patch = std::string(QUADM_SOURCE_DIR) + "/data/patch";
    std::string err;
    auto sm = delivery::make_client("m3", paths, err, true);
    LibretroCore core;
    if (!sm || !core.open(core_path, ".", ".", {}, err) || !core.load_game("test.bin", {1}, err)) {
        CHECK(false);
        return;
    }
    size_t size;
    auto *ram = core.memory(RETRO_MEMORY_SYSTEM_RAM, size);
    if (!ram || size < 0xD884) { CHECK(false); return; }
    std::fill(ram, ram + size, 0);
    ram[0xD870] = 0x80;   // vanilla Bomb Torizo check ID 7
    std::vector<std::string> checks;
    sm->read_checks(core, checks);
    CHECK(checks.empty());
    ram[0x0998] = 8;
    sm->read_checks(core, checks);
    CHECK(checks == std::vector<std::string>{"Bomb"});
    std::vector<delivery::Owed> owed = {{"Morph Ball","m2","",""}, {"Missile","m1","",""}, {"Missile","m3","Bomb",""}};
    sm->grant(core, owed);
    CHECK(ram[0x09A4] == 4 && ram[0x09A2] == 4);
    CHECK(ram[0x09C8] == 10 && ram[0x09C6] == 10);
    ram[0x09A2] = 0;   // manually unequip and spend a missile
    ram[0x09C6] = 9;
    sm->grant(core, owed);
    CHECK(ram[0x09A2] == 0 && ram[0x09C6] == 9);
    ram[0xD870] = ram[0x09C8] = ram[0x09C6] = 0;   // restore an older in-game save
    sm->grant(core, owed);
    CHECK(ram[0x09C8] == 5 && ram[0x09C6] == 5);

    // A snapshot with X-Ray already owned and selected, followed by a fresh remote Grapple.
    const auto word = [&](unsigned addr) { return ram[addr] | (ram[addr + 1] << 8); };
    ram[0x09A3] = ram[0x09A5] = 0x80;
    ram[0x09D2] = 5;
    ram[0xC636] = ram[0xC630] = 0x0F;
    ram[0xC637] = 0x10;  // a blank tile recolored by the game's HUD selection routine
    owed.push_back({"X-Ray Scope","m2","",""});
    owed.push_back({"Grappling Beam","m1","",""});
    sm->grant(core, owed);
    CHECK(word(0xC636) == 0x303A && word(0xC638) == 0x703A);
    CHECK(word(0xC676) == 0x303B && word(0xC678) == 0x703B);
    CHECK(word(0xC630) == 0x3438 && word(0xC632) == 0x7438);
    CHECK(word(0xC670) == 0x3439 && word(0xC672) == 0x7439);
    ram[0x09D2] = 4;
    sm->grant(core, owed);
    CHECK(word(0xC636) == 0x303A && word(0xC630) == 0x3438);  // leave installed icons to SM
}

// The native backend is built separately on the experiment branch. These paths
// exercise ROM-independent generation when its data and executable are present.
static void test_sm_setup() {
    SmSetup wizard;
    CHECK(wizard.label(0).find("VARIA Randomizer") != std::string::npos);
    CHECK(wizard.advance() && wizard.rows() == 1 && wizard.choice().preset == "regular");
    CHECK(randomize::logic_file("m3", wizard.choice()) == "m3.json");
    CHECK(wizard.back());
    wizard.change(0, 1);
    CHECK(wizard.label(0).find("Experimental") != std::string::npos);
    CHECK(!wizard.back() && wizard.advance() && wizard.rows() == 3);
    const auto defaults = wizard.choice();
    CHECK(defaults.preset == "Basic" && defaults.progression == "Normal");
    CHECK(defaults.map.quality == "Default" && defaults.map.objectives == "Bosses");
    CHECK(defaults.map.layout == "Vanilla" && defaults.map.doors == "Ammo" && defaults.map.start == "Ship" && defaults.map.animals == "No");
    wizard.change(2, -1);
    CHECK(wizard.choice().map.quality == "Low");
    CHECK(wizard.advance());
    CHECK(wizard.rows() == 3 && wizard.choice().map.source == "Local");
    wizard.change(0, -1);
    wizard.change(1, 1);
    wizard.change(2, 1);
    CHECK(wizard.label(1).find("Small") != std::string::npos);
    CHECK(wizard.rows() == 3 && wizard.choice().map.source == "Local");
    for (const char *layout : {"Familiar", "Standard", "Wild", "Vanilla", "Small"}) {
        wizard.change(1, 1);
        CHECK(wizard.choice().map.layout == layout);
        CHECK(wizard.choice().map.source == "Local");
    }
    wizard.change(1, -1);
    CHECK(wizard.choice().map.layout == "Vanilla");
    wizard.change(1, 1);
    CHECK(wizard.advance());
    wizard.change(0, 1);
    wizard.change(1, -1);
    CHECK(!wizard.advance());
    const auto map = wizard.choice().map;
    CHECK(map.layout == "Small" && map.objectives == "None" && map.doors == "Beam" && map.start == "Random" && map.animals == "Random");
    CHECK(wizard.back() && wizard.back() && wizard.back());
    wizard.change(0, -1);
    CHECK(wizard.advance() && wizard.rows() == 1 && wizard.choice().preset == "regular");
    for (const char *preset : {"veteran", "expert", "master", "newbie", "casual", "regular"}) {
        wizard.change(0, 1);
        CHECK(wizard.choice().preset == preset && !randomize::logic_file("m3", wizard.choice()).empty());
    }
    CHECK(!wizard.advance());
    wizard.open(true);
    CHECK(wizard.back());
    wizard.change(0, 1);
    wizard.open(true);
    CHECK(wizard.rows() == 2 && wizard.choice().map.quality == "Low");
}

static void test_maprando_seeds() {
    namespace fs = std::filesystem;
    const fs::path root(QUADM_SOURCE_DIR);
    fs::path helper = root / "build" / "quadm-maprando";
#ifdef _WIN32
    helper += ".exe";
#endif
    if (!fs::is_regular_file(helper)) return;
    randomize::Dirs dirs;
    dirs.logic = (root / "data" / "logic").string();
    for (bool shared : {false, true}) {
        std::array<randomize::LogicChoice, 4> choices{};
        if (shared) {
            choices[2].preset = "Very Hard";
            choices[2].progression = "Technical";
            choices[2].map = {"High", "Chozos", "Beam", "Random", "Yes", "Small"};
        }
        const std::array<bool, 4> games{shared, shared, true, shared};
        randomize::SharedOptions opts;
        Json seed;
        std::string error, spoiler;
        if (!randomize::make_seed_file(dirs, 4660, games, "test", seed, error, nullptr, true, false,
                                       true, games, shared ? &opts : nullptr, choices)) {
            std::fprintf(stderr, "MapRandomizer fixture: %s\n", error.c_str());
            CHECK(false);
            return;
        }
        const auto &m3 = seed["games"]["m3"];
        CHECK(shared ? (m3["placements"].size() > 0 && m3["placements"].size() < 100) : m3["placements"].size() == 100);
        CHECK(m3["logic"]["backend"].as_string() == "maprando");
        const auto &settings = m3["maprando"]["settings"];
        CHECK(settings["map_settings"]["preset"].as_string() == (shared ? "Small" : "Vanilla") &&
              settings["quality_of_life_settings"]["item_markers"].as_string() == (shared ? "4-Tiered" : "3-Tiered"));
        CHECK(settings["item_progression_settings"]["preset"].as_string() == (shared ? "Technical" : "Normal"));
        CHECK(settings["skill_assumption_settings"]["preset"].as_string() == (shared ? "Very Hard" : "Basic"));
        CHECK(m3["maprando"]["quality_preset"].as_string() == (shared ? "High" : "Default"));
        CHECK(settings["objective_settings"]["preset"].as_string() == (shared ? "Chozos" : "Bosses"));
        CHECK(settings["doors_settings"]["preset"].as_string() == (shared ? "Beam" : "Ammo"));
        CHECK(settings["start_location_settings"]["mode"].as_string() == (shared ? "Random" : "Ship"));
        CHECK(m3["maprando"]["plan"]["save_animals"].as_string() == (shared ? "Yes" : "No"));
        const auto start = m3["maprando"]["plan"]["start_location"]["name"].as_string();
        CHECK(m3["maprando"]["logic"]["start"]["region"].as_string() == (start == "Ship" ? "Landing Site" : start));
        bool foreign = false;
        for (const auto &[name, p] : m3["placements"].members()) {
            CHECK(m3["maprando"]["logic"]["locations"][name]["id"].is_number());
            if (p["game"].as_string() != "m3") foreign = true;
        }
        CHECK(foreign == shared);
        CHECK(randomize::location_label(seed, "m3", "Missile (Crateria middle)") == "230 Missile Room");
        CHECK(randomize::location_label(Json::object(), "m3", "Missile (Crateria middle)") == "The Final Missile");
        CHECK(randomize::location_label(seed, "m3", "Morphing Ball") == "Morph Ball Room / Right Item");
        if (!shared) {
            Json replay;
            CHECK(randomize::make_seed_file(dirs, 4660, games, "test", replay, error, nullptr, true, false,
                                            true, games, nullptr, choices) && replay.dump() == seed.dump());
        }
        hint::RegionHints hints;
        CHECK(hints.load(dirs.logic, seed, error) && randomize::spoiler_text(dirs, seed, spoiler, error));
        if (shared) {
            Json vanilla;
            CHECK(read_json_file(dirs.logic + "/vanilla_hint_checks.json", vanilla, error));
            for (const auto &entry : vanilla["m3"].members()) {
                const auto &check = entry.second.as_string();
                if (!m3["placements"].contains(check)) CHECK(hints.at("m3", check).empty());
            }
        }
        CHECK(spoiler.find(shared ? "MapRandomizer (Very Hard / Technical" : "MapRandomizer (Basic / Normal") != std::string::npos);
    }
}

// Multi-world delivery: the ledger, what each game is owed, and the clients' data (when fetched).
// The next-item hint (#36, #56) only names what is reachable with the items received; majors
// first, then the first copy of each expansion type, Metroids only once they are all a game still
// needs; it is done once every needed item is checked.
static void test_hint() {
    randomize::Dirs dirs;
    dirs.logic = std::string(QUADM_SOURCE_DIR) + "/data/logic";
    for (const char *tag : {"m1", "m2", "m3", "m4"})
        if (!std::filesystem::exists(dirs.logic + "/" + tag + ".json")) return;
    Json seed;
    std::string err;
    CHECK(make_varia_fixture(dirs, 7, {true, true, true, true}, "test", seed, err, nullptr, true));
    hint::RegionHints station;
    CHECK(station.load(dirs.logic, seed, err));
    const auto &infants = station.fusion_stations().at(mf::HintStation::OperationsDeck);
    CHECK(infants.size() == 5);
    for (const auto &line : infants) CHECK(line.find(", ") != std::string::npos);
    hint::Hints hints;
    CHECK(hints.load(dirs.logic, seed, err));
    delivery::Ledger ledger;
    hint::Hint h = hints.next(seed, ledger);
    CHECK(h.state == hint::Hint::Next && h.sphere == 1 && h.tier == 1);
    // own_game_m1: ZM's Morph Ball at Brinstar Morph Ball, the major item of sphere 1
    CHECK(h.at == "m1" && h.location == "Brinstar Morph Ball" && h.major && h.area == "Brinstar");
    CHECK(h.soft() == "Something important in Zero Mission: Brinstar.");
    CHECK(h.full() == "Morph Ball (M1) at Zero Mission, Brinstar Morph Ball.");
    auto owns = [&](const std::string &tag, const std::string &item) {
        for (const auto &o : delivery::owed(seed, ledger, tag))
            if (o.item == item) return true;
        return false;
    };
    int steps = 0, metroids = 0, fallbacks = 0;
    while (h.state == hint::Hint::Next && steps < 3000) {
        CHECK(!h.area.empty() && h.tier >= 1 && h.tier <= 4);
        if (h.tier == 2) CHECK(!h.major && !owns(h.owner, h.item));   // a first copy
        if (h.item == "Metroid" || h.item == "Infant Metroid") {
            ++metroids;
            CHECK(h.tier == 3);   // only in that game's late game
        }
        if (h.tier == 4) ++fallbacks;
        if (h.tier == 1) CHECK(h.major);
        CHECK(ledger.add(h.at, h.location));
        h = hints.next(seed, ledger);
        ++steps;
    }
    CHECK(h.state == hint::Hint::Done && steps > 20);
    // Metroids are hinted (only) until the gates they open are met: AM2R's 46, Fusion's 5
    CHECK(metroids >= 46 + 5 - 10);
    CHECK(fallbacks < steps / 3);   // extra copies only when a game is stuck on a count
    CHECK(hint::area_of("m4", "Sector 2 (TRO) -- Data Courtyard", Json()) == "Sector 2 (TRO)");

    // An Archipelago slot (#62): the same seed hints as before...
    delivery::Ledger ap_ledger;
    ap_ledger.set_archipelago(true);
    CHECK(hints.next(seed, ap_ledger).state == hint::Hint::Next);
    // ...but with every item it needs in other worlds, it waits rather than saying "done" (or
    // pointing past what it can reach, as offline does)
    Json away = seed, away_games = Json::object();
    for (const char *tag : {"m1", "m2", "m3", "m4"}) {
        Json placements = Json::object();
        for (const auto &[loc, p] : seed["games"][tag]["placements"].members()) {
            Json q = Json::object();
            q.set("game", "ap");
            q.set("item", "Hookshot");
            q.set("player", "Link");
            q.set("progression", true);
            placements.set(loc, q);
        }
        Json g = seed["games"][tag];
        g.set("placements", placements);
        away_games.set(tag, g);
    }
    away.set("games", away_games);
    hint::Hints away_hints;
    CHECK(away_hints.load(dirs.logic, away, err));
    h = away_hints.next(away, ap_ledger);
    CHECK(h.state == hint::Hint::Waiting && h.soft() == "Your next item is in another player's world.");
    for (const char *tag : {"m1", "m2", "m3", "m4"}) ap_ledger.finish(tag);
    CHECK(away_hints.next(away, ap_ledger).state == hint::Hint::Done);   // nothing left to wait for
    CHECK(away_hints.next(away, delivery::Ledger()).state == hint::Hint::Done);   // offline: as before
    CHECK(hint::area_of("m2", "Golden Temple: Spider Ball", Json()) == "Golden Temple");
}

static void test_region_hints() {
    const std::string logic = std::string(QUADM_SOURCE_DIR) + "/data/logic";
    Json seed = Json::parse(R"json({
      "mode":"multi_world_pool",
      "games":{
        "m3":{"randomized":true,"placements":{
          "Bomb":{"game":"m4","item":"Level 2 Keycard"},
          "Missile (Crateria moat)":{"game":"m4","item":"Plasma Beam"},
          "Ice Beam":{"game":"m4","item":"Power Bomb Data"},
          "Morphing Ball":{"game":"m4","item":"Infant Metroid"}}},
        "m4":{"randomized":true,"placements":{
          "Sector 2 (TRO) -- Kago Room":{"game":"m3","item":"Plasma Beam"},
          "Main Deck -- Attic":{"game":"m4","item":"Ice Missile"},
          "Main Deck -- Cubby Hole":{"game":"m4","item":"Level 1 Keycard"},
          "Sector 3 (PYR) -- Level 2 Security Room":{"game":"m4","item":"Level 4 Keycard"},
          "Sector 2 (TRO) -- Level 1 Security Room":{"game":"m4","item":"Level 3 Keycard"},
          "Main Deck -- Habitation Deck":{"game":"m4","item":"Infant Metroid"},
          "Main Deck -- Quarantine Bay":{"game":"m4","item":"Infant Metroid"},
          "Sector 5 (ARC) -- Data Room":{"game":"m2","item":"Metroid"}}}
      }})json");
    hint::RegionHints hints;
    std::string err;
    CHECK(hints.load(logic, seed, err));   // older pooled seeds default to on
    const auto &stations = hints.fusion_stations();
    const auto ops = mf::HintStation::OperationsDeck, nexus = mf::HintStation::Nexus;
    CHECK((stations.at(ops) == std::vector<std::string>{"Infant Metroid 1/3 is in Super Metroid, Crateria.",
        "Infant Metroid 2/3 is in Fusion, Main Deck.", "Infant Metroid 3/3 is in Fusion, Main Deck."}));
    const std::vector<std::string> simple_pb = {"Power Bomb Data (M4) is in Super Metroid, Norfair."};
    const std::vector<std::string> precise_pb = {"Power Bomb Data (M4) is in Super Metroid, Norfair: Ice Beam Room."};
    CHECK(stations.at(nexus) == simple_pb);
    auto only = [&](const std::string &tag, const std::string &check, const std::string &text) {
        CHECK(hints.at(tag, check) == std::vector<std::string>{text});
    };
    only("m3", "Plasma Beam", "Plasma Beam (M3) is in Fusion, Sector 2 (TRO).");
    only("m4", "Sector 2 (TRO) -- Nettori Arena", "Plasma Beam (M4) is in Super Metroid, Crateria.");
    auto check_terminals = [&](const std::vector<std::string> &expected) {
        for (const char *room : {"Sector 2 (TRO) -- Level 1 Security Room", "Sector 3 (PYR) -- Level 2 Security Room",
                                 "Sector 5 (ARC) -- Level 3 Security Room", "Sector 4 (AQA) -- Level 4 Security Room"})
            CHECK(hints.at("m4", room) == expected);
    };
    const std::vector<std::string> simple_cards = {
        "Level 1 Keycard (M4) is in Fusion, Main Deck.", "Level 2 Keycard (M4) is in Super Metroid, Crateria.",
        "Level 3 Keycard (M4) is in Fusion, Sector 2 (TRO).", "Level 4 Keycard (M4) is in Fusion, Sector 3 (PYR)."};
    const std::vector<std::string> precise_cards = {
        "Level 1 Keycard (M4) is in Fusion, Main Deck -- Cubby Hole.", "Level 2 Keycard (M4) is in Super Metroid, Crateria: Bomb Torizo Room.",
        "Level 3 Keycard (M4) is in Fusion, Sector 2 (TRO) -- Level 1 Security Room.",
        "Level 4 Keycard (M4) is in Fusion, Sector 3 (PYR) -- Level 2 Security Room."};
    check_terminals(simple_cards);
    const auto &room = hints.at("m4", "Sector 5 (ARC) -- Data Room");
    CHECK(room.size() == 2);
    CHECK(std::count(room.begin(), room.end(), "Ice Missile (M4) is in Fusion, Main Deck.") == 1);
    CHECK(std::count(room.begin(), room.end(), "Power Bomb Data (M4) is in Super Metroid, Norfair.") == 1);
    CHECK(hints.at("m4", "Sector 2 (TRO) -- Kago Room").empty());
    seed.set("hint_detail", "precise");
    CHECK(hints.load(logic, seed, err));
    only("m3", "Plasma Beam", "Plasma Beam (M3) is in Fusion, Sector 2 (TRO) -- Kago Room.");
    CHECK(stations.at(ops).front() == "Infant Metroid 1/3 is in Super Metroid, Crateria: Morph Ball Room / Morphing Ball.");
    CHECK(stations.at(nexus) == precise_pb);
    check_terminals(precise_cards);
    seed.set("mode", "shared_majors");
    CHECK(hints.load(logic, seed, err));
    CHECK(stations.at(nexus) == precise_pb);
    check_terminals(precise_cards);
    seed.set("hint_detail", "simple");
    CHECK(hints.load(logic, seed, err));
    CHECK(stations.at(nexus) == simple_pb);
    check_terminals(simple_cards);
    seed.set("region_hints", false);
    CHECK(hints.load(logic, seed, err));
    check_terminals({});
    CHECK(stations.empty());

    seed = Json::parse(R"({
      "mode":"shared_majors",
      "shared_majors":{"Spazer":{"m2":"Spazer","m4":"Wide Beam"}},
      "games":{
        "m2":{"randomized":true,"placements":{
          "Arachnus: Boss":{"game":"m2","item":"Spazer","shared":"Spazer"},
          "Golden Temple: Spider Ball":{"game":"m4","item":"Infant Metroid"}}},
        "m4":{"randomized":true,"placements":{}}
      }})");
    CHECK(hints.load(logic, seed, err));
    CHECK(stations.at(ops) == std::vector<std::string>{"Infant Metroid 1/1 is in AM2R, Golden Temple."});
    CHECK(!stations.count(nexus));
    only("m2", "Industrial Complex: Spazer Beam", "Spazer / Wide Beam (Shared) is in AM2R, Hydro Station.");
    only("m4", "Sector 3 (PYR) -- Main Boiler Control Room -- Core X", "Spazer / Wide Beam (Shared) is in AM2R, Hydro Station.");
    CHECK(hints.at("m3", "Spazer").empty());
    seed.set("hint_detail", "precise");
    CHECK(hints.load(logic, seed, err));
    only("m2", "Industrial Complex: Spazer Beam", "Spazer / Wide Beam (Shared) is in AM2R, Hydro Station: Arachnus: Boss.");
    only("m4", "Sector 3 (PYR) -- Main Boiler Control Room -- Core X",
         "Spazer / Wide Beam (Shared) is in AM2R, Hydro Station: Arachnus: Boss.");
    CHECK(stations.at(ops) == std::vector<std::string>{"Infant Metroid 1/1 is in AM2R, Golden Temple: Spider Ball."});
    seed.set("region_hints", false);
    CHECK(hints.load(logic, seed, err));
    CHECK(hints.at("m2", "Industrial Complex: Spazer Beam").empty());
    CHECK(stations.empty());
    CHECK(!hints.am2r_dna_enabled());

    Json dna_seed = Json::parse(R"({
      "mode":"multi_world_pool","games":{
        "m2":{"randomized":true,"placements":{
          "Mines: Unga":{"game":"m2","item":"Metroid"},
          "Mines: Gunga":{"game":"m4","item":"Infant Metroid"},
          "Hydro Nest: Behind The Wall":{"game":"m2","item":"Metroid"},
          "Hydro Nest: Venom Awesome":{"game":"m2","item":"Metroid"},
          "Industrial Nest: Mimolette":{"game":"m2","item":"Metroid"},
          "Industrial Complex Nest: Nest Shinespark":{"game":"m2","item":"Metroid"}}},
        "m4":{"randomized":true,"placements":{
          "Main Deck -- Attic":{"game":"m2","item":"Metroid"}}}}})");
    delivery::Ledger checked;
    for (const char *mode : {"multi_world_pool", "shared_majors"}) {
        dna_seed.set("mode", mode);
        CHECK(hints.load(logic, dna_seed, err) && hints.am2r_dna_enabled());
        const std::map<std::string, std::vector<int>> want = {
            {"Mines", {335}}, {"Hydro Nest", {160, 321}}, {"Industrial Complex Nest", {326, 209}}};
        CHECK(hints.remaining_am2r_dna(checked) == want);
    }
    checked.add("m2", "Mines: Unga");
    checked.add("m2", "Hydro Nest: Venom Awesome");
    auto remaining = hints.remaining_am2r_dna(checked);
    CHECK(!remaining.count("Mines") && remaining["Hydro Nest"] == std::vector<int>{160});
    dna_seed.set("region_hints", false);
    CHECK(hints.load(logic, dna_seed, err) && !hints.am2r_dna_enabled() && hints.remaining_am2r_dna(checked).empty());

    // Even with surplus Metroids in the pool, the station only hints enough for the goal.
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "quadm_station_hint_test";
    fs::create_directories(dir);
    CHECK(am2r::write_dna_hints(dir.string(), remaining, err));
    CHECK(am2r::read_ini_section((dir / "quadm_dna.ini").string(), "Hydro Nest").size() == 2);
    CHECK(am2r::write_dna_hints(dir.string(), {}, err));
    CHECK(am2r::read_ini_section((dir / "quadm_dna.ini").string(), "Hydro Nest").empty());
    fs::remove(dir / "quadm_dna.ini");
    CHECK(write_json_file((dir / "vanilla_hint_checks.json").string(),
                          Json::parse(R"({"m4":{"Power Bomb Data":"Sector 5 (ARC) -- Data Room"}})"), err));
    seed = Json::parse(R"({"mode":"shared_majors","games":{"m4":{"randomized":true,"placements":{
        "Main Deck -- Attic":{"game":"m4","item":"Infant Metroid"},
        "Sector 4 (AQA) -- Level 4 Security Room":{"game":"m4","item":"Power Bomb Data"},
        "Sector 2 (TRO) -- Kago Room":{"game":"m4","item":"Infant Metroid"}}}}})");
    for (int required : {1, 0}) {
        Json preset = Json::object();
        preset.set("source", Json::object()).set("options", Json::object()).set("InfantMetroidsRequired", required);
        CHECK(write_json_file((dir / "m4.json").string(), preset, err));
        CHECK(hints.load(dir.string(), seed, err));
        CHECK(stations.count(ops) == static_cast<size_t>(required));
        if (required) CHECK(stations.at(ops).size() == 1);
        CHECK(stations.at(nexus) == std::vector<std::string>{"Power Bomb Data (M4) is in Fusion, Sector 4 (AQA)."});
    }
    fs::remove(dir / "m4.json");
    fs::remove(dir / "vanilla_hint_checks.json");
    fs::remove(dir);
}

static void test_fusion_equipment_delivery(const std::string &core_path) {
    const std::string root = QUADM_SOURCE_DIR;
    if (!std::filesystem::exists(root + "/deps/src/fusion-apworld")) return;
    std::string err;
    auto fusion = delivery::make_client("m4", {root + "/data/patch", root + "/deps/src"}, err);
    LibretroCore core;
    CHECK(fusion && core.open(core_path, ".", ".", {}, err) && core.load_game("test.bin", std::vector<uint8_t>(16), err));
    if (!fusion || !core.game_loaded()) return;
    size_t size = 0;
    uint8_t *ram = core.map_address(0x03000000, size);
    if (!ram || size <= 0x131D) { CHECK(false); return; }
    const std::vector<delivery::Owed> owed = {{"Morph Ball", "m2", "", ""}, {"Diffusion Missile", "m2", "", ""}};
    ram[0x0BDE] = 1;
    for (uint8_t loading : {0, 1}) {
        ram[0x0BE0] = loading;
        fusion->grant(core, owed);
        CHECK(ram[0x3D] == 0 && ram[0x131C] == 0 && ram[0x3C] == 0 && ram[0x131B] == 0);
    }
    ram[0x0BE0] = 2;
    fusion->grant(core, owed);
    CHECK(ram[0x3D] == 0x40 && ram[0x131C] == 0x40);  // Morph owned and equipped
    CHECK(ram[0x3C] == 0x08 && ram[0x131B] == 0x08);  // Diffusion equipped, no Missile Data
    ram[0x131C] = 0;
    ram[0x131B] = 0;
    fusion->grant(core, owed);
    CHECK(ram[0x131C] == 0 && ram[0x131B] == 0);  // player's pause-menu choices survive a sync
}

static void test_fusion_hint_stations(const std::string &core_path) {
    CHECK(hint::terminal_box({}).empty());
    CHECK(hint::terminal_box({"ABC", "D"}) == "*******\n*     *\n* ABC *\n* D   *\n*     *\n*******\n");
    const auto wrapped = hint::terminal_box({std::string(76, 'a') + " check"});
    CHECK(wrapped.find("* " + std::string(76, 'a') + " *\n* check ") != std::string::npos);
    const std::string root = QUADM_SOURCE_DIR;
    if (!std::filesystem::exists(root + "/deps/src/fusion-apworld")) return;
    std::string err;
    auto fusion = delivery::make_client("m4", {root + "/data/patch", root + "/deps/src"}, err);
    CHECK(fusion != nullptr);
    if (!fusion) return;
    // Point English navigation at a synthetic table at ROM offset zero. Only the two
    // Operations Deck pointers (entry 3) should change in the original image.
    std::vector<uint8_t> image(0x800000);
    image[0x79C0F0 + 4 * 2 + 3] = 0x08;
    auto nexus_only = image;
    auto expected = image;
    for (size_t ptr : {24, 28}) {
        expected[ptr + 2] = 0x80;   // GBA address 0x08800000, just after the original image
        expected[ptr + 3] = 0x08;
    }
    const std::string apworld = root + "/deps/src/fusion-apworld/worlds/metroidfusion";
    using Station = mf::HintStation;
    CHECK(mf::set_terminal_hint_dialogue(image, apworld, Station::OperationsDeck, err));
    CHECK(image.size() > expected.size() && std::equal(expected.begin(), expected.end(), image.begin()));
    CHECK(mf::set_terminal_hint_dialogue(nexus_only, apworld, Station::Nexus, err));
    CHECK(nexus_only[8 + 2] == 0x80 && nexus_only[12 + 2] == 0x80 && nexus_only[24 + 2] == 0);
    const size_t nexus_offset = image.size();
    CHECK(mf::set_terminal_hint_dialogue(image, apworld, Station::Nexus, err));
    CHECK(nexus_offset % 4 == 0 && image.size() - nexus_offset == nexus_only.size() - expected.size());
    CHECK(std::equal(nexus_only.begin() + expected.size(), nexus_only.end(), image.begin() + nexus_offset));
    for (size_t ptr : {8, 12})
        for (size_t byte = 0; byte < 4; ++byte)
            expected[ptr + byte] = uint8_t((0x08000000 + nexus_offset) >> (8 * byte));
    CHECK(std::equal(expected.begin(), expected.end(), image.begin()));
    LibretroCore core;
    CHECK(core.open(core_path, ".", ".", {}, err));
    CHECK(core.load_game("test.bin", std::vector<uint8_t>(16), err));
    size_t size = 0;
    uint8_t *ram = core.map_address(0x03000000, size);
    CHECK(ram && size > 0x1245);
    if (!ram || size <= 0x1245) return;

    for (uint8_t room : {16, 32}) {
        const auto station = room == 16 ? Station::Nexus : Station::OperationsDeck;
        ram[0x2C] = 0;
        ram[0x2D] = room;
        ram[0x0BDE] = 1;
        ram[0x1245] = 0;
        CHECK(fusion->used_hint_station(core) == Station::None);  // entered the room
        ram[0x0BDE] = 3;
        CHECK(fusion->used_hint_station(core) == Station::None);  // opened the map
        ram[0x1245] = 0x36;
        CHECK(fusion->used_hint_station(core) == station);
        CHECK(fusion->used_hint_station(core) == Station::None);  // still in the dialogue
        ram[0x0BDE] = 1;
        CHECK(fusion->used_hint_station(core) == Station::None);
        ram[0x0BDE] = 3;
        CHECK(fusion->used_hint_station(core) == station);        // used it again
        ram[0x2D] = 9;
        CHECK(fusion->used_hint_station(core) == Station::None);  // Crew Quarters navigation
        ram[0x2D] = room;
        ram[0x2C] = 1;
        CHECK(fusion->used_hint_station(core) == Station::None);  // same ID, another sector
    }
}

// Shared majors (DECISIONS.md #41): one copy of each shared major, written as each game's own
// member, owed to every game in its group; freed checks hold nothing or ammo.
// The UAT server (DECISIONS.md #59): WebSocket framing and handshake, then Info, Sync, Var and
// ErrorReply as PROTOCOL.md has them, against a plain socket client.
static void test_uat() {
    CHECK(uat::accept_key("dGhlIHNhbXBsZSBub25jZQ==") == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");   // RFC 6455 1.3
    const auto b64 = [](const std::string &t) { return uat::base64(reinterpret_cast<const uint8_t *>(t.data()), t.size()); };
    CHECK(b64("foobar") == "Zm9vYmFy" && b64("fo") == "Zm8=" && b64("f") == "Zg==");

    // frames: the three length forms, masking, and what must be refused
    for (size_t len : {size_t(5), size_t(200), size_t(70000)}) {
        const std::string payload(len, 'x');
        const std::string f = uat::make_frame(1, payload);
        uat::Frame fr;
        CHECK(uat::parse_frame(reinterpret_cast<const uint8_t *>(f.data()), f.size(), fr, 1u << 20, false) == long(f.size()));
        CHECK(fr.fin && fr.opcode == 1 && fr.payload == payload);
        CHECK(uat::parse_frame(reinterpret_cast<const uint8_t *>(f.data()), f.size() - 1, fr, 1u << 20, false) == 0);
        CHECK(uat::parse_frame(reinterpret_cast<const uint8_t *>(f.data()), f.size(), fr, 1u << 20, true) == -1);
    }
    auto masked = [](int opcode, const std::string &payload, bool fin = true) {
        std::string f;
        f += char((fin ? 0x80 : 0) | opcode);
        if (payload.size() < 126) {
            f += char(0x80 | payload.size());
        } else {
            f += char(0x80 | 126);
            f += char(payload.size() >> 8);
            f += char(payload.size() & 0xFF);
        }
        const uint8_t key[4] = {0x12, 0x34, 0x56, 0x78};
        f.append(reinterpret_cast<const char *>(key), 4);
        for (size_t i = 0; i < payload.size(); ++i) f += char(uint8_t(payload[i]) ^ key[i % 4]);
        return f;
    };
    {
        const std::string f = masked(1, "[{\"cmd\":\"Sync\"}]");
        uat::Frame fr;
        CHECK(uat::parse_frame(reinterpret_cast<const uint8_t *>(f.data()), f.size(), fr, 1024) == long(f.size()));
        CHECK(fr.payload == "[{\"cmd\":\"Sync\"}]");
        const std::string big_ping = masked(9, std::string(126, 'p'));
        CHECK(uat::parse_frame(reinterpret_cast<const uint8_t *>(big_ping.data()), big_ping.size(), fr, 1024) == -1);
        std::string rsv = masked(1, "x");
        rsv[0] = char(uint8_t(rsv[0]) | 0x40);
        CHECK(uat::parse_frame(reinterpret_cast<const uint8_t *>(rsv.data()), rsv.size(), fr, 1024) == -1);
        const std::string long_one = masked(1, std::string(300, 'y'));
        CHECK(uat::parse_frame(reinterpret_cast<const uint8_t *>(long_one.data()), long_one.size(), fr, 100) == -1);
    }

#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    uat::Server server;
    std::string err;
    if (!server.start("QuadM", "test", err, 65431, 0)) {
        std::printf("  (skipping UAT server checks: %s)\n", err.c_str());
        return;
    }
    {   // a second server on the same port takes the fallback
        uat::Server second;
        CHECK(second.start("QuadM", "test", err, 65431, 65432) && second.port() == 65432);
    }
    server.set_all({{"layout", Json("per_game_m3")}, {"m3_missile", Json(2)}});

    test_socket c = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(65431);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(connect(c, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0);
#if defined(_WIN32)
    DWORD tv = 20;
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof tv);
#else
    timeval tv{0, 20000};
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#endif
    std::string got;
    bool closed = false;
    // poll the server and read until `done` says the bytes so far are enough (2 s at most)
    auto pump = [&](const std::function<bool()> &done) {
        for (int i = 0; i < 100 && !done(); ++i) {
            server.poll();
            char buf[4096];
            const auto n = recv(c, buf, sizeof buf, 0);
            if (n > 0) got.append(buf, size_t(n));
            if (n == 0) closed = true;
            if (closed) break;
        }
        return done();
    };
    // the next whole server frame from `got`
    auto next_frame = [&](uat::Frame &f) {
        bool ok = false;
        pump([&] {
            const long used = uat::parse_frame(reinterpret_cast<const uint8_t *>(got.data()), got.size(), f, 1u << 20, false);
            if (used > 0) {
                got.erase(0, size_t(used));
                ok = true;
            }
            return ok;
        });
        return ok;
    };
    auto send_text = [&](int opcode, const std::string &t) {
        const std::string f = masked(opcode, t);
        CHECK(send(c, f.data(), int(f.size()), 0) == int(f.size()));
    };

    const std::string request = "GET / HTTP/1.1\r\nHost: localhost:65431\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\nSec-WebSocket-Version: 13\r\n\r\n";
    CHECK(send(c, request.data(), int(request.size()), 0) == int(request.size()));
    CHECK(pump([&] { return got.find("\r\n\r\n") != std::string::npos; }));
    CHECK(got.rfind("HTTP/1.1 101", 0) == 0 && got.find("Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n") != std::string::npos);
    got.erase(0, got.find("\r\n\r\n") + 4);
    CHECK(server.clients() == 1);

    uat::Frame f;
    CHECK(next_frame(f) && f.opcode == 1);
    Json info = Json::parse(f.payload);
    CHECK(info.is_array() && info[0]["cmd"].as_string() == "Info" && info[0]["protocol"].as_int() == 0 &&
          info[0]["name"].as_string() == "QuadM" && info[0]["slots"].size() == 0);

    send_text(1, "[{\"cmd\":\"Sync\"}]");
    CHECK(next_frame(f));
    Json vars = Json::parse(f.payload);
    CHECK(vars.size() == 2 && vars[0]["cmd"].as_string() == "Var" && vars[0]["name"].as_string() == "layout" &&
          vars[1]["name"].as_string() == "m3_missile" && vars[1]["value"].as_int() == 2);

    server.set("m3_missile", Json(2));   // unchanged: nothing sent
    server.set("m3_missile", Json(3));
    CHECK(next_frame(f));
    vars = Json::parse(f.payload);
    CHECK(vars.size() == 1 && vars[0]["name"].as_string() == "m3_missile" && vars[0]["value"].as_int() == 3);

    send_text(1, "[{\"cmd\":\"HelloWorld\"},{\"cmd\":\"Sync\",\"slot\":\"P2\"}]");
    CHECK(next_frame(f));
    Json errors = Json::parse(f.payload);
    CHECK(errors.size() == 2 && errors[0]["cmd"].as_string() == "ErrorReply" && errors[0]["name"].as_string() == "HelloWorld" &&
          errors[0]["reason"].as_string() == "unknown cmd" && errors[1]["argument"].as_string() == "slot" &&
          errors[1]["reason"].as_string() == "bad value");

    send_text(9, "hi");
    CHECK(next_frame(f) && f.opcode == 10 && f.payload == "hi");

    {   // "localhost" may be [::1]: the same server answers there (where the system has IPv6)
        test_socket c6 = socket(AF_INET6, SOCK_STREAM, 0);
        sockaddr_in6 a6{};
        a6.sin6_family = AF_INET6;
        a6.sin6_port = htons(65431);
        a6.sin6_addr = in6addr_loopback;
        if (c6 != test_socket(-1) && connect(c6, reinterpret_cast<sockaddr *>(&a6), sizeof a6) == 0) {
            setsockopt(c6, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&tv), sizeof tv);
            CHECK(send(c6, request.data(), int(request.size()), 0) == int(request.size()));
            std::string reply;
            for (int i = 0; i < 100 && reply.find("\r\n\r\n") == std::string::npos; ++i) {
                server.poll();
                char buf[512];
                const auto n = recv(c6, buf, sizeof buf, 0);
                if (n > 0) reply.append(buf, size_t(n));
            }
            CHECK(reply.rfind("HTTP/1.1 101", 0) == 0);
            close_test_socket(c6);
            for (int i = 0; i < 20 && server.clients() > 1; ++i) {
                server.poll();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        } else if (c6 != test_socket(-1)) {
            close_test_socket(c6);
        }
    }
    send_text(1, "not json");   // PROTOCOL.md: invalid json closes the connection
    CHECK(pump([&] { return closed; }));
    server.poll();
    CHECK(server.clients() == 0);
    close_test_socket(c);
    server.stop();
#if defined(_WIN32)
    WSACleanup();
#endif
}

// The Archipelago client (DECISIONS.md #61): addresses, the Connect command, and downloading a
// seed from a fake room that speaks the protocol over a plain WebSocket (no TLS here: a secure
// attempt first, as for an address without a scheme, then plain).
static void test_archipelago() {
    auto urls = ap::server_urls("archipelago.gg:38281");
    CHECK(urls.size() == 2 && urls[0] == "wss://archipelago.gg:38281" && urls[1] == "ws://archipelago.gg:38281");
    urls = ap::server_urls(" localhost ");
    CHECK(urls.size() == 2 && urls[1] == "ws://localhost:38281");
    urls = ap::server_urls("ws://192.168.0.5");
    CHECK(urls.size() == 1 && urls[0] == "ws://192.168.0.5:38281");
    urls = ap::server_urls("wss://archipelago.gg:51234");
    CHECK(urls.size() == 1 && urls[0] == "wss://archipelago.gg:51234");
    urls = ap::server_urls("::1");
    CHECK(urls.size() == 2 && urls[1] == "ws://[::1]:38281");
    CHECK(ap::server_urls("http://x").empty() && ap::server_urls("").empty() && ap::server_urls("host:abc").empty());
    ws::Url u;
    CHECK(ws::parse_url("wss://[::1]:8080/x", u) && u.tls && u.host == "::1" && u.port == 8080 && u.path == "/x");
    CHECK(ws::parse_url("ws://host", u) && !u.tls && u.port == 80 && u.path == "/");
    const Json c = ap::connect_command("Samus", "pw", "abc");
    CHECK(c["cmd"].as_string() == "Connect" && c["game"].as_string() == "QuadM" && c["name"].as_string() == "Samus" &&
          c["slot_data"].as_bool() && c["items_handling"].as_int() == 7 && c["version"]["class"].as_string() == "Version");
    CHECK(ap::refusal_text(Json::parse("[\"InvalidPassword\"]"), "S") == "wrong password for this room");

#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    test_socket srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = 0;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(srv, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0 && listen(srv, 4) == 0);
    socklen_t alen = sizeof a;
    getsockname(srv, reinterpret_cast<sockaddr *>(&a), &alen);
    const int port = ntohs(a.sin_port);

    // the fake room: one connection per call; refuses a wrong password
    auto serve = [&](int connections) {
        for (int k = 0; k < connections; ++k) {
            test_socket s = accept(srv, nullptr, nullptr);
            std::string in;
            char buf[4096];
            auto fill = [&]() {
                const auto n = recv(s, buf, sizeof buf, 0);
                if (n <= 0) return false;
                in.append(buf, size_t(n));
                return true;
            };
            while (in.find("\r\n\r\n") == std::string::npos)
                if (!fill()) break;
            if (in.rfind("GET ", 0) != 0) {   // the secure attempt: a TLS hello, not HTTP
                close_test_socket(s);
                continue;
            }
            const size_t kp = in.find("Sec-WebSocket-Key: ");
            const std::string key = in.substr(kp + 19, in.find("\r\n", kp) - kp - 19);
            in.erase(0, in.find("\r\n\r\n") + 4);
            const std::string reply = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                      "Sec-WebSocket-Accept: " + uat::accept_key(key) + "\r\n\r\n";
            send(s, reply.data(), int(reply.size()), 0);
            auto send_text = [&](const std::string &t) {
                const std::string f = uat::make_frame(1, t);
                send(s, f.data(), int(f.size()), 0);
            };
            send_text("[{\"cmd\":\"RoomInfo\",\"seed_name\":\"S123\",\"password\":true,\"games\":[\"QuadM\"]}]");
            uat::Frame f;
            long used = 0;
            while ((used = uat::parse_frame(reinterpret_cast<const uint8_t *>(in.data()), in.size(), f, 1 << 20)) == 0)
                if (!fill()) break;
            if (used > 0) {
                const Json cmd = Json::parse(f.payload)[0];
                if (cmd["password"].as_string() != "pw") {
                    send_text("[{\"cmd\":\"ConnectionRefused\",\"errors\":[\"InvalidPassword\"]}]");
                } else {
                    send_text("[{\"cmd\":\"PrintJSON\",\"data\":[]},{\"cmd\":\"Connected\",\"team\":0,\"slot\":2,"
                              "\"slot_data\":{\"seed_format\":1,\"seed\":{\"format\":1,\"mode\":\"shared_majors\","
                              "\"games\":{}}}}]");
                }
            }
            // read to the client's close
            for (int i = 0; i < 50 && fill(); ++i) {}
            close_test_socket(s);
        }
    };
    {
        std::thread room(serve, 2);   // the secure attempt, then the plain one
        ap::Fetched got;
        std::string err;
        CHECK(ap::fetch_seed("127.0.0.1:" + std::to_string(port), "Samus", "pw", got, err));
        CHECK(got.seed["mode"].as_string() == "shared_majors" && got.slot == 2 && got.seed_name == "S123" &&
              got.url == "ws://127.0.0.1:" + std::to_string(port));
        room.join();
    }
    {
        std::thread room(serve, 1);
        ap::Fetched got;
        std::string err;
        CHECK(!ap::fetch_seed("ws://127.0.0.1:" + std::to_string(port), "Samus", "bad", got, err));
        CHECK(err == "wrong password for this room");
        room.join();
    }
    close_test_socket(srv);
#if defined(_WIN32)
    WSACleanup();
#endif
}

// An Archipelago slot's ledger (DECISIONS.md #62): checks made here are received at once; the
// server's echo of them isn't counted twice; items from elsewhere are owed by their names;
// released own checks arrive as sent; all of it survives a save.
static void test_ap_ledger() {
    const Json seed = Json::parse(R"({"mode":"shared_majors",
        "shared_majors":{"Varia Suit":{"m1":"Varia Suit","m3":"Varia Suit"}},
        "games":{"m1":{"randomized":true,"placements":{
            "A":{"game":"m1","item":"Charge Beam"},
            "B":{"game":"ap","item":"Hookshot","player":"Link","progression":true},
            "C":{"game":"m3","item":"Varia Suit","shared":"Varia Suit"},
            "D":{"game":"m1","item":"Long Beam"}}},
          "m3":{"randomized":true,"placements":{}}}})");
    CHECK(delivery::own_item(seed, "Charge Beam (M1)", "m1") == "Charge Beam");
    CHECK(delivery::own_item(seed, "Charge Beam (M1)", "m3").empty());
    CHECK(delivery::own_item(seed, "Varia Suit (Shared)", "m3") == "Varia Suit");
    CHECK(delivery::own_item(seed, "Nothing", "m1").empty() && delivery::own_item(seed, "Odd (X", "m1").empty());

    delivery::Ledger l;
    l.set_archipelago(true);
    CHECK(l.add("m1", "A") && l.add("m1", "B"));
    // the server: someone's Missile Tank for Super Metroid, then the echo of A, then a shared major
    l.receive("Missile Tank (M3)", "Ridley", "", "");
    l.receive("Charge Beam (M1)", "Samus", "m1", "A");
    l.receive("Varia Suit (Shared)", "Kraid", "", "");
    l.receive("Long Beam (M1)", "Samus", "m1", "D");   // D released by the server, not checked here
    CHECK(l.server_items() == 4);
    auto names = [](const std::vector<delivery::Owed> &o) {
        std::string s;
        for (const auto &x : o) s += x.item + "/" + x.found_in + "/" + x.player + ";";
        return s;
    };
    CHECK(names(delivery::owed(seed, l, "m1")) == "Charge Beam/m1/;Varia Suit/ap/Kraid;Long Beam/ap/Samus;");
    CHECK(names(delivery::owed(seed, l, "m3")) == "Missile Tank/ap/Ridley;Varia Suit/ap/Kraid;");
    CHECK(delivery::source_name(delivery::owed(seed, l, "m3")[0]) == "Ridley");
    CHECK(l.add("m1", "C"));   // a shared major found here: both games' members, in order
    CHECK(names(delivery::owed(seed, l, "m3")) == "Missile Tank/ap/Ridley;Varia Suit/ap/Kraid;Varia Suit/m1/;");

    const std::string path = (std::filesystem::temp_directory_path() / "quadm_ap_ledger.json").string();
    std::string err;
    CHECK(l.save(path, err));
    delivery::Ledger back;
    CHECK(back.load(path) && back.archipelago() && back.server_items() == 4 && back.checks().size() == 3);
    CHECK(names(delivery::owed(seed, back, "m1")) == names(delivery::owed(seed, l, "m1")));
    CHECK(names(delivery::owed(seed, back, "m3")) == names(delivery::owed(seed, l, "m3")));
    std::filesystem::remove(path);

    delivery::Ledger offline;   // not Archipelago: owed from the checks, as before
    offline.add("m1", "A");
    offline.add("m1", "C");
    CHECK(names(delivery::owed(seed, offline, "m1")) == "Charge Beam/m1/;Varia Suit/m1/;");
}

// A Session against a fake room (#62): the data package names items and players; checks go out
// as ids; the goal; a dropped connection reconnects and sends every check again; a room playing
// another seed stops it.
static void test_ap_session() {
#if defined(_WIN32)
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    test_socket srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&one), sizeof one);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(srv, reinterpret_cast<sockaddr *>(&a), sizeof a) == 0 && listen(srv, 4) == 0);
    socklen_t alen = sizeof a;
    getsockname(srv, reinterpret_cast<sockaddr *>(&a), &alen);
    const std::string url = "ws://127.0.0.1:" + std::to_string(ntohs(a.sin_port));

    struct Conn {   // one client connection to the fake room
        test_socket s;
        std::string in;
        bool fill() {
            char buf[4096];
            const auto n = recv(s, buf, sizeof buf, 0);
            if (n <= 0) return false;
            in.append(buf, size_t(n));
            return true;
        }
        bool handshake() {
            while (in.find("\r\n\r\n") == std::string::npos)
                if (!fill()) return false;
            const size_t kp = in.find("Sec-WebSocket-Key: ");
            const std::string key = in.substr(kp + 19, in.find("\r\n", kp) - kp - 19);
            in.erase(0, in.find("\r\n\r\n") + 4);
            const std::string reply = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                                      "Sec-WebSocket-Accept: " + uat::accept_key(key) + "\r\n\r\n";
            send(s, reply.data(), int(reply.size()), 0);
            return true;
        }
        void text(const std::string &t) {
            const std::string f = uat::make_frame(1, t);
            send(s, f.data(), int(f.size()), 0);
        }
        Json next() {   // the client's next packet; null when it closed
            uat::Frame f;
            long used;
            while ((used = uat::parse_frame(reinterpret_cast<const uint8_t *>(in.data()), in.size(), f, 1 << 20)) == 0)
                if (!fill()) return Json();
            in.erase(0, size_t(used));
            if (used < 0 || f.opcode != 1) return Json();
            return Json::parse(f.payload);
        }
    };
    const char *kRoom = R"j([{"cmd":"DataPackage","data":{"games":{"QuadM":{
        "item_name_to_id":{"Charge Beam (M1)":1363411444,"Varia Suit (Shared)":1363414500},
        "location_name_to_id":{"Zero Mission - Brinstar Morph Ball":1363410944,"Fusion - Main Deck":1363413950}}}}},
        {"cmd":"Connected","team":0,"slot":2,"players":[{"team":0,"slot":1,"alias":"Ridley","name":"Ridley"},
        {"team":0,"slot":2,"alias":"Samus","name":"Samus"}],"checked_locations":[],"missing_locations":[]},
        {"cmd":"ReceivedItems","index":0,"items":[{"item":1363414500,"location":77,"player":1,"flags":1},
        {"item":1363411444,"location":1363410944,"player":2,"flags":1}]}])j";
    std::atomic<int> stage{0};
    std::vector<std::string> log;   // what the room saw, in order
    std::thread room([&] {
        for (int k = 0; k < 3; ++k) {
            Conn c{accept(srv, nullptr, nullptr), ""};
            if (!c.handshake()) break;
            c.text(std::string(R"([{"cmd":"RoomInfo","seed_name":")") + (k < 2 ? "S123" : "OTHER") + "\"}]");
            for (Json p = c.next(); p.is_array(); p = c.next()) {
                for (const Json &cmd : p.items()) {
                    const std::string n = cmd["cmd"].as_string();
                    std::string entry = std::to_string(k) + ":" + n;
                    if (n == "LocationChecks")
                        for (const Json &id : cmd["locations"].items()) entry += " " + std::to_string(id.as_int());
                    if (n == "StatusUpdate") entry += " " + std::to_string(cmd["status"].as_int());
                    if (n == "Connect") entry += cmd["slot_data"].as_bool() ? " +data" : "";
                    log.push_back(entry);
                    if (n == "Connect") c.text(kRoom);
                    if (n == "Sync") c.text(R"([{"cmd":"ReceivedItems","index":0,"items":[]}])");
                }
                // the first connection drops once the goal arrived
                if (k == 0 && !log.empty() && log.back() == "0:StatusUpdate 30") break;
                if (k == 1 && !log.empty() && log.back().rfind("1:LocationChecks", 0) == 0) break;
            }
            close_test_socket(c.s);
            stage = k + 1;
        }
    });
    auto wait = [](const std::function<bool()> &f, int ms) {
        for (int i = 0; i < ms / 20 && !f(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return f();
    };
    {
        ap::Session s({url, "Samus", "", "S123"});
        s.check({"Zero Mission - Brinstar Morph Ball"});
        CHECK(wait([&] { return s.status().state == ap::Session::Status::Connected; }, 5000));
        std::vector<ap::NetItem> items;
        CHECK(wait([&] {
            auto more = s.take_items();
            items.insert(items.end(), more.begin(), more.end());
            return items.size() >= 2;
        }, 3000));
        CHECK(items.size() == 2 && items[0].index == 0 && items[0].item == "Varia Suit (Shared)" &&
              items[0].player == "Ridley" && !items[0].own);
        CHECK(items[1].index == 1 && items[1].item == "Charge Beam (M1)" && items[1].own &&
              items[1].location == "Zero Mission - Brinstar Morph Ball");
        s.check({"Fusion - Main Deck"});
        s.goal();
        CHECK(wait([&] { return stage.load() >= 1; }, 3000));
        // dropped: back in 5 seconds, every check again
        CHECK(wait([&] { return stage.load() >= 2; }, 9000));
        CHECK(s.status().ever_connected);
    }
    CHECK(log.size() >= 5);
    if (log.size() >= 5) {
        CHECK(log[0] == "0:GetDataPackage" && log[1] == "0:Connect");   // no slot_data: the seed is here
        CHECK(log[2] == "0:LocationChecks 1363410944");
        CHECK(log[3] == "0:LocationChecks 1363413950" && log[4] == "0:StatusUpdate 30");
        CHECK(log.back() == "1:LocationChecks 1363410944 1363413950");
    }
    {
        ap::Session s({url, "Samus", "", "S123"});   // the room now plays OTHER
        CHECK(wait([&] { return s.status().state == ap::Session::Status::Failed; }, 5000));
        CHECK(s.status().text.find("another seed") != std::string::npos);
    }
    room.join();
    close_test_socket(srv);
#if defined(_WIN32)
    WSACleanup();
#endif
}

// The tracker's items, layouts and variables (DECISIONS.md #59), and the pack it writes.
static void test_tracker() {
    namespace fs = std::filesystem;
    randomize::Dirs dirs;
    dirs.logic = std::string(QUADM_SOURCE_DIR) + "/data/logic";
    const std::string tdir = std::string(QUADM_SOURCE_DIR) + "/data/tracker";
    for (const char *tag : {"m1", "m2", "m3", "m4"})
        if (!fs::exists(dirs.logic + "/" + tag + ".json")) return;
    tracker::Items items;
    std::string err;
    CHECK(items.load(tdir, dirs.logic, err));
    auto find = [&](const std::string &code) -> const tracker::Item * {
        for (const auto &i : items.all())
            if (i.code == code) return &i;
        return nullptr;
    };
    CHECK(tracker::item_code("m3", "Hi-Jump Boots") == "m3_hi_jump_boots" && tracker::shared_code("Hi-Jump") == "shared_hi_jump");
    CHECK(find("m3_hi_jump_boots") && !find("m3_hi_jump_boots")->counts && find("m2_metroid") && find("m2_metroid")->counts);
    CHECK(find("shared_spazer") && find("m4_level_4_keycard"));
    // every item a game's logic can place has a square
    for (const char *tag : {"m1", "m2", "m3", "m4"}) {
        Json logic;
        CHECK(read_json_file(dirs.logic + "/" + tag + ".json", logic, err));
        for (const auto &[name, n] : logic["items"]["pool"].members()) CHECK(find(tracker::item_code(tag, name)));
    }
    CHECK(tracker::Items::layout_name(false, {"m1", "m3"}) == "per_game_m1m3" &&
          tracker::Items::layout_name(true, {"m2"}) == "shared_m2" && tracker::Items::layout_name(true, {}) == "none");

    auto value = [](const std::vector<std::pair<std::string, Json>> &vars, const std::string &name) {
        for (const auto &[n, v] : vars)
            if (n == name) return v;
        return Json();
    };
    // no seed: nothing owned, the placeholder layout
    auto vars = items.variables(nullptr, nullptr);
    CHECK(vars.size() == items.all().size() + 1 && value(vars, "layout").as_string() == "none" &&
          value(vars, "m3_missile").as_int() == 0);

    // single-world: counts from the checked locations
    Json seed;
    CHECK(make_varia_fixture(dirs, 7, {true, true, true, true}, "test", seed, err));
    delivery::Ledger ledger;
    std::map<std::string, int> want;
    int added = 0;
    for (const auto &[loc, p] : seed["games"]["m3"]["placements"].members())
        if (added < 12 && ledger.add("m3", loc)) {
            ++added;
            ++want[tracker::item_code("m3", p["item"].as_string())];
        }
    vars = items.variables(&seed, &ledger);
    CHECK(value(vars, "layout").as_string() == "per_game_m1m2m3m4");
    for (const auto &[code, n] : want) {
        const tracker::Item *i = find(code);
        CHECK(i && value(vars, code).as_int() == (i->counts ? n : 1));
    }
    CHECK(value(vars, "shared_varia_suit").as_int() == 0);

    // shared majors: a group found once counts for every game it's in
    randomize::SharedOptions opts;
    Json sm;
    CHECK(make_varia_fixture(dirs, 5, {true, true, true, true}, "test", sm, err, nullptr, true, false, true,
                                    {true, true, true, true}, &opts));
    delivery::Ledger sl;
    for (const auto &[tag, g] : sm["games"].members())
        for (const auto &[loc, p] : g["placements"].members())
            if (p["shared"].is_string() && p["shared"].as_string() == "Varia Suit") sl.add(tag, loc);
    vars = items.variables(&sm, &sl);
    CHECK(value(vars, "layout").as_string() == "shared_m1m2m3m4" && value(vars, "shared_varia_suit").as_int() == 1 &&
          value(vars, "m4_varia_suit").as_int() == 1 && value(vars, "shared_screw_attack").as_int() == 0);

    // the shared layout: Zero Mission alone has no Spazer, and its grid leaves out what's shared
    const std::string one = items.layout(true, {"m1"}).dump();
    CHECK(one.find("shared_spazer") == std::string::npos && one.find("shared_varia_suit") != std::string::npos);
    CHECK(one.find("m1_varia_suit") == std::string::npos && one.find("m1_long_beam") != std::string::npos);
    const std::string per = items.layout(false, {"m1"}).dump();
    CHECK(per.find("m1_varia_suit") != std::string::npos && per.find("shared_") == std::string::npos);

    // the pack, with an empty sprite bank (no pictures)
    const fs::path root = fs::temp_directory_path() / "quadm_tracker_pack";
    fs::remove_all(root);
    const fs::path pack = root / "QuadM";
    const sprites::Bank bank((root / "sprites").string());
    if (!items.write_pack(tdir, bank, pack.string(), "1.2.3", err)) {
        std::fprintf(stderr, "Tracker test could not create %s: %s\n", pack.string().c_str(), err.c_str());
        CHECK(false);
        return;
    }
    Json manifest, list;
    CHECK(read_json_file((pack / "manifest.json").string(), manifest, err) && manifest["package_version"].as_string() == "1.2.3" &&
          manifest["variants"]["standard"]["flags"][0].as_string() == "uat");
    CHECK(read_json_file((pack / "items" / "items.json").string(), list, err) && list.size() == items.all().size());
    size_t layouts = 0;
    for (const auto &e : fs::directory_iterator(pack / "layouts")) {
        Json l;
        CHECK(read_json_file(e.path().string(), l, err) && l["tracker_default"].is_object());
        ++layouts;
    }
    CHECK(layouts == 31);   // 15 sets of games, each per game and shared, plus "none"
    std::string text;
    {   // closed before the pack is replaced: Windows can't delete an open file
        std::ifstream codes(pack / "scripts" / "codes.lua");
        text.assign(std::istreambuf_iterator<char>(codes), {});
    }
    CHECK(text.find("\"m3_missile\"") != std::string::npos && text.find("[\"shared_m1m3\"] = true") != std::string::npos);
    CHECK(fs::exists(pack / "scripts" / "init.lua") && fs::exists(pack / "scripts" / "autotracking.lua"));
    CHECK(items.write_pack(tdir, bank, pack.string(), "1.2.4", err));   // replaces its own pack
    fs::create_directories(root / "other");
    CHECK(!items.write_pack(tdir, bank, (root / "other").string(), "1", err));   // but not anything else
#if defined(QUADM_HAVE_AM2R_INSTALL)   // miniz, for reading the zip back
    if (tracker::Items::can_zip()) {   // as a zip, PopTracker's usual form
        const fs::path zip = root / "QuadM.zip";
        CHECK(items.write_pack(tdir, bank, zip.string(), "1.2.3", err));
        std::ifstream zf(zip, std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(zf)), {});
        zf.close();
        mz_zip_archive z{};
        CHECK(mz_zip_reader_init_mem(&z, bytes.data(), bytes.size(), 0));
        CHECK(mz_zip_reader_locate_file(&z, "manifest.json", nullptr, 0) >= 0 &&
              mz_zip_reader_locate_file(&z, "items/items.json", nullptr, 0) >= 0 &&
              mz_zip_reader_locate_file(&z, "layouts/shared_m1m2m3m4.json", nullptr, 0) >= 0 &&
              mz_zip_reader_locate_file(&z, "quadm-pack.txt", nullptr, 0) >= 0);
        mz_zip_reader_end(&z);
        CHECK(!fs::exists(root / "QuadM.zip.new") && !fs::exists(root / "QuadM.zip.tmp"));
        CHECK(items.write_pack(tdir, bank, zip.string(), "1.2.4", err));   // replaces its own zip
        {
            std::ofstream other(root / "Other.zip", std::ios::binary);
            other << "not QuadM's";
        }
        CHECK(!items.write_pack(tdir, bank, (root / "Other.zip").string(), "1", err));   // but not another
    }
#endif
    std::error_code ec;
    fs::remove_all(root, ec);
}

static void test_shared_majors() {
    randomize::Dirs dirs;
    dirs.logic = std::string(QUADM_SOURCE_DIR) + "/data/logic";
    for (const char *tag : {"m1", "m2", "m3", "m4"})
        if (!std::filesystem::exists(dirs.logic + "/" + tag + ".json")) return;
    std::string err;
    randomize::SharedOptions opts;
    Json seed;
    CHECK(make_varia_fixture(dirs, 5, {true, true, true, true}, "test", seed, err, nullptr, true, false, true,
                                    {true, true, true, true}, &opts));
    CHECK(seed["mode"].as_string() == "shared_majors" && seed["freed_checks"].as_string() == "empty");
    const Json &table = seed["shared_majors"];
    CHECK(table["Varia Suit"]["m3"].as_string() == "Varia Suit" && table["Spazer"]["m4"].as_string() == "Wide Beam");
    CHECK(!table["Spring Ball"]["m1"].is_string());   // Zero Mission has none
    std::map<std::string, int> copies;
    size_t nothing = 0, dropped = 0;
    std::string varia_at, varia_loc;
    for (const auto &[name, members] : table.members()) dropped += members.size() - 1;
    for (const auto &[tag, g] : seed["games"].members())
        for (const auto &[loc, p] : g["placements"].members()) {
            if (p["game"].as_string() == "none") ++nothing;
            if (!p["shared"].is_string()) continue;
            ++copies[p["shared"].as_string()];
            if (table[p["shared"].as_string()][tag].is_string())   // the game's own member
                CHECK(p["game"].as_string() == tag && p["item"].as_string() == table[p["shared"].as_string()][tag].as_string());
            if (p["shared"].as_string() == "Varia Suit") varia_at = tag, varia_loc = loc;
        }
    CHECK(copies.size() == table.size());
    for (const auto &[name, n] : copies) CHECK(n == 1);
    CHECK(nothing == dropped && dropped > 0);
    CHECK(seed["games"]["m1"]["placements"]["Brinstar Morph Ball"]["shared"].as_string() == "Morph Ball");   // #33
    CHECK(labeled_item_name("none", "Nothing") == "Nothing");

    // found in one game: owed to all four, each by its own name
    delivery::Ledger ledger;
    CHECK(!varia_at.empty() && ledger.add(varia_at, varia_loc));
    for (const char *tag : {"m1", "m2", "m3", "m4"}) {
        const auto o = delivery::owed(seed, ledger, tag);
        CHECK(o.size() == 1 && o[0].item == "Varia Suit");
    }
    std::string text;
    CHECK(randomize::spoiler_text(dirs, seed, text, err) && text.find("Mode: Shared majors") != std::string::npos &&
          text.find("Varia Suit (shared)") != std::string::npos);
    hint::Hints hints;
    CHECK(hints.load(dirs.logic, seed, err));

    opts.freed_ammo = true;   // the freed checks hold ammo instead
    Json ammo;
    CHECK(make_varia_fixture(dirs, 5, {true, true, true, true}, "test", ammo, err, nullptr, true, false, true,
                                    {true, true, true, true}, &opts));
    size_t none = 0;
    for (const auto &[tag, g] : ammo["games"].members())
        for (const auto &[loc, p] : g["placements"].members()) none += p["game"].as_string() == "none";
    CHECK(none == 0 && ammo["freed_checks"].as_string() == "ammo");

    Json two;   // two games: only what both have is shared; Morph Ball anywhere (early_anywhere)
    CHECK(make_varia_fixture(dirs, 5, {true, false, false, true}, "test", two, err, nullptr, true, true, true,
                                    {true, false, false, true}, &opts));
    CHECK(two["shared_majors"]["Morph Ball"]["m4"].is_string() && !two["shared_majors"]["Spring Ball"].is_object());
    CHECK(two["early_items"].as_string() == "anywhere");
    CHECK(!make_varia_fixture(dirs, 5, {true, true, true, true}, "test", two, err, nullptr, false, false, true,
                                     {true, true, true, true}, &opts));   // needs a pooled seed
}

// A finished game releases its unchecked locations (DECISIONS.md #38): the others are owed what
// they held, the ledger keeps the finished list, and the hint skips the finished game's items.
static void test_release() {
    randomize::Dirs dirs;
    dirs.logic = std::string(QUADM_SOURCE_DIR) + "/data/logic";
    for (const char *tag : {"m1", "m2", "m3", "m4"})
        if (!std::filesystem::exists(dirs.logic + "/" + tag + ".json")) return;
    Json seed, kept;
    std::string err;
    CHECK(make_varia_fixture(dirs, 9, {true, true, true, true}, "test", seed, err, nullptr, true));
    CHECK(seed["release"].as_string() == "on_goal" && delivery::release_on_goal(seed));
    CHECK(make_varia_fixture(dirs, 9, {true, true, true, true}, "test", kept, err, nullptr, true, false, false));
    CHECK(kept["release"].as_string() == "off" && !delivery::release_on_goal(kept));
    Json old = seed;   // seeds from before the setting release
    old.set("release", Json());
    CHECK(delivery::release_on_goal(old));

    // items Zero Mission holds for Super Metroid
    size_t for_m3 = 0;
    for (const auto &[loc, p] : seed["games"]["m1"]["placements"].members())
        if (p["game"].as_string() == "m3") ++for_m3;
    CHECK(for_m3 > 0);
    delivery::Ledger ledger;
    CHECK(delivery::owed(seed, ledger, "m3").empty());
    const size_t m1_locs = seed["games"]["m1"]["placements"].size();
    CHECK(delivery::finish_game(seed, ledger, "m1") == int(m1_locs));
    CHECK(ledger.finished("m1") && !ledger.finished("m3"));
    CHECK(delivery::finish_game(seed, ledger, "m1") == 0);   // once
    size_t from_m1 = 0;
    for (const auto &o : delivery::owed(seed, ledger, "m3")) from_m1 += o.found_in == "m1";
    CHECK(from_m1 == for_m3);

    const std::string path = (std::filesystem::temp_directory_path() / "quadm_release_checks.json").string();
    CHECK(ledger.save(path, err));
    delivery::Ledger back;
    CHECK(back.load(path) && back.finished("m1") && back.checks().size() == ledger.checks().size());
    const std::array<bool, 4> subset{true, false, true, false};
    CHECK(!back.all_finished(subset));
    CHECK(back.all_finished({true, false, false, false}));
    CHECK(!back.all_finished({false, false, false, false}));
    CHECK(back.finish("m3") && back.all_finished(subset));
    CHECK(!back.finish("m3"));
    back.add_play_ms(3723456);
    CHECK(back.save(path, err) && ledger.load(path) && ledger.all_finished(subset));
    CHECK(ledger.play_ms() == 3723456 && !ledger.partial_time());
    CHECK(write_json_file(path, Json::parse(R"({"format":1,"finished":["m1"]})"), err));
    CHECK(back.load(path) && back.partial_time() && back.play_ms() == 0 && back.finished("m1"));
    back.add_play_ms(1234);
    CHECK(back.save(path, err) && ledger.load(path) && ledger.partial_time() && ledger.play_ms() == 1234);
    CHECK(!back.load(path + ".missing") && !back.all_finished(subset));
    CHECK(!back.partial_time() && back.play_ms() == 0);

    delivery::Ledger keep;   // release off: finished, nothing released
    CHECK(delivery::finish_game(kept, keep, "m1") == 0 && keep.finished("m1") && keep.checks().empty());

    hint::Hints hints;
    CHECK(hints.load(dirs.logic, seed, err));
    delivery::Ledger walk;
    walk.finish("m3");
    for (hint::Hint h = hints.next(seed, walk); h.state == hint::Hint::Next; h = hints.next(seed, walk)) {
        CHECK(h.owner != "m3");
        CHECK(walk.add(h.at, h.location));
    }
}

static void test_delivery() {
    Json morph = Json::parse(R"({"game":"m1","item":"Morph Ball"})");
    CHECK(delivery::found_item_label(morph) == "Morph Ball (M1)");
    morph.set("game", "m4");
    CHECK(delivery::found_item_label(morph) == "Morph Ball (M4)");
    morph.set("game", "m3");
    CHECK(delivery::found_item_label(morph) == "Morphing Ball (M3)");
    morph.set("shared", "Morph Ball");
    CHECK(delivery::found_item_label(morph) == "Morph Ball (Shared)");

    randomize::Dirs dirs;
    dirs.logic = std::string(QUADM_SOURCE_DIR) + "/data/logic";
    Json seed;
    std::string err;
    for (const char *tag : {"m1", "m2", "m3", "m4"})
        if (!std::filesystem::exists(dirs.logic + "/" + tag + ".json")) return;
    CHECK(make_varia_fixture(dirs, 42, {true, true, true, true}, "test", seed, err, nullptr, true));
    // check every location of m3 and m1, in that order
    delivery::Ledger ledger;
    for (const char *tag : {"m3", "m1"})
        for (const auto &[loc, p] : seed["games"][tag]["placements"].members()) CHECK(ledger.add(tag, loc));
    CHECK(!ledger.add("m3", seed["games"]["m3"]["placements"].members().front().first));
    const auto owed = delivery::owed(seed, ledger, "m4");
    int from_m3 = 0;
    for (const auto &o : owed) {
        CHECK(o.found_in == "m3" || o.found_in == "m1");
        CHECK(seed["games"][o.found_in]["placements"][o.location]["item"].as_string() == o.item);
        from_m3 += o.found_in == "m3";
    }
    CHECK(!owed.empty() && from_m3 > 0 && owed.front().found_in == "m3");   // ledger order kept
    const std::string path = (std::filesystem::temp_directory_path() / "quadm_checks_test.json").string();
    CHECK(ledger.save(path, err));
    delivery::Ledger back;
    CHECK(back.load(path) && back.checks() == ledger.checks());
    std::filesystem::remove(path);
    // AM2R: only its items found elsewhere go into the extra list
    Json m2;
    CHECK(read_json_file(dirs.logic + "/m2.json", m2, err));
    const auto m2_owed = delivery::owed(seed, ledger, "m2");
    const auto extra = delivery::am2r_extra_items(m2_owed, m2);
    CHECK(extra.size() == m2_owed.size());   // every one was found in m1 or m3
    CHECK(delivery::am2r_location_names(m2).size() == 134 + 5 - 5 || delivery::am2r_location_names(m2).size() >= 134);
    // the clients load their tables from the pinned apworlds
    delivery::Paths paths{std::string(QUADM_SOURCE_DIR) + "/data/patch", std::string(QUADM_SOURCE_DIR) + "/deps/src"};
    for (const char *tag : {"m1", "m3", "m4"}) {
        const bool have = std::filesystem::exists(paths.deps + (tag == std::string("m1") ? "/mzm-apworld"
                                                                 : tag == std::string("m3") ? "/archipelago"
                                                                                            : "/fusion-apworld"));
        if (!have) continue;
        auto c = delivery::make_client(tag, paths, err);
        if (!c) std::fprintf(stderr, "delivery client %s: %s\n", tag, err.c_str());
        CHECK(c != nullptr);
    }
    if (std::filesystem::exists(paths.deps + "/mzm-apworld")) {
        auto msg = mzm::item_message_bytes(paths.deps + "/mzm-apworld/patcher/data", "Charge Beam", "received from Super Metroid", err);
        CHECK(msg.size() > 20 && msg[msg.size() - 1] == 0xFF && msg[msg.size() - 2] == 0x00);
    }
}

// Stand-in sprites: GBA 4bpp round trip, colour reduction, resampling, the bank's PNG files.
static void test_sprites() {
    using namespace quadm::sprites;
    Sprite s;
    s.frames = 2;
    s.px.assign(512, 0);
    for (int f = 0; f < 2; ++f)
        for (int y = 0; y < 16; ++y)
            for (int x = 0; x < 16; ++x)
                if ((x + y + f) % 3) s.px[size_t(f) * 256 + size_t(y) * 16 + size_t(x)] = from_bgr555(uint16_t((x * 2) | (y * 2) << 5));
    std::vector<uint8_t> tiles, pal;
    encode_gba(s, tiles, pal);
    CHECK(tiles.size() == 256 && pal.size() == 32);
    uint16_t p[16];
    for (int i = 0; i < 16; ++i) p[i] = uint16_t(pal[2 * size_t(i)] | pal[2 * size_t(i) + 1] << 8);
    const Sprite back = decode_gba(tiles.data(), 2, p);
    int exact = 0, transparent_ok = 1;
    for (size_t i = 0; i < 512; ++i) {
        if ((s.px[i] >> 24) == 0) transparent_ok &= back.px[i] == 0;
        else exact += back.px[i] == s.px[i];
    }
    CHECK(transparent_ok == 1 && exact > 0);
    // few colours survive exactly
    Sprite two = s;
    for (auto &px : two.px)
        if (px) px = from_bgr555(0x7C00);
    encode_gba(two, tiles, pal);
    for (int i = 0; i < 16; ++i) p[i] = uint16_t(pal[2 * size_t(i)] | pal[2 * size_t(i) + 1] << 8);
    CHECK(decode_gba(tiles.data(), 2, p).px == two.px);
    // The two frames favour different SNES rows. Choose by their combined error;
    // a pixel that stays red in the source must keep its red colour in both frames.
    Sprite blink{2, std::vector<uint32_t>(512, 0)};
    uint16_t colors[32]{};
    colors[1] = 0x001F;    // red
    colors[17] = 0x7C00;   // blue
    const uint16_t allowed[] = {2, 2};
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x) {
            blink.px[y * 16 + x] = from_bgr555(colors[1]);
            blink.px[256 + y * 16 + x] = from_bgr555(colors[17]);
        }
    blink.px[256] = blink.px[0];
    blink.px[8] = blink.px[264] = from_bgr555(colors[17]);   // independent top-right quadrant
    std::vector<uint8_t> rows;
    encode_snes(blink, colors, 2, allowed, tiles, rows);
    CHECK((rows == std::vector<uint8_t>{0, 1, 0, 0, 0, 1, 0, 0}));
    const Sprite sm = decode_snes(tiles.data(), 2, rows.data(), colors, 2);
    CHECK(sm.px[0] == blink.px[0] && sm.px[256] == blink.px[0] && sm.px[16 * 8] == 0);
    CHECK(resample(s, 4).frames == 4 && resample(s, 4).at(1, 1, 0) == s.at(0, 1, 0) && resample(s, 4).at(2, 1, 0) == s.at(1, 1, 0));
    const std::string dir = (std::filesystem::temp_directory_path() / "quadm_bank_test").string();
    Bank bank(dir);
    std::string err;
    if (bank.put("m3", "Grappling Beam", s, err)) {   // without stb_image (no setup) the bank is off
        Sprite r;
        CHECK(bank.has("m3", "Grappling Beam") && bank.get("m3", "Grappling Beam", r, err));
        CHECK(r.frames == 2 && r.px == s.px);
    }
    std::filesystem::remove_all(dir);
    CHECK(am2r::standin_sprite("m3", "Grappling Beam") == "sQuadM_m3_Grappling_Beam");
    CHECK(is_missile_expansion("m1", "Super Missile Tank") && is_missile_expansion("m4", "Missile Tank"));
    CHECK(!is_missile_expansion("m4", "Super Missile") && !is_missile_expansion("m4", "Missile Data"));
    CHECK(am2r::lookalike("m4", "Wide Beam") != nullptr && am2r::lookalike("m3", "Grappling Beam") == nullptr);
}

static void test_mzm_codecs() {
    std::vector<uint8_t> d = codec_input(6000);
    CHECK(sha1_hex(d.data(), d.size()) == "2d1a1270169d2df7f78a2294cca898cad90fa674");
    std::vector<uint8_t> lz = mzm::lz10_compress(d);
    CHECK(lz.size() == 1732);
    CHECK(sha1_hex(lz.data(), lz.size()) == "303e5139687247892eb0d73c091c0b6d320e70ee");
    CHECK(mzm::lz10_decompress(lz.data(), lz.size()) == d);
    std::vector<uint8_t> rl = mzm::rle_compress(d);
    CHECK(rl.size() == 3450);
    CHECK(sha1_hex(rl.data(), rl.size()) == "c4eed718122cb6cb73aaec1a475852ccfbb121fd");
    CHECK(mzm::rle_decompress(rl.data(), rl.size()) == d);
    // Fusion writer (MARS compress.py): its own LZ77 encoder; its RLE agrees with MZM's here
    std::vector<uint8_t> mlz = mf::lz77_compress(d);
    CHECK(mlz.size() == 1761);
    CHECK(sha1_hex(mlz.data(), mlz.size()) == "d5901c728926f5d2dbf980c47d29c2dc9809bcd2");
    std::vector<uint8_t> mrl = mf::rle_compress(d);
    CHECK(sha1_hex(mrl.data(), mrl.size()) == "c4eed718122cb6cb73aaec1a475852ccfbb121fd");
}

// Super Metroid writer: CPython's random.Random(seed).randint(0, 0xFFFF) (VARIA's writeSeed)
static void test_python_random() {
    CHECK((sm::python_randint16(42, 3) == std::vector<uint32_t>{14592, 3278, 36048}));
    CHECK((sm::python_randint16(0x123456789ABCDEF0ull, 3) == std::vector<uint32_t>{62249, 61280, 45587}));
    CHECK((sm::python_randint16(0, 3) == std::vector<uint32_t>{50494, 55125, 5306}));
}

static void test_fill() {
    // A tiny world: Morph Ball opens the rest, a key opens the goal room.
    const char *text = R"({
      "format": 1, "game": "t1", "title": "Test", "source": {},
      "start": {"region": "Menu", "inventory": []},
      "goal": {"item": "Win"},
      "items": {"pool": {"Key": 1, "Missile": 3}, "early": ["Morph Ball"]},
      "regions": {
        "Menu": {"exits": [{"name": "start", "to": "A", "rule": true}]},
        "A": {"exits": [{"name": "A->B", "to": "B", "rule": {"item": "Morph Ball"}}]},
        "B": {"exits": [{"name": "B->C", "to": "C", "rule": {"and": [{"item": "Key"}, {"item": "Missile", "count": 2}]}}]},
        "C": {"exits": []}
      },
      "locations": {
        "a1": {"region": "A", "id": 1, "rule": true},
        "b1": {"region": "B", "id": 2, "rule": true},
        "b2": {"region": "B", "id": 3, "rule": true},
        "b3": {"region": "B", "id": 4, "rule": {"region": "B"}},
        "c1": {"region": "C", "id": 5, "rule": true},
        "goal": {"region": "C", "id": null, "rule": true, "event": "Win"}
      }})";
    logic::Game g;
    std::string err;
    CHECK(logic::load_game(Json::parse(text), g, err));
    for (uint64_t seed = 1; seed <= 50; ++seed) {
        fill::Result r;
        CHECK(fill::generate(g, seed, nullptr, r, err));
        CHECK(g.items[static_cast<size_t>(r.placement[static_cast<size_t>(g.location_ids["a1"])])] == "Morph Ball");
        logic::SweepResult s = logic::sweep(g, logic::Inventory(g.items.size(), 0), &r.placement, nullptr);
        CHECK(s.inventory[static_cast<size_t>(g.item_ids["Win"])] == 1);
    }
    fill::Result a, b;
    CHECK(fill::generate(g, 7, nullptr, a, err) && fill::generate(g, 7, nullptr, b, err));
    CHECK(a.placement == b.placement);  // same seed, same placements

    // The real logic files, when present: every seed must verify.
    for (const char *tag : {"m1", "m2", "m3", "m4"}) {
        std::string path = std::string(QUADM_SOURCE_DIR) + "/data/logic/" + tag + ".json";
        if (!std::filesystem::exists(path)) continue;
        logic::Game game;
        CHECK(logic::load_game_file(path, game, err));
        varia::Bosses bosses;
        logic::NativeFn native;
        if (game.uses_natives()) {
            CHECK(bosses.load(game.native, game, err));
            native = bosses.native_fn();
        }
        for (uint64_t seed = 1; seed <= 5; ++seed) {
            fill::Result r;
            bool ok = fill::generate(game, seed, &native, r, err, 100);
            if (!ok) std::fprintf(stderr, "%s seed %llu: %s\n", tag, static_cast<unsigned long long>(seed), err.c_str());
            CHECK(ok);
        }
    }

    // Multi-world pool over the tiny world twice: t2's Morph Ball can only be the sphere-1 item
    // when it is in t1's a1 or t2's a1, and every seed must still reach both goals.
    CHECK(fill::labeled_name("m1", "Charge Beam") == "Charge Beam (M1)");
    logic::Game g2;
    std::string text2 = text;
    text2.replace(text2.find("\"t1\""), 4, "\"t2\"");
    CHECK(logic::load_game(Json::parse(text2), g2, err));
    fill::World tw;
    tw.games = {&g, &g2};
    tw.natives = {nullptr, nullptr};
    int crossed = 0;
    for (uint64_t seed = 1; seed <= 50; ++seed) {
        fill::MultiResult r;
        CHECK(fill::generate_multi(tw, seed, r, err));
        for (int gi = 0; gi < 2; ++gi)
            for (size_t l = 0; l < r.placement[static_cast<size_t>(gi)].size(); ++l)
                if (r.placement[static_cast<size_t>(gi)][l] >= 0 && fill::item_game(r.placement[static_cast<size_t>(gi)][l]) != gi) ++crossed;
        // both a1s hold the two Morph Balls (the only sphere-1 locations)
        for (const logic::Game *tg : tw.games) {
            const int gi = tg == &g ? 0 : 1;
            const int p = r.placement[static_cast<size_t>(gi)][static_cast<size_t>(tg->location_ids.at("a1"))];
            CHECK(tw.games[static_cast<size_t>(fill::item_game(p))]->items[static_cast<size_t>(fill::item_id(p))] == "Morph Ball");
        }
    }
    CHECK(crossed > 0);

    // All four real games in one pool, when present.
    randomize::Dirs dirs;
    dirs.logic = std::string(QUADM_SOURCE_DIR) + "/data/logic";
    bool all = true;
    for (const char *tag : {"m1", "m2", "m3", "m4"}) all = all && std::filesystem::exists(dirs.logic + "/" + tag + ".json");
    if (all)
        for (uint64_t seed = 1; seed <= 3; ++seed) {
            Json doc;
            bool ok = make_varia_fixture(dirs, seed, {true, true, true, true}, "test", doc, err, nullptr, true);
            if (!ok) std::fprintf(stderr, "multi seed %llu: %s\n", static_cast<unsigned long long>(seed), err.c_str());
            CHECK(ok);
            CHECK(doc["mode"].as_string() == "multi_world_pool");
            int foreign = 0;
            for (const char *tag : {"m1", "m2", "m3", "m4"})
                for (const auto &[loc, p] : doc["games"][tag]["placements"].members()) foreign += p["game"].as_string() != tag;
            CHECK(foreign > 100);
            // Zero Mission's Morph Ball stays home (its save station needs it, DECISIONS.md #33)
            const Json &mb = doc["games"]["m1"]["placements"]["Brinstar Morph Ball"];
            CHECK(mb["game"].as_string() == "m1" && mb["item"].as_string() == "Morph Ball");
        }
}

static void test_varia_bosses() {
    CHECK(varia::python_round(2.675, 2) == 2.67);   // binary 2.67499999...
    CHECK(varia::python_round(0.125, 2) == 0.12);   // exact tie: to even
    CHECK(varia::python_round(0.375, 2) == 0.38);
    std::string dir = std::string(QUADM_SOURCE_DIR) + "/data/logic/";
    // every VARIA preset's logic against its own vectors (DECISIONS.md #49): m3.json is Regular
    for (const char *base : {"m3", "m3-newbie", "m3-casual", "m3-veteran", "m3-expert", "m3-master"}) {
        if (!std::filesystem::exists(dir + base + "_native_vectors.json")) continue;
        logic::Game g;
        std::string err;
        CHECK(logic::load_game_file(dir + base + ".json", g, err));
        varia::Bosses bosses;
        CHECK(bosses.load(g.native, g, err));
        Json vectors;
        CHECK(read_json_file(dir + base + "_native_vectors.json", vectors, err));
        int checked = 0, bad = 0;
        for (const Json &c : vectors["cases"].items()) {
            logic::Inventory inv(g.items.size(), 0);
            for (const auto &[name, n] : c["inv"].members()) inv[static_cast<size_t>(g.item_ids.at(name))] = n.as_int();
            for (const auto &[helper, want] : c["results"].members()) {
                std::optional<double> got = bosses.run(helper, inv);
                bool same = want.is_null() ? !got : (got && std::fabs(*got - want.as_number()) < 1e-9);
                if (!same && bad++ < 10)
                    std::fprintf(stderr, "VARIA %s %s: want %s got %s (%s)\n", base, helper.c_str(), want.dump().c_str(),
                                 got ? std::to_string(*got).c_str() : "fail", c["inv"].dump().c_str());
                ++checked;
            }
        }
        CHECK(checked > 1000);
        CHECK(bad == 0);
    }
}

int main(int argc, char **argv) {
    test_json();
    test_varia_bosses();
    test_mzm_offworld_sprites();
    test_delivery();
    test_hint();
    test_region_hints();
    test_logic_presets();
    test_sm_setup();
    test_maprando_seeds();
    test_release();
    test_shared_majors();
    test_uat();
    test_tracker();
    test_archipelago();
    test_ap_ledger();
    test_ap_session();
    test_sprites();
    test_mzm_codecs();
    test_python_random();
    test_fill();
    test_sha1();
    test_sha256();
#if defined(QUADM_HAVE_AM2R_INSTALL)
    test_am2r_install();
#endif
    test_seed();
    test_slots();
    test_verify();
    test_am2r_save();
    test_am2r_reply();
    test_am2r_watch();
    test_am2r_link();
    test_am2r_link_park();
    test_am2r_slot_saves();
    test_am2r_controls();
    test_am2r_seed_placement();
#if !defined(_WIN32)
    test_child_process();
#endif
    if (argc > 1) {
        test_host(argv[1]);
        test_maprando_delivery(argv[1]);
        test_fullpath(argv[1]);
        test_travel(argv[1]);
        test_fusion_hint_stations(argv[1]);
        test_fusion_equipment_delivery(argv[1]);
        test_resume(argv[1]);
    }
    else std::fprintf(stderr, "skipping host test: no core path given\n");
    if (g_failures) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("all tests passed\n");
    return 0;
}
