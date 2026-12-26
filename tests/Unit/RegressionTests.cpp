// Each test reproduces a defect found in the source review.
#include "TestFramework.h"
#include "TestHelpers.h"
#include "MeasurementEngine/Analyzer.h"
#include "MeasurementEngine/Spectral.h"
#include <fstream>
#include <memory>

using namespace test;

static std::unique_ptr<Engine> engineWith(const InstrumentProfile& p) {
    auto e = std::make_unique<Engine>();
    Engine::Options o; o.workerThreads = 0;
    e->prepare(o);
    e->setProfile(std::make_unique<InstrumentProfile>(p));
    return e;
}

// A float WAV claiming 8/16/24 bits was read 8 bytes per sample (out of bounds).
TEST(Regression, FloatWavWithIntegerBitDepthIsRejected) {
    const auto dir = tempDir("reg_wav");
    for (const int bits : {8, 16, 24}) {
        const std::string path = dir + "/f" + std::to_string(bits) + ".wav";
        {
            std::ofstream f(path, std::ios::binary);
            const auto u = [&f](uint32_t v, int n) { for (int i = 0; i < n; ++i) f.put(char((v >> (8 * i)) & 255)); };
            f << "RIFF"; u(36 + 48, 4); f << "WAVEfmt "; u(16, 4); u(3, 2); u(1, 2); u(48000, 4);
            u(uint32_t(48000 * bits / 8), 4); u(uint32_t(bits / 8), 2); u(uint32_t(bits), 2); f << "data"; u(48, 4);
            f << std::string(48, '\0');
        }
        AudioData a; std::string err;
        CHECK(!loadWavOrAiff(path, a, err));
    }
}

// Measured phases were cosine phases but the oscillator is a sine.
TEST(Regression, MeasuredPartialPhasesMatchTheOscillator) {
    SampleRef ref; ref.midi = 60; ref.loVel = ref.hiVel = 100;
    auto e = engineWith(knownInstrument(0.0));
    makeDry(*e);
    const auto audio = toAudio(render(*e, 3.0, 48000, {MidiEvent::noteOn(60, 100, 480)}), 48000);
    SampleAnalysis a; std::string err;
    CHECK(analyzeNote(audio, ref, {}, a, err));
    // All true phases are 0; a pure time offset cancels in phase_h - h*phase_1.
    for (int h = 2; h <= 4; ++h)
        CHECK_NEAR(std::remainder(a.model.partials[size_t(h - 1)].phase - h * a.model.partials[0].phase, kTwoPi), 0.0, 0.35);
}

TEST(Regression, HugeNumbersInProfileAreRejectedSafely) {
    const std::string payload = R"({"formatVersion":1e300,"notes":[{"key":60,"tone":[1e300]}]})";
    InstrumentProfile p; std::string err;
    CHECK(!InstrumentProfile::deserialize("SFIMPROFILE " + std::to_string(crc32(payload)) + "\n" + payload, p, err));
}

TEST(Regression, OversizedPartialSettingIsClamped) {
    SampleRef ref; ref.midi = 36; ref.loVel = ref.hiVel = 100;
    auto e = engineWith(makeDefaultPiano());
    const auto audio = toAudio(render(*e, 1.0, 48000, {MidiEvent::noteOn(36, 100)}), 48000);
    AnalysisSettings s; s.maxPartials = 200;
    SampleAnalysis a; std::string err;
    CHECK(analyzeNote(audio, ref, s, a, err));
    CHECK(a.model.partialCount <= kMaxPartials);
}

// "All notes off" must respect the sustain pedal (it released the pedal too).
TEST(Regression, AllNotesOffKeepsSustainPedal) {
    auto e = engineWith(makeDefaultPiano());
    const auto r = render(*e, 2.0, 48000, {MidiEvent::controller(64, 127), MidiEvent::noteOn(60, 100, 10),
                                           MidiEvent::controller(123, 0, 4800)});
    CHECK(rms(r.l, 1.0, 2.0, 48000) > 0.003);
}

// A repeated CC66 while held down captured notes played after the pedal press.
TEST(Regression, SostenutoCapturesOnlyOnPress) {
    auto e = engineWith(makeDefaultPiano());
    makeDry(*e);
    render(*e, 2.0, 48000, {MidiEvent::controller(66, 127), MidiEvent::noteOn(60, 100, 100),
                            MidiEvent::controller(66, 127, 200), MidiEvent::noteOff(60, 4800)});
    CHECK(e->activeVoices() == 0);
}

// Changing the input channel while keys were held left them sounding forever.
TEST(Regression, ChannelChangeReleasesHeldNotes) {
    auto e = engineWith(makeDrawbarOrgan());
    render(*e, 0.2, 48000, {MidiEvent::noteOn(60, 100)});
    e->setMidiChannel(5);
    render(*e, 2.0, 48000, {});
    CHECK(e->activeVoices() == 0);
}


