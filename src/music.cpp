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
    channels_ = channels;
    rate_ = rate;
    pos_ = 0;
    SDL_AudioSpec spec{SDL_AUDIO_S16, channels, rate};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!stream_) {
        error = std::string("no audio: ") + SDL_GetError();
        pcm_.clear();
        return false;
    }
    SDL_SetAudioStreamGain(stream_, gain);
    update();
    SDL_ResumeAudioStreamDevice(stream_);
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

// Call every frame: tops up the stream, wrapping to the start of the track.
void Music::update() {
    if (!stream_ || pcm_.empty()) return;
    // Keep about two seconds queued, read from the decoded track in a loop.
    const int target = rate_ * channels_ * int(sizeof(short)) * 2;
    while (SDL_GetAudioStreamQueued(stream_) < target) {
        const size_t chunk = std::min(pcm_.size() - pos_, size_t(rate_) * size_t(channels_) / 2);   // 0.5 s
        SDL_PutAudioStreamData(stream_, pcm_.data() + pos_, int(chunk * sizeof(short)));
        pos_ += chunk;
        if (pos_ >= pcm_.size()) pos_ = 0;
    }
}

}  // namespace quadm
