// SPDX-License-Identifier: GPL-3.0-or-later
// Loads one libretro core from a shared library and drives it.
// Platform-neutral and SDL-free so it can be tested headless.
#pragma once

#include "libretro_api.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace quadm {

struct VideoFrame {
    const void *data = nullptr;   // nullptr = core asked to repeat the previous frame
    unsigned width = 0;
    unsigned height = 0;
    size_t pitch = 0;
    retro_pixel_format format = RETRO_PIXEL_FORMAT_0RGB1555;
};

// Callbacks the frontend (SDL hub, or a test) supplies.
struct HostCallbacks {
    std::function<void(const VideoFrame &)> video;
    std::function<void(const int16_t *samples, size_t frames)> audio;   // interleaved stereo
    std::function<void()> poll_input;
    std::function<bool(unsigned port, unsigned id)> joypad_pressed;     // RETRO_DEVICE_ID_JOYPAD_*
    std::function<void(retro_log_level, const std::string &)> log;
};

class LibretroCore {
public:
    LibretroCore() = default;
    ~LibretroCore();
    LibretroCore(const LibretroCore &) = delete;
    LibretroCore &operator=(const LibretroCore &) = delete;

    // Load the shared library and call retro_init. Only one core may be live at a time.
    bool open(const std::string &library_path, const std::string &system_dir,
              const std::string &save_dir, HostCallbacks callbacks, std::string &error);

    // Load a ROM image already read (and verified, and later patched) by the hub.
    // `path` must be a writable file path: cores that need a real file (need_fullpath, e.g. bsnes)
    // get the image written there; others receive the data in memory. Cores may name save files
    // after it.
    bool load_game(const std::string &path, std::vector<uint8_t> image, std::string &error);

    void run_frame();
    void reset();

    // Whole-machine snapshots (retro_serialize). Tied to the core build that made them.
    bool save_state(std::vector<uint8_t> &out) const;
    bool load_state(const std::vector<uint8_t> &state);
    void close();   // unload game, retro_deinit, unload library

    // Save RAM (cartridge battery saves).
    bool load_save_ram(const std::string &path);
    bool write_save_ram(const std::string &path) const;

    // Memory access for module hooks. Region is RETRO_MEMORY_*.
    uint8_t *memory(unsigned region, size_t &size) const;

    // Memory by the console's own bus address, through the core's memory maps
    // (RETRO_ENVIRONMENT_SET_MEMORY_MAPS; mGBA maps IWRAM at 0x03000000, EWRAM at 0x02000000).
    // Returns nullptr if unmapped; `avail` = bytes readable from the returned pointer.
    uint8_t *map_address(uint64_t address, size_t &avail) const;

    const retro_system_info &system_info() const { return sysinfo_; }
    const retro_system_av_info &av_info() const { return avinfo_; }
    retro_pixel_format pixel_format() const { return pixel_format_; }
    bool is_open() const { return lib_ != nullptr; }
    bool game_loaded() const { return game_loaded_; }

    // Used by the static C callbacks.
    bool handle_environment(unsigned cmd, void *data);
    static LibretroCore *active();

    HostCallbacks callbacks;

private:
    void *lib_ = nullptr;
    bool initialized_ = false;
    bool game_loaded_ = false;
    std::string system_dir_;
    std::string save_dir_;
    std::vector<uint8_t> rom_;
    std::string rom_path_;
    retro_system_info sysinfo_{};
    retro_system_av_info avinfo_{};
    retro_pixel_format pixel_format_ = RETRO_PIXEL_FORMAT_0RGB1555;
    std::vector<retro_memory_descriptor> memory_map_;

    struct Api;
    Api *api_ = nullptr;
};

}  // namespace quadm
