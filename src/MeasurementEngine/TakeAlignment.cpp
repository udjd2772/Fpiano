#include "MeasurementEngine/TakeAlignment.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace sfim {
namespace {
std::vector<double> energyEnvelope(const AudioData& audio, size_t hop) {
    std::vector<double> out;
    if (audio.channels.empty() || hop == 0) return out;
    const size_t frames = audio.frames();
    out.reserve((frames + hop - 1) / hop);
    for (size_t begin = 0; begin < frames; begin += hop) {
        const size_t end = std::min(frames, begin + hop);
        double sum = 0.0;
        size_t count = 0;
        for (const auto& channel : audio.channels) {
            const size_t n = std::min(end, channel.size());
            for (size_t i = begin; i < n; ++i) {
                const double x = std::isfinite(channel[i]) ? double(channel[i]) : 0.0;
                sum += x * x; ++count;
            }
        }
        out.push_back(count ? std::sqrt(sum / double(count)) : 0.0);
    }
    return out;
}
struct Correlation { double value = -2.0; size_t overlap = 0; };
Correlation correlate(const std::vector<double>& a, const std::vector<double>& b, int lag) {
    const size_t aStart = lag < 0 ? size_t(-lag) : 0;
    const size_t bStart = lag > 0 ? size_t(lag) : 0;
    if (aStart >= a.size() || bStart >= b.size()) return {};
    const size_t n = std::min(a.size() - aStart, b.size() - bStart);
    if (n < 80) return {};
    const size_t limit = std::min(n, size_t(1500)); // use onset/transient and early decay
    double ma = 0.0, mb = 0.0;
    for (size_t i = 0; i < limit; ++i) { ma += a[aStart+i]; mb += b[bStart+i]; }
    ma /= double(limit); mb /= double(limit);
    double aa = 0.0, bb = 0.0, ab = 0.0;
    for (size_t i = 0; i < limit; ++i) {
        const double x = a[aStart+i] - ma, y = b[bStart+i] - mb;
        aa += x*x; bb += y*y; ab += x*y;
    }
    if (aa <= 1.0e-18 || bb <= 1.0e-18) return {};
    return {std::clamp(ab / std::sqrt(aa * bb), -1.0, 1.0), n};
}
} // namespace

TakeAlignment alignRepeatedTakes(const AudioData& reference, const AudioData& take,
                                 double maxLagMilliseconds, double minimumCorrelation) {
    TakeAlignment result;
    if (!std::isfinite(reference.sampleRate) || !std::isfinite(take.sampleRate)
        || reference.sampleRate < 8000 || std::abs(reference.sampleRate - take.sampleRate) > 0.01
        || reference.channels.empty() || take.channels.empty() || reference.frames() == 0 || take.frames() == 0
        || !std::isfinite(maxLagMilliseconds) || maxLagMilliseconds < 0 || maxLagMilliseconds > 1000
        || !std::isfinite(minimumCorrelation) || minimumCorrelation < 0 || minimumCorrelation > 1)
        return result;
    const size_t hop = std::max<size_t>(1, size_t(std::llround(reference.sampleRate / 1000.0)));
    const auto a = energyEnvelope(reference, hop);
    const auto b = energyEnvelope(take, hop);
    if (a.size() < 100 || b.size() < 100) return result;
    const int maxLag = int(std::llround(maxLagMilliseconds));
    Correlation best;
    int bestLag = 0;
    for (int lag = -maxLag; lag <= maxLag; ++lag) {
        const auto c = correlate(a, b, lag);
        if (c.value > best.value) { best = c; bestLag = lag; }
    }
    if (best.value < minimumCorrelation) return result;
    result.valid = true;
    result.lagFrames = int64_t(bestLag) * int64_t(hop);
    result.referenceStartFrame = bestLag < 0 ? size_t(-bestLag) * hop : 0;
    result.takeStartFrame = bestLag > 0 ? size_t(bestLag) * hop : 0;
    result.overlapFrames = best.overlap * hop;
    result.envelopeCorrelation = best.value;
    result.confidence = std::clamp((best.value - minimumCorrelation) / (1.0 - minimumCorrelation), 0.0, 1.0);
    return result;
}

} // namespace sfim
