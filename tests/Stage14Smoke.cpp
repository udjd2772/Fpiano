#include "MeasurementEngine/SoundboardImpact.h"
#include "DSP/ModalBank.h"
#include "Profiles/InstrumentProfile.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace sfim;

namespace {
bool check(bool condition, const char* message) {
    if (!condition) std::cerr << "Stage14CoreSmoke: " << message << '\n';
    return condition;
}

SoundboardImpactRecord syntheticImpact() {
    SoundboardImpactRecord record;
    record.setupId = "synthetic-board-grid-01";
    record.sourceFile = "synthetic-calibrated-frf.csv";
    record.sourceSha256 = std::string(64, 'a');
    record.sourceSizeBytes = 4096;
    record.sampleRate = 48000;
    record.fftSize = 8192;
    record.forceCalibrationNPerUnit = 1000.0f;
    record.excitationXM = -0.12f;
    record.excitationYM = 0.04f;
    record.excitationZM = 0.0f;
    const int n = record.fftSize / 2 + 1;
    struct SensorDef { const char* id; float x, y, mag, phase; int axis; };
    const SensorDef defs[] = {
        {"mic-LU", -0.34f,  0.22f, 0.52f, 0.10f, 2},
        {"mic-LL", -0.34f, -0.22f, 0.70f, 0.20f, 2},
        {"mic-RU",  0.34f,  0.22f, 0.32f, 0.76f, 2},
        {"mic-RL",  0.34f, -0.22f, 0.88f, 0.96f, 2}
    };
    constexpr double modeHz = 1734.0;
    constexpr double q = 46.0;
    for (const auto& def : defs) {
        ImpactSensorFRF sensor;
        sensor.sensorId = def.id;
        sensor.xM = def.x; sensor.yM = def.y; sensor.zM = 0.015f;
        sensor.axis = def.axis; sensor.responseKind = 2;
        sensor.magnitudeSIperN.resize(size_t(n));
        sensor.phaseRad.resize(size_t(n));
        sensor.coherence.resize(size_t(n), 0.96f);
        for (int k = 0; k < n; ++k) {
            const double hz = double(k) * record.sampleRate / record.fftSize;
            const double r = hz / modeHz;
            const std::complex<double> den{1.0 - r * r, r / q};
            const auto frf = double(def.mag) * std::polar(1.0, double(def.phase)) / den;
            sensor.magnitudeSIperN[size_t(k)] = float(std::abs(frf));
            sensor.phaseRad[size_t(k)] = float(std::arg(frf));
        }
        record.sensors.push_back(std::move(sensor));
    }
    return record;
}
}

