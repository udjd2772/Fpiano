#include "MeasurementEngine/InstrumentDataset.h"
#include "Core/Sha256.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <charconv>
#include <set>
#include <system_error>
#include <numeric>
#include <tuple>

namespace fs = std::filesystem;

namespace sfim {
namespace {
fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
Json arr(std::initializer_list<double> values) { Json j = Json::array(); for (double v : values) j.push(Json(v)); return j; }
Json number(double v) { return Json(std::isfinite(v) ? v : 0.0); }
double at(const Json& j, size_t i, double fallback = 0.0) {
    return j.isArray() && i < j.elements().size() ? j.elements()[i].num(fallback) : fallback;
}
bool finiteRange(double v, double lo, double hi) { return std::isfinite(v) && v >= lo && v <= hi; }
std::string trim(std::string s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t");
    return s.substr(first, last - first + 1);
}
bool parseCsvNumber(const std::string& token, double& value) {
    const std::string clean = trim(token);
    if (clean.empty()) return false;
    const auto result = std::from_chars(clean.data(), clean.data() + clean.size(), value, std::chars_format::general);
    return result.ec == std::errc{} && result.ptr == clean.data() + clean.size() && std::isfinite(value);
}
}

bool StringGeometryDatabase::loadCsvFile(const std::string& path, std::string& error) {
    std::ifstream in(u8path(path), std::ios::binary);
    if (!in) { error = "cannot open string geometry CSV: " + path; return false; }
    std::map<int, StringGeometryEntry> parsed;
    std::string line;
    size_t lineNumber = 0;
    while (std::getline(in, line)) {
        ++lineNumber;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::vector<std::string> fields;
        std::stringstream ss(line);
        std::string field;
        while (std::getline(ss, field, ',')) fields.push_back(field);
        if (fields.size() == 6 && trim(fields[0]) == "midi") continue;
        if (fields.size() != 6) { error = "expected 6 CSV fields at line " + std::to_string(lineNumber); return false; }
        double v[6]{};
        for (size_t i = 0; i < 6; ++i) {
            if (!parseCsvNumber(fields[i], v[i])) { error = "invalid numeric field at line " + std::to_string(lineNumber); return false; }
        }
        StringGeometryEntry e;
        e.midi = int(v[0]); e.speakingLengthM = float(v[1]); e.linearDensityKgPerM = float(v[2]);
        e.wireDiameterM = float(v[3]); e.youngsModulusPa = float(v[4]); e.source = int(v[5]);
        if (v[0] != e.midi || e.midi < 0 || e.midi > 127
            || !finiteRange(e.speakingLengthM, 0.05, 2.5)
            || !finiteRange(e.linearDensityKgPerM, 1.0e-6, 0.1)
            || !finiteRange(e.wireDiameterM, 1.0e-4, 0.02)
            || !(e.youngsModulusPa == 0.0f || finiteRange(e.youngsModulusPa, 1.0e9, 5.0e11))
            || v[5] != e.source || (e.source != 1 && e.source != 2)) {
            error = "geometry value outside allowed range at line " + std::to_string(lineNumber); return false;
        }
        if (!parsed.emplace(e.midi, e).second) { error = "duplicate MIDI key at line " + std::to_string(lineNumber); return false; }
    }
    if (!in.eof()) { error = "error reading string geometry CSV"; return false; }
    if (parsed.empty()) { error = "string geometry CSV contains no key rows"; return false; }
    entries = std::move(parsed);
    error.clear();
    return true;
}

bool StringGeometryDatabase::saveCsvFile(const std::string& path, std::string& error) const {
    if (entries.empty()) { error = "no string geometry entries to save"; return false; }
    std::ofstream out(u8path(path), std::ios::binary | std::ios::trunc);
    if (!out) { error = "cannot write string geometry CSV: " + path; return false; }
    out << "midi,speaking_length_m,linear_density_kg_per_m,wire_diameter_m,youngs_modulus_pa,source\n";
    out.precision(9);
    for (const auto& [key, e] : entries)
        out << key << ',' << e.speakingLengthM << ',' << e.linearDensityKgPerM << ',' << e.wireDiameterM
            << ',' << e.youngsModulusPa << ',' << e.source << '\n';
    if (!out) { error = "failed writing string geometry CSV: " + path; return false; }
    error.clear();
    return true;
}

bool StringGeometryDatabase::lookup(int midi, StringPhysicalModel& out) const {
    const auto it = entries.find(midi);
    if (it == entries.end()) return false;
    const auto& e = it->second;
    out = {};
    out.speakingLengthM = e.speakingLengthM;
    out.linearDensityKgPerM = e.linearDensityKgPerM;
    out.wireDiameterM = e.wireDiameterM;
    out.youngsModulusPa = e.youngsModulusPa;
    out.source = e.source;
    return true;
}

bool InstrumentDataset::validate(std::string& error) const {
    const auto bad = [&error](const char* why) { error = why; return false; };
    if (formatVersion != kFormatVersion) return bad("unsupported measurement dataset version");
    if (instrumentName.empty() || instrumentName.size() > 1024) return bad("invalid dataset name");
    if (notes.size() > 100000 || noises.size() > 10000 || impactResponses.size() > 128) return bad("dataset record limit exceeded");
    for (const auto& impact : impactResponses) { std::string impactError; if (!validateImpactResponseRecord(impact, impactError)) { error = "invalid impact response: " + impactError; return false; } }
    for (const auto& r : notes) {
        if (r.sourceFile.empty() || r.sourceFile.size() > 32768) return bad("invalid note source path");
        if ((!r.sourceSha256.empty() && !isSha256Hex(r.sourceSha256)) || r.sourceSizeBytes > 1000000000000ull) return bad("invalid note asset identity");
        if (r.midi < 0 || r.midi > 127 || r.velocityLow < 1 || r.velocityHigh > 127 || r.velocityLow > r.velocityHigh)
            return bad("invalid note key or velocity mapping");
        if (r.roundRobin < 0 || r.sampleRate < 8000 || r.sampleRate > 768000 || r.channels < 1 || r.channels > 8 || r.frames == 0)
            return bad("invalid source audio metadata");
        if (!finiteRange(r.velocity, 0.0, 1.0) || !finiteRange(r.f0, 0.0, 24000.0)
            || !finiteRange(r.inharmonicity, 0.0, 0.05) || !finiteRange(r.tuningCents, -2400.0, 2400.0)
            || !finiteRange(r.detuneCents, -100.0, 100.0) || !finiteRange(r.bridgeCoupling, 0.0, 0.1)
            || !finiteRange(r.pan, -1.0, 1.0) || !finiteRange(r.attackMs, 0.0, 5000.0)
            || !finiteRange(r.releaseT60, 0.0, 30.0) || !finiteRange(r.noiseT60, 0.0, 10.0)
            || !finiteRange(r.confidence, 0.0, 1.0) || !finiteRange(r.decayFit, 0.0, 1.0)
            || !finiteRange(r.inharmonicityFit, 0.0, 1.0) || !finiteRange(r.noiseSnrDb, -200.0, 200.0)
            || !finiteRange(r.stereoCorrelation, -1.0, 1.0) || r.selectedChannel < 0 || r.selectedChannel >= r.channels
            || r.partialCount < 0 || r.partialCount > kMaxPartials
            || !finiteRange(r.meanT60Fast, 0.0, 60.0) || !finiteRange(r.meanT60Mid, 0.0, 60.0)
            || !finiteRange(r.meanT60Slow, 0.0, 60.0) || !finiteRange(r.meanMidMix, 0.0, 1.0)
            || !finiteRange(r.meanSlowMix, 0.0, 1.0)
            || r.partials.size() != static_cast<size_t>(r.partialCount) || r.partials.size() > kMaxPartials
            || r.bodyResidualGrid.size() > kMaxDatasetBodyResidualBins
            || r.bodyLeftResidualGrid.size() > kMaxDatasetBodyResidualBins
            || r.bodyRightResidualGrid.size() > kMaxDatasetBodyResidualBins
            || r.bodyStereoPhaseGrid.size() > kMaxDatasetBodyResidualBins
            || (!r.bodyLeftResidualGrid.empty() && r.bodyLeftResidualGrid.size() != r.bodyResidualGrid.size())
            || (!r.bodyRightResidualGrid.empty() && r.bodyRightResidualGrid.size() != r.bodyResidualGrid.size())
            || (!r.bodyStereoPhaseGrid.empty() && r.bodyStereoPhaseGrid.size() != r.bodyResidualGrid.size())
            || !finiteRange(r.calibrationBeforeErrorDb, -1.0, 300.0)
            || !finiteRange(r.calibrationAfterErrorDb, -1.0, 300.0)
            || !finiteRange(r.calibrationImprovementDb, -300.0, 300.0)
            || !finiteRange(r.resynthesisOnsetDb, -1.0, 300.0) || !finiteRange(r.resynthesisLateDb, -1.0, 300.0)
            || !finiteRange(r.resynthesisEnvelopeDb, -1.0, 300.0) || !finiteRange(r.resynthesisSpectralDb, -1.0, 300.0)
            || !finiteRange(r.resynthesisStereoDb, -1.0, 300.0) || !finiteRange(r.resynthesisCompositeDb, -1.0, 300.0)
            || !finiteRange(r.resynthesisAlignmentMs, -1000.0, 1000.0))
            return bad("invalid measured note parameters");
        for (const float band : r.noiseBands) if (!finiteRange(band, 0.0, 2.0)) return bad("invalid measured noise-band amplitude");
        for (const auto& p : r.partials) {
            if (!finiteRange(p.amp, 0.0, 4.0) || !finiteRange(p.cents, -200.0, 200.0)
                || !finiteRange(p.t60Fast, 0.005, 120.0) || !finiteRange(p.t60Mid, 0.005, 120.0)
                || !finiteRange(p.t60Slow, 0.005, 120.0) || !finiteRange(p.midMix, 0.0, 1.0)
                || !finiteRange(p.slowMix, 0.0, 1.0) || p.midMix + p.slowMix > 1.00001f
                || !finiteRange(p.phase, -7.0, 7.0)) return bad("invalid per-partial measurement");
        }
        for (const float residual : r.bodyResidualGrid)
            if (!finiteRange(residual, 0.0, 10.0)) return bad("invalid body residual measurement");
        for (const float residual : r.bodyLeftResidualGrid)
            if (!finiteRange(residual, 0.0, 10.0)) return bad("invalid left body residual measurement");
        for (const float residual : r.bodyRightResidualGrid)
            if (!finiteRange(residual, 0.0, 10.0)) return bad("invalid right body residual measurement");
        for (const float phase : r.bodyStereoPhaseGrid)
            if (!finiteRange(phase, -3.141593, 3.141593)) return bad("invalid body stereo phase measurement");
        const auto& p = r.stringPhysics;
        if (!finiteRange(p.speakingLengthM, 0.0, 5.0) || !finiteRange(p.linearDensityKgPerM, 0.0, 1.0)
            || !finiteRange(p.wireDiameterM, 0.0, 0.02) || !finiteRange(p.youngsModulusPa, 0.0, 5.0e11)
            || !finiteRange(p.tensionN, 0.0, 50000.0) || !finiteRange(p.inharmonicityResidual, 0.0, 1.0e6)
            || !finiteRange(p.confidence, 0.0, 1.0) || p.source < 0 || p.source > 2) return bad("invalid string physical metadata");
    }
    for (const auto& r : noises) {
        if (r.sourceFile.empty() || (!r.sourceSha256.empty() && !isSha256Hex(r.sourceSha256)) || r.sourceSizeBytes > 1000000000000ull || r.sampleRate < 8000 || r.sampleRate > 768000 || r.channels < 1 || r.channels > 8 || r.frames == 0)
            return bad("invalid noise source metadata");
        if (r.release == r.pedal || !finiteRange(r.amplitude, 0.0, 1.0) || !finiteRange(r.centreHz, 0.0, 24000.0)
            || !finiteRange(r.t60, 0.0, 30.0)) return bad("invalid noise measurement");
    }
    error.clear();
    return true;
}

std::vector<KeyCoverage> InstrumentDataset::keyCoverage() const {
    struct Acc { int count = 0; int lo = 127; int hi = 1; std::set<int> layers; };
    std::map<int, Acc> byKey;
    for (const auto& r : notes) {
        auto& a = byKey[r.midi];
        ++a.count;
        a.lo = std::min(a.lo, r.velocityLow);
        a.hi = std::max(a.hi, r.velocityHigh);
        a.layers.insert(static_cast<int>(std::lround(r.velocity * 127.0f)));
    }
    std::vector<KeyCoverage> out;
    out.reserve(byKey.size());
    for (const auto& [key, a] : byKey)
        out.push_back({key, a.count, static_cast<int>(a.layers.size()), a.lo, a.hi});
    return out;
}


namespace {
double medianValue(std::vector<double> values) {
    if (values.empty()) return 0.0;
    const size_t mid = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + ptrdiff_t(mid), values.end());
    const double hi = values[mid];
    if (values.size() & 1u) return hi;
    const auto loIt = std::max_element(values.begin(), values.begin() + ptrdiff_t(mid));
    return 0.5 * (hi + *loIt);
}
bool sameNoteMapping(const MeasuredSampleRecord& a, const MeasuredSampleRecord& b) {
    return a.midi == b.midi && a.velocityLow == b.velocityLow && a.velocityHigh == b.velocityHigh
        && a.roundRobin == b.roundRobin && a.microphone == b.microphone;
}
bool sameNoiseMapping(const MeasuredNoiseRecord& a, const MeasuredNoiseRecord& b) {
    return a.microphone == b.microphone && a.release == b.release && a.pedal == b.pedal;
}
}