// In Omni mode, a note-off from one MIDI channel must not release another channel's same key.
TEST(Regression, NoteOffIsScopedToItsMidiChannel) {
    auto reference = engineWith(makeDrawbarOrgan());
    auto multi = engineWith(makeDrawbarOrgan());
    makeDry(*reference); makeDry(*multi);
    const auto expected = render(*reference, 2.0, 48000,
                                 {MidiEvent::noteOn(60, 100, 0, 1)});
    const auto actual = render(*multi, 2.0, 48000,
                               {MidiEvent::noteOn(60, 100, 0, 1),
                                MidiEvent::noteOn(60, 100, 1, 2),
                                MidiEvent::noteOff(60, 4800, 2)});
    double diff = 0.0;
    const size_t begin = size_t(1.0 * 48000);
    for (size_t i = begin; i < expected.l.size(); ++i)
        diff = std::max(diff, std::abs(expected.l[i] - actual.l[i]));
    CHECK(diff < 1.0e-4);
}

// Sustain and sostenuto must not retain another channel's notes in Omni mode.
TEST(Regression, OmniPedalsAreChannelScoped) {
    auto e = engineWith(makeDrawbarOrgan());
    makeDry(*e);
    render(*e, 2.0, 48000,
           {MidiEvent::noteOn(60, 100, 0, 1), MidiEvent::noteOn(60, 100, 1, 2),
            MidiEvent::controller(64, 127, 10, 1),
            MidiEvent::noteOff(60, 4800, 1), MidiEvent::noteOff(60, 4801, 2),
            MidiEvent::controller(121, 0, 4802, 2)});
    CHECK(e->activeVoices() == 1); // only channel 1's sustain pedal retains its note
    render(*e, 2.0, 48000, {MidiEvent::controller(64, 0, 0, 1)});
    CHECK(e->activeVoices() == 0);
}

TEST(Regression, OmniSostenutoIsChannelScoped) {
    auto e = engineWith(makeDrawbarOrgan());
    makeDry(*e);
    render(*e, 2.0, 48000,
           {MidiEvent::noteOn(60, 100, 0, 1), MidiEvent::controller(66, 127, 10, 2),
            MidiEvent::noteOff(60, 4800, 1)});
    CHECK(e->activeVoices() == 0); // channel 2's sostenuto cannot capture channel 1's voice
}

TEST(Regression, OmniPitchBendIsChannelScoped) {
    auto reference = engineWith(makeDrawbarOrgan());
    auto multi = engineWith(makeDrawbarOrgan());
    makeDry(*reference); makeDry(*multi);
    const auto expected = render(*reference, 0.5, 48000, {MidiEvent::noteOn(69, 100, 0, 1)});
    const auto actual = render(*multi, 0.5, 48000,
                               {MidiEvent::controller(101, 0, 0, 2), MidiEvent::controller(100, 0, 0, 2),
                                MidiEvent::controller(6, 12, 0, 2), MidiEvent::pitchBend(16383, 0, 2),
                                MidiEvent::noteOn(69, 100, 0, 1)});
    double diff = 0;
    for (size_t i = 0; i < expected.l.size(); ++i)
        diff = std::max(diff, std::abs(expected.l[i] - actual.l[i]));
    CHECK(diff < 1e-8);
}

TEST(Regression, OmniVolumeAndExpressionAreChannelScoped) {
    auto reference = engineWith(makeDrawbarOrgan());
    auto multi = engineWith(makeDrawbarOrgan());
    makeDry(*reference); makeDry(*multi);
    const auto expected = render(*reference, 0.4, 48000, {MidiEvent::noteOn(60, 100, 0, 1)});
    const auto actual = render(*multi, 0.4, 48000,
                               {MidiEvent::controller(7, 0, 0, 2), MidiEvent::controller(11, 0, 0, 2),
                                MidiEvent::noteOn(60, 100, 0, 1)});
    double diff = 0;
    for (size_t i = 0; i < expected.l.size(); ++i)
        diff = std::max(diff, std::abs(expected.l[i] - actual.l[i]));
    CHECK(diff < 1e-8);
}

TEST(Regression, OmniModWheelIsChannelScoped) {
    auto reference = engineWith(makeDrawbarOrgan());
    auto multi = engineWith(makeDrawbarOrgan());
    makeDry(*reference); makeDry(*multi);
    const auto expected = render(*reference, 0.4, 48000, {MidiEvent::noteOn(60, 100, 0, 1)});
    const auto actual = render(*multi, 0.4, 48000,
                               {MidiEvent::controller(1, 127, 0, 2), MidiEvent::noteOn(60, 100, 0, 1)});
    double diff = 0;
    for (size_t i = 0; i < expected.l.size(); ++i)
        diff = std::max(diff, std::abs(expected.l[i] - actual.l[i]));
    CHECK(diff < 1e-8);
}

