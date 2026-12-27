#pragma once
#include "MeasurementEngine/AudioFile.h"

namespace sfim {
/** WAV, AIFF, FLAC, Ogg Vorbis and MP3 through JUCE, Ogg Opus through libopusfile. */
AudioLoader makeJuceAudioLoader();
}
