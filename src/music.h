// SPDX-License-Identifier: GPL-3.0-or-later
// Looped background music for QuadM's own screens, decoded from Ogg Vorbis files in the user's
// game installs (no game audio is stored in QuadM; DECISIONS.md #9).
#pragma once

#include <SDL3/SDL.h>

#include <string>
#include <vector>

namespace quadm {

class Music {
public:
    ~Music() { stop(); }
    // Decodes the whole file and starts it looping. Returns false (and plays nothing) if the file
    // can't be read or QuadM was built without stb_vorbis.
    bool play(const std::string &ogg_path, float gain, std::string &error);
    void stop();
    void update();   // call every frame: tops up the stream so the loop never runs dry
    bool playing() const { return stream_ != nullptr; }

private:
    SDL_AudioStream *stream_ = nullptr;
    std::vector<short> pcm_;   // interleaved, whole track
    size_t pos_ = 0;           // next sample to queue; wraps to 0 to loop
    int channels_ = 2;
    int rate_ = 44100;
};

}  // namespace quadm
