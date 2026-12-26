#pragma once
#include "MeasurementEngine/AudioFile.h"
#include "MeasurementEngine/Mapping.h"
#include "Profiles/InstrumentProfile.h"
#include <functional>
#include <cstdint>

namespace sfim {

/** Mean partial level error between a recording and its resynthesis; -1 = not measured. */
struct ResynthesisScore {
    float onsetDb = -1, lateDb = -1; ///< legacy partial-level metrics
    float envelopeDb = -1;           ///< multi-window RMS envelope error
    float spectralDb = -1;            ///< multi-window partial/spectral level error
    float stereoDb = -1;              ///< channel energy balance error; unavailable for mono
    float compositeDb = -1;            ///< weighted objective, not a perceptual score
    float alignmentMs = 0.0f;          ///< take offset applied before comparison
    int comparedWindows = 0;
};

struct AnalysisSettings {
    /** Optional comparison with the original (see Validation/Resynthesis.h). */
    std::function<ResynthesisScore(const AudioData&, const NoteModel&)> verifier;
    int binsPerOctave = 36;      ///< VQT resolution (36 or 48)
    double maxSeconds = 12.0;    ///< analysed length per sample
    int maxPartials = kMaxPartials;
    int threads = 0;             ///< 0 = automatic
    bool stringedKeyboard = true;///< assume piano string layout for unison count
    bool automaticCalibration = true; ///< bounded multi-window refinement against each source recording
    int calibrationPasses = 2;          ///< coordinate-descent passes, 1..4
    float calibrationMaxCorrectionDb = 4.0f;
    /** Optional physical geometry provider. Return true only when geometry is known.
        source must be 1 (user-supplied) or 2 (measured geometry). */
    std::function<bool(int midi, StringPhysicalModel&)> stringPhysicsProvider;
};

struct NoteReport {
    std::string file;
    int midi = -1;
    int selectedChannel = 0;     ///< strongest source channel used for spectral analysis (zero-based)
    float stereoCorrelation = 0; ///< L/R correlation over the analysed onset window
    float phaseRefinementHz = 0; ///< magnitude of the phase-based correction applied to f0
    float f0 = 0, inharmonicity = 0;
    float tuningCents = 0;     ///< measured f0 vs equal temperament
    float decayFit = 0;        ///< mean R^2 of the decay models
    float inharmonicityFit = 0;
    float unisonDetuneConfidence = 0; ///< confidence from beating-envelope improvement
    float bridgeCouplingPrior = 0;    ///< assumed prior; not directly identifiable from one mono take
    float estimatedStringTensionN = 0; ///< requires supplied/measured length and linear density
    float estimatedYoungsModulusGPa = 0; ///< effective uniform-wire estimate, not a material assay
    float physicalSpecConfidence = 0;
    float physicalSpecResidual = 0;
    float noiseSnrDb = 0;      ///< peak level over the measured noise floor
    float confidence = 0;
    ResynthesisScore resynthesis;
    float calibrationBeforeErrorDb = -1.0f;
    float calibrationAfterErrorDb = -1.0f;
    float calibrationImprovementDb = 0.0f;
    int calibratedPartials = 0;
    bool calibrationAccepted = false;
    float brightnessStart = 0, brightnessEnd = 0; ///< VQT spectral centroid, Hz
    std::vector<std::string> warnings;
};

struct SampleAnalysis {
    NoteModel model;
    NoteReport report;
    std::vector<float> residualGrid; ///< normalized residual magnitude for soundboard-mode fitting
    std::vector<float> residualLeftGrid; ///< left-channel modal residual magnitude (stereo only)
    std::vector<float> residualRightGrid; ///< right-channel modal residual magnitude (stereo only)
    std::vector<float> residualStereoPhaseGrid; ///< right-vs-left phase at each log-frequency bin, radians
    // Capture provenance copied by MeasurementJob after decoding.
    std::string sourceFile, sourceSha256, microphone;
    uint64_t sourceSizeBytes = 0;
    int velocityLow = 1, velocityHigh = 127;
    int sampleRate = 0, sourceChannels = 0;
    uint64_t sourceFrames = 0;
};

inline constexpr int kBodyGridSize = 384; ///< 50 Hz upward, 48 points per octave, approximately 12.8 kHz

/** Measures one note. Returns false (with error) if nothing reliable can be extracted. */
bool analyzeNote(const AudioData&, const SampleRef&, const AnalysisSettings&, SampleAnalysis&, std::string& error);

/** Level, centre frequency and decay of a noise-like (release or pedal) sample. */
struct NoiseMeasurement { float amp = 0, hz = 500, t60 = 0.1f; };
bool analyzeNoise(const AudioData&, NoiseMeasurement&, std::string& error);

} // namespace sfim
