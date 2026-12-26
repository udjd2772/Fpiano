#pragma once
#include "Core/Common.h"
#include <vector>

namespace sfim {

/**
    Felt hammer with hysteresis (Stulov form) striking a string treated as a
    resistive load of wave impedance Z:
        F = K [ x^p - eps * h ],   h' = (x^p - h) / tau
    The resulting force pulse shapes the partial spectrum: harder blows give
    shorter contact and therefore brighter tone.
*/
class HammerPulse {
public:
    static constexpr int kSteps = 512;

    void simulate(int midi, double velocity01) {
        const double x = std::clamp((midi - 21) / 87.0, 0.0, 1.0);
        const double mass = 0.0095 - 0.0055 * x;               // kg
        const double exponent = 2.3 + 0.9 * x;                // felt compression law
        const double contactRef = 0.0038 * std::pow(0.2, x);  // s
        const double impactVelocity = 0.35 + 4.2 * std::pow(std::clamp(velocity01, 0.0, 1.0), 2.0);
        const double omega = kPi / contactRef;
        // Calibrate felt stiffness at a fixed reference impact velocity. If
        // stiffness were re-calibrated at the incoming velocity, the model
        // would become nearly scale-invariant and lose the real hard/soft
        // contact-time and spectral-brightness change.
        constexpr double referenceVelocity = 2.0;
        const double xRef = referenceVelocity / omega;
        const double stiffness = mass * omega * omega * xRef / std::pow(xRef, exponent);
        const double impedance = mass * omega * 0.55;
        const double hysteresis = 0.55;
        const double tau = contactRef * 0.12;
        dt = contactRef * 3.0 / kSteps;

        // State: hammer displacement, hammer velocity, felt hysteresis memory,
        // and string displacement at the contact point. RK4 reduces the
        // integration error of the stiff nonlinear contact compared with the
        // previous semi-implicit Euler step.
        struct State { double x, v, h, y; };
        struct Derivative { double x, v, h, y, force; };
        const auto evaluate = [&](const State& q) {
            const double compression = std::max(0.0, q.x - q.y);
            const double power = compression > 0.0 ? std::pow(compression, exponent) : 0.0;
            const double force = std::max(0.0, stiffness * (power - hysteresis * q.h));
            return Derivative{q.v, -force / mass, (power - q.h) / tau,
                              force / (2.0 * impedance), force};
        };
        const auto advance = [](const State& q, const Derivative& d, double scale) {
            return State{q.x + d.x * scale, q.v + d.v * scale,
                         q.h + d.h * scale, q.y + d.y * scale};
        };

        State state{0.0, impactVelocity, 0.0, 0.0};
        length = kSteps;
        impulse = peakForce = 0.0;
        for (int i = 0; i < kSteps; ++i) {
            const Derivative k1 = evaluate(state);
            const Derivative k2 = evaluate(advance(state, k1, 0.5 * dt));
            const Derivative k3 = evaluate(advance(state, k2, 0.5 * dt));
            const Derivative k4 = evaluate(advance(state, k3, dt));
            const double force = (k1.force + 2.0 * k2.force + 2.0 * k3.force + k4.force) / 6.0;
            forceSamples[static_cast<size_t>(i)] = static_cast<float>(force);
            impulse += force * dt;
            peakForce = std::max(peakForce, force);
            state.x += dt * (k1.x + 2.0 * k2.x + 2.0 * k3.x + k4.x) / 6.0;
            state.v += dt * (k1.v + 2.0 * k2.v + 2.0 * k3.v + k4.v) / 6.0;
            state.h += dt * (k1.h + 2.0 * k2.h + 2.0 * k3.h + k4.h) / 6.0;
            state.y += dt * (k1.y + 2.0 * k2.y + 2.0 * k3.y + k4.y) / 6.0;
            const double compression = std::max(0.0, state.x - state.y);
            if (i > 8 && compression <= 0.0 && state.v < 0.0) {
                length = i + 1;
                break;
            }
        }
        dc = magnitude(0.0);
    }

    /** Force spectrum at hz normalised to its DC value (0..~1). */
    double response(double hz) const { return dc > 0.0 ? magnitude(hz) / dc : 1.0; }
    double contactSeconds() const { return length * dt; }
    double forceImpulse() const { return impulse; }
    double maximumForce() const { return peakForce; }

private:
    double magnitude(double hz) const {
        const double w = kTwoPi * hz * dt;
        const double cr = std::cos(w), sr = std::sin(w);
        double c = 1.0, s = 0.0, re = 0.0, im = 0.0;
        for (int i = 0; i < length; ++i) {
            re += forceSamples[static_cast<size_t>(i)] * c;
            im -= forceSamples[static_cast<size_t>(i)] * s;
            const double nc = c * cr - s * sr;
            s = s * cr + c * sr;
            c = nc;
        }
        return std::sqrt(re * re + im * im);
    }
    std::array<float, kSteps> forceSamples{};
    int length = kSteps;
    double dt = 1.0e-5, dc = 0.0, impulse = 0.0, peakForce = 0.0;
};

/** Pulse spectra precomputed for every key and 32 dynamics, so note-on is a lookup. */
class HammerTable {
public:
    static constexpr int kKeys = 128, kVelocities = 32, kPoints = 64;
    static constexpr double kLoHz = 30.0, kOctaves = 9.1; // up to ~16 kHz

    /** Built once on first use; call from a non-realtime thread first. */
    static const HammerTable& get() {
        static const HammerTable table;
        return table;
    }
    double response(int key, double velocity01, double hz) const {
        const double v = std::clamp(velocity01, 0.0, 1.0) * (kVelocities - 1);
        const double f = std::clamp(std::log2(std::max(hz, kLoHz) / kLoHz) / kOctaves, 0.0, 1.0) * (kPoints - 1);
        const int v0 = std::min(int(v), kVelocities - 2), f0 = std::min(int(f), kPoints - 2);
        const double tv = v - v0, tf = f - f0;
        const auto at = [this, key](int vi, int fi) {
            return double(data[size_t((std::clamp(key, 0, kKeys - 1) * kVelocities + vi) * kPoints + fi)]);
        };
        return (at(v0, f0) * (1 - tf) + at(v0, f0 + 1) * tf) * (1 - tv)
               + (at(v0 + 1, f0) * (1 - tf) + at(v0 + 1, f0 + 1) * tf) * tv;
    }

private:
    HammerTable() : data(size_t(kKeys * kVelocities * kPoints)) {
        HammerPulse pulse;
        for (int k = 0; k < kKeys; ++k)
            for (int v = 0; v < kVelocities; ++v) {
                pulse.simulate(k, v / double(kVelocities - 1));
                for (int f = 0; f < kPoints; ++f)
                    data[size_t((k * kVelocities + v) * kPoints + f)] =
                        float(pulse.response(kLoHz * std::pow(2.0, kOctaves * f / (kPoints - 1))));
            }
    }
    std::vector<float> data;
};

} // namespace sfim
