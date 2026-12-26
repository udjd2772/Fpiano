#include "VoiceManager/Voice.h"
#include <cstring>

namespace sfim {

void Voice::start(const NoteOnContext& ctx, const NoteModel& m) {
    const auto& pr = *ctx.params;
    const auto& prof = *ctx.profile;
    const double sr = ctx.sampleRate;
    voiceSampleRate = sr;
    const float brightness = pr.get(Param::Brightness), decayKnob = pr.get(Param::Decay);
    const float releaseKnob = pr.get(Param::Release), inhKnob = pr.get(Param::Inharmonicity);
    const float detuneKnob = pr.get(Param::Detune);
    // The user width knob acts once, on the output bus.
    const float width = prof.space.width;
    const double decayScale = std::pow(4.0, decayKnob - 0.5);
    const double release = m.releaseT60 * std::pow(8.0, releaseKnob - 0.5);
    const double B = std::clamp(double(m.inharmonicity) * inhKnob, 0.0, 0.05);
    const double tilt = (brightness - 0.5) * 1.2; // dB-per-octave style exponent
    const int strings = std::clamp(m.strings, 1, 3);
    bridgePort_ = -1;
    bridgeSourceImpedance_ = 0.0;
    bridgeVelocityScale_ = 0.0;
    if (m.bridgePort >= 0 && m.bridgePort < prof.coupledBridge.portCount
        && size_t(m.bridgePort) < prof.coupledBridge.ports.size()) {
        const auto& physical = m.stringPhysics;
        const auto& port = prof.coupledBridge.ports[size_t(m.bridgePort)];
        // A lossless string's characteristic mechanical impedance is sqrt(T * mu).
        // Only measured/user-supplied geometry plus calibrated SI output scale can
        // activate the boundary; legacy or designed patches stay on the old path.
        if (physical.source != 0 && physical.tensionN > 0.0f
            && physical.linearDensityKgPerM > 0.0f && port.audioVelocityScaleMPerS > 0.0f) {
            const double z0 = std::sqrt(double(physical.tensionN) * double(physical.linearDensityKgPerM));
            const double aggregate = z0 * double(strings);
            if (std::isfinite(aggregate) && aggregate >= 1.0e-4 && aggregate <= 1.0e9) {
                bridgePort_ = m.bridgePort;
                bridgeSourceImpedance_ = aggregate;
                bridgeVelocityScale_ = double(port.audioVelocityScaleMPerS);
            }
        }
    }
    const int partials = std::min(m.partialCount, std::max(1, std::min(ctx.maxLanes, kMaxLanes) / strings));
    const auto coupledModes = CoupledStringModes::solve(1.0, strings,
                                                         m.detuneCents * detuneKnob,
                                                         m.bridgeCoupling);
    const double pan = m.pan >= 0 ? std::clamp(0.5 + (m.pan - 0.5) * width, 0.0, 1.0)
                                  : std::clamp(0.5 + (m.midi - 64) / 128.0 * width, 0.08, 0.92);
    // Amplitude relative to the dynamic at which the model was taken.
    const double dyn = std::pow(std::max(0.02f, ctx.velocity) / std::max(0.02f, m.velocity), 1.3);

    std::memset(&bank, 0, sizeof bank);
    lanes = 0;
    phaseCorrectionCounter = 0;
    phaseSamplesSinceCorrection = 0;
    for (int h = 1; h <= partials; ++h) {
        const auto& p = m.partials[size_t(h - 1)];
        if (p.amp <= 1.0e-6f) continue;
        const double f = h * m.f0 * std::sqrt((1.0 + B * h * h) / (1.0 + B)) * std::pow(2.0, p.cents / 1200.0);
        if (f >= sr * 0.47) break;
        double amp = p.amp * dyn * std::pow(f / std::max(20.0, double(m.f0)), tilt);
        // A plucked string is driven at a point along its speaking length. The
        // resulting sinc-like modal envelope is different from a hammer strike.
        if (prof.exciter.family == 3 || prof.exciter.family == 4 || prof.exciter.family == 13) {
            const double x = kPi * h * double(prof.exciter.pluckPosition);
            const double x1 = kPi * double(prof.exciter.pluckPosition);
            const double fundamental = std::max(1.0e-5, std::abs(std::sin(x1) / x1));
            const double pluckShape = std::abs(std::sin(x) / std::max(1.0e-6, x)) / fundamental;
            amp *= std::clamp(pluckShape, 0.0, 2.0);
        }
        if (prof.hammered && ctx.hammer != nullptr) {
            const double struck = ctx.soft ? ctx.velocity * 0.85 : ctx.velocity;
            const double a = ctx.hammer->response(m.midi, struck, f) + 0.02;
            const double b = ctx.hammer->response(m.midi, m.velocity, f) + 0.02;
            amp *= std::clamp(a / b, 0.25, 4.0);
        }
        // A three-string unison is transformed into its bridge-coupled normal
        // modes. This retains the low-cost SIMD resonator kernel while replacing
        // three unrelated detuned oscillators with modes of a shared mechanical
        // system. The eigen solve is a small fixed-size note-on operation.
        for (int s = 0; s < strings; ++s) {
            const int i = lanes++;
            baseOmega[i] = kTwoPi * f * coupledModes.frequency[size_t(s)] / sr;
            stepOmega[i] = baseOmega[i];
            phase[i] = std::remainder(double(p.phase), kTwoPi);
            double share = amp * coupledModes.weight[size_t(s)];
            double midMix = std::clamp(double(p.midMix), 0.0, 1.0);
            double slowMix = std::clamp(double(p.slowMix), 0.0, 1.0 - midMix);
            if (ctx.soft) {
                // Soft pedal changes the excitation spectrum for the whole
                // coupled system; it must not mute an arbitrary eigenmode.
                share *= 0.85;
                midMix *= 1.08;
                slowMix = std::min(1.0 - midMix, slowMix * 1.12);
            }
            const double fastMix = std::max(0.0, 1.0 - midMix - slowMix);
            bank.c[i] = float(std::cos(phase[i]));
            bank.s[i] = float(std::sin(phase[i]));
            bank.e1[i] = float(share * fastMix);
            bank.e2[i] = float(share * midMix);
            bank.e3[i] = float(share * slowMix);
            base1[i] = prof.sustaining ? 1.0f : float(decayPerSample(p.t60Fast * decayScale, sr));
            base2[i] = prof.sustaining ? 1.0f : float(decayPerSample(p.t60Mid * decayScale, sr));
            base3[i] = prof.sustaining ? 1.0f : float(decayPerSample(p.t60Slow * decayScale, sr));
            // Damper losses increase with partial index. The mode pan is the
            // eigenvector's mean string position, not an arbitrary voice spread.
            releaseRate[i] = float(decayPerSample(release / (1.0 + double(prof.mechanical.damperPartialLoss) * (h - 1)), sr));
            const double sp = std::clamp(pan + coupledModes.panOffset[size_t(s)] * 0.04 * width, 0.0, 1.0);
            bank.gl[i] = float(std::cos(sp * kPi * 0.5) * 1.414);
            bank.gr[i] = float(std::sin(sp * kPi * 0.5) * 1.414);
        }
    }
    note = m.midi;
    lowestUndamped = std::clamp(prof.lowestUndamped, 0, 127);
    hammered = prof.hammered;
    mechanical = prof.mechanical;
    state = State::Held;
    keyDown = true;
    sostenutoHeld = false;
    restruck = false;
    damping = dampingTarget = 0;
    gain = 1;
    stealStep = 0;
    controllerGain = smoothedControllerGain = 1;
    modulationDepth = std::clamp(prof.exciter.modulationDepth, 0.0f, 0.08f);
    const double modRate = std::clamp(double(prof.exciter.modulationRate), 0.05, 12.0);
    const double modStep = kTwoPi * modRate / sr;
    const double seedPhase = std::fmod(double(m.midi * 17 + channel * 31) * 0.173, kTwoPi);
    modSin = float(std::sin(seedPhase)); modCos = float(std::cos(seedPhase));
    modSinStep = float(std::sin(modStep)); modCosStep = float(std::cos(modStep));
    bendRatio = 0; // force rotation update
    const double attack = std::max(0.3, double(m.attackMs) * std::pow(6.0, pr.get(Param::Attack) - 0.5));
    attackGain = 0;
    attackStep = float(1.0 / (attack * 0.001 * sr));
    lastLevel = 1;
    setBend(1.0);
    updateDecays();
}

void Voice::setBend(double ratio) {
    if (ratio == bendRatio) return;
    bendRatio = ratio;
    // Flush any samples rendered since the last precision anchor before the
    // angular increment changes. This path is event-driven, not per sample.
    if (phaseSamplesSinceCorrection > 0) {
        for (int i = 0; i < lanes; ++i) {
            phase[i] = std::remainder(phase[i] + stepOmega[i] * double(phaseSamplesSinceCorrection), kTwoPi);
            bank.c[i] = float(std::cos(phase[i]));
            bank.s[i] = float(std::sin(phase[i]));
        }
        phaseSamplesSinceCorrection = 0;
        phaseCorrectionCounter = 0;
    }
    for (int i = 0; i < lanes; ++i) {
        // Snap the float phasor to the continuous double-precision trajectory
        // before changing its angular increment, avoiding phase discontinuity.
        phase[i] = std::remainder(phase[i], kTwoPi);
        bank.c[i] = float(std::cos(phase[i]));
        bank.s[i] = float(std::sin(phase[i]));
        const double w = std::min(baseOmega[i] * ratio, kPi * 0.98);
        stepOmega[i] = w;
        bank.rc[i] = float(std::cos(w));
        bank.rs[i] = float(std::sin(w));
    }
}

void Voice::updateDecays() {
    const float effectiveDamping = std::clamp(damping * mechanical.damperPressure, 0.0f, 2.0f);
    for (int i = 0; i < lanes; ++i) {
        const float r = effectiveDamping <= 0 ? 1.0f : std::pow(releaseRate[i], effectiveDamping);
        bank.d1[i] = base1[i] * r;
        bank.d2[i] = base2[i] * r;
        bank.d3[i] = base3[i] * r;
    }
}

void Voice::setDamping(float amount) {
    dampingTarget = std::clamp(std::isfinite(amount) ? amount : 1.0f, 0.0f, 1.0f);
}

void Voice::advanceDamper(int samples) {
    if (samples <= 0 || damping == dampingTarget) return;
    const bool descending = dampingTarget > damping;
    const double timeMs = descending ? mechanical.damperContactMs : mechanical.damperReleaseMs;
    const double tauSamples = std::max(1.0, timeMs * 0.001 * voiceSampleRate);
    const float alpha = float(1.0 - std::exp(-double(samples) / tauSamples));
    damping += (dampingTarget - damping) * alpha;
    if (std::abs(dampingTarget - damping) < 1.0e-5f) damping = dampingTarget;
    updateDecays();
}

void Voice::setControllerGain(float value) {
    controllerGain = std::clamp(value, 0.0f, 1.61f);
}

void Voice::steal() {
    if (state == State::Idle || state == State::Stolen) return;
    state = State::Stolen;
    keyDown = false;
    stealStep = 1.0f / 192.0f; // ~4 ms fade
}

void Voice::render(KernelFn kernel, double* left, double* right, int n,
                   double* bridgeForceNumerator,
                   double* bridgeRemoveLeft,
                   double* bridgeRemoveRight) {
    if (state == State::Idle) return;
    advanceDamper(n);
    alignas(32) float accL[kChunk * kSimd], accR[kChunk * kSimd];
    std::memset(accL, 0, sizeof(float) * size_t(n) * kSimd);
    std::memset(accR, 0, sizeof(float) * size_t(n) * kSimd);
    const int rounded = (lanes + kSimd - 1) / kSimd * kSimd;
    kernel(bank, rounded, accL, accR, n);
    // Track the exact phase in double precision and periodically re-anchor the
    // SIMD phasors. One correction per 1024 samples keeps float recurrence drift
    // bounded without paying for trigonometric functions on every audio block.
    phaseSamplesSinceCorrection += n;
    if (++phaseCorrectionCounter >= 16) {
        for (int i = 0; i < lanes; ++i) {
            phase[i] = std::remainder(phase[i] + stepOmega[i] * double(phaseSamplesSinceCorrection), kTwoPi);
            bank.c[i] = float(std::cos(phase[i]));
            bank.s[i] = float(std::sin(phase[i]));
        }
        phaseCorrectionCounter = 0;
        phaseSamplesSinceCorrection = 0;
    }
    // Keep the cheap recurrence oscillator numerically on the unit circle.
    if (modulationDepth > 0.0f) {
        const float norm = 1.0f / std::sqrt(std::max(1.0e-12f, modSin * modSin + modCos * modCos));
        modSin *= norm; modCos *= norm;
    }
    for (int k = 0; k < n; ++k) {
        float l = 0, r = 0;
        for (int j = 0; j < kSimd; ++j) { l += accL[k * kSimd + j]; r += accR[k * kSimd + j]; }
        attackGain = std::min(1.0f, attackGain + attackStep);
        gain = std::max(0.0f, gain - stealStep);
        smoothedControllerGain += 0.002f * (controllerGain - smoothedControllerGain);
        const float movement = 1.0f + modulationDepth * modSin;
        const float g = attackGain * gain * smoothedControllerGain * movement;
        if (modulationDepth > 0.0f) {
            const float nextSin = modSin * modCosStep + modCos * modSinStep;
            const float nextCos = modCos * modCosStep - modSin * modSinStep;
            modSin = nextSin; modCos = nextCos;
        }
        const double outL = double(l * g);
        const double outR = double(r * g);
        left[k] += outL;
        right[k] += outR;
        if (bridgePort_ >= 0 && bridgeForceNumerator && bridgeRemoveLeft && bridgeRemoveRight) {
            const double freeVelocity = 0.5 * (outL + outR) * bridgeVelocityScale_;
            bridgeForceNumerator[k] += bridgeSourceImpedance_ * freeVelocity;
            bridgeRemoveLeft[k] += outL;
            bridgeRemoveRight[k] += outR;
        }
    }
    // Retire silent lanes from the top (high partials die first).
    float total = 0;
    int lastAudible = 0;
    for (int i = 0; i < lanes; ++i) {
        const float e = bank.e1[i] + bank.e2[i] + bank.e3[i];
        total += e;
        if (e > 2.0e-6f) lastAudible = i + 1;
    }
    lastLevel = total * gain;
    for (int i = lastAudible; i < lanes; ++i) bank.e1[i] = bank.e2[i] = bank.e3[i] = 0;
    lanes = lastAudible;
    if (lanes == 0 || gain <= 0.0f || total < 2.0e-5f) kill();
}

} // namespace sfim
