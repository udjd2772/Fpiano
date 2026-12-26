#include "MeasurementEngine/SoundboardImpact.h"
#include "Core/Sha256.h"
#include "Core/Common.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <limits>
#include <iterator>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <tuple>

namespace sfim {
namespace {
namespace fs = std::filesystem;

fs::path u8path(const std::string& s) { return fs::path(std::u8string(s.begin(), s.end())); }
std::string trim(std::string s) {
    const auto a = s.find_first_not_of(" \t\r");
    if (a == std::string::npos) return {};
    const auto b = s.find_last_not_of(" \t\r");
    return s.substr(a, b - a + 1);
}
bool parseNumber(const std::string& token, double& value) {
    const std::string t = trim(token);
    if (t.empty()) return false;
    const auto r = std::from_chars(t.data(), t.data() + t.size(), value, std::chars_format::general);
    return r.ec == std::errc{} && r.ptr == t.data() + t.size() && std::isfinite(value);
}
std::vector<std::string> splitCsv(const std::string& line) {
    // Paths and IDs containing commas must be quoted by a full RFC4180 parser;
    // this intentionally strict scientific interchange format rejects quotes.
    std::vector<std::string> fields;
    std::stringstream ss(line);
    std::string field;
    while (std::getline(ss, field, ',')) fields.push_back(trim(field));
    if (!line.empty() && line.back() == ',') fields.emplace_back();
    return fields;
}
bool finiteRange(double v, double lo, double hi) { return std::isfinite(v) && v >= lo && v <= hi; }
bool powerOfTwo(int v) { return v > 0 && (v & (v - 1)) == 0; }

double db20(double x) { return 20.0 * std::log10(std::max(1.0e-30, x)); }

double interpolateCrossing(double f0, double a0, double f1, double a1, double target) {
    if (std::abs(a1 - a0) < 1.0e-20) return 0.5 * (f0 + f1);
    const double t = std::clamp((target - a0) / (a1 - a0), 0.0, 1.0);
    return f0 + (f1 - f0) * t;
}

struct SensorBuild {
    ImpactSensorFRF sensor;
    std::vector<uint8_t> seen;
};
struct RecordBuild {
    SoundboardImpactRecord record;
    std::map<std::string, SensorBuild> sensors;
};

struct Peak {
    size_t bin = 0;
    double hz = 0.0;
    double amplitude = 0.0;
    double prominenceDb = 0.0;
    double q = 30.0;
    bool resolvedWidth = false;
};

std::complex<double> responseAt(const ImpactSensorFRF& sensor, size_t bin) {
    const double a = sensor.magnitudeSIperN[bin];
    const double p = sensor.phaseRad[bin];
    return std::polar(a, p);
}

bool compatibleGrid(const SoundboardImpactRecord& a, const SoundboardImpactRecord& b) {
    return a.sampleRate == b.sampleRate && a.fftSize == b.fftSize;
}

} // namespace

bool validateImpactResponseRecord(const SoundboardImpactRecord& record, std::string& error) {
    const auto bad = [&error](const char* message) { error = message; return false; };
    if (record.setupId.empty() || record.setupId.size() > 128) return bad("setup ID missing or too long");
    if (record.sourceFile.empty() || record.sourceFile.size() > 32768) return bad("source file missing or too long");
    if (!isSha256Hex(record.sourceSha256) || record.sourceSizeBytes == 0
        || record.sourceSizeBytes > 1000000000000ull) return bad("impact source requires a valid SHA-256 and file size");
    if (record.sampleRate < 8000 || record.sampleRate > 768000
        || !powerOfTwo(record.fftSize) || record.fftSize < 512 || record.fftSize > 16384)
        return bad("sample rate or FFT size out of range");
    const size_t expectedBins = size_t(record.fftSize / 2 + 1);
    if (expectedBins > kMaxImpactResponseBins) return bad("impact FRF exceeds bin limit");
    if (!finiteRange(record.forceCalibrationNPerUnit, 1.0e-9, 1.0e9)) return bad("force calibration factor out of range");
    if (!finiteRange(record.excitationXM, -5, 5) || !finiteRange(record.excitationYM, -5, 5)
        || !finiteRange(record.excitationZM, -5, 5)) return bad("impact excitation coordinate out of range");
    if (record.sensors.size() < 3 || record.sensors.size() > kMaxImpactSensors)
        return bad("impact record requires 3..32 spatial sensors");
    std::set<std::string> ids;
    double minX = std::numeric_limits<double>::max(), maxX = -minX;
    double minY = minX, maxY = -minX;
    for (const auto& sensor : record.sensors) {
        if (sensor.sensorId.empty() || sensor.sensorId.size() > 128 || !ids.insert(sensor.sensorId).second)
            return bad("sensor IDs must be unique and non-empty");
        if (!finiteRange(sensor.xM, -5, 5) || !finiteRange(sensor.yM, -5, 5) || !finiteRange(sensor.zM, -5, 5))
            return bad("sensor coordinate out of range");
        if (sensor.axis < 0 || sensor.axis > 2 || sensor.responseKind < 0 || sensor.responseKind > 2)
            return bad("sensor axis or response kind out of range");
        if (sensor.magnitudeSIperN.size() != expectedBins || sensor.phaseRad.size() != expectedBins
            || sensor.coherence.size() != expectedBins) return bad("sensor FRF arrays do not match FFT grid");
        minX = std::min(minX, double(sensor.xM)); maxX = std::max(maxX, double(sensor.xM));
        minY = std::min(minY, double(sensor.yM)); maxY = std::max(maxY, double(sensor.yM));
        for (size_t i = 0; i < expectedBins; ++i) {
            if (!finiteRange(sensor.magnitudeSIperN[i], 0.0, 1.0e12)
                || !finiteRange(sensor.phaseRad[i], -3.141593, 3.141593)
                || !finiteRange(sensor.coherence[i], 0.0, 1.0)) return bad("non-finite or out-of-range FRF value");
        }
    }
    if (maxX - minX < 0.02 || maxY - minY < 0.02)
        return bad("spatial sensor coordinates must span both board axes");
    error.clear();
    return true;
}

bool loadImpactFrfCsvFile(const std::string& path, std::vector<SoundboardImpactRecord>& out, std::string& error) {
    std::ifstream in(u8path(path), std::ios::binary);
    if (!in) { error = "cannot open impact FRF CSV: " + path; return false; }
    std::error_code ec;
    const auto bytes = fs::file_size(u8path(path), ec);
    if (!ec && bytes > 256ull * 1024ull * 1024ull) { error = "impact FRF CSV exceeds 256 MiB"; return false; }

    std::map<std::string, RecordBuild> builds;
    std::string line;
    size_t lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        if (line.empty() || line[0] == '#') continue;
        auto fields = splitCsv(line);
        if (lineNo == 1 && !fields.empty() && fields[0] == "setup_id") continue;
        if (fields.size() != 20) { error = "expected 20 CSV columns at line " + std::to_string(lineNo); return false; }
        const std::string setupId = fields[0];
        if (setupId.empty() || setupId.size() > 128) { error = "invalid setup ID at line " + std::to_string(lineNo); return false; }
        double v[18]{};
        const int numericColumns[] = {3,4,5,6,7,8,9,11,12,13,14,15,16,17,18,19};
        for (size_t i = 0; i < std::size(numericColumns); ++i) {
            if (!parseNumber(fields[size_t(numericColumns[i])], v[i])) {
                error = "invalid numeric value at line " + std::to_string(lineNo); return false;
            }
        }
        // Range-check floating CSV values before converting to integer types;
        // an out-of-range floating-to-integer conversion is undefined behavior.
        if (!finiteRange(v[0], 1.0, 1.0e12) || std::floor(v[0]) != v[0]
            || !finiteRange(v[1], 8000.0, 768000.0) || std::floor(v[1]) != v[1]
            || !finiteRange(v[2], 512.0, 16384.0) || std::floor(v[2]) != v[2]
            || !finiteRange(v[3], 1.0e-9, 1.0e9)
            || !finiteRange(v[4], -5.0, 5.0) || !finiteRange(v[5], -5.0, 5.0) || !finiteRange(v[6], -5.0, 5.0)
            || !finiteRange(v[7], -5.0, 5.0) || !finiteRange(v[8], -5.0, 5.0) || !finiteRange(v[9], -5.0, 5.0)
            || !finiteRange(v[10], 0.0, 2.0) || std::floor(v[10]) != v[10]
            || !finiteRange(v[11], 0.0, 2.0) || std::floor(v[11]) != v[11]
            || !finiteRange(v[12], 0.0, 8192.0) || std::floor(v[12]) != v[12]
            || !finiteRange(v[13], 0.0, 1.0e12)
            || !finiteRange(v[14], -3.141593, 3.141593) || !finiteRange(v[15], 0.0, 1.0)) {
            error = "metadata or FRF value out of range at line " + std::to_string(lineNo); return false;
        }
        const uint64_t sourceBytes = static_cast<uint64_t>(v[0]);
        const int sampleRate = int(v[1]), fftSize = int(v[2]);
        const int axis = int(v[10]), responseKind = int(v[11]), bin = int(v[12]);
        if (!powerOfTwo(fftSize) || bin > fftSize / 2) {
            error = "FFT size or bin index out of range at line " + std::to_string(lineNo); return false;
        }
        auto [it, inserted] = builds.try_emplace(setupId);
        auto& build = it->second;
        auto& r = build.record;
        if (inserted) {
            r.setupId = setupId; r.sourceFile = fields[1]; r.sourceSha256 = fields[2];
            r.sourceSizeBytes = sourceBytes; r.sampleRate = sampleRate; r.fftSize = fftSize;
            r.forceCalibrationNPerUnit = float(v[3]);
            r.excitationXM = float(v[4]); r.excitationYM = float(v[5]); r.excitationZM = float(v[6]);
        } else {
            if (r.sourceFile != fields[1] || r.sourceSha256 != fields[2] || r.sourceSizeBytes != sourceBytes
                || r.sampleRate != sampleRate || r.fftSize != fftSize
                || std::abs(r.forceCalibrationNPerUnit - v[3]) > 1.0e-9
                || std::abs(r.excitationXM - v[4]) > 1.0e-6
                || std::abs(r.excitationYM - v[5]) > 1.0e-6
                || std::abs(r.excitationZM - v[6]) > 1.0e-6) {
                error = "inconsistent setup metadata at line " + std::to_string(lineNo); return false;
            }
        }
        const std::string sensorId = fields[10];
        if (sensorId.empty() || sensorId.size() > 128) { error = "invalid sensor ID at line " + std::to_string(lineNo); return false; }
        auto [sensorIt, sensorInserted] = build.sensors.try_emplace(sensorId);
        auto& sb = sensorIt->second;
        const size_t bins = size_t(fftSize / 2 + 1);
        if (sensorInserted) {
            sb.sensor.sensorId = sensorId;
            sb.sensor.xM = float(v[7]); sb.sensor.yM = float(v[8]); sb.sensor.zM = float(v[9]);
            sb.sensor.axis = axis; sb.sensor.responseKind = responseKind;
            sb.sensor.magnitudeSIperN.assign(bins, 0.0f);
            sb.sensor.phaseRad.assign(bins, 0.0f);
            sb.sensor.coherence.assign(bins, 0.0f);
            sb.seen.assign(bins, 0);
        } else if (std::abs(sb.sensor.xM - v[7]) > 1.0e-6 || std::abs(sb.sensor.yM - v[8]) > 1.0e-6
                   || std::abs(sb.sensor.zM - v[9]) > 1.0e-6 || sb.sensor.axis != axis
                   || sb.sensor.responseKind != responseKind) {
            error = "inconsistent sensor metadata at line " + std::to_string(lineNo); return false;
        }
        if (sb.seen[size_t(bin)]) { error = "duplicate sensor/bin row at line " + std::to_string(lineNo); return false; }
        const double magnitude = v[13], phase = v[14], coherence = v[15];
        if (!finiteRange(magnitude, 0.0, 1.0e12) || !finiteRange(phase, -3.141593, 3.141593)
            || !finiteRange(coherence, 0.0, 1.0)) {
            error = "FRF value out of range at line " + std::to_string(lineNo); return false;
        }
        sb.sensor.magnitudeSIperN[size_t(bin)] = float(magnitude);
        sb.sensor.phaseRad[size_t(bin)] = float(phase);
        sb.sensor.coherence[size_t(bin)] = float(coherence);
        sb.seen[size_t(bin)] = 1;
    }
    if (!in.eof()) { error = "error reading impact FRF CSV"; return false; }
    if (builds.empty()) { error = "impact FRF CSV contains no records"; return false; }

