#include "GUI/Panels.h"
#include "GUI/Theme.h"

namespace sfim {

ChannelMixerPanel::ChannelMixerPanel(Processor& p) : processor(p) {
    headings[0].setText("CHANNEL / INSTRUMENT", juce::dontSendNotification);
    headings[1].setText("LEVEL", juce::dontSendNotification);
    headings[2].setText("PAN", juce::dontSendNotification);
    headings[3].setText("REVERB SEND", juce::dontSendNotification);
    for (auto& h : headings) {
        h.setFont(theme::font(11.5f, true));
        h.setColour(juce::Label::textColourId, theme::accent);
        h.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(h);
    }
    message.setText("Each channel has an independent patch and mix strip. MIDI Program Change overrides the selected GM patch.",
                    juce::dontSendNotification);
    message.setJustificationType(juce::Justification::centredLeft);
    message.setColour(juce::Label::textColourId, theme::muted);
    addAndMakeVisible(message);

    for (int ch = 0; ch < 16; ++ch) {
        auto& label = channelLabels[size_t(ch)];
        label.setText("CH " + juce::String(ch + 1).paddedLeft('0', 2), juce::dontSendNotification);
        label.setJustificationType(juce::Justification::centredLeft);
        addAndMakeVisible(label);

        auto& patch = instruments[size_t(ch)];
        patch.setTooltip("Choose a procedural GM-inspired patch or a user preset for this MIDI channel.");
        patch.onChange = [this, ch] {
            const int id = instruments[size_t(ch)].getSelectedId();
            if (id >= 1 && id <= 128) {
                processor.setChannelProgram(ch + 1, id - 1);
                message.setText("CH " + juce::String(ch + 1) + " → GM " + juce::String(id - 1).paddedLeft('0', 3)
                                    + " " + juce::String(gmProgramName(id - 1)), juce::dontSendNotification);
            } else if (id >= 1001) {
                juce::String error;
                if (!processor.loadChannelPreset(ch + 1, id - 1001, error))
                    message.setText("CH " + juce::String(ch + 1) + ": " + error, juce::dontSendNotification);
                else
                    message.setText("User preset assigned to MIDI channel " + juce::String(ch + 1), juce::dontSendNotification);
            }
        };
        addAndMakeVisible(patch);

        auto configureSlider = [this](juce::Slider& slider, double lo, double hi, double initial, const juce::String& tip) {
            slider.setSliderStyle(juce::Slider::LinearHorizontal);
            slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 42, 18);
            slider.setRange(lo, hi, 0.01);
            slider.setValue(initial, juce::dontSendNotification);
            slider.setTooltip(tip);
            slider.setNumDecimalPlacesToDisplay(2);
            addAndMakeVisible(slider);
        };
        configureSlider(volume[size_t(ch)], 0.0, 1.5, 1.0, "Channel level (0 = mute, 1 = unity, 1.5 = +3.5 dB)");
        configureSlider(pan[size_t(ch)], 0.0, 1.0, 0.5, "Channel pan (left / centre / right)");
        configureSlider(reverb[size_t(ch)], 0.0, 1.0, 1.0, "Channel reverb send");
        volume[size_t(ch)].onValueChange = [this, ch] { applyMix(ch + 1); };
        pan[size_t(ch)].onValueChange = [this, ch] { applyMix(ch + 1); };
        reverb[size_t(ch)].onValueChange = [this, ch] { applyMix(ch + 1); };

        const auto current = processor.engine.channelMix(ch + 1);
        volume[size_t(ch)].setValue(current.volume, juce::dontSendNotification);
        pan[size_t(ch)].setValue(current.pan, juce::dontSendNotification);
        reverb[size_t(ch)].setValue(current.reverb, juce::dontSendNotification);
    }

    refreshInstruments();
    startTimerHz(10);
}