TEST(Regression, OmniAllSoundOffIsChannelScoped) {
    auto e = engineWith(makeDrawbarOrgan());
    makeDry(*e);
    render(*e, 0.5, 48000,
           {MidiEvent::noteOn(60, 100, 0, 1), MidiEvent::noteOn(60, 100, 1, 2),
            MidiEvent::controller(120, 0, 100, 2)});
    CHECK(e->activeVoices() == 1); // CC120 on channel 2 must not kill channel 1
}

TEST(Regression, OmniSoftPedalIsChannelScoped) {
    auto reference = engineWith(makeDefaultPiano());
    auto multi = engineWith(makeDefaultPiano());
    makeDry(*reference); makeDry(*multi);
    const auto expected = render(*reference, 0.4, 48000, {MidiEvent::noteOn(60, 100, 0, 1)});
    const auto actual = render(*multi, 0.4, 48000,
                               {MidiEvent::controller(67, 127, 0, 2), MidiEvent::noteOn(60, 100, 0, 1)});
    double diff = 0;
    for (size_t i = 0; i < expected.l.size(); ++i)
        diff = std::max(diff, std::abs(expected.l[i] - actual.l[i]));
    CHECK(diff < 1e-8);
}

TEST(Regression, ModWheelDoesNotVibratoStruckStrings) {
    auto a = engineWith(makeDefaultPiano()), b = engineWith(makeDefaultPiano());
    const auto x = render(*a, 0.5, 48000, {MidiEvent::noteOn(60, 100)});
    const auto y = render(*b, 0.5, 48000, {MidiEvent::controller(1, 127), MidiEvent::noteOn(60, 100)});
    double diff = 0;
    for (size_t i = 0; i < x.l.size(); ++i) diff = std::max(diff, std::abs(x.l[i] - y.l[i]));
    CHECK(diff < 1e-9);
}

// Onset noise ignored velocity when an instrument had one measured layer.
TEST(Regression, OnsetNoiseFollowsVelocity) {
    auto p = knownInstrument();
    for (auto& n : p.notes) { n.noiseAmp.fill(0.05f); for (auto& q : n.partials) q.amp = 0.000002f; }
    const auto level = [&p](int velocity) {
        auto e = engineWith(p);
        makeDry(*e);
        e->parameters().set(Param::HammerNoise, 1);
        return rms(render(*e, 0.1, 48000, {MidiEvent::noteOn(60, velocity)}).l, 0.0, 0.05, 48000);
    };
    CHECK(level(127) > 3.0 * level(30));
}


TEST(Regression, DamperContactTimeSmoothsReleaseWithoutAbruptGainJump) {
    auto fastProfile = makeDefaultPiano();
    auto slowProfile = fastProfile;
    fastProfile.mechanical.damperContactMs = 2.0f;
    slowProfile.mechanical.damperContactMs = 120.0f;
    auto fast = engineWith(fastProfile), slow = engineWith(slowProfile);
    makeDry(*fast); makeDry(*slow);
    const auto a = render(*fast, 0.16, 48000,
                          {MidiEvent::noteOn(60, 110, 0), MidiEvent::noteOff(60, 4800)});
    const auto b = render(*slow, 0.16, 48000,
                          {MidiEvent::noteOn(60, 110, 0), MidiEvent::noteOff(60, 4800)});
    const double fastTail = rms(a.l, 0.12, 0.15, 48000);
    const double slowTail = rms(b.l, 0.12, 0.15, 48000);
    CHECK(slowTail > fastTail * 1.08);
    CHECK(std::isfinite(slowTail) && std::isfinite(fastTail));
}

TEST(Regression, LoweringPolyphonyStealsExcessVoices) {
    auto e = engineWith(makeDrawbarOrgan());
    e->setPolyphony(128);
    std::vector<MidiEvent> ev;
    for (int i = 0; i < 80; ++i) ev.push_back(MidiEvent::noteOn(24 + i, 90, i));
    render(*e, 0.1, 48000, ev);
    e->setPolyphony(64);
    render(*e, 0.1, 48000, {});
    CHECK(e->activeVoices() <= 64);
}

// Without pitch_keycenter the key named by the file must win over lokey.
TEST(Regression, SfzFileNameNoteBeatsLokey) {
    const auto dir = tempDir("reg_sfz");
    { std::ofstream f(dir + "/a.sfz"); f << "<region> sample=Grand_D4.wav lokey=60 hikey=63\n"; }
    std::vector<SampleRef> v; std::vector<std::string> w; std::string err;
    CHECK(parseSfz(dir + "/a.sfz", v, w, err));
    CHECK(v.size() == 1 && v[0].midi == 62);
}

