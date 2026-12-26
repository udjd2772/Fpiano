#include "DSP/BridgeMobilityBank.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <numeric>
#include <vector>

using namespace sfim;

int main() {
    constexpr int channels = 16;
    constexpr int blockSize = 256;
    constexpr int blocks = 400;
    constexpr double sampleRate = 48000.0;

    BridgeModel model;
    model.source = 2;
    model.mix = 0.18f;
    model.confidence = 0.9f;
    model.modes.reserve(24);
    double weightSum = 0.0;
    for (int i = 0; i < 24; ++i) {
        const double fraction = double(i) / 23.0;
        BridgeMode mode;
        mode.hz = float(75.0 * std::pow(8000.0 / 75.0, fraction));
        mode.q = float(12.0 + 70.0 * fraction);
        mode.relativeWeight = float(1.0 / 24.0);
        mode.confidence = 0.9f;
        model.modes.push_back(mode);
        weightSum += mode.relativeWeight;
    }
    if (std::abs(weightSum - 1.0) > 1.0e-5) return 1;

    std::array<BridgeMobilityBank, channels> banks{};
    for (auto& bank : banks) bank.configure(model, sampleRate);

    std::array<std::array<double, blockSize>, channels> input{}, output{};
    for (int ch = 0; ch < channels; ++ch) {
        for (int i = 0; i < blockSize; ++i) {
            const double n = double(i);
            input[size_t(ch)][size_t(i)] = 0.18 * std::sin(2.0 * 3.141592653589793 * (110.0 + ch * 31.0) * n / sampleRate)
                                         + 0.06 * std::sin(2.0 * 3.141592653589793 * (1700.0 + ch * 13.0) * n / sampleRate);
        }
    }

    std::vector<double> elapsedUs;
    elapsedUs.reserve(blocks);
    double checksum = 0.0;
    for (int block = 0; block < blocks; ++block) {
        const auto begin = std::chrono::steady_clock::now();
        for (int ch = 0; ch < channels; ++ch)
            banks[size_t(ch)].process(input[size_t(ch)].data(), output[size_t(ch)].data(), blockSize);
        const auto end = std::chrono::steady_clock::now();
        elapsedUs.push_back(std::chrono::duration<double, std::micro>(end - begin).count());
        for (int ch = 0; ch < channels; ++ch)
            checksum += output[size_t(ch)][size_t(block % blockSize)];
    }

    std::sort(elapsedUs.begin(), elapsedUs.end());
    const double mean = std::accumulate(elapsedUs.begin(), elapsedUs.end(), 0.0) / double(elapsedUs.size());
    const double p95 = elapsedUs[size_t(std::floor(0.95 * double(elapsedUs.size() - 1)))];
    const double maximum = elapsedUs.back();
    if (!std::isfinite(checksum) || !std::isfinite(mean) || !std::isfinite(p95) || !std::isfinite(maximum)) return 2;

    std::cout << "BridgeMobilityBank 16ch x 24 modes, 256 samples @ 48kHz, " << blocks << " blocks\n"
              << "mean=" << mean << " us p95=" << p95 << " us max=" << maximum
              << " us checksum=" << checksum << '\n';
    return 0;
}