CoverageAudit InstrumentDataset::auditCoverage(int midiLow, int midiHigh, int minimumVelocityLayers,
                                                int velocityLow, int velocityHigh) const {
    CoverageAudit audit;
    midiLow = std::clamp(midiLow, 0, 127); midiHigh = std::clamp(midiHigh, 0, 127);
    velocityLow = std::clamp(velocityLow, 1, 127); velocityHigh = std::clamp(velocityHigh, velocityLow, 127);
    minimumVelocityLayers = std::clamp(minimumVelocityLayers, 1, 127);
    if (midiLow > midiHigh) return audit;
    audit.expectedKeyCount = midiHigh - midiLow + 1;
    for (int midi = midiLow; midi <= midiHigh; ++midi) {
        std::array<bool, 128> covered{};
        std::set<int> layers;
        for (const auto& r : notes) {
            if (r.midi != midi) continue;
            layers.insert(int(std::lround(r.velocity * 127.0f)));
            const int lo = std::max(velocityLow, r.velocityLow);
            const int hi = std::min(velocityHigh, r.velocityHigh);
            for (int v = lo; v <= hi; ++v) covered[size_t(v)] = true;
        }
        if (layers.empty()) {
            audit.missingKeys.push_back(midi);
            continue;
        }
        ++audit.measuredKeyCount;
        if (int(layers.size()) < minimumVelocityLayers) audit.underLayerKeys.push_back(midi);
        int v = velocityLow;
        while (v <= velocityHigh) {
            while (v <= velocityHigh && covered[size_t(v)]) ++v;
            if (v > velocityHigh) break;
            const int lo = v;
            while (v <= velocityHigh && !covered[size_t(v)]) ++v;
            audit.velocityGaps.push_back({midi, lo, v - 1});
        }
    }
    return audit;
}

