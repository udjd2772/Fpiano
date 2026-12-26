#pragma once
#include "MeasurementEngine/InstrumentDataset.h"
#include <string>
#include <vector>
#include <complex>

namespace sfim {

struct SoundboardImpactFitSettings {
    double minHz = 80.0;
    double maxHz = 12000.0;
    double minimumCoherence = 0.65;
    double minimumProminenceDb = 5.0;
    double minimumRelativeLevelDb = -32.0;
    double minimumModeSpacingHz = 18.0;
    int maximumModes = 48;
};

struct SoundboardImpactFitReport {
    int inputRecords = 0;
    int sensorsUsed = 0;
    int candidatePeaks = 0;
    int fittedModes = 0;
    double meanCoherence = 0.0;
    double frequencyResolutionHz = 0.0;
    std::vector<std::string> warnings;
};

/**
    Load a calibrated impact-FRF CSV. The CSV contains one row per sensor/bin:
    setup_id,source_file,source_sha256,source_size_bytes,sample_rate,fft_size,
    force_calibration_n_per_unit,excitation_x_m,excitation_y_m,excitation_z_m,
    sensor_id,sensor_x_m,sensor_y_m,sensor_z_m,axis,response_kind,bin_index,
    magnitude_si_per_n,phase_rad,coherence

    FRF magnitude/phase must already be calculated from measured force and response
    channels and expressed in SI response units per Newton. This loader does not
    infer force from ordinary audio recordings.
*/
bool loadImpactFrfCsvFile(const std::string& utf8Path,
                          std::vector<SoundboardImpactRecord>& out,
                          std::string& error);

/** Fit modes from instrumented, calibrated FRFs. Directly measured modes use source=2. */
bool fitSoundboardImpactModes(const std::vector<SoundboardImpactRecord>& records,
                              const SoundboardImpactFitSettings& settings,
                              std::vector<BodyMode>& out,
                              SoundboardImpactFitReport& report,
                              std::string& error);


/** Settings for fitting the bridge driving-point mobility from a calibrated FRF.
    Only velocity/force (m/s/N) sensors sufficiently close to the impact point
    are accepted; ordinary acceleration/force soundboard FRFs are not silently
    treated as point mobility. */
struct BridgeMobilityFitSettings {
    double minHz = 25.0;
    double maxHz = 6000.0;
    double minimumCoherence = 0.75;
    double minimumProminenceDb = 6.0;
    double minimumRelativeLevelDb = -30.0;
    double minimumModeSpacingHz = 22.0;
    double maximumPointDistanceM = 0.035;
    int requiredAxis = 2; // board-normal velocity by default
    int maximumModes = 24;
};

struct BridgeMobilityFitReport {
    int inputRecords = 0;
    int pointMobilityRecords = 0;
    int sensorsUsed = 0;
    int candidateModes = 0;
    int fittedModes = 0;
    double meanCoherence = 0.0;
    double meanPointDistanceM = 0.0;
    std::vector<std::string> warnings;
};

/**
    Fit effective single-DOF bridge modal equivalents from calibrated point
    mobility H_vF = velocity/force. At an isolated resonance, c ~= 1/|H|,
    m ~= Q*c/omega, k ~= m*omega^2. These are effective modal values, not a
    unique inversion of the complete bridge mechanical impedance.
*/
bool fitBridgeMobilityModes(const std::vector<SoundboardImpactRecord>& records,
                            const BridgeMobilityFitSettings& settings,
                            BridgeModel& out,
                            BridgeMobilityFitReport& report,
                            std::string& error);

/** One spatial port in a reciprocal multi-port bridge mobility measurement. */
struct MultiPortBridgePort {
    std::string id;
    float xM = 0.0f, yM = 0.0f, zM = 0.0f;
};

/** Complete complex mobility matrix H_ij = velocity(response i) / force(drive j).
    transfer and coherence are flattened as [bin][responsePort][drivePort]. */
struct MultiPortMobilityRecord {
    std::string sourceFile;
    std::string sourceSha256;
    uint64_t sourceSizeBytes = 0;
    double sampleRate = 48000.0;
    int fftSize = 4096;
    std::vector<MultiPortBridgePort> ports;
    std::vector<std::complex<float>> transfer;
    std::vector<float> coherence;
};

inline constexpr size_t kMaxMultiPortBridgeBins = 8193;

bool validateMultiPortMobilityRecord(const MultiPortMobilityRecord& record, std::string& error);
/** Strict interchange CSV: SFIM_MULTIPORT_MOBILITY,1; sample_rate/fft_size;
    port,id,x_m,y_m,z_m; then frf,bin,drive,response,real_m_per_n_s,imag_m_per_n_s,coherence. */
bool loadMultiPortMobilityCsvFile(const std::string& utf8Path,
                                  MultiPortMobilityRecord& out,
                                  std::string& error);

struct CoupledBridgeFitSettings {
    double minHz = 80.0;
    double maxHz = 10000.0;
    double minimumCoherence = 0.8;
    double maximumReciprocityResidual = 0.12;
    double minimumProminenceDb = 6.0;
    double minimumModeSpacingHz = 24.0;
    int maximumModes = kMaxCoupledBridgeModes;
};

struct CoupledBridgeFitReport {
    int portsUsed = 0;
    int candidateModes = 0;
    int fittedModes = 0;
    double meanCoherence = 0.0;
    double reciprocityResidual = 0.0;
    double meanModalRankResidual = 0.0;
    std::vector<std::string> warnings;
};

bool fitCoupledBridgeModes(const MultiPortMobilityRecord& record,
                           const CoupledBridgeFitSettings& settings,
                           CoupledBridgeModel& out,
                           CoupledBridgeFitReport& report,
                           std::string& error);

} // namespace sfim
