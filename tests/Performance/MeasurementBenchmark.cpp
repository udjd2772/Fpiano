// Offline analyzer benchmark on a deterministic, known harmonic recording.
#include "MeasurementEngine/Analyzer.h"
#include "Core/Common.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <vector>

using namespace sfim;

int main(int argc, char** argv) {
    const bool quick = argc > 1 && std::string(argv[1]) == "--quick";
    constexpr double sr = 48000.0, f0 = 440.0, stiffness = 0.00035;
    constexpr double seconds = 2.5;
    AudioData audio;
    audio.sampleRate = sr;
    audio.channels.emplace_back(size_t(sr * seconds), 0.0f);
    for (size_t i = 0; i < audio.channels[0].size(); ++i) {
        const double t = double(i) / sr;
        const double env = (1.0 - std::exp(-t / 0.004)) * std::exp(-6.90775527898 * t / 3.5);
        double sample = 0.0;
        for (int h = 1; h <= 32; ++h) {
            const double partial = h * f0 * std::sqrt((1.0 + stiffness * h * h) / (1.0 + stiffness));
            sample += (0.55 / std::pow(double(h), 1.12)) * std::sin(kTwoPi * partial * t + 0.13 * h);
        }
        audio.channels[0][i] = float(0.22 * env * sample);
    }

    SampleRef ref;
    ref.path = "synthetic-measurement-benchmark";
    ref.midi = 69;
    ref.loVel = ref.hiVel = 96;
    AnalysisSettings settings;
    settings.maxSeconds = seconds;
    settings.maxPartials = 48;

    const int warmup = quick ? 1 : 3;
    const int repeats = quick ? 3 : 15;
    for (int i = 0; i < warmup; ++i) {
        SampleAnalysis result;
        std::string error;
        if (!analyzeNote(audio, ref, settings, result, error)) {
            std::fprintf(stderr, "warm-up analysis failed: %s\n", error.c_str());
            return 2;
        }
    }

    std::vector<double> times;
    times.reserve(size_t(repeats));
    double tuningError = 0.0;
    for (int i = 0; i < repeats; ++i) {
        SampleAnalysis result;
        std::string error;
        const auto begin = std::chrono::steady_clock::now();
        if (!analyzeNote(audio, ref, settings, result, error)) {
            std::fprintf(stderr, "analysis failed: %s\n", error.c_str());
            return 2;
        }
        const auto end = std::chrono::steady_clock::now();
        times.push_back(std::chrono::duration<double, std::milli>(end - begin).count());
        tuningError += std::abs(double(result.report.tuningCents));
    }
    std::sort(times.begin(), times.end());
    const double mean = std::accumulate(times.begin(), times.end(), 0.0) / double(times.size());
    const double p95 = times[std::min(times.size() - 1, size_t(std::ceil(0.95 * times.size())) - 1)];
    std::printf("measurement benchmark: %.2f s synthetic, 32 partials, %d repeats\n", seconds, repeats);
    std::printf("mean_ms=%.3f p95_ms=%.3f notes_per_second=%.2f mean_abs_tuning_cents=%.5f\n",
                mean, p95, 1000.0 / mean, tuningError / double(repeats));
    return 0;
}
