#include "MeasurementEngine/MeasurementJob.h"
#include "MeasurementEngine/Calibration.h"
#include "Core/Common.h"
#include "Core/Sha256.h"
#include <map>
#include <set>
#include <cstdio>
#include <sstream>
#include <numeric>
#include <tuple>
#include <cmath>
#include <utility>
#include <chrono>
#include <ctime>
#include <filesystem>

namespace sfim {

namespace {
template <typename Getter>
float medianFloat(const std::vector<const SampleAnalysis*>& group, Getter get, bool requirePositive = false) {
    std::vector<float> values;
    values.reserve(group.size());
    for (const auto* a : group) {
        const float v = get(*a);
        if (std::isfinite(v) && (!requirePositive || v > 0.0f)) values.push_back(v);
    }
    if (values.empty()) return 0.0f;
    const size_t mid = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + ptrdiff_t(mid), values.end());
    const float hi = values[mid];
    if (values.size() & 1u) return hi;
    const auto lo = std::max_element(values.begin(), values.begin() + ptrdiff_t(mid));
    return 0.5f * (hi + *lo);
}

SampleAnalysis aggregateRepeatedTakes(const std::vector<const SampleAnalysis*>& group) {
    const auto best = *std::max_element(group.begin(), group.end(), [](const auto* a, const auto* b) {
        return a->report.confidence < b->report.confidence;
    });
    SampleAnalysis out = *best;
    auto& n = out.model;
    n.f0 = medianFloat(group, [](const auto& a) { return a.model.f0 > 0.0f ? std::log2(a.model.f0) : 0.0f; }, true);
    if (n.f0 > 0.0f) n.f0 = std::exp2(n.f0);
    n.inharmonicity = medianFloat(group, [](const auto& a) { return a.model.inharmonicity; });
    n.detuneCents = medianFloat(group, [](const auto& a) { return a.model.detuneCents; });
    n.bridgeCoupling = medianFloat(group, [](const auto& a) { return a.model.bridgeCoupling; });
    n.attackMs = medianFloat(group, [](const auto& a) { return a.model.attackMs; });
    n.releaseT60 = medianFloat(group, [](const auto& a) { return a.model.releaseT60; });
    n.noiseT60 = medianFloat(group, [](const auto& a) { return a.model.noiseT60; });
    n.pan = medianFloat(group, [](const auto& a) { return a.model.pan; });
    n.confidence = medianFloat(group, [](const auto& a) { return a.model.confidence; });
    n.stringPhysics.speakingLengthM = medianFloat(group, [](const auto& a) { return a.model.stringPhysics.speakingLengthM; }, true);
    n.stringPhysics.linearDensityKgPerM = medianFloat(group, [](const auto& a) { return a.model.stringPhysics.linearDensityKgPerM; }, true);
    n.stringPhysics.wireDiameterM = medianFloat(group, [](const auto& a) { return a.model.stringPhysics.wireDiameterM; }, true);
    n.stringPhysics.youngsModulusPa = medianFloat(group, [](const auto& a) { return a.model.stringPhysics.youngsModulusPa; }, true);
    n.stringPhysics.tensionN = medianFloat(group, [](const auto& a) { return a.model.stringPhysics.tensionN; }, true);
    n.stringPhysics.inharmonicityResidual = medianFloat(group, [](const auto& a) { return a.model.stringPhysics.inharmonicityResidual; });
    n.stringPhysics.confidence = medianFloat(group, [](const auto& a) { return a.model.stringPhysics.confidence; });
    n.stringPhysics.source = 0;
    for (const auto* a : group) n.stringPhysics.source = std::max(n.stringPhysics.source, a->model.stringPhysics.source);
    n.strings = int(std::lround(medianFloat(group, [](const auto& a) { return float(a.model.strings); })));
    int partialCount = n.partialCount;
    for (const auto* a : group) partialCount = std::min(partialCount, a->model.partialCount);
    n.partialCount = std::clamp(partialCount, 0, kMaxPartials);
    for (int h = 0; h < n.partialCount; ++h) {
        auto& q = n.partials[size_t(h)];
        const auto part = [h](const auto& a) -> const PartialModel& { return a.model.partials[size_t(h)]; };
        q.amp = medianFloat(group, [&](const auto& a) { return part(a).amp; });
        q.cents = medianFloat(group, [&](const auto& a) { return part(a).cents; });
        q.t60Fast = medianFloat(group, [&](const auto& a) { return part(a).t60Fast; }, true);
        q.t60Mid = medianFloat(group, [&](const auto& a) { return part(a).t60Mid; }, true);
        q.t60Slow = medianFloat(group, [&](const auto& a) { return part(a).t60Slow; }, true);
        q.midMix = medianFloat(group, [&](const auto& a) { return part(a).midMix; });
        q.slowMix = medianFloat(group, [&](const auto& a) { return part(a).slowMix; });
        double sx = 0.0, cx = 0.0;
        for (const auto* a : group) { sx += std::sin(part(*a).phase); cx += std::cos(part(*a).phase); }
        q.phase = float(std::atan2(sx, cx));
    }
    for (size_t band = 0; band < n.noiseAmp.size(); ++band)
        n.noiseAmp[band] = medianFloat(group, [band](const auto& a) { return a.model.noiseAmp[band]; });

    const auto reportMedian = [&](auto getter) { return medianFloat(group, [&](const auto& a) { return getter(a.report); }); };
    out.report.f0 = reportMedian([](const auto& r) { return r.f0; });
    out.report.inharmonicity = reportMedian([](const auto& r) { return r.inharmonicity; });
    out.report.tuningCents = reportMedian([](const auto& r) { return r.tuningCents; });
    out.report.decayFit = reportMedian([](const auto& r) { return r.decayFit; });
    out.report.inharmonicityFit = reportMedian([](const auto& r) { return r.inharmonicityFit; });
    out.report.noiseSnrDb = reportMedian([](const auto& r) { return r.noiseSnrDb; });
    out.report.confidence = reportMedian([](const auto& r) { return r.confidence; });
    const size_t residualCount = best->residualGrid.size();
    if (residualCount > 0) {
        out.residualGrid.assign(residualCount, 0.0f);
        for (size_t i = 0; i < residualCount; ++i)
            out.residualGrid[i] = medianFloat(group, [i](const auto& a) {
                return i < a.residualGrid.size() ? a.residualGrid[i] : 0.0f;
            });
    }
    const size_t leftCount = best->residualLeftGrid.size();
    if (leftCount > 0) {
        out.residualLeftGrid.assign(leftCount, 0.0f);
        out.residualRightGrid.assign(leftCount, 0.0f);
        out.residualStereoPhaseGrid.assign(leftCount, 0.0f);
        for (size_t i = 0; i < leftCount; ++i) {
            out.residualLeftGrid[i] = medianFloat(group, [i](const auto& a) {
                return i < a.residualLeftGrid.size() ? a.residualLeftGrid[i] : 0.0f;
            });
            out.residualRightGrid[i] = medianFloat(group, [i](const auto& a) {
                return i < a.residualRightGrid.size() ? a.residualRightGrid[i] : 0.0f;
            });
            double sx = 0.0, cx = 0.0, weight = 0.0;
            for (const auto* a : group) if (i < a->residualStereoPhaseGrid.size()) {
                const double phase = a->residualStereoPhaseGrid[i];
                const double w = i < a->residualLeftGrid.size() && i < a->residualRightGrid.size()
                    ? std::sqrt(std::max(0.0f, a->residualLeftGrid[i] * a->residualRightGrid[i])) : 1.0;
                sx += std::sin(phase) * w; cx += std::cos(phase) * w; weight += w;
            }
            if (weight > 1.0e-12) out.residualStereoPhaseGrid[i] = float(std::atan2(sx, cx));
        }
    }
    return out;
}
} // namespace

