#include "TestHelpers.h"
#include "MeasurementEngine/Calibration.h"
#include <algorithm>
#include <chrono>
#include <cstdio>

using namespace test;

int main(int argc, char** argv) {
    const bool quick = argc > 1 && std::string(argv[1]) == "--quick";
    auto truth = knownInstrument();
    for (auto& note : truth.notes) for (int h = 0; h < note.partialCount; ++h) {
        auto& p = note.partials[size_t(h)];
        p.t60Fast = 0.10f + 0.006f * h;
        p.t60Mid = 0.90f + 0.02f * h;
        p.t60Slow = 5.0f + 0.08f * h;
        p.midMix = 0.20f;
        p.slowMix = 0.30f;
    }
    auto engine = std::make_unique<Engine>();
    Engine::Options options; options.workerThreads = 0;
    engine->prepare(options); makeDry(*engine);
    engine->setProfile(std::make_unique<InstrumentProfile>(truth));
    AudioData audio = toAudio(render(*engine, 5.0, 48000, {MidiEvent::noteOn(60, 100, 240)}), 48000);
    SampleRef ref; ref.midi = 60; ref.loVel = ref.hiVel = 100;
    SampleAnalysis measured; std::string error;
    if (!analyzeNote(audio, ref, {}, measured, error)) {
        std::fprintf(stderr, "analysis failed: %s\n", error.c_str());
        return 2;
    }
    for (int h = 0; h < measured.model.partialCount; ++h) {
        auto& p = measured.model.partials[size_t(h)];
        p.amp *= 0.72f; p.t60Fast *= 0.78f; p.t60Mid *= 1.28f; p.t60Slow *= 0.82f;
    }
    CalibrationSettings settings; settings.passes = 3; settings.maxCorrectionDb = 6.0f;
    const int repeats = quick ? 3 : 15;
    std::vector<double> times;
    int accepted = 0, partials = 0;
    for (int i = 0; i < repeats; ++i) {
        NoteModel output; CalibrationReport report;
        const auto begin = std::chrono::steady_clock::now();
        if (!calibrateNoteModel(audio, measured, settings, output, report, error)) {
            std::fprintf(stderr, "calibration failed: %s\n", error.c_str());
            return 3;
        }
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count());
        accepted += report.accepted ? 1 : 0;
        partials = std::max(partials, report.calibratedPartials);
    }
    std::sort(times.begin(), times.end());
    double mean = 0.0;
    for (double t : times) mean += t / times.size();
    const double p95 = times[std::min(times.size() - 1, size_t(std::ceil(0.95 * times.size())) - 1)];
    std::printf("auto-calibration benchmark: %d repeats, %d partials\n", repeats, measured.model.partialCount);
    std::printf("mean_ms=%.3f p95_ms=%.3f accepted=%d/%d refined_partials=%d\n", mean, p95, accepted, repeats, partials);
    return 0;
}
