#include "VST3/PluginProcessor.h"
#include "GUI/Editor.h"

namespace sfim {

AudioLoader makeJuceAudioLoader() {
    return [](const std::string& path, AudioData& out, std::string& error) {
        const juce::File file(juce::String::fromUTF8(path.c_str()));
        juce::AudioFormatManager formats; // one per call: decoder threads stay independent
        formats.registerBasicFormats();
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
        if (reader == nullptr) return loadWavOrAiff(path, out, error);
        if (reader->numChannels < 1 || reader->numChannels > 32 || reader->lengthInSamples <= 0) {
            error = "unsupported audio layout";
            return false;
        }
        const int n = static_cast<int>(std::min<juce::int64>(reader->lengthInSamples, static_cast<juce::int64>(reader->sampleRate * 60)));
        juce::AudioBuffer<float> buffer(static_cast<int>(reader->numChannels), n);
        if (!reader->read(&buffer, 0, n, 0, true, true)) { error = "decode failed"; return false; }
        out.sampleRate = reader->sampleRate;
        out.channels.clear();
        for (int c = 0; c < buffer.getNumChannels(); ++c)
            out.channels.emplace_back(buffer.getReadPointer(c), buffer.getReadPointer(c) + n);
        return true;
    };
}

juce::AudioProcessorValueTreeState::ParameterLayout Processor::layout() {
    juce::AudioProcessorValueTreeState::ParameterLayout l;
    for (const auto& p : kParamInfo)
        l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{p.id, 1}, p.name,
                                                          juce::NormalisableRange<float>(p.min, p.max, 0.001f), p.def));
    l.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{"Polyphony", 1}, "Polyphony",
                                                       juce::StringArray{"64", "128", "256", "384"}, 1));
    l.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{"MidiChannel", 1}, "MIDI Channel (0 = all)", 0, 16, 0));
    return l;
}

Processor::Processor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "SFIM", layout()) {
    for (int i = 0; i < kNumParams; ++i) raw[size_t(i)] = state.getRawParameterValue(kParamInfo[size_t(i)].id);
    rawPolyphony = state.getRawParameterValue("Polyphony");
    rawChannel = state.getRawParameterValue("MidiChannel");
    const auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                         .getChildFile("SFIM").getChildFile("Instruments");
    library.setDirectory(dir.getFullPathName().toStdString());
    events.reserve(16384);
    loadProfile(makeDefaultPiano());
    startTimer(500);
}

Processor::~Processor() {
    stopTimer();
    job.cancel();
    job.wait();
    engine.release();
}

void Processor::prepareToPlay(double sampleRate, int maximumBlock) {
    Engine::Options o;
    o.sampleRate = sampleRate;
    const int cores = static_cast<int>(std::thread::hardware_concurrency());
    o.workerThreads = isNonRealtime() ? 0 : std::clamp(cores / 2 - 1, 0, 3);
    {
        const std::lock_guard lock(profileMutex);
        engine.prepare(o);
    }
    left.assign(static_cast<size_t>(std::max(maximumBlock, 64)), 0.0);
    right = left;
    load.reset(sampleRate, maximumBlock);
    keyboard.reset();
}

void Processor::releaseResources() { engine.release(); }