bool MeasurementJob::start(std::vector<SampleRef> s, AnalysisSettings cfg, std::string profileName, AudioLoader l) {
    if (running.load() || s.empty()) return false;
    wait();
    samples = std::move(s);
    settings = cfg;
    name = std::move(profileName);
    loader = std::move(l);
    {
        std::lock_guard lock(mutex);
        measured.clear(); releases.clear(); pedals.clear(); noiseRecords.clear(); failed.clear(); haveProfile = false;
    }
    {
        std::lock_guard lock(statusMutex);
        fileStates.clear();
    }
    std::vector<size_t> all(samples.size());
    for (size_t i = 0; i < all.size(); ++i) all[i] = i;
    launch(std::move(all));
    return true;
}

bool MeasurementJob::retryFailed() {
    if (running.load()) return false;
    wait();
    std::vector<size_t> todo;
    { std::lock_guard lock(mutex); todo.swap(failed); }
    if (todo.empty()) return false;
    launch(std::move(todo));
    return true;
}

void MeasurementJob::launch(std::vector<size_t> todo) {
    queue = std::move(todo);
    next = 0;
    total = queue.size();
    done.store(0);
    cancelled.store(false);
    paused.store(false);
    running.store(true);
    int n = settings.threads > 0 ? settings.threads : int(std::thread::hardware_concurrency()) - 1;
    n = std::clamp(n, 1, 32);
    alive.store(n);
    {
        std::lock_guard lock(statusMutex);
        stage = MeasurementStatus::Stage::Measuring;
        assembling.clear();
        succeededCount = failedInBatch = 0;
        slots.assign(size_t(n), {});
        fileStates.resize(samples.size(), FileState::None);
        for (const size_t i : queue) fileStates[i] = FileState::Waiting;
        started = Clock::now();
        pausedTotal = {};
    }
    char text[320];
    std::snprintf(text, sizeof text,
        "=== measurement started: %zu files on %d threads | VQT %d bins/oct, up to %.0f s per file, calibration %s, compare %s ===",
        total, n, settings.binsPerOctave, settings.maxSeconds, settings.automaticCalibration ? "on" : "off",
        settings.verifier ? "on" : "off");
    log("instrument: " + name);
    log(text);
    for (int i = 0; i < n; ++i) threads.emplace_back([this, i] { worker(size_t(i)); });
}

void MeasurementJob::pause(bool p) {
    bool changed = false;
    {
        std::lock_guard lock(mutex);
        changed = running.load() && paused.load() != p;
        std::lock_guard status(statusMutex);
        paused.store(p);
        if (changed && p) pausedSince = Clock::now();
        else if (changed) pausedTotal += Clock::now() - pausedSince;
    }
    if (changed) log(p ? "paused (files already being analysed will finish)" : "resumed");
    cv.notify_all();
}
void MeasurementJob::cancel() {
    bool first = false;
    {
        std::lock_guard lock(mutex);
        first = running.load() && !cancelled.load();
        cancelled.store(true);
    }
    if (first) log("cancel requested; waiting for files already being analysed");
    cv.notify_all();
}
void MeasurementJob::wait() { for (auto& t : threads) if (t.joinable()) t.join(); threads.clear(); }