std::vector<RepeatTakeSummary> InstrumentDataset::repeatTakeStatistics() const {
    using Key = std::tuple<int, int, int, int, std::string>;
    std::map<Key, std::vector<const MeasuredSampleRecord*>> groups;
    for (const auto& r : notes) groups[{r.midi, r.velocityLow, r.velocityHigh, r.roundRobin, r.microphone}].push_back(&r);
    std::vector<RepeatTakeSummary> out;
    out.reserve(groups.size());
    for (const auto& [key, records] : groups) {
        RepeatTakeSummary s;
        s.midi = std::get<0>(key); s.velocityLow = std::get<1>(key); s.velocityHigh = std::get<2>(key);
        s.roundRobin = std::get<3>(key); s.microphone = std::get<4>(key); s.takeCount = int(records.size());
        std::vector<double> f0, b, slow;
        double confidence = 0.0;
        for (const auto* r : records) {
            if (r->f0 > 0.0f && std::isfinite(r->f0)) f0.push_back(r->f0);
            b.push_back(r->inharmonicity);
            if (r->meanT60Slow > 0.0f) slow.push_back(r->meanT60Slow);
            confidence += r->confidence;
        }
        s.medianF0Hz = float(medianValue(f0));
        if (f0.size() > 1 && s.medianF0Hz > 0.0f) {
            std::vector<double> cents; cents.reserve(f0.size());
            for (const double hz : f0) cents.push_back(1200.0 * std::log2(hz / s.medianF0Hz));
            const double mean = std::accumulate(cents.begin(), cents.end(), 0.0) / double(cents.size());
            double variance = 0.0; for (const double x : cents) variance += (x - mean) * (x - mean);
            s.f0StdCents = float(std::sqrt(variance / double(cents.size() - 1)));
        }
        s.medianInharmonicity = float(medianValue(b));
        if (b.size() > 1) {
            std::vector<double> deviations; deviations.reserve(b.size());
            for (const double x : b) deviations.push_back(std::abs(x - s.medianInharmonicity));
            s.inharmonicityMad = float(medianValue(deviations));
        }
        if (!slow.empty()) {
            const double mean = std::accumulate(slow.begin(), slow.end(), 0.0) / double(slow.size());
            s.meanSlowT60 = float(mean);
            if (slow.size() > 1) {
                double variance = 0.0; for (const double x : slow) variance += (x - mean) * (x - mean);
                s.slowT60Std = float(std::sqrt(variance / double(slow.size() - 1)));
            }
        }
        s.meanConfidence = records.empty() ? 0.0f : float(confidence / double(records.size()));
        out.push_back(std::move(s));
    }
    return out;
}