int main() {
    bool ok = true;
    std::string error;

    // Validate and fit a direct, calibrated, spatially sampled impact FRF.
    auto impact = syntheticImpact();
    ok &= check(validateImpactResponseRecord(impact, error), "synthetic impact FRF record validation failed");
    SoundboardImpactFitSettings settings;
    settings.minHz = 500.0; settings.maxHz = 5000.0;
    settings.minimumProminenceDb = 4.0; settings.minimumRelativeLevelDb = -45.0;
    settings.minimumCoherence = 0.7; settings.minimumModeSpacingHz = 100.0;
    settings.maximumModes = 16;
    std::vector<BodyMode> modes;
    SoundboardImpactFitReport report;
    ok &= check(fitSoundboardImpactModes({impact}, settings, modes, report, error), "impact FRF modal fit failed");
    ok &= check(!modes.empty(), "impact FRF produced no modes");
    bool found = false;
    for (const auto& mode : modes) {
        if (std::abs(mode.hz - 1734.0f) < 15.0f) {
            found = true;
            ok &= check(mode.q > 20.0f && mode.q < 90.0f, "impact modal Q was not recovered within broad tolerance");
            ok &= check(mode.source == 2, "direct impact mode provenance is not source=2");
            ok &= check(mode.shape.size() == 4, "complex spatial mode shape did not retain all sensor points");
            ok &= check(mode.pan >= 0.0f && mode.pan <= 1.0f, "spatial mode pan was not derived");
            ok &= check(std::isfinite(mode.stereoPhase), "spatial mode phase is not finite");
            break;
        }
    }
    ok &= check(found, "1734 Hz synthetic soundboard mode was not recovered");
    ok &= check(report.sensorsUsed == 4 && report.fittedModes == int(modes.size()), "impact fit report counts are inconsistent");

    // Profile v6 persists complex mode-shape samples and direct-measurement provenance.
    auto profile = makeDefaultPiano();
    profile.body = modes;
    InstrumentProfile restored;
    ok &= check(InstrumentProfile::deserialize(profile.serialize(), restored, error), "profile v6 spatial-mode round trip failed");
    if (!restored.body.empty()) {
        const auto it = std::find_if(restored.body.begin(), restored.body.end(), [](const BodyMode& m) { return std::abs(m.hz - 1734.0f) < 15.0f; });
        ok &= check(it != restored.body.end() && it->shape.size() == 4, "profile lost spatial modal shape points");
        if (it != restored.body.end()) ok &= check(it->source == 2, "profile lost direct-measurement provenance");
    }

    // Mode-shape coordinates drive the left/right modal radiation during configure.
    BodyMode spatial;
    spatial.hz = 900.0f; spatial.q = 28.0f; spatial.gain = 0.5f; spatial.pan = 0.5f;
    spatial.source = 2;
    spatial.shape = {
        {-0.3f, -0.2f, 0.0f, 0.8f, 0.0f, 0.95f, 2},
        {-0.3f,  0.2f, 0.0f, 0.7f, 0.0f, 0.95f, 2},
        { 0.3f, -0.2f, 0.0f, 0.2f, 0.5f, 0.95f, 2},
        { 0.3f,  0.2f, 0.0f, 0.3f, 0.4f, 0.95f, 2}
    };
    ModalBank bank;
    bank.configure({spatial}, 48000.0);
    std::array<double, 512> in{}, left{}, right{};
    for (size_t i = 0; i < in.size(); ++i) in[i] = std::sin(kTwoPi * 900.0 * double(i) / 48000.0);
    bank.process(in.data(), left.data(), right.data(), int(in.size()), 1.0);
    double el = 0.0, er = 0.0;
    for (size_t i = 0; i < in.size(); ++i) { el += left[i] * left[i]; er += right[i] * right[i]; }
    ok &= check(el > 0.0 && er > 0.0 && el > er * 2.0, "spatial mode shape was not applied to stereo radiation");

    // Dataset v2 round-trips calibrated impact FRFs; v1 remains loadable without impacts.
    InstrumentDataset dataset;
    dataset.instrumentName = "Stage14 impact dataset";
    dataset.impactResponses.push_back(impact);
    InstrumentDataset restoredDataset;
    ok &= check(InstrumentDataset::deserialize(dataset.serialize(), restoredDataset, error), "dataset v2 impact FRF round trip failed");
    ok &= check(restoredDataset.impactResponses.size() == 1, "dataset did not preserve impact response records");
    if (!restoredDataset.impactResponses.empty())
        ok &= check(restoredDataset.impactResponses[0].sensors[0].coherence.size() == size_t(impact.fftSize / 2 + 1),
                    "dataset did not preserve full FRF arrays");
    DatasetMergeReport mergeReport;
    ok &= check(restoredDataset.mergeFrom(dataset, mergeReport, error), "impact dataset merge failed");
    ok &= check(mergeReport.duplicatesSkipped == 1 && mergeReport.addedImpactResponses == 0,
                "identical impact setup was not deduplicated");

    std::string legacyText = dataset.serialize();
    const auto versionPos = legacyText.find("\"formatVersion\":2");
    const auto impactPos = legacyText.find(",\"impactResponses\":");
    if (versionPos != std::string::npos && impactPos != std::string::npos) {
        legacyText.replace(versionPos, std::string("\"formatVersion\":2").size(), "\"formatVersion\":1");
        const auto end = legacyText.find(']', impactPos + 1);
        (void)end;
        // Construct a minimal valid v1 dataset explicitly to exercise the migration path.
        const std::string v1 = "{\"formatVersion\":1,\"instrumentName\":\"legacy\",\"engineVersion\":\"old\",\"createdUnixMs\":0,\"notes\":[],\"noises\":[]}";
        InstrumentDataset legacy;
        ok &= check(InstrumentDataset::deserialize(v1, legacy, error), "legacy dataset v1 migration failed");
        ok &= check(legacy.formatVersion == InstrumentDataset::kFormatVersion && legacy.impactResponses.empty(),
                    "legacy dataset was not migrated to current in-memory version");
    } else ok &= check(false, "could not construct legacy dataset migration fixture");

    // CSV importer fixture with a smaller FFT grid and 3 non-collinear sensors.
    const auto csvPath = std::filesystem::temp_directory_path() / "sfim_stage14_impact_fixture.csv";
    {
        std::ofstream csv(csvPath, std::ios::binary | std::ios::trunc);
        csv << "setup_id,source_file,source_sha256,source_size_bytes,sample_rate,fft_size,force_calibration_n_per_unit,excitation_x_m,excitation_y_m,excitation_z_m,sensor_id,sensor_x_m,sensor_y_m,sensor_z_m,axis,response_kind,bin_index,magnitude_si_per_n,phase_rad,coherence\n";
        struct Pos { const char* id; double x, y; } pos[] = {{"A",-0.3,-0.2},{"B",0.3,-0.2},{"C",0.0,0.3}};
        constexpr int fft = 512;
        for (const auto& sensor : pos) for (int bin = 0; bin <= fft / 2; ++bin)
            csv << "csv-setup,impact.csv," << std::string(64, 'b') << ",512,48000," << fft << ",500,0,0,0,"
                << sensor.id << ',' << sensor.x << ',' << sensor.y << ",0,2,2," << bin << ","
                << (0.001 + 0.01 / (1.0 + std::abs(bin - 17))) << ",0.1,0.95\n";
    }
    std::vector<SoundboardImpactRecord> imported;
    ok &= check(loadImpactFrfCsvFile(csvPath.string(), imported, error), "impact FRF CSV import failed");
    ok &= check(imported.size() == 1 && imported[0].sensors.size() == 3, "impact FRF CSV grouping failed");
    std::error_code removeError;
    std::filesystem::remove(csvPath, removeError);

    // Bad coherence and malformed shapes are rejected before they reach profile/DSP code.
    auto invalid = impact;
    invalid.sensors[0].coherence[10] = 1.2f;
    ok &= check(!validateImpactResponseRecord(invalid, error), "out-of-range impact coherence was accepted");
    auto incomplete = impact;
    incomplete.sensors[0].phaseRad.pop_back();
    ok &= check(!validateImpactResponseRecord(incomplete, error), "mismatched impact FRF array length was accepted");

    if (!ok) return 1;
    std::cout << "Stage14CoreSmoke: impact FRF, spatial modal fit, profile/dataset persistence and CSV import passed\n";
    return 0;
}