void MeasurementJob::log(const std::string& m) {
    const auto now = std::time(nullptr);
    std::lock_guard lock(statusMutex);
    char stamp[32] = {};
    // localtime is not reentrant; every call is made under statusMutex.
    if (const std::tm* local = std::localtime(&now)) std::strftime(stamp, sizeof stamp, "%H:%M:%S  ", local);
    history.push_back(stamp + m);
    if (logFile.is_open()) { logFile << history.back() << '\n'; logFile.flush(); }
}
std::vector<std::string> MeasurementJob::takeLog() {
    std::lock_guard lock(statusMutex);
    std::vector<std::string> out(history.begin() + ptrdiff_t(taken), history.end());
    taken = history.size();
    return out;
}
std::vector<std::string> MeasurementJob::logLines(size_t first) const {
    std::lock_guard lock(statusMutex);
    if (first >= history.size()) return {};
    return {history.begin() + ptrdiff_t(first), history.end()};
}
bool MeasurementJob::setLogFile(const std::string& path, std::string& error) {
    std::lock_guard lock(statusMutex);
    std::ofstream file(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::app | std::ios::binary);
    if (!file) { error = "cannot write log file: " + path; return false; }
    for (const auto& line : history) file << line << '\n';
    file.flush();
    logFile = std::move(file);
    logPath = path;
    return true;
}
std::string MeasurementJob::logFilePath() const { std::lock_guard lock(statusMutex); return logPath; }
int MeasurementJob::failedCount() const { std::lock_guard lock(mutex); return int(failed.size()); }

void MeasurementJob::step(size_t slot, const std::string& file, const char* what) {
    std::lock_guard lock(statusMutex);
    if (slot >= slots.size()) return;
    if (slots[slot].file != file) slots[slot].since = Clock::now();
    slots[slot].file = file;
    slots[slot].step = what;
}
void MeasurementJob::setFileState(size_t index, FileState state) {
    std::lock_guard lock(statusMutex);
    if (index < fileStates.size()) fileStates[index] = state;
}
MeasurementJob::FileState MeasurementJob::fileState(size_t index, const std::string& path, long long offset) const {
    std::lock_guard lock(statusMutex);
    if (index >= fileStates.size() || index >= samples.size() || samples[index].path != path || samples[index].offset != offset)
        return FileState::None;
    const auto state = fileStates[index];
    // Files never reached by a cancelled run are not "waiting" any more.
    return state == FileState::Waiting && stage == MeasurementStatus::Stage::Cancelled ? FileState::None : state;
}
void MeasurementJob::assemblyStep(const std::string& what) {
    { std::lock_guard lock(statusMutex); stage = MeasurementStatus::Stage::Assembling; assembling = what; }
    log("building profile: " + what);
}
double MeasurementJob::elapsedLocked() const {
    if (stage == MeasurementStatus::Stage::Idle) return 0;
    const bool active = stage == MeasurementStatus::Stage::Measuring || stage == MeasurementStatus::Stage::Assembling;
    const auto now = !active ? finished : paused.load() ? pausedSince : Clock::now();
    return std::max(0.0, std::chrono::duration<double>(now - started - pausedTotal).count());
}
void MeasurementJob::finish(MeasurementStatus::Stage result) {
    char text[200];
    {
        std::lock_guard lock(statusMutex);
        if (paused.load()) pausedTotal += Clock::now() - pausedSince;
        paused.store(false);
        stage = result;
        finished = Clock::now();
        const char* label = result == MeasurementStatus::Stage::Completed ? "completed"
                            : result == MeasurementStatus::Stage::Cancelled ? "cancelled" : "failed";
        std::snprintf(text, sizeof text, "=== measurement %s: %zu ok, %zu failed, %zu not processed, %.1f s ===",
                      label, succeededCount, failedInBatch, total - std::min(total, succeededCount + failedInBatch),
                      elapsedLocked());
    }
    log(text);
}
MeasurementStatus MeasurementJob::status() const {
    std::lock_guard lock(statusMutex);
    MeasurementStatus s;
    s.stage = stage;
    if (stage == MeasurementStatus::Stage::Idle) return s;
    s.total = total;
    s.done = succeededCount + failedInBatch;
    s.succeeded = succeededCount;
    s.failed = failedInBatch;
    s.elapsedSeconds = elapsedLocked();
    s.paused = paused.load();
    s.cancelling = cancelled.load() && (stage == MeasurementStatus::Stage::Measuring);
    s.assemblyStep = assembling;
    if (stage == MeasurementStatus::Stage::Measuring) {
        if (s.done > 0) s.remainingSeconds = s.elapsedSeconds / double(s.done) * double(s.total - s.done);
        for (const auto& slot : slots)
            s.workers.push_back({slot.file, slot.step,
                                 slot.file.empty() ? 0.0 : std::chrono::duration<double>(Clock::now() - slot.since).count()});
    }
    return s;
}

