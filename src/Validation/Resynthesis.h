#pragma once
#include "MeasurementEngine/Analyzer.h"

namespace sfim {

/**
    Renders one measured note with the synthesis engine (dry) and compares the
    partial levels with the ORIGINAL recording at the same frequencies, in two
    time windows. This is the only place where the two engines meet besides the
    profile. It is an objective level metric, not a listening test.
*/
ResynthesisScore scoreResynthesis(const AudioData& original, const NoteModel& model);

} // namespace sfim