bool InstrumentDataset::mergeFrom(const InstrumentDataset& other, DatasetMergeReport& report, std::string& error) {
    report = {};
    if (!validate(error) || !other.validate(error)) return false;
    if (!instrumentName.empty() && !other.instrumentName.empty() && instrumentName != other.instrumentName) {
        error = "cannot merge datasets with different instrument names"; return false;
    }
    InstrumentDataset merged = *this;
    if (merged.instrumentName.empty()) merged.instrumentName = other.instrumentName;
    if (other.createdUnixMs > merged.createdUnixMs) merged.createdUnixMs = other.createdUnixMs;

    for (const auto& candidate : other.notes) {
        if (candidate.sourceSha256.empty()) ++report.recordsWithoutHash;
        bool duplicate = false;
        if (!candidate.sourceSha256.empty()) {
            for (const auto& existing : merged.notes) {
                if (existing.sourceSha256 == candidate.sourceSha256 && sameNoteMapping(existing, candidate)) {
                    duplicate = true; break;
                }
            }
        }
        if (duplicate) { ++report.duplicatesSkipped; continue; }
        for (const auto& existing : merged.notes)
            if (sameNoteMapping(existing, candidate)) { ++report.repeatedTakesKept; break; }
        merged.notes.push_back(candidate); ++report.addedNotes;
    }
    for (const auto& candidate : other.impactResponses) {
        bool duplicate = false;
        if (!candidate.sourceSha256.empty()) {
            for (const auto& existing : merged.impactResponses) {
                if (existing.sourceSha256 == candidate.sourceSha256 && existing.setupId == candidate.setupId) {
                    duplicate = true; break;
                }
            }
        }
        if (duplicate) { ++report.duplicatesSkipped; continue; }
        merged.impactResponses.push_back(candidate);
        ++report.addedImpactResponses;
    }
    for (const auto& candidate : other.noises) {
        if (candidate.sourceSha256.empty()) ++report.recordsWithoutHash;
        bool duplicate = false;
        if (!candidate.sourceSha256.empty()) {
            for (const auto& existing : merged.noises)
                if (existing.sourceSha256 == candidate.sourceSha256 && sameNoiseMapping(existing, candidate)) {
                    duplicate = true; break;
                }
        }
        if (duplicate) { ++report.duplicatesSkipped; continue; }
        merged.noises.push_back(candidate); ++report.addedNoises;
    }
    if (merged.notes.size() > 100000 || merged.noises.size() > 10000 || merged.impactResponses.size() > 128) {
        error = "merged dataset record limit exceeded"; return false;
    }
    if (!merged.validate(error)) return false;
    *this = std::move(merged);
    error.clear();
    return true;
}