void MeasurementJob::worker(size_t slot) {
    ScopedNoDenormals noDenormals;
    for (;;) {
        size_t index = 0;
        {
            std::unique_lock lock(mutex);
            cv.wait(lock, [this] { return !paused.load() || cancelled.load(); });
            if (cancelled.load() || next >= queue.size()) break;
            index = queue[next++];
        }
        const SampleRef& ref = samples[index];
        setFileState(index, FileState::Running);
        std::string error;
        std::string summary;
        bool ok = false;
        const auto fileStarted = Clock::now();
        try {
            AudioData audio;
            step(slot, ref.path, "decoding");
            bool decoded = loader(ref.path, audio, error);
            if (decoded && (ref.offset > 0 || ref.end >= 0)) { // SFZ offset/end: analyse only that slice
                const auto frames = static_cast<long long>(audio.frames());
                const long long first = std::max(0LL, ref.offset);
                const long long last = ref.end >= 0 ? std::min(ref.end, frames - 1) : frames - 1;
                if (first > last) { error = "SFZ offset/end lies outside the decoded audio"; decoded = false; }
                else for (auto& channel : audio.channels) {
                    channel.erase(channel.begin() + ptrdiff_t(last + 1), channel.end());
                    channel.erase(channel.begin(), channel.begin() + ptrdiff_t(first));
                }
            }
            if (decoded) {
                step(slot, ref.path, "hashing source");
                std::string sourceHash;
                uint64_t sourceBytes = 0;
                if (!sha256File(ref.path, sourceHash, &sourceBytes))
                    log(ref.path + ": source SHA-256 could not be calculated; portability identity unavailable");
                if (ref.release || ref.pedal) {
                    NoiseMeasurement n;
                    step(slot, ref.path, "analysing noise");
                    ok = analyzeNoise(audio, n, error);
                    if (ok) {
                        MeasuredNoiseRecord record;
                        record.sourceFile = ref.path; record.sourceSha256 = sourceHash; record.sourceSizeBytes = sourceBytes;
                        record.microphone = ref.mic;
                        record.release = ref.release; record.pedal = ref.pedal;
                        record.sampleRate = int(std::lround(audio.sampleRate));
                        record.channels = int(audio.channels.size()); record.frames = audio.frames();
                        record.amplitude = n.amp; record.centreHz = n.hz; record.t60 = n.t60;
                        char line[96];
                        std::snprintf(line, sizeof line, "%s noise %.0f Hz, T60 %.2f s", ref.pedal ? "pedal" : "release",
                                      double(n.hz), double(n.t60));
                        summary = line;
                        std::lock_guard lock(mutex);
                        (ref.pedal ? pedals : releases).push_back(n);
                        noiseRecords.push_back(std::move(record));
                    }
                } else {
                    SampleAnalysis a;
                    step(slot, ref.path, "analysing note");
                    ok = analyzeNote(audio, ref, settings, a, error);
                    if (ok) {
                        a.sourceFile = ref.path; a.sourceSha256 = sourceHash; a.sourceSizeBytes = sourceBytes;
                        a.microphone = ref.mic;
                        a.velocityLow = ref.loVel; a.velocityHigh = ref.hiVel;
                        a.sampleRate = int(std::lround(audio.sampleRate));
                        a.sourceChannels = int(audio.channels.size()); a.sourceFrames = audio.frames();
                        if (settings.automaticCalibration) {
                            step(slot, ref.path, "calibrating");
                            CalibrationSettings calibration;
                            calibration.passes = settings.calibrationPasses;
                            calibration.maxCorrectionDb = settings.calibrationMaxCorrectionDb;
                            NoteModel refined;
                            CalibrationReport calibrationReport;
                            std::string calibrationError;
                            if (calibrateNoteModel(audio, a, calibration, refined, calibrationReport, calibrationError)) {
                                a.model = std::move(refined);
                                a.report.calibrationBeforeErrorDb = calibrationReport.beforeErrorDb;
                                a.report.calibrationAfterErrorDb = calibrationReport.afterErrorDb;
                                a.report.calibrationImprovementDb = calibrationReport.improvementDb;
                                a.report.calibratedPartials = calibrationReport.calibratedPartials;
                                a.report.calibrationAccepted = calibrationReport.accepted;
                                if (!calibrationReport.accepted)
                                    a.report.warnings.push_back("automatic calibration made no stable improvement; measured model retained");
                            } else {
                                a.report.warnings.push_back("automatic calibration skipped: " + calibrationError);
                            }
                        }
                        if (settings.verifier) { // optional final resynthesis metric after calibration
                            step(slot, ref.path, "comparing with original");
                            a.report.resynthesis = settings.verifier(audio, a.model);
                            if (a.report.resynthesis.compositeDb > 6.0f)
                                a.report.warnings.push_back("multi-metric resynthesis error exceeds 6 dB (objective metric, not a listening test)");
                        }
                        for (const auto& w : a.report.warnings) log("warning: " + ref.path + ": " + w);
                        char line[128];
                        std::snprintf(line, sizeof line, "key %d, f0 %.2f Hz, %+.1f ct, confidence %.2f", a.report.midi,
                                      double(a.report.f0), double(a.report.tuningCents), double(a.report.confidence));
                        summary = line;
                        std::lock_guard lock(mutex);
                        measured.push_back(std::move(a));
                    }
                }
            }
        } catch (const std::exception& e) {
            error = e.what();
            ok = false;
        }
        if (!ok) {
            std::lock_guard lock(mutex);
            failed.push_back(index);
        }
        setFileState(index, ok ? FileState::Done : FileState::Failed);
        size_t number = 0;
        {
            std::lock_guard lock(statusMutex);
            ++(ok ? succeededCount : failedInBatch);
            number = succeededCount + failedInBatch;
            if (slot < slots.size()) slots[slot] = {};
        }
        char head[96];
        std::snprintf(head, sizeof head, "[%zu/%zu] %s (%.1f s) ", number, total, ok ? "OK    " : "FAILED",
                      std::chrono::duration<double>(Clock::now() - fileStarted).count());
        log(head + ref.path + (ok ? " | " + summary : " | " + error));
        done.fetch_add(1);
    }
    if (alive.fetch_sub(1) == 1) {
        if (cancelled.load()) finish(MeasurementStatus::Stage::Cancelled);
        else {
            assemble();
            InstrumentProfile ignored;
            finish(result(ignored) ? MeasurementStatus::Stage::Completed : MeasurementStatus::Stage::Failed);
        }
        running.store(false);
    }
}

