#include "TestFramework.h"
#include "DSP/HammerModel.h"
#include "DSP/CoupledStrings.h"
#include "DSP/PartialKernel.h"
#include "DSP/Waveguide.h"
#include "Effects/FdnReverb.h"
#include "MeasurementEngine/Spectral.h"
#include <cstring>
#include <memory>

using namespace sfim;

static void fill(PartialState& s) {
    std::memset(&s, 0, sizeof s);
    Rng r(5);
    for (int i = 0; i < kMaxLanes; ++i) {
        const double w = 0.01 + 2.0 * r.uniform();
        s.c[i] = 1; s.rc[i] = float(std::cos(w)); s.rs[i] = float(std::sin(w));
        s.e1[i] = 0.005f; s.e2[i] = 0.002f; s.e3[i] = 0.001f; s.d1[i] = 0.9999f; s.d2[i] = 0.99995f; s.d3[i] = 0.99999f; s.gl[i] = 1; s.gr[i] = 0.5f;
    }
}

TEST(DSP, KernelScalarAndAvx2Agree) {
    const KernelFn best = selectKernel(true);
    if (best == renderPartialsScalar) { std::printf("  (AVX2 unavailable: skipped comparison)\n"); return; }
    auto a = std::make_unique<PartialState>(), b = std::make_unique<PartialState>();
    fill(*a); fill(*b);
    alignas(32) static float al[kChunk * kSimd], ar[kChunk * kSimd], bl[kChunk * kSimd], br[kChunk * kSimd];
    double worst = 0;
    for (int block = 0; block < 100; ++block) {
        std::memset(al, 0, sizeof al); std::memset(ar, 0, sizeof ar); std::memset(bl, 0, sizeof bl); std::memset(br, 0, sizeof br);
        renderPartialsScalar(*a, kMaxLanes, al, ar, kChunk);
        best(*b, kMaxLanes, bl, br, kChunk);
        for (int i = 0; i < kChunk * kSimd; ++i) worst = std::max(worst, double(std::abs(al[i] - bl[i])));
    }
    CHECK(worst < 2e-4);
}

TEST(DSP, PhasorStaysStable) {
    auto s = std::make_unique<PartialState>();
    fill(*s);
    for (int i = 0; i < kMaxLanes; ++i) s->d1[i] = s->d2[i] = s->d3[i] = 1.0f;
    alignas(32) static float l[kChunk * kSimd], r[kChunk * kSimd];
    const KernelFn k = selectKernel(true);
    for (int block = 0; block < 40000; ++block) k(*s, kMaxLanes, l, r, kChunk); // ~53 s at 48 kHz
    for (int i = 0; i < kMaxLanes; ++i) CHECK_NEAR(std::hypot(s->c[i], s->s[i]), 1.0, 1e-3);
}

TEST(DSP, FftFindsSine) {
    std::vector<std::complex<double>> x(1024);
    for (size_t i = 0; i < x.size(); ++i) x[i] = std::sin(kTwoPi * 37.0 * double(i) / 1024.0);
    fft(x);
    size_t best = 1;
    for (size_t i = 1; i < 512; ++i) if (std::abs(x[i]) > std::abs(x[best])) best = i;
    CHECK(best == 37);
    CHECK_NEAR(std::abs(x[37]), 512.0, 1e-6);
}

TEST(DSP, PhaseRefinementRecoversOffBinFrequency) {
    constexpr double sr = 48000.0, truth = 440.371;
    std::vector<float> x(48000);
    for (size_t i = 0; i < x.size(); ++i)
        x[i] = float(0.72 * std::sin(kTwoPi * truth * double(i) / sr + 0.31)
                   + 0.03 * std::sin(kTwoPi * 1120.0 * double(i) / sr));
    const double refined = refineFrequencyPhase(x, 0, 16384, 440.2, sr, 4096);
    CHECK_NEAR(refined, truth, 0.015);
}

TEST(DSP, VqtPeaksAtTone) {
    std::vector<float> x(48000);
    for (size_t i = 0; i < x.size(); ++i) x[i] = float(0.5 * std::sin(kTwoPi * 440.0 * double(i) / 48000.0));
    for (const int bpo : {36, 48}) {
        const auto v = vqt(x, 48000, 0, 110, 3520, bpo, 0.0, 0.1, 4);
        CHECK(v.frames.size() == 4);
        size_t best = 0;
        for (size_t i = 0; i < v.hz.size(); ++i) if (v.frames[2][i] > v.frames[2][best]) best = i;
        CHECK_NEAR(1200 * std::log2(v.hz[best] / 440.0), 0, 1200.0 / bpo);
        CHECK_NEAR(v.frames[2][best], 0.5, 0.05);
    }
}

TEST(DSP, HpssSeparatesClickFromTone) {
    std::vector<float> x(48000);
    for (size_t i = 0; i < x.size(); ++i) x[i] = float(0.3 * std::sin(kTwoPi * 1000.0 * double(i) / 48000.0));
    x[24000] = 1.0f;
    const auto s = stft(x, 0, x.size(), 1024, 256, 48000);
    Spectrogram h, p;
    hpss(s, h, p);
    const int tone = 21, clickFrame = 24000 / 256;
    CHECK(h.at(20, tone) > 5 * p.at(20, tone));
    CHECK(p.at(clickFrame, 200) > 5 * h.at(clickFrame, 200));
}