    std::vector<SoundboardImpactRecord> parsed;
    parsed.reserve(builds.size());
    for (auto& [id, build] : builds) {
        (void)id;
        if (build.sensors.size() < 3 || build.sensors.size() > kMaxImpactSensors) {
            error = "each setup requires 3..32 sensors"; return false;
        }
        for (auto& [sensorId, sb] : build.sensors) {
            (void)sensorId;
            if (std::find(sb.seen.begin(), sb.seen.end(), uint8_t(0)) != sb.seen.end()) {
                error = "incomplete frequency-bin coverage for sensor " + sb.sensor.sensorId; return false;
            }
            build.record.sensors.push_back(std::move(sb.sensor));
        }
        std::string recordError;
        if (!validateImpactResponseRecord(build.record, recordError)) {
            error = "invalid setup " + build.record.setupId + ": " + recordError; return false;
        }
        parsed.push_back(std::move(build.record));
    }
    out = std::move(parsed);
    error.clear();
    return true;
}

bool fitSoundboardImpactModes(const std::vector<SoundboardImpactRecord>& records,
                              const SoundboardImpactFitSettings& settings,
                              std::vector<BodyMode>& out,
                              SoundboardImpactFitReport& report,
                              std::string& error) {
    report = {};
    const auto bad = [&error](const char* message) { error = message; return false; };
    if (records.empty() || records.size() > 128) return bad("one to 128 impact FRF records are required");
    if (!finiteRange(settings.minHz, 10, 20000) || !finiteRange(settings.maxHz, settings.minHz + 1, 20000)
        || !finiteRange(settings.minimumCoherence, 0, 1) || !finiteRange(settings.minimumProminenceDb, 1, 40)
        || !finiteRange(settings.minimumRelativeLevelDb, -120, 0)
        || !finiteRange(settings.minimumModeSpacingHz, 1, 1000)
        || settings.maximumModes < 1 || settings.maximumModes > 64)
        return bad("impact fit settings out of range");
    int commonAxis = -1, commonResponseKind = -1;
    for (size_t i = 0; i < records.size(); ++i) {
        std::string why;
        if (!validateImpactResponseRecord(records[i], why)) { error = "invalid impact record: " + why; return false; }
        if (i && !compatibleGrid(records.front(), records[i])) return bad("impact records must share sample rate and FFT size");
        for (const auto& sensor : records[i].sensors) {
            if (commonAxis < 0) { commonAxis = sensor.axis; commonResponseKind = sensor.responseKind; }
            if (sensor.axis != commonAxis || sensor.responseKind != commonResponseKind)
                return bad("one fit may combine only a single response axis and response kind; fit other axes separately");
        }
    }
    const auto& first = records.front();
    const size_t bins = size_t(first.fftSize / 2 + 1);
    const double binHz = double(first.sampleRate) / double(first.fftSize);
    const size_t lo = std::max<size_t>(1, size_t(std::ceil(settings.minHz / binHz)));
    const size_t hi = std::min(bins - 2, size_t(std::floor(settings.maxHz / binHz)));
    if (hi <= lo + 8) return bad("frequency range contains too few FRF bins");
    report.inputRecords = int(records.size());
    report.frequencyResolutionHz = binHz;

    std::vector<double> power(bins, 0.0), weight(bins, 0.0);
    double coherenceSum = 0.0; size_t coherenceCount = 0;
    std::set<std::string> sensorNames;
    for (const auto& record : records) for (const auto& sensor : record.sensors) {
        sensorNames.insert(sensor.sensorId);
        for (size_t k = lo; k <= hi; ++k) {
            const double c = sensor.coherence[k];
            if (c < settings.minimumCoherence) continue;
            const double m = sensor.magnitudeSIperN[k];
            power[k] += m * m * c;
            weight[k] += c;
            coherenceSum += c; ++coherenceCount;
        }
    }
    report.sensorsUsed = int(sensorNames.size());
    report.meanCoherence = coherenceCount ? coherenceSum / double(coherenceCount) : 0.0;
    if (report.sensorsUsed < 3 || report.meanCoherence < settings.minimumCoherence)
        return bad("insufficient spatial sensors or FRF coherence");
    std::vector<double> spectrum(bins, 0.0);
    double maxAmp = 0.0;
    for (size_t k = lo; k <= hi; ++k) {
        spectrum[k] = weight[k] > 0.0 ? std::sqrt(power[k] / weight[k]) : 0.0;
        maxAmp = std::max(maxAmp, spectrum[k]);
    }
    if (!(maxAmp > 0.0)) return bad("impact FRF contains no usable response energy");

    std::vector<Peak> peaks;
    const double absFloor = maxAmp * std::pow(10.0, settings.minimumRelativeLevelDb / 20.0);
    for (size_t k = lo + 2; k + 2 < hi; ++k) {
        const double y0 = spectrum[k];
        if (y0 < absFloor || !(y0 > spectrum[k - 1] && y0 >= spectrum[k + 1])) continue;
        double side = std::numeric_limits<double>::max();
        const size_t leftStart = k > 16 ? std::max(lo, k - 16) : lo;
        for (size_t j = leftStart; j + 3 < k; ++j) side = std::min(side, spectrum[j]);
        for (size_t j = k + 4; j <= std::min(hi, k + 16); ++j) side = std::min(side, spectrum[j]);
        const double prominence = db20(y0 / std::max(side, absFloor * 0.05));
        if (prominence < settings.minimumProminenceDb) continue;
        const double ym = std::log(std::max(spectrum[k - 1], 1.0e-30));
        const double yc = std::log(std::max(y0, 1.0e-30));
        const double yp = std::log(std::max(spectrum[k + 1], 1.0e-30));
        const double denom = ym - 2.0 * yc + yp;
        const double delta = std::abs(denom) > 1.0e-12 ? std::clamp(0.5 * (ym - yp) / denom, -0.5, 0.5) : 0.0;
        Peak peak;
        peak.bin = k; peak.hz = (double(k) + delta) * binHz;
        peak.amplitude = y0; peak.prominenceDb = prominence;
        const double target = y0 / std::sqrt(2.0);
        size_t left = k, right = k;
        while (left > lo && spectrum[left] > target) --left;
        while (right < hi && spectrum[right] > target) ++right;
        if (left < k && right > k && spectrum[left] <= target && spectrum[right] <= target) {
            const double fLeft = interpolateCrossing(double(left) * binHz, spectrum[left], double(left + 1) * binHz, spectrum[left + 1], target);
            const double fRight = interpolateCrossing(double(right - 1) * binHz, spectrum[right - 1], double(right) * binHz, spectrum[right], target);
            const double width = fRight - fLeft;
            if (width >= binHz * 0.8 && width > 0.0) {
                peak.q = std::clamp(peak.hz / width, 0.5, 500.0);
                peak.resolvedWidth = true;
            }
        }
        peaks.push_back(peak);
    }
    std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) { return a.amplitude > b.amplitude; });
    report.candidatePeaks = int(peaks.size());
    std::vector<Peak> selected;
    for (const auto& peak : peaks) {
        if (std::any_of(selected.begin(), selected.end(), [&](const Peak& existing) {
            return std::abs(existing.hz - peak.hz) < settings.minimumModeSpacingHz;
        })) continue;
        selected.push_back(peak);
        if (int(selected.size()) >= settings.maximumModes) break;
    }
    if (selected.empty()) return bad("no modal peaks passed prominence/coherence thresholds");

    double largestPeak = 0.0;
    for (const auto& p : selected) largestPeak = std::max(largestPeak, p.amplitude);
    std::vector<BodyMode> fitted;
    fitted.reserve(selected.size());
    for (const auto& peak : selected) {
        struct ComplexSensorAccum {
            ImpactSensorFRF meta;
            std::complex<double> value{0.0, 0.0};
            double weight = 0.0;
        };
        std::map<std::string, ComplexSensorAccum> accum;
        // The FRF magnitude spectrum may be pooled over multiple excitation
        // points, but a complex mode shape is taken from the strongest single
        // impact. Different impact coordinates can reverse modal sign at a
        // node; averaging their complex vectors would artificially cancel shape.
        const SoundboardImpactRecord* shapeRecord = nullptr;
        double strongestShapeEnergy = -1.0;
        for (const auto& record : records) {
            double energy = 0.0;
            for (const auto& sensor : record.sensors)
                if (sensor.coherence[peak.bin] >= settings.minimumCoherence)
                    energy += std::norm(responseAt(sensor, peak.bin)) * sensor.coherence[peak.bin];
            if (energy > strongestShapeEnergy) { strongestShapeEnergy = energy; shapeRecord = &record; }
        }
        if (!shapeRecord) continue;
        for (const auto& sensor : shapeRecord->sensors) {
            auto [it, inserted] = accum.try_emplace(sensor.sensorId);
            auto& a = it->second;
            if (inserted) a.meta = sensor;
            const double c = sensor.coherence[peak.bin];
            if (c < settings.minimumCoherence) continue;
            a.value = responseAt(sensor, peak.bin) * c;
            a.weight = c;
        }
        double maxMagnitude = 0.0;
        for (const auto& [id, a] : accum) { (void)id; if (a.weight > 0.0) maxMagnitude = std::max(maxMagnitude, std::abs(a.value / a.weight)); }
        if (!(maxMagnitude > 0.0)) continue;
        BodyMode mode;
        mode.hz = float(peak.hz);
        mode.q = float(peak.resolvedWidth ? peak.q : 30.0);
        mode.gain = float(std::clamp(0.8 * peak.amplitude / largestPeak, 0.01, 1.5));
        mode.confidence = float(std::clamp(report.meanCoherence
            * std::min(1.0, peak.prominenceDb / 12.0)
            * (peak.resolvedWidth ? 1.0 : 0.65), 0.0, 1.0));
        mode.source = 2;
        double minX = 1.0e9, maxX = -1.0e9;
        for (const auto& [id, a] : accum) { (void)id; minX = std::min(minX, double(a.meta.xM)); maxX = std::max(maxX, double(a.meta.xM)); }
        const double splitX = 0.5 * (minX + maxX);
        std::complex<double> left{0.0, 0.0}, right{0.0, 0.0};
        double leftPower = 0.0, rightPower = 0.0;
        for (const auto& [id, a] : accum) {
            (void)id;
            if (!(a.weight > 0.0)) continue;
            const auto normalized = (a.value / a.weight) / maxMagnitude;
            ModalShapePoint point;
            point.xM = a.meta.xM; point.yM = a.meta.yM; point.zM = a.meta.zM;
            point.real = float(std::clamp(normalized.real(), -1.0, 1.0));
            point.imag = float(std::clamp(normalized.imag(), -1.0, 1.0));
            point.coherence = float(std::clamp(a.weight / double(records.size()), 0.0, 1.0));
            point.axis = a.meta.axis;
            mode.shape.push_back(point);
            const double shapeWeight = double(point.coherence);
            if (a.meta.xM <= splitX) { left += normalized * shapeWeight; leftPower += std::norm(normalized) * shapeWeight; }
            else { right += normalized * shapeWeight; rightPower += std::norm(normalized) * shapeWeight; }
        }
        if (leftPower > 1.0e-12 && rightPower > 1.0e-12) {
            mode.pan = float(std::clamp(rightPower / (leftPower + rightPower), 0.0, 1.0));
            mode.stereoPhase = float(std::clamp(std::arg(right * std::conj(left)), -3.141592, 3.141592));
        }
        if (mode.shape.size() >= 3) fitted.push_back(std::move(mode));
    }
    if (fitted.empty()) return bad("no modal shapes could be assembled from coherent sensor responses");
    std::sort(fitted.begin(), fitted.end(), [](const BodyMode& a, const BodyMode& b) { return a.hz < b.hz; });
    report.fittedModes = int(fitted.size());
    out = std::move(fitted);
    error.clear();
    return true;
}


