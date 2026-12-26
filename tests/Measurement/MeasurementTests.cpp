// Round trip: render an instrument with exactly known parameters, measure the
// audio, and compare the estimates with the truth.
#include "TestFramework.h"
#include "TestHelpers.h"
#include "Core/Sha256.h"
#include "MeasurementEngine/Analyzer.h"
#include "MeasurementEngine/Calibration.h"
#include "MeasurementEngine/InstrumentDataset.h"
#include "MeasurementEngine/TakeAlignment.h"
#include "DSP/StringPhysics.h"
#include <memory>
#include <fstream>

using namespace test;

static AudioData renderKnown(const InstrumentProfile& p, int key, double seconds) {
    auto e = std::make_unique<Engine>();
    Engine::Options o;
    o.workerThreads = 0;
    e->prepare(o);
    makeDry(*e);
    e->setProfile(std::make_unique<InstrumentProfile>(p));
    return toAudio(render(*e, seconds, 48000, {MidiEvent::noteOn(key, 100, 480)}), 48000);
}

TEST(Measurement, RecoversPitchInharmonicityAndDecay) {
    for (const int key : {48, 60, 72}) {
        const auto truth = knownInstrument(0.0004);
        SampleRef ref;
        ref.path = "synthetic"; ref.midi = key; ref.loVel = ref.hiVel = 100;
        SampleAnalysis a;
        std::string err;
        CHECK(analyzeNote(renderKnown(truth, key, 4.0), ref, {}, a, err));
        CHECK_NEAR(1200 * std::log2(a.model.f0 / midiToHz(key)), 0, 3);
        CHECK_NEAR(a.model.inharmonicity, 0.0004, 0.00006);
        CHECK(a.model.partialCount >= 10);
        CHECK_NEAR(a.model.partials[0].t60Slow, 4.0, 0.6);
        CHECK_NEAR(a.model.partials[1].amp / a.model.partials[0].amp, 0.5, 0.1);
        CHECK(a.report.confidence > 0.7f);
        CHECK(a.report.warnings.empty());
    }
}


TEST(Measurement, FitsThreeStagePartialDecay) {
    auto truth = knownInstrument(0.0004);
    NoteModel* target = nullptr;
    for (auto& note : truth.notes) if (note.midi == 60) { target = &note; break; }
    CHECK(target != nullptr);
    if (!target) return;
    for (int h = 0; h < target->partialCount; ++h) {
        auto& partial = target->partials[size_t(h)];
        partial.t60Fast = 0.10f + 0.01f * h;
        partial.t60Mid = 0.85f + 0.03f * h;
        partial.t60Slow = 5.5f + 0.1f * h;
        partial.midMix = 0.22f;
        partial.slowMix = 0.28f;
    }
    SampleRef ref; ref.midi = 60; ref.loVel = ref.hiVel = 100;
    SampleAnalysis measured; std::string error;
    CHECK(analyzeNote(renderKnown(truth, 60, 5.0), ref, {}, measured, error));
    const auto& partial = measured.model.partials[0];
    CHECK_NEAR(partial.t60Fast, 0.10, 0.025);
    CHECK_NEAR(partial.t60Mid, 0.85, 0.18);
    CHECK_NEAR(partial.t60Slow, 5.5, 0.8);
    CHECK_NEAR(partial.midMix, 0.22, 0.06);
    CHECK_NEAR(partial.slowMix, 0.28, 0.06);
    CHECK(partial.t60Fast < partial.t60Mid);
    CHECK(partial.t60Mid < partial.t60Slow);
}


