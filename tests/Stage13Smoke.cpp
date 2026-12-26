#include "DSP/ModalBank.h"
#include "MeasurementEngine/Analyzer.h"
#include "MeasurementEngine/MeasurementJob.h"
#include "MeasurementEngine/InstrumentDataset.h"
#include <cmath>
#include <iostream>

using namespace sfim;

namespace {
AudioData syntheticPiano(int midi, double sr = 48000.0, double seconds = 1.6) {
    AudioData audio;
    audio.sampleRate = sr;
    const size_t frames = static_cast<size_t>(sr * seconds);
    audio.channels.assign(2, std::vector<float>(frames, 0.0f));
    const double f0 = midiToHz(midi);
    constexpr double modeHz = 1777.0;
    for (size_t i = 0; i < frames; ++i) {
        const double t = double(i) / sr;
        const double attack = 1.0 - std::exp(-t / 0.0035);
        double string = 0.0;
        for (int h = 1; h <= 18; ++h) {
            const double fh = h * f0 * std::sqrt((1.0 + 0.00035 * h * h) / 1.00035);
            const double amp = 0.34 * std::exp(-0.18 * h) * std::exp(-t / (0.75 / std::sqrt(double(h))));
            string += amp * std::sin(kTwoPi * fh * t + 0.13 * h);
        }
        const double bodyEnvelope = 0.085 * std::exp(-t / 2.4);
        const double bodyL = bodyEnvelope * std::sin(kTwoPi * modeHz * t + 0.12);
        const double bodyR = bodyEnvelope * 0.72 * std::sin(kTwoPi * modeHz * t + 0.67);
        audio.channels[0][i] = float(attack * (string + bodyL));
        audio.channels[1][i] = float(attack * (0.82 * string + bodyR));
    }
    return audio;
}

bool check(bool condition, const char* message) {
    if (!condition) std::cerr << "Stage13CoreSmoke: " << message << '\n';
    return condition;
}
}

