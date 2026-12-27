// Library on disk -> measurement job -> profile file -> library deleted -> play.
#include "TestFramework.h"
#include "TestHelpers.h"
#include "MeasurementEngine/MeasurementJob.h"
#include "MeasurementEngine/InstrumentDataset.h"
#include "Presets/PresetLibrary.h"
#include "Validation/Resynthesis.h"
#include <memory>

using namespace test;

TEST(Integration, MeasureSaveDeleteLibraryAndPlay) {
    const auto lib = tempDir("library");
    const auto presets = tempDir("library_presets");
    const auto truth = knownInstrument();
    std::string err;
    for (int key = 48; key <= 72; key += 4) {
        auto e = std::make_unique<Engine>();
        Engine::Options o; o.workerThreads = 0;
        e->prepare(o);
        makeDry(*e);
        e->setProfile(std::make_unique<InstrumentProfile>(truth));
        const auto audio = toAudio(render(*e, 2.5, 48000, {MidiEvent::noteOn(key, 100, 240)}), 48000);
        CHECK(writeWav(lib + "/note_midi" + std::to_string(key) + "_v100.wav", audio, err));
    }
    std::vector<SampleRef> samples;
    std::vector<std::string> warnings;
    CHECK(scanLibrary(lib, samples, warnings, err));
    CHECK(samples.size() == 7);

    MeasurementJob job;
    AnalysisSettings cfg;
    cfg.threads = 2;
    cfg.verifier = scoreResynthesis;
    CHECK(job.start(samples, cfg, "Measured Known"));
    job.wait();
    CHECK(job.failedCount() == 0);
    CHECK_NEAR(job.progress(), 1.0, 1e-6);
    InstrumentProfile measured;
    CHECK(job.result(measured));
    CHECK(measured.notes.size() == 7);
    CHECK(job.qualityReport().find("Measured notes: 7") != std::string::npos);
    CHECK(job.qualityReport().find("Automatic envelope calibration") != std::string::npos);
    CHECK(job.qualityReport().find("Resynthesis vs original") != std::string::npos);

    const auto datasetPath = presets + "/measured.sfimdb";
    CHECK(job.saveDataset(datasetPath, err));
    InstrumentDataset dataset;
    CHECK(InstrumentDataset::loadFile(datasetPath, dataset, err));
    CHECK(dataset.instrumentName == "Measured Known");
    CHECK(dataset.notes.size() == 7);
    CHECK(dataset.noises.empty());
    const auto coverage = dataset.keyCoverage();
    CHECK(coverage.size() == 7);
    CHECK(coverage.front().midi == 48 && coverage.back().midi == 72);
    CHECK(coverage.front().velocityLayerCount == 1);
    CHECK(dataset.notes.front().sampleRate == 48000);
    CHECK(dataset.notes.front().frames > 0);
    CHECK(dataset.notes.front().partials.size() == static_cast<size_t>(dataset.notes.front().partialCount));
    CHECK(!dataset.notes.front().sourceFile.empty());

    for (const auto& note : job.reports()) {
        CHECK(note.resynthesis.onsetDb >= 0 && note.resynthesis.onsetDb < 1.5f);
        CHECK(note.resynthesis.lateDb >= 0 && note.resynthesis.lateDb < 2.0f);
        CHECK(note.resynthesis.envelopeDb >= 0 && note.resynthesis.envelopeDb < 2.5f);
        CHECK(note.resynthesis.spectralDb >= 0 && note.resynthesis.spectralDb < 2.0f);
        CHECK(note.resynthesis.compositeDb >= 0 && note.resynthesis.compositeDb < 2.5f);
        CHECK(note.resynthesis.comparedWindows > 0);
    }

    PresetLibrary library;
    library.setDirectory(presets);
    CHECK(library.add(measured, err));
    std::filesystem::remove_all(lib);

    InstrumentProfile loaded;
    CHECK(library.load(int(library.all().size()) - 1, loaded, err));
    auto e = std::make_unique<Engine>();
    Engine::Options o; o.workerThreads = 0;
    e->prepare(o);
    e->setProfile(std::make_unique<InstrumentProfile>(loaded));
    const auto r = render(*e, 1.0, 48000, {MidiEvent::noteOn(62, 100)});
    CHECK(rms(r.l, 0.05, 1.0, 48000) > 0.005);
}

