#include "Validation/Resynthesis.h"
#include "Core/Common.h"
#include "MeasurementEngine/Spectral.h"
#include "MeasurementEngine/TakeAlignment.h"
#include "SynthesisEngine/Engine.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <numeric>

namespace sfim {
namespace {
size_t onsetOf(const AudioData& audio) {
    if (audio.channels.empty()) return 0;
    const size_t frames = audio.frames();
    double peak = 0.0;
    for (const auto& ch : audio.channels)
        for (const float x : ch) if (std::isfinite(x)) peak = std::max(peak, std::abs(double(x)));
    if (peak <= 1.0e-12) return frames;
    const double threshold = peak * 0.02;
    for (size_t i = 0; i < frames; ++i) {
        double e = 0.0;
        for (const auto& ch : audio.channels) if (i < ch.size() && std::isfinite(ch[i])) e += double(ch[i]) * ch[i];
        if (std::sqrt(e / double(audio.channels.size())) >= threshold) return i;
    }
    return frames;
}

double rms(const AudioData& audio, size_t start, size_t length) {
    if (audio.channels.empty() || start >= audio.frames() || length == 0) return 0.0;
    const size_t end = std::min(audio.frames(), start + length);
    double e = 0.0; size_t n = 0;
    for (const auto& ch : audio.channels) {
        const size_t stop = std::min(end, ch.size());
        for (size_t i = start; i < stop; ++i) {
            const double x = std::isfinite(ch[i]) ? ch[i] : 0.0;
            e += x * x; ++n;
        }
    }
    return n ? std::sqrt(e / double(n)) : 0.0;
}

double toDb(double x) { return 20.0 * std::log10(std::max(1.0e-7, x)); }

/** RMS level of each channel at one partial; independent of stereo phase. */
double partialLevel(const AudioData& audio, size_t start, int length, double hz, double sr) {
    if (audio.channels.empty()) return 0.0;
    double e = 0.0;
    for (const auto& channel : audio.channels) {
        const auto z = probe(channel, ptrdiff_t(start), length, hz, sr);
        e += std::norm(z) / double(audio.channels.size());
    }
    return std::sqrt(e);
}

float comparePartials(const AudioData& original, const AudioData& synth, const NoteModel& model,
                      size_t originalStart, size_t synthStart, int window, double sr) {
    if (originalStart + size_t(window) > original.frames() || synthStart + size_t(window) > synth.frames()) return -1.0f;
    double error = 0.0, weight = 0.0, strongest = 0.0;
    std::vector<std::pair<double, double>> levels;
    for (int h = 1; h <= model.partialCount; ++h) {
        const auto& q = model.partials[size_t(h - 1)];
        if (q.amp <= 0.0f) continue;
        const double B = model.inharmonicity;
        const double f = h * model.f0 * std::sqrt((1.0 + B * h * h) / (1.0 + B)) * std::pow(2.0, q.cents / 1200.0);
        if (f >= sr * 0.45) break;
        const double x = partialLevel(original, originalStart, window, f, sr);
        const double y = partialLevel(synth, synthStart, window, f, sr);
        levels.emplace_back(x, y);
        strongest = std::max(strongest, x);
    }
    for (const auto& [x, y] : levels) {
        if (x < strongest * 0.003) continue;
        error += std::min(40.0, std::abs(toDb(y) - toDb(x))) * x;
        weight += x;
    }
    return weight > 0.0 ? float(error / weight) : -1.0f;
}

float compareEnvelope(const AudioData& original, const AudioData& synth, size_t a, size_t b,
                      double sr, int& windows) {
    double weighted = 0.0, weight = 0.0;
    const size_t available = std::min(original.frames() - std::min(a, original.frames()),
                                       synth.frames() - std::min(b, synth.frames()));
    if (available < size_t(sr * 0.1)) return -1.0f;
    const double originalPeak = [&] {
        double p = 0; for (size_t i = 0; i < available; i += 16) p = std::max(p, rms(original, a + i, 16)); return p;
    }();
    const std::array<int, 3> windowsMs{10, 40, 160};
    for (const int ms : windowsMs) {
        const size_t win = std::max<size_t>(16, size_t(std::llround(sr * ms / 1000.0)));
        const size_t hop = std::max<size_t>(8, win / 2);
        if (win >= available) continue;
        for (size_t offset = 0; offset + win <= available; offset += hop) {
            const double x = rms(original, a + offset, win);
            if (x < originalPeak * 0.001) continue;
            const double y = rms(synth, b + offset, win);
            const double w = std::sqrt(x);
            weighted += std::min(48.0, std::abs(toDb(x) - toDb(y))) * w;
            weight += w;
            ++windows;
        }
    }
    return weight > 0.0 ? float(weighted / weight) : -1.0f;
}

float compareStereo(const AudioData& original, const AudioData& synth, size_t a, size_t b,
                    size_t length) {
    if (original.channels.size() < 2 || synth.channels.size() < 2) return -1.0f;
    const auto channelRms = [](const AudioData& d, size_t c, size_t start, size_t n) {
        if (c >= d.channels.size() || start >= d.channels[c].size()) return 0.0;
        const auto& ch = d.channels[c];
        const size_t end = std::min(ch.size(), start + n);
        double e = 0; for (size_t i = start; i < end; ++i) { const double x = ch[i]; e += x*x; }
        return end > start ? std::sqrt(e / double(end - start)) : 0.0;
    };
    const double ol = channelRms(original, 0, a, length), orr = channelRms(original, 1, a, length);
    const double sl = channelRms(synth, 0, b, length), srr = channelRms(synth, 1, b, length);
    const double balanceError = std::abs(toDb(orr + 1.0e-12) - toDb(ol + 1.0e-12)
                                        - (toDb(srr + 1.0e-12) - toDb(sl + 1.0e-12)));
    const auto corr = [](const std::vector<float>& l, const std::vector<float>& r, size_t start, size_t n) {
        const size_t end = std::min({l.size(), r.size(), start + n});
        if (start >= end) return 0.0;
        double ll=0,rr=0,lr=0;
        for (size_t i=start;i<end;++i) { const double x=l[i],y=r[i]; ll+=x*x;rr+=y*y;lr+=x*y; }
        return ll>1.0e-16 && rr>1.0e-16 ? lr/std::sqrt(ll*rr) : 0.0;
    };
    const double corrError = 6.0 * std::abs(corr(original.channels[0], original.channels[1], a, length)
                                         - corr(synth.channels[0], synth.channels[1], b, length));
    return float(0.7 * std::min(48.0, balanceError) + 0.3 * std::min(12.0, corrError));
}
} // namespace

ResynthesisScore scoreResynthesis(const AudioData& original, const NoteModel& model) {
    ResynthesisScore score;
    const double sr = original.sampleRate;
    if (original.frames() == 0 || original.channels.empty() || model.partialCount == 0 || sr < 8000.0) return score;

    InstrumentProfile profile;
    profile.name = "verify";
    profile.hammered = false;
    profile.notes = {model};
    auto engine = std::make_unique<Engine>();
    Engine::Options options;
    options.sampleRate = sr;
    options.workerThreads = 0;
    engine->prepare(options);
    for (const auto id : {Param::Resonance, Param::Sympathetic, Param::HammerNoise, Param::MechanicalNoise,
                          Param::PedalNoise, Param::Reverb}) engine->parameters().set(id, 0.0f);
    engine->setProfile(std::make_unique<InstrumentProfile>(profile));

    const size_t length = std::min(original.frames(), static_cast<size_t>(3.0 * sr));
    AudioData synthAudio;
    synthAudio.sampleRate = sr;
    synthAudio.channels = {std::vector<float>(length), std::vector<float>(length)};
    std::vector<double> renderL(length), renderR(length);
    const int velocity = std::clamp(int(std::lround(model.velocity * 127.0f)), 1, 127);
    const auto on = MidiEvent::noteOn(model.midi, velocity);
    engine->process(renderL.data(), renderR.data(), int(length), &on, 1);
    for (size_t i = 0; i < length; ++i) {
        synthAudio.channels[0][i] = float(renderL[i]);
        synthAudio.channels[1][i] = float(renderR[i]);
    }

    const auto alignment = alignRepeatedTakes(original, synthAudio, 60.0, 0.1);
    const size_t originalOnset = onsetOf(original);
    const size_t synthOnset = onsetOf(synthAudio);
    size_t a = originalOnset, b = synthOnset;
    if (alignment.valid) {
        a = alignment.referenceStartFrame;
        b = alignment.takeStartFrame;
        score.alignmentMs = float(1000.0 * double(alignment.lagFrames) / sr);
    }
    const size_t compareLength = std::min({original.frames() - std::min(a, original.frames()),
                                           synthAudio.frames() - std::min(b, synthAudio.frames()),
                                           size_t(2.5 * sr)});
    if (compareLength < size_t(sr * 0.1)) return score;
    const int partialWindow = int(std::clamp(8.0 / std::max(20.0f, model.f0), 0.05, 0.3) * sr);
    score.onsetDb = comparePartials(original, synthAudio, model, a + size_t(0.02 * sr),
                                    b + size_t(0.02 * sr), partialWindow, sr);
    score.lateDb = comparePartials(original, synthAudio, model, a + size_t(1.0 * sr),
                                   b + size_t(1.0 * sr), partialWindow, sr);
    score.envelopeDb = compareEnvelope(original, synthAudio, a, b, sr, score.comparedWindows);
    score.spectralDb = score.onsetDb >= 0.0f && score.lateDb >= 0.0f
        ? 0.5f * (score.onsetDb + score.lateDb) : std::max(score.onsetDb, score.lateDb);
    score.stereoDb = compareStereo(original, synthAudio, a, b, std::min(compareLength, size_t(0.5 * sr)));
    if (score.envelopeDb >= 0.0f && score.spectralDb >= 0.0f && score.stereoDb >= 0.0f)
        score.compositeDb = 0.4f * score.envelopeDb + 0.4f * score.spectralDb + 0.2f * score.stereoDb;
    else if (score.envelopeDb >= 0.0f && score.spectralDb >= 0.0f)
        score.compositeDb = 0.5f * score.envelopeDb + 0.5f * score.spectralDb;
    else if (score.envelopeDb >= 0.0f) score.compositeDb = score.envelopeDb;
    else score.compositeDb = score.spectralDb;
    return score;
}

} // namespace sfim
