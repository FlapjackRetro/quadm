// SPDX-License-Identifier: GPL-3.0-or-later
// Hub menu music (music.h): an Ogg track decoded whole by stb_vorbis and looped through an
// SDL audio stream. Built without stb_vorbis, play() reports why and the hub stays silent.
#include "music.h"

#include <algorithm>
#include <cstdlib>

#if QUADM_HAVE_VORBIS
extern "C" int stb_vorbis_decode_filename(const char *filename, int *channels, int *sample_rate, short **output);
#endif

namespace quadm {

// Replaces any track playing; gain 1.0 is the file's own level.
bool Music::play(const std::string &ogg_path, float gain, std::string &error) {
    stop();
#if QUADM_HAVE_VORBIS
    int channels = 0, rate = 0;
    short *data = nullptr;
    const int frames = stb_vorbis_decode_filename(ogg_path.c_str(), &channels, &rate, &data);
    if (frames <= 0 || !data || channels < 1) {
        if (data) std::free(data);
        error = "cannot decode " + ogg_path;
        return false;
    }
    pcm_.assign(data, data + size_t(frames) * size_t(channels));
    std::free(data);
    pos_ = 0;
    SDL_AudioSpec spec{SDL_AUDIO_S16, channels, rate};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, feed, this);
    if (!stream_) {
        error = std::string("no audio: ") + SDL_GetError();
        pcm_.clear();
        return false;
    }
    SDL_SetAudioStreamGain(stream_, gain);
    if (!SDL_ResumeAudioStreamDevice(stream_)) {
        error = std::string("cannot start audio: ") + SDL_GetError();
        stop();
        return false;
    }
    return true;
#else
    (void)ogg_path;
    (void)gain;
    error = "built without stb_vorbis (run scripts/setup): no music";
    return false;
#endif
}

void Music::stop() {
    if (stream_) SDL_DestroyAudioStream(stream_);
    stream_ = nullptr;
    pcm_.clear();
}

// SDL requests whole input frames. Only its audio callback advances the cursor;
// stop() destroys the stream before releasing the decoded track.
void SDLCALL Music::feed(void *userdata, SDL_AudioStream *stream, int additional_bytes, int) {
    auto &music = *static_cast<Music *>(userdata);
    while (additional_bytes > 0) {
        const size_t samples = std::min(size_t(additional_bytes) / sizeof(short), music.pcm_.size() - music.pos_);
        const int bytes = int(samples * sizeof(short));
        if (!bytes || !SDL_PutAudioStreamData(stream, music.pcm_.data() + music.pos_, bytes)) return;
        music.pos_ += samples;
        if (music.pos_ == music.pcm_.size()) music.pos_ = 0;
        additional_bytes -= bytes;
    }
}

}  // namespace quadm