bool fitBridgeMobilityModes(const std::vector<SoundboardImpactRecord>& records,
                            const BridgeMobilityFitSettings& settings,
                            BridgeModel& out,
                            BridgeMobilityFitReport& report,
                            std::string& error) {
    report = {};
    const auto bad = [&error](const char* why) { error = why; return false; };
    if (records.empty()) return bad("no impact FRF records supplied for bridge mobility fitting");
    if (!finiteRange(settings.minHz, 5.0, 20000.0)
        || !finiteRange(settings.maxHz, settings.minHz + 1.0, 24000.0)
        || !finiteRange(settings.minimumCoherence, 0.0, 1.0)
        || !finiteRange(settings.minimumProminenceDb, 0.0, 80.0)
        || !finiteRange(settings.minimumRelativeLevelDb, -120.0, 0.0)
        || !finiteRange(settings.minimumModeSpacingHz, 0.0, 2000.0)
        || !finiteRange(settings.maximumPointDistanceM, 0.001, 0.25)
        || settings.requiredAxis < 0 || settings.requiredAxis > 2
        || settings.maximumModes < 1 || settings.maximumModes > 24)
        return bad("bridge mobility fit settings out of range");

    const SoundboardImpactRecord* firstRecord = nullptr;
    std::vector<const ImpactSensorFRF*> pointSensors;
    std::vector<double> pointDistances;
    pointSensors.reserve(records.size());
    pointDistances.reserve(records.size());
    double coherenceSum = 0.0;
    size_t coherenceCount = 0;

    for (const auto& record : records) {
        std::string validation;
        if (!validateImpactResponseRecord(record, validation)) {
            error = "invalid impact record for bridge fit: " + validation;
            return false;
        }
        ++report.inputRecords;
        if (!firstRecord) firstRecord = &record;
        else if (!compatibleGrid(*firstRecord, record))
            return bad("bridge mobility records must share sample rate and FFT size");

        const ImpactSensorFRF* nearest = nullptr;
        double nearestDistance = std::numeric_limits<double>::max();
        for (const auto& sensor : record.sensors) {
            // A point mobility FRF requires velocity/force at the driving point.
            // Acceleration/force and remote roving-response sensors are not interchangeable.
            if (sensor.responseKind != 1 || sensor.axis != settings.requiredAxis) continue;
            const double dx = double(sensor.xM) - record.excitationXM;
            const double dy = double(sensor.yM) - record.excitationYM;
            const double dz = double(sensor.zM) - record.excitationZM;
            const double distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (distance < nearestDistance) { nearestDistance = distance; nearest = &sensor; }
        }
        if (!nearest || nearestDistance > settings.maximumPointDistanceM) continue;
        pointSensors.push_back(nearest);
        pointDistances.push_back(nearestDistance);
        ++report.pointMobilityRecords;
        coherenceSum += std::accumulate(nearest->coherence.begin(), nearest->coherence.end(), 0.0);
        coherenceCount += nearest->coherence.size();
    }
    if (!firstRecord || pointSensors.empty())
        return bad("no calibrated velocity/force sensor was found at the impact driving point; bridge point mobility cannot be inferred");

    report.sensorsUsed = int(pointSensors.size());
    report.meanPointDistanceM = std::accumulate(pointDistances.begin(), pointDistances.end(), 0.0)
        / double(pointDistances.size());
    report.meanCoherence = coherenceCount ? coherenceSum / double(coherenceCount) : 0.0;

    const size_t bins = size_t(firstRecord->fftSize / 2 + 1);
    const double binHz = double(firstRecord->sampleRate) / double(firstRecord->fftSize);
    const size_t lo = std::max<size_t>(1, size_t(std::ceil(settings.minHz / binHz)));
    const size_t hi = std::min(bins - 2, size_t(std::floor(settings.maxHz / binHz)));
    if (hi <= lo + 4) return bad("bridge mobility frequency range is too narrow for the selected FFT grid");

    std::vector<double> mobility(bins, 0.0), weights(bins, 0.0);
    for (const auto* sensor : pointSensors) {
        for (size_t k = lo; k <= hi; ++k) {
            const double coh = sensor->coherence[k];
            if (coh < settings.minimumCoherence) continue;
            mobility[k] += double(sensor->magnitudeSIperN[k]) * coh;
            weights[k] += coh;
        }
    }
    double maximum = 0.0;
    for (size_t k = lo; k <= hi; ++k) {
        if (weights[k] > 0.0) mobility[k] /= weights[k];
        maximum = std::max(maximum, mobility[k]);
    }
    if (!(maximum > 1.0e-12)) return bad("no coherent non-zero bridge point-mobility response in the selected frequency band");

    struct MobilityPeak {
        size_t bin = 0;
        double hz = 0.0, peak = 0.0, prominenceDb = 0.0, q = 0.0, coherence = 0.0;
        bool qResolved = false;
    };
    std::vector<MobilityPeak> peaks;
    const double minLevel = maximum * std::pow(10.0, settings.minimumRelativeLevelDb / 20.0);
    for (size_t k = lo + 1; k < hi; ++k) {
        const double a = mobility[k - 1], b = mobility[k], c = mobility[k + 1];
        if (!(b >= minLevel && b > a && b >= c && b > 0.0)) continue;
        const size_t radius = std::max<size_t>(3, std::min<size_t>(24, k / 24));
        const size_t leftEdge = std::max(lo, k > radius ? k - radius : lo);
        const size_t rightEdge = std::min(hi, k + radius);
        double leftFloor = b, rightFloor = b;
        for (size_t j = leftEdge; j < k; ++j) leftFloor = std::min(leftFloor, mobility[j]);
        for (size_t j = k + 1; j <= rightEdge; ++j) rightFloor = std::min(rightFloor, mobility[j]);
        const double prominence = db20(b) - 0.5 * (db20(leftFloor) + db20(rightFloor));
        if (prominence < settings.minimumProminenceDb) continue;
        MobilityPeak peak;
        peak.bin = k;
        const double denom = a - 2.0 * b + c;
        const double offset = std::abs(denom) > 1.0e-24
            ? std::clamp(0.5 * (a - c) / denom, -0.5, 0.5) : 0.0;
        peak.hz = (double(k) + offset) * binHz;
        peak.peak = b;
        peak.prominenceDb = prominence;
        peak.coherence = 0.0;
        for (const auto* sensor : pointSensors) peak.coherence += sensor->coherence[k];
        peak.coherence /= double(pointSensors.size());

        const double halfPower = b * std::sqrt(0.5);
        size_t left = k, right = k;
        while (left > lo && mobility[left] > halfPower) --left;
        while (right < hi && mobility[right] > halfPower) ++right;
        if (left < k && right > k && mobility[left] <= halfPower && mobility[right] <= halfPower) {
            const double fLeft = interpolateCrossing(double(left) * binHz, mobility[left],
                                                      double(left + 1) * binHz, mobility[left + 1], halfPower);
            const double fRight = interpolateCrossing(double(right - 1) * binHz, mobility[right - 1],
                                                       double(right) * binHz, mobility[right], halfPower);
            const double width = fRight - fLeft;
            if (width >= binHz * 0.8 && width > 0.0) {
                peak.q = std::clamp(peak.hz / width, 0.5, 500.0);
                peak.qResolved = true;
            }
        }
        if (peak.qResolved && peak.coherence >= settings.minimumCoherence) peaks.push_back(peak);
    }
    report.candidateModes = int(peaks.size());
    if (peaks.empty()) return bad("no isolated coherent bridge mobility resonances with resolvable -3dB bandwidth were found");

    std::sort(peaks.begin(), peaks.end(), [](const MobilityPeak& a, const MobilityPeak& b) { return a.peak > b.peak; });
    std::vector<MobilityPeak> selected;
    for (const auto& peak : peaks) {
        if (std::any_of(selected.begin(), selected.end(), [&](const MobilityPeak& old) {
            return std::abs(old.hz - peak.hz) < settings.minimumModeSpacingHz;
        })) continue;
        selected.push_back(peak);
        if (int(selected.size()) >= settings.maximumModes) break;
    }
    double peakSum = 0.0;
    for (const auto& peak : selected) peakSum += peak.peak;
    if (!(peakSum > 0.0)) return bad("selected bridge mobility modes have no positive residue");

    BridgeModel fitted;
    fitted.source = 2;
    fitted.mix = 0.18f;
    fitted.confidence = 0.0f;
    fitted.fitResidualDb = -1.0f; // no global rational-model residual is claimed by this peak-based fit
    for (const auto& peak : selected) {
        const double omega = 6.2831853071795864769 * peak.hz;
        const double damping = 1.0 / peak.peak;
        const double mass = peak.q * damping / omega;
        const double stiffness = mass * omega * omega;
        if (!finiteRange(mass, 1.0e-8, 1.0e6) || !finiteRange(damping, 1.0e-8, 1.0e12)
            || !finiteRange(stiffness, 1.0e-4, 1.0e16)) {
            report.warnings.push_back("one resonance produced effective SDOF parameters outside safety bounds and was skipped");
            continue;
        }
        BridgeMode mode;
        mode.hz = float(peak.hz);
        mode.q = float(peak.q);
        mode.peakMobilityMPerSN = float(peak.peak);
        mode.effectiveMassKg = float(mass);
        mode.dampingNsPerM = float(damping);
        mode.stiffnessNPerM = float(stiffness);
        mode.relativeWeight = float(peak.peak / peakSum);
        mode.confidence = float(std::clamp(peak.coherence * std::min(1.0, peak.prominenceDb / 12.0), 0.0, 1.0));
        fitted.confidence += mode.confidence;
        fitted.modes.push_back(mode);
    }
    if (fitted.modes.empty()) return bad("all bridge modal equivalents failed physical range checks");
    // Renormalize after any modes with implausible derived parameters were rejected.
    double keptWeight = 0.0;
    for (const auto& mode : fitted.modes) keptWeight += mode.relativeWeight;
    for (auto& mode : fitted.modes) mode.relativeWeight = float(double(mode.relativeWeight) / keptWeight);
    fitted.confidence /= double(fitted.modes.size());

    report.fittedModes = int(fitted.modes.size());
    report.meanCoherence = std::clamp(report.meanCoherence, 0.0, 1.0);
    if (fitted.modes.size() < selected.size())
        report.warnings.push_back("some fitted peaks were omitted because derived SDOF parameters were not physically bounded");
    out = std::move(fitted);
    error.clear();
    return true;
}