TEST(Regression, PitchBendRangeFollowsRpnZero) {
    const auto targetToUnbentFundamentalRatio = [](int semitones) {
        auto e = engineWith(makeDrawbarOrgan());
        makeDry(*e);
        std::vector<MidiEvent> ev{MidiEvent::controller(101, 0), MidiEvent::controller(100, 0),
                                  MidiEvent::controller(6, semitones), MidiEvent::pitchBend(16383), MidiEvent::noteOn(69, 100)};
        const auto r = render(*e, 0.5, 48000, ev);
        std::vector<float> x(r.l.begin(), r.l.end());
        const double targetHz = 440.0 * std::pow(2.0, semitones / 12.0);
        const double target = std::abs(probe(x, 4800, 16000, targetHz, 48000));
        const double unbent = std::abs(probe(x, 4800, 16000, 440.0, 48000));
        return target / std::max(1.0e-12, unbent);
    };
    CHECK(targetToUnbentFundamentalRatio(2) > 3.0);
    CHECK(targetToUnbentFundamentalRatio(12) > 3.0);
}

// Slow unison beats were read as fast decay (up to 25 dB late-time error).
TEST(Regression, SlowUnisonBeatsAreNotMeasuredAsDecay) {
    for (const bool detuned : {true, false}) {
        InstrumentProfile truth = makeDefaultPiano();
        if (!detuned) for (auto& n : truth.notes) n.detuneCents = 0;
        for (const int key : {33, 60, 72}) {
            auto e = engineWith(truth);
            e->parameters().set(Param::Reverb, 0);
            const auto audio = toAudio(render(*e, 8, 48000, {MidiEvent::noteOn(key, 100, 480)}), 48000);
            SampleRef ref; ref.midi = key; ref.loVel = ref.hiVel = 100;
            SampleAnalysis s; std::string error;
            const bool ok = analyzeNote(audio, ref, {}, s, error);
            CHECK(ok);
            if (!ok) continue;
            NoteModel t; truth.build(key, 100 / 127.f, 0, t);
            if (detuned && s.report.unisonDetuneConfidence >= 0.20f) {
                // Only report a detune when it explains a meaningful fraction
                // of the envelope residual. Weak evidence stays explicitly
                // unresolved rather than being turned into a false precision.
                CHECK_NEAR(s.model.detuneCents, t.detuneCents, 0.1);
            } else if (detuned) {
                CHECK_NEAR(s.model.detuneCents, 0.0, 1e-6);
            } else {
                CHECK_NEAR(s.model.detuneCents, 0.0, 1e-6);
            }
            CHECK(s.report.unisonDetuneConfidence >= 0.0f && s.report.unisonDetuneConfidence <= 1.0f);
            CHECK(s.report.bridgeCouplingPrior == s.model.bridgeCoupling);
        }
    }
}

// Program Change is channel-scoped and Bank Select is respected before it.
TEST(Regression, ProgramChangeRoutesOnlyItsMidiChannel) {
    auto e = engineWith(makeDefaultPiano());
    render(*e, 0.05, 48000,
           {MidiEvent::programChange(4, 0, 2),
            MidiEvent::programChange(16, 1, 1)});
    CHECK(e->programForChannel(1) == 16);
    CHECK(e->profileForChannel(1) == 16);
    CHECK(e->programForChannel(2) == 4);
    CHECK(e->profileForChannel(2) == 4);
    CHECK(e->profileForChannel(3) == 128); // loaded custom profile remains on untouched channels
}

TEST(Regression, BankSelectNonzeroSafelyFallsBackToPianoProgramBank) {
    auto e = engineWith(makeDefaultPiano());
    render(*e, 0.05, 48000,
           {MidiEvent::controller(0, 2, 0, 3), MidiEvent::controller(32, 1, 1, 3),
            MidiEvent::programChange(24, 2, 3)});
    CHECK(e->programForChannel(3) == 0); // unsupported nonzero bank is reported as the effective fallback
    CHECK(e->profileForChannel(3) == 0);
}

// The sounding voice keeps its note model/mechanical snapshot through Program Change.
TEST(Regression, ProgramChangeDoesNotKillAlreadySoundingVoice) {
    auto e = engineWith(makeDefaultPiano());
    makeDry(*e);
    render(*e, 0.1, 48000, {MidiEvent::noteOn(60, 110, 0, 1)});
    CHECK(e->activeVoices() > 0);
    render(*e, 0.1, 48000, {MidiEvent::programChange(16, 0, 1)});
    CHECK(e->profileForChannel(1) == 16);
    CHECK(e->activeVoices() > 0);
    render(*e, 1.5, 48000, {MidiEvent::noteOff(60, 0, 1)});
    CHECK(e->activeVoices() == 0);
}

TEST(Regression, All128GmInspiredProfilesAreValidAndNamed) {
    std::vector<std::string> names;
    names.reserve(128);
    for (int program = 0; program < 128; ++program) {
        auto profile = makeGmInstrument(program);
        std::string error;
        CHECK(profile.validate(error));
        CHECK(!profile.notes.empty());
        CHECK(profile.name == gmProgramName(program));
        names.push_back(profile.name);
    }
    std::sort(names.begin(), names.end());
    CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
}

