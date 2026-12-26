#pragma once
#include "DSP/Filters.h"
#include "Profiles/InstrumentProfile.h"

namespace sfim {

/**
    Procedural exciter / mechanical noise: PRNG noise through resonators with
    exponential envelopes. Fixed pool, no allocation.
*/
class NoiseBursts {
public:
    void prepare(double sr) { sampleRate = sr; for (auto& b : bursts) b.env = 0; rng.reseed(0x51F1Au); }

    /** amp is the approximate output RMS at onset. */
    void trigger(double hz, double q, double amp, double t60, double pan, int channel = 1) {
        if (amp <= 1.0e-6 || hz >= sampleRate * 0.45) return;
        Burst* best = &bursts[0];
        for (auto& b : bursts) if (b.env < best->env) best = &b;
        best->filter.reset();
        best->filter.set(hz, q, sampleRate);
        // Uniform noise has variance 1/3; a band-pass keeps ~ pi*hz/(q*sampleRate) of it.
        const double passed = std::sqrt(std::max(1.0e-4, kPi * hz / (q * sampleRate)) / 3.0);
        best->env = amp / passed;
        best->decay = decayPerSample(t60, sampleRate);
        best->pan = pan;
        best->channel = std::clamp(channel, 1, 16);
    }
    /** Render into per-channel buses so CC7/CC11 remain channel-local. */
    void process(const std::array<double*, 16>& left, const std::array<double*, 16>& right, int n) {
        for (auto& b : bursts) {
            if (b.env < 1.0e-6) continue;
            const size_t ch = size_t(std::clamp(b.channel, 1, 16) - 1);
            for (int i = 0; i < n; ++i) {
                const double y = b.filter.process(rng.bipolar()) * b.env;
                b.env *= b.decay;
                left[ch][i] += y * (1.0 - b.pan) * 1.414;
                right[ch][i] += y * b.pan * 1.414;
            }
        }
    }
    void clearChannel(int channel) {
        for (auto& b : bursts) if (b.channel == channel) b.env = 0;
    }
    void clear() { for (auto& b : bursts) b.env = 0; }
private:
    struct Burst { Resonator filter; double env = 0, decay = 0, pan = 0.5; int channel = 1; };
    std::array<Burst, 96> bursts;
    Rng rng;
    double sampleRate = 48000;
};

} // namespace sfim