namespace {
struct SymmetricEigenResult {
    std::array<double, kMaxCoupledBridgePorts> values{};
    std::array<std::array<double, kMaxCoupledBridgePorts>, kMaxCoupledBridgePorts> vectors{};
};

bool jacobiSymmetricEigen(std::array<std::array<double, kMaxCoupledBridgePorts>, kMaxCoupledBridgePorts> matrix,
                          int n, SymmetricEigenResult& result) {
    if (n < 2 || n > kMaxCoupledBridgePorts) return false;
    for (int i = 0; i < n; ++i) result.vectors[size_t(i)][size_t(i)] = 1.0;
    for (int iteration = 0; iteration < 96; ++iteration) {
        int p = 0, q = 1;
        double largest = 0.0;
        for (int i = 0; i < n; ++i)
            for (int j = i + 1; j < n; ++j)
                if (std::abs(matrix[size_t(i)][size_t(j)]) > largest) {
                    largest = std::abs(matrix[size_t(i)][size_t(j)]); p = i; q = j;
                }
        double diagonalScale = 0.0;
        for (int i = 0; i < n; ++i) diagonalScale = std::max(diagonalScale, std::abs(matrix[size_t(i)][size_t(i)]));
        if (largest <= std::max(1.0e-14, diagonalScale * 1.0e-12)) break;
        const double app = matrix[size_t(p)][size_t(p)];
        const double aqq = matrix[size_t(q)][size_t(q)];
        const double apq = matrix[size_t(p)][size_t(q)];
        const double tau = (aqq - app) / (2.0 * apq);
        const double t = std::copysign(1.0, tau) / (std::abs(tau) + std::sqrt(1.0 + tau * tau));
        const double c = 1.0 / std::sqrt(1.0 + t * t);
        const double sn = t * c;
        for (int k = 0; k < n; ++k) {
            if (k == p || k == q) continue;
            const double akp = matrix[size_t(k)][size_t(p)];
            const double akq = matrix[size_t(k)][size_t(q)];
            matrix[size_t(k)][size_t(p)] = matrix[size_t(p)][size_t(k)] = c * akp - sn * akq;
            matrix[size_t(k)][size_t(q)] = matrix[size_t(q)][size_t(k)] = sn * akp + c * akq;
        }
        matrix[size_t(p)][size_t(p)] = app - t * apq;
        matrix[size_t(q)][size_t(q)] = aqq + t * apq;
        matrix[size_t(p)][size_t(q)] = matrix[size_t(q)][size_t(p)] = 0.0;
        for (int k = 0; k < n; ++k) {
            const double vkp = result.vectors[size_t(k)][size_t(p)];
            const double vkq = result.vectors[size_t(k)][size_t(q)];
            result.vectors[size_t(k)][size_t(p)] = c * vkp - sn * vkq;
            result.vectors[size_t(k)][size_t(q)] = sn * vkp + c * vkq;
        }
    }
    for (int i = 0; i < n; ++i) result.values[size_t(i)] = matrix[size_t(i)][size_t(i)];
    return true;
}
}