TEST(Integration, FailedFilesAreReportedAndRetryable) {
    MeasurementJob job;
    SampleRef bad; bad.path = "/nonexistent/x.wav"; bad.midi = 60;
    CHECK(job.start({bad}, {}, "x"));
    job.wait();
    CHECK(job.failedCount() == 1);
    InstrumentProfile p;
    CHECK(!job.result(p));
    CHECK(job.retryFailed());
    job.wait();
    CHECK(job.failedCount() == 1);
}

TEST(Integration, CancelWhilePaused) {
    MeasurementJob job;
    SampleRef s; s.path = "/nonexistent/x.wav"; s.midi = 60;
    CHECK(job.start(std::vector<SampleRef>(200, s), {}, "x"));
    job.pause(true);
    job.cancel();
    job.wait();
    CHECK(!job.isRunning());
}

// The comparison must react when the model is wrong, not only agree when right.
TEST(Integration, ResynthesisScoreDetectsAWrongModel) {
    const auto truth = knownInstrument();
    auto e = std::make_unique<Engine>();
    Engine::Options o; o.workerThreads = 0;
    e->prepare(o);
    makeDry(*e);
    e->setProfile(std::make_unique<InstrumentProfile>(truth));
    const auto audio = toAudio(render(*e, 2.0, 48000, {MidiEvent::noteOn(60, 100, 240)}), 48000);
    SampleRef ref; ref.midi = 60; ref.loVel = ref.hiVel = 100;
    SampleAnalysis a; std::string err;
    CHECK(analyzeNote(audio, ref, {}, a, err));
    const auto good = scoreResynthesis(audio, a.model);
    auto wrong = a.model;
    for (int h = 1; h < wrong.partialCount; ++h) wrong.partials[size_t(h)].amp *= 0.25f;
    const auto bad = scoreResynthesis(audio, wrong);
    CHECK(bad.onsetDb > good.onsetDb + 3.0f);
    CHECK(bad.compositeDb > good.compositeDb + 1.0f);
    CHECK(good.envelopeDb >= 0.0f && good.spectralDb >= 0.0f);
}

TEST(Integration, StereoPositionSurvivesMeasurementAndResynthesis) {
    auto truth = knownInstrument();
    for (auto& n : truth.notes) n.pan = 0.2f;
    const auto renderNote = [](const InstrumentProfile& p) {
        auto e = std::make_unique<Engine>();
        Engine::Options o; o.workerThreads = 0;
        e->prepare(o);
        makeDry(*e);
        e->setProfile(std::make_unique<InstrumentProfile>(p));
        return toAudio(render(*e, 2.0, 48000, {MidiEvent::noteOn(60, 100, 240)}), 48000);
    };
    const auto original = renderNote(truth);
    SampleRef ref; ref.midi = 60; ref.loVel = ref.hiVel = 100;
    SampleAnalysis a; std::string err;
    CHECK(analyzeNote(original, ref, {}, a, err));
    CHECK_NEAR(a.model.pan, 0.2, 0.02);
    InstrumentProfile measured;
    measured.hammered = false;
    measured.notes = {a.model};
    InstrumentProfile reloaded;
    CHECK(InstrumentProfile::deserialize(measured.serialize(), reloaded, err));
    const auto copy = renderNote(reloaded);
    for (size_t c = 0; c < 2; ++c) {
        double x = 0, y = 0;
        for (size_t i = 0; i < 48000; ++i) { x += std::pow(original.channels[c][i], 2); y += std::pow(copy.channels[c][i], 2); }
        CHECK_NEAR(10 * std::log10(y / x), 0.0, 1.0);
    }
}