TEST(Regression, GuiProgramRequestIsAppliedAtBlockBoundary) {
    Engine e;
    Engine::Options options; options.workerThreads = 0;
    e.prepare(options);
    e.setProgramForChannel(9, 127);
    double left[64]{}, right[64]{};
    e.process(left, right, 64, nullptr, 0);
    CHECK(e.programForChannel(9) == 127);
    CHECK(e.profileForChannel(9) == 127);
}

TEST(Regression, ChannelUserProfileCanBeAssignedWithoutChangingOtherChannels) {
    Engine e;
    Engine::Options options; options.workerThreads = 0;
    e.prepare(options);
    // The last control-side request before a block must win deterministically.
    e.setProgramForChannel(2, 73);
    auto custom = std::make_unique<InstrumentProfile>(makeDrawbarOrgan());
    custom->name = "Channel 2 Custom Organ";
    CHECK(e.setChannelProfile(2, std::move(custom)));
    double left[64]{}, right[64]{};
    e.process(left, right, 64, nullptr, 0);
    CHECK(e.profileForChannel(2) == 128);
    CHECK(e.programForChannel(2) == -1);
    CHECK(e.profileForChannel(1) == 0);
    e.setProgramForChannel(2, 80);
    e.process(left, right, 64, nullptr, 0);
    CHECK(e.programForChannel(2) == 80);
    CHECK(e.profileForChannel(2) == 80);
    e.collectGarbage();
}

TEST(Regression, ChannelMixerControlsAreIndependentAndClamped) {
    auto reference = engineWith(makeDrawbarOrgan());
    auto quiet = engineWith(makeDrawbarOrgan());
    makeDry(*reference); makeDry(*quiet);
    quiet->setChannelMix(1, 0.0f, 0.5f, 1.0f);
    const auto expected = render(*reference, 0.4, 48000, {MidiEvent::noteOn(60, 110, 0, 1)});
    render(*quiet, 0.1, 48000, {MidiEvent::noteOn(60, 110, 0, 1)}); // allow the gain smoother to settle
    const auto muted = render(*quiet, 0.3, 48000, {});
    CHECK(rms(expected.l, 0.02, 0.35, 48000) > 0.001);
    CHECK(rms(muted.l, 0.02, 0.28, 48000) < 1e-6); // channel gain is smoothed to avoid clicks
    quiet->setChannelMix(1, 9.0f, -4.0f, 4.0f);
    const auto mix = quiet->channelMix(1);
    CHECK_NEAR(mix.volume, 1.5, 1e-6);
    CHECK_NEAR(mix.pan, 0.0, 1e-6);
    CHECK_NEAR(mix.reverb, 1.0, 1e-6);
    CHECK_NEAR(quiet->channelMix(2).volume, 1.0, 1e-6);
}

TEST(Regression, ChannelPanControllerIsIndependent) {
    auto leftEngine = engineWith(makeDrawbarOrgan());
    auto rightEngine = engineWith(makeDrawbarOrgan());
    makeDry(*leftEngine); makeDry(*rightEngine);
    const auto left = render(*leftEngine, 0.5, 48000,
                             {MidiEvent::controller(10, 0), MidiEvent::noteOn(60, 110)});
    const auto right = render(*rightEngine, 0.5, 48000,
                              {MidiEvent::controller(10, 127), MidiEvent::noteOn(60, 110)});
    CHECK(rms(left.l, 0.05, 0.45, 48000) > rms(left.r, 0.05, 0.45, 48000) * 20.0);
    CHECK(rms(right.r, 0.05, 0.45, 48000) > rms(right.l, 0.05, 0.45, 48000) * 20.0);
}

TEST(Regression, ChannelReverbSendControllerChangesOnlyItsEffectBus) {
    auto drySend = engineWith(makeDrawbarOrgan());
    auto wetSend = engineWith(makeDrawbarOrgan());
    for (auto* e : {drySend.get(), wetSend.get()}) {
        e->parameters().set(Param::Reverb, 1.0f);
        e->parameters().set(Param::Resonance, 0.0f);
        e->parameters().set(Param::Sympathetic, 0.0f);
        e->parameters().set(Param::HammerNoise, 0.0f);
        e->parameters().set(Param::MechanicalNoise, 0.0f);
        e->parameters().set(Param::PedalNoise, 0.0f);
    }
    const auto dry = render(*drySend, 1.2, 48000,
                            {MidiEvent::controller(91, 0), MidiEvent::noteOn(60, 110),
                             MidiEvent::noteOff(60, 18000)});
    const auto wet = render(*wetSend, 1.2, 48000,
                            {MidiEvent::controller(91, 127), MidiEvent::noteOn(60, 110),
                             MidiEvent::noteOff(60, 18000)});
    double difference = 0;
    for (size_t i = 0; i < wet.l.size(); ++i)
        difference = std::max(difference, std::abs(wet.l[i] - dry.l[i]) + std::abs(wet.r[i] - dry.r[i]));
    CHECK(difference > 1.0e-4);
}