std::string InstrumentDataset::serialize() const {
    Json root = Json::object();
    root.set("formatVersion", formatVersion).set("instrumentName", instrumentName)
        .set("engineVersion", engineVersion).set("createdUnixMs", double(createdUnixMs));
    Json ns = Json::array();
    for (const auto& r : notes) {
        Json o = Json::object();
        o.set("sourceFile", r.sourceFile).set("sourceSha256", r.sourceSha256).set("sourceSizeBytes", double(r.sourceSizeBytes))
         .set("microphone", r.microphone).set("midi", r.midi)
         .set("velocityLow", r.velocityLow).set("velocityHigh", r.velocityHigh).set("roundRobin", r.roundRobin)
         .set("sampleRate", r.sampleRate).set("channels", r.channels).set("frames", double(r.frames))
         .set("velocity", number(r.velocity)).set("f0", number(r.f0)).set("inharmonicity", number(r.inharmonicity))
         .set("tuningCents", number(r.tuningCents)).set("detuneCents", number(r.detuneCents)).set("stringCount", r.stringCount)
         .set("bridgeCoupling", number(r.bridgeCoupling)).set("pan", number(r.pan))
         .set("attackMs", number(r.attackMs)).set("releaseT60", number(r.releaseT60)).set("noiseT60", number(r.noiseT60))
         .set("confidence", number(r.confidence))
         .set("decayFit", number(r.decayFit)).set("inharmonicityFit", number(r.inharmonicityFit))
         .set("noiseSnrDb", number(r.noiseSnrDb)).set("stereoCorrelation", number(r.stereoCorrelation))
         .set("selectedChannel", r.selectedChannel);
        const auto& p = r.stringPhysics;
        o.set("stringPhysics", arr({p.speakingLengthM, p.linearDensityKgPerM, p.wireDiameterM, p.youngsModulusPa,
                                     p.tensionN, p.inharmonicityResidual, p.confidence, double(p.source)}));
        o.set("partialSummary", arr({double(r.partialCount), r.meanT60Fast, r.meanT60Mid, r.meanT60Slow, r.meanMidMix, r.meanSlowMix}));
        Json partials = Json::array();
        for (const auto& p : r.partials)
            partials.push(arr({p.amp, p.cents, p.t60Fast, p.t60Mid, p.t60Slow, p.midMix, p.slowMix, p.phase}));
        o.set("partials", std::move(partials));
        const auto writeGrid = [&o](const char* key, const std::vector<float>& values) {
            Json grid = Json::array();
            for (const float v : values) grid.push(number(v));
            o.set(key, std::move(grid));
        };
        writeGrid("bodyResidualGrid", r.bodyResidualGrid);
        writeGrid("bodyLeftResidualGrid", r.bodyLeftResidualGrid);
        writeGrid("bodyRightResidualGrid", r.bodyRightResidualGrid);
        writeGrid("bodyStereoPhaseGrid", r.bodyStereoPhaseGrid);
        Json noiseBands = Json::array();
        for (const float v : r.noiseBands) noiseBands.push(number(v));
        o.set("noiseBands", std::move(noiseBands));
        o.set("calibration", arr({r.calibrationAccepted ? 1.0 : 0.0, r.calibrationBeforeErrorDb,
                                   r.calibrationAfterErrorDb, r.calibrationImprovementDb}));
        o.set("resynthesis", arr({r.resynthesisOnsetDb, r.resynthesisLateDb, r.resynthesisEnvelopeDb,
                                    r.resynthesisSpectralDb, r.resynthesisStereoDb, r.resynthesisCompositeDb,
                                    r.resynthesisAlignmentMs}));
        ns.push(std::move(o));
    }
    root.set("notes", std::move(ns));
    Json xs = Json::array();
    for (const auto& r : noises) {
        Json o = Json::object();
        o.set("sourceFile", r.sourceFile).set("sourceSha256", r.sourceSha256).set("sourceSizeBytes", double(r.sourceSizeBytes))
         .set("microphone", r.microphone).set("release", r.release)
         .set("pedal", r.pedal).set("sampleRate", r.sampleRate).set("channels", r.channels)
         .set("frames", double(r.frames)).set("amplitude", number(r.amplitude))
         .set("centreHz", number(r.centreHz)).set("t60", number(r.t60));
        xs.push(std::move(o));
    }
    root.set("noises", std::move(xs));
    Json impacts = Json::array();
    for (const auto& impact : impactResponses) {
        Json o = Json::object();
        o.set("setupId", impact.setupId).set("sourceFile", impact.sourceFile)
         .set("sourceSha256", impact.sourceSha256).set("sourceSizeBytes", double(impact.sourceSizeBytes))
         .set("sampleRate", impact.sampleRate).set("fftSize", impact.fftSize)
         .set("forceCalibrationNPerUnit", number(impact.forceCalibrationNPerUnit))
         .set("excitation", arr({impact.excitationXM, impact.excitationYM, impact.excitationZM}));
        Json sensors = Json::array();
        for (const auto& sensor : impact.sensors) {
            Json so = Json::object();
            so.set("id", sensor.sensorId).set("position", arr({sensor.xM, sensor.yM, sensor.zM}))
              .set("axis", sensor.axis).set("responseKind", sensor.responseKind);
            const auto writeValues = [&so](const char* key, const std::vector<float>& values) {
                Json a = Json::array(); for (const float v : values) a.push(number(v)); so.set(key, std::move(a));
            };
            writeValues("magnitude", sensor.magnitudeSIperN);
            writeValues("phase", sensor.phaseRad);
            writeValues("coherence", sensor.coherence);
            sensors.push(std::move(so));
        }
        o.set("sensors", std::move(sensors));
        impacts.push(std::move(o));
    }
    root.set("impactResponses", std::move(impacts));
    return root.dump();
}

