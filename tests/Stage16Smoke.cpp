#include "DSP/MultiPortBridgeBank.h"
#include "MeasurementEngine/SoundboardImpact.h"
#include "Profiles/InstrumentProfile.h"
#include "Core/Common.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <string>
#include <vector>

using namespace sfim;

namespace {
bool check(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

MultiPortMobilityRecord makeFixture() {
    MultiPortMobilityRecord r;
    r.sourceFile = "synthetic-multi-port-bridge-frf.csv";
    r.sourceSha256 = std::string(64, 'a');
    r.sourceSizeBytes = 65536;
    r.sampleRate = 48000.0;
    r.fftSize = 8192;
    r.ports = {{"drive-A", -0.25f, -0.08f, 0.0f},
               {"drive-B", 0.05f, 0.12f, 0.0f},
               {"drive-C", 0.31f, -0.04f, 0.0f}};
    constexpr double targetHz = 1800.0;
    constexpr double q = 30.0;
    constexpr double mass = 0.42;
    const double omega0 = 2.0 * kPi * targetHz;
    const double damping = mass * omega0 / q;
    const std::array<double, 3> phi{1.0, -0.65, 0.28};
    const size_t bins = size_t(r.fftSize / 2 + 1);
    r.transfer.resize(bins * 9);
    r.coherence.resize(bins * 9, 0.985f);
    for (size_t bin = 0; bin < bins; ++bin) {
        const double hz = double(bin) * r.sampleRate / double(r.fftSize);
        const double omega = 2.0 * kPi * hz;
        const std::complex<double> denominator(mass * (omega0 * omega0 - omega * omega), damping * omega);
        const std::complex<double> numerator(0.0, omega);
        const auto modal = numerator / denominator;
        for (int response = 0; response < 3; ++response) {
            for (int drive = 0; drive < 3; ++drive) {
                const size_t index = (bin * 3 + size_t(response)) * 3 + size_t(drive);
                const auto value = modal * (phi[size_t(response)] * phi[size_t(drive)]);
                r.transfer[index] = {float(value.real()), float(value.imag())};
            }
        }
    }
    return r;
}

std::string withProfilePayload(const std::string& original, const std::string& replacement) {
    const auto nl = original.find('\n');
    return "SFIMPROFILE " + std::to_string(crc32(replacement)) + "\n" + replacement;
}
}

int main() {
    bool ok = true;
    std::string error;
    auto record = makeFixture();
    ok &= check(validateMultiPortMobilityRecord(record, error), "synthetic multi-port mobility FRF validation failed");

    CoupledBridgeFitSettings settings;
    settings.minHz = 400.0;
    settings.maxHz = 5000.0;
    settings.minimumCoherence = 0.8;
    settings.maximumReciprocityResidual = 0.02;
    settings.minimumProminenceDb = 3.0;
    settings.minimumModeSpacingHz = 80.0;
    settings.maximumModes = 8;
    CoupledBridgeModel fitted;
    CoupledBridgeFitReport report;
    ok &= check(fitCoupledBridgeModes(record, settings, fitted, report, error), "multi-port modal fitter failed");
    ok &= check(fitted.source == 2 && fitted.portCount == 3 && fitted.ports.size() == 3,
                "fitted multi-port model lost measured source or port geometry");
    ok &= check(fitted.modes.size() == 1, "single-mode fixture did not yield one retained coupled mode");
    if (!fitted.modes.empty()) {
        const auto& mode = fitted.modes.front();
        ok &= check(std::abs(mode.hz - 1800.0f) < 16.0f, "coupled bridge resonance frequency was not recovered");
        ok &= check(mode.q > 18.0f && mode.q < 48.0f, "coupled bridge Q was not recovered");
        ok &= check(std::abs(mode.participation[0] - 1.0f) < 0.02f, "first modal participation was not normalized");
        ok &= check(std::abs(mode.participation[1] + 0.65f) < 0.05f, "negative cross-port modal phase/sign was not recovered");
        ok &= check(std::abs(mode.participation[2] - 0.28f) < 0.05f, "third modal participation was not recovered");
        ok &= check(std::abs(mode.effectiveMassKg - 0.42f) / 0.42f < 0.18,
                    "effective modal mass did not account for normalized modal participation");
        ok &= check(std::abs(mode.dampingNsPerM - 2.0f * kPi * 1800.0f * 0.42f / 30.0f)
                    / (2.0 * kPi * 1800.0 * 0.42 / 30.0) < 0.18,
                    "effective modal damping did not match the normalized synthetic mode");
    }
    ok &= check(report.reciprocityResidual < 1.0e-5 && report.meanCoherence > 0.98,
                "reciprocity/coherence quality metrics incorrect for synthetic fixture");

    // Profile v9 preserves Stage 17 string-to-bridge routing while retaining the coupled model.
    auto profile = makeDefaultPiano();
    profile.coupledBridge = fitted;
    ok &= check(profile.validate(error), "coupled bridge model failed profile validation");
    InstrumentProfile restored;
    ok &= check(InstrumentProfile::deserialize(profile.serialize(), restored, error), "profile v9 coupled model round trip failed");
    ok &= check(restored.coupledBridge.portCount == 3 && restored.coupledBridge.modes.size() == fitted.modes.size()
                && restored.coupledBridge.sourceSha256 == record.sourceSha256,
                "profile v9 did not preserve multi-port model or source provenance");

    // A v7 profile is read and promoted without inventing a multi-port model.
    std::string payload = makeDefaultPiano().serialize();
    const auto nl = payload.find('\n');
    payload = payload.substr(nl + 1);
    const auto versionAt = payload.find("\"formatVersion\":9");
    ok &= check(versionAt != std::string::npos, "could not create v7 migration fixture");
    if (versionAt != std::string::npos)
        payload.replace(versionAt, std::string("\"formatVersion\":9").size(), "\"formatVersion\":8");
    InstrumentProfile migrated;
    const bool migratedOk = InstrumentProfile::deserialize(withProfilePayload({}, payload), migrated, error);
    ok &= check(migratedOk, "Stage 16 profile v8 migration failed");
    ok &= check(migrated.formatVersion == kProfileFormatVersion && migrated.coupledBridge.source == 0
                && migrated.coupledBridge.modes.empty(), "v7 migration fabricated coupled bridge data");

    // Reject non-reciprocal transfer matrices rather than forcing symmetry silently.
    auto nonReciprocal = record;
    const size_t badIndex = (307u * 3u + 0u) * 3u + 1u;
    nonReciprocal.transfer[badIndex] *= 3.0f;
    CoupledBridgeModel rejected;
    CoupledBridgeFitReport rejectedReport;
    ok &= check(!fitCoupledBridgeModes(nonReciprocal, settings, rejected, rejectedReport, error),
                "strongly non-reciprocal multi-port FRF was accepted");

    // CSV parser requires complete matrices, validates units/ranges and hashes the source bytes.
    const auto csvPath = std::filesystem::temp_directory_path() / "sfim-stage16-multiport.csv";
    {
        std::ofstream csv(csvPath, std::ios::binary | std::ios::trunc);
        csv << "SFIM_MULTIPORT_MOBILITY,1\n"
            << "sample_rate," << std::setprecision(12) << record.sampleRate << "\n"
            << "fft_size," << record.fftSize << "\n";
        for (const auto& port : record.ports)
            csv << "port," << port.id << ',' << port.xM << ',' << port.yM << ',' << port.zM << "\n";
        const size_t bins = size_t(record.fftSize / 2 + 1);
        for (size_t bin = 0; bin < bins; ++bin)
            for (int drive = 0; drive < 3; ++drive)
                for (int response = 0; response < 3; ++response) {
                    const size_t index = (bin * 3 + size_t(response)) * 3 + size_t(drive);
                    const auto z = record.transfer[index];
                    csv << "frf," << bin << ',' << drive << ',' << response << ','
                        << std::setprecision(9) << z.real() << ',' << z.imag() << ','
                        << record.coherence[index] << "\n";
                }
    }
    MultiPortMobilityRecord loaded;
    ok &= check(loadMultiPortMobilityCsvFile(csvPath.string(), loaded, error), "multi-port FRF CSV import failed");
    ok &= check(loaded.ports.size() == 3 && loaded.transfer.size() == record.transfer.size()
                && loaded.sourceSha256.size() == 64 && loaded.sourceSizeBytes > 0,
                "CSV import did not preserve matrix dimensions or content identity");
    std::error_code fileEc;
    std::filesystem::remove(csvPath, fileEc);

    // Real-time state-space bank: impulse at port 0 produces reciprocal transfer to port 1.
    MultiPortBridgeBank bank;
    bank.configure(fitted, 48000.0);
    ok &= check(bank.configured() && bank.portCount() == 3 && bank.modeCount() == 1,
                "multi-port state-space bank configuration failed");
    constexpr int sampleCount = 4096;
    std::array<std::array<double, sampleCount>, 3> forceA{}, velocityA{}, forceB{}, velocityB{};
    forceA[0][0] = 1.0;
    forceB[1][0] = 1.0;
    std::array<const double*, 3> inA{forceA[0].data(), forceA[1].data(), forceA[2].data()};
    std::array<double*, 3> outA{velocityA[0].data(), velocityA[1].data(), velocityA[2].data()};
    std::array<const double*, 3> inB{forceB[0].data(), forceB[1].data(), forceB[2].data()};
    std::array<double*, 3> outB{velocityB[0].data(), velocityB[1].data(), velocityB[2].data()};
    bank.process(inA.data(), outA.data(), sampleCount);
    if (!fitted.modes.empty()) {
        const auto& mode = fitted.modes.front();
        const double h = 1.0 / 48000.0;
        const double omega = 2.0 * kPi * double(mode.hz);
        const double mass = double(mode.effectiveMassKg);
        const double dampingPerMass = double(mode.dampingNsPerM) / mass;
        const double alpha = 0.5 * h * dampingPerMass;
        const double beta = 0.25 * h * h * omega * omega;
        const double det = 1.0 + alpha + beta;
        const double expectedSecondVelocity = (-h * omega * omega / det)
                * (h * h / (2.0 * mass) / det)
            + ((1.0 - alpha - beta) / det) * (h / mass / det);
        const double firstEndpointVelocity = h / mass / det;
        const double expectedFirstIntervalVelocity = 0.5 * firstEndpointVelocity;
        const double expectedSecondIntervalVelocity = 0.5 * (firstEndpointVelocity + expectedSecondVelocity);
        ok &= check(std::abs(velocityA[0][0] - expectedFirstIntervalVelocity) < 1.0e-10,
                    "state-space interval output does not match Tustin midpoint velocity");
        ok &= check(std::abs(velocityA[0][1] - expectedSecondIntervalVelocity)
                    < std::max(1.0e-12, std::abs(expectedSecondIntervalVelocity) * 1.0e-8),
                    "state-space transition/output does not match exact Tustin coefficients");
    }
    MultiPortBridgeBank reciprocalBank;
    reciprocalBank.configure(fitted, 48000.0);
    reciprocalBank.process(inB.data(), outB.data(), sampleCount);
    double crossEnergy = 0.0, work = 0.0, maxDiff = 0.0;
    for (int i = 0; i < sampleCount; ++i) {
        crossEnergy += std::abs(velocityA[1][size_t(i)]);
        work += forceA[0][size_t(i)] * velocityA[0][size_t(i)] / 48000.0;
        maxDiff = std::max(maxDiff, std::abs(velocityA[1][size_t(i)] - velocityB[0][size_t(i)]));
        for (int p = 0; p < 3; ++p)
            ok &= check(std::isfinite(velocityA[size_t(p)][size_t(i)]) && std::isfinite(velocityB[size_t(p)][size_t(i)]),
                        "state-space network emitted a non-finite sample");
    }
    ok &= check(crossEnergy > 1.0e-6, "force at one port did not excite the other bridge ports");
    ok &= check(maxDiff < 1.0e-10, "multi-port transfer violated reciprocal port exchange");
    ok &= check(work >= 0.0 && std::isfinite(work), "passive modal network produced negative input work for an impulse");
    const int retainedModes = bank.modeCount();
    bank.reset();
    ok &= check(bank.modeCount() == retainedModes && bank.configured(), "runtime reset discarded coupled bridge configuration");

    auto unstable = fitted;
    if (!unstable.modes.empty()) unstable.modes[0].dampingNsPerM = -1.0f;
    MultiPortBridgeBank invalidBank;
    invalidBank.configure(unstable, 48000.0);
    ok &= check(!invalidBank.configured(), "negative damping was accepted by real-time state-space bank");

    if (!ok) return 1;
    std::cout << "Stage16CoreSmoke: reciprocal multi-port fitting, profile migration, strict CSV and passive state-space bank passed\n";
    return 0;
}
