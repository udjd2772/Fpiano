#include "MeasurementEngine/Calibration.h"
#include "Core/Common.h"
#include "MeasurementEngine/Spectral.h"
#include <array>
#include <cmath>
#include <limits>

namespace sfim {
namespace {
constexpr std::array<double, 12> kWindowTimes{
    0.045, 0.075, 0.115, 0.17, 0.25, 0.36,
    0.50, 0.68, 0.90, 1.20, 1.65, 2.20
};
constexpr double kLn1000 = 6.907755278982137;

struct EnvelopePoint { double seconds = 0.0, level = 0.0; };
struct DecayParams {
    double fast = 0.12, mid = 0.8, slow = 4.0;
    double midMix = 0.0, slowMix = 0.3, amp = 0.0;
};

std::vector<float> chooseChannel(const AudioData& audio, int preferred) {
    if (audio.channels.empty()) return {};
    if (preferred >= 0 && preferred < int(audio.channels.size())) {
        const auto& channel = audio.channels[size_t(preferred)];
        if (!channel.empty()) return channel;
    }
    size_t best = 0;
    double bestEnergy = -1.0;
    for (size_t c = 0; c < audio.channels.size(); ++c) {
        double energy = 0.0;
        for (float x : audio.channels[c]) if (std::isfinite(x)) energy += double(x) * x;
        if (energy > bestEnergy) { bestEnergy = energy; best = c; }
    }
    return audio.channels[best];
}

size_t findOnset(const std::vector<float>& x) {
    float peak = 0.0f;
    for (float v : x) if (std::isfinite(v)) peak = std::max(peak, std::abs(v));
    if (peak < 1.0e-7f) return x.size();
    const float threshold = std::max(1.0e-7f, peak * 0.02f);
    for (size_t i = 0; i < x.size(); ++i)
        if (std::isfinite(x[i]) && std::abs(x[i]) >= threshold) return i;
    return x.size();
}

double decayShape(const DecayParams& p, double t) {
    const double mid = std::clamp(p.midMix, 0.0, 1.0);
    const double slow = std::clamp(p.slowMix, 0.0, 1.0 - mid);
    const double fast = std::max(0.0, 1.0 - mid - slow);
    return fast * std::exp(-kLn1000 * t / p.fast)
         + mid  * std::exp(-kLn1000 * t / p.mid)
         + slow * std::exp(-kLn1000 * t / p.slow);
}

struct FitResult { double error = std::numeric_limits<double>::infinity(); DecayParams params; };

FitResult evaluate(const std::vector<EnvelopePoint>& points, DecayParams candidate,
                   double originalAmp, double maxCorrectionDb, bool refineLevel) {
    FitResult out;
    candidate.fast = std::clamp(candidate.fast, 0.02, 2.5);
    candidate.mid = std::clamp(candidate.mid, std::max(0.03, candidate.fast * 1.05), 12.0);
    candidate.slow = std::clamp(candidate.slow, std::max(0.06, candidate.mid * 1.05), 40.0);
    candidate.midMix = std::clamp(candidate.midMix, 0.0, 0.95);
    candidate.slowMix = std::clamp(candidate.slowMix, 0.0, 1.0 - candidate.midMix);

    double numerator = 0.0, denominator = 0.0;
    for (const auto& point : points) {
        const double shape = decayShape(candidate, point.seconds);
        const double weight = std::sqrt(std::max(0.02, point.level));
        numerator += weight * weight * point.level * shape;
        denominator += weight * weight * shape * shape;
    }
    if (denominator <= 1.0e-20) return out;
    const double fittedAmp = numerator / denominator;
    const double maxScale = std::pow(10.0, maxCorrectionDb / 20.0);
    candidate.amp = refineLevel
        ? std::clamp(fittedAmp, originalAmp / maxScale, originalAmp * maxScale)
        : originalAmp;

    double sum = 0.0, weightSum = 0.0;
    for (const auto& point : points) {
        const double predicted = std::max(1.0e-9, candidate.amp * decayShape(candidate, point.seconds));
        const double observed = std::max(1.0e-9, point.level);
        const double errorDb = 20.0 * std::log10(predicted / observed);
        const double weight = std::sqrt(std::max(0.02, point.level));
        // Huber-like cap prevents one transient/outlier window dominating the fit.
        const double absolute = std::abs(errorDb);
        const double robust = absolute <= 6.0 ? errorDb * errorDb : 12.0 * absolute - 36.0;
        sum += weight * robust;
        weightSum += weight;
    }
    out.error = weightSum > 0.0 ? std::sqrt(sum / weightSum) : std::numeric_limits<double>::infinity();
    out.params = candidate;
    return out;
}

} // namespace

bool calibrateNoteModel(const AudioData& source, const SampleAnalysis& measured,
                        const CalibrationSettings& settings, NoteModel& output,
                        CalibrationReport& report, std::string& error) {
    report = {};
    if (!(source.sampleRate >= 8000.0) || source.frames() < 2048 || source.channels.empty()) {
        error = "source recording is empty or has an unsupported sample rate";
        return false;
    }
    const NoteModel& original = measured.model;
    if (original.partialCount <= 0 || original.partialCount > kMaxPartials) {
        error = "measured note has no valid partial model";
        return false;
    }
    const auto signal = chooseChannel(source, measured.report.selectedChannel);
    if (signal.size() < 2048) { error = "selected source channel is too short"; return false; }
    const size_t onset = findOnset(signal);
    if (onset >= signal.size()) { error = "no usable onset found in source recording"; return false; }

    output = original;
    const int passes = std::clamp(settings.passes, 1, 4);
    const double maxCorrectionDb = std::clamp(double(settings.maxCorrectionDb), 0.0, 8.0);
    const double maxSeconds = double(signal.size() - onset) / source.sampleRate;
    double allBefore = 0.0, allWeight = 0.0;
    double acceptedBefore = 0.0, acceptedAfter = 0.0, acceptedWeight = 0.0;

    for (int h = 0; h < original.partialCount; ++h) {
        const auto& partial = original.partials[size_t(h)];
        if (partial.amp <= 1.0e-6f) continue;
        ++report.examinedPartials;
        if (original.confidence < settings.minimumConfidence || measured.report.confidence < settings.minimumConfidence) {
            ++report.skippedLowConfidence;
            continue;
        }
        const double harmonic = double(h + 1);
        const double B = std::clamp(double(original.inharmonicity), 0.0, 0.05);
        const double law = harmonic * original.f0 * std::sqrt((1.0 + B * harmonic * harmonic) / (1.0 + B));
        const double frequency = law * std::pow(2.0, double(partial.cents) / 1200.0);
        if (!(frequency >= 20.0 && frequency < source.sampleRate * 0.43)) continue;
        const int window = int(std::clamp(std::round(8.0 * source.sampleRate / frequency), 2048.0, 16384.0));
        std::vector<EnvelopePoint> points;
        points.reserve(kWindowTimes.size());
        double peak = 0.0;
        std::array<double, kWindowTimes.size()> raw{};
        for (size_t ti = 0; ti < kWindowTimes.size(); ++ti) {
            const double t = kWindowTimes[ti];
            if (t + double(window) / source.sampleRate > maxSeconds) continue;
            const ptrdiff_t start = ptrdiff_t(onset) + ptrdiff_t(std::llround(t * source.sampleRate));
            if (start < 0 || start + window > ptrdiff_t(signal.size())) continue;
            const double level = std::abs(probe(signal, start, window, frequency, source.sampleRate));
            if (!std::isfinite(level)) continue;
            raw[ti] = level;
            peak = std::max(peak, level);
        }
        if (peak < 1.0e-7) continue;
        for (size_t ti = 0; ti < kWindowTimes.size(); ++ti) {
            if (raw[ti] >= peak * 0.012 && raw[ti] > 1.0e-8)
                points.push_back({kWindowTimes[ti], raw[ti]});
        }
        if (points.size() < 4) continue;

        DecayParams params{partial.t60Fast, partial.t60Mid, partial.t60Slow,
                           partial.midMix, partial.slowMix, partial.amp};
        FitResult best = evaluate(points, params, partial.amp, maxCorrectionDb, settings.refineLevel);
        if (!std::isfinite(best.error)) continue;
        const double before = best.error;

        if (settings.refineDecay) {
            constexpr std::array<double, 5> scales{0.72, 0.88, 1.0, 1.14, 1.36};
            for (int pass = 0; pass < passes; ++pass) {
                for (int parameter = 0; parameter < 3; ++parameter) {
                    FitResult local = best;
                    for (double scale : scales) {
                        DecayParams candidate = best.params;
                        double* target = parameter == 0 ? &candidate.fast : parameter == 1 ? &candidate.mid : &candidate.slow;
                        *target *= scale;
                        const auto fit = evaluate(points, candidate, partial.amp, maxCorrectionDb, settings.refineLevel);
                        if (fit.error < local.error) local = fit;
                    }
                    best = local;
                }
                // Small bounded mix refinements; preserve non-negative energy weights.
                for (int parameter = 0; parameter < 2; ++parameter) {
                    FitResult local = best;
                    for (double delta : {-0.08, -0.04, 0.0, 0.04, 0.08}) {
                        DecayParams candidate = best.params;
                        if (parameter == 0) candidate.midMix += delta;
                        else candidate.slowMix += delta;
                        const auto fit = evaluate(points, candidate, partial.amp, maxCorrectionDb, settings.refineLevel);
                        if (fit.error < local.error) local = fit;
                    }
                    best = local;
                }
            }
        } else {
            // Level-only calibration still solves the bounded least-squares gain.
            best = evaluate(points, params, partial.amp, maxCorrectionDb, settings.refineLevel);
        }

        const double improvement = before - best.error;
        allBefore += before * double(points.size());
        allWeight += double(points.size());
        if (improvement > 0.08) {
            acceptedBefore += before * double(points.size());
            acceptedAfter += best.error * double(points.size());
            acceptedWeight += double(points.size());
            auto& target = output.partials[size_t(h)];
            target.t60Fast = float(best.params.fast);
            target.t60Mid = float(best.params.mid);
            target.t60Slow = float(best.params.slow);
            target.midMix = float(best.params.midMix);
            target.slowMix = float(best.params.slowMix);
            if (settings.refineLevel) target.amp = float(best.params.amp);
            ++report.calibratedPartials;
        }
    }

    if (allWeight <= 0.0) {
        error = "not enough clean envelope windows for automatic calibration";
        output = original;
        return false;
    }
    if (acceptedWeight > 0.0) {
        report.beforeErrorDb = float(acceptedBefore / acceptedWeight);
        report.afterErrorDb = float(acceptedAfter / acceptedWeight);
    } else {
        report.beforeErrorDb = report.afterErrorDb = float(allBefore / allWeight);
    }
    report.improvementDb = report.beforeErrorDb - report.afterErrorDb;
    report.accepted = report.calibratedPartials > 0 && report.improvementDb > 0.05f;
    if (!report.accepted) {
        output = original;
        report.afterErrorDb = report.beforeErrorDb;
        report.improvementDb = 0.0f;
        report.note = "no stable improvement; original measurement retained";
    } else {
        report.note = "partial envelopes refined against multi-window source measurements";
    }
    return true;
}

} // namespace sfim
