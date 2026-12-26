#include "DSP/BridgeMobilityBank.h"
#include "MeasurementEngine/SoundboardImpact.h"
#include "Profiles/InstrumentProfile.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>

using namespace sfim;

namespace {
bool check(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

SoundboardImpactRecord makePointMobilityFixture() {
    SoundboardImpactRecord record;
    record.setupId = "stage15-bridge-point-mobility";
    record.sourceFile = "synthetic-calibrated-frf.csv";
    record.sourceSha256 = std::string(64, 'c');
    record.sourceSizeBytes = 4096;
    record.sampleRate = 48000;
    record.fftSize = 4096;
    record.forceCalibrationNPerUnit = 500.0f;
    record.excitationXM = 0.0f;
    record.excitationYM = 0.0f;
    record.excitationZM = 0.0f;

    const struct Position { const char* id; float x, y; int kind; } positions[] = {
        {"bridge-point", 0.0f, 0.0f, 1},
        {"board-left", -0.32f, -0.25f, 2},
        {"board-right", 0.34f, 0.28f, 2}
    };
    constexpr double targetHz = 1200.0;
    constexpr double q = 32.0;
    constexpr double peakMobility = 0.01; // m/s/N
    const double halfWidth = targetHz / (2.0 * q);
    const size_t bins = size_t(record.fftSize / 2 + 1);
    for (const auto& pos : positions) {
        ImpactSensorFRF sensor;
        sensor.sensorId = pos.id;
        sensor.xM = pos.x; sensor.yM = pos.y; sensor.zM = 0.0f;
        sensor.axis = 2;
        sensor.responseKind = pos.kind;
        sensor.magnitudeSIperN.resize(bins);
        sensor.phaseRad.resize(bins);
        sensor.coherence.resize(bins, 0.96f);
        for (size_t k = 0; k < bins; ++k) {
            const double hz = double(k) * double(record.sampleRate) / double(record.fftSize);
            const double distance = (hz - targetHz) / halfWidth;
            const double mobility = 1.0e-5 + peakMobility / (1.0 + distance * distance);
            sensor.magnitudeSIperN[k] = float(mobility * (pos.kind == 1 ? 1.0 : 0.2));
            sensor.phaseRad[k] = float(-std::atan2(distance, 1.0));
        }
        record.sensors.push_back(std::move(sensor));
    }
    return record;
}
}

int main() {
    bool ok = true;
    std::string error;
    auto record = makePointMobilityFixture();
    ok &= check(validateImpactResponseRecord(record, error), "synthetic point-mobility FRF record failed validation");

    BridgeMobilityFitSettings settings;
    settings.minHz = 300.0;
    settings.maxHz = 2500.0;
    settings.minimumCoherence = 0.8;
    settings.minimumProminenceDb = 8.0;
    settings.maximumPointDistanceM = 0.025;
    settings.requiredAxis = 2;
    settings.maximumModes = 8;

    BridgeModel bridge;
    BridgeMobilityFitReport report;
    ok &= check(fitBridgeMobilityModes({record}, settings, bridge, report, error), "bridge point-mobility fit failed");
    ok &= check(bridge.source == 2 && !bridge.modes.empty(), "fitted bridge model lost measured provenance or modes");
    ok &= check(report.pointMobilityRecords == 1 && report.sensorsUsed == 1, "fit did not select exactly the driving-point velocity sensor");
    if (!bridge.modes.empty()) {
        const auto it = std::min_element(bridge.modes.begin(), bridge.modes.end(), [](const BridgeMode& a, const BridgeMode& b) {
            return std::abs(a.hz - 1200.0f) < std::abs(b.hz - 1200.0f);
        });
        ok &= check(std::abs(it->hz - 1200.0f) < 25.0f, "bridge modal frequency was not recovered");
        ok &= check(it->q > 15.0f && it->q < 70.0f, "bridge modal Q was not recovered");
        ok &= check(it->effectiveMassKg > 0.05f && it->effectiveMassKg < 5.0f, "effective modal mass outside expected synthetic-fixture range");
        ok &= check(it->dampingNsPerM > 50.0f && it->dampingNsPerM < 150.0f, "effective modal damping was not derived from point mobility");
        ok &= check(it->stiffnessNPerM > 1.0e6f && it->stiffnessNPerM < 1.0e9f, "effective modal stiffness outside expected synthetic-fixture range");
    }

    // Profile v7 persists and restores bridge SDOF equivalents.
    auto profile = makeDefaultPiano();
    profile.bridge = bridge;
    InstrumentProfile restored;
    ok &= check(profile.validate(error), "fitted bridge model failed profile validation");
    ok &= check(InstrumentProfile::deserialize(profile.serialize(), restored, error), "profile v7 bridge-model round trip failed");
    ok &= check(restored.bridge.source == 2 && restored.bridge.modes.size() == bridge.modes.size(), "profile did not preserve bridge modes");

    // Stage 14 profile v6 migrates without inventing a measured bridge model.
    std::string legacyV6 = makeDefaultPiano().serialize();
    const auto headerEnd = legacyV6.find('\n');
    std::string legacyPayload = legacyV6.substr(headerEnd + 1);
    const auto versionPos = legacyPayload.find("\"formatVersion\":9");
    ok &= check(versionPos != std::string::npos, "could not build v6 migration fixture from current profile");
    if (versionPos != std::string::npos)
        legacyPayload.replace(versionPos, std::string("\"formatVersion\":9").size(), "\"formatVersion\":6");
    const auto bridgeStart = legacyPayload.find(",\"bridge\":[");
    const auto bridgeModesKey = legacyPayload.find(",\"bridgeModes\":", bridgeStart == std::string::npos ? 0 : bridgeStart);
    const auto bridgeModesEnd = bridgeModesKey == std::string::npos ? std::string::npos : legacyPayload.find(']', bridgeModesKey);
    ok &= check(bridgeStart != std::string::npos && bridgeModesEnd != std::string::npos, "could not remove v7 bridge fields for legacy fixture");
    if (bridgeStart != std::string::npos && bridgeModesEnd != std::string::npos)
        legacyPayload.erase(bridgeStart, bridgeModesEnd - bridgeStart + 1);
    InstrumentProfile migratedV6;
    const std::string legacyText = "SFIMPROFILE " + std::to_string(crc32(legacyPayload)) + "\n" + legacyPayload;
    const bool migratedOk = InstrumentProfile::deserialize(legacyText, migratedV6, error);
    if (!migratedOk) std::cerr << "v6 migration detail: " << error << '\n';
    ok &= check(migratedOk, "Stage 14 profile v6 migration failed");
    ok &= check(migratedV6.formatVersion == kProfileFormatVersion && migratedV6.bridge.source == 0 && migratedV6.bridge.modes.empty(),
                "v6 migration invented bridge measurements or failed to promote format version");

    // An invalid measured model must be rejected, not silently repaired.
    auto invalidProfile = profile;
    invalidProfile.bridge.modes.front().relativeWeight = 0.0f;
    ok &= check(!invalidProfile.validate(error), "bridge modal weights outside normalized sum were accepted");

    // The real-time mobility approximation is allocation-free and bounded.
    BridgeMobilityBank bank;
    bank.configure(restored.bridge, 48000.0);
    std::array<double, 8192> input{}, output{};
    for (size_t i = 0; i < input.size(); ++i)
        input[i] = 0.3 * std::sin(2.0 * 3.141592653589793 * 1200.0 * double(i) / 48000.0)
                 + 0.1 * std::sin(2.0 * 3.141592653589793 * 430.0 * double(i) / 48000.0);
    bank.process(input.data(), output.data(), int(input.size()));
    double maxAbs = 0.0, difference = 0.0;
    for (size_t i = 0; i < output.size(); ++i) {
        ok &= check(std::isfinite(output[i]), "bridge mobility bank produced a non-finite sample");
        maxAbs = std::max(maxAbs, std::abs(output[i]));
        difference += std::abs(output[i] - input[i]);
    }
    ok &= check(maxAbs < 2.0, "bridge mobility bank exceeded bounded output range");
    ok &= check(difference > 1.0, "measured bridge model did not affect the signal");
    const int configuredModeCount = bank.modeCount();
    bank.reset();
    ok &= check(bank.modeCount() == configuredModeCount, "reset unexpectedly discarded the configured bridge model");

    // Invalid standalone DSP configuration must safely fall back to dry bypass.
    auto invalidModel = restored.bridge;
    if (!invalidModel.modes.empty()) invalidModel.modes.front().q = std::numeric_limits<float>::quiet_NaN();
    BridgeMobilityBank invalidBank;
    invalidBank.configure(invalidModel, 48000.0);
    ok &= check(invalidBank.modeCount() == 0, "non-finite bridge mode was not rejected by the DSP boundary");
    invalidBank.configure(restored.bridge, 0.0);
    ok &= check(invalidBank.modeCount() == 0, "invalid sample rate did not leave bridge DSP in safe bypass");

    // No measured bridge model must be a transparent pass-through.
    BridgeMobilityBank bypass;
    bypass.configure(BridgeModel{}, 48000.0);
    std::array<double, 64> dry{}, wet{};
    for (size_t i = 0; i < dry.size(); ++i) dry[i] = std::sin(double(i) * 0.13);
    bypass.process(dry.data(), wet.data(), int(dry.size()));
    for (size_t i = 0; i < dry.size(); ++i)
        ok &= check(wet[i] == dry[i], "legacy/default profile was not transparent through bridge stage");

    // A remote sensor or acceleration/force FRF must not be silently treated as point mobility.
    auto wrongKind = record;
    wrongKind.sensors[0].responseKind = 2;
    BridgeModel rejected;
    BridgeMobilityFitReport rejectedReport;
    ok &= check(!fitBridgeMobilityModes({wrongKind}, settings, rejected, rejectedReport, error),
                "acceleration/force FRF was incorrectly accepted as velocity/force point mobility");

    if (!ok) return 1;
    std::cout << "Stage15CoreSmoke: point mobility fit, SDOF equivalents, profile v7 and real-time bridge bank passed\n";
    return 0;
}
