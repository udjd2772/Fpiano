#pragma once
#include "GUI/Panels.h"
#include "GUI/Theme.h"

namespace sfim {

class Editor : public juce::AudioProcessorEditor {
public:
    static constexpr int kHeight = 600, kMinWidth = 960, kDefaultWidth = 1100, kMaxWidth = 2400;
    explicit Editor(Processor&);
    ~Editor() override;
    void resized() override;
    void paint(juce::Graphics&) override;
    /** Standalone adds its audio/MIDI settings here. */
    void addTab(const juce::String& name, juce::Component& content);

private:
    SfimLook look;
    PlayPanel play;
    ChannelMixerPanel mixer;
    PresetPanel presets;
    MeasurementPanel studio;
    juce::TabbedComponent tabs{juce::TabbedButtonBar::TabsAtTop};
    juce::TooltipWindow tooltips{this, 500};
};

} // namespace sfim
