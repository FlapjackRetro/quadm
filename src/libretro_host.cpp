// SPDX-License-Identifier: GPL-3.0-or-later
// The libretro frontend (libretro_host.h): loads a core library, binds its retro_*
// entry points and answers its callbacks. Libretro callbacks carry no context pointer,
// so one core is active at a time (g_active) and the callbacks forward to it.
#include "libretro_host.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <type_traits>

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#else
#  include <dlfcn.h>
#endif

namespace quadm {

namespace {

// The open core; at most one.
LibretroCore *g_active = nullptr;

void *lib_open(const std::string &path) {
#if defined(_WIN32)
    return reinterpret_cast<void *>(LoadLibraryA(path.c_str()));
#else
    return dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
}

void *lib_sym(void *lib, const char *name) {
#if defined(_WIN32)
    return reinterpret_cast<void *>(GetProcAddress(reinterpret_cast<HMODULE>(lib), name));
#else
    return dlsym(lib, name);
#endif
}

void lib_close(void *lib) {
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(lib));
#else
    dlclose(lib);
#endif
}

std::string lib_error() {
#if defined(_WIN32)
    return "Windows error " + std::to_string(GetLastError());
#else
    const char *e = dlerror();
    return e ? e : "unknown error";
#endif
}

// The core's log, with trailing newlines trimmed, to callbacks.log.
void log_printf(retro_log_level level, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::string msg(buf);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == '\r')) msg.pop_back();
    if (g_active && g_active->callbacks.log) g_active->callbacks.log(level, msg);
}

bool cb_environment(unsigned cmd, void *data) {
    return g_active ? g_active->handle_environment(cmd, data) : false;
}

void cb_video(const void *data, unsigned w, unsigned h, size_t pitch) {
    if (!g_active || !g_active->callbacks.video) return;
    VideoFrame f;
    f.data = data;
    f.width = w;
    f.height = h;
    f.pitch = pitch;
    f.format = g_active->pixel_format();
    g_active->callbacks.video(f);
}

size_t cb_audio_batch(const int16_t *data, size_t frames) {
    if (g_active && g_active->callbacks.audio) g_active->callbacks.audio(data, frames);
    return frames;
}

void cb_audio_sample(int16_t l, int16_t r) {
    int16_t s[2] = {l, r};
    cb_audio_batch(s, 1);
}

void cb_input_poll() {
    if (g_active && g_active->callbacks.poll_input) g_active->callbacks.poll_input();
}

// Joypad only; other devices read as nothing pressed.
int16_t cb_input_state(unsigned port, unsigned device, unsigned /*index*/, unsigned id) {
    if (!g_active || device != RETRO_DEVICE_JOYPAD || !g_active->callbacks.joypad_pressed) return 0;
    return g_active->callbacks.joypad_pressed(port, id) ? 1 : 0;
}

bool read_file(const std::string &path, std::vector<uint8_t> &out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    return true;
}

}  // namespace

struct LibretroCore::Api {
    void (*set_environment)(retro_environment_t);
    void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample)(retro_audio_sample_t);
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    void (*init)();
    void (*deinit)();
    unsigned (*api_version)();
    void (*get_system_info)(retro_system_info *);
    void (*get_system_av_info)(retro_system_av_info *);
    void (*reset)();
    void (*run)();
    bool (*load_game)(const retro_game_info *);
    void (*unload_game)();
    void *(*get_memory_data)(unsigned);
    size_t (*get_memory_size)(unsigned);
    size_t (*serialize_size)();
    bool (*serialize)(void *, size_t);
    bool (*unserialize)(const void *, size_t);
};

LibretroCore *LibretroCore::active() { return g_active; }

LibretroCore::~LibretroCore() { close(); }

