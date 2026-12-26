#include "TestFramework.h"
#include "TestHelpers.h"
#include "MeasurementEngine/Spectral.h"
#include <atomic>
#include <memory>

using namespace test;
extern std::atomic<long> gAllocations;

static std::unique_ptr<Engine> makeEngine(double sr = 48000, int workers = 0) {
    auto e = std::make_unique<Engine>();
    Engine::Options o;
    o.sampleRate = sr; o.workerThreads = workers;
    e->prepare(o);
    e->setProfile(std::make_unique<InstrumentProfile>(makeDefaultPiano()));
    return e;
}
static bool finite(const Render& r) {
    for (size_t i = 0; i < r.l.size(); ++i)
        if (!std::isfinite(r.l[i]) || !std::isfinite(r.r[i]) || std::abs(r.l[i]) > 1.0 || std::abs(r.r[i]) > 1.0) return false;
    return true;
}

static InstrumentProfile makeCoupledRealtimeProfile() {
    auto profile = makeDefaultPiano();
    profile.name = "Realtime coupled bridge allocation fixture";
    profile.coupledBridge.source = 1; // synthetic calibration fixture
    profile.coupledBridge.portCount = 2;
    profile.coupledBridge.confidence = 0.95f;
    profile.coupledBridge.reciprocityResidual = 0.0f;
    profile.coupledBridge.ports = {
        {"left", -0.18f, 0.0f, 0.0f, 0.01f},
        {"right", 0.18f, 0.0f, 0.0f, 0.01f}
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
        note.stringPhysics.source = 1;
    }
    return profile;
}

TEST(Synthesis, NoteSoundsAndReleases) {
    auto e = makeEngine();
    const auto r = render(*e, 4.0, 48000, {MidiEvent::noteOn(60, 100), MidiEvent::noteOff(60, 48000)});
    CHECK(finite(r));
    CHECK(rms(r.l, 0.05, 0.5, 48000) > 0.005);
    CHECK(rms(r.l, 3.0, 4.0, 48000) < 0.1 * rms(r.l, 0.5, 1.0, 48000));
    CHECK(e->activeVoices() == 0);
}

TEST(Synthesis, SustainPedalHoldsNotes) {
    auto a = makeEngine(), b = makeEngine();
    makeDry(*a); makeDry(*b);
    const std::vector<MidiEvent> base{MidiEvent::noteOn(60, 100), MidiEvent::noteOff(60, 24000)};
    auto pedal = base;
    pedal.push_back(MidiEvent::controller(64, 127, 100));
    pedal.push_back(MidiEvent::controller(64, 0, 96000));
    const auto dry = render(*a, 3.0, 48000, base), held = render(*b, 3.0, 48000, pedal);
    CHECK(rms(held.l, 1.2, 1.8, 48000) > 5 * rms(dry.l, 1.2, 1.8, 48000));
    CHECK(rms(held.l, 2.6, 3.0, 48000) < 0.3 * rms(held.l, 1.2, 1.8, 48000));
}

TEST(Synthesis, AllKeysVelocitiesAndSampleRates) {
    for (const double sr : {22050.0, 44100.0, 96000.0, 192000.0}) {
        auto e = makeEngine(sr);
        std::vector<MidiEvent> ev;
        for (int k = 0; k < 128; k += 3) ev.push_back(MidiEvent::noteOn(k, 1 + k, int(k * 0.004 * sr)));
        const auto r = render(*e, 1.0, sr, ev, 113);
        CHECK(finite(r));
        CHECK(rms(r.l, 0.3, 1.0, sr) > 0.001);
    }
}

TEST(Synthesis, ExtremeParametersStayFinite) {
    for (const bool high : {false, true}) {
        auto e = makeEngine();
        for (int i = 0; i < kNumParams; ++i)
            e->parameters().set(Param(i), high ? kParamInfo[size_t(i)].max : kParamInfo[size_t(i)].min);
        std::vector<MidiEvent> ev{MidiEvent::controller(64, 127), MidiEvent::pitchBend(16383, 4000), MidiEvent::controller(1, 127, 5000)};
        for (int k = 21; k < 109; k += 5) ev.push_back(MidiEvent::noteOn(k, 127, 100 + k * 50));
        CHECK(finite(render(*e, 1.0, 48000, ev)));
    }
}