int main() {
    bool ok = true;
    std::string error;

    // New soundboard mode fields survive profile persistence.
    auto profile = makeDefaultPiano();
    profile.body.clear();
    BodyMode measuredMode;
    measuredMode.hz = 1777.0f; measuredMode.q = 74.0f; measuredMode.gain = 0.22f;
    measuredMode.pan = 0.36f; measuredMode.stereoPhase = 0.48f;
    measuredMode.confidence = 0.82f; measuredMode.source = 1;
    profile.body.push_back(measuredMode);
    InstrumentProfile restored;
    ok &= check(InstrumentProfile::deserialize(profile.serialize(), restored, error), "profile v5+ body-mode round trip failed");
    if (!restored.body.empty()) {
        ok &= check(std::abs(restored.body[0].q - 74.0f) < 0.01f, "modal Q was not preserved");
        ok &= check(std::abs(restored.body[0].pan - 0.36f) < 0.01f, "modal pan was not preserved");
        ok &= check(std::abs(restored.body[0].stereoPhase - 0.48f) < 0.01f, "modal phase was not preserved");
        ok &= check(restored.body[0].source == 1, "modal source provenance was not preserved");
    }

    // Legacy three-value body modes retain their old alternating stereo layout.
    std::string encoded = profile.serialize();
    const auto newline = encoded.find('\n');
    std::string payload = encoded.substr(newline + 1);
    const auto key = payload.find("\"body\":");
    if (key == std::string::npos) {
        ok &= check(false, "could not locate legacy body field");
    } else {
        const auto open = payload.find('[', key);
        int depth = 0; size_t close = open;
        for (; close < payload.size(); ++close) {
            if (payload[close] == '[') ++depth;
            else if (payload[close] == ']' && --depth == 0) break;
        }
        payload.replace(open, close - open + 1, "[[900,22,0.12]]");
        const std::string legacy = "SFIMPROFILE " + std::to_string(crc32(payload)) + "\n" + payload;
        InstrumentProfile legacyProfile;
        ok &= check(InstrumentProfile::deserialize(legacy, legacyProfile, error), "legacy three-value body mode failed to load");
        if (!legacyProfile.body.empty())
            ok &= check(legacyProfile.body[0].pan < 0.0f, "legacy body mode did not retain fallback panning");
    }

    // First-order allpass must reproduce the requested relative phase at the mode centre.
    ModalAllpass allpass;
    constexpr double targetPhase = 0.48;
    allpass.configure(1777.0, -targetPhase, 48000.0);
    ok &= check(allpass.enabled, "modal allpass did not enable for a realizable phase");
    if (allpass.enabled) {
        const double actual = ModalAllpass::responsePhase(allpass.a, kTwoPi * 1777.0 / 48000.0);
        ok &= check(std::abs(std::remainder(actual + targetPhase, kTwoPi)) < 0.21,
                    "modal allpass phase error exceeded tolerance");
    }

    // New modal radiation grids survive dataset serialization; legacy datasets
    // with only the original residual grid remain valid because the added arrays are optional.
    InstrumentDataset modalDataset;
    modalDataset.instrumentName = "Stage13 modal dataset";
    MeasuredSampleRecord modalRecord;
    modalRecord.sourceFile = "modal-take.wav"; modalRecord.midi = 60;
    modalRecord.velocityLow = 90; modalRecord.velocityHigh = 110;
    modalRecord.sampleRate = 48000; modalRecord.channels = 2; modalRecord.frames = 48000;
    modalRecord.velocity = 0.78f; modalRecord.f0 = 261.6f; modalRecord.confidence = 0.9f;
    modalRecord.partialCount = 1; modalRecord.partials.resize(1);
    modalRecord.bodyResidualGrid.assign(kBodyGridSize, 0.0f);
    modalRecord.bodyLeftResidualGrid.assign(kBodyGridSize, 0.0f);
    modalRecord.bodyRightResidualGrid.assign(kBodyGridSize, 0.0f);
    modalRecord.bodyStereoPhaseGrid.assign(kBodyGridSize, 0.0f);
    modalRecord.bodyResidualGrid[220] = 0.08f;
    modalRecord.bodyLeftResidualGrid[220] = 0.08f;
    modalRecord.bodyRightResidualGrid[220] = 0.05f;
    modalRecord.bodyStereoPhaseGrid[220] = 0.48f;
    modalDataset.notes.push_back(modalRecord);
    InstrumentDataset modalRestored;
    ok &= check(InstrumentDataset::deserialize(modalDataset.serialize(), modalRestored, error),
                "extended stereo modal dataset round trip failed");
    if (!modalRestored.notes.empty())
        ok &= check(modalRestored.notes[0].bodyStereoPhaseGrid.size() == kBodyGridSize
                    && std::abs(modalRestored.notes[0].bodyStereoPhaseGrid[220] - 0.48f) < 0.001f,
                    "stereo modal phase dataset data was not preserved");

    // Stage 12 datasets did not carry the three stereo modal extension arrays.
    // Their absence must remain a valid legacy representation.
    InstrumentDataset legacyDataset;
    legacyDataset.instrumentName = "Stage12 legacy modal dataset";
    MeasuredSampleRecord legacyRecord;
    legacyRecord.sourceFile = "legacy-mono.wav"; legacyRecord.midi = 60;
    legacyRecord.velocityLow = 90; legacyRecord.velocityHigh = 100;
    legacyRecord.sampleRate = 48000; legacyRecord.channels = 1; legacyRecord.frames = 48000;
    legacyRecord.velocity = 0.75f; legacyRecord.f0 = 261.6f; legacyRecord.confidence = 0.8f;
    legacyRecord.partialCount = 1; legacyRecord.partials.resize(1);
    legacyRecord.bodyResidualGrid.assign(160, 0.0f);
    legacyDataset.notes.push_back(legacyRecord);
    std::string legacyDatasetText = legacyDataset.serialize();
    for (const char* field : {"bodyLeftResidualGrid", "bodyRightResidualGrid", "bodyStereoPhaseGrid"}) {
        const std::string token = std::string("\"") + field + "\":[]";
        const auto pos = legacyDatasetText.find(token);
        if (pos != std::string::npos) {
            size_t first = pos, last = pos + token.size();
            if (first > 0 && legacyDatasetText[first - 1] == ',') --first;
            else if (last < legacyDatasetText.size() && legacyDatasetText[last] == ',') ++last;
            legacyDatasetText.erase(first, last - first);
        }
    }
    InstrumentDataset legacyDatasetRestored;
    ok &= check(InstrumentDataset::deserialize(legacyDatasetText, legacyDatasetRestored, error),
                "Stage 12 dataset without stereo modal fields failed to load");

    // Modal radiation pan is applied in the actual body-synthesis path.
    ModalBank leftOnly;
    BodyMode leftMode; leftMode.hz = 900.0f; leftMode.q = 30.0f; leftMode.gain = 0.4f; leftMode.pan = 0.0f;
    leftMode.source = 1; leftOnly.configure({leftMode}, 48000.0);
    std::array<double, 256> modalInput{}, modalLeft{}, modalRight{};
    for (size_t i = 0; i < modalInput.size(); ++i)
        modalInput[i] = std::sin(kTwoPi * 900.0 * double(i) / 48000.0);
    leftOnly.process(modalInput.data(), modalLeft.data(), modalRight.data(), int(modalInput.size()), 1.0);
    double leftEnergy = 0.0, rightEnergy = 0.0;
    for (size_t i = 0; i < modalInput.size(); ++i) {
        leftEnergy += modalLeft[i] * modalLeft[i]; rightEnergy += modalRight[i] * modalRight[i];
    }
    ok &= check(leftEnergy > 1.0e-4 && rightEnergy < 1.0e-16,
                "soundboard modal pan was not applied to the output bus");

    // The analyzer emits the higher-resolution modal grid and retains stereo magnitude/phase.
    auto audio = syntheticPiano(60);
    SampleRef ref; ref.path = "synthetic-stereo-piano.wav"; ref.midi = 60; ref.loVel = ref.hiVel = 100;
    SampleAnalysis analysis;
    AnalysisSettings settings; settings.automaticCalibration = false;
    ok &= check(analyzeNote(audio, ref, settings, analysis, error), "stereo synthetic note analysis failed");
    ok &= check(analysis.residualGrid.size() == kBodyGridSize, "high-resolution residual grid size mismatch");
    ok &= check(analysis.residualLeftGrid.size() == kBodyGridSize
                && analysis.residualRightGrid.size() == kBodyGridSize
                && analysis.residualStereoPhaseGrid.size() == kBodyGridSize,
                "stereo modal residual grids missing");
    const size_t modeBin = static_cast<size_t>(std::lround(48.0 * std::log2(1777.0 / 50.0)));
    if (modeBin < analysis.residualLeftGrid.size()) {
        ok &= check(analysis.residualLeftGrid[modeBin] > 0.001f, "left modal residual not detected");
        ok &= check(analysis.residualRightGrid[modeBin] > 0.001f, "right modal residual not detected");
        ok &= check(std::abs(analysis.residualStereoPhaseGrid[modeBin]) > 0.05f,
                    "stereo modal phase was not captured");
    }

    // A persistent off-harmonic mode across keys becomes a Q/pan/phase-aware profile mode.
    std::vector<SampleRef> samples;
    for (int midi = 44; midi <= 60; ++midi) {
        SampleRef sample;
        sample.path = "synthetic-key-" + std::to_string(midi) + ".wav";
        sample.midi = midi; sample.loVel = sample.hiVel = 100;
        samples.push_back(sample);
    }
    MeasurementJob job;
    AnalysisSettings jobSettings; jobSettings.threads = 1; jobSettings.automaticCalibration = false;
    jobSettings.maxSeconds = 2.0; jobSettings.maxPartials = 48;
    const AudioLoader loader = [](const std::string& path, AudioData& out, std::string&) {
        const auto dash = path.find_last_of('-');
        const auto dot = path.find_last_of('.');
        if (dash == std::string::npos || dot == std::string::npos || dot <= dash) return false;
        const int midi = std::stoi(path.substr(dash + 1, dot - dash - 1));
        out = syntheticPiano(midi);
        return true;
    };
    ok &= check(job.start(samples, jobSettings, "Stage13 synthetic modal calibration", loader), "measurement job did not start");
    job.wait();
    InstrumentProfile measured;
    ok &= check(job.failedCount() == 0, "synthetic multi-key measurement had failed files");
    ok &= check(job.result(measured), "synthetic multi-key profile was not assembled");
    bool found = false;
    for (const auto& mode : measured.body) {
        if (std::abs(mode.hz - 1777.0f) / 1777.0f < 0.03f) {
            found = true;
            ok &= check(mode.q >= 3.0f && mode.q <= 500.0f, "estimated modal Q outside supported range");
            ok &= check(mode.pan >= 0.0f && mode.pan <= 1.0f, "stereo modal pan was not estimated");
            ok &= check(mode.source == 1, "estimated modal provenance missing");
            ok &= check(std::abs(mode.stereoPhase) > 0.08f, "estimated modal stereo phase is missing");
            break;
        }
    }
    ok &= check(found, "persistent 1777 Hz soundboard mode was not identified across keys");

    if (!ok) return 1;
    std::cout << "Stage13CoreSmoke: modal profile compatibility, stereo phase, high-resolution residual and cross-key mode fit passed\n";
    return 0;
}