TEST(Measurement, PhysicalStringInversionUsesExplicitGeometryAndTracksProvenance) {
    constexpr double length = 0.65;
    constexpr double density = 0.0004;
    constexpr double diameter = 0.00053;
    constexpr double f0 = 261.625565;
    constexpr double B = 0.0004;
    const auto first = solveStringPhysics(f0, B, length, density, diameter);
    CHECK(first.tensionValid);
    CHECK(first.modulusValid);
    CHECK(first.tensionN > 40.0 && first.tensionN < 55.0);
    CHECK(first.effectiveYoungsModulusPa > 1.0e9);

    auto audio = renderKnown(knownInstrument(B), 60, 4.0);
    SampleRef ref; ref.midi = 60; ref.loVel = ref.hiVel = 100;
    const auto geometryDir = tempDir("physical_geometry_pipeline");
    const auto geometryPath = geometryDir + "/keys.csv";
    {
        std::ofstream csv(geometryPath, std::ios::binary);
        csv << "midi,speaking_length_m,linear_density_kg_per_m,wire_diameter_m,youngs_modulus_pa,source\n";
        csv << "60,0.65,0.0004,0.00053,0,1\n";
    }
    StringGeometryDatabase geometry;
    std::string error;
    CHECK(geometry.loadCsvFile(geometryPath, error));
    AnalysisSettings settings;
    settings.stringPhysicsProvider = [&geometry](int midi, StringPhysicalModel& spec) {
        return geometry.lookup(midi, spec);
    };
    SampleAnalysis measured;
    CHECK(analyzeNote(audio, ref, settings, measured, error));
    CHECK(measured.model.stringPhysics.source == 1);
    CHECK_NEAR(measured.model.stringPhysics.speakingLengthM, 0.65, 1e-6);
    CHECK(measured.report.estimatedStringTensionN > 40.0f);
    CHECK(measured.report.estimatedYoungsModulusGPa > 1.0f);
    CHECK(measured.report.physicalSpecConfidence > 0.0f);

    StringPhysicalModel invalid{};
    CHECK(!solveStringPhysics(f0, B, 0.0, density, diameter).tensionValid);
}

TEST(Measurement, RejectsSilenceAndUnmapped) {
    AudioData quiet; quiet.sampleRate = 48000; quiet.channels = {std::vector<float>(48000, 0.0f)};
    SampleRef ref; ref.midi = 60;
    SampleAnalysis a; std::string err;
    CHECK(!analyzeNote(quiet, ref, {}, a, err));
    ref.midi = -1;
    CHECK(!analyzeNote(renderKnown(knownInstrument(), 60, 1.0), ref, {}, a, err));
}

TEST(Measurement, WarnsOnWrongMapping) {
    SampleRef ref; ref.midi = 66; ref.loVel = ref.hiVel = 100;
    SampleAnalysis a; std::string err;
    const bool ok = analyzeNote(renderKnown(knownInstrument(), 60, 2.0), ref, {}, a, err);
    CHECK(!ok || !a.report.warnings.empty());
}

TEST(Measurement, NoiseSample) {
    AudioData a; a.sampleRate = 48000; a.channels = {std::vector<float>(48000, 0.0f)};
    Rng r(3);
    for (int i = 0; i < 24000; ++i) a.channels[0][size_t(i)] = float(0.2 * r.bipolar() * std::pow(10.0, -3.0 * i / (0.2 * 48000)));
    NoiseMeasurement n; std::string err;
    CHECK(analyzeNoise(a, n, err));
    CHECK_NEAR(n.t60, 0.2, 0.1);
    CHECK(n.amp > 0.05f && n.hz > 1000);
}

TEST(Measurement, RecoversStronglyInharmonicTreble) {
    const auto truth = makeDefaultPiano();
    NoteModel t;
    truth.build(96, 100.0f / 127.0f, 0, t);
    SampleRef ref; ref.midi = 96; ref.loVel = ref.hiVel = 100;
    SampleAnalysis a; std::string err;
    CHECK(analyzeNote(renderKnown(truth, 96, 3.0), ref, {}, a, err));
    CHECK_NEAR(a.model.inharmonicity, t.inharmonicity, 0.1 * t.inharmonicity);
    CHECK_NEAR(1200 * std::log2(a.model.f0 / t.f0), 0, 3);
}

TEST(Measurement, AntiPhaseStereoDoesNotCancelTheNote) {
    AudioData mono = renderKnown(knownInstrument(), 60, 2.0);
    AudioData stereo;
    stereo.sampleRate = mono.sampleRate;
    stereo.channels.resize(2);
    stereo.channels[0] = mono.channels[0];
    stereo.channels[1].resize(mono.channels[0].size());
    for (size_t i = 0; i < stereo.channels[1].size(); ++i)
        stereo.channels[1][i] = -mono.channels[0][i];

    SampleRef ref; ref.midi = 60;
    SampleAnalysis analysis; std::string error;
    CHECK(analyzeNote(stereo, ref, {}, analysis, error));
    CHECK(analysis.report.selectedChannel == 0);
    CHECK(analysis.report.stereoCorrelation < -0.9f);
    CHECK(!analysis.report.warnings.empty());
    CHECK_NEAR(1200.0 * std::log2(analysis.model.f0 / midiToHz(60)), 0.0, 3.0);
}