TEST(Synthesis, PolyphonyLimitsAndStealing) {
    for (const int poly : {64, 128, 256, 384}) {
        auto e = makeEngine();
        e->setPolyphony(poly);
        std::vector<MidiEvent> ev{MidiEvent::controller(64, 127)};
        // Repeated sweeps under the pedal leave re-strike tails, which fill the pool.
        for (int i = 0; i < 450; ++i) ev.push_back(MidiEvent::noteOn(21 + (i % 88), 80, i * 10));
        const auto r = render(*e, 0.3, 48000, ev);
        CHECK(finite(r));
        CHECK(e->activeVoices() <= poly + Engine::kFadeSlots);
        CHECK(e->activeVoices() >= std::min(poly, 384) - 4);
    }
}

TEST(Synthesis, RepeatedStrikeKeepsBoundedTails) {
    auto e = makeEngine();
    std::vector<MidiEvent> ev{MidiEvent::controller(64, 127)};
    for (int i = 0; i < 100; ++i) ev.push_back(MidiEvent::noteOn(48, 110, i * 1200));
    const auto r = render(*e, 3.0, 48000, ev);
    CHECK(finite(r));
    CHECK(e->activeVoices() > 1 && e->activeVoices() <= 1 + Engine::kTailsPerKey);
}

TEST(Synthesis, MultithreadedMatchesSingleThreaded) {
    auto a = makeEngine(48000, 0), b = makeEngine(48000, 3);
    a->setPolyphony(128); b->setPolyphony(128);
    std::vector<MidiEvent> ev;
    for (int i = 0; i < 60; ++i) ev.push_back(MidiEvent::noteOn(30 + i, 90, i * 16));
    const auto x = render(*a, 1.0, 48000, ev), y = render(*b, 1.0, 48000, ev);
    double diff = 0;
    for (size_t i = 0; i < x.l.size(); ++i) diff = std::max(diff, std::abs(x.l[i] - y.l[i]));
    CHECK(diff < 1e-6);
}

TEST(Synthesis, ProcessDoesNotAllocate) {
    auto e = makeEngine(48000, 2);
    std::vector<double> l(512), r(512);
    e->process(l.data(), r.data(), 512, nullptr, 0); // adopts the profile
    std::vector<MidiEvent> ev;
    for (int i = 0; i < 40; ++i) ev.push_back(MidiEvent::noteOn(40 + i, 100, i));
    ev.push_back(MidiEvent::controller(64, 127, 50));
    for (int i = 0; i < 40; ++i) ev.push_back(MidiEvent::noteOff(40 + i, 100 + i));
    const long before = gAllocations.load();
    e->process(l.data(), r.data(), 512, ev.data(), int(ev.size()));
    for (int i = 0; i < 50; ++i) e->process(l.data(), r.data(), 512, nullptr, 0);
    CHECK(gAllocations.load() == before);
}

TEST(Synthesis, ProfileSwapWhilePlaying) {
    auto e = makeEngine();
    std::vector<double> l(256), r(256);
    const auto on = MidiEvent::noteOn(60, 100);
    for (int i = 0; i < 20; ++i) {
        e->setProfile(std::make_unique<InstrumentProfile>(i % 2 ? makeDrawbarOrgan() : makeNylonGuitar()));
        e->process(l.data(), r.data(), 256, &on, 1);
        e->collectGarbage();
    }
    e->panic();
    e->process(l.data(), r.data(), 256, nullptr, 0);
    CHECK(e->activeVoices() == 0);
}