bool Processor::isBusesLayoutSupported(const BusesLayout& l) const {
    const auto out = l.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

template <typename Sample>
void Processor::render(juce::AudioBuffer<Sample>& buffer, juce::MidiBuffer& midi) {
    const juce::AudioProcessLoadMeasurer::ScopedTimer timer(load, buffer.getNumSamples());
    const int total = buffer.getNumSamples(), capacity = static_cast<int>(left.size());
    buffer.clear();
    if (capacity == 0 || total == 0) return;
    keyboard.processNextMidiBuffer(midi, 0, total, true); // merges the on-screen keyboard

    for (int i = 0; i < kNumParams; ++i) engine.parameters().set(Param(i), raw[size_t(i)]->load());
    static constexpr int poly[] = {64, 128, 256, 384};
    engine.setPolyphony(poly[juce::jlimit(0, 3, int(rawPolyphony->load()))]);
    engine.setMidiChannel(int(rawChannel->load()));

    auto it = midi.begin();
    for (int start = 0; start < total; start += capacity) {
        const int n = std::min(capacity, total - start);
        events.clear();
        for (; it != midi.end(); ++it) {
            const auto m = *it;
            if (m.samplePosition >= start + n) break;
            if (m.numBytes < 2 || m.numBytes > 3) continue;
            if (events.size() >= events.capacity()) {
                droppedMidi.fetch_add(1, std::memory_order_relaxed);
                continue;
            }
            const MidiEvent e{std::max(0, m.samplePosition - start), m.data[0], m.data[1], m.numBytes > 2 ? m.data[2] : uint8_t(0)};
            events.push_back(e);
            midiCount.fetch_add(1, std::memory_order_relaxed);
            lastMidi.store(uint32_t(e.status) | uint32_t(e.data1) << 8 | uint32_t(e.data2) << 16, std::memory_order_relaxed);
        }
        engine.process(left.data(), right.data(), n, events.data(), int(events.size()));
        if (buffer.getNumChannels() == 1) {
            auto* out = buffer.getWritePointer(0, start);
            for (int i = 0; i < n; ++i) out[i] = static_cast<Sample>(0.5 * (left[size_t(i)] + right[size_t(i)]));
        } else {
            auto* l = buffer.getWritePointer(0, start);
            auto* r = buffer.getWritePointer(1, start);
            for (int i = 0; i < n; ++i) { l[i] = static_cast<Sample>(left[size_t(i)]); r[i] = static_cast<Sample>(right[size_t(i)]); }
        }
    }
    midi.clear();
}

void Processor::processBlock(juce::AudioBuffer<float>& b, juce::MidiBuffer& m) { render(b, m); }
void Processor::processBlock(juce::AudioBuffer<double>& b, juce::MidiBuffer& m) { render(b, m); }

void Processor::loadProfile(const InstrumentProfile& p) {
    std::string error;
    if (!p.validate(error)) return;
    const std::lock_guard lock(profileMutex);
    profile = p;
    for (auto& saved : channelProfileState) saved.clear();
    ++revision;
    engine.setProfile(std::make_unique<InstrumentProfile>(p));
}

bool Processor::loadPreset(int index, juce::String& error) {
    InstrumentProfile p;
    std::string e;
    if (!library.load(index, p, e)) { error = juce::String::fromUTF8(e.c_str()); return false; }
    loadProfile(p);
    return true;
}

bool Processor::loadChannelPreset(int channel, int index, juce::String& error) {
    if (channel < 1 || channel > 16) { error = "MIDI channel must be 1..16"; return false; }
    InstrumentProfile p;
    std::string e;
    if (!library.load(index, p, e)) { error = juce::String::fromUTF8(e.c_str()); return false; }
    auto copy = std::make_unique<InstrumentProfile>(p);
    {
        // Serialize the control-side request and cached state as one operation so
        // getStateInformation cannot snapshot the profile between the two writes.
        const std::lock_guard lock(profileMutex);
        if (!engine.setChannelProfile(channel, std::move(copy))) {
            error = "profile validation failed";
            return false;
        }
        channelProfileState[size_t(channel - 1)] = p.serialize();
    }
    error.clear();
    return true;
}

void Processor::setChannelProgram(int channel, int program) {
    if (channel < 1 || channel > 16) return;
    const std::lock_guard lock(profileMutex);
    engine.setProgramForChannel(channel, program);
    channelProfileState[size_t(channel - 1)].clear();
}

// The state embeds the numeric profile so a DAW project recalls it anywhere.
void Processor::getStateInformation(juce::MemoryBlock& data) {
    auto tree = state.copyState();
    {
        const std::lock_guard lock(profileMutex);
        tree.setProperty("profile", juce::String::fromUTF8(profile.serialize().c_str()), nullptr);
        for (int ch = 1; ch <= 16; ++ch) {
            const auto index = size_t(ch - 1);
            const int program = engine.programForChannel(ch);
            if (program >= 0) {
                tree.setProperty("channelProgram" + juce::String(ch), program, nullptr);
                tree.removeProperty("channelProfile" + juce::String(ch), nullptr);
            } else if (!channelProfileState[index].empty()) {
                tree.setProperty("channelProfile" + juce::String(ch),
                                 juce::String::fromUTF8(channelProfileState[index].c_str()), nullptr);
                tree.removeProperty("channelProgram" + juce::String(ch), nullptr);
            } else {
                tree.removeProperty("channelProgram" + juce::String(ch), nullptr);
                tree.removeProperty("channelProfile" + juce::String(ch), nullptr);
            }
            const auto mix = engine.channelMix(ch);
            tree.setProperty("channelMix" + juce::String(ch),
                             juce::String(mix.volume, 6) + "," + juce::String(mix.pan, 6) + "," + juce::String(mix.reverb, 6), nullptr);
        }
    }
    if (const auto xml = tree.createXml()) copyXmlToBinary(*xml, data);
}

void Processor::setStateInformation(const void* data, int size) {
    const auto xml = getXmlFromBinary(data, size);
    if (xml == nullptr || !xml->hasTagName(state.state.getType())) return;
    auto tree = juce::ValueTree::fromXml(*xml);
    const auto text = tree.getProperty("profile").toString().toStdString();
    std::array<std::string, 16> channelProfiles{};
    std::array<int, 16> channelPrograms{};
    std::array<Engine::ChannelMix, 16> channelMixes{};
    channelPrograms.fill(-1);
    for (int ch = 1; ch <= 16; ++ch) {
        const auto profileKey = "channelProfile" + juce::String(ch);
        const auto programKey = "channelProgram" + juce::String(ch);
        const auto mixKey = "channelMix" + juce::String(ch);
        channelProfiles[size_t(ch - 1)] = tree.getProperty(profileKey).toString().toStdString();
        channelPrograms[size_t(ch - 1)] = int(tree.getProperty(programKey, -1));
        const auto tokens = juce::StringArray::fromTokens(tree.getProperty(mixKey).toString(), ",", "");
        if (tokens.size() == 3) {
            channelMixes[size_t(ch - 1)].volume = tokens[0].getFloatValue();
            channelMixes[size_t(ch - 1)].pan = tokens[1].getFloatValue();
            channelMixes[size_t(ch - 1)].reverb = tokens[2].getFloatValue();
        }
        tree.removeProperty(profileKey, nullptr);
        tree.removeProperty(programKey, nullptr);
        tree.removeProperty(mixKey, nullptr);
    }
    tree.removeProperty("profile", nullptr);
    state.replaceState(tree);

    InstrumentProfile p;
    std::string error;
    if (!text.empty() && InstrumentProfile::deserialize(text, p, error)) loadProfile(p);
    {
        const std::lock_guard lock(profileMutex);
        channelProfileState = channelProfiles;
    }
    for (int ch = 1; ch <= 16; ++ch) {
        const size_t index = size_t(ch - 1);
        if (channelPrograms[index] >= 0) {
            const std::lock_guard lock(profileMutex);
            engine.setProgramForChannel(ch, channelPrograms[index]);
            channelProfileState[index].clear();
        } else if (!channelProfiles[index].empty()) {
            InstrumentProfile custom;
            if (InstrumentProfile::deserialize(channelProfiles[index], custom, error)) {
                auto owned = std::make_unique<InstrumentProfile>(std::move(custom));
                const std::lock_guard lock(profileMutex);
                if (!engine.setChannelProfile(ch, std::move(owned)))
                    channelProfileState[index].clear();
            } else {
                const std::lock_guard lock(profileMutex);
                channelProfileState[index].clear();
            }
        }
        engine.setChannelMix(ch, channelMixes[index].volume, channelMixes[index].pan, channelMixes[index].reverb);
    }
}

juce::AudioProcessorEditor* Processor::createEditor() { return new Editor(*this); }

} // namespace sfim