TEST(Integration, DatasetRejectsInvalidKeyAndRoundTripsPhysicalProvenance) {
    InstrumentDataset source;
    source.instrumentName = "Dataset roundtrip";
    source.createdUnixMs = 1700000000000ull;
    MeasuredSampleRecord record;
    record.sourceFile = "C:/Library/C4_v100.wav";
    record.microphone = "close";
    record.midi = 60; record.velocityLow = 96; record.velocityHigh = 110; record.roundRobin = 1;
    record.sampleRate = 96000; record.channels = 2; record.frames = 96000ull * 4;
    record.velocity = 103.0f / 127.0f; record.f0 = 261.63f; record.inharmonicity = 0.00042f;
    record.confidence = 0.92f; record.partialCount = 24;
    record.pan = 0.35f; record.attackMs = 3.2f; record.releaseT60 = 0.24f; record.noiseT60 = 0.08f;
    record.noiseBands[2] = 0.013f;
    record.partials.resize(24);
    for (size_t i = 0; i < record.partials.size(); ++i) {
        auto& partial = record.partials[i];
        partial.amp = 0.8f / float(i + 1); partial.cents = 0.1f * float(i);
        partial.t60Fast = 0.1f; partial.t60Mid = 0.8f; partial.t60Slow = 4.0f;
        partial.midMix = 0.2f; partial.slowMix = 0.3f; partial.phase = 0.05f * float(i);
    }
    record.bodyResidualGrid = {0.001f, 0.002f, 0.003f};
    record.stringPhysics.speakingLengthM = 0.65f;
    record.stringPhysics.linearDensityKgPerM = 0.0004f;
    record.stringPhysics.wireDiameterM = 0.00053f;
    record.stringPhysics.tensionN = 47.3f;
    record.stringPhysics.youngsModulusPa = 1.9e11f;
    record.stringPhysics.confidence = 0.81f;
    record.stringPhysics.source = 2;
    record.calibrationAccepted = true;
    record.calibrationBeforeErrorDb = 2.1f; record.calibrationAfterErrorDb = 1.2f;
    record.calibrationImprovementDb = 0.9f;
    source.notes.push_back(record);
    auto secondLayer = record;
    secondLayer.sourceFile = "C:/Library/C4_v127.wav";
    secondLayer.velocityLow = 111; secondLayer.velocityHigh = 127; secondLayer.velocity = 120.0f / 127.0f;
    secondLayer.roundRobin = 0;
    source.notes.push_back(secondLayer);
    MeasuredNoiseRecord noise;
    noise.sourceFile = "C:/Library/C4_release.wav";
    noise.microphone = "close"; noise.release = true; noise.sampleRate = 96000;
    noise.channels = 2; noise.frames = 96000; noise.amplitude = 0.025f;
    noise.centreHz = 1400.0f; noise.t60 = 0.08f;
    source.noises.push_back(noise);
    std::string error;
    CHECK(source.validate(error));
    InstrumentDataset loaded;
    CHECK(InstrumentDataset::deserialize(source.serialize(), loaded, error));
    CHECK(loaded.notes.size() == 2);
    CHECK(loaded.notes[0].stringPhysics.source == 2);
    CHECK_NEAR(loaded.notes[0].stringPhysics.tensionN, 47.3, 0.01);
    CHECK(loaded.notes[0].partials.size() == 24);
    CHECK_NEAR(loaded.notes[0].partials[5].phase, 0.25, 1e-6);
    CHECK(loaded.notes[0].bodyResidualGrid.size() == 3);
    CHECK_NEAR(loaded.notes[0].noiseBands[2], 0.013, 1e-6);
    CHECK_NEAR(loaded.notes[0].pan, 0.35, 1e-6);
    CHECK(loaded.notes[0].calibrationAccepted);
    CHECK_NEAR(loaded.notes[0].calibrationImprovementDb, 0.9, 1e-6);
    const auto layers = loaded.keyCoverage();
    CHECK(layers.size() == 1);
    CHECK(layers[0].midi == 60 && layers[0].velocityLayerCount == 2);
    CHECK(layers[0].lowestVelocity == 96 && layers[0].highestVelocity == 127);
    CHECK(loaded.noises.size() == 1);
    CHECK(loaded.noises[0].release && !loaded.noises[0].pedal);
    CHECK_NEAR(loaded.noises[0].centreHz, 1400.0, 1e-6);
    loaded.notes[0].midi = 128;
    CHECK(!loaded.validate(error));
}