bool validateMultiPortMobilityRecord(const MultiPortMobilityRecord& record, std::string& error) {
    const auto bad = [&error](const std::string& message) { error = message; return false; };
    if (record.sourceFile.empty() || record.sourceFile.size() > 32768
        || !isSha256Hex(record.sourceSha256) || record.sourceSizeBytes == 0)
        return bad("multi-port mobility source requires path, SHA-256 and byte size");
    if (!std::isfinite(record.sampleRate) || record.sampleRate < 8000.0 || record.sampleRate > 768000.0
        || !powerOfTwo(record.fftSize) || record.fftSize < 512 || record.fftSize > 16384)
        return bad("multi-port mobility sample rate or FFT size out of range");
    if (record.ports.size() < 2 || record.ports.size() > kMaxCoupledBridgePorts)
        return bad("multi-port mobility requires 2..8 bridge ports");
    std::set<std::string> ids;
    for (const auto& port : record.ports) {
        if (port.id.empty() || port.id.size() > 64 || !ids.insert(port.id).second
            || !finiteRange(port.xM, -5, 5) || !finiteRange(port.yM, -5, 5) || !finiteRange(port.zM, -5, 5))
            return bad("multi-port bridge port IDs or coordinates are invalid");
    }
    const size_t bins = size_t(record.fftSize / 2 + 1);
    const size_t p = record.ports.size();
    if (bins > kMaxMultiPortBridgeBins || record.transfer.size() != bins * p * p
        || record.coherence.size() != bins * p * p)
        return bad("multi-port mobility matrix dimensions do not match FFT grid and port count");
    for (size_t i = 0; i < record.transfer.size(); ++i) {
        const auto z = record.transfer[i];
        if (!std::isfinite(double(z.real())) || !std::isfinite(double(z.imag()))
            || std::abs(z) > 1.0e12f || !finiteRange(record.coherence[i], 0.0, 1.0))
            return bad("multi-port mobility contains a non-finite or out-of-range FRF value");
    }
    error.clear();
    return true;
}

