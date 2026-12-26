// End-to-end benchmark for the calibrated Stage 17 playback boundary.
// All calibration values below are synthetic fixtures; this is a load test,
// not a measurement of a physical piano.
#include "SynthesisEngine/Engine.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

using namespace sfim;

namespace {
InstrumentProfile makeProfile() {
    auto profile = makeDefaultPiano();
    profile.name = "Stage17 synthetic full-engine stress fixture";
    profile.sustaining = true;
    profile.coupledBridge.source = 1;
    profile.coupledBridge.portCount = 8;
    profile.coupledBridge.confidence = 0.95f;
    profile.coupledBridge.reciprocityResidual = 0.0f;
    profile.coupledBridge.ports.clear();
    for (int p = 0; p < 8; ++p) {
        const float x = -0.35f + 0.10f * float(p);
        profile.coupledBridge.ports.push_back({"P" + std::to_string(p), x, 0.0f, 0.0f, 0.01f});
    }
    profile.coupledBridge.modes.clear();
    for (int m = 0; m < 24; ++m) {
        CoupledBridgeMode mode;
        mode.hz = 260.0f + 340.0f * float(m);
        mode.q = 18.0f + float(m % 7) * 2.0f;
        mode.effectiveMassKg = 0.035f + 0.0015f * float(m);
        const double omega = 2.0 * kPi * double(mode.hz);
        mode.dampingNsPerM = float(mode.effectiveMassKg * omega / mode.q);
        mode.stiffnessNPerM = float(mode.effectiveMassKg * omega * omega);
        mode.peakMobilityMPerSN = 1.0f / mode.dampingNsPerM;
        mode.confidence = 0.9f;
        float maxAbs = 0.0f;
        for (int p = 0; p < 8; ++p) {
            const float v = std::sin(float((m + 1) * (p + 1)) * 0.137f);
            mode.participation[size_t(p)] = v;
            maxAbs = std::max(maxAbs, std::abs(v));
        }
        for (int p = 0; p < 8; ++p) mode.participation[size_t(p)] /= maxAbs;
        profile.coupledBridge.modes.push_back(mode);
    }
    for (auto& note : profile.notes) {
        note.bridgePort = (note.midi - 21) % 8;
        note.stringPhysics.speakingLengthM = 0.58f;
        note.stringPhysics.linearDensityKgPerM = 0.0045f * std::pow(2.0f, -float(note.midi - 48) / 24.0f);
        note.stringPhysics.wireDiameterM = 0.0009f;
        note.stringPhysics.youngsModulusPa = 2.0e11f;
        note.stringPhysics.tensionN = 500.0f + 3.0f * float(note.midi - 48);
        note.stringPhysics.confidence = 0.9f;
        note.stringPhysics.source = 1;
    }
    return profile;
}
}

int main() {
    constexpr int kBlock = 256;
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlocks = 240;
    Engine engine;
    Engine::Options options;
    options.sampleRate = kSampleRate;
    options.workerThreads = 2;
    options.allowAvx2 = true;
    options.parallelThreshold = 24;
    engine.prepare(options);
    engine.setPolyphony(Engine::kMaxVoices);
    auto profile = makeProfile();
    std::string error;
    if (!profile.validate(error)) {
        std::fprintf(stderr, "fixture profile invalid: %s\n", error.c_str());
        return 2;
    }
    engine.setProfile(std::make_unique<InstrumentProfile>(std::move(profile)));
    engine.parameters().set(Param::HammerNoise, 0.0f);
    engine.parameters().set(Param::MechanicalNoise, 0.0f);
    engine.parameters().set(Param::PedalNoise, 0.0f);
    engine.parameters().set(Param::Sympathetic, 0.0f);
    engine.parameters().set(Param::Reverb, 0.0f);

    std::vector<MidiEvent> events;
    events.reserve(88 * 4);
    for (int repetition = 0; repetition < 4; ++repetition)
        for (int midi = 21; midi <= 108; ++midi) {
            const int channel = 1 + ((midi - 21 + repetition * 3) % 16);
            events.push_back(MidiEvent::noteOn(midi, 96, 0, channel));
        }
    std::vector<double> left(kBlock), right(kBlock);
    engine.process(left.data(), right.data(), kBlock, events.data(), int(events.size()));
    for (int i = 0; i < 40; ++i) engine.process(left.data(), right.data(), kBlock, nullptr, 0);

    std::vector<double> times;
    times.reserve(kBlocks);
    double energy = 0.0;
    for (int block = 0; block < kBlocks; ++block) {
        const auto start = std::chrono::steady_clock::now();
        engine.process(left.data(), right.data(), kBlock, nullptr, 0);
        const auto stop = std::chrono::steady_clock::now();
        times.push_back(std::chrono::duration<double, std::milli>(stop - start).count());
        for (int i = 0; i < kBlock; ++i) {
            if (!std::isfinite(left[size_t(i)]) || !std::isfinite(right[size_t(i)])) {
                std::fprintf(stderr, "non-finite audio output\n");
                return 3;
            }
            energy += left[size_t(i)] * left[size_t(i)] + right[size_t(i)] * right[size_t(i)];
        }
    }
    std::sort(times.begin(), times.end());
    double mean = 0.0;
    for (double t : times) mean += t;
    mean /= double(times.size());
    const double p95 = times[size_t(std::ceil(0.95 * double(times.size())) - 1.0)];
    const double deadlineMs = 1000.0 * double(kBlock) / kSampleRate;
    std::printf("Stage17 coupled Engine benchmark (synthetic calibration)\n");
    std::printf("voices=%d workers=%d AVX2=%s block=%d deadline=%.3fms\n",
                engine.activeVoices(), engine.workers(), engine.usingAvx2() ? "yes" : "no", kBlock, deadlineMs);
    std::printf("mean=%.3fms p95=%.3fms max=%.3fms load_mean=%.1f%%\n",
                mean, p95, times.back(), 100.0 * mean / deadlineMs);
    std::printf("realtime_workspace=%.2fMiB output_energy=%.6g\n",
                double(engine.realtimeWorkspaceBytes()) / (1024.0 * 1024.0), energy);
    return energy > 1.0e-10 && engine.activeVoices() > 0 ? 0 : 4;
}
