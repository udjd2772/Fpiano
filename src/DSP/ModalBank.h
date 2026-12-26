#pragma once
#include "DSP/Filters.h"
#include "Profiles/InstrumentProfile.h"
#include <complex>

namespace sfim {

/**
    First-order allpass used to reproduce the measured right-vs-left phase at a
    soundboard mode's centre frequency. Its coefficient is solved offline in
    configure(); process() is allocation-free and uses two scalar states.
*/
struct ModalAllpass {
    double a = 0.0, x1 = 0.0, y1 = 0.0;
    bool enabled = false;

    static double responsePhase(double coefficient, double omega) {
        const double c = std::cos(omega), s = std::sin(omega);
        const double numerator = std::atan2(-s, coefficient + c);
        const double denominator = std::atan2(-coefficient * s, 1.0 + coefficient * c);
        return std::remainder(numerator - denominator, kTwoPi);
    }
    void configure(double hz, double targetPhase, double sampleRate) {
        a = 0.0; x1 = y1 = 0.0; enabled = false;
        if (!std::isfinite(targetPhase) || std::abs(targetPhase) < 0.025
            || !(sampleRate > 0.0) || !(hz > 0.0)) return;
        const double omega = kTwoPi * std::clamp(hz, 5.0, sampleRate * 0.45) / sampleRate;
        double bestError = 1.0e9, bestA = 0.0;
        // A bounded grid search is performed only when profiles are adopted.
        for (int i = 0; i <= 256; ++i) {
            const double candidate = -0.98 + 1.96 * double(i) / 256.0;
            const double error = std::abs(std::remainder(responsePhase(candidate, omega) - targetPhase, kTwoPi));
            if (error < bestError) { bestError = error; bestA = candidate; }
        }
        // Do not install an allpass if the requested phase is outside the
        // realizable response range at this centre frequency.
        if (bestError <= 0.20) { a = bestA; enabled = true; }
    }
    double process(double x) {
        if (!enabled) return x;
        const double y = a * x + x1 - a * y1;
        x1 = x; y1 = y;
        return y;
    }
    void reset() { x1 = y1 = 0.0; }
};

/** Soundboard / body modes excited by the string/bridge mix. */
class ModalBank {
public:
    void configure(const std::vector<BodyMode>& modes, double sampleRate) {
        count = static_cast<int>(std::min<size_t>(modes.size(), res.size()));
        for (int i = 0; i < count; ++i) {
            const auto k = static_cast<size_t>(i);
            res[k].reset();
            res[k].set(modes[k].hz, modes[k].q, sampleRate);
            gain[k] = modes[k].gain;
            double modePan = modes[k].pan;
            double modePhase = modes[k].stereoPhase;
            // Direct impact FRFs can carry complex spatial mode shapes. Derive
            // the stereo radiation from sensor coordinates once at adoption;
            // no vectors, allocation, or coordinate search are used per sample.
            if (modes[k].source == 2 && modes[k].shape.size() >= 2) {
                double minX = modes[k].shape.front().xM, maxX = minX;
                for (const auto& point : modes[k].shape) {
                    minX = std::min(minX, double(point.xM));
                    maxX = std::max(maxX, double(point.xM));
                }
                if (maxX - minX > 0.02) {
                    const double splitX = 0.5 * (minX + maxX);
                    std::complex<double> left{0.0, 0.0}, right{0.0, 0.0};
                    double leftPower = 0.0, rightPower = 0.0;
                    for (const auto& point : modes[k].shape) {
                        const std::complex<double> value{point.real, point.imag};
                        const double w = std::max(0.05, double(point.coherence));
                        if (point.xM <= splitX) {
                            left += value * w; leftPower += std::norm(value) * w;
                        } else {
                            right += value * w; rightPower += std::norm(value) * w;
                        }
                    }
                    if (leftPower > 1.0e-12 && rightPower > 1.0e-12) {
                        modePan = rightPower / (leftPower + rightPower);
                        modePhase = std::arg(right * std::conj(left));
                    }
                }
            }
            pan[k] = modePan;
            phaseOnLeft[k] = modePhase > 0.0;
            phase[k].configure(modes[k].hz, -std::abs(modePhase), sampleRate);
        }
    }
    void process(const double* in, double* l, double* r, int n, double amount) {
        for (int m = 0; m < count; ++m) {
            const auto k = static_cast<size_t>(m);
            const double g = gain[k] * amount;
            double gl = 0.0, gr = 0.0;
            if (pan[k] < 0.0) {
                // Backward compatibility for legacy profile modes without
                // measured stereo radiation: retain the old alternating layout.
                gl = (m & 1) ? g * 0.6 : g;
                gr = (m & 1) ? g : g * 0.6;
            } else {
                const double p = std::clamp(pan[k], 0.0, 1.0);
                const double angle = p * kPi * 0.5;
                const double rawL = std::cos(angle) * 1.4142135623730951;
                const double rawR = std::sin(angle) * 1.4142135623730951;
                const double mid = 0.5 * (rawL + rawR);
                const double side = 0.5 * (rawR - rawL);
                gl = (mid - side) * g;
                gr = (mid + side) * g;
            }
            for (int i = 0; i < n; ++i) {
                const double y = res[k].process(in[i]);
                const double leftY = phaseOnLeft[k] ? phase[k].process(y) : y;
                const double rightY = phaseOnLeft[k] ? y : phase[k].process(y);
                l[i] += leftY * gl;
                r[i] += rightY * gr;
            }
        }
    }
    void clear() {
        for (auto& r : res) r.reset();
        for (auto& p : phase) p.reset();
    }
private:
    std::array<Resonator, 64> res{};
    std::array<ModalAllpass, 64> phase{};
    std::array<bool, 64> phaseOnLeft{};
    std::array<double, 64> gain{}, pan{};
    int count = 0;
};

} // namespace sfim