TEST(DSP, WaveguidePitchAndStability) {
    WaveguideString w;
    w.prepare(220.0, 48000, 5.0, 0.05);
    std::vector<float> y(48000);
    for (size_t i = 0; i < y.size(); ++i) y[i] = float(w.process(i == 0 ? 1.0 : 0.0));
    double best = 0, bestHz = 0;
    for (double hz = 210; hz <= 230; hz += 0.05) {
        const double a = std::abs(probe(y, 0, 40000, hz, 48000));
        if (a > best) { best = a; bestHz = hz; }
    }
    CHECK_NEAR(1200 * std::log2(bestHz / 220.0), 0, 6);
    double late = 0;
    for (size_t i = 40000; i < y.size(); ++i) late = std::max(late, double(std::abs(y[i])));
    CHECK(late < 1.0);
}


TEST(DSP, WaveguideDamperGainChangesAreSmoothed) {
    WaveguideString smooth, reference;
    smooth.prepare(220.0, 48000.0, 5.0, 0.05);
    reference.prepare(220.0, 48000.0, 5.0, 0.05);
    double lastSmooth = 0.0, lastReference = 0.0;
    for (int i = 0; i < 12000; ++i) {
        const double impulse = i == 0 ? 1.0 : 0.0;
        lastSmooth = smooth.process(impulse);
        lastReference = reference.process(impulse);
    }
    smooth.setT60(0.08);
    reference.setT60(5.0);
    double earlyDifference = 0.0, lateDifference = 0.0;
    for (int i = 0; i < 12000; ++i) {
        const double a = smooth.process(0.0);
        const double b = reference.process(0.0);
        if (i < 32) earlyDifference = std::max(earlyDifference, std::abs(a - b));
        if (i > 6000) lateDifference = std::max(lateDifference, std::abs(a - b));
    }
    CHECK(std::isfinite(lastSmooth) && std::isfinite(lastReference));
    CHECK(earlyDifference < 0.02);
    CHECK(lateDifference > earlyDifference);
}

TEST(DSP, FdnEnergyDecays) {
    FdnReverb r;
    r.prepare(48000);
    r.set(1.0, 0.3);
    std::vector<double> l(48000 * 4, 0.0), rr(48000 * 4, 0.0);
    l[0] = rr[0] = 1.0;
    r.process(l.data(), rr.data(), int(l.size()), 1.0);
    const auto energy = [&](size_t a, size_t b) { double e = 0; for (size_t i = a; i < b; ++i) e += l[i] * l[i]; return e; };
    CHECK(energy(1000, 24000) > 100 * energy(96000, 120000));
    CHECK(energy(168000, 192000) < 1e-8);
}

TEST(DSP, HarderHammerIsBrighter) {
    HammerPulse soft, hard;
    soft.simulate(60, 0.15);
    hard.simulate(60, 1.0);
    CHECK(hard.contactSeconds() < soft.contactSeconds());
    CHECK(hard.response(2500) > soft.response(2500));
    CHECK_NEAR(hard.response(0), 1.0, 1e-9);
    CHECK(soft.forceImpulse() > 0.0 && hard.forceImpulse() > 0.0);
    CHECK(hard.maximumForce() > soft.maximumForce());
    for (const double hz : {55.0, 110.0, 440.0, 1760.0, 8000.0}) {
        CHECK(std::isfinite(soft.response(hz)) && soft.response(hz) >= 0.0);
        CHECK(std::isfinite(hard.response(hz)) && hard.response(hz) >= 0.0);
    }
}

TEST(DSP, CoupledStringsReduceToIndependentStringsAtZeroCoupling) {
    const auto modes = CoupledStringModes::solve(440.0, 3, 1.2, 0.0);
    CHECK(modes.count == 3);
    CHECK_NEAR(modes.frequency[0], 440.0 * std::pow(2.0, -1.2 / 1200.0), 1e-8);
    CHECK_NEAR(modes.frequency[1], 440.0, 1e-8);
    CHECK_NEAR(modes.frequency[2], 440.0 * std::pow(2.0, 1.2 / 1200.0), 1e-8);
    CHECK_NEAR(modes.weight[0] + modes.weight[1] + modes.weight[2], 1.0, 1e-12);
    CHECK_NEAR(modes.weight[0], 1.0 / 3.0, 1e-8);
}

TEST(DSP, BridgeCouplingCreatesStableNormalModes) {
    const auto uncoupled = CoupledStringModes::solve(220.0, 3, 0.0, 0.0);
    const auto coupled = CoupledStringModes::solve(220.0, 3, 0.0, 0.001);
    CHECK(coupled.frequency[0] <= coupled.frequency[1]);
    CHECK(coupled.frequency[1] <= coupled.frequency[2]);
    CHECK_NEAR(coupled.frequency[0], 220.0, 1e-8);
    CHECK(coupled.frequency[1] > uncoupled.frequency[1]);
    CHECK(coupled.frequency[2] >= coupled.frequency[1] - 1e-8);
    CHECK_NEAR(coupled.weight[0] + coupled.weight[1] + coupled.weight[2], 1.0, 1e-12);
    CHECK(coupled.weight[0] > 0.999999);
    CHECK(coupled.weight[1] < 1e-6 && coupled.weight[2] < 1e-6);
}

TEST(DSP, DetunedBridgeModesRedistributeRadiatedEnergy) {
    const auto a = CoupledStringModes::solve(440.0, 3, 1.0, 0.0);
    const auto b = CoupledStringModes::solve(440.0, 3, 1.0, 0.001);
    const double commonA = a.weight[0];
    const double commonB = b.weight[0];
    const double residualB = b.weight[1] + b.weight[2];
    CHECK(std::isfinite(b.frequency[0]) && std::isfinite(b.frequency[2]));
    CHECK_NEAR(b.weight[0] + b.weight[1] + b.weight[2], 1.0, 1e-12);
    CHECK(commonB > commonA); // the bridge favours the in-phase collective mode
    CHECK(residualB < 2.0 / 3.0);
}
