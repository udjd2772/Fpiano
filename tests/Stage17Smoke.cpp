#include "DSP/MultiPortBridgeBank.h"
#include "MIDI/MidiEvent.h"
#include "Profiles/InstrumentProfile.h"
#include "SynthesisEngine/Engine.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace sfim;

namespace {
bool check(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

InstrumentProfile makeCoupledPlaybackProfile() {
    auto profile = makeDefaultPiano();
    profile.name = "Stage17 calibrated coupled playback fixture";
    profile.coupledBridge.source = 1; // synthetic fixture; not a real measurement
    profile.coupledBridge.portCount = 2;
    profile.coupledBridge.confidence = 0.95f;
    profile.coupledBridge.reciprocityResidual = 0.0f;
    profile.coupledBridge.ports = {
        {"left-bridge", -0.18f, 0.0f, 0.0f, 0.01f},
        {"right-bridge", 0.18f, 0.0f, 0.0f, 0.01f}
    };
    CoupledBridgeMode mode;
    mode.hz = 900.0f;
    mode.q = 25.0f;
    mode.effectiveMassKg = 0.05f;
    const double omega = 2.0 * kPi * mode.hz;
    mode.dampingNsPerM = float(mode.effectiveMassKg * omega / mode.q);
    mode.stiffnessNPerM = float(mode.effectiveMassKg * omega * omega);
    mode.peakMobilityMPerSN = 1.0f / mode.dampingNsPerM;
    mode.confidence = 0.95f;
    mode.participation[0] = 1.0f;
    mode.participation[1] = 0.45f;
    profile.coupledBridge.modes = {mode};

    for (auto& note : profile.notes) {
        if (note.midi != 60) continue;
        note.bridgePort = 0;
        note.stringPhysics.speakingLengthM = 0.58f;
        note.stringPhysics.linearDensityKgPerM = 0.005f;
        note.stringPhysics.wireDiameterM = 0.0008f;
        note.stringPhysics.youngsModulusPa = 2.0e11f;
        note.stringPhysics.tensionN = 500.0f;
        note.stringPhysics.confidence = 0.95f;
        note.stringPhysics.source = 1; // user-supplied calibration in this synthetic fixture
    }
    return profile;
}

struct RenderResult {
    std::vector<double> left, right;
};
RenderResult renderNote(const InstrumentProfile& profile) {
    Engine engine;
    Engine::Options options;
    options.sampleRate = 48000.0;
    options.workerThreads = 0;
    options.allowAvx2 = false;
    engine.setProfile(std::make_unique<InstrumentProfile>(profile));
    engine.prepare(options);
    engine.parameters().set(Param::HammerNoise, 0.0f);
    engine.parameters().set(Param::MechanicalNoise, 0.0f);
    engine.parameters().set(Param::PedalNoise, 0.0f);
    engine.parameters().set(Param::Resonance, 0.0f);
    engine.parameters().set(Param::Sympathetic, 0.0f);
    engine.parameters().set(Param::Reverb, 0.0f);
    RenderResult result;
    result.left.resize(4096);
    result.right.resize(4096);
    const MidiEvent event = MidiEvent::noteOn(60, 104);
    engine.process(result.left.data(), result.right.data(), int(result.left.size()), &event, 1);
    return result;
}
}

int main() {
    bool ok = true;
    std::string error;

    auto profile = makeCoupledPlaybackProfile();
    ok &= check(profile.validate(error), "calibrated string-to-bridge profile rejected");

    // Profile v9 persists the discrete MIDI-note bridge route and SI amplitude calibration.
    InstrumentProfile restored;
    ok &= check(InstrumentProfile::deserialize(profile.serialize(), restored, error),
                "profile v9 bridge routing round trip failed");
    bool foundMappedNote = false;
    for (const auto& note : restored.notes)
        if (note.midi == 60 && note.bridgePort == 0) foundMappedNote = true;
    ok &= check(foundMappedNote && std::abs(restored.coupledBridge.ports[0].audioVelocityScaleMPerS - 0.01f) < 1.0e-8f,
                "profile v9 did not retain note mapping or velocity scale");

    // v8 migration must ignore v9-only fields rather than silently activating playback coupling.
    std::string payload = profile.serialize();
    const auto nl = payload.find('\n');
    payload = payload.substr(nl + 1);
    const auto v9 = payload.find("\"formatVersion\":9");
    ok &= check(v9 != std::string::npos, "cannot make v8 migration fixture");
    if (v9 != std::string::npos)
        payload.replace(v9, std::string("\"formatVersion\":9").size(), "\"formatVersion\":8");
    const std::string legacy = "SFIMPROFILE " + std::to_string(crc32(payload)) + "\n" + payload;
    InstrumentProfile migrated;
    ok &= check(InstrumentProfile::deserialize(legacy, migrated, error), "profile v8 migration failed");
    if (!migrated.notes.empty()) {
        const auto it = std::find_if(migrated.notes.begin(), migrated.notes.end(), [](const NoteModel& n) { return n.midi == 60; });
        if (it != migrated.notes.end())
            ok &= check(it->bridgePort == -1, "v8 migration invented a bridge playback mapping");
    }
    ok &= check(migrated.coupledBridge.ports.size() == 2
                && migrated.coupledBridge.ports[0].audioVelocityScaleMPerS == 0.0f,
                "v8 migration invented a calibrated audio-to-velocity scale");

    // Terminated port solve: loaded velocity equals the bridge output and satisfies
    // Vfree - Vloaded = F/Z at every active source port.
    MultiPortBridgeBank bank;
    bank.configure(profile.coupledBridge, 48000.0);
    ok &= check(bank.configured(), "terminated bridge bank configuration failed");
    constexpr int samples = 2048;
    std::array<std::array<double, samples>, 2> freeVelocity{}, loadedVelocity{}, force{};
    for (int i = 0; i < samples; ++i) {
        freeVelocity[0][size_t(i)] = i < 32 ? 0.001 * std::sin(kTwoPi * i / 32.0) : 0.0;
        freeVelocity[1][size_t(i)] = 0.0;
    }
    const double sourceZ[2] = {4.74341649, 0.0};
    const double* in[2] = {freeVelocity[0].data(), freeVelocity[1].data()};
    double* out[2] = {loadedVelocity[0].data(), loadedVelocity[1].data()};
    double* f[2] = {force[0].data(), force[1].data()};
    ok &= check(bank.processTerminated(in, sourceZ, out, f, samples), "passive terminated bridge solve failed");
    double sourceWork = 0.0, bridgeWork = 0.0, sourceLoss = 0.0, maxContinuityError = 0.0;
    for (int i = 0; i < samples; ++i) {
        for (int p = 0; p < 2; ++p) {
            ok &= check(std::isfinite(loadedVelocity[size_t(p)][size_t(i)])
                        && std::isfinite(force[size_t(p)][size_t(i)]), "terminated bridge emitted non-finite values");
            if (sourceZ[p] > 0.0) {
                const double err = std::abs(freeVelocity[size_t(p)][size_t(i)]
                    - loadedVelocity[size_t(p)][size_t(i)] - force[size_t(p)][size_t(i)] / sourceZ[p]);
                maxContinuityError = std::max(maxContinuityError, err);
            }
            sourceWork += force[size_t(p)][size_t(i)] * freeVelocity[size_t(p)][size_t(i)];
            bridgeWork += force[size_t(p)][size_t(i)] * loadedVelocity[size_t(p)][size_t(i)];
            if (sourceZ[p] > 0.0)
                sourceLoss += force[size_t(p)][size_t(i)] * force[size_t(p)][size_t(i)] / sourceZ[p];
        }
    }
    ok &= check(maxContinuityError < 1.0e-10, "Thevenin boundary velocity/force continuity was violated");
    ok &= check(sourceWork >= -1.0e-12 && sourceLoss >= 0.0 && std::isfinite(bridgeWork),
                "coupled port power accounting became non-passive or non-finite");
    ok &= check(std::abs(sourceWork - bridgeWork - sourceLoss) < 1.0e-9,
                "source work did not split into bridge work plus source-impedance loss");
    ok &= check(bank.hasState(), "bridge state did not retain energy after the source impulse");

    // Invalid negative source impedance is rejected and outputs are cleared.
    const double invalidZ[2] = {-1.0, 0.0};
    loadedVelocity[0].fill(1.0);
    ok &= check(!bank.processTerminated(in, invalidZ, out, f, samples), "negative source impedance was accepted");
    ok &= check(std::all_of(loadedVelocity[0].begin(), loadedVelocity[0].end(), [](double v) { return v == 0.0; }),
                "failed terminated solve did not clear stale output buffers");

    // Audible Engine path: calibrated routed notes must differ from the legacy
    // one-way path, while retaining finite non-zero output and a live voice.
    auto legacyProfile = makeDefaultPiano();
    auto legacyAudio = renderNote(legacyProfile);
    auto coupledAudio = renderNote(profile);
    double legacyEnergy = 0.0, coupledEnergy = 0.0, differenceEnergy = 0.0;
    for (size_t i = 0; i < legacyAudio.left.size(); ++i) {
        legacyEnergy += legacyAudio.left[i] * legacyAudio.left[i] + legacyAudio.right[i] * legacyAudio.right[i];
        coupledEnergy += coupledAudio.left[i] * coupledAudio.left[i] + coupledAudio.right[i] * coupledAudio.right[i];
        const double dl = coupledAudio.left[i] - legacyAudio.left[i];
        const double dr = coupledAudio.right[i] - legacyAudio.right[i];
        differenceEnergy += dl * dl + dr * dr;
        ok &= check(std::isfinite(coupledAudio.left[i]) && std::isfinite(coupledAudio.right[i]),
                    "integrated coupled playback emitted non-finite samples");
    }
    ok &= check(legacyEnergy > 1.0e-8 && coupledEnergy > 1.0e-10,
                "legacy or coupled playback produced no audible energy");
    ok &= check(differenceEnergy > 1.0e-9,
                "Engine playback did not apply the configured bidirectional bridge boundary");

    if (ok) std::cout << "Stage17CoreSmoke: profile routing, passive Thevenin termination and audible Engine integration passed\n";
    return ok ? 0 : 1;
}
