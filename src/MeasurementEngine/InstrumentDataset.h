#pragma once
#include "Core/Json.h"
#include "Profiles/InstrumentProfile.h"
#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>
#include <map>

namespace sfim {

inline constexpr size_t kMaxDatasetBodyResidualBins = 384;
inline constexpr size_t kMaxImpactResponseBins = 8193;
inline constexpr size_t kMaxImpactSensors = 32;

/** One immutable provenance record for a successfully analysed note sample. */
struct MeasuredSampleRecord {
    std::string sourceFile;
    std::string sourceSha256; ///< SHA-256 of original audio file bytes; empty means not yet indexed
    uint64_t sourceSizeBytes = 0;
    std::string microphone;
    int midi = -1;
    int roundRobin = 0;
    int velocityLow = 1;
    int velocityHigh = 127;
    int sampleRate = 0;
    int channels = 0;
    uint64_t frames = 0;

    float velocity = 0.0f;
    float f0 = 0.0f;
    float inharmonicity = 0.0f;
    float tuningCents = 0.0f;
    float detuneCents = 0.0f;
    int stringCount = 0;
    float bridgeCoupling = 0.0f;
    float pan = -1.0f;
    float attackMs = 0.0f;
    float releaseT60 = 0.0f;
    float noiseT60 = 0.0f;
    std::array<float, kNoiseBands> noiseBands{};
    float confidence = 0.0f;
    float decayFit = 0.0f;
    float inharmonicityFit = 0.0f;
    float noiseSnrDb = 0.0f;
    float stereoCorrelation = 0.0f;
    int selectedChannel = 0;

    StringPhysicalModel stringPhysics;
    int partialCount = 0;
    std::vector<PartialModel> partials; ///< complete per-partial model, not just aggregate summaries
    std::vector<float> bodyResidualGrid; ///< normalized residual spectrum, legacy-compatible
    std::vector<float> bodyLeftResidualGrid; ///< per-frequency left-channel magnitude
    std::vector<float> bodyRightResidualGrid; ///< per-frequency right-channel magnitude
    std::vector<float> bodyStereoPhaseGrid; ///< right-vs-left phase, radians
    float meanT60Fast = 0.0f;
    float meanT60Mid = 0.0f;
    float meanT60Slow = 0.0f;
    float meanMidMix = 0.0f;
    float meanSlowMix = 0.0f;