TEST(Regression, AcousticCalibrationAndDamperModelRoundTripInProfileFormatV6) {
    auto source = makeGmInstrument(40); // Violin / bowed family
    source.exciter.pluckPosition = 0.29f;
    source.exciter.transientAmp = 0.031f;
    source.exciter.modulationDepth = 0.027f;
    source.exciter.modulationRate = 6.1f;
    source.notes.front().partials[0].t60Fast = 0.075f;
    source.notes.front().partials[0].t60Mid = 0.72f;
    source.notes.front().partials[0].t60Slow = 6.2f;
    source.notes.front().partials[0].midMix = 0.21f;
    source.notes.front().partials[0].slowMix = 0.34f;
    source.notes.front().bridgeCoupling = 0.00115f;
    source.notes.front().stringPhysics = {0.65f, 0.0004f, 0.00053f, 2.0e11f, 46.2f, 0.02f, 0.91f, 2};
    source.mechanical.damperContactMs = 14.0f;
    source.mechanical.damperReleaseMs = 11.0f;
    source.mechanical.damperPressure = 1.15f;
    source.mechanical.damperPartialLoss = 0.065f;
    const auto encoded = source.serialize();
    InstrumentProfile loaded; std::string error;
    CHECK(InstrumentProfile::deserialize(encoded, loaded, error));
    CHECK(loaded.formatVersion == kProfileFormatVersion);
    CHECK_NEAR(loaded.mechanical.damperContactMs, 14.0, 1e-5);
    CHECK_NEAR(loaded.mechanical.damperReleaseMs, 11.0, 1e-5);
    CHECK_NEAR(loaded.mechanical.damperPressure, 1.15, 1e-5);
    CHECK_NEAR(loaded.mechanical.damperPartialLoss, 0.065, 1e-6);
    CHECK_NEAR(loaded.notes.front().stringPhysics.speakingLengthM, 0.65, 1e-6);
    CHECK_NEAR(loaded.notes.front().stringPhysics.tensionN, 46.2, 1e-4);
    CHECK(loaded.notes.front().stringPhysics.source == 2);
    CHECK(loaded.exciter.family == 5);
    CHECK_NEAR(loaded.notes.front().bridgeCoupling, 0.00115, 1e-6);
    CHECK_NEAR(loaded.exciter.pluckPosition, 0.29, 1e-5);
    CHECK_NEAR(loaded.exciter.transientAmp, 0.031, 1e-5);
    CHECK_NEAR(loaded.exciter.modulationDepth, 0.027, 1e-5);
    CHECK_NEAR(loaded.exciter.modulationRate, 6.1, 1e-5);
    CHECK_NEAR(loaded.notes.front().partials[0].t60Mid, 0.72, 1e-5);
    CHECK_NEAR(loaded.notes.front().partials[0].midMix, 0.21, 1e-5);
}

TEST(Regression, LegacyProfileFormatV2MigratesTwoStageEnvelope) {
    const std::string payload = R"({"name":"Legacy V2","category":"Keyboard","formatVersion":2,
      "hammered":false,"sustaining":true,"lowestUndamped":128,"quality":0.9,
      "mechanical":[0.006,900,0.06,0.01,220,0.35,0,110,0.07],
      "space":[1.8,0.45,0.12,1.0],"exciter":[2,0.18,0.0,2400,1.5,0.035,0.0,5.2],"body":[],
      "notes":[{"key":60,"vel":0.8,"rr":0,"tone":[261.6256,0.00002,1,0,3,0.2,0.08,0.9],
        "noise":[0,0,0,0,0,0,0,0],"partials":[[0.5,0,0.12,4.0,0.3,0.0]]}]})";
    const std::string legacy = "SFIMPROFILE " + std::to_string(crc32(payload)) + "\n" + payload;
    InstrumentProfile loaded; std::string error;
    CHECK(InstrumentProfile::deserialize(legacy, loaded, error));
    CHECK(loaded.formatVersion == kProfileFormatVersion);
    CHECK(loaded.exciter.family == 2);
    CHECK_NEAR(loaded.notes[0].bridgeCoupling, 0.0, 1e-6);
    CHECK_NEAR(loaded.notes[0].partials[0].midMix, 0.0, 1e-6);
    CHECK_NEAR(loaded.notes[0].partials[0].slowMix, 0.3, 1e-6);
    CHECK_NEAR(loaded.notes[0].partials[0].t60Mid, std::sqrt(0.12 * 4.0), 1e-5);
}