bool InstrumentDataset::deserialize(const std::string& text, InstrumentDataset& out, std::string& error) {
    Json root;
    if (!Json::parse(text, root, error)) return false;
    if (!root.isObject()) { error = "dataset root must be an object"; return false; }
    InstrumentDataset d;
    const int sourceDatasetVersion = static_cast<int>(root["formatVersion"].num(0));
    if (sourceDatasetVersion != 1 && sourceDatasetVersion != kFormatVersion) {
        error = "unsupported measurement dataset version"; return false;
    }
    d.formatVersion = kFormatVersion; // v1 is migrated in memory; absent impact records remain empty.
    d.instrumentName = root["instrumentName"].str();
    d.engineVersion = root["engineVersion"].str("unknown");
    const double created = root["createdUnixMs"].num(0);
    if (!finiteRange(created, 0, 9.0e15)) { error = "invalid dataset timestamp"; return false; }
    d.createdUnixMs = static_cast<uint64_t>(created);
    if (!root["notes"].isArray() || root["notes"].elements().size() > 100000
        || !root["noises"].isArray() || root["noises"].elements().size() > 10000) {
        error = "invalid dataset record arrays"; return false;
    }
    for (const auto& o : root["notes"].elements()) {
        if (!o.isObject()) { error = "note record must be an object"; return false; }
        MeasuredSampleRecord r;
        r.sourceFile = o["sourceFile"].str(); r.sourceSha256 = o["sourceSha256"].str();
        const double sourceBytes = o["sourceSizeBytes"].num(0);
        if (!finiteRange(sourceBytes, 0.0, 1.0e12)) { error = "invalid note asset size"; return false; }
        r.sourceSizeBytes = static_cast<uint64_t>(sourceBytes);
        r.microphone = o["microphone"].str();
        r.midi = int(o["midi"].num(-1)); r.velocityLow = int(o["velocityLow"].num(1));
        r.velocityHigh = int(o["velocityHigh"].num(127)); r.roundRobin = int(o["roundRobin"].num(0));
        r.sampleRate = int(o["sampleRate"].num(0)); r.channels = int(o["channels"].num(0));
        const double frames = o["frames"].num(0);
        if (!finiteRange(frames, 1, 9.0e15)) { error = "invalid source frame count"; return false; }
        r.frames = static_cast<uint64_t>(frames);
        r.velocity = float(o["velocity"].num()); r.f0 = float(o["f0"].num());
        r.inharmonicity = float(o["inharmonicity"].num()); r.tuningCents = float(o["tuningCents"].num());
        r.detuneCents = float(o["detuneCents"].num()); r.stringCount = int(o["stringCount"].num());
        r.bridgeCoupling = float(o["bridgeCoupling"].num()); r.pan = float(o["pan"].num(-1));
        r.attackMs = float(o["attackMs"].num()); r.releaseT60 = float(o["releaseT60"].num());
        r.noiseT60 = float(o["noiseT60"].num()); r.confidence = float(o["confidence"].num());
        r.decayFit = float(o["decayFit"].num()); r.inharmonicityFit = float(o["inharmonicityFit"].num());
        r.noiseSnrDb = float(o["noiseSnrDb"].num()); r.stereoCorrelation = float(o["stereoCorrelation"].num());
        r.selectedChannel = int(o["selectedChannel"].num());
        const Json& sp = o["stringPhysics"];
        r.stringPhysics.speakingLengthM = float(at(sp, 0)); r.stringPhysics.linearDensityKgPerM = float(at(sp, 1));
        r.stringPhysics.wireDiameterM = float(at(sp, 2)); r.stringPhysics.youngsModulusPa = float(at(sp, 3));
        r.stringPhysics.tensionN = float(at(sp, 4)); r.stringPhysics.inharmonicityResidual = float(at(sp, 5));
        r.stringPhysics.confidence = float(at(sp, 6)); r.stringPhysics.source = int(at(sp, 7));
        const Json& ps = o["partialSummary"];
        r.partialCount = int(at(ps, 0)); r.meanT60Fast = float(at(ps, 1)); r.meanT60Mid = float(at(ps, 2));
        r.meanT60Slow = float(at(ps, 3)); r.meanMidMix = float(at(ps, 4)); r.meanSlowMix = float(at(ps, 5));
        if (!o["partials"].isArray() || o["partials"].elements().size() > kMaxPartials) {
            error = "invalid partial array"; return false;
        }
        for (const auto& item : o["partials"].elements()) {
            if (!item.isArray() || item.elements().size() < 8) { error = "invalid partial record"; return false; }
            PartialModel p;
            p.amp = float(at(item, 0)); p.cents = float(at(item, 1)); p.t60Fast = float(at(item, 2));
            p.t60Mid = float(at(item, 3)); p.t60Slow = float(at(item, 4)); p.midMix = float(at(item, 5));
            p.slowMix = float(at(item, 6)); p.phase = float(at(item, 7));
            r.partials.push_back(p);
        }
        const auto readGrid = [&](const char* key, std::vector<float>& target, bool required) {
            if (!o[key].isArray()) return !required && o[key].getType() == Json::Type::Null;
            if (o[key].elements().size() > kMaxDatasetBodyResidualBins) return false;
            for (const auto& item : o[key].elements()) target.push_back(float(item.num()));
            return true;
        };
        if (!readGrid("bodyResidualGrid", r.bodyResidualGrid, true)
            || !readGrid("bodyLeftResidualGrid", r.bodyLeftResidualGrid, false)
            || !readGrid("bodyRightResidualGrid", r.bodyRightResidualGrid, false)
            || !readGrid("bodyStereoPhaseGrid", r.bodyStereoPhaseGrid, false)) {
            error = "invalid body residual array"; return false;
        }
        if (!o["noiseBands"].isArray() || o["noiseBands"].elements().size() != kNoiseBands) {
            error = "invalid noise band array"; return false;
        }
        for (size_t i = 0; i < kNoiseBands; ++i) r.noiseBands[i] = float(at(o["noiseBands"], i));
        const Json& cal = o["calibration"];
        r.calibrationAccepted = at(cal, 0) >= 0.5; r.calibrationBeforeErrorDb = float(at(cal, 1, -1));
        r.calibrationAfterErrorDb = float(at(cal, 2, -1)); r.calibrationImprovementDb = float(at(cal, 3));
        const Json& rs = o["resynthesis"];
        r.resynthesisOnsetDb = float(at(rs, 0, -1)); r.resynthesisLateDb = float(at(rs, 1, -1));
        r.resynthesisEnvelopeDb = float(at(rs, 2, -1)); r.resynthesisSpectralDb = float(at(rs, 3, -1));
        r.resynthesisStereoDb = float(at(rs, 4, -1)); r.resynthesisCompositeDb = float(at(rs, 5, -1));
        r.resynthesisAlignmentMs = float(at(rs, 6));
        d.notes.push_back(std::move(r));
    }
    for (const auto& o : root["noises"].elements()) {
        if (!o.isObject()) { error = "noise record must be an object"; return false; }
        MeasuredNoiseRecord r;
        r.sourceFile = o["sourceFile"].str(); r.sourceSha256 = o["sourceSha256"].str();
        const double sourceBytes = o["sourceSizeBytes"].num(0);
        if (!finiteRange(sourceBytes, 0.0, 1.0e12)) { error = "invalid noise asset size"; return false; }
        r.sourceSizeBytes = static_cast<uint64_t>(sourceBytes);
        r.microphone = o["microphone"].str();
        r.release = o["release"].flag(); r.pedal = o["pedal"].flag();
        r.sampleRate = int(o["sampleRate"].num()); r.channels = int(o["channels"].num());
        const double frames = o["frames"].num(0);
        if (!finiteRange(frames, 1, 9.0e15)) { error = "invalid noise frame count"; return false; }
        r.frames = static_cast<uint64_t>(frames);
        r.amplitude = float(o["amplitude"].num()); r.centreHz = float(o["centreHz"].num()); r.t60 = float(o["t60"].num());
        d.noises.push_back(std::move(r));
    }
    if (sourceDatasetVersion >= 2) {
        if (!root["impactResponses"].isArray() || root["impactResponses"].elements().size() > 128) {
            error = "invalid impact-response array"; return false;
        }
        for (const auto& o : root["impactResponses"].elements()) {
            if (!o.isObject()) { error = "impact-response record must be an object"; return false; }
            SoundboardImpactRecord impact;
            impact.setupId = o["setupId"].str(); impact.sourceFile = o["sourceFile"].str();
            impact.sourceSha256 = o["sourceSha256"].str();
            const double sourceBytes = o["sourceSizeBytes"].num(0.0);
            if (!finiteRange(sourceBytes, 1.0, 1.0e12) || std::floor(sourceBytes) != sourceBytes) { error = "invalid impact source size"; return false; }
            impact.sourceSizeBytes = static_cast<uint64_t>(sourceBytes);
            impact.sampleRate = int(o["sampleRate"].num()); impact.fftSize = int(o["fftSize"].num());
            impact.forceCalibrationNPerUnit = float(o["forceCalibrationNPerUnit"].num());
            impact.excitationXM = float(at(o["excitation"], 0));
            impact.excitationYM = float(at(o["excitation"], 1));
            impact.excitationZM = float(at(o["excitation"], 2));
            if (!o["sensors"].isArray() || o["sensors"].elements().size() > kMaxImpactSensors) {
                error = "invalid impact sensor array"; return false;
            }
            for (const auto& so : o["sensors"].elements()) {
                if (!so.isObject()) { error = "impact sensor must be an object"; return false; }
                ImpactSensorFRF sensor;
                sensor.sensorId = so["id"].str();
                sensor.xM = float(at(so["position"], 0)); sensor.yM = float(at(so["position"], 1));
                sensor.zM = float(at(so["position"], 2));
                sensor.axis = int(so["axis"].num(2)); sensor.responseKind = int(so["responseKind"].num(2));
                const auto readValues = [&so](const char* key, std::vector<float>& target) {
                    const Json& a = so[key];
                    if (!a.isArray() || a.elements().size() > kMaxImpactResponseBins) return false;
                    target.reserve(a.elements().size());
                    for (const auto& v : a.elements()) target.push_back(float(v.num()));
                    return true;
                };
                if (!readValues("magnitude", sensor.magnitudeSIperN)
                    || !readValues("phase", sensor.phaseRad) || !readValues("coherence", sensor.coherence)) {
                    error = "invalid impact sensor FRF arrays"; return false;
                }
                impact.sensors.push_back(std::move(sensor));
            }
            d.impactResponses.push_back(std::move(impact));
        }
    }
    if (!d.validate(error)) return false;
    out = std::move(d);
    error.clear();
    return true;
}

