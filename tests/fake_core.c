/* SPDX-License-Identifier: GPL-3.0-or-later
 * A tiny libretro core for testing the host without real emulators or ROMs.
 * Video: 160x144 XRGB8888 frames whose first pixel encodes the frame count.
 * Save RAM: 64 bytes; byte 0 counts frames since load (on top of the loaded save).
 * System RAM byte 0 holds the last joypad bitmask read.
 */
#include "../src/libretro_api.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#  define EXPORT __declspec(dllexport)
#else
#  define EXPORT __attribute__((visibility("default")))
#endif

static retro_environment_t env_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t poll_cb;
static retro_input_state_t input_cb;

static uint32_t frame_buf[160 * 144];
static uint8_t save_ram[64];
static uint8_t sys_ram[0x20000];  /* SNES WRAM; first 32 KiB also exposed as GBA IWRAM */
static unsigned frames;
static size_t rom_size;

EXPORT void retro_set_environment(retro_environment_t cb) { env_cb = cb; }
EXPORT void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
EXPORT void retro_set_audio_sample(retro_audio_sample_t cb) { (void)cb; }
EXPORT void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
EXPORT void retro_set_input_poll(retro_input_poll_t cb) { poll_cb = cb; }
EXPORT void retro_set_input_state(retro_input_state_t cb) { input_cb = cb; }

EXPORT void retro_init(void) { frames = 0; }
EXPORT void retro_deinit(void) {}
EXPORT unsigned retro_api_version(void) { return RETRO_API_VERSION; }

EXPORT void retro_get_system_info(struct retro_system_info *info) {
    memset(info, 0, sizeof *info);
    info->library_name = "QuadM fake core";
    info->library_version = "1";
    info->valid_extensions = "bin";
    info->need_fullpath = getenv("QUADM_FAKE_FULLPATH") != NULL;
}

EXPORT void retro_get_system_av_info(struct retro_system_av_info *info) {
    info->geometry.base_width = 160;
    info->geometry.base_height = 144;
    info->geometry.max_width = 160;
    info->geometry.max_height = 144;
    info->geometry.aspect_ratio = 160.0f / 144.0f;
    info->timing.fps = 60.0;
    info->timing.sample_rate = 32768.0;
}

EXPORT bool retro_load_game(const struct retro_game_info *game) {
    enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!game || !env_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt)) return false;
    if (getenv("QUADM_FAKE_FULLPATH")) {
        /* Like bsnes: ignore data, read the file at path. */
        FILE *f = fopen(game->path, "rb");
        if (!f) return false;
        fseek(f, 0, SEEK_END);
        rom_size = (size_t)ftell(f);
        fclose(f);
    } else {
        if (!game->data) return false;
        rom_size = game->size;
    }
    sys_ram[1] = (uint8_t)rom_size;
    {
        /* Like mGBA: expose RAM by bus address (system RAM mapped at 0x03000000). */
        static struct retro_memory_descriptor desc;
        static struct retro_memory_map map;
        memset(&desc, 0, sizeof desc);
        desc.ptr = sys_ram;
        desc.start = 0x03000000;
        desc.select = 0xFF000000;
        desc.len = 0x8000;
        map.descriptors = &desc;
        map.num_descriptors = 1;
        env_cb(RETRO_ENVIRONMENT_SET_MEMORY_MAPS, &map);
    }
    return true;
}

EXPORT void retro_unload_game(void) { rom_size = 0; }
EXPORT void retro_reset(void) { frames = 0; }

EXPORT void retro_run(void) {
    int16_t silence[2 * 546];
    unsigned id;
    uint8_t mask = 0;
    poll_cb();
    for (id = 0; id < 8; ++id)
        if (input_cb(0, RETRO_DEVICE_JOYPAD, 0, id)) mask |= (uint8_t)(1u << id);
    sys_ram[0] = mask;
    ++frames;
    save_ram[0]++;
    frame_buf[0] = frames;
    video_cb(frame_buf, 160, 144, 160 * sizeof(uint32_t));
    memset(silence, 0, sizeof silence);
    audio_batch_cb(silence, 546);
}

EXPORT void *retro_get_memory_data(unsigned id) {
    if (id == RETRO_MEMORY_SAVE_RAM) return save_ram;
    if (id == RETRO_MEMORY_SYSTEM_RAM) return sys_ram;
    return NULL;
}

EXPORT size_t retro_get_memory_size(unsigned id) {
    if (id == RETRO_MEMORY_SAVE_RAM) return sizeof save_ram;
    if (id == RETRO_MEMORY_SYSTEM_RAM) return sizeof sys_ram;
    return 0;
}

/* Snapshot: frame counter plus both RAM regions. */
EXPORT size_t retro_serialize_size(void) { return sizeof frames + sizeof sys_ram + sizeof save_ram; }
EXPORT bool retro_serialize(void *data, size_t size) {
    uint8_t *p = (uint8_t *)data;
    if (size < retro_serialize_size()) return false;
    memcpy(p, &frames, sizeof frames);
    memcpy(p + sizeof frames, sys_ram, sizeof sys_ram);
    memcpy(p + sizeof frames + sizeof sys_ram, save_ram, sizeof save_ram);
    return true;
}
EXPORT bool retro_unserialize(const void *data, size_t size) {
    const uint8_t *p = (const uint8_t *)data;
    if (size != retro_serialize_size()) return false;
    memcpy(&frames, p, sizeof frames);
    memcpy(sys_ram, p + sizeof frames, sizeof sys_ram);
    memcpy(save_ram, p + sizeof frames + sizeof sys_ram, sizeof save_ram);
    return true;
}

/* Unused parts of the API, exported for completeness. */
EXPORT void retro_set_controller_port_device(unsigned port, unsigned device) { (void)port; (void)device; }
EXPORT void retro_cheat_reset(void) {}
EXPORT void retro_cheat_set(unsigned i, bool e, const char *c) { (void)i; (void)e; (void)c; }
EXPORT bool retro_load_game_special(unsigned t, const struct retro_game_info *i, size_t n) { (void)t; (void)i; (void)n; return false; }
EXPORT unsigned retro_get_region(void) { return 0; }