TEST(Integration, RepeatedTakesAreRobustlyAggregatedAndPreservedInDataset) {
    const auto lib = tempDir("repeat_take_aggregation");
    const auto truth = knownInstrument();
    std::string error;
    for (int take = 0; take < 3; ++take) {
        auto instrument = truth;
        for (auto& note : instrument.notes) if (note.midi == 60) {
            note.f0 *= (take - 1) * 0.00008f + 1.0f;
            for (auto& partial : note.partials) partial.amp *= 1.0f + 0.04f * float(take - 1);
        }
        auto e = std::make_unique<Engine>();
        Engine::Options options; options.workerThreads = 0; e->prepare(options); makeDry(*e);
        e->setProfile(std::make_unique<InstrumentProfile>(instrument));
        const auto audio = toAudio(render(*e, 2.5, 48000, {MidiEvent::noteOn(60, 100, 240)}), 48000);
        CHECK(writeWav(lib + "/piano_C4_v100_rr1_take" + std::to_string(take + 1) + ".wav", audio, error));
    }
    std::vector<SampleRef> samples; std::vector<std::string> warnings;
    CHECK(scanLibrary(lib, samples, warnings, error));
    CHECK(samples.size() == 3);
    MeasurementJob job;
    AnalysisSettings settings; settings.threads = 2; settings.automaticCalibration = false;
    CHECK(job.start(samples, settings, "Repeat Piano"));
    job.wait();
    CHECK(job.failedCount() == 0);
    InstrumentProfile profile;
    CHECK(job.result(profile));
    CHECK(profile.notes.size() == 1);
    CHECK(job.qualityReport().find("repeated-take groups robustly aggregated") != std::string::npos);
    const auto data = job.dataset();
    CHECK(data.notes.size() == 3);
    CHECK(data.repeatTakeStatistics().size() == 1);
    CHECK(data.repeatTakeStatistics()[0].takeCount == 3);
    std::filesystem::remove_all(lib);
}

TEST(Integration, MeasurementLogFileAndStatus) {
    const auto dir = tempDir("job_log");
    AudioData tone; tone.sampleRate = 48000; tone.channels.assign(1, std::vector<float>(48000));
    for (size_t i = 0; i < 48000; ++i)
        tone.channels[0][i] = float(0.5 * std::exp(-2.0 * double(i) / 48000.0) * std::sin(2.0 * kPi * 440.0 * double(i) / 48000.0));
    std::string err;
    CHECK(writeWav(dir + "/A4.wav", tone, err));
    SampleRef good; good.path = dir + "/A4.wav"; good.midi = 69;
    SampleRef bad; bad.path = dir + "/" + std::string(150, 'x') + "_missing.wav"; bad.midi = 60;
    SampleRef outside = good; outside.offset = 1000000;

    MeasurementJob job;
    CHECK(job.status().stage == MeasurementStatus::Stage::Idle);
    job.note("before the file is opened");
    CHECK(job.setLogFile(dir + "/run.log", err));
    AnalysisSettings settings; settings.threads = 1; settings.automaticCalibration = false;
    CHECK(job.start({good, bad, outside}, settings, "Log test"));
    job.wait();
    const auto s = job.status();
    CHECK(s.stage == MeasurementStatus::Stage::Completed);
    CHECK(s.total == 3 && s.done == 3 && s.succeeded == 1 && s.failed == 2);
    CHECK(s.elapsedSeconds >= 0);

    std::ifstream in(dir + "/run.log", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(text.find("before the file is opened") != std::string::npos);
    CHECK(text.find(bad.path) != std::string::npos); // long paths are written in full
    CHECK(text.find("outside the decoded audio") != std::string::npos);
    CHECK(text.find("measurement completed: 1 ok, 2 failed") != std::string::npos);
    const auto lines = job.logLines(0);
    CHECK(lines.size() == size_t(std::count(text.begin(), text.end(), '\n')));
}
