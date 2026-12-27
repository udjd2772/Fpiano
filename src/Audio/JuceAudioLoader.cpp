#include "Audio/JuceAudioLoader.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <algorithm>

namespace sfim {

AudioLoader makeJuceAudioLoader() {
    return [](const std::string& path, AudioData& out, std::string& error) {
        if (isNcwFile(path)) return loadNcw(path, out, error);
        if (isOpusFile(path)) return loadOpus(path, out, error);
        const juce::File file(juce::String::fromUTF8(path.c_str()));
        juce::AudioFormatManager formats; // one per call: decoder threads stay independent
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader == nullptr) {
            if (loadWavOrAiff(path, out, error)) return true;
            if (!file.hasFileExtension("wav;aif;aiff;aifc"))
                error = "unsupported or damaged " + file.getFileExtension().toStdString() + " file: " + path;
            return false;
        }
        if (reader->numChannels < 1 || reader->numChannels > 32 || reader->lengthInSamples <= 0) {
            error = "unsupported audio layout";
            return false;
        }
        // 10 minutes: SFZ libraries may keep many notes in one file and select them with offset/end.
        const int n = static_cast<int>(std::min<juce::int64>(reader->lengthInSamples,
                                                             static_cast<juce::int64>(reader->sampleRate * 600)));
        juce::AudioBuffer<float> buffer(static_cast<int>(reader->numChannels), n);
        if (!reader->read(&buffer, 0, n, 0, true, true)) { error = "decode failed: " + path; return false; }
        out.sampleRate = reader->sampleRate;
        out.channels.clear();
        for (int c = 0; c < buffer.getNumChannels(); ++c)
            out.channels.emplace_back(buffer.getReadPointer(c), buffer.getReadPointer(c) + n);
        return true;
    };
}

} // namespace sfim
