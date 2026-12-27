#include "GUI/Editor.h"

namespace sfim {

Editor::Editor(Processor& p) : AudioProcessorEditor(p), play(p), mixer(p), presets(p), studio(p) {
    setLookAndFeel(&look);
    const auto bg = theme::background;
    tabs.setTabBarDepth(38);
    tabs.setOutline(0);
    tabs.addTab("Play", bg, &play, false);
    tabs.addTab("16-Part Mixer", bg, &mixer, false);
    tabs.addTab("Presets", bg, &presets, false);
    tabs.addTab("Measurement Studio", bg, &studio, false);
    addAndMakeVisible(tabs);
    sendLookAndFeelChange(); // the panels were built before the look was set
    setResizable(true, true);
    // The height is fixed; only the width can be changed.
    setResizeLimits(kMinWidth, kHeight, kMaxWidth, kHeight);
    setSize(kDefaultWidth, kHeight);
}

Editor::~Editor() {
    tabs.clearTabs();
    setLookAndFeel(nullptr);
}

void Editor::addTab(const juce::String& name, juce::Component& content) {
    tabs.addTab(name, findColour(juce::ResizableWindow::backgroundColourId), &content, false);
}

void Editor::resized() { tabs.setBounds(getLocalBounds()); }
void Editor::paint(juce::Graphics& g) { g.fillAll(findColour(juce::ResizableWindow::backgroundColourId)); }

} // namespace sfim