TEST(Regression, LegacyProfileFormatV1MigratesWithoutExciterBlock) {
    const std::string payload = R"({"name":"Legacy V1","category":"Keyboard","formatVersion":1,
      "hammered":false,"sustaining":true,"lowestUndamped":128,"quality":0.9,
      "mechanical":[0.006,900,0.06,0.01,220,0.35,0,110,0.07],
      "space":[1.8,0.45,0.12,1.0],"body":[],
      "notes":[{"key":60,"vel":0.8,"rr":0,"tone":[261.6256,0.00002,1,0,3,0.2,0.08,0.9],
        "noise":[0,0,0,0,0,0,0,0],"partials":[[0.5,0,0.12,4.0,0.3,0.0]]}]})";
    const std::string legacy = "SFIMPROFILE " + std::to_string(crc32(payload)) + "\n" + payload;
    InstrumentProfile loaded; std::string error;
    CHECK(InstrumentProfile::deserialize(legacy, loaded, error));
    CHECK(loaded.formatVersion == kProfileFormatVersion); // migrated to the current in-memory format
    CHECK(loaded.exciter.family == 2); // legacy sustained organ inference
    CHECK_NEAR(loaded.notes[0].bridgeCoupling, 0.0, 1e-6);
    CHECK_NEAR(loaded.notes[0].partials[0].midMix, 0.0, 1e-6);
    CHECK_NEAR(loaded.notes[0].partials[0].slowMix, 0.3, 1e-6);
    CHECK_NEAR(loaded.notes[0].partials[0].t60Mid, std::sqrt(0.12 * 4.0), 1e-5);
}


TEST(Regression, LegacyProfileFormatV3MigratesWithBridgeCouplingPrior) {
    const std::string payload = R"({"name":"Legacy V3","category":"Piano","formatVersion":3,
      "hammered":true,"sustaining":false,"lowestUndamped":90,"quality":0.8,
      "mechanical":[0.006,900,0.06,0.01,220,0.35,0.02,110,0.07],
      "space":[1.8,0.45,0.12,1.0],"exciter":[0,0.18,0.0,2400,1.5,0.035,0.0,5.2],"body":[],
      "notes":[{"key":60,"vel":0.8,"rr":0,"tone":[261.6256,0.0004,3,0.8,3,0.2,0.08,0.9,-1],
        "noise":[0,0,0,0,0,0,0,0],"partials":[[0.5,0,0.12,0.8,4.0,0.18,0.32,0.0]]}]})";
    const std::string legacy = "SFIMPROFILE " + std::to_string(crc32(payload)) + "\n" + payload;
    InstrumentProfile loaded; std::string error;
    CHECK(InstrumentProfile::deserialize(legacy, loaded, error));
    CHECK(loaded.formatVersion == kProfileFormatVersion);
    CHECK_NEAR(loaded.notes[0].bridgeCoupling, 0.00065, 1e-7);
    CHECK_NEAR(loaded.notes[0].partials[0].t60Mid, 0.8, 1e-6);
}


TEST(Regression, LegacyProfileFormatV4MigratesPhysicalAndDamperDefaults) {
    const std::string payload = R"({"name":"Legacy V4","category":"Piano","formatVersion":4,
      "hammered":true,"sustaining":false,"lowestUndamped":90,"quality":0.8,
      "mechanical":[0.006,900,0.06,0.01,220,0.35,0.02,110,0.07],
      "space":[1.8,0.45,0.12,1.0],"exciter":[0,0.18,0.0,2400,1.5,0.035,0.0,5.2],"body":[],
      "notes":[{"key":60,"vel":0.8,"rr":0,"tone":[261.6256,0.0004,3,0.8,3,0.2,0.08,0.9,-1,0.00065],
        "noise":[0,0,0,0,0,0,0,0],"partials":[[0.5,0,0.12,0.8,4.0,0.18,0.32,0.0]]}]})";
    const std::string legacy = "SFIMPROFILE " + std::to_string(crc32(payload)) + "\n" + payload;
    InstrumentProfile loaded; std::string error;
    CHECK(InstrumentProfile::deserialize(legacy, loaded, error));
    CHECK(loaded.formatVersion == kProfileFormatVersion);
    CHECK_NEAR(loaded.mechanical.damperContactMs, 9.0, 1e-6);
    CHECK_NEAR(loaded.mechanical.damperReleaseMs, 7.0, 1e-6);
    CHECK_NEAR(loaded.notes[0].bridgeCoupling, 0.00065, 1e-7);
    CHECK_NEAR(loaded.notes[0].stringPhysics.speakingLengthM, 0.0, 1e-8);
}

