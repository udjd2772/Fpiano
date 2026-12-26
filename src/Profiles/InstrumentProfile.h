#pragma once
#include "Core/Json.h"
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sfim {

inline constexpr int kMaxPartials = 64;
inline constexpr int kNoiseBands = 8;
inline constexpr int kProfileFormatVersion = 9;
inline constexpr int kMaxCoupledBridgePorts = 8;
inline constexpr int kMaxCoupledBridgeModes = 24;
/** Centre frequencies of the residual-noise octave bands. */
inline constexpr std::array<double, kNoiseBands> kNoiseBandHz{62.5, 125, 250, 500, 1000, 2000, 4000, 8000};

struct PartialModel {
    float amp = 0;        ///< linear peak amplitude at onset
    float cents = 0;      ///< deviation from the stiff-string law
    float t60Fast = 0.12f; ///< prompt decay, seconds
    float t60Mid = 0.8f;   ///< intermediate decay, seconds
    float t60Slow = 4;     ///< aftersound decay, seconds
    float midMix = 0.0f;  ///< fraction of amp in intermediate decay
    float slowMix = 0.3f; ///< fraction of amp in the aftersound
    float phase = 0;      ///< initial phase, radians; phases are not blended across layers
};

/** One measured (or designed) key at one dynamic level. Numbers only, no audio. */
/** Optional string geometry/material data used for physically constrained calibration.
    Zero means unknown. source: 0 unknown, 1 user-supplied, 2 measured geometry.
    tension and effective modulus are derived from measured f0/inharmonicity. */
struct StringPhysicalModel {
    float speakingLengthM = 0.0f;
    float linearDensityKgPerM = 0.0f;
    float wireDiameterM = 0.0f;
    float youngsModulusPa = 0.0f; ///< supplied material modulus, or effective modulus inferred from B
    float tensionN = 0.0f;       ///< derived from f0, speaking length and linear density
    float inharmonicityResidual = 0.0f; ///< relative prediction error when modulus was supplied
    float confidence = 0.0f;
    int source = 0;
};

struct NoteModel {
    int midi = 60;
    float velocity = 0.7f;  ///< 0..1 dynamic this model represents
    int roundRobin = 0;
    float f0 = 261.63f;     ///< frequency of partial 1
    float inharmonicity = 0.0004f;
    int strings = 3;
    float detuneCents = 0.8f;
    float bridgeCoupling = 0.00065f; ///< dimensionless weak coupling through the shared bridge
    int bridgePort = -1;             ///< -1 = legacy/unconnected; otherwise measured coupledBridge port index
    float attackMs = 2.0f;
    float releaseT60 = 0.25f;
    int partialCount = 0;
    std::array<PartialModel, kMaxPartials> partials{};
    std::array<float, kNoiseBands> noiseAmp{}; ///< RMS of the onset residual per band
    float noiseT60 = 0.08f;
    float confidence = 1.0f;
    float pan = -1.0f;      ///< 0 left .. 1 right; negative = derive from the key
    StringPhysicalModel stringPhysics;
};

struct ModalShapePoint {
    float xM = 0.0f, yM = 0.0f, zM = 0.0f;
    float real = 0.0f, imag = 0.0f; ///< normalized complex modal displacement at the sensor
    float coherence = 0.0f;
    int axis = 2;
};

struct BodyMode {
    float hz = 100, q = 20, gain = 0.1f;
    float pan = -1.0f;       ///< -1 = legacy alternating layout; otherwise 0 left .. 1 right
    float stereoPhase = 0;  ///< right-channel phase relative to left at the modal frequency, radians
    float confidence = 0;   ///< fit/persistence score, not a probability
    int source = 0;          ///< 0 designed/default, 1 estimated from PCM, 2 directly measured
    std::vector<ModalShapePoint> shape; ///< spatially sampled complex mode shape; offline/profile data only
};


/** Effective single-mode bridge parameters derived from a calibrated point-mobility FRF.
    These are modal equivalents, not a full bridge FEM or a claim about the complete bridge. */
struct BridgeMode {
    float hz = 100.0f;
    float q = 20.0f;
    float peakMobilityMPerSN = 0.0f; ///< |velocity / force| at the isolated resonance
    float effectiveMassKg = 0.0f;    ///< m = Q / (omega * mobilityPeak)
    float dampingNsPerM = 0.0f;       ///< c = 1 / mobilityPeak
    float stiffnessNPerM = 0.0f;     ///< k = Q * omega / mobilityPeak
    float relativeWeight = 0.0f;     ///< normalized peak-mobility weight for real-time modal approximation
    float confidence = 0.0f;         ///< coherence/prominence heuristic, not a probability
};

struct BridgeModel {
    int source = 0;                   ///< 0 none/default, 1 estimated, 2 calibrated point-mobility measurement
    float mix = 0.18f;                ///< bounded real-time mobility coloration amount
    float confidence = 0.0f;
    float fitResidualDb = -1.0f;      ///< -1 = not evaluated
    std::vector<BridgeMode> modes;
};

/** A physical excitation/response port on a measured bridge. */
struct CoupledBridgePort {
    std::string id;
    float xM = 0.0f, yM = 0.0f, zM = 0.0f;
    /** Calibrated SI velocity represented by one full-scale synthesized source sample.
        Zero disables playback coupling for this port; this is never guessed by migration. */
    float audioVelocityScaleMPerS = 0.0f;
};

/** Reciprocal modal participation at each bridge port. The mode shape is real,
    normalized to max(abs(participation)) == 1; its global sign is arbitrary. */
struct CoupledBridgeMode {
    float hz = 100.0f;
    float q = 20.0f;
    float peakMobilityMPerSN = 0.0f;
    float effectiveMassKg = 0.0f;
    float dampingNsPerM = 0.0f;
    float stiffnessNPerM = 0.0f;
    float confidence = 0.0f;
    std::array<float, kMaxCoupledBridgePorts> participation{};
};

/** Low-order reciprocal multi-port bridge mobility model fitted from a complete
    calibrated H_vF(i,j) matrix. It is a modal state-space reduction, not FEM. */
struct CoupledBridgeModel {
    int source = 0; ///< 0 absent, 1 estimated from note data, 2 calibrated multi-port FRF
    int portCount = 0;
    float confidence = 0.0f;
    float reciprocityResidual = -1.0f;
    std::string sourceFile;
    std::string sourceSha256;
    uint64_t sourceSizeBytes = 0;
    std::vector<CoupledBridgePort> ports;
    std::vector<CoupledBridgeMode> modes;
};

struct MechanicalModel {
    float keyOffAmp = 0.006f, keyOffHz = 900, keyOffT60 = 0.06f;
    float pedalAmp = 0.010f, pedalHz = 220, pedalT60 = 0.35f;
    float thumpAmp = 0.02f, thumpHz = 110, thumpT60 = 0.07f;
    float damperContactMs = 9.0f; ///< felt contact transition when dampers descend
    float damperReleaseMs = 7.0f; ///< damper lift transition
    float damperPressure = 1.0f;  ///< normalized decay-loss multiplier
    float damperPartialLoss = 0.04f; ///< extra loss per partial index
};

struct SpaceModel { float reverbT60 = 1.8f, reverbDamping = 0.45f, reverbMix = 0.12f, width = 1.0f; };

/** Family-specific excitation parameters. These are numeric controls, never audio samples. */
struct ExciterModel {
    int family = 0;                 ///< GM family 0..15; selects a dedicated excitation treatment.
    float pluckPosition = 0.18f;    ///< normalized string strike position, 0.02..0.48
    float transientAmp = 0.0f;      ///< attack-noise RMS, velocity-scaled
    float transientHz = 2400.0f;    ///< transient resonator centre frequency
    float transientQ = 1.5f;
    float transientT60 = 0.035f;
    float modulationDepth = 0.0f;   ///< subtle bow/ensemble pressure modulation, 0..0.08
    float modulationRate = 5.2f;    ///< Hz
};

struct InstrumentProfile {
    std::string name = "Untitled", category = "Piano", library, engineVersion = "1.0.0";
    int formatVersion = kProfileFormatVersion;
    bool hammered = true;   ///< struck strings: enables hammer model, dampers, pedals
    bool sustaining = false;///< organ/bowed style: no decay while the key is held
    int lowestUndamped = 90;///< keys from here up have no dampers
    MechanicalModel mechanical;
    SpaceModel space;
    ExciterModel exciter;
    std::vector<BodyMode> body;
    BridgeModel bridge;
    CoupledBridgeModel coupledBridge;
    std::vector<NoteModel> notes;
    float qualityScore = 1.0f;

    /** Checks ranges and finiteness. Returns false with a reason. */
    bool validate(std::string& error) const;
    /** Sorts notes by (midi, velocity, roundRobin). Required before build(). */
    void sortNotes();
    /**
        Real-time safe: interpolates the model for a key and velocity into out.
        roundRobinCounter cycles measured repetitions.
    */
    void build(int midi, float velocity, unsigned roundRobinCounter, NoteModel& out) const;

    std::string serialize() const;                 ///< JSON with CRC32 integrity field
    static bool deserialize(const std::string& text, InstrumentProfile& out, std::string& error);
    bool saveFile(const std::string& utf8Path, std::string& error) const;
    static bool loadFile(const std::string& utf8Path, InstrumentProfile& out, std::string& error);
};

/** Built-in instruments designed analytically (not measured from recordings). */
InstrumentProfile makeDefaultPiano();
InstrumentProfile makeElectricPiano();
InstrumentProfile makeDrawbarOrgan();
InstrumentProfile makeNylonGuitar();
/** Procedural GM-inspired patch. Program is zero-based (0..127); not a sample-bank emulation. */
InstrumentProfile makeGmInstrument(int program);
const char* gmProgramName(int program);

uint32_t crc32(const std::string& data);

} // namespace sfim
