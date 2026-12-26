#include "MeasurementEngine/Analyzer.h"
#include "MeasurementEngine/Spectral.h"
#include "Core/Common.h"
#include "DSP/CoupledStrings.h"
#include "DSP/StringPhysics.h"
#include <numeric>

namespace sfim {
namespace {

struct Line { double slope = 0, intercept = 0, sse = 1.0e300, r2 = 0; };

Line fitLine(const std::vector<double>& x, const std::vector<double>& y, size_t a, size_t b) {
    Line l;
    const double n = static_cast<double>(b - a);
    if (b - a < 3) return l;
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    for (size_t i = a; i < b; ++i) { sx += x[i]; sy += y[i]; sxx += x[i] * x[i]; sxy += x[i] * y[i]; }
    const double den = n * sxx - sx * sx;
    if (std::abs(den) < 1.0e-12) return l;
    l.slope = (n * sxy - sx * sy) / den;
    l.intercept = (sy - l.slope * sx) / n;
    double sse = 0, sst = 0;
    for (size_t i = a; i < b; ++i) {
        const double e = y[i] - (l.slope * x[i] + l.intercept);
        sse += e * e;
        sst += (y[i] - sy / n) * (y[i] - sy / n);
    }
    l.sse = sse;
    l.r2 = sst > 1.0e-9 ? std::max(0.0, 1.0 - sse / sst) : 1.0;
    return l;
}

size_t findOnset(const std::vector<float>& x) {
    float peak = 0;
    for (const float v : x) peak = std::max(peak, std::abs(v));
    if (peak < 1.0e-4f) return x.size();
    for (size_t i = 0; i < x.size(); ++i)
        if (std::abs(x[i]) > peak * 0.02f) return i;
    return x.size();
}

struct AnalysisSignal {
    std::vector<float> samples;
    size_t onset = 0;
    int selectedChannel = 0;
    float correlation = 0.0f;
    float pan = -1.0f;
    double panGain = 1.0;
    bool antiPhase = false;
};

/**
    Select a high-SNR source channel instead of blindly averaging channels.
    A straight L/R average can cancel a perfectly valid recording when the
    microphones are polarity-inverted or have a large inter-channel phase shift.
    Stereo position and polarity correlation are still reported separately.
*/
AnalysisSignal selectAnalysisSignal(const AudioData& audio) {
    AnalysisSignal result;
    if (audio.channels.empty()) return result;
    const size_t frames = audio.frames();
    if (frames == 0) return result;

    std::vector<double> rms(audio.channels.size(), 0.0);
    std::vector<size_t> onsets(audio.channels.size(), frames);
    for (size_t ch = 0; ch < audio.channels.size(); ++ch) {
        const auto& channel = audio.channels[ch];
        const size_t n = std::min(frames, channel.size());
        double peak = 0.0;
        for (size_t i = 0; i < n; ++i)
            if (std::isfinite(channel[i])) peak = std::max(peak, std::abs(double(channel[i])));
        if (peak < 1.0e-7) continue;
        const double threshold = std::max(1.0e-7, peak * 0.02);
        for (size_t i = 0; i < n; ++i) {
            if (std::isfinite(channel[i]) && std::abs(double(channel[i])) >= threshold) {
                onsets[ch] = i;
                break;
            }
        }
        const size_t first = std::min(n, onsets[ch]);
        const size_t last = std::min(n, first +  std::max<size_t>(1, static_cast<size_t>(0.25 * audio.sampleRate)));
        double energy = 0.0;
        size_t count = 0;
        for (size_t i = first; i < last; ++i) {
            if (!std::isfinite(channel[i])) continue;
            energy += double(channel[i]) * channel[i];
            ++count;
        }
        rms[ch] = count > 0 ? std::sqrt(energy / double(count)) : 0.0;
    }

    const auto best = std::max_element(rms.begin(), rms.end());
    if (best == rms.end() || *best <= 1.0e-7) return result;
    result.selectedChannel = static_cast<int>(best - rms.begin());
    const auto& selected = audio.channels[size_t(result.selectedChannel)];
    result.samples.resize(std::min(frames, selected.size()));
    for (size_t i = 0; i < result.samples.size(); ++i)
        result.samples[i] = std::isfinite(selected[i]) ? selected[i] : 0.0f;
    result.onset = findOnset(result.samples);

    if (audio.channels.size() >= 2) {
        const auto& left = audio.channels[0];
        const auto& right = audio.channels[1];
        const size_t first = std::min(result.onset, std::min(left.size(), right.size()));
        const size_t last = std::min(std::min(left.size(), right.size()),
                                     first + std::max<size_t>(1, static_cast<size_t>(0.5 * audio.sampleRate)));
        double ll = 0.0, rr = 0.0, lr = 0.0;
        for (size_t i = first; i < last; ++i) {
            const double l = std::isfinite(left[i]) ? left[i] : 0.0;
            const double r = std::isfinite(right[i]) ? right[i] : 0.0;
            ll += l * l; rr += r * r; lr += l * r;
        }
        if (ll > 1.0e-20 && rr > 1.0e-20) {
            result.correlation = float(std::clamp(lr / std::sqrt(ll * rr), -1.0, 1.0));
            result.antiPhase = result.correlation < -0.35f;
            const double angle = std::atan2(std::sqrt(rr), std::sqrt(ll));
            result.pan = float(angle / (kPi / 2.0));
            // Preserve the previous equal-power level convention while using
            // the strongest channel as the actual spectral source.
            const double meanRms = 0.5 * (std::sqrt(ll / double(std::max<size_t>(1, last - first)))
                                        + std::sqrt(rr / double(std::max<size_t>(1, last - first))));
            const double strongestRms = std::max(std::sqrt(ll / double(std::max<size_t>(1, last - first))),
                                                 std::sqrt(rr / double(std::max<size_t>(1, last - first))));
            const double balance = strongestRms > 1.0e-12 ? meanRms / strongestRms : 1.0;
            result.panGain = std::sqrt(2.0) / (std::cos(angle) + std::sin(angle)) * balance;
        }
    }
    return result;
}

/** Peak search in an interpolated magnitude spectrum. */
struct Spectrum {
    std::vector<double> mag;
    std::vector<std::complex<double>> complexBins; // retained for stereo modal phase analysis
    double binHz = 1;
    bool peak(double lo, double hi, double& hz, double& amp) const {
        const auto a = static_cast<ptrdiff_t>(std::max(1.0, std::floor(lo / binHz)));
        const auto b = static_cast<ptrdiff_t>(std::min(double(mag.size()) - 2, std::ceil(hi / binHz)));
        ptrdiff_t best = -1;
        for (ptrdiff_t i = a; i <= b; ++i)
            if (mag[size_t(i)] >= mag[size_t(i - 1)] && mag[size_t(i)] > mag[size_t(i + 1)]
                && (best < 0 || mag[size_t(i)] > mag[size_t(best)])) best = i;
        if (best < 0) return false;
        const double l = std::log(mag[size_t(best - 1)] + 1e-20), c = std::log(mag[size_t(best)] + 1e-20),
                     r = std::log(mag[size_t(best + 1)] + 1e-20);
        const double d = (l - 2 * c + r) != 0 ? 0.5 * (l - r) / (l - 2 * c + r) : 0.0;
        hz = (double(best) + std::clamp(d, -0.5, 0.5)) * binHz;
        amp = mag[size_t(best)];
        return true;
    }
    std::complex<double> complexAt(double hz) const {
        if (complexBins.empty() || !(binHz > 0.0)) return {};
        const double index = std::clamp(hz / binHz, 0.0, double(complexBins.size() - 1));
        const size_t lo = static_cast<size_t>(index);
        const size_t hi = std::min(complexBins.size() - 1, lo + 1);
        const double t = index - double(lo);
        return complexBins[lo] * (1.0 - t) + complexBins[hi] * t;
    }
    double floorAround(double hz, double span) const {
        const auto a = static_cast<size_t>(std::max(0.0, (hz - span) / binHz));
        const auto b = std::min(mag.size() - 1, static_cast<size_t>((hz + span) / binHz));
        if (b <= a) return 0;
        std::vector<double> v(mag.begin() + ptrdiff_t(a), mag.begin() + ptrdiff_t(b));
        std::nth_element(v.begin(), v.begin() + ptrdiff_t(v.size() / 2), v.end());
        return v[v.size() / 2];
    }
};

Spectrum spectrumOf(const std::vector<float>& x, size_t start, size_t length, double sr) {
    length = std::min(length, x.size() - std::min(start, x.size()));
    // Phase-based refinement supplies sub-bin precision, so a second zero-pad
    // factor is unnecessary. Keeping one power-of-two FFT cuts the low-note
    // measurement cost substantially without sacrificing final frequency fit.
    const size_t n = std::max<size_t>(32768, nextPow2(std::max<size_t>(32, length)));
    Spectrum s;
    s.binHz = sr / double(n);
    s.mag.resize(n / 2);
    s.complexBins.resize(n / 2);
    if (length < 32 || start >= x.size()) return s;

    // Average two overlapping spectra. This reduces dependence on a
    // single transient or beat phase while retaining the long analysis window.
    const size_t spacing = std::max<size_t>(1, std::min(length / 3,
                                                        std::max<size_t>(1, static_cast<size_t>(0.025 * sr))));
    const size_t maxStart = x.size() - length;
    size_t windows = 0;
    std::vector<std::complex<double>> buf(n, 0.0);
    for (int frame = 0; frame < 2; ++frame) {
        const size_t offset = size_t(frame) * spacing;
        if (start + offset > maxStart) break;
        std::fill(buf.begin(), buf.end(), std::complex<double>(0.0, 0.0));
        for (size_t i = 0; i < length; ++i) {
            const double window = 0.5 - 0.5 * std::cos(kTwoPi * double(i) / double(std::max<size_t>(1, length - 1)));
            buf[i] = double(x[start + offset + i]) * window;
        }
        fft(buf);
        for (size_t i = 0; i < n / 2; ++i) {
            s.mag[i] += std::abs(buf[i]);
            if (frame == 0) s.complexBins[i] = buf[i]; // fixed-origin phase reference
        }
        ++windows;
    }
    const double inv = windows > 0 ? 1.0 / double(windows) : 1.0;
    for (double& v : s.mag) v *= inv;
    return s;
}

/** Weighted fit of (f_h/h)^2 = a + a*B*h^2 with outlier rejection. */
bool fitStiffString(const std::vector<int>& h, const std::vector<double>& f, const std::vector<double>& w,
                    double& f1, double& B, double& r2) {
    std::vector<char> use(h.size(), 1);
    double a = 0, b = 0;
    for (int pass = 0; pass < 3; ++pass) {
        double sw = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        int count = 0;
        for (size_t i = 0; i < h.size(); ++i) {
            if (!use[i]) continue;
            const double x = double(h[i]) * h[i], y = (f[i] / h[i]) * (f[i] / h[i]);
            sw += w[i]; sx += w[i] * x; sy += w[i] * y; sxx += w[i] * x * x; sxy += w[i] * x * y; ++count;
        }
        if (count == 0) return false;
        const double den = sw * sxx - sx * sx;
        if (count < 2 || std::abs(den) < 1e-12) { a = sy / sw; b = 0; }
        else { b = (sw * sxy - sx * sy) / den; a = (sy - b * sx) / sw; }
        if (a <= 0) return false;
        if (b < 0) { b = 0; a = sy / sw; }
        for (size_t i = 0; i < h.size(); ++i) {
            const double model = h[i] * std::sqrt(a + b * h[i] * h[i]);
            use[i] = std::abs(1200.0 * std::log2(f[i] / model)) < (pass == 0 ? 25.0 : 10.0);
        }
        use[0] = 1;
    }
    B = std::clamp(b / a, 0.0, 0.05);
    f1 = std::sqrt(a * (1.0 + B));
    double sse = 0, sst = 0, mean = 0;
    int count = 0;
    for (size_t i = 0; i < h.size(); ++i) if (use[i]) { mean += f[i] / h[i]; ++count; }
    mean /= std::max(1, count);
    for (size_t i = 0; i < h.size(); ++i)
        if (use[i]) {
            const double y = f[i] / h[i], m = std::sqrt(a + b * h[i] * h[i]);
            sse += (y - m) * (y - m); sst += (y - mean) * (y - mean);
        }
    r2 = sst > 1e-9 ? std::max(0.0, 1.0 - sse / sst) : 1.0;
    return true;
}

struct Envelope { std::vector<double> t, db; std::vector<double> phase; };

struct Decay {
    double amp = 0, t60Fast = 1, t60Mid = 1, t60Slow = 1;
    double midMix = 0, mix = 1, r2 = 0;
};

Decay fitDecay(const Envelope& e, double floorDb) {
    Decay d;
    size_t peak = 0;
    for (size_t i = 1; i < e.db.size() && e.t[i] < 0.25; ++i) if (e.db[i] > e.db[peak]) peak = i;
    size_t end = peak;
    const double stop = std::max(floorDb + 6.0, e.db.empty() ? 0.0 : e.db[peak] - 60.0);
    while (end < e.db.size() && e.db[end] > stop) ++end;
    if (e.db.empty() || end - peak < 5) {
        d.amp = e.db.empty() ? 0 : dbToGain(e.db[peak]);
        d.t60Fast = d.t60Mid = d.t60Slow = 0.15;
        d.midMix = 0.0;
        d.r2 = 0.3;
        return d;
    }
    const Line single = fitLine(e.t, e.db, peak, end);
    Line first = single, second = single;
    double best = single.sse;
    const size_t step = std::max<size_t>(1, (end - peak) / 60);
    size_t split = 0;
    for (size_t k = peak + 4; k + 4 < end; k += step) {
        const Line a = fitLine(e.t, e.db, peak, k), b = fitLine(e.t, e.db, k, end);
        if (a.sse + b.sse < best) { best = a.sse + b.sse; first = a; second = b; split = k; }
    }
    const auto t60 = [](double slope) { return std::clamp(slope < -0.5 ? -60.0 / slope : 120.0, 0.02, 120.0); };
    // Two stages only when clearly better and physically ordered.
    const bool twoStage = split != 0 && best < 0.6 * single.sse && second.slope > first.slope && second.slope < -0.2;
    const double a0 = dbToGain(std::min(6.0, (twoStage ? first.intercept : single.intercept)));
    if (twoStage) {
        const double slow = std::min(a0 * 0.95, dbToGain(second.intercept));
        d.amp = a0;
        d.mix = std::clamp(slow / a0, 0.02, 0.95);
        d.t60Slow = t60(second.slope);
        d.t60Fast = std::min(d.t60Slow, t60(first.slope));
        d.t60Mid = std::sqrt(d.t60Fast * d.t60Slow);
        const double sst = single.r2 < 1 ? single.sse / (1 - single.r2) : single.sse + 1e-9;
        d.r2 = sst > 1e-9 ? std::max(0.0, 1.0 - best / sst) : 1.0;
    } else {
        d.amp = a0;
        d.t60Fast = d.t60Mid = d.t60Slow = t60(single.slope);
        d.midMix = 0.0;
        d.mix = 0.5;
        d.r2 = single.r2;
    }
    return d;
}

/**
    Refine a two-slope decay into a non-negative three-exponential mixture.
    The candidate time constants are anchored by the measured early/late slopes;
    only their energy weights are solved. This is intentionally a compact model,
    not an unconstrained high-order fit that can overfit noise.
*/
void fitIntermediateDecay(const Envelope& e, double floorDb, Decay& d) {
    if (e.t.size() < 12) return;

    std::vector<double> times, values;
    times.reserve(e.t.size()); values.reserve(e.t.size());
    for (size_t i = 0; i < e.t.size(); ++i) {
        if (e.db[i] <= floorDb + 7.0) continue;
        times.push_back(e.t[i]);
        values.push_back(dbToGain(e.db[i]));
    }
    if (times.size() < 10) return;

    // A compact logarithmic dictionary covers the hammer transient, the
    // mid-body decay, and the long string/soundboard tail. Include the local
    // two-slope estimates so measured instruments outside the nominal grid
    // remain representable.
    std::vector<double> candidates{0.06, 0.10, 0.18, 0.30, 0.50,
                                    0.85, 1.4, 2.2, 3.5, 5.5};
    candidates.push_back(std::clamp(d.t60Fast, 0.02, 120.0));
    candidates.push_back(std::clamp(d.t60Slow, 0.02, 120.0));
    std::sort(candidates.begin(), candidates.end());
    candidates.erase(std::unique(candidates.begin(), candidates.end(), [](double a, double b) {
        return std::abs(std::log(a / b)) < 0.025;
    }), candidates.end());

    const double ln1000 = std::log(1000.0);
    // Precompute the exponential dictionary once per partial. Candidate-grid
    // fitting then performs only multiply/add operations in the inner loop.
    std::vector<std::vector<double>> basis(candidates.size(), std::vector<double>(times.size()));
    for (size_t k = 0; k < candidates.size(); ++k)
        for (size_t n = 0; n < times.size(); ++n)
            basis[k][n] = std::exp(-ln1000 * times[n] / candidates[k]);

    // Precompute the Gram matrix and data projections once. Every candidate
    // triple can then be solved and scored in constant time, rather than
    // revisiting every envelope sample for each of the O(K^3) combinations.
    const size_t candidateCount = candidates.size();
    std::vector<std::vector<double>> gram(candidateCount, std::vector<double>(candidateCount, 0.0));
    std::vector<double> projection(candidateCount, 0.0);
    double valuesEnergy = 0.0;
    for (double value : values) valuesEnergy += value * value;
    for (size_t i = 0; i < candidateCount; ++i) {
        for (size_t n = 0; n < times.size(); ++n)
            projection[i] += basis[i][n] * values[n];
        for (size_t j = i; j < candidateCount; ++j) {
            double dot = 0.0;
            for (size_t n = 0; n < times.size(); ++n)
                dot += basis[i][n] * basis[j][n];
            gram[i][j] = gram[j][i] = dot;
        }
    }

    const std::array<double, 3> baselineT{d.t60Fast, d.t60Fast, d.t60Slow};
    const std::array<double, 3> baselineCoeff{d.amp * (1.0 - d.mix), 0.0, d.amp * d.mix};
    double baselineError = 0.0;
    for (size_t n = 0; n < times.size(); ++n) {
        const double estimate = baselineCoeff[0] * std::exp(-ln1000 * times[n] / baselineT[0])
                              + baselineCoeff[2] * std::exp(-ln1000 * times[n] / baselineT[2]);
        const double e0 = values[n] - estimate;
        baselineError += e0 * e0;
    }
    double bestError = baselineError;
    std::array<double, 3> bestCoeff = baselineCoeff;
    std::array<double, 3> bestT = baselineT;

    // Solve the 3x3 normal equations for every ordered candidate triple.
    // Only non-negative solutions are admissible: negative modal energy has
    // no physical interpretation and tends to produce unstable extrapolation.
    for (size_t i0 = 0; i0 + 2 < candidates.size(); ++i0) {
        for (size_t i1 = i0 + 1; i1 + 1 < candidates.size(); ++i1) {
            for (size_t i2 = i1 + 1; i2 < candidates.size(); ++i2) {
                double normal[3][4]{
                    {gram[i0][i0], gram[i0][i1], gram[i0][i2], projection[i0]},
                    {gram[i1][i0], gram[i1][i1], gram[i1][i2], projection[i1]},
                    {gram[i2][i0], gram[i2][i1], gram[i2][i2], projection[i2]}
                };
                bool singular = false;
                for (int col = 0; col < 3; ++col) {
                    int pivot = col;
                    for (int row = col + 1; row < 3; ++row)
                        if (std::abs(normal[row][col]) > std::abs(normal[pivot][col])) pivot = row;
                    if (std::abs(normal[pivot][col]) < 1.0e-13) { singular = true; break; }
                    if (pivot != col) for (int j = col; j < 4; ++j) std::swap(normal[pivot][j], normal[col][j]);
                    const double div = normal[col][col];
                    for (int j = col; j < 4; ++j) normal[col][j] /= div;
                    for (int row = 0; row < 3; ++row) if (row != col) {
                        const double factor = normal[row][col];
                        for (int j = col; j < 4; ++j) normal[row][j] -= factor * normal[col][j];
                    }
                }
                if (singular) continue;
                const std::array<double, 3> coeff{normal[0][3], normal[1][3], normal[2][3]};
                if (coeff[0] < 0.0 || coeff[1] < 0.0 || coeff[2] < 0.0
                    || !std::isfinite(coeff[0] + coeff[1] + coeff[2])) continue;
                const double explained = 2.0 * (coeff[0] * projection[i0]
                                                  + coeff[1] * projection[i1]
                                                  + coeff[2] * projection[i2]);
                const double fitted = coeff[0] * coeff[0] * gram[i0][i0]
                    + coeff[1] * coeff[1] * gram[i1][i1]
                    + coeff[2] * coeff[2] * gram[i2][i2]
                    + 2.0 * coeff[0] * coeff[1] * gram[i0][i1]
                    + 2.0 * coeff[0] * coeff[2] * gram[i0][i2]
                    + 2.0 * coeff[1] * coeff[2] * gram[i1][i2];
                const double error = std::max(0.0, valuesEnergy - explained + fitted);
                if (error < bestError) {
                    bestError = error; bestCoeff = coeff;
                    bestT = {candidates[i0], candidates[i1], candidates[i2]};
                }
            }
        }
    }

    const double sum = bestCoeff[0] + bestCoeff[1] + bestCoeff[2];
    if (!(sum > 1.0e-9) || bestError >= baselineError * 0.985) return;
    const double mid = bestCoeff[1] / sum, slow = bestCoeff[2] / sum;
    if (mid < 0.025 || slow < 0.015 || (1.0 - mid - slow) < 0.015) return;

    d.amp = sum;
    d.t60Fast = bestT[0]; d.t60Mid = bestT[1]; d.t60Slow = bestT[2];
    d.midMix = mid; d.mix = slow;
    const double mean = std::accumulate(values.begin(), values.end(), 0.0) / double(values.size());
    double total = 0.0;
    for (double value : values) total += (value - mean) * (value - mean);
    d.r2 = total > 1.0e-12 ? std::clamp(1.0 - bestError / total, 0.0, 1.0) : 1.0;
}

double unisonFactor(const CoupledStringModes& modes, double hz, double t) {
    if (modes.count < 2) return 1.0;
    // The demodulated complex sum is the beating envelope of the normal modes.
    // Modes are solved once per candidate, not once per envelope sample.
    double re = 0.0, im = 0.0;
    for (int i = 0; i < modes.count; ++i) {
        const double angle = kTwoPi * (modes.frequency[size_t(i)] - 1.0) * hz * t;
        re += modes.weight[size_t(i)] * std::cos(angle);
        im += modes.weight[size_t(i)] * std::sin(angle);
    }
    return std::hypot(re, im);
}

/** Evaluate a whole uniform envelope with complex-rotation recurrences.
    Envelope timestamps are regularly sampled, so this replaces per-frame
    sin/cos calls with one rotation setup per mode and frame. */
void unisonFactors(const CoupledStringModes& modes, double hz,
                   const std::vector<double>& times, std::vector<double>& factors) {
    factors.resize(times.size());
    if (times.empty()) return;
    if (modes.count < 2) {
        std::fill(factors.begin(), factors.end(), 1.0);
        return;
    }
    if (times.size() < 2) {
        factors[0] = unisonFactor(modes, hz, times[0]);
        return;
    }
    const double dt = times[1] - times[0];
    bool uniform = dt > 0.0;
    for (size_t i = 2; uniform && i < times.size(); ++i) {
        const double expected = times[0] + dt * double(i);
        uniform = std::abs(times[i] - expected) <= std::max(1.0e-10, std::abs(dt) * 1.0e-7);
    }
    if (!uniform) {
        for (size_t i = 0; i < times.size(); ++i) factors[i] = unisonFactor(modes, hz, times[i]);
        return;
    }

    std::array<double, 3> c{}, s{}, stepC{}, stepS{};
    for (int mode = 0; mode < modes.count; ++mode) {
        const double delta = (modes.frequency[size_t(mode)] - 1.0) * hz;
        const double phase0 = kTwoPi * delta * times[0];
        const double phaseStep = kTwoPi * delta * dt;
        c[size_t(mode)] = std::cos(phase0);
        s[size_t(mode)] = std::sin(phase0);
        stepC[size_t(mode)] = std::cos(phaseStep);
        stepS[size_t(mode)] = std::sin(phaseStep);
    }
    for (size_t frame = 0; frame < times.size(); ++frame) {
        double re = 0.0, im = 0.0;
        for (int mode = 0; mode < modes.count; ++mode) {
            const size_t m = size_t(mode);
            const double weight = modes.weight[m];
            re += weight * c[m];
            im += weight * s[m];
            const double nextC = c[m] * stepC[m] - s[m] * stepS[m];
            s[m] = s[m] * stepC[m] + c[m] * stepS[m];
            c[m] = nextC;
        }
        factors[frame] = std::hypot(re, im);
    }
}

/** Envelope with the beating divided out; points close to a null are dropped. */
Envelope removeBeating(const Envelope& e, int strings, double cents, double hz, double coupling) {
    Envelope out;
    const auto modes = CoupledStringModes::solve(1.0, strings, cents, coupling);
    std::vector<double> factors;
    unisonFactors(modes, hz, e.t, factors);
    out.t.reserve(e.t.size());
    out.db.reserve(e.db.size());
    for (size_t i = 0; i < e.db.size(); ++i) {
        const double g = factors[i];
        if (g < 0.25) continue;
        out.t.push_back(e.t[i]);
        out.db.push_back(e.db[i] - gainToDb(g));
    }
    return out;
}

/** Mean squared residual of the best one- or two-segment line, in dB^2. */
double decayResidual(const Envelope& e) {
    const size_t end = e.db.size();
    if (end < 12) return -1.0;
    double best = fitLine(e.t, e.db, 0, end).sse;
    for (size_t k = 4; k + 4 < end; k += std::max<size_t>(1, end / 24))
        best = std::min(best, fitLine(e.t, e.db, 0, k).sse + fitLine(e.t, e.db, k, end).sse);
    return best / double(end);
}

/**
    One detune value shared by the first partials, chosen so that what remains
    after removing the beating looks most like a decay. Slow beats (well under
    one cycle per recording) would otherwise be mistaken for fast decay.
*/
double estimateDetune(const std::vector<Envelope>& envs, const std::vector<double>& floors,
                      const std::vector<double>& hz, int strings, double coupling,
                      double* confidence = nullptr) {
    if (confidence) *confidence = 0.0;
    if (strings < 2 || envs.empty()) return 0.0;

    // The eigenmodes depend on the candidate detune and bridge coupling, but
    // not on partial number: solve each 3x3 system once, then reuse it for all
    // measured partial envelopes. This keeps matrix trigonometry out of the
    // inner sample-fitting loop.
    std::array<CoupledStringModes, 297> candidates{};
    std::array<double, 297> candidateCents{};
    size_t candidateCount = 1;
    candidates[0] = CoupledStringModes::solve(1.0, strings, 0.0, coupling);
    candidateCents[0] = 0.0;
    for (double c = 0.1; c <= 6.0001 && candidateCount < candidates.size(); c += 0.02) {
        candidates[candidateCount] = CoupledStringModes::solve(1.0, strings, c, coupling);
        candidateCents[candidateCount] = c;
        ++candidateCount;
    }

    Envelope thin;
    std::vector<double> factors;
    size_t maxPoints = 0;
    for (const auto& env : envs) maxPoints = std::max(maxPoints, env.db.size());
    thin.t.reserve(maxPoints);
    thin.db.reserve(maxPoints);

    const auto cost = [&](const CoupledStringModes& modes) {
        double sum = 0, weight = 0;
        for (size_t p = 0; p < envs.size(); ++p) {
            // The same stretch of signal is judged for every candidate: up to
            // the last audible point, not the first dip, which may be a beat null.
            const double clip = floors[p] + 8.0;
            unisonFactors(modes, hz[p], envs[p].t, factors);
            size_t usable = 0;
            for (size_t i = 0; i < envs[p].db.size(); ++i)
                if (envs[p].db[i] > clip) usable = i + 1;
            thin.t.clear();
            thin.db.clear();
            const size_t stride = std::max<size_t>(1, usable / 160);
            for (size_t i = 0; i < usable; i += stride) {
                const double g = std::max(0.1, factors[i]);
                thin.t.push_back(envs[p].t[i]);
                thin.db.push_back(std::max(envs[p].db[i], clip) - gainToDb(g));
            }
            const double r = decayResidual(thin);
            if (r < 0) continue;
            const double w = 1.0 / double(p + 1);
            sum += w * r;
            weight += w;
        }
        return weight > 0 ? sum / weight : 1.0e300;
    };

    const double flat = cost(candidates[0]);
    double best = flat;
    double bestCents = 0.0;
    for (size_t i = 1; i < candidateCount; ++i) {
        const double value = cost(candidates[i]);
        if (value < best) {
            best = value;
            bestCents = candidateCents[i];
        }
    }
    // Report a fit confidence separately from the detune decision. The score
    // is the fractional reduction in decay-model residual, not a probability.
    // A large fractional change in a tiny residual is not meaningful evidence.
    const double improvement = flat > 0.3
        ? std::clamp(1.0 - best / flat, 0.0, 1.0) : 0.0;
    if (confidence) *confidence = improvement;
    return (improvement >= 0.20 && flat > 0.3) ? bestCents : 0.0;
}

} // namespace

bool analyzeNote(const AudioData& audio, const SampleRef& ref, const AnalysisSettings& cfg, SampleAnalysis& out, std::string& error) {
    if (audio.frames() == 0 || audio.sampleRate < 8000) { error = "empty audio"; return false; }
    const double sr = audio.sampleRate;
    const int maxPartials = std::clamp(cfg.maxPartials, 1, kMaxPartials);
    AnalysisSignal signal = selectAnalysisSignal(audio);
    std::vector<float> x = std::move(signal.samples);
    if (double(x.size()) > cfg.maxSeconds * sr) x.resize(static_cast<size_t>(cfg.maxSeconds * sr));
    const size_t onset = signal.onset;
    if (onset >= x.size() || x.size() - onset < static_cast<size_t>(0.1 * sr)) { error = "silent or shorter than 100 ms"; return false; }
    if (ref.midi < 0) { error = "no key mapping"; return false; }

    NoteModel& m = out.model;
    NoteReport& rep = out.report;
    m = {};
    rep = {};
    rep.file = ref.path;
    rep.midi = ref.midi;
    rep.selectedChannel = signal.selectedChannel;
    rep.stereoCorrelation = signal.correlation;
    if (signal.antiPhase)
        rep.warnings.push_back("stereo channels are strongly anti-correlated; strongest channel selected to prevent cancellation");
    const double nominal = midiToHz(ref.midi);

    float peak = 0;
    size_t clipped = 0;
    for (const float v : x) { peak = std::max(peak, std::abs(v)); if (std::abs(v) >= 0.9999f) ++clipped; }
    if (clipped > 16) rep.warnings.push_back("clipping detected");

    const float pan = signal.pan;
    const double panGain = signal.panGain;

    // --- VQT: independent pitch check and brightness trajectory -----------------
    const VqtResult q = vqt(x, sr, onset, nominal * 0.5, std::min(nominal * 16.0, 14000.0),
                            std::clamp(cfg.binsPerOctave, 12, 96), 6.0, 0.25, 24);
    if (!q.frames.empty()) {
        const auto centroid = [&q](const std::vector<float>& f) {
            double a = 0, b = 0;
            for (size_t i = 0; i < f.size(); ++i) { const double p = double(f[i]) * f[i]; a += p * q.hz[i]; b += p; }
            return b > 0 ? float(a / b) : 0.0f;
        };
        rep.brightnessStart = centroid(q.frames.front());
        rep.brightnessEnd = centroid(q.frames.back());
        float maxBin = 0, nearNote = 0;
        for (const auto& f : q.frames)
            for (size_t i = 0; i < f.size(); ++i) {
                maxBin = std::max(maxBin, f[i]);
                const double r = q.hz[i] / nominal;
                const double h = std::round(r);
                if (h >= 1 && std::abs(1200.0 * std::log2(r / h)) < 80) nearNote = std::max(nearNote, f[i]);
            }
        if (nearNote < 0.5f * maxBin) rep.warnings.push_back("strongest VQT component does not fit the mapped key (check mapping)");
    }

    // --- Partial frequencies and inharmonicity ----------------------------------
    const size_t skip = static_cast<size_t>(0.04 * sr);
    const size_t want = static_cast<size_t>(std::clamp(120.0 / nominal, 0.25, 1.5) * sr);
    const size_t specStart = std::min(onset + skip, x.size() - 1);
    const size_t available = x.size() - specStart;
    const size_t spectralLength = std::min(want, available);
    const Spectrum spec = spectrumOf(x, specStart, spectralLength, sr);
    const bool haveStereoSpectrum = audio.channels.size() >= 2
        && audio.channels[0].size() > specStart + 32 && audio.channels[1].size() > specStart + 32;
    Spectrum leftSpectrum, rightSpectrum;
    if (haveStereoSpectrum) {
        const size_t leftLength = std::min(spectralLength, audio.channels[0].size() - specStart);
        const size_t rightLength = std::min(spectralLength, audio.channels[1].size() - specStart);
        const size_t stereoLength = std::min(leftLength, rightLength);
        if (stereoLength >= 32) {
            leftSpectrum = spectrumOf(audio.channels[0], specStart, stereoLength, sr);
            rightSpectrum = spectrumOf(audio.channels[1], specStart, stereoLength, sr);
        }
    }
    const size_t phaseLength = std::min(spectralLength, available * 4 / 5);
    const int phaseHop = static_cast<int>(phaseLength / 4);
    const bool canPhaseRefine = phaseLength >= 2048 && phaseHop > 0
                                && specStart + phaseLength + size_t(phaseHop) <= x.size();

    double f1 = 0, amp1 = 0;
    bool hasFundamental = spec.peak(nominal * 0.955, nominal * 1.047, f1, amp1);
    if (hasFundamental && canPhaseRefine) {
        const double initial = f1;
        f1 = refineFrequencyPhase(x, ptrdiff_t(specStart), static_cast<int>(phaseLength), f1, sr, phaseHop);
        rep.phaseRefinementHz = float(f1 - initial);
    }
    if (!hasFundamental) f1 = nominal;
    double B = 0, inhR2 = 0;
    std::vector<int> hs;
    std::vector<double> fs, ws;
    double maxAmp = hasFundamental ? amp1 : 0;
    for (int h = 1; h <= maxPartials; ++h) {
        const double pred = h * f1 * std::sqrt((1.0 + B * h * h) / (1.0 + B));
        if (pred > std::min(sr * 0.45, 15000.0)) break;
        // Widen the search until inharmonicity has been estimated (short treble strings).
        const double frac = hs.size() < 3 ? 0.06 : (h < 6 ? 0.018 : 0.012);
        const double half = std::min(0.4 * f1, pred * frac + 2 * spec.binHz);
        double f = 0, a = 0;
        if (!spec.peak(pred - half, pred + half, f, a)) continue;
        if (canPhaseRefine)
            f = refineFrequencyPhase(x, ptrdiff_t(specStart), static_cast<int>(phaseLength), f, sr, phaseHop);
        if (a < 4.0 * spec.floorAround(pred, f1 * 1.5) || a < maxAmp * 3.0e-4) continue;
        maxAmp = std::max(maxAmp, a);
        hs.push_back(h); fs.push_back(f); ws.push_back(a / (maxAmp + 1e-20) + 0.02);
        if (hs.size() >= 2) {
            double nf = f1, nb = B, r2 = 0;
            if (fitStiffString(hs, fs, ws, nf, nb, r2) && std::abs(1200 * std::log2(nf / nominal)) < 90) { f1 = nf; B = nb; inhR2 = r2; }
        }
    }
    if (hs.empty()) { error = "no harmonic structure found near the mapped key"; return false; }
    if (hs.size() < 3) { rep.warnings.push_back("too few partials to estimate inharmonicity"); inhR2 = 0.3; f1 = fs[0] / hs[0]; B = 0; }

    // --- Per-partial envelopes and decay models ---------------------------------
    const int win = static_cast<int>(std::clamp(5.0 / f1, 0.02, 0.2) * sr);
    const int hop = std::max(1, win / 4);
    const ptrdiff_t first = ptrdiff_t(onset);
    const size_t frames = (x.size() - onset) > size_t(win) ? (x.size() - onset - size_t(win)) / size_t(hop) + 1 : 1;
    const size_t stride = std::max<size_t>(1, frames / 1200);

    const int strings = cfg.stringedKeyboard ? (ref.midi < 33 ? 1 : ref.midi < 45 ? 2 : 3) : 1;
    double r2Sum = 0, r2Weight = 0;
    int count = 0;
    double snr = 0;
    std::vector<double> partialHz, floors;
    std::vector<Envelope> envelopes;
    for (int h = 1; h <= maxPartials; ++h) {
        const double law = h * f1 * std::sqrt((1.0 + B * h * h) / (1.0 + B));
        if (law > std::min(sr * 0.45, 15000.0)) break;
        double f = law;
        for (size_t i = 0; i < hs.size(); ++i)
            if (hs[i] == h && std::abs(1200 * std::log2(fs[i] / law)) < 20) f = fs[i];
        Envelope env;
        for (size_t t = 0; t < frames; t += stride) {
            const auto c = probe(x, first + ptrdiff_t(t) * hop, win, f, sr);
            env.t.push_back((double(t) * hop + win * 0.5) / sr);
            env.db.push_back(gainToDb(std::abs(c)));
            env.phase.push_back(std::arg(c));
        }
        // Noise floor: same window, half way towards the neighbouring partial.
        std::vector<double> floorVals;
        for (size_t t = 0; t < frames; t += std::max<size_t>(1, frames / 9))
            floorVals.push_back(gainToDb(std::abs(probe(x, first + ptrdiff_t(t) * hop, win, f + 0.5 * f1, sr))));
        std::sort(floorVals.begin(), floorVals.end());
        floors.push_back(std::max(-140.0, floorVals[floorVals.size() / 3]));
        partialHz.push_back(f);
        envelopes.push_back(std::move(env));
    }

    // Unison detune from the first partials, then decays with the beating removed.
    const double bridgeCouplingPrior = strings > 1
        ? std::clamp(0.00045 + 0.00025 * std::clamp((ref.midi - 21) / 87.0, 0.0, 1.0), 0.00045, 0.00070)
        : 0.0;
    double detune = 0.0, detuneConfidence = 0.0;
    {
        const size_t n = std::min<size_t>(6, envelopes.size());
        detune = estimateDetune({envelopes.begin(), envelopes.begin() + ptrdiff_t(n)},
                                {floors.begin(), floors.begin() + ptrdiff_t(n)},
                                {partialHz.begin(), partialHz.begin() + ptrdiff_t(n)}, strings,
                                bridgeCouplingPrior, &detuneConfidence);
    }
    rep.unisonDetuneConfidence = float(detuneConfidence);
    for (size_t index = 0; index < envelopes.size(); ++index) {
        const int h = int(index) + 1;
        const double f = partialHz[index], floorDb = floors[index];
        const double law = h * f1 * std::sqrt((1.0 + B * h * h) / (1.0 + B));
        const Envelope& env = envelopes[index];
        const Envelope decayEnvelope = detune > 0 ? removeBeating(env, strings, detune, f, bridgeCouplingPrior) : env;
        Decay d = fitDecay(decayEnvelope, floorDb);
        fitIntermediateDecay(decayEnvelope, floorDb, d);
        auto& p = m.partials[index];
        const bool audible = gainToDb(d.amp) > floorDb + 8.0 && d.amp > 2.0e-5;
        p.amp = audible ? float(std::min(4.0, d.amp * panGain)) : 0.0f;
        p.cents = float(std::clamp(1200.0 * std::log2(f / law), -100.0, 100.0));
        p.t60Fast = float(d.t60Fast);
        p.t60Mid = float(d.t60Mid);
        p.t60Slow = float(d.t60Slow);
        p.midMix = float(d.midMix);
        p.slowMix = float(d.mix);
        // Phase of the demodulated partial referred back to the onset.
        // The demodulator yields cosine phase; the oscillator output is a sine.
        p.phase = float(std::remainder(env.phase.front() - kTwoPi * f * (win / 2) / sr + kPi / 2, kTwoPi));
        if (audible) {
            count = h;
            r2Sum += d.r2 * d.amp; r2Weight += d.amp;
            snr = std::max(snr, gainToDb(d.amp) - floorDb);
        }
    }
    if (count == 0) { error = "partials are below the noise floor"; return false; }

    m.midi = ref.midi;
    m.pan = pan;
    m.velocity = float((ref.loVel + ref.hiVel) * 0.5 / 127.0);
    m.roundRobin = ref.roundRobin;
    m.f0 = float(f1);
    m.inharmonicity = float(B);
    m.strings = strings;
    m.detuneCents = float(detune);
    // The bridge coupling coefficient is a conservative physical prior. A
    // single close-miked recording generally cannot identify it separately
    // from individual string tuning and bridge mobility. Keep the provenance
    // explicit in the report rather than claiming it was measured.
    m.bridgeCoupling = float(bridgeCouplingPrior);
    rep.bridgeCouplingPrior = m.bridgeCoupling;
    m.partialCount = count;

    // Physical inversion is performed only when the caller supplies string
    // geometry. A close-miked waveform alone cannot uniquely reveal speaking
    // length, linear density and wire gauge.
    if (cfg.stringPhysicsProvider) {
        StringPhysicalModel supplied{};
        if (cfg.stringPhysicsProvider(ref.midi, supplied)) {
            if (supplied.source != 1 && supplied.source != 2) {
                rep.warnings.push_back("string geometry provider must identify user-supplied (1) or measured (2) data");
            } else {
                double suppliedModulus = supplied.youngsModulusPa;
                if (!std::isfinite(suppliedModulus) || suppliedModulus < 1.0e9 || suppliedModulus > 5.0e11) {
                    if (suppliedModulus != 0.0)
                        rep.warnings.push_back("supplied Young's modulus is invalid; effective modulus will be inferred from measured inharmonicity");
                    suppliedModulus = 0.0;
                    supplied.youngsModulusPa = 0.0f;
                }
                const auto physical = solveStringPhysics(f1, B, supplied.speakingLengthM,
                                                         supplied.linearDensityKgPerM,
                                                         supplied.wireDiameterM, suppliedModulus);
                if (!physical.tensionValid) {
                    rep.warnings.push_back("physical string tension not estimated: valid speaking length and linear density are required");
                } else {
                    supplied.tensionN = float(physical.tensionN);
                    if (suppliedModulus <= 0.0 && physical.modulusValid)
                        supplied.youngsModulusPa = float(physical.effectiveYoungsModulusPa);
                    supplied.inharmonicityResidual = float(physical.relativeInharmonicityError);
                    supplied.confidence = 0.0f; // assigned after the audio measurement confidence is finalized
                    m.stringPhysics = supplied;
                    rep.estimatedStringTensionN = supplied.tensionN;
                    rep.estimatedYoungsModulusGPa = supplied.youngsModulusPa * 1.0e-9f;
                    rep.physicalSpecResidual = supplied.inharmonicityResidual;
                    if (supplied.wireDiameterM > 0 && !physical.modulusValid)
                        rep.warnings.push_back("effective string modulus could not be estimated from the available inharmonicity");
                    if (suppliedModulus > 0.0 && physical.modulusValid && physical.relativeInharmonicityError > 0.25)
                        rep.warnings.push_back("supplied wire material/geometry is inconsistent with measured inharmonicity; check gauge, winding or speaking length");
                }
            }
        }
    }

    // --- Attack time ------------------------------------------------------------
    const size_t block = std::max<size_t>(1, static_cast<size_t>(std::max(0.001, 1.0 / f1) * sr));
    std::vector<double> rms;
    for (size_t i = onset; i + block <= std::min(x.size(), onset + static_cast<size_t>(0.4 * sr)); i += block) {
        double e = 0;
        for (size_t k = 0; k < block; ++k) e += double(x[i + k]) * x[i + k];
        rms.push_back(std::sqrt(e / double(block)));
    }
    if (!rms.empty()) {
        const double top = *std::max_element(rms.begin(), rms.end());
        size_t i = 0;
        while (i < rms.size() && rms[i] < 0.8 * top) ++i;
        m.attackMs = float(std::clamp(1000.0 * double((i + 1) * block) / sr * 0.8, 0.3, 500.0));
    }
    m.releaseT60 = float(0.45 - 0.3 * std::clamp((ref.midi - 21) / 87.0, 0.0, 1.0));

    // --- Residual (HPSS): onset noise bands and decay ----------------------------
    const int nfft = 2048, shop = 512;
    const Spectrogram s = stft(x, onset, std::min(x.size() - onset, static_cast<size_t>(0.6 * sr)), nfft, shop, sr);
    Spectrogram harm, perc;
    hpss(s, harm, perc);
    const double binHz = sr / nfft;
    std::vector<char> tonal(size_t(s.bins), 0);
    for (const double f : partialHz) {
        const int c = int(std::lround(f / binHz));
        for (int k = std::max(0, c - 2); k <= std::min(s.bins - 1, c + 2); ++k) tonal[size_t(k)] = 1;
    }
    std::vector<double> frameEnergy(size_t(s.frames), 0.0);
    std::array<double, kNoiseBands> onsetPower{};
    for (int f = 0; f < s.frames; ++f)
        for (int b = 1; b < s.bins; ++b) {
            if (tonal[size_t(b)]) continue;
            const double mag = perc.at(f, b);
            const double power = 2.0 * mag * mag / (nfft * s.windowPower);
            frameEnergy[size_t(f)] += power;
            if (f < 4) {
                const int band = int(std::lround(std::log2(std::max(1.0, b * binHz) / kNoiseBandHz[0])));
                if (band >= 0 && band < kNoiseBands) onsetPower[size_t(band)] += power / 4.0;
            }
        }
    for (size_t b = 0; b < kNoiseBands; ++b) m.noiseAmp[b] = float(std::min(1.0, std::sqrt(onsetPower[b])));
    {
        size_t top = size_t(std::max_element(frameEnergy.begin(), frameEnergy.end()) - frameEnergy.begin());
        size_t i = top;
        while (i < frameEnergy.size() && frameEnergy[i] > frameEnergy[top] * 0.01) ++i; // -20 dB
        m.noiseT60 = float(std::clamp(3.0 * double(i - top + 1) * shop / sr, 0.01, 1.0));
    }

    // --- High-resolution residual grid (soundboard / bridge modes) ---------------
    // 48 bins/octave spans 50 Hz .. approximately 12.8 kHz. The source grid in
    // Stage 11/12 was 24 bins/octave and could not support useful modal-Q fits.
    out.residualGrid.assign(kBodyGridSize, 0.0f);
    if (haveStereoSpectrum && !leftSpectrum.mag.empty() && !rightSpectrum.mag.empty()) {
        out.residualLeftGrid.assign(kBodyGridSize, 0.0f);
        out.residualRightGrid.assign(kBodyGridSize, 0.0f);
        out.residualStereoPhaseGrid.assign(kBodyGridSize, 0.0f);
    }
    for (int g = 0; g < kBodyGridSize; ++g) {
        const double hz = 50.0 * std::pow(2.0, g / 48.0);
        bool nearPartial = false;
        for (const double f : partialHz)
            if (std::abs(hz - f) < std::max(8.0, f * 0.025)) { nearPartial = true; break; }
        if (nearPartial || hz >= sr * 0.45) continue;

        const double radius = std::max(2.0 * spec.binHz, hz * 0.012);
        double peakHz = 0.0, peakAmp = 0.0;
        if (!spec.peak(hz - radius, hz + radius, peakHz, peakAmp)) continue;
        out.residualGrid[size_t(g)] = float(std::clamp(peakAmp / (maxAmp + 1.0e-20), 0.0, 10.0));

        if (!out.residualLeftGrid.empty()) {
            double leftHz = 0.0, leftAmp = 0.0, rightHz = 0.0, rightAmp = 0.0;
            const bool gotLeft = leftSpectrum.peak(hz - radius, hz + radius, leftHz, leftAmp);
            const bool gotRight = rightSpectrum.peak(hz - radius, hz + radius, rightHz, rightAmp);
            if (gotLeft) out.residualLeftGrid[size_t(g)] = float(std::clamp(leftAmp / (maxAmp + 1.0e-20), 0.0, 10.0));
            if (gotRight) out.residualRightGrid[size_t(g)] = float(std::clamp(rightAmp / (maxAmp + 1.0e-20), 0.0, 10.0));
            if (gotLeft && gotRight && leftAmp > maxAmp * 1.0e-5 && rightAmp > maxAmp * 1.0e-5) {
                const double probeHz = 0.5 * (leftHz + rightHz);
                const auto lz = leftSpectrum.complexAt(probeHz);
                const auto rz = rightSpectrum.complexAt(probeHz);
                if (std::abs(lz) > 1.0e-12 && std::abs(rz) > 1.0e-12)
                    out.residualStereoPhaseGrid[size_t(g)] = float(std::arg(rz * std::conj(lz)));
            }
        }
    }

    rep.f0 = m.f0;
    rep.inharmonicity = m.inharmonicity;
    rep.tuningCents = float(1200.0 * std::log2(f1 / nominal));
    rep.decayFit = float(r2Weight > 0 ? r2Sum / r2Weight : 0);
    rep.inharmonicityFit = float(inhR2);
    rep.noiseSnrDb = float(snr);
    rep.confidence = float(std::clamp(0.45 * rep.decayFit + 0.25 * inhR2 + 0.3 * std::clamp(snr / 50.0, 0.0, 1.0)
                                      - (hasFundamental ? 0.0 : 0.15), 0.0, 1.0));
    if (std::abs(rep.tuningCents) > 50) rep.warnings.push_back("pitch is more than 50 cents from the mapped key");
    if (rep.confidence < 0.5) rep.warnings.push_back("low confidence measurement");
    m.confidence = rep.confidence;
    if (m.stringPhysics.source != 0) {
        const double inharmonicityQuality = std::clamp(inhR2, 0.0, 1.0);
        m.stringPhysics.confidence = float(rep.confidence * (m.stringPhysics.wireDiameterM > 0
                                       ? 0.5 * inharmonicityQuality + 0.5
                                       : 0.8));
        rep.physicalSpecConfidence = m.stringPhysics.confidence;
    }
    return true;
}

bool analyzeNoise(const AudioData& audio, NoiseMeasurement& out, std::string& error) {
    if (audio.frames() == 0) { error = "empty audio"; return false; }
    const AnalysisSignal signal = selectAnalysisSignal(audio);
    const auto& x = signal.samples;
    const size_t onset = signal.onset;
    if (onset >= x.size()) { error = "silent"; return false; }
    const size_t block = static_cast<size_t>(0.01 * audio.sampleRate);
    std::vector<double> rms;
    for (size_t i = onset; i + block <= x.size() && rms.size() < 300; i += block) {
        double e = 0;
        for (size_t k = 0; k < block; ++k) e += double(x[i + k]) * x[i + k];
        rms.push_back(std::sqrt(e / double(block)));
    }
    if (rms.empty()) { error = "too short"; return false; }
    const size_t top = size_t(std::max_element(rms.begin(), rms.end()) - rms.begin());
    size_t i = top;
    while (i < rms.size() && rms[i] > rms[top] * 0.1) ++i;
    out.amp = float(std::min(1.0, rms[top]));
    out.t60 = float(std::clamp(3.0 * double(i - top + 1) * 0.01, 0.02, 3.0));
    const Spectrum s = spectrumOf(x, onset, std::min(x.size() - onset, size_t(0.1 * audio.sampleRate)), audio.sampleRate);
    double num = 0, den = 0;
    for (size_t k = 1; k < s.mag.size(); ++k) { const double p = s.mag[k] * s.mag[k]; num += p * std::log(double(k) * s.binHz); den += p; }
    out.hz = float(std::clamp(den > 0 ? std::exp(num / den) : 500.0, 40.0, 8000.0));
    return true;
}

} // namespace sfim
