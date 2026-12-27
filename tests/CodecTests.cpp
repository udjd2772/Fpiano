// Decodes the compressed fixtures through the loader the application uses.
#include "Audio/JuceAudioLoader.h"
#include <cmath>
#include <cstdio>

int main() {
    const auto load = sfim::makeJuceAudioLoader();
    int failures = 0;
    for (const char* name : {"tone.flac", "tone.ogg", "tone.opus", "tone.mp3"}) {
        sfim::AudioData audio;
        std::string error;
        const bool ok = load(std::string(SFIM_FIXTURE_DIR) + "/" + name, audio, error);
        float peak = 0;
        if (ok && !audio.channels.empty())
            for (const float v : audio.channels[0]) peak = std::max(peak, std::abs(v));
        const bool good = ok && audio.sampleRate == 48000 && audio.channels.size() == 2
                          && audio.frames() > 14000 && audio.frames() < 20000 && peak > 0.3f && peak < 0.7f;
        std::printf("%s %-10s frames=%zu peak=%.3f %s\n", good ? "OK  " : "FAIL", name, audio.frames(), double(peak), error.c_str());
        if (!good) ++failures;
    }
    return failures == 0 ? 0 : 1;
}