void MeasurementJob::assemble() {
    assemblyStep("grouping repeated takes");
    std::lock_guard lock(mutex);
    haveProfile = false;
    qualityWarnings.clear();
    if (measured.empty()) { log("no note could be measured"); return; }
    std::sort(measured.begin(), measured.end(), [](const auto& a, const auto& b) {
        if (a.model.midi != b.model.midi) return a.model.midi < b.model.midi;
        if (a.model.velocity != b.model.velocity) return a.model.velocity < b.model.velocity;
        if (a.model.roundRobin != b.model.roundRobin) return a.model.roundRobin < b.model.roundRobin;
        return a.report.file < b.report.file;
    });

    InstrumentProfile p;
    p.hammered = settings.stringedKeyboard; // no hammer/dampers for other instruments
    p.name = name;
    p.category = "Measured";
    p.library = measured.front().report.file;
    // Aggregate repeated takes robustly, but never average different microphone perspectives.
    using NoteKey = std::tuple<int, float, int>;
    std::map<NoteKey, std::vector<const SampleAnalysis*>> noteGroups;
    for (const auto& a : measured) noteGroups[{a.model.midi, a.model.velocity, a.model.roundRobin}].push_back(&a);
    std::vector<SampleAnalysis> aggregated;
    aggregated.reserve(noteGroups.size());
    int repeatedGroups = 0;
    for (const auto& [key, records] : noteGroups) {
        std::map<std::string, std::vector<const SampleAnalysis*>> microphones;
        for (const auto* a : records) microphones[a->microphone].push_back(a);
        auto selected = microphones.begin();
        double selectedScore = -1.0;
        for (auto it = microphones.begin(); it != microphones.end(); ++it) {
            double mean = 0.0;
            for (const auto* a : it->second) mean += a->report.confidence;
            mean /= double(it->second.size());
            // Prefer a tagged close perspective when quality is otherwise comparable.
            if (it->first == "close") mean += 0.025;
            if (mean > selectedScore) { selectedScore = mean; selected = it; }
        }
        if (microphones.size() > 1)
            qualityWarnings.push_back("multiple microphone perspectives for key " + std::to_string(std::get<0>(key))
                + "; profile uses '" + (selected->first.empty() ? std::string("untagged") : selected->first)
                + "', all takes remain in .sfimdb");
        if (selected->second.size() > 1) ++repeatedGroups;
        auto combined = aggregateRepeatedTakes(selected->second);
        aggregated.push_back(std::move(combined));
    }
    if (repeatedGroups > 0)
        qualityWarnings.push_back(std::to_string(repeatedGroups) + " repeated-take groups robustly aggregated using per-parameter medians");
    double loudest = 0, confidence = 0;
    for (const auto& a : aggregated) {
        p.notes.push_back(a.model);
        double e = 0;
        for (int i = 0; i < a.model.partialCount; ++i) e += std::pow(double(a.model.partials[size_t(i)].amp), 2);
        loudest = std::max(loudest, std::sqrt(e));
        confidence += a.model.confidence;
    }
    // One common gain keeps the library's relative dynamics intact.
    const float gain = float(loudest > 0 ? std::min(8.0, 0.2 / loudest) : 1.0);
    for (auto& n : p.notes) {
        for (auto& q : n.partials) q.amp = std::min(4.0f, q.amp * gain);
        for (auto& q : n.noiseAmp) q = std::min(2.0f, q * gain);
    }
    p.qualityScore = float(confidence / double(aggregated.size()));

    // Outliers: inharmonicity against neighbouring keys.
    for (size_t i = 0; i < p.notes.size(); ++i) {
        std::vector<float> near;
        for (const auto& n : p.notes) if (std::abs(n.midi - p.notes[i].midi) <= 4) near.push_back(n.inharmonicity);
        if (near.size() < 5) continue;
        std::nth_element(near.begin(), near.begin() + ptrdiff_t(near.size() / 2), near.end());
        const float med = near[near.size() / 2];
        if (med > 1e-5f && (p.notes[i].inharmonicity > 3 * med || p.notes[i].inharmonicity < med / 3)) {
            qualityWarnings.push_back("inharmonicity outlier at key " + std::to_string(p.notes[i].midi) + " replaced by neighbourhood median");
            p.notes[i].inharmonicity = med;
        }
    }
    std::set<int> keys;
    std::set<float> layers;
    for (const auto& n : p.notes) { keys.insert(n.midi); layers.insert(n.velocity); }
    if (*keys.rbegin() - *keys.begin() < 48) qualityWarnings.push_back("narrow key coverage: distant keys are extrapolated");
    if (layers.size() < 2) qualityWarnings.push_back("single velocity layer: dynamics come from the hammer model only");
    if (!failed.empty()) qualityWarnings.push_back(std::to_string(failed.size()) + " files could not be measured");

    assemblyStep("estimating soundboard modes");
    // Soundboard/bridge modes: robustly aggregate residual peaks across distinct
    // MIDI keys, estimate -3 dB bandwidth (Q), and retain measured stereo radiation.
    // The 48-bin/octave grid is still a finite-resolution estimate; unresolved
    // high-Q peaks are explicitly assigned lower confidence.
    std::map<int, std::vector<const SampleAnalysis*>> byMidi;
    for (const auto& a : aggregated) byMidi[a.model.midi].push_back(&a);
    const size_t gridSize = kBodyGridSize;
    std::vector<double> avg(gridSize, 0.0), leftAvg(gridSize, 0.0), rightAvg(gridSize, 0.0);
    std::vector<double> phaseSin(gridSize, 0.0), phaseCos(gridSize, 0.0), phaseWeight(gridSize, 0.0);
    std::vector<double> persistence(gridSize, 0.0);
    for (size_t g = 0; g < gridSize; ++g) {
        std::vector<float> keyValues, leftValues, rightValues;
        keyValues.reserve(byMidi.size()); leftValues.reserve(byMidi.size()); rightValues.reserve(byMidi.size());
        for (const auto& [midi, records] : byMidi) {
            float keyPeak = 0.0f, keyLeft = 0.0f, keyRight = 0.0f;
            for (const auto* a : records) {
                if (g < a->residualGrid.size()) keyPeak = std::max(keyPeak, a->residualGrid[g]);
                if (g < a->residualLeftGrid.size()) keyLeft = std::max(keyLeft, a->residualLeftGrid[g]);
                if (g < a->residualRightGrid.size()) keyRight = std::max(keyRight, a->residualRightGrid[g]);
                if (g < a->residualStereoPhaseGrid.size()
                    && g < a->residualLeftGrid.size() && g < a->residualRightGrid.size()) {
                    const double w = std::sqrt(std::max(0.0f, a->residualLeftGrid[g] * a->residualRightGrid[g]));
                    phaseSin[g] += std::sin(a->residualStereoPhaseGrid[g]) * w;
                    phaseCos[g] += std::cos(a->residualStereoPhaseGrid[g]) * w;
                    phaseWeight[g] += w;
                }
            }
            keyValues.push_back(keyPeak); leftValues.push_back(keyLeft); rightValues.push_back(keyRight);
            if (keyPeak > 0.0015f) persistence[g] += 1.0;
        }
        const auto med = [](std::vector<float>& values) -> double {
            if (values.empty()) return 0.0;
            const size_t mid = values.size() / 2;
            std::nth_element(values.begin(), values.begin() + ptrdiff_t(mid), values.end());
            return values[mid];
        };
        avg[g] = med(keyValues); leftAvg[g] = med(leftValues); rightAvg[g] = med(rightValues);
        if (!byMidi.empty()) persistence[g] /= double(byMidi.size());
    }
    std::vector<std::pair<double, size_t>> peaks;
    for (size_t g = 3; g + 3 < gridSize; ++g) {
        const size_t lo = g > 12 ? g - 12 : 0;
        const size_t hi = std::min(gridSize, g + 13);
        std::vector<double> local(avg.begin() + ptrdiff_t(lo), avg.begin() + ptrdiff_t(hi));
        const size_t mid = local.size() / 2;
        std::nth_element(local.begin(), local.begin() + ptrdiff_t(mid), local.end());
        const double baseline = local[mid];
        if (byMidi.size() >= 6 && avg[g] > avg[g - 1] && avg[g] >= avg[g + 1]
            && avg[g] > std::max(0.0015, 3.0 * baseline) && persistence[g] >= 0.35)
            peaks.emplace_back(avg[g], g);
    }
    std::sort(peaks.rbegin(), peaks.rend());
    std::vector<size_t> selectedBins;
    for (const auto& [height, g] : peaks) {
        if (selectedBins.size() >= 64) break;
        bool duplicate = false;
        for (const size_t prior : selectedBins)
            if (std::abs(ptrdiff_t(prior) - ptrdiff_t(g)) < 4) { duplicate = true; break; }
        if (duplicate) continue;

        const double hz = 50.0 * std::pow(2.0, double(g) / 48.0);
        const double halfPower = height / std::sqrt(2.0);
        size_t left = g, right = g;
        while (left > 0 && avg[left] > halfPower) --left;
        while (right + 1 < gridSize && avg[right] > halfPower) ++right;
        bool hasLeft = left < g && avg[left] <= halfPower;
        bool hasRight = right > g && avg[right] <= halfPower;
        double leftIndex = double(left), rightIndex = double(right);
        if (hasLeft && left + 1 < gridSize && avg[left + 1] != avg[left])
            leftIndex += std::clamp((halfPower - avg[left]) / (avg[left + 1] - avg[left]), 0.0, 1.0);
        if (hasRight && right > 0 && avg[right - 1] != avg[right])
            rightIndex -= std::clamp((halfPower - avg[right]) / (avg[right - 1] - avg[right]), 0.0, 1.0);
        const double fLow = 50.0 * std::pow(2.0, leftIndex / 48.0);
        const double fHigh = 50.0 * std::pow(2.0, rightIndex / 48.0);
        const double bandwidth = (hasLeft && hasRight) ? (fHigh - fLow) : 0.0;
        const double q = bandwidth > 0.0 ? std::clamp(hz / bandwidth, 3.0, 500.0) : 30.0;

        double lp = 0.0, rp = 0.0;
        for (size_t k = g > 1 ? g - 1 : 0; k <= std::min(gridSize - 1, g + 1); ++k) {
            lp += leftAvg[k] * leftAvg[k]; rp += rightAvg[k] * rightAvg[k];
        }
        float pan = -1.0f;
        float stereoPhase = 0.0f;
        if (lp + rp > 1.0e-12) {
            pan = float(std::atan2(std::sqrt(rp), std::sqrt(lp)) / (kPi * 0.5));
            if (phaseWeight[g] > 1.0e-12)
                stereoPhase = float(std::atan2(phaseSin[g], phaseCos[g]));
        }
        std::vector<double> prominenceWindow;
        const size_t prominenceLo = g > 12 ? g - 12 : 0;
        const size_t prominenceHi = std::min(gridSize, g + 13);
        prominenceWindow.assign(avg.begin() + ptrdiff_t(prominenceLo), avg.begin() + ptrdiff_t(prominenceHi));
        const size_t prominenceMid = prominenceWindow.size() / 2;
        std::nth_element(prominenceWindow.begin(), prominenceWindow.begin() + ptrdiff_t(prominenceMid), prominenceWindow.end());
        const double localProminence = height / std::max(1.0e-9, prominenceWindow[prominenceMid]);
        double confidenceScore = std::clamp(persistence[g] * std::min(1.0, (localProminence - 1.0) / 5.0), 0.0, 1.0);
        if (!hasLeft || !hasRight) confidenceScore *= 0.65;
        if (bandwidth <= 0.0 || (g - left < 2) || (right - g < 2)) confidenceScore *= 0.60;

        BodyMode mode;
        mode.hz = float(hz);
        mode.q = float(q);
        mode.gain = float(std::clamp(height * 2.5, 0.0, 0.3));
        mode.pan = pan;
        mode.stereoPhase = stereoPhase;
        mode.confidence = float(confidenceScore);
        mode.source = 1; // estimated from broadband residual PCM, not a direct modal tap measurement
        p.body.push_back(mode);
        selectedBins.push_back(g);
    }
    if (p.body.empty()) qualityWarnings.push_back("separate soundboard modes not identifiable; no synthetic modes added");
    else qualityWarnings.push_back(std::to_string(p.body.size()) + " soundboard modes estimated from persistent cross-key residual peaks; Q and stereo fields are estimates");

    const auto average = [](const std::vector<NoiseMeasurement>& v) {
        NoiseMeasurement m{0, 0, 0};
        for (const auto& n : v) { m.amp += n.amp / float(v.size()); m.hz += n.hz / float(v.size()); m.t60 += n.t60 / float(v.size()); }
        return m;
    };
    p.mechanical.thumpAmp = 0; // the measured onset residual already contains the key thump
    if (!releases.empty()) {
        const auto r = average(releases);
        p.mechanical.keyOffAmp = std::min(1.0f, r.amp * gain); p.mechanical.keyOffHz = r.hz; p.mechanical.keyOffT60 = r.t60;
    } else qualityWarnings.push_back("no release samples: key-off noise and damper times are designed defaults");
    if (!pedals.empty()) {
        const auto r = average(pedals);
        p.mechanical.pedalAmp = std::min(1.0f, r.amp * gain); p.mechanical.pedalHz = r.hz; p.mechanical.pedalT60 = r.t60;
    }
    qualityWarnings.push_back("room reverberation is not measured; default space model used");

    assemblyStep("validating profile");
    p.sortNotes();
    std::string error;
    if (!p.validate(error)) { log("profile rejected: " + error); return; }
    profile = std::move(p);
    haveProfile = true;
    for (const auto& w : qualityWarnings) log("note: " + w);
    log("profile ready: " + std::to_string(profile.notes.size()) + " note models");
}