void ChannelMixerPanel::refreshInstruments() {
    const auto& presets = processor.presets().all();
    for (int ch = 0; ch < 16; ++ch) {
        auto& patch = instruments[size_t(ch)];
        const int previous = patch.getSelectedId();
        patch.clear(juce::dontSendNotification);
        for (int program = 0; program < 128; ++program) {
            const auto name = juce::String::formatted("GM %03d  %s", program, gmProgramName(program));
            patch.addItem(name, program + 1);
        }
        patch.addSeparator();
        patch.addItem("CUSTOM PROFILE", 1000);
        for (size_t i = 0; i < presets.size(); ++i)
            patch.addItem("PRESET  " + juce::String::fromUTF8(presets[i].name.c_str()), 1001 + int(i));

        const int program = processor.engine.programForChannel(ch + 1);
        const int profileSlot = processor.engine.profileForChannel(ch + 1);
        const int wanted = program >= 0 ? program + 1 : (profileSlot == 128 ? 1000 : previous);
        if (wanted > 0 && patch.indexOfItemId(wanted) >= 0)
            patch.setSelectedId(wanted, juce::dontSendNotification);
        else
            patch.setSelectedId(1, juce::dontSendNotification);
    }
    seenPresets = processor.presets().revision();
}

void ChannelMixerPanel::applyMix(int channel) {
    const size_t i = size_t(channel - 1);
    processor.setChannelMix(channel, float(volume[i].getValue()), float(pan[i].getValue()), float(reverb[i].getValue()));
}

void ChannelMixerPanel::timerCallback() {
    if (processor.presets().revision() != seenPresets) refreshInstruments();
    for (int ch = 1; ch <= 16; ++ch) {
        const auto index = size_t(ch - 1);
        const int program = processor.engine.programForChannel(ch);
        const int profileSlot = processor.engine.profileForChannel(ch);
        const int wanted = program >= 0 ? program + 1 : (profileSlot == 128 ? 1000 : 0);
        if (wanted > 0 && instruments[index].getSelectedId() != wanted)
            instruments[index].setSelectedId(wanted, juce::dontSendNotification);

        // Host state restoration may happen after the editor was created.
        // Mirror atomic mixer state without firing the user's value callbacks.
        const auto mix = processor.engine.channelMix(ch);
        volume[index].setValue(mix.volume, juce::dontSendNotification);
        pan[index].setValue(mix.pan, juce::dontSendNotification);
        reverb[index].setValue(mix.reverb, juce::dontSendNotification);
    }
}

void ChannelMixerPanel::paint(juce::Graphics& g) {
    g.fillAll(theme::surface);
    auto area = getLocalBounds().reduced(10);
    area.removeFromTop(34);
    area.removeFromBottom(26);
    const int rowHeight = area.getHeight() / 16;
    for (int row = 0; row < 16; ++row) {
        if ((row & 1) == 0)
            g.setColour(theme::raised.withAlpha(0.55f));
        else
            g.setColour(juce::Colour(0x08000000));
        g.fillRect(area.getX(), area.getY() + row * rowHeight, area.getWidth(), rowHeight);
    }
}

void ChannelMixerPanel::resized() {
    auto area = getLocalBounds().reduced(12);
    auto header = area.removeFromTop(28);
    const int available = header.getWidth();
    const int channelWidth = 48;
    const int instrumentWidth = int(available * 0.34);
    const int volumeWidth = int(available * 0.20);
    const int panWidth = int(available * 0.17);
    const int reverbWidth = available - channelWidth - instrumentWidth - volumeWidth - panWidth;

    auto heading = header;
    heading.removeFromLeft(channelWidth);
    headings[0].setBounds(heading.removeFromLeft(instrumentWidth));
    headings[1].setBounds(heading.removeFromLeft(volumeWidth));
    headings[2].setBounds(heading.removeFromLeft(panWidth));
    headings[3].setBounds(heading.removeFromLeft(reverbWidth));

    const int messageHeight = 24;
    auto messageArea = area.removeFromBottom(messageHeight);
    message.setBounds(messageArea);
    const int rowHeight = std::max(24, area.getHeight() / 16);
    for (int ch = 0; ch < 16; ++ch) {
        auto row = area.removeFromTop(rowHeight);
        channelLabels[size_t(ch)].setBounds(row.removeFromLeft(channelWidth));
        instruments[size_t(ch)].setBounds(row.removeFromLeft(instrumentWidth).reduced(0, 2));
        volume[size_t(ch)].setBounds(row.removeFromLeft(volumeWidth).reduced(2, 1));
        pan[size_t(ch)].setBounds(row.removeFromLeft(panWidth).reduced(2, 1));
        reverb[size_t(ch)].setBounds(row.removeFromLeft(reverbWidth).reduced(2, 1));
    }
}

} // namespace sfim