bool loadMultiPortMobilityCsvFile(const std::string& path, MultiPortMobilityRecord& out, std::string& error) {
    const fs::path filePath = u8path(path);
    std::error_code ec;
    const uint64_t bytes = fs::file_size(filePath, ec);
    if (ec || bytes == 0 || bytes > 256ull * 1024ull * 1024ull) {
        error = "multi-port mobility CSV is missing, empty, or exceeds 256 MiB"; return false;
    }
    std::ifstream input(filePath, std::ios::binary);
    if (!input) { error = "cannot open multi-port mobility CSV"; return false; }

    MultiPortMobilityRecord candidate;
    candidate.sourceFile = path;
    candidate.sourceSizeBytes = bytes;
    std::string line;
    size_t lineNo = 0;
    bool signatureSeen = false, sampleRateSeen = false, fftSeen = false, frfStarted = false;
    std::vector<uint8_t> seen;
    while (std::getline(input, line)) {
        ++lineNo;
        if (line.empty() || line[0] == '#') continue;
        const auto f = splitCsv(line);
        if (!signatureSeen) {
            if (f.size() != 2 || f[0] != "SFIM_MULTIPORT_MOBILITY" || f[1] != "1") {
                error = "expected SFIM_MULTIPORT_MOBILITY,1 signature on line 1"; return false;
            }
            signatureSeen = true;
            continue;
        }
        if (f.empty()) continue;
        if (f[0] == "sample_rate") {
            double value = 0.0;
            if (frfStarted || f.size() != 2 || !parseNumber(f[1], value)
                || value < 8000 || value > 768000) {
                error = "invalid sample_rate metadata at line " + std::to_string(lineNo); return false;
            }
            candidate.sampleRate = value; sampleRateSeen = true;
        } else if (f[0] == "fft_size") {
            double value = 0.0;
            if (frfStarted || f.size() != 2 || !parseNumber(f[1], value)
                || std::floor(value) != value || value < 512 || value > 16384 || !powerOfTwo(int(value))) {
                error = "invalid fft_size metadata at line " + std::to_string(lineNo); return false;
            }
            candidate.fftSize = int(value); fftSeen = true;
        } else if (f[0] == "port") {
            if (frfStarted || f.size() != 5 || candidate.ports.size() >= kMaxCoupledBridgePorts) {
                error = "invalid or late port declaration at line " + std::to_string(lineNo); return false;
            }
            double x = 0, y = 0, z = 0;
            if (f[1].empty() || !parseNumber(f[2], x) || !parseNumber(f[3], y) || !parseNumber(f[4], z)
                || !finiteRange(x, -5, 5) || !finiteRange(y, -5, 5) || !finiteRange(z, -5, 5)) {
                error = "invalid port ID or coordinate at line " + std::to_string(lineNo); return false;
            }
            candidate.ports.push_back({f[1], float(x), float(y), float(z)});
        } else if (f[0] == "frf") {
            if (!sampleRateSeen || !fftSeen || candidate.ports.size() < 2 || f.size() != 7) {
                error = "FRF row encountered before complete metadata or with wrong column count at line " + std::to_string(lineNo); return false;
            }
            if (!frfStarted) {
                const size_t bins = size_t(candidate.fftSize / 2 + 1);
                const size_t cells = bins * candidate.ports.size() * candidate.ports.size();
                candidate.transfer.resize(cells);
                candidate.coherence.resize(cells);
                seen.assign(cells, 0);
                frfStarted = true;
            }
            double binValue = 0, driveValue = 0, responseValue = 0, real = 0, imag = 0, coh = 0;
            if (!parseNumber(f[1], binValue) || !parseNumber(f[2], driveValue) || !parseNumber(f[3], responseValue)
                || !parseNumber(f[4], real) || !parseNumber(f[5], imag) || !parseNumber(f[6], coh)
                || std::floor(binValue) != binValue || std::floor(driveValue) != driveValue
                || std::floor(responseValue) != responseValue || binValue < 0 || driveValue < 0 || responseValue < 0
                || binValue > candidate.fftSize / 2 || driveValue >= candidate.ports.size()
                || responseValue >= candidate.ports.size() || !finiteRange(real, -1.0e12, 1.0e12)
                || !finiteRange(imag, -1.0e12, 1.0e12) || !finiteRange(coh, 0, 1)) {
                error = "invalid FRF matrix entry at line " + std::to_string(lineNo); return false;
            }
            const size_t p = candidate.ports.size();
            const size_t index = (size_t(binValue) * p + size_t(responseValue)) * p + size_t(driveValue);
            if (seen[index]) { error = "duplicate FRF matrix cell at line " + std::to_string(lineNo); return false; }
            seen[index] = 1;
            candidate.transfer[index] = {float(real), float(imag)};
            candidate.coherence[index] = float(coh);
        } else {
            error = "unknown multi-port mobility CSV row type at line " + std::to_string(lineNo); return false;
        }
    }
    if (!signatureSeen || !frfStarted || std::find(seen.begin(), seen.end(), uint8_t(0)) != seen.end()) {
        error = "multi-port mobility CSV is incomplete: every bin and port pair is required"; return false;
    }
    if (!sha256File(path, candidate.sourceSha256, nullptr)) {
        error = "could not calculate multi-port mobility CSV SHA-256"; return false;
    }
    if (!validateMultiPortMobilityRecord(candidate, error)) return false;
    out = std::move(candidate);
    error.clear();
    return true;
}

