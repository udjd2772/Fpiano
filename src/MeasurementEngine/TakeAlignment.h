#pragma once
#include "MeasurementEngine/AudioFile.h"
#include <cstdint>
#include <vector>

namespace sfim {

struct TakeAlignment {
    bool valid = false;
    int64_t lagFrames = 0; ///< positive means the take begins later than the reference
    size_t referenceStartFrame = 0;
    size_t takeStartFrame = 0;
    size_t overlapFrames = 0;
    double envelopeCorrelation = 0.0;
    double confidence = 0.0;
};

/**
    Align two repeated note recordings using channel-energy envelopes, not raw
    waveform correlation. This is robust to microphone polarity and small phase
    changes. Different sample rates must be resampled by the caller first.
*/
TakeAlignment alignRepeatedTakes(const AudioData& reference, const AudioData& take,
                                 double maxLagMilliseconds = 150.0,
                                 double minimumCorrelation = 0.25);

} // namespace sfim
