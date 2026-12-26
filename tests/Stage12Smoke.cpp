#include "Core/Sha256.h"
#include "MeasurementEngine/InstrumentDataset.h"
#include "MeasurementEngine/TakeAlignment.h"
#include <cmath>
#include <filesystem>
#include <iostream>

using namespace sfim;

int main() {
    const auto fail = [](const char* message) { std::cerr << "Stage12CoreSmoke: " << message << '\n'; return 1; };
    if (Sha256::digest("abc") != "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")
        return fail("SHA-256 known vector failed");

    InstrumentDataset a;
    a.instrumentName = "Stage12 smoke";
    a.createdUnixMs = 1700000000000ull;
    MeasuredSampleRecord r;
    r.sourceFile = "take-a.wav"; r.sourceSha256 = Sha256::digest("take-a"); r.sourceSizeBytes = 6;
    r.midi = 60; r.velocityLow = 80; r.velocityHigh = 110; r.roundRobin = 0;
    r.sampleRate = 48000; r.channels = 1; r.frames = 96000; r.velocity = 0.75f;
    r.f0 = 261.62f; r.inharmonicity = 0.0004f; r.confidence = 0.9f;
    r.partialCount = 1; r.partials.resize(1); r.partials[0].amp = 0.5f;
    a.notes.push_back(r);

    InstrumentDataset b = a;
    b.notes[0].sourceSha256 = Sha256::digest("take-b");
    b.notes[0].sourceFile = "take-b.wav";
    b.notes[0].f0 = 261.70f;
    DatasetMergeReport merge;
    std::string error;
    if (!a.mergeFrom(b, merge, error)) return fail("dataset merge failed");
    if (a.notes.size() != 2 || merge.repeatedTakesKept != 1) return fail("repeated take was not retained");
    const auto stats = a.repeatTakeStatistics();
    if (stats.size() != 1 || stats[0].takeCount != 2 || stats[0].f0StdCents <= 0.0f)
        return fail("repeat-take uncertainty summary failed");

    InstrumentDataset restored;
    if (!InstrumentDataset::deserialize(a.serialize(), restored, error)) return fail("dataset round trip failed");
    if (restored.notes.size() != 2 || restored.notes[1].sourceSha256 != b.notes[0].sourceSha256)
        return fail("asset provenance was not preserved");

    constexpr double sr = 48000.0;
    constexpr size_t frames = size_t(sr * 1.5), delay = size_t(sr * 0.014);
    AudioData ref, take; ref.sampleRate = take.sampleRate = sr;
    ref.channels = {std::vector<float>(frames)}; take.channels = {std::vector<float>(frames)};
    for (size_t i = 0; i < frames - delay; ++i) {
        const double t = double(i) / sr;
        const double env = (1.0 - std::exp(-t / 0.006)) * std::exp(-t / 0.7)
                         * (0.6 + 0.3 * std::sin(2.0 * 3.141592653589793 * 2.8 * t));
        const float x = float(env * std::sin(2.0 * 3.141592653589793 * 330.0 * t));
        ref.channels[0][i] = x;
        take.channels[0][i + delay] = x;
    }
    const auto alignment = alignRepeatedTakes(ref, take, 60.0, 0.2);
    if (!alignment.valid || std::abs(double(alignment.lagFrames) / sr * 1000.0 - 14.0) > 2.0)
        return fail("repeated-take alignment failed");

    std::cout << "Stage12CoreSmoke: SHA-256, dataset merge/provenance, repeat statistics and take alignment passed\n";
    return 0;
}