TEST(Measurement, PhaseTrackedF0PrecisionOnOffGridRecording) {
    constexpr double sr = 48000.0, f0 = 440.371;
    AudioData audio; audio.sampleRate = sr;
    audio.channels = {std::vector<float>(size_t(2.0 * sr), 0.0f)};
    for (size_t i = 0; i < audio.channels[0].size(); ++i) {
        const double t = double(i) / sr;
        const double envelope = (1.0 - std::exp(-t / 0.004)) * std::exp(-6.90775527898 * t / 1.8);
        audio.channels[0][i] = float(envelope * (0.60 * std::sin(kTwoPi * f0 * t + 0.2)
                                                + 0.22 * std::sin(kTwoPi * 2.0 * f0 * t + 0.6)
                                                + 0.09 * std::sin(kTwoPi * 3.0 * f0 * t + 1.1)));
    }
    SampleRef ref; ref.midi = 69; ref.loVel = ref.hiVel = 100;
    SampleAnalysis analysis; std::string error;
    CHECK(analyzeNote(audio, ref, {}, analysis, error));
    const double expectedCents = 1200.0 * std::log2(f0 / 440.0);
    CHECK_NEAR(analysis.report.tuningCents, expectedCents, 0.08);
}


TEST(Measurement, AutomaticCalibrationReducesMultiWindowEnvelopeError) {
    auto truth = knownInstrument(0.0004);
    for (auto& note : truth.notes) {
        for (int h = 0; h < note.partialCount; ++h) {
            auto& p = note.partials[size_t(h)];
            p.t60Fast = 0.10f + 0.006f * h;
            p.t60Mid = 0.90f + 0.02f * h;
            p.t60Slow = 5.0f + 0.08f * h;
            p.midMix = 0.20f;
            p.slowMix = 0.30f;
        }
    }
    const auto audio = renderKnown(truth, 60, 5.0);
    SampleRef ref; ref.midi = 60; ref.loVel = ref.hiVel = 100;
    SampleAnalysis measured; std::string error;
    CHECK(analyzeNote(audio, ref, {}, measured, error));
    if (measured.model.partialCount <= 0) return;

    // Deliberately perturb the measured seed. The calibrator must only accept
    // a bounded update when the original recording supports it.
    for (int h = 0; h < measured.model.partialCount; ++h) {
        auto& p = measured.model.partials[size_t(h)];
        p.amp *= 0.72f;
        p.t60Fast *= 0.78f;
        p.t60Mid *= 1.28f;
        p.t60Slow *= 0.82f;
    }
    CalibrationSettings settings;
    settings.passes = 3;
    settings.maxCorrectionDb = 6.0f;
    NoteModel calibrated;
    CalibrationReport report;
    CHECK(calibrateNoteModel(audio, measured, settings, calibrated, report, error));
    CHECK(report.accepted);
    CHECK(report.calibratedPartials >= 3);
    CHECK(report.afterErrorDb < report.beforeErrorDb);
    CHECK(report.improvementDb > 0.05f);
    CHECK(calibrated.partials[0].amp > measured.model.partials[0].amp);
    bool decayChanged = false;
    for (int h = 0; h < calibrated.partialCount; ++h) {
        const auto& before = measured.model.partials[size_t(h)];
        const auto& after = calibrated.partials[size_t(h)];
        decayChanged = decayChanged || std::abs(after.t60Fast - before.t60Fast) > 1.0e-4f
            || std::abs(after.t60Mid - before.t60Mid) > 1.0e-4f
            || std::abs(after.t60Slow - before.t60Slow) > 1.0e-4f;
    }
    CHECK(decayChanged);
}

TEST(Measurement, AutomaticCalibrationSkipsLowConfidenceWithoutChangingInput) {
    auto audio = renderKnown(knownInstrument(), 60, 2.0);
    SampleRef ref; ref.midi = 60;
    SampleAnalysis measured; std::string error;
    CHECK(analyzeNote(audio, ref, {}, measured, error));
    measured.report.confidence = 0.05f;
    const auto original = measured.model;
    CalibrationSettings settings;
    settings.minimumConfidence = 0.5f;
    NoteModel output;
    CalibrationReport report;
    CHECK(!calibrateNoteModel(audio, measured, settings, output, report, error));
    CHECK(output.partials[0].amp == original.partials[0].amp || output.partialCount == 0);
}