// (libretro_host.h) Load the library, bind every entry point (failing if any is missing
// or the API version differs), install the callbacks and call retro_init.
bool LibretroCore::open(const std::string &library_path, const std::string &system_dir,
                        const std::string &save_dir, HostCallbacks cbs, std::string &error) {
    if (g_active) {
        error = "another core is already open";
        return false;
    }
    lib_ = lib_open(library_path);
    if (!lib_) {
        error = "cannot load " + library_path + ": " + lib_error();
        return false;
    }

    api_ = new Api{};
    bool ok = true;
    auto bind = [&](auto &fn, const char *name) {
        void *p = lib_sym(lib_, name);
        if (!p) {
            error = std::string("core is missing symbol ") + name;
            ok = false;
        }
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(p);
    };
    bind(api_->set_environment, "retro_set_environment");
    bind(api_->set_video_refresh, "retro_set_video_refresh");
    bind(api_->set_audio_sample, "retro_set_audio_sample");
    bind(api_->set_audio_sample_batch, "retro_set_audio_sample_batch");
    bind(api_->set_input_poll, "retro_set_input_poll");
    bind(api_->set_input_state, "retro_set_input_state");
    bind(api_->init, "retro_init");
    bind(api_->deinit, "retro_deinit");
    bind(api_->api_version, "retro_api_version");
    bind(api_->get_system_info, "retro_get_system_info");
    bind(api_->get_system_av_info, "retro_get_system_av_info");
    bind(api_->reset, "retro_reset");
    bind(api_->run, "retro_run");
    bind(api_->load_game, "retro_load_game");
    bind(api_->unload_game, "retro_unload_game");
    bind(api_->get_memory_data, "retro_get_memory_data");
    bind(api_->get_memory_size, "retro_get_memory_size");
    bind(api_->serialize_size, "retro_serialize_size");
    bind(api_->serialize, "retro_serialize");
    bind(api_->unserialize, "retro_unserialize");
    if (!ok) {
        close();
        return false;
    }
    if (api_->api_version() != RETRO_API_VERSION) {
        error = "unsupported libretro API version";
        close();
        return false;
    }

    callbacks = std::move(cbs);
    system_dir_ = system_dir;
    save_dir_ = save_dir;
    g_active = this;

    api_->set_environment(cb_environment);
    api_->set_video_refresh(cb_video);
    api_->set_audio_sample(cb_audio_sample);
    api_->set_audio_sample_batch(cb_audio_batch);
    api_->set_input_poll(cb_input_poll);
    api_->set_input_state(cb_input_state);
    api_->get_system_info(&sysinfo_);
    api_->init();
    initialized_ = true;
    return true;
}

// (libretro_host.h) Hand the core a prepared image; `image` is kept alive while it runs.
bool LibretroCore::load_game(const std::string &path, std::vector<uint8_t> image,
                             std::string &error) {
    if (!initialized_) {
        error = "core not open";
        return false;
    }
    rom_ = std::move(image);
    rom_path_ = path;
    if (sysinfo_.need_fullpath) {
        // Cores like bsnes ignore `data` and read the file at `path` themselves. Write the hub's
        // prepared image (verified, header-stripped, later patched) there so that is what runs.
        std::ofstream out(rom_path_, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char *>(rom_.data()), static_cast<std::streamsize>(rom_.size()));
        if (!out) {
            error = "cannot write game image for core to " + rom_path_;
            return false;
        }
    }
    retro_game_info info{};
    info.path = rom_path_.c_str();
    info.data = rom_.data();
    info.size = rom_.size();
    if (!api_->load_game(&info)) {
        error = "core refused the ROM";
        return false;
    }
    game_loaded_ = true;
    api_->get_system_av_info(&avinfo_);
    return true;
}

void LibretroCore::run_frame() {
    if (game_loaded_) api_->run();
}

void LibretroCore::reset() {
    if (game_loaded_) api_->reset();
}

// (libretro_host.h) The core's save state (retro_serialize); false when it has none.
bool LibretroCore::save_state(std::vector<uint8_t> &out) const {
    if (!game_loaded_) return false;
    const size_t size = api_->serialize_size();
    if (size == 0) return false;
    out.assign(size, 0);
    return api_->serialize(out.data(), out.size());
}

bool LibretroCore::load_state(const std::vector<uint8_t> &state) {
    if (!game_loaded_ || state.empty()) return false;
    return api_->unserialize(state.data(), state.size());
}