bool fitCoupledBridgeModes(const MultiPortMobilityRecord& record,
                           const CoupledBridgeFitSettings& settings,
                           CoupledBridgeModel& out,
                           CoupledBridgeFitReport& report,
                           std::string& error) {
    report = {};
    const auto bad = [&error](const std::string& message) { error = message; return false; };
    std::string validation;
    if (!validateMultiPortMobilityRecord(record, validation)) return bad(validation);
    if (!finiteRange(settings.minHz, 10, record.sampleRate * 0.45)
        || !finiteRange(settings.maxHz, settings.minHz + 20, record.sampleRate * 0.49)
        || !finiteRange(settings.minimumCoherence, 0.0, 1.0)
        || !finiteRange(settings.maximumReciprocityResidual, 0.001, 0.5)
        || !finiteRange(settings.minimumProminenceDb, 1.0, 40.0)
        || !finiteRange(settings.minimumModeSpacingHz, 1.0, 2000.0)
        || settings.maximumModes < 1 || settings.maximumModes > kMaxCoupledBridgeModes)
        return bad("multi-port coupled bridge fit settings out of range");

    const int ports = int(record.ports.size());
    const size_t bins = size_t(record.fftSize / 2 + 1);
    const size_t p = size_t(ports);
    const auto index = [p](size_t bin, int response, int drive) {
        return (bin * p + size_t(response)) * p + size_t(drive);
    };
    double diffEnergy = 0.0, matrixEnergy = 0.0, coherenceSum = 0.0;
    size_t coherenceCount = 0;
    std::vector<double> trace(bins, 0.0);
    const size_t lo = std::max<size_t>(1, size_t(std::ceil(settings.minHz * record.fftSize / record.sampleRate)));
    const size_t hi = std::min(bins - 2, size_t(std::floor(settings.maxHz * record.fftSize / record.sampleRate)));
    if (hi <= lo + 4) return bad("multi-port mobility fit band is too narrow for the FFT grid");

    for (size_t bin = lo; bin <= hi; ++bin) {
        for (int i = 0; i < ports; ++i) {
            const auto diagonal = record.transfer[index(bin, i, i)];
            trace[bin] += std::abs(std::complex<double>(diagonal.real(), diagonal.imag()));
            for (int j = 0; j < ports; ++j) {
                const size_t ij = index(bin, i, j), ji = index(bin, j, i);
                const auto a = record.transfer[ij], b = record.transfer[ji];
                diffEnergy += std::norm(std::complex<double>(a.real() - b.real(), a.imag() - b.imag()));
                matrixEnergy += std::norm(std::complex<double>(a.real(), a.imag()));
                coherenceSum += record.coherence[ij]; ++coherenceCount;
            }
        }
    }
    report.reciprocityResidual = std::sqrt(diffEnergy / std::max(matrixEnergy, 1.0e-30));
    report.meanCoherence = coherenceSum / double(std::max<size_t>(1, coherenceCount));
    report.portsUsed = ports;
    if (report.reciprocityResidual > settings.maximumReciprocityResidual)
        return bad("multi-port FRF reciprocity residual exceeds configured limit");
    if (report.meanCoherence < settings.minimumCoherence)
        return bad("multi-port FRF mean coherence is below configured limit");

    struct Candidate { size_t bin = 0; double hz = 0, prominenceDb = 0; };
    std::vector<Candidate> candidates;
    const double df = record.sampleRate / double(record.fftSize);
    const double bandMean = std::accumulate(trace.begin() + static_cast<std::ptrdiff_t>(lo),
                                            trace.begin() + static_cast<std::ptrdiff_t>(hi + 1), 0.0)
                            / double(hi - lo + 1);
    for (size_t bin = lo + 2; bin + 2 <= hi; ++bin) {
        const double value = trace[bin];
        if (!(value > trace[bin - 1] && value >= trace[bin + 1])) continue;
        const double prominence = db20(value / std::max(1.0e-20, bandMean));
        if (prominence < settings.minimumProminenceDb) continue;
        candidates.push_back({bin, double(bin) * df, prominence});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.prominenceDb > b.prominenceDb;
    });
    report.candidateModes = int(candidates.size());
    if (candidates.empty()) return bad("no isolated peaks were found in the multi-port mobility trace");

    CoupledBridgeModel fitted;
    fitted.source = 2;
    fitted.portCount = ports;
    fitted.ports.reserve(record.ports.size());
    for (const auto& port : record.ports)
        fitted.ports.push_back({port.id, port.xM, port.yM, port.zM});
    fitted.sourceFile = record.sourceFile;
    fitted.sourceSha256 = record.sourceSha256;
    fitted.sourceSizeBytes = record.sourceSizeBytes;
    fitted.reciprocityResidual = float(report.reciprocityResidual);
    double confidenceSum = 0.0, rankResidualSum = 0.0;
    for (const auto& candidate : candidates) {
        if (int(fitted.modes.size()) >= settings.maximumModes) break;
        bool tooClose = false;
        for (const auto& existing : fitted.modes)
            if (std::abs(double(existing.hz) - candidate.hz) < settings.minimumModeSpacingHz) { tooClose = true; break; }
        if (tooClose) continue;

        const double peak = trace[candidate.bin];
        const double threshold = peak / std::sqrt(2.0);
        size_t left = candidate.bin, right = candidate.bin;
        while (left > lo && trace[left] >= threshold) --left;
        while (right < hi && trace[right] >= threshold) ++right;
        if (left == candidate.bin || right == candidate.bin || right <= left) continue;
        const double fLeft = interpolateCrossing(double(left) * df, trace[left], double(left + 1) * df,
                                                  trace[left + 1], threshold);
        const double fRight = interpolateCrossing(double(right - 1) * df, trace[right - 1], double(right) * df,
                                                   trace[right], threshold);
        const double width = fRight - fLeft;
        const double hz = candidate.hz;
        const double q = hz / width;
        if (!finiteRange(q, 0.5, 500.0)) continue;

        std::array<std::array<double, kMaxCoupledBridgePorts>, kMaxCoupledBridgePorts> matrix{};
        double matrixNorm2 = 0.0;
        for (int i = 0; i < ports; ++i)
            for (int j = 0; j < ports; ++j) {
                const auto a = record.transfer[index(candidate.bin, i, j)];
                const auto b = record.transfer[index(candidate.bin, j, i)];
                const double symmetricReal = 0.5 * (double(a.real()) + double(b.real()));
                matrix[size_t(i)][size_t(j)] = symmetricReal;
                matrixNorm2 += symmetricReal * symmetricReal;
            }
        SymmetricEigenResult eigen;
        if (!jacobiSymmetricEigen(matrix, ports, eigen)) continue;
        int largestIndex = 0;
        for (int i = 1; i < ports; ++i)
            if (eigen.values[size_t(i)] > eigen.values[size_t(largestIndex)]) largestIndex = i;
        const double lambda = eigen.values[size_t(largestIndex)];
        if (!finiteRange(lambda, 1.0e-12, 1.0e6)) continue;
        double nextEigen = 0.0;
        for (int i = 0; i < ports; ++i)
            if (i != largestIndex) nextEigen = std::max(nextEigen, std::abs(eigen.values[size_t(i)]));
        const double rankResidual = std::sqrt(std::max(0.0, matrixNorm2 - lambda * lambda))
                                    / std::sqrt(std::max(matrixNorm2, 1.0e-30));
        if (!std::isfinite(rankResidual) || rankResidual > 0.65 || nextEigen > lambda * 0.65) continue;

        double maxPhi = 0.0;
        for (int i = 0; i < ports; ++i)
            maxPhi = std::max(maxPhi, std::abs(eigen.vectors[size_t(i)][size_t(largestIndex)]));
        if (maxPhi < 1.0e-12) continue;
        CoupledBridgeMode mode;
        // Jacobi returns a unit-length eigenvector. After normalizing its peak
        // port participation to 1, scale the eigenvalue by maxPhi^2 so the
        // fitted mobility remains the modal coefficient of that normalized shape.
        const double modalMobility = lambda * maxPhi * maxPhi;
        mode.hz = float(hz); mode.q = float(q); mode.peakMobilityMPerSN = float(modalMobility);
        mode.dampingNsPerM = float(1.0 / modalMobility);
        mode.effectiveMassKg = float(q / (2.0 * kPi * hz * modalMobility));
        mode.stiffnessNPerM = float(q * 2.0 * kPi * hz / modalMobility);
        for (int i = 0; i < ports; ++i)
            mode.participation[size_t(i)] = float(eigen.vectors[size_t(i)][size_t(largestIndex)] / maxPhi);
        const double localCoherence = [&] {
            double sum = 0.0; size_t count = 0;
            for (int i = 0; i < ports; ++i) for (int j = 0; j < ports; ++j) {
                sum += record.coherence[index(candidate.bin, i, j)]; ++count;
            }
            return sum / double(count);
        }();
        mode.confidence = float(std::clamp(localCoherence * (1.0 - rankResidual)
                                           * (1.0 - report.reciprocityResidual), 0.0, 1.0));
        if (!finiteRange(mode.effectiveMassKg, 1.0e-9, 1.0e7)
            || !finiteRange(mode.dampingNsPerM, 1.0e-9, 1.0e12)
            || !finiteRange(mode.stiffnessNPerM, 1.0e-6, 1.0e16)) continue;
        fitted.modes.push_back(mode);
        confidenceSum += mode.confidence;
        rankResidualSum += rankResidual;
    }
    if (fitted.modes.empty()) return bad("no stable, approximately rank-one reciprocal modal residues could be fitted");
    std::sort(fitted.modes.begin(), fitted.modes.end(), [](const auto& a, const auto& b) { return a.hz < b.hz; });
    fitted.confidence = float(confidenceSum / double(fitted.modes.size()));
    report.fittedModes = int(fitted.modes.size());
    report.meanModalRankResidual = rankResidualSum / double(fitted.modes.size());
    out = std::move(fitted);
    error.clear();
    return true;
}

} // namespace sfim