bool MeasurementJob::result(InstrumentProfile& out) const {
    std::lock_guard lock(mutex);
    if (!haveProfile) return false;
    out = profile;
    return true;
}

std::vector<NoteReport> MeasurementJob::reports() const {
    std::lock_guard lock(mutex);
    std::vector<NoteReport> r;
    for (const auto& a : measured) r.push_back(a.report);
    return r;
}

std::string MeasurementJob::qualityReport() const {
    std::lock_guard lock(mutex);
    std::ostringstream o;
    o << "Measured notes: " << measured.size() << "   failed files: " << failed.size() << "\n";
    std::map<int, std::set<int>> velocityLayersByKey;
    for (const auto& a : measured)
        velocityLayersByKey[a.model.midi].insert(int(std::lround(a.model.velocity * 127.0f)));
    if (!velocityLayersByKey.empty()) {
        int minLayers = 127, maxLayers = 0, singleLayerKeys = 0;
        for (const auto& [key, layers] : velocityLayersByKey) {
            minLayers = std::min(minLayers, int(layers.size()));
            maxLayers = std::max(maxLayers, int(layers.size()));
            if (layers.size() < 2) ++singleLayerKeys;
        }
        o << "Key/velocity coverage: " << velocityLayersByKey.size() << " keys, " << minLayers << ".." << maxLayers
          << " measured layers/key, " << singleLayerKeys << " keys with one layer\n";
    }
    if (haveProfile) o << "Mean confidence: " << profile.qualityScore << "   body modes: " << profile.body.size() << "\n";
    for (const auto& w : qualityWarnings) o << "* " << w << "\n";
    double onset = 0, late = 0, envelope = 0, spectral = 0, stereo = 0, composite = 0, calibrationGain = 0;
    int onsets = 0, lates = 0, envelopes = 0, spectrals = 0, stereos = 0, composites = 0, calibratedNotes = 0, calibratedPartials = 0;
    for (const auto& a : measured) {
        if (a.report.resynthesis.onsetDb >= 0) { onset += a.report.resynthesis.onsetDb; ++onsets; }
        if (a.report.resynthesis.lateDb >= 0) { late += a.report.resynthesis.lateDb; ++lates; }
        if (a.report.resynthesis.envelopeDb >= 0) { envelope += a.report.resynthesis.envelopeDb; ++envelopes; }
        if (a.report.resynthesis.spectralDb >= 0) { spectral += a.report.resynthesis.spectralDb; ++spectrals; }
        if (a.report.resynthesis.stereoDb >= 0) { stereo += a.report.resynthesis.stereoDb; ++stereos; }
        if (a.report.resynthesis.compositeDb >= 0) { composite += a.report.resynthesis.compositeDb; ++composites; }
        if (a.report.calibrationAccepted) {
            calibrationGain += a.report.calibrationImprovementDb;
            ++calibratedNotes;
            calibratedPartials += a.report.calibratedPartials;
        }
    }
    if (calibratedNotes)
        o << "Automatic envelope calibration: " << calibratedNotes << " notes, " << calibratedPartials
          << " partials refined, mean error reduction " << calibrationGain / calibratedNotes << " dB\n";
    else
        o << "Automatic envelope calibration: no note required a stable update (or calibration was disabled)\n";
    if (onsets) o << "Resynthesis vs original, partial-level error: onset " << onset / onsets << " dB"
                  << (lates ? ", after 1 s " + std::to_string(late / lates) + " dB" : std::string());
    if (envelopes) o << "\nResynthesis envelope error: " << envelope / envelopes << " dB";
    if (spectrals) o << "\nResynthesis spectral error: " << spectral / spectrals << " dB";
    if (stereos) o << "\nResynthesis stereo error: " << stereo / stereos << " dB";
    if (composites) o << "\nResynthesis composite objective: " << composite / composites << " dB";
    if (composites) o << " (objective metrics; not a listening test)\n";
    o << "\nkey  f0[Hz]    B         tune[ct] decayR2 SNR[dB] conf   err0 err1 [dB]  file\n";
    for (const auto& a : measured) {
        const auto& r = a.report;
        char line[200];
        std::snprintf(line, sizeof line, "%3d  %8.2f  %.6f  %+6.1f   %.2f    %5.1f   %.2f   ", r.midi, r.f0, r.inharmonicity,
                      r.tuningCents, r.decayFit, r.noiseSnrDb, r.confidence);
        o << line;
        char err[32];
        std::snprintf(err, sizeof err, "%5.1f %5.1f      ", r.resynthesis.onsetDb, r.resynthesis.lateDb);
        o << err << r.file << "\n";
    }
    return o.str();
}