    bool calibrationAccepted = false;
    float calibrationBeforeErrorDb = -1.0f;
    float calibrationAfterErrorDb = -1.0f;
    float calibrationImprovementDb = 0.0f;
    float resynthesisOnsetDb = -1.0f;
    float resynthesisLateDb = -1.0f;
    float resynthesisEnvelopeDb = -1.0f;
    float resynthesisSpectralDb = -1.0f;
    float resynthesisStereoDb = -1.0f;
    float resynthesisCompositeDb = -1.0f;
    float resynthesisAlignmentMs = 0.0f;
};

struct MeasuredNoiseRecord {
    std::string sourceFile;
    std::string sourceSha256;
    uint64_t sourceSizeBytes = 0;
    std::string microphone;
    bool release = false;
    bool pedal = false;
    int sampleRate = 0;
    int channels = 0;
    uint64_t frames = 0;
    float amplitude = 0.0f;
    float centreHz = 0.0f;
    float t60 = 0.0f;
};


struct StringGeometryEntry {
    int midi = -1;
    float speakingLengthM = 0.0f;
    float linearDensityKgPerM = 0.0f;
    float wireDiameterM = 0.0f;
    float youngsModulusPa = 0.0f; ///< optional; 0 = infer effective value from measured B
    int source = 1; ///< 1 user-supplied, 2 measured geometry
};

/** Per-key geometry lookup loaded from an explicit CSV, never guessed from pitch. */
class StringGeometryDatabase {
public:
    bool loadCsvFile(const std::string& utf8Path, std::string& error);
    bool saveCsvFile(const std::string& utf8Path, std::string& error) const;
    bool lookup(int midi, StringPhysicalModel& out) const;
    size_t size() const { return entries.size(); }
private:
    std::map<int, StringGeometryEntry> entries;
};

/** One calibrated FRF response channel from a sensor at a known board coordinate.
    magnitudeSIperN is displacement/force, velocity/force or acceleration/force
    according to responseKind. phaseRad and coherence share the same uniform FFT grid. */
struct ImpactSensorFRF {
    std::string sensorId;
    float xM = 0.0f, yM = 0.0f, zM = 0.0f;
    int axis = 2;          ///< measured direction: 0=x, 1=y, 2=z
    int responseKind = 2;  ///< 0=displacement, 1=velocity, 2=acceleration
    std::vector<float> magnitudeSIperN;
    std::vector<float> phaseRad;
    std::vector<float> coherence;
};

/** Instrumented impact-hammer measurement. Responses are already calibrated FRFs;
    raw audio alone is insufficient to infer force-normalized FRFs. */
struct SoundboardImpactRecord {
    std::string setupId;
    std::string sourceFile;
    std::string sourceSha256;
    uint64_t sourceSizeBytes = 0;
    int sampleRate = 48000;
    int fftSize = 8192;
    float forceCalibrationNPerUnit = 1.0f; ///< calibration provenance of the impact-force channel
    float excitationXM = 0.0f, excitationYM = 0.0f, excitationZM = 0.0f;
    std::vector<ImpactSensorFRF> sensors;
};

bool validateImpactResponseRecord(const SoundboardImpactRecord& record, std::string& error);

struct DatasetMergeReport {
    size_t addedNotes = 0;
    size_t addedNoises = 0;
    size_t addedImpactResponses = 0;
    size_t duplicatesSkipped = 0;
    size_t repeatedTakesKept = 0;
    size_t recordsWithoutHash = 0;
};

struct RepeatTakeSummary {
    int midi = -1;
    int roundRobin = 0;
    int velocityLow = 1;
    int velocityHigh = 127;
    std::string microphone;
    int takeCount = 0;
    float medianF0Hz = 0.0f;
    float f0StdCents = 0.0f;
    float medianInharmonicity = 0.0f;
    float inharmonicityMad = 0.0f;
    float meanSlowT60 = 0.0f;
    float slowT60Std = 0.0f;
    float meanConfidence = 0.0f;
};

struct KeyCoverage {
    int midi = -1;
    int sampleCount = 0;
    int velocityLayerCount = 0;
    int lowestVelocity = 127;
    int highestVelocity = 1;
};

struct VelocityGap {
    int midi = -1;
    int velocityLow = 1;
    int velocityHigh = 127;
};

struct CoverageAudit {
    std::vector<int> missingKeys;
    std::vector<int> underLayerKeys;
    std::vector<VelocityGap> velocityGaps;
    int expectedKeyCount = 0;
    int measuredKeyCount = 0;
};

/** Portable, versioned measurement archive. Contains analysis metadata, not PCM. */
struct InstrumentDataset {
    static constexpr int kFormatVersion = 2;
    int formatVersion = kFormatVersion;
    std::string instrumentName;
    std::string engineVersion = "SFIM-Stage12";
    uint64_t createdUnixMs = 0;
    std::vector<MeasuredSampleRecord> notes;
    std::vector<MeasuredNoiseRecord> noises;
    std::vector<SoundboardImpactRecord> impactResponses;

    bool validate(std::string& error) const;
    std::vector<KeyCoverage> keyCoverage() const;
    CoverageAudit auditCoverage(int midiLow, int midiHigh, int minimumVelocityLayers = 2,
                                int velocityLow = 1, int velocityHigh = 127) const;
    std::vector<RepeatTakeSummary> repeatTakeStatistics() const;
    /** Merge atomically in memory. Equal SHA-256 + same mapping is deduplicated; distinct takes remain. */
    bool mergeFrom(const InstrumentDataset& other, DatasetMergeReport& report, std::string& error);
    std::string serialize() const;
    static bool deserialize(const std::string& text, InstrumentDataset& out, std::string& error);
    bool saveFile(const std::string& utf8Path, std::string& error) const;
    static bool loadFile(const std::string& utf8Path, InstrumentDataset& out, std::string& error);
};

} // namespace sfim