bool InstrumentDataset::saveFile(const std::string& path, std::string& error) const {
    if (!validate(error)) return false;
    const fs::path target = u8path(path);
    fs::path temp = target;
    temp += fs::path(std::u8string(u8".tmp"));
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) { error = "cannot create dataset temporary file: " + path; return false; }
        const auto data = serialize();
        out.write(data.data(), static_cast<std::streamsize>(data.size()));
        out.flush();
        if (!out) { error = "failed writing dataset: " + path; out.close(); std::error_code ec; fs::remove(temp, ec); return false; }
    }
    std::error_code ec;
    fs::rename(temp, target, ec); // atomic replacement on POSIX
    if (ec && fs::exists(target)) {
        // Windows may reject replacement: keep a backup until the new file is in place.
        fs::path backup = target;
        backup += fs::path(std::u8string(u8".bak"));
        std::error_code backupError;
        fs::remove(backup, backupError);
        backupError.clear();
        fs::rename(target, backup, backupError);
        if (!backupError) {
            ec.clear();
            fs::rename(temp, target, ec);
            if (ec) {
                std::error_code restoreError;
                fs::rename(backup, target, restoreError);
            } else {
                fs::remove(backup, backupError);
            }
        } else {
            ec = backupError;
        }
    }
    if (ec) { error = "cannot finalize dataset file: " + ec.message(); fs::remove(temp); return false; }
    error.clear();
    return true;
}

bool InstrumentDataset::loadFile(const std::string& path, InstrumentDataset& out, std::string& error) {
    std::ifstream in(u8path(path), std::ios::binary);
    if (!in) { error = "cannot open dataset: " + path; return false; }
    in.seekg(0, std::ios::end);
    const auto size = in.tellg();
    if (size < 0 || size > 64 * 1024 * 1024) { error = "dataset file is too large"; return false; }
    in.seekg(0, std::ios::beg);
    std::string text(static_cast<size_t>(size), '\0');
    if (!text.empty()) in.read(text.data(), static_cast<std::streamsize>(text.size()));
    if (!in && !text.empty()) { error = "failed reading dataset"; return false; }
    return deserialize(text, out, error);
}

} // namespace sfim