TEST(Measurement, PerKeyStringGeometryCsvLoadsAndRejectsBadRows) {
    const auto dir = tempDir("string_geometry");
    const auto path = dir + "/geometry.csv";
    {
        std::ofstream out(path, std::ios::binary);
        out << "midi,speaking_length_m,linear_density_kg_per_m,wire_diameter_m,youngs_modulus_pa,source\n";
        out << "48,1.02,0.00082,0.00085,200000000000,2\n";
        out << "60,0.65,0.00040,0.00053,0,1\n";
    }
    StringGeometryDatabase db;
    std::string error;
    CHECK(db.loadCsvFile(path, error));
    CHECK(db.size() == 2);
    StringPhysicalModel spec;
    CHECK(db.lookup(48, spec));
    CHECK(spec.source == 2);
    CHECK_NEAR(spec.speakingLengthM, 1.02, 1e-6);
    CHECK_NEAR(spec.youngsModulusPa, 2.0e11, 1.0e5);
    CHECK(!db.lookup(72, spec));
    const auto roundTripPath = dir + "/roundtrip.csv";
    CHECK(db.saveCsvFile(roundTripPath, error));
    StringGeometryDatabase roundTrip;
    CHECK(roundTrip.loadCsvFile(roundTripPath, error));
    CHECK(roundTrip.size() == 2);
    CHECK(roundTrip.lookup(60, spec));
    CHECK(spec.source == 1);
    CHECK_NEAR(spec.linearDensityKgPerM, 0.00040, 1e-8);

    const auto invalid = dir + "/invalid.csv";
    {
        std::ofstream out(invalid, std::ios::binary);
        out << "midi,speaking_length_m,linear_density_kg_per_m,wire_diameter_m,youngs_modulus_pa,source\n";
        out << "128,0.65,0.0004,0.00053,0,1\n";
    }
    CHECK(!db.loadCsvFile(invalid, error));
}


TEST(Measurement, RepeatedTakeAlignmentFindsSampleOffsetAcrossPolarityAndStereo) {
    constexpr double sr = 48000.0;
    constexpr size_t frames = size_t(sr * 3.0);
    constexpr size_t delay = size_t(sr * 0.018);
    AudioData a; a.sampleRate = sr; a.channels = {std::vector<float>(frames), std::vector<float>(frames)};
    AudioData b; b.sampleRate = sr; b.channels = {std::vector<float>(frames), std::vector<float>(frames)};
    for (size_t i = 0; i < frames - delay; ++i) {
        const double t = double(i) / sr;
        const double env = (1.0 - std::exp(-t / 0.004)) * std::exp(-t / 1.4)
                         * (0.58 + 0.22 * std::sin(2.0 * kPi * 3.1 * t + 0.2)
                                  + 0.12 * std::sin(2.0 * kPi * 7.3 * t + 1.1));
        const float x = float(env * (0.6 * std::sin(2.0 * kPi * 440.0 * t)
                                     + 0.2 * std::sin(2.0 * kPi * 883.0 * t + 0.4)));
        a.channels[0][i] = x;
        a.channels[1][i] = -0.4f * x;
        b.channels[0][i + delay] = -x;
        b.channels[1][i + delay] = 0.4f * x;
    }
    const auto aligned = alignRepeatedTakes(a, b, 80.0, 0.2);
    CHECK(aligned.valid);
    CHECK_NEAR(double(aligned.lagFrames) / sr * 1000.0, 18.0, 2.0);
    CHECK(aligned.envelopeCorrelation > 0.8);
    AudioData wrongRate = b; wrongRate.sampleRate = 44100.0;
    CHECK(!alignRepeatedTakes(a, wrongRate).valid);
}

