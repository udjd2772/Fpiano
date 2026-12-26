#pragma once
#include "MeasurementEngine/Analyzer.h"

namespace sfim {

/** Conservative offline refinement against the source recording.
    It adjusts per-partial triple-decay envelopes and onset level only; it does
    not invent geometry, material constants, body modes, or microphone data. */
struct CalibrationSettings {
    int passes = 2;                    ///< coordinate-descent passes, clamped to 1..4
    float maxCorrectionDb = 4.0f;      ///< maximum partial-level correction in either direction
    float minimumConfidence = 0.25f;   ///< below this, leave the measured model untouched
    bool refineDecay = true;
    bool refineLevel = true;
};

struct CalibrationReport {
    int examinedPartials = 0;
    int calibratedPartials = 0;
    int skippedLowConfidence = 0;
    float beforeErrorDb = -1.0f;       ///< weighted mean absolute envelope error, dB
    float afterErrorDb = -1.0f;
    float improvementDb = 0.0f;
    bool accepted = false;
    std::string note;
};

/**
    Fit partial envelopes measured at multiple time windows to the SFIM triple-
    decay model. The input SampleAnalysis is never modified. The output only
    changes when the aggregate error improves by the configured margin.
*/
bool calibrateNoteModel(const AudioData& source, const SampleAnalysis& measured,
                        const CalibrationSettings& settings, NoteModel& output,
                        CalibrationReport& report, std::string& error);

} // namespace sfim
