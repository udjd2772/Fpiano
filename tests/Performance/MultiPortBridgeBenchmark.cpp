#include "DSP/MultiPortBridgeBank.h"
#include "Core/Common.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <vector>

using namespace sfim;

int main() {
    constexpr int ports = 8;
    constexpr int modes = 24;
    constexpr int block = 256;
    constexpr int warmup = 16;
    constexpr int iterations = 240;
    CoupledBridgeModel model;
    model.source = 1;
    model.portCount = ports;
    for (int p = 0; p < ports; ++p)
        model.ports.push_back({"P" + std::to_string(p), float(p) * 0.04f, float((p % 3) - 1) * 0.06f, 0.0f});
    for (int m = 0; m < modes; ++m) {
        CoupledBridgeMode mode;
        mode.hz = 180.0f + float(m) * 155.0f;
        mode.q = 18.0f + float(m % 7) * 6.0f;
        mode.effectiveMassKg = 0.08f + float(m) * 0.012f;
        const double omega = 2.0 * kPi * mode.hz;
        mode.dampingNsPerM = float(double(mode.effectiveMassKg) * omega / mode.q);
        mode.stiffnessNPerM = float(double(mode.effectiveMassKg) * omega * omega);
        float peak = 0.0f;
        for (int p = 0; p < ports; ++p) {
            mode.participation[size_t(p)] = std::sin(float((m + 1) * (p + 1)) * 0.37f);
            peak = std::max(peak, std::abs(mode.participation[size_t(p)]));
        }
        for (int p = 0; p < ports; ++p) mode.participation[size_t(p)] /= peak;
        model.modes.push_back(mode);
    }

    MultiPortBridgeBank bank;
    bank.configure(model, 48000.0);
    if (!bank.configured()) { std::cerr << "multi-port benchmark model could not be configured\n"; return 1; }
    std::array<std::array<double, block>, ports> input{}, output{};
    std::array<const double*, ports> inputPointers{};
    std::array<double*, ports> outputPointers{};
    for (int p = 0; p < ports; ++p) {
        inputPointers[size_t(p)] = input[size_t(p)].data();
        outputPointers[size_t(p)] = output[size_t(p)].data();
        for (int i = 0; i < block; ++i)
            input[size_t(p)][size_t(i)] = 0.025 * std::sin(kTwoPi * (220.0 + p * 31.0) * i / 48000.0);
    }
    for (int i = 0; i < warmup; ++i)
        bank.process(inputPointers.data(), outputPointers.data(), block);

    std::vector<double> times;
    times.reserve(iterations);
    for (int i = 0; i < iterations; ++i) {
        const auto start = std::chrono::steady_clock::now();
        bank.process(inputPointers.data(), outputPointers.data(), block);
        const auto end = std::chrono::steady_clock::now();
        times.push_back(std::chrono::duration<double, std::micro>(end - start).count());
    }
    std::sort(times.begin(), times.end());
    double sum = 0.0;
    for (double value : times) sum += value;
    const double mean = sum / double(times.size());
    const double p95 = times[size_t(0.95 * double(times.size() - 1))];
    const double maxValue = times.back();
    for (const auto& port : output)
        for (double value : port)
            if (!std::isfinite(value)) { std::cerr << "non-finite benchmark output\n"; return 1; }
    std::cout << "multiport bridge 8x24 / 256 / 48kHz: mean " << mean
              << " us, p95 " << p95 << " us, max " << maxValue << " us\n";
    return mean < 20000.0 && p95 < 40000.0 && maxValue < 100000.0 ? 0 : 1;
}
