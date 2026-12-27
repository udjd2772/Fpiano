#pragma once
#include "VST3/PluginProcessor.h"
#include "MeasurementEngine/InstrumentDataset.h"
#include "MeasurementEngine/SoundboardImpact.h"
#include <memory>
#include <optional>

namespace sfim {

class LevelMeter : public juce::Component {
public:
    void push(float peak);
    void paint(juce::Graphics&) override;
private:
    float level = 0;
};

/** Performance screen: instrument, parameters, keyboard and live status. */
class PlayPanel : public juce::Component, private juce::Timer {
public:
    explicit PlayPanel(Processor&);
    void resized() override;
    void paint(juce::Graphics&) override;
private:
    void timerCallback() override;
    void refreshInstruments();

    Processor& processor;
    juce::Rectangle<int> headerArea, controlArea;
    juce::ComboBox instrument, polyphony, channel;
    juce::Label instrumentLabel, polyphonyLabel, channelLabel, status;
    std::array<juce::Slider, kNumParams> knobs;
    std::array<juce::Label, kNumParams> names;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> attachments;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> polyAttachment;
    LevelMeter meterL, meterR;
    juce::TextButton panic{"Panic"};
    juce::MidiKeyboardComponent keys;
    int seenRevision = -1, midiHold = 0;
    int seenPresets = 0;
    uint32_t seenMidi = 0;
};

/** Sixteen-part channel mixer: GM program/user preset, level, pan and reverb send. */
class ChannelMixerPanel : public juce::Component, private juce::Timer {
public:
    explicit ChannelMixerPanel(Processor&);
    void resized() override;
    void paint(juce::Graphics&) override;
private:
    void timerCallback() override;
    void refreshInstruments();
    void applyMix(int channel);

    Processor& processor;
    std::array<juce::Label, 16> channelLabels;
    std::array<juce::ComboBox, 16> instruments;
    std::array<juce::Slider, 16> volume, pan, reverb;
    std::array<juce::Label, 4> headings;
    juce::Label message;
    int seenPresets = -1;
};

class PresetPanel : public juce::Component, private juce::ListBoxModel, private juce::Timer {
public:
    explicit PresetPanel(Processor&);
    void resized() override;
    void visibilityChanged() override { if (isVisible()) refresh(); }
private:
    int getNumRows() override { return int(rows.size()); }
    void paintListBoxItem(int row, juce::Graphics&, int w, int h, bool selected) override;
    void listBoxItemDoubleClicked(int, const juce::MouseEvent&) override { loadSelected(); }
    void timerCallback() override;
    void refresh();
    void loadSelected();
    int selected() const;
    void report(bool ok, const std::string& error);

    Processor& processor;
    juce::TextEditor search, newName;
    juce::ComboBox category;
    juce::ToggleButton favorites{"Favorites only"};
    juce::ListBox list;
    juce::TextButton load{"Load"}, favorite{"Favorite"}, duplicate{"Duplicate"}, rename{"Rename"},
        remove{"Delete"}, import{"Import..."}, exportButton{"Export..."};
    juce::Label message;
    std::vector<int> rows;
    int seenCount = 0;
    std::unique_ptr<juce::FileChooser> chooser;
};

/** Measurement Studio: a numbered workflow on the left, progress and results on the right. */
class MeasurementPanel : public juce::Component, private juce::TableListBoxModel, private juce::Timer {
public:
    explicit MeasurementPanel(Processor&);
    void resized() override;
    void paint(juce::Graphics&) override;
    enum Page { Files = 0, Activity, Log, Report, Advanced, kPages };
    void showPage(Page);
private:
    int getNumRows() override { return int(samples.size()); }
    void paintRowBackground(juce::Graphics&, int row, int w, int h, bool selected) override;
    void paintCell(juce::Graphics&, int row, int column, int w, int h, bool selected) override;
    juce::String getCellTooltip(int row, int column) override;
    void selectedRowsChanged(int lastRow) override;
    void timerCallback() override;
    void chooseFolder();
    void chooseSfz();
    void adoptLibrary(const juce::String& source, const juce::String& name, bool ok,
                      const std::vector<std::string>& warnings, const std::string& error);
    void applyMapping();
    void startMeasurement();
    void say(const juce::String&);
    void ensureLogFile();
    void updateProgress(const MeasurementStatus&);
    void updateSummary();
    void fitFileColumn();

    Processor& processor;
    std::vector<SampleRef>& samples;
    juce::TextButton choose{"Open folder..."}, chooseSfzButton{"Open instrument..."}, apply{"Apply to selected"},
        saveMap{"Save mapping..."}, loadMap{"Load mapping..."}, start{"Start measurement"}, pause{"Pause"},
        cancel{"Cancel"}, retry{"Retry failed"}, registerPreset{"Register preset"}, saveDataset{"Save dataset..."},
        mergeDataset{"Load / merge dataset..."}, loadGeometry{"Load geometry CSV..."},
        loadImpactFrf{"Load impact FRF CSV..."}, fitBridgeMobility{"Fit bridge mobility..."},
        loadMultiPortFrf{"Load multi-port FRF..."}, fitCoupledBridge{"Fit coupled bridge..."},
        copyLog{"Copy whole log"}, openLogFolder{"Open log folder"};
    std::array<juce::TextButton, kPages> pageButtons;
    Page page = Files;
    juce::Label sourceSummary, nameLabel, resolutionLabel, secondsLabel, threadsLabel, headline, percent, detail,
        current;
    std::array<juce::Label, 6> advancedHelp;
    juce::TextEditor profileName, midiField, loField, hiField, rrField, activity, log, report, logPath;
    juce::ToggleButton releaseToggle{"Release sample"}, stringed{"Piano string layout"},
        verify{"Compare with original"}, autoCalibrate{"Auto calibrate"};
    juce::ComboBox resolution, seconds, threads;
    juce::TableListBox table;
    juce::Rectangle<int> sidebar, progressCard, pageCard;
    std::array<int, 4> sectionTops{};
    double progress = 0;
    juce::ProgressBar bar{progress};
    bool wasRunning = false;
    size_t shownLogLines = 0;
    std::unique_ptr<juce::FileChooser> chooser;
    std::shared_ptr<const StringGeometryDatabase> geometryDatabase;
    std::shared_ptr<InstrumentDataset> importedDataset;
    std::optional<BridgeModel> fittedBridgeModel; ///< applied to the next preset registration
    std::optional<MultiPortMobilityRecord> multiPortMobilityRecord;
    std::optional<CoupledBridgeModel> fittedCoupledBridgeModel;
};

} // namespace sfim