TEST(Regression, BridgeCouplingChangesThreeStringPianoResynthesis) {
    auto uncoupledProfile = makeDefaultPiano();
    auto coupledProfile = uncoupledProfile;
    for (auto& n : uncoupledProfile.notes) n.bridgeCoupling = 0.0f;
    for (auto& n : coupledProfile.notes) n.bridgeCoupling = 0.006f;
    auto a = engineWith(uncoupledProfile), b = engineWith(coupledProfile);
    makeDry(*a); makeDry(*b);
    const auto x = render(*a, 0.5, 48000, {MidiEvent::noteOn(60, 110)});
    const auto y = render(*b, 0.5, 48000, {MidiEvent::noteOn(60, 110)});
    double difference = 0.0;
    for (size_t i = 0; i < x.l.size(); ++i)
        difference = std::max(difference, std::abs(x.l[i] - y.l[i]) + std::abs(x.r[i] - y.r[i]));
    CHECK(difference > 1.0e-4);
    CHECK(std::isfinite(rms(y.l, 0.02, 0.45, 48000)));
}

TEST(Regression, InvalidExciterParametersAreRejected) {
    auto profile = makeNylonGuitar();
    std::string error;
    profile.exciter.pluckPosition = 0.75f;
    CHECK(!profile.validate(error));
    profile = makeNylonGuitar();
    profile.exciter.transientAmp = 0.5f;
    CHECK(!profile.validate(error));
    profile = makeNylonGuitar();
    profile.exciter.modulationRate = 0.0f;
    CHECK(!profile.validate(error));
}

TEST(Regression, BowedAndPluckedExcitersProduceDistinctMotionAndSpectra) {
    auto plainProfile = makeDefaultPiano();
    plainProfile.hammered = false;
    plainProfile.exciter.family = 0;
    plainProfile.exciter.modulationDepth = 0.0f;
    auto pluckedProfile = plainProfile;
    pluckedProfile.exciter.family = 3;
    pluckedProfile.exciter.pluckPosition = 0.22f;

    auto bowedProfile = makeDrawbarOrgan();
    bowedProfile.exciter.family = 5;
    bowedProfile.exciter.modulationDepth = 0.025f;
    bowedProfile.exciter.modulationRate = 5.3f;
    auto steadyProfile = bowedProfile;
    steadyProfile.exciter.modulationDepth = 0.0f;

    auto plain = engineWith(plainProfile), plucked = engineWith(pluckedProfile);
    auto bowed = engineWith(bowedProfile), steady = engineWith(steadyProfile);
    for (auto* e : {plain.get(), plucked.get(), bowed.get(), steady.get()}) makeDry(*e);
    const auto a = render(*plain, 0.45, 48000, {MidiEvent::noteOn(60, 110)});
    const auto b = render(*plucked, 0.45, 48000, {MidiEvent::noteOn(60, 110)});
    const auto c = render(*bowed, 0.45, 48000, {MidiEvent::noteOn(60, 110)});
    const auto d = render(*steady, 0.45, 48000, {MidiEvent::noteOn(60, 110)});
    auto maxDiff = [](const Render& x, const Render& y) {
        double diff = 0;
        for (size_t i = 0; i < x.l.size(); ++i)
            diff = std::max(diff, std::abs(x.l[i] - y.l[i]) + std::abs(x.r[i] - y.r[i]));
        return diff;
    };
    CHECK(maxDiff(a, b) > 1.0e-4); // pluck-point modal envelope changes the partial mix
    CHECK(maxDiff(c, d) > 1.0e-5); // bow-pressure modulation changes the held tone
    CHECK(rms(b.l, 0.03, 0.4, 48000) > 1.0e-4);
    CHECK(rms(c.l, 0.03, 0.4, 48000) > 1.0e-4);
}


TEST(Regression, FractionalProfileVersionAndExciterFamilyAreRejected) {
    auto encoded = makeGmInstrument(40).serialize();
    const auto nl = encoded.find('\n');
    std::string payload = encoded.substr(nl + 1);
    auto versionPayload = payload;
    const auto version = versionPayload.find("\"formatVersion\":9");
    CHECK(version != std::string::npos);
    if (version != std::string::npos) {
        versionPayload.replace(version, std::string("\"formatVersion\":9").size(), "\"formatVersion\":9.5");
        InstrumentProfile out; std::string error;
        const std::string bad = "SFIMPROFILE " + std::to_string(crc32(versionPayload)) + "\n" + versionPayload;
        CHECK(!InstrumentProfile::deserialize(bad, out, error));
    }
    auto familyPayload = payload;
    const auto family = familyPayload.find("\"exciter\":[5,");
    CHECK(family != std::string::npos);
    if (family != std::string::npos) {
        familyPayload.replace(family, std::string("\"exciter\":[5,").size(), "\"exciter\":[5.5,");
        InstrumentProfile out; std::string error;
        const std::string bad = "SFIMPROFILE " + std::to_string(crc32(familyPayload)) + "\n" + familyPayload;
        CHECK(!InstrumentProfile::deserialize(bad, out, error));
    }
}