TEST(Measurement, DatasetMergeDeduplicatesByShaAndKeepsDistinctRepeatedTakes) {
    InstrumentDataset first; first.instrumentName = "Merge piano"; first.createdUnixMs = 100;
    MeasuredSampleRecord a;
    a.sourceFile = "take1.wav"; a.sourceSha256 = Sha256::digest("take-one"); a.sourceSizeBytes = 8;
    a.midi = 60; a.velocityLow = 1; a.velocityHigh = 127; a.sampleRate = 48000;
    a.channels = 1; a.frames = 48000; a.velocity = 0.7f; a.f0 = 261.6f;
    a.confidence = 0.9f; a.partialCount = 1; a.partials.resize(1);
    a.partials[0].amp = 0.5f; a.partials[0].t60Fast = 0.1f; a.partials[0].t60Mid = 0.8f;
    a.partials[0].t60Slow = 4.0f;
    first.notes.push_back(a);
    InstrumentDataset other = first;
    other.notes[0].sourceFile = "copied/take1.wav"; // same content, new path
    auto repeated = a; repeated.sourceFile = "take2.wav"; repeated.sourceSha256 = Sha256::digest("take-two");
    repeated.f0 = 261.7f; repeated.inharmonicity = 0.0004f; repeated.meanT60Slow = 3.9f;
    other.notes.push_back(repeated);
    DatasetMergeReport report; std::string error;
    CHECK(first.mergeFrom(other, report, error));
    CHECK(report.duplicatesSkipped == 1);
    CHECK(report.addedNotes == 1);
    CHECK(report.repeatedTakesKept == 1);
    CHECK(first.notes.size() == 2);
    const auto stats = first.repeatTakeStatistics();
    CHECK(stats.size() == 1 && stats[0].takeCount == 2);
    CHECK(stats[0].medianF0Hz > 261.6f && stats[0].f0StdCents > 0.0f);
    CHECK(stats[0].meanConfidence > 0.89f);
    InstrumentDataset incompatible; incompatible.instrumentName = "Other piano";
    DatasetMergeReport ignored;
    CHECK(!first.mergeFrom(incompatible, ignored, error));
    CHECK(first.notes.size() == 2); // failed merge leaves target unchanged
}


TEST(Measurement, CoverageAuditIdentifiesMissingKeysLayersAndVelocityGaps) {
    InstrumentDataset data; data.instrumentName = "Coverage";
    MeasuredSampleRecord r;
    r.sourceFile = "C4_v100.wav"; r.sourceSha256 = Sha256::digest("coverage-a");
    r.midi = 60; r.velocityLow = 80; r.velocityHigh = 110; r.roundRobin = 0;
    r.sampleRate = 48000; r.channels = 1; r.frames = 48000; r.velocity = 100.0f / 127.0f;
    r.f0 = midiToHz(60); r.confidence = 0.9f;
    data.notes.push_back(r);
    const auto audit = data.auditCoverage(59, 61, 2, 1, 127);
    CHECK(audit.expectedKeyCount == 3);
    CHECK(audit.measuredKeyCount == 1);
    CHECK(audit.missingKeys.size() == 2);
    CHECK(audit.underLayerKeys.size() == 1 && audit.underLayerKeys[0] == 60);
    CHECK(audit.velocityGaps.size() == 2);
    CHECK(audit.velocityGaps[0].midi == 60 && audit.velocityGaps[0].velocityLow == 1
          && audit.velocityGaps[0].velocityHigh == 79);
    CHECK(audit.velocityGaps[1].velocityLow == 111 && audit.velocityGaps[1].velocityHigh == 127);
}

TEST(Measurement, LegacyStage11DatasetWithoutHashesAndExtendedScoresLoads) {
    const std::string legacy = R"({"formatVersion":1,"instrumentName":"Stage 11 legacy","engineVersion":"SFIM-Stage11","createdUnixMs":1700000000000,"notes":[{"sourceFile":"legacy.wav","microphone":"close","midi":60,"velocityLow":1,"velocityHigh":127,"roundRobin":0,"sampleRate":48000,"channels":1,"frames":48000,"velocity":0.7,"f0":261.63,"inharmonicity":0.0004,"tuningCents":0,"detuneCents":0,"stringCount":3,"bridgeCoupling":0.0006,"pan":-1,"attackMs":2,"releaseT60":0.2,"noiseT60":0.08,"noiseBands":[0,0,0,0,0,0,0,0],"confidence":0.9,"decayFit":0.9,"inharmonicityFit":0.9,"noiseSnrDb":30,"stereoCorrelation":0,"selectedChannel":0,"stringPhysics":[0,0,0,0,0,0,0,0],"partialSummary":[0,0,0,0,0,0],"partials":[],"bodyResidualGrid":[],"calibration":[0,-1,-1,0]}],"noises":[]})";
    InstrumentDataset loaded; std::string error;
    CHECK(InstrumentDataset::deserialize(legacy, loaded, error));
    CHECK(loaded.notes.size() == 1);
    CHECK(loaded.notes[0].sourceSha256.empty());
    CHECK(loaded.notes[0].sourceSizeBytes == 0);
    CHECK(loaded.notes[0].resynthesisCompositeDb == -1.0f);
}