TEST(Synthesis, MidiChannelFilterAndMasterVolume) {
    auto e = makeEngine();
    e->setMidiChannel(2);
    auto r = render(*e, 0.2, 48000, {MidiEvent::noteOn(60, 100)});
    CHECK(e->activeVoices() == 0);
    e->setMidiChannel(0);
    e->parameters().set(Param::MasterVolume, -60);
    const auto quiet = render(*e, 1.0, 48000, {MidiEvent::noteOn(60, 100)});
    CHECK(rms(quiet.l, 0.5, 1.0, 48000) < 0.001);
}

TEST(Synthesis, LongRunHasNoDrift) {
    auto e = makeEngine();
    e->setProfile(std::make_unique<InstrumentProfile>(makeDrawbarOrgan()));
    const auto r = render(*e, 8.0, 48000, {MidiEvent::noteOn(60, 100), MidiEvent::noteOn(67, 100)}, 512);
    CHECK(finite(r));
    CHECK_NEAR(rms(r.l, 6, 7, 48000) / rms(r.l, 2, 3, 48000), 1.0, 0.1);
    double dc = 0;
    for (size_t i = r.l.size() - 48000; i < r.l.size(); ++i) dc += r.l[i] / 48000.0;
    CHECK(std::abs(dc) < 0.002);

    // Compare the measured fundamental across several thousand precision
    // re-anchors. This is an efficient long-run drift sentinel for CI.
    auto estimateAt = [&](size_t offset) {
        std::vector<float> segment(16384);
        for (size_t i = 0; i < segment.size(); ++i) segment[i] = float(r.l[offset + i]);
        return refineFrequencyPhase(segment, 0, int(segment.size()), midiToHz(60), 48000.0, 4096);
    };
    const double earlyHz = estimateAt(size_t(1.0 * 48000));
    const double lateHz = estimateAt(size_t(6.0 * 48000));
    CHECK_NEAR(earlyHz, midiToHz(60), 0.03);
    CHECK_NEAR(lateHz, midiToHz(60), 0.03);
    CHECK_NEAR(lateHz, earlyHz, 0.01);
}

TEST(Synthesis, ProgramChangeAndChannelEffectsDoNotAllocate) {
    auto e = makeEngine();
    std::vector<double> l(512), r(512);
    e->process(l.data(), r.data(), 512, nullptr, 0); // adopt initial profile, warm DSP paths
    const MidiEvent events[] = {
        MidiEvent::controller(0, 0, 0, 2),
        MidiEvent::controller(32, 0, 1, 2),
        MidiEvent::programChange(4, 2, 2),
        MidiEvent::controller(10, 24, 3, 2),
        MidiEvent::controller(91, 96, 4, 2),
        MidiEvent::noteOn(60, 100, 5, 2),
        MidiEvent::noteOff(60, 400, 2)
    };
    const long before = gAllocations.load();
    for (int i = 0; i < 64; ++i)
        e->process(l.data(), r.data(), 512, i == 0 ? events : nullptr, i == 0 ? int(std::size(events)) : 0);
    CHECK(gAllocations.load() == before);
}

TEST(Synthesis, CoupledBridgePlaybackDoesNotAllocate) {
    auto e = makeEngine(48000, 2);
    e->setProfile(std::make_unique<InstrumentProfile>(makeCoupledRealtimeProfile()));
    std::vector<double> l(512), r(512);
    e->process(l.data(), r.data(), 512, nullptr, 0); // adopt and configure the coupled bridge off the measured section
    e->parameters().set(Param::HammerNoise, 0.0f);
    e->parameters().set(Param::MechanicalNoise, 0.0f);
    e->parameters().set(Param::PedalNoise, 0.0f);
    const MidiEvent on = MidiEvent::noteOn(60, 100);
    const MidiEvent off = MidiEvent::noteOff(60, 24000);
    const long before = gAllocations.load();
    e->process(l.data(), r.data(), 512, &on, 1);
    for (int i = 0; i < 48; ++i)
        e->process(l.data(), r.data(), 512, nullptr, 0);
    e->process(l.data(), r.data(), 512, &off, 1);
    for (int i = 0; i < 48; ++i)
        e->process(l.data(), r.data(), 512, nullptr, 0);
    CHECK(gAllocations.load() == before);
    CHECK(e->activeVoices() >= 0);
}