InstrumentDataset MeasurementJob::dataset() const {
    std::lock_guard lock(mutex);
    InstrumentDataset d;
    d.instrumentName = name.empty() ? "Measured Instrument" : name;
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    d.createdUnixMs = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
    d.noises = noiseRecords;
    d.notes.reserve(measured.size());
    for (const auto& a : measured) {
        MeasuredSampleRecord r;
        r.sourceFile = a.sourceFile.empty() ? a.report.file : a.sourceFile;
        r.sourceSha256 = a.sourceSha256; r.sourceSizeBytes = a.sourceSizeBytes;
        r.microphone = a.microphone;
        r.midi = a.model.midi; r.velocityLow = a.velocityLow; r.velocityHigh = a.velocityHigh;
        r.roundRobin = a.model.roundRobin; r.sampleRate = a.sampleRate;
        r.channels = a.sourceChannels; r.frames = a.sourceFrames;
        r.velocity = a.model.velocity; r.f0 = a.model.f0; r.inharmonicity = a.model.inharmonicity;
        r.tuningCents = a.report.tuningCents; r.detuneCents = a.model.detuneCents;
        r.stringCount = a.model.strings; r.bridgeCoupling = a.model.bridgeCoupling;
        r.pan = a.model.pan; r.attackMs = a.model.attackMs; r.releaseT60 = a.model.releaseT60; r.noiseT60 = a.model.noiseT60;
        r.noiseBands = a.model.noiseAmp; r.confidence = a.report.confidence; r.decayFit = a.report.decayFit;
        r.inharmonicityFit = a.report.inharmonicityFit; r.noiseSnrDb = a.report.noiseSnrDb;
        r.stereoCorrelation = a.report.stereoCorrelation; r.selectedChannel = a.report.selectedChannel;
        r.stringPhysics = a.model.stringPhysics; r.partialCount = a.model.partialCount;
        r.partials.assign(a.model.partials.begin(), a.model.partials.begin() + a.model.partialCount);
        r.bodyResidualGrid = a.residualGrid;
        r.bodyLeftResidualGrid = a.residualLeftGrid;
        r.bodyRightResidualGrid = a.residualRightGrid;
        r.bodyStereoPhaseGrid = a.residualStereoPhaseGrid;
        if (a.model.partialCount > 0) {
            double fast = 0, mid = 0, slow = 0, mm = 0, sm = 0;
            for (int i = 0; i < a.model.partialCount; ++i) {
                const auto& p = a.model.partials[size_t(i)];
                fast += p.t60Fast; mid += p.t60Mid; slow += p.t60Slow; mm += p.midMix; sm += p.slowMix;
            }
            const double inv = 1.0 / double(a.model.partialCount);
            r.meanT60Fast = float(fast * inv); r.meanT60Mid = float(mid * inv); r.meanT60Slow = float(slow * inv);
            r.meanMidMix = float(mm * inv); r.meanSlowMix = float(sm * inv);
        }
        r.calibrationAccepted = a.report.calibrationAccepted;
        r.calibrationBeforeErrorDb = a.report.calibrationBeforeErrorDb;
        r.calibrationAfterErrorDb = a.report.calibrationAfterErrorDb;
        r.calibrationImprovementDb = a.report.calibrationImprovementDb;
        r.resynthesisOnsetDb = a.report.resynthesis.onsetDb; r.resynthesisLateDb = a.report.resynthesis.lateDb;
        r.resynthesisEnvelopeDb = a.report.resynthesis.envelopeDb; r.resynthesisSpectralDb = a.report.resynthesis.spectralDb;
        r.resynthesisStereoDb = a.report.resynthesis.stereoDb; r.resynthesisCompositeDb = a.report.resynthesis.compositeDb;
        r.resynthesisAlignmentMs = a.report.resynthesis.alignmentMs;
        d.notes.push_back(std::move(r));
    }
    return d;
}

bool MeasurementJob::saveDataset(const std::string& path, std::string& error) const {
    if (running.load()) { error = "cannot save dataset while measurement is running"; return false; }
    const auto snapshot = dataset();
    if (snapshot.notes.empty() && snapshot.noises.empty()) { error = "no measurement records to save"; return false; }
    return snapshot.saveFile(path, error);
}

} // namespace sfim