// (libretro_host.h) Unload and deinit, unload the library, and clear what the core set.
void LibretroCore::close() {
    if (api_) {
        if (game_loaded_) api_->unload_game();
        if (initialized_) api_->deinit();
    }
    game_loaded_ = false;
    initialized_ = false;
    memory_map_.clear();
    // Reset everything a core can set, so the next core starts from libretro defaults.
    // (bsnes never calls SET_PIXEL_FORMAT, so it relies on the 0RGB1555 default.)
    pixel_format_ = RETRO_PIXEL_FORMAT_0RGB1555;
    sysinfo_ = {};
    avinfo_ = {};
    rom_.clear();
    rom_path_.clear();
    if (lib_) lib_close(lib_);
    lib_ = nullptr;
    delete api_;
    api_ = nullptr;
    if (g_active == this) g_active = nullptr;
}

uint8_t *LibretroCore::memory(unsigned region, size_t &size) const {
    size = 0;
    if (!game_loaded_) return nullptr;
    size = api_->get_memory_size(region);
    return static_cast<uint8_t *>(api_->get_memory_data(region));
}

// (libretro_host.h) A bus address through the core's memory map (SET_MEMORY_MAPS):
// descriptors match by select mask, or by range when it has none; mirrors wrap. `avail`
// is the bytes left in that region from there.
uint8_t *LibretroCore::map_address(uint64_t address, size_t &avail) const {
    avail = 0;
    for (const retro_memory_descriptor &d : memory_map_) {
        if (!d.ptr || d.len == 0) continue;
        const bool hit = d.select ? (address & d.select) == (d.start & d.select)
                                  : (address >= d.start && address < d.start + d.len);
        if (!hit || address < d.start) continue;
        size_t off = size_t(address - d.start);
        if (off >= d.len) off %= d.len;   // mirrored region
        avail = d.len - off;
        return static_cast<uint8_t *>(d.ptr) + d.offset + off;
    }
    return nullptr;
}

// (libretro_host.h) A save file into the core's save RAM; a shorter file fills the start.
bool LibretroCore::load_save_ram(const std::string &path) {
    size_t size = 0;
    uint8_t *ram = memory(RETRO_MEMORY_SAVE_RAM, size);
    if (!ram || size == 0) return false;
    std::vector<uint8_t> data;
    if (!read_file(path, data)) return false;
    std::memcpy(ram, data.data(), data.size() < size ? data.size() : size);
    return true;
}

bool LibretroCore::write_save_ram(const std::string &path) const {
    size_t size = 0;
    const uint8_t *ram = memory(RETRO_MEMORY_SAVE_RAM, size);
    if (!ram || size == 0) return false;
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f.write(reinterpret_cast<const char *>(ram), static_cast<std::streamsize>(size));
    return static_cast<bool>(f);
}

// (libretro_host.h) The environment calls the cores QuadM runs need; anything else is
// refused (false), which libretro cores treat as not supported.
bool LibretroCore::handle_environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *static_cast<bool *>(data) = true;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT: {
        auto fmt = *static_cast<const retro_pixel_format *>(data);
        if (fmt != RETRO_PIXEL_FORMAT_0RGB1555 && fmt != RETRO_PIXEL_FORMAT_XRGB8888 &&
            fmt != RETRO_PIXEL_FORMAT_RGB565)
            return false;
        pixel_format_ = fmt;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *static_cast<const char **>(data) = system_dir_.c_str();
        return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *static_cast<const char **>(data) = save_dir_.c_str();
        return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        static_cast<retro_log_callback *>(data)->log = log_printf;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE:
        // No overrides yet: cores fall back to their defaults.
        static_cast<retro_variable *>(data)->value = nullptr;
        return false;
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *static_cast<bool *>(data) = false;
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS:
        return true;
    case RETRO_ENVIRONMENT_GET_CORE_OPTIONS_VERSION:
        *static_cast<unsigned *>(data) = 0;   // legacy SET_VARIABLES path
        return true;
    case RETRO_ENVIRONMENT_SET_MEMORY_MAPS: {
        auto *map = static_cast<const retro_memory_map *>(data);
        memory_map_.assign(map->descriptors, map->descriptors + map->num_descriptors);
        return true;
    }
    default:
        return false;
    }
}

}  // namespace quadm
