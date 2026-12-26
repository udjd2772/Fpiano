#pragma once
#include "DSP/Filters.h"
#include "Profiles/InstrumentProfile.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace sfim {

/**
    Bounded real-time approximation of a measured bridge point-mobility spectrum.

    The offline fit stores effective SDOF mass/damping/stiffness values. In the
    audio callback we use a small parallel resonator bank blended with a direct
    path. This is a stable coloration/transfer approximation, not a full
    force-to-velocity state-space model or a bridge FEM.
*/
class BridgeMobilityBank {
public:
    static constexpr int kMaxModes = 24;

    void configure(const BridgeModel& model, double sampleRate) {
        clear();
        // Defensive boundary: profile loading validates these values, but the
        // DSP component must remain safe when used independently in tests/tools.
        if (!std::isfinite(sampleRate) || sampleRate < 8000.0 || sampleRate > 768000.0
            || model.source <= 0 || !std::isfinite(double(model.mix))) return;
        mix_ = std::clamp(double(model.mix), 0.0, 0.6);
        double sum = 0.0;
        for (const auto& mode : model.modes) {
            if (!std::isfinite(double(mode.hz)) || !std::isfinite(double(mode.q))
                || !std::isfinite(double(mode.relativeWeight)) || mode.hz < 5.0f
                || mode.hz > float(sampleRate * 0.45) || mode.q < 0.5f
                || mode.q > 500.0f || mode.relativeWeight <= 0.0f) continue;
            sum += double(mode.relativeWeight);
        }
        if (!(sum > 1.0e-12) || !std::isfinite(sum)) { mix_ = 0.0; return; }
        for (const auto& mode : model.modes) {
            if (!std::isfinite(double(mode.hz)) || !std::isfinite(double(mode.q))
                || !std::isfinite(double(mode.relativeWeight)) || mode.hz < 5.0f
                || mode.hz > float(sampleRate * 0.45) || mode.q < 0.5f
                || mode.q > 500.0f || mode.relativeWeight <= 0.0f) continue;
            if (count_ >= kMaxModes) break;
            resonators_[size_t(count_)].set(mode.hz, mode.q, sampleRate);
            weights_[size_t(count_)] = double(mode.relativeWeight) / sum;
            ++count_;
        }
        if (count_ == 0) mix_ = 0.0;
    }

    void process(const double* input, double* output, int samples) {
        if (samples <= 0) return;
        if (count_ == 0 || mix_ <= 0.0) {
            if (input != output) std::copy_n(input, samples, output);
            return;
        }
        const double dry = 1.0 - mix_;
        for (int i = 0; i < samples; ++i) {
            double modal = 0.0;
            const double x = input[i];
            for (int m = 0; m < count_; ++m)
                modal += resonators_[size_t(m)].process(x) * weights_[size_t(m)];
            output[i] = dry * x + mix_ * modal;
        }
    }

    /** Clear filter history while retaining the adopted profile configuration. */
    void reset() {
        for (auto& r : resonators_) r.reset();
    }

    /** Remove configuration as well as filter history. Used before reconfiguration. */
    void clear() {
        reset();
        weights_.fill(0.0);
        count_ = 0;
        mix_ = 0.0;
    }

    int modeCount() const { return count_; }
    double mix() const { return mix_; }

private:
    std::array<Resonator, kMaxModes> resonators_{};
    std::array<double, kMaxModes> weights_{};
    int count_ = 0;
    double mix_ = 0.0;
};

} // namespace sfim
