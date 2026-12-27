#include "MeasurementEngine/Kontakt.h"
#include "GUI/Panels.h"
#include "GUI/Theme.h"
#include <set>
#include "Validation/Resynthesis.h"
#include "MeasurementEngine/SoundboardImpact.h"

namespace sfim {

static juce::String fromUtf8(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }

MeasurementPanel::MeasurementPanel(Processor& p) : processor(p), samples(p.librarySamples), table("samples", this) {
    auto& header = table.getHeader();
    const int fixed = juce::TableHeaderComponent::notResizableOrSortable;
    header.addColumn("Status", 8, 74, 60, 120, fixed);
    header.addColumn("Key", 1, 46, 40, 80, fixed);
    header.addColumn("Velocity", 2, 72, 60, 100, fixed);
    header.addColumn("RR", 4, 34, 30, 60, fixed);
    header.addColumn("Type", 5, 62, 50, 90, fixed);
    header.addColumn("Mic", 6, 54, 40, 120, fixed);
    header.addColumn("File (hover for full path)", 7, 420, 200, 8000, juce::TableHeaderComponent::resizable
                                                                      | juce::TableHeaderComponent::visible);
    table.setHeaderHeight(24);
    table.setRowHeight(22);
    table.setMultipleSelectionEnabled(true);

    profileName.setText("Measured Instrument");
    const auto caption = [](juce::Label& l, const juce::String& t) {
        l.setText(t, juce::dontSendNotification);
        l.setFont(theme::font(11.0f));
        l.setColour(juce::Label::textColourId, theme::muted);
        l.setBorderSize({0, 0, 0, 0});
    };
    caption(nameLabel, "Instrument name");
    caption(resolutionLabel, "Bins / octave");
    caption(secondsLabel, "Seconds");
    caption(threadsLabel, "Threads");
    caption(sourceSummary, "No samples loaded. WAV, AIFF, NCW, FLAC, OGG, Opus, MP3, SFZ and unencrypted NKI.");
    sourceSummary.setJustificationType(juce::Justification::topLeft);
    sourceSummary.setMinimumHorizontalScale(1.0f);
    logPath.setReadOnly(true);
    logPath.setCaretVisible(false);
    logPath.setMultiLine(true, true); // the whole path stays visible and can be selected
    logPath.setFont(theme::font(11.0f));
    midiField.setTextToShowWhenEmpty("Key", theme::muted);
    loField.setTextToShowWhenEmpty("Vel lo", theme::muted);
    hiField.setTextToShowWhenEmpty("Vel hi", theme::muted);
    rrField.setTextToShowWhenEmpty("RR", theme::muted);
    resolution.addItemList({"36", "48", "96"}, 1);
    resolution.setSelectedId(1);
    seconds.addItemList({"4", "8", "12", "30"}, 1);
    seconds.setSelectedId(3);
    threads.addItem("Auto", 1);
    for (int i = 1; i <= 16; ++i) threads.addItem(juce::String(i), i + 1);
    threads.setSelectedId(1);
    stringed.setToggleState(true, juce::dontSendNotification);
    verify.setToggleState(true, juce::dontSendNotification);
    autoCalibrate.setToggleState(true, juce::dontSendNotification);

    headline.setFont(theme::font(18.0f, true));
    percent.setFont(theme::font(18.0f, true));
    percent.setColour(juce::Label::textColourId, theme::accent);
    percent.setJustificationType(juce::Justification::centredRight);
    detail.setFont(theme::font(13.0f));
    current.setFont(theme::font(12.0f));
    current.setColour(juce::Label::textColourId, theme::muted);
    for (auto* l : {&headline, &percent, &detail, &current}) l->setBorderSize({0, 0, 0, 0});

    for (auto* e : {&log, &report, &activity}) {
        e->setReadOnly(true);
        e->setCaretVisible(false);
        e->setFont(theme::mono(12.5f));
        e->setScrollbarsShown(true);
    }
    log.setMultiLine(true, true);       // long lines wrap, so nothing is cut off
    activity.setMultiLine(true, true);
    report.setMultiLine(true, false);   // a table: scroll sideways instead of wrapping
    log.setTextToShowWhenEmpty("Every step of a measurement is listed here and written to the log file.", theme::muted);
    report.setTextToShowWhenEmpty("The quality report appears when a measurement finishes.", theme::muted);

    const char* pageNames[kPages] = {"Files", "Activity", "Log", "Report", "Bridge and dataset"};
    for (int i = 0; i < kPages; ++i) {
        pageButtons[size_t(i)].setButtonText(pageNames[i]);
        pageButtons[size_t(i)].onClick = [this, i] { showPage(Page(i)); };
    }
    const char* help[] = {"Per-key string length and density. Used by the next measurement.",
                          "Calibrated multi-sensor impact hammer FRFs for direct soundboard modes.",
                          "Needs impact FRFs with a co-located velocity/force sensor, and a measured profile.",
                          "Calibrated multi-port bridge velocity/force matrix.",
                          "Needs the multi-port matrix above and a measured profile.",
                          "Merge an earlier .sfimdb measurement archive with this one."};
    for (size_t i = 0; i < advancedHelp.size(); ++i) caption(advancedHelp[i], help[i]);
    start.getProperties().set("primary", true);
    copyLog.onClick = [this] {
        juce::String all;
        for (const auto& line : processor.measurement().logLines(0)) all << fromUtf8(line) << "\n";
        juce::SystemClipboard::copyTextToClipboard(all);
    };
    openLogFolder.onClick = [this] {
        ensureLogFile();
        const auto path = processor.measurement().logFilePath();
        if (!path.empty()) juce::File(fromUtf8(path)).revealToUser();
    };
    chooseSfzButton.onClick = [this] { chooseSfz(); };

    choose.onClick = [this] { chooseFolder(); };
    apply.onClick = [this] { applyMapping(); };
    start.onClick = [this] { startMeasurement(); };
    pause.onClick = [this] {
        auto& job = processor.measurement();
        job.pause(!job.isPaused());
    };
    cancel.onClick = [this] { processor.measurement().cancel(); };
    retry.onClick = [this] { ensureLogFile(); processor.measurement().retryFailed(); showPage(Activity); };
    registerPreset.onClick = [this] {
        InstrumentProfile profile;
        std::string error;
        if (!processor.measurement().result(profile)) { say("No measured profile yet\n"); return; }
        if (fittedBridgeModel) profile.bridge = *fittedBridgeModel;
        if (fittedCoupledBridgeModel) profile.coupledBridge = *fittedCoupledBridgeModel;
        if (!processor.presets().add(profile, error)) { say(fromUtf8(error) + "\n"); return; }
        processor.loadProfile(profile);
        say("Registered and loaded: " + fromUtf8(profile.name) + "\n");
    };
    saveDataset.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Save merged measurement dataset", juce::File(), "*.sfimdb");
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                             | juce::FileBrowserComponent::warnAboutOverwriting,
                             [this](const juce::FileChooser& fc) {
                                 if (fc.getResult() == juce::File()) return;
                                 std::string error;
                                 InstrumentDataset output = importedDataset ? *importedDataset : processor.measurement().dataset();
                                 if (importedDataset) {
                                     const auto current = processor.measurement().dataset();
                                     if (!current.notes.empty() || !current.noises.empty() || !current.impactResponses.empty()) {
                                         DatasetMergeReport merge;
                                         if (!output.mergeFrom(current, merge, error)) {
                                             say("Dataset merge failed: " + fromUtf8(error) + "\n");
                                             return;
                                         }
                                         say("Merged measurement records: +" + juce::String(int(merge.addedNotes))
                                             + " notes, +" + juce::String(int(merge.addedNoises)) + " noises, +"
                                             + juce::String(int(merge.addedImpactResponses)) + " impact FRFs, "
                                             + juce::String(int(merge.duplicatesSkipped)) + " duplicates skipped.\n");
                                     }
                                 }
                                 if (output.notes.empty() && output.noises.empty() && output.impactResponses.empty()) {
                                     say("No dataset records to save. Run a measurement or load a dataset first.\n");
                                     return;
                                 }
                                 if (!output.saveFile(fc.getResult().getFullPathName().toStdString(), error))
                                     say(fromUtf8(error) + "\n");
                                 else {
                                     importedDataset = std::make_shared<InstrumentDataset>(output);
                                     say("Measurement dataset saved: " + fc.getResult().getFullPathName() + "\n");
                                 }
                             });
    };
    mergeDataset.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Load measurement dataset to merge", juce::File(), "*.sfimdb");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser& fc) {
                                 if (fc.getResult() == juce::File()) return;
                                 InstrumentDataset loaded;
                                 std::string error;
                                 if (!InstrumentDataset::loadFile(fc.getResult().getFullPathName().toStdString(), loaded, error)) {
                                     say("Dataset load failed: " + fromUtf8(error) + "\n");
                                     return;
                                 }
                                 if (importedDataset) {
                                     DatasetMergeReport merge;
                                     if (!importedDataset->mergeFrom(loaded, merge, error)) {
                                         say("Dataset merge failed: " + fromUtf8(error) + "\n");
                                         return;
                                     }
                                     say("Dataset merged: +" + juce::String(int(merge.addedNotes))
                                         + " notes, +" + juce::String(int(merge.addedNoises)) + " noises, +"
                                         + juce::String(int(merge.addedImpactResponses)) + " impact FRFs, "
                                         + juce::String(int(merge.duplicatesSkipped)) + " duplicates skipped.\n");
                                 } else {
                                     importedDataset = std::make_shared<InstrumentDataset>(std::move(loaded));
                                     say("Loaded dataset with " + juce::String(int(importedDataset->notes.size()))
                                         + " note records, " + juce::String(int(importedDataset->noises.size())) + " noise records and "
                                         + juce::String(int(importedDataset->impactResponses.size())) + " impact FRFs.\n");
                                 }
                                 const auto stats = importedDataset->repeatTakeStatistics();
                                 int repeated = 0;
                                 for (const auto& group : stats) if (group.takeCount > 1) ++repeated;
                                 say("Repeat-take groups: " + juce::String(repeated) + " / " + juce::String(int(stats.size())) + "\n");
                                 const auto coverage = importedDataset->keyCoverage();
                                 if (!coverage.empty()) {
                                     const auto audit = importedDataset->auditCoverage(coverage.front().midi, coverage.back().midi, 2);
                                     say("Coverage audit: " + juce::String(audit.measuredKeyCount) + "/"
                                         + juce::String(audit.expectedKeyCount) + " keys measured, "
                                         + juce::String(int(audit.missingKeys.size())) + " missing keys, "
                                         + juce::String(int(audit.underLayerKeys.size())) + " keys below 2 velocity layers, "
                                         + juce::String(int(audit.velocityGaps.size())) + " uncovered velocity ranges.\n");
                                 }
                             });
    };
    loadImpactFrf.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Load calibrated multi-sensor impact FRF CSV", juce::File(), "*.csv");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser& fc) {
                                 if (fc.getResult() == juce::File()) return;
                                 std::vector<SoundboardImpactRecord> records;
                                 std::string error;
                                 if (!loadImpactFrfCsvFile(fc.getResult().getFullPathName().toStdString(), records, error)) {
                                     say("Impact FRF import failed: " + fromUtf8(error) + "\n");
                                     return;
                                 }
                                 fittedBridgeModel.reset();
                                 InstrumentDataset incoming;
                                 incoming.instrumentName = profileName.getText().trim().isEmpty()
                                     ? "Soundboard Impact Measurements" : profileName.getText().trim().toStdString();
                                 const int importedSetupCount = int(records.size());
                                 incoming.impactResponses = std::move(records);
                                 if (!importedDataset) importedDataset = std::make_shared<InstrumentDataset>(incoming);
                                 else {
                                     DatasetMergeReport impactMerge;
                                     if (!importedDataset->mergeFrom(incoming, impactMerge, error)) {
                                         say("Impact FRF merge failed: " + fromUtf8(error) + "\n");
                                         return;
                                     }
                                 }
                                 SoundboardImpactFitSettings fitSettings;
                                 SoundboardImpactFitReport fitReport;
                                 std::vector<BodyMode> fitted;
                                 if (fitSoundboardImpactModes(importedDataset->impactResponses, fitSettings, fitted, fitReport, error)) {
                                     say("Imported " + juce::String(importedSetupCount)
                                         + " impact setup(s); fitted " + juce::String(fitReport.fittedModes)
                                         + " direct soundboard modes from " + juce::String(fitReport.sensorsUsed)
                                         + " sensor positions.\n");
                                     InstrumentProfile profile;
                                     if (processor.measurement().result(profile)) {
                                         profile.body = std::move(fitted);
                                         if (profile.validate(error)) {
                                             processor.loadProfile(profile);
                                             say("Directly measured modal model applied to the current measured instrument profile. Save dataset to retain FRF source data.\n");
                                         } else say("Profile application skipped: " + fromUtf8(error) + "\n");
                                     } else {
                                         say("FRFs stored. Run a note-library measurement to create a target profile before applying the fitted modes.\n");
                                     }
                                 } else {
                                     say("FRFs imported but modal fitting was not accepted: " + fromUtf8(error) + "\n");
                                 }
                             });
    };
    fitBridgeMobility.onClick = [this] {
        if (!importedDataset || importedDataset->impactResponses.empty()) {
            say("Load calibrated impact FRF data first. Bridge fitting requires a co-located velocity/force (m/s/N) sensor.\n");
            return;
        }
        InstrumentProfile profile;
        if (!processor.measurement().result(profile)) {
            say("Measure a note library first. The imported impact FRFs remain loaded; bridge mobility can be fitted after a target instrument profile exists.\n");
            return;
        }
        BridgeMobilityFitSettings settings;
        BridgeMobilityFitReport fitReport;
        BridgeModel bridge;
        std::string error;
        if (!fitBridgeMobilityModes(importedDataset->impactResponses, settings, bridge, fitReport, error)) {
            say("Bridge mobility fit not accepted: " + fromUtf8(error) + "\n");
            for (const auto& warning : fitReport.warnings)
                say("  - " + fromUtf8(warning) + "\n");
            return;
        }
        fittedBridgeModel = bridge;
        profile.bridge = *fittedBridgeModel;
        if (!profile.validate(error)) {
            say("Bridge profile application rejected: " + fromUtf8(error) + "\n");
            fittedBridgeModel.reset();
            return;
        }
        processor.loadProfile(profile);
        say("Applied " + juce::String(fitReport.fittedModes) + " bridge mobility modes from "
            + juce::String(fitReport.pointMobilityRecords) + " calibrated point-mobility setup(s). Effective modal mass/damping/stiffness use isolated-SDOF assumptions. Register preset to retain the profile.\n");
    };
    loadMultiPortFrf.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Load calibrated multi-port bridge mobility CSV", juce::File(), "*.csv");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser& fc) {
                                 if (fc.getResult() == juce::File()) return;
                                 MultiPortMobilityRecord loaded;
                                 std::string error;
                                 if (!loadMultiPortMobilityCsvFile(fc.getResult().getFullPathName().toStdString(), loaded, error)) {
                                     say("Multi-port FRF import failed: " + fromUtf8(error) + "\n");
                                     return;
                                 }
                                 multiPortMobilityRecord = std::move(loaded);
                                 say("Loaded calibrated reciprocal mobility matrix: "
                                     + juce::String(int(multiPortMobilityRecord->ports.size())) + " ports, "
                                     + juce::String(multiPortMobilityRecord->fftSize / 2 + 1)
                                     + " bins. Source SHA-256 recorded.\n");
                             });
    };
    fitCoupledBridge.onClick = [this] {
        if (!multiPortMobilityRecord) {
            say("Load a complete calibrated multi-port velocity/force mobility matrix first.\n");
            return;
        }
        InstrumentProfile profile;
        if (!processor.measurement().result(profile)) {
            say("Measure a note library first; the imported multi-port FRF remains available.\n");
            return;
        }
        CoupledBridgeFitSettings settings;
        CoupledBridgeFitReport fitReport;
        CoupledBridgeModel coupled;
        std::string error;
        if (!fitCoupledBridgeModes(*multiPortMobilityRecord, settings, coupled, fitReport, error)) {
            say("Coupled bridge fit rejected: " + fromUtf8(error) + "\n");
            for (const auto& warning : fitReport.warnings)
                say("  - " + fromUtf8(warning) + "\n");
            return;
        }
        fittedCoupledBridgeModel = coupled;
        profile.coupledBridge = *fittedCoupledBridgeModel;
        if (!profile.validate(error)) {
            say("Coupled bridge profile rejected: " + fromUtf8(error) + "\n");
            fittedCoupledBridgeModel.reset();
            return;
        }
        processor.loadProfile(profile);
        say("Applied reciprocal " + juce::String(fitReport.fittedModes)
            + "-mode / " + juce::String(fitReport.portsUsed) + "-port bridge model. Reciprocity residual: "
            + juce::String(fitReport.reciprocityResidual, 5)
            + ". Register preset to retain. Force-to-velocity network API is ready; feedback into individual string boundary states is not yet connected.\n");
    };
    loadGeometry.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Load per-key string geometry CSV", juce::File(), "*.csv");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser& fc) {
                                 if (fc.getResult() == juce::File()) return;
                                 auto database = std::make_shared<StringGeometryDatabase>();
                                 std::string error;
                                 if (!database->loadCsvFile(fc.getResult().getFullPathName().toStdString(), error)) {
                                     say(fromUtf8(error) + "\n");
                                     return;
                                 }
                                 geometryDatabase = std::move(database);
                                 say("Loaded " + juce::String(int(geometryDatabase->size()))
                                                       + " per-key geometry records.\n");
                             });
    };
    saveMap.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Save mapping", juce::File(), "*.csv");
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                             [this](const juce::FileChooser& fc) {
                                 std::string error;
                                 if (fc.getResult() != juce::File() && !saveMappingCsv(fc.getResult().getFullPathName().toStdString(), samples, error))
                                     say(fromUtf8(error) + "\n");
                             });
    };
    loadMap.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Load mapping", juce::File(), "*.csv");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser& fc) {
                                 if (fc.getResult() == juce::File()) return;
                                 std::string error;
                                 if (!loadMappingCsv(fc.getResult().getFullPathName().toStdString(), samples, error))
                                     say(fromUtf8(error) + "\n");
                                 table.updateContent();
                                 table.repaint();
                                 updateSummary();
                             });
    };

    for (auto* c : std::initializer_list<juce::Component*>{&choose, &chooseSfzButton, &sourceSummary, &table, &midiField,
             &loField, &hiField, &rrField, &releaseToggle, &apply, &saveMap, &loadMap, &nameLabel, &profileName,
             &resolutionLabel, &secondsLabel, &threadsLabel, &resolution, &seconds, &threads, &stringed, &verify,
             &autoCalibrate, &start, &pause, &cancel, &retry, &registerPreset, &saveDataset, &mergeDataset, &loadGeometry,
             &loadImpactFrf, &fitBridgeMobility, &loadMultiPortFrf, &fitCoupledBridge, &headline, &percent, &bar, &detail,
             &current, &activity, &log, &logPath, &copyLog, &openLogFolder, &report})
        addAndMakeVisible(c);
    for (auto& b : pageButtons) addAndMakeVisible(b);
    for (auto& l : advancedHelp) addAndMakeVisible(l);
    table.updateContent();
    updateSummary();
    if (!processor.measurement().isRunning() && !processor.measurement().reports().empty())
        report.setText(fromUtf8(processor.measurement().qualityReport()));
    showPage(processor.measurement().isRunning() ? Activity : Files);
    timerCallback();
    startTimerHz(8);
}

void MeasurementPanel::say(const juce::String& message) {
    ensureLogFile();
    processor.measurement().note(message.trimEnd().toStdString());
}

void MeasurementPanel::ensureLogFile() {
    auto& job = processor.measurement();
    if (!job.logFilePath().empty()) return;
    const auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                            .getChildFile("SFIM").getChildFile("logs");
    const auto created = folder.createDirectory();
    const auto file = folder.getChildFile("measurement-" + juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S") + ".log");
    std::string error = created.getErrorMessage().toStdString();
    if (!created.wasOk() || !job.setLogFile(file.getFullPathName().toStdString(), error))
        job.note("warning: no log file is being written. " + error);
}

void MeasurementPanel::chooseFolder() {
    chooser = std::make_unique<juce::FileChooser>("Choose a sample library folder");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                         [this](const juce::FileChooser& fc) {
                             const auto dir = fc.getResult();
                             if (!dir.isDirectory()) return;
                             std::vector<std::string> warnings;
                             std::string error;
                             // Scanning only lists files and parses SFZ; decoding happens in the job.
                             const bool ok = scanLibrary(dir.getFullPathName().toStdString(), samples, warnings, error);
                             adoptLibrary(dir.getFullPathName(), dir.getFileName(), ok, warnings, error);
                         });
}

void MeasurementPanel::chooseSfz() {
    chooser = std::make_unique<juce::FileChooser>("Open an SFZ or Kontakt instrument", juce::File(), "*.sfz;*.nki");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [this](const juce::FileChooser& fc) {
                             const auto file = fc.getResult();
                             if (!file.existsAsFile()) return;
                             std::vector<std::string> warnings;
                             std::string error;
                             std::vector<SampleRef> found;
                             const auto chosen = file.getFullPathName().toStdString();
                             const bool ok = file.hasFileExtension("nki") ? importKontakt(chosen, found, warnings, error)
                                                                          : parseSfz(chosen, found, warnings, error);
                             if (ok) samples = std::move(found);
                             adoptLibrary(file.getFullPathName(), file.getFileNameWithoutExtension(), ok, warnings, error);
                         });
}

void MeasurementPanel::adoptLibrary(const juce::String& source, const juce::String& name, bool ok,
                                    const std::vector<std::string>& warnings, const std::string& error) {
    say("source: " + source);
    if (!ok) say("could not open: " + fromUtf8(error));
    for (const auto& w : warnings) say("warning: " + fromUtf8(w));
    say("found " + juce::String(int(samples.size())) + " samples (" + juce::String(int(warnings.size())) + " warnings)");
    if (ok) profileName.setText(name);
    table.deselectAllRows();
    table.updateContent();
    table.repaint();
    updateSummary();
    showPage(ok ? Files : Log);
}

// Wide enough for the longest file name (the table scrolls sideways), and at least the free width.
void MeasurementPanel::fitFileColumn() {
    float longest = 0;
    const auto f = theme::font(13.0f);
    for (const auto& s : samples) {
        juce::String name = juce::File::createFileWithoutCheckingPath(fromUtf8(s.path)).getFileName();
        if (s.offset > 0 || s.end >= 0) name << "  [" << juce::String(s.offset) << " - " << juce::String(s.end) << "]";
        longest = juce::jmax(longest, juce::GlyphArrangement::getStringWidth(f, name));
    }
    auto& header = table.getHeader();
    const int others = header.getTotalWidth() - header.getColumnWidth(7);
    const int free = table.getWidth() - others - table.getViewport()->getScrollBarThickness() - 2;
    header.setColumnWidth(7, juce::jmax(200, free, int(longest) + 20));
}

void MeasurementPanel::updateSummary() {
    fitFileColumn();
    if (samples.empty()) return;
    std::set<int> keys;
    std::set<juce::String> types;
    int unmapped = 0, noises = 0;
    for (const auto& s : samples) {
        if (s.release || s.pedal) ++noises;
        else if (s.midi >= 0) keys.insert(s.midi);
        if (s.midi < 0 && !s.pedal) ++unmapped;
        types.insert(juce::File::createFileWithoutCheckingPath(fromUtf8(s.path)).getFileExtension().substring(1).toUpperCase());
    }
    juce::String text;
    text << int(samples.size()) << " samples, " << int(keys.size()) << " keys, " << noises << " noise, " << unmapped
         << " unmapped\n";
    bool first = true;
    for (const auto& t : types) { text << (first ? "" : ", ") << t; first = false; }
    sourceSummary.setText(text, juce::dontSendNotification);
    sourceSummary.setColour(juce::Label::textColourId, unmapped > 0 ? theme::warning : theme::muted);
}

void MeasurementPanel::applyMapping() {
    const auto rows = table.getSelectedRows();
    for (int i = 0; i < rows.size(); ++i) {
        const int row = rows[i];
        if (row < 0 || row >= int(samples.size())) continue;
        auto& s = samples[size_t(row)];
        const auto key = midiField.getText().trim();
        if (key.isNotEmpty()) {
            const int named = parseNoteName(key.toStdString());
            const int midi = named >= 0 ? named : (key.containsOnly("0123456789") ? key.getIntValue() : -1);
            if (midi >= 0 && midi <= 127) s.midi = midi;
        }
        if (loField.getText().isNotEmpty()) s.loVel = juce::jlimit(1, 127, loField.getText().getIntValue());
        if (hiField.getText().isNotEmpty()) s.hiVel = juce::jlimit(s.loVel, 127, hiField.getText().getIntValue());
        s.hiVel = std::max(s.hiVel, s.loVel);
        if (rrField.getText().isNotEmpty()) s.roundRobin = std::max(0, rrField.getText().getIntValue() - 1);
        s.release = releaseToggle.getToggleState();
    }
    table.repaint();
    updateSummary();
}

void MeasurementPanel::selectedRowsChanged(int row) {
    if (row < 0 || row >= int(samples.size())) return;
    releaseToggle.setToggleState(samples[size_t(row)].release, juce::dontSendNotification);
}

void MeasurementPanel::startMeasurement() {
    if (samples.empty()) { say("Choose a library first"); showPage(Log); return; }
    ensureLogFile();
    AnalysisSettings s;
    s.binsPerOctave = resolution.getText().getIntValue();
    s.maxSeconds = seconds.getText().getDoubleValue();
    s.threads = threads.getSelectedId() - 1;
    s.stringedKeyboard = stringed.getToggleState();
    s.automaticCalibration = autoCalibrate.getToggleState();
    if (verify.getToggleState()) s.verifier = scoreResynthesis;
    if (geometryDatabase) {
        const auto geometry = geometryDatabase; // worker-safe immutable snapshot; never capture this panel
        s.stringPhysicsProvider = [geometry](int midi, StringPhysicalModel& out) { return geometry->lookup(midi, out); };
    }
    report.clear();
    if (processor.measurement().start(samples, s, profileName.getText().trim().toStdString(), makeJuceAudioLoader())) {
        // A newly measured target instrument invalidates a bridge fit held for
        // the previous target profile; never carry stale calibration forward.
        fittedBridgeModel.reset();
        fittedCoupledBridgeModel.reset();
        multiPortMobilityRecord.reset();
        showPage(Activity);
    } else {
        say("A measurement is already running\n");
    }
}

static juce::String clock(double seconds) {
    const auto t = juce::roundToInt(std::max(0.0, seconds));
    return (t >= 3600 ? juce::String(t / 3600) + ":" : juce::String())
           + juce::String(t / 60 % 60).paddedLeft('0', 2) + ":" + juce::String(t % 60).paddedLeft('0', 2);
}

void MeasurementPanel::updateProgress(const MeasurementStatus& s) {
    using Stage = MeasurementStatus::Stage;
    const auto put = [](juce::Label& l, const juce::String& t) { l.setText(t, juce::dontSendNotification); };
    const double fraction = s.total ? double(s.done) / double(s.total) : 0.0;
    juce::String counts;
    counts << int(s.done) << " / " << int(s.total) << " files   " << int(s.succeeded) << " ok   " << int(s.failed) << " failed";

    juce::String title, info, now, work;
    juce::Colour colour = theme::text;
    progress = fraction;
    switch (s.stage) {
        case Stage::Idle:
            title = "Ready";
            info = samples.empty() ? "1. Open a sample folder, an SFZ file or a Kontakt NKI."
                                   : juce::String(int(samples.size())) + " samples loaded. Check the mapping, then start.";
            break;
        case Stage::Measuring:
            title = s.cancelling ? "Cancelling - finishing files in progress" : s.paused ? "Paused" : "Measuring";
            colour = s.paused || s.cancelling ? theme::warning : theme::text;
            info = counts + "   |   elapsed " + clock(s.elapsedSeconds) + "   remaining "
                   + (s.remainingSeconds < 0 || s.paused ? juce::String("--:--") : "about " + clock(s.remainingSeconds));
            now = "Audio CPU " + juce::String(processor.cpuLoad() * 100.0, 0) + "%";
            break;
        case Stage::Assembling:
            title = "Building the instrument profile";
            progress = -1.0; // indeterminate
            info = counts + "   |   elapsed " + clock(s.elapsedSeconds);
            now = "Now: " + fromUtf8(s.assemblyStep);
            break;
        case Stage::Completed:
            title = s.failed ? "Completed with failures" : "Completed";
            colour = s.failed ? theme::warning : theme::ok;
            info = counts + "   |   took " + clock(s.elapsedSeconds);
            now = s.failed ? "See the Log tab for reasons, then Retry failed." : "Next: register the preset or save the dataset.";
            break;
        case Stage::Failed:
            title = "No profile could be built";
            colour = theme::error;
            info = counts;
            now = "See the Log tab for the reason of each failure.";
            break;
        case Stage::Cancelled:
            title = "Cancelled";
            colour = theme::warning;
            info = counts + "   |   after " + clock(s.elapsedSeconds);
            break;
    }

    int busy = 0;
    for (size_t i = 0; i < s.workers.size(); ++i) {
        const auto& w = s.workers[i];
        work << "Thread " << juce::String(int(i) + 1).paddedLeft(' ', 2) << "  ";
        if (w.file.empty()) work << "waiting\n";
        else {
            ++busy;
            work << fromUtf8(w.step).paddedRight(' ', 24) << juce::String(w.seconds, 1).paddedLeft(' ', 6) << " s  "
                 << fromUtf8(w.file) << "\n";
        }
    }
    if (s.stage == Stage::Measuring) now << "   |   " << busy << " of " << int(s.workers.size()) << " threads busy";
    if (s.stage == Stage::Assembling) work = "Building profile: " + fromUtf8(s.assemblyStep);
    else if (s.stage != Stage::Measuring) work = "No measurement is running.\n" + title + (s.total ? "\n" + counts : juce::String());

    put(headline, title);
    headline.setColour(juce::Label::textColourId, colour);
    put(percent, s.stage == Stage::Idle || s.stage == Stage::Assembling ? juce::String()
                                                                          : juce::String(int(fraction * 100.0)) + "%");
    put(detail, info);
    put(current, now);
    if (activity.getText() != work) activity.setText(work, false);
    bar.repaint();
}

void MeasurementPanel::timerCallback() {
    auto& job = processor.measurement();
    const bool running = job.isRunning();
    const auto state = job.status();
    updateProgress(state);

    const auto added = job.logLines(shownLogLines);
    if (!added.empty()) {
        shownLogLines += added.size();
        juce::String block;
        for (const auto& line : added) block << fromUtf8(line) << "\n";
        log.moveCaretToEnd();
        log.insertTextAtCaret(block);
    }
    const auto path = job.logFilePath();
    const auto pathText = path.empty() ? juce::String("The log file is created with the first message.")
                                       : "Log file: " + fromUtf8(path);
    if (logPath.getText() != pathText) logPath.setText(pathText, false);

    if (wasRunning && !running) {
        report.setText(fromUtf8(job.qualityReport()));
        for (const auto& line : juce::StringArray::fromLines(report.getText()))
            if (line.isNotEmpty()) job.note("report: " + line.toStdString()); // keeps the report in the log file
        if (page == Activity) showPage(state.stage == MeasurementStatus::Stage::Completed ? Report : Log);
    }
    wasRunning = running;

    const bool assembling = state.stage == MeasurementStatus::Stage::Assembling;
    start.setEnabled(!running);
    choose.setEnabled(!running);
    chooseSfzButton.setEnabled(!running);
    apply.setEnabled(!running);
    loadMap.setEnabled(!running);
    pause.setEnabled(running && !assembling);
    pause.setButtonText(job.isPaused() ? "Resume" : "Pause");
    cancel.setEnabled(running && !assembling && !state.cancelling);
    retry.setEnabled(!running && job.failedCount() > 0);
    // These need the job's results, which are locked while the profile is being built.
    for (auto* b : {&registerPreset, &saveDataset, &mergeDataset, &loadImpactFrf, &fitBridgeMobility, &fitCoupledBridge})
        b->setEnabled(!running);
    if (page == Files) table.repaint();
}

void MeasurementPanel::paintRowBackground(juce::Graphics& g, int row, int, int, bool selected) {
    if (selected) g.fillAll(theme::accent.withAlpha(0.25f));
    else if (row % 2) g.fillAll(theme::raised.withAlpha(0.5f));
}

void MeasurementPanel::paintCell(juce::Graphics& g, int row, int column, int w, int h, bool) {
    if (row < 0 || row >= int(samples.size())) return;
    const auto& s = samples[size_t(row)];
    juce::String text;
    juce::Colour colour = s.midi < 0 && !s.pedal ? theme::warning : theme::text;
    switch (column) {
        case 1: text = s.midi >= 0 ? juce::MidiMessage::getMidiNoteName(s.midi, true, true, 4) : juce::String("?"); break;
        case 2: text = juce::String(s.loVel) + " - " + juce::String(s.hiVel); break;
        case 4: text = juce::String(s.roundRobin + 1); break;
        case 5: text = s.pedal ? "pedal" : s.release ? "release" : "note"; break;
        case 6: text = fromUtf8(s.mic); break;
        case 8: {
            using State = MeasurementJob::FileState;
            switch (processor.measurement().fileState(size_t(row), s.path, s.offset)) {
                case State::Waiting: text = "waiting"; colour = theme::muted; break;
                case State::Running: text = "working"; colour = theme::accent; break;
                case State::Done: text = "ok"; colour = theme::ok; break;
                case State::Failed: text = "FAILED"; colour = theme::error; break;
                case State::None: text = s.midi < 0 && !s.pedal ? "set key" : "-"; break;
            }
            break;
        }
        default:
            text = juce::File::createFileWithoutCheckingPath(fromUtf8(s.path)).getFileName();
            if (s.offset > 0 || s.end >= 0)
                text << "  [" << juce::String(s.offset) << " - " << (s.end >= 0 ? juce::String(s.end) : juce::String("end")) << "]";
            break;
    }
    g.setColour(colour);
    g.setFont(theme::font(13.0f));
    g.drawText(text, 6, 0, w - 8, h, juce::Justification::centredLeft);
}

juce::String MeasurementPanel::getCellTooltip(int row, int) {
    return row >= 0 && row < int(samples.size()) ? fromUtf8(samples[size_t(row)].path) : juce::String();
}

void MeasurementPanel::showPage(Page next) {
    page = next;
    for (int i = 0; i < kPages; ++i)
        pageButtons[size_t(i)].setToggleState(i == int(page), juce::dontSendNotification);
    for (auto* c : std::initializer_list<juce::Component*>{&table, &midiField, &loField, &hiField, &rrField, &releaseToggle,
                                                           &apply, &saveMap, &loadMap})
        c->setVisible(page == Files);
    activity.setVisible(page == Activity);
    for (auto* c : std::initializer_list<juce::Component*>{&log, &logPath, &copyLog, &openLogFolder})
        c->setVisible(page == Log);
    report.setVisible(page == Report);
    for (auto* b : {&loadGeometry, &loadImpactFrf, &fitBridgeMobility, &loadMultiPortFrf, &fitCoupledBridge, &mergeDataset})
        b->setVisible(page == Advanced);
    for (auto& l : advancedHelp) l.setVisible(page == Advanced);
}

void MeasurementPanel::paint(juce::Graphics& g) {
    g.fillAll(theme::background);
    theme::card(g, sidebar);
    const char* titles[] = {"1  SOURCE", "2  ANALYSIS", "3  MEASURE", "4  SAVE"};
    g.setColour(theme::accent);
    g.setFont(theme::font(11.5f, true));
    for (size_t i = 0; i < sectionTops.size(); ++i)
        g.drawText(titles[i], sidebar.getX() + 12, sectionTops[i], sidebar.getWidth() - 24, 18, juce::Justification::centredLeft);
    theme::card(g, progressCard);
    theme::card(g, pageCard);
}

void MeasurementPanel::resized() {
    auto r = getLocalBounds().reduced(10);
    sidebar = r.removeFromLeft(268);
    r.removeFromLeft(10);
    progressCard = r.removeFromTop(104);
    r.removeFromTop(8);
    auto tabRow = r.removeFromTop(28);
    r.removeFromTop(6);
    pageCard = r;

    // Sidebar: the four steps, top to bottom.
    auto s = sidebar.reduced(12, 8);
    const auto section = [&](size_t i) { sectionTops[i] = s.getY(); s.removeFromTop(22); };
    const auto pair = [&](juce::Component& a, juce::Component& b, int height) {
        auto row = s.removeFromTop(height);
        a.setBounds(row.removeFromLeft((row.getWidth() - 6) / 2));
        row.removeFromLeft(6);
        b.setBounds(row);
    };
    section(0);
    pair(choose, chooseSfzButton, 28);
    s.removeFromTop(4);
    sourceSummary.setBounds(s.removeFromTop(32));
    s.removeFromTop(6);
    section(1);
    nameLabel.setBounds(s.removeFromTop(14));
    profileName.setBounds(s.removeFromTop(26));
    s.removeFromTop(4);
    auto captions = s.removeFromTop(14);
    auto combos = s.removeFromTop(26);
    const int third = (combos.getWidth() - 12) / 3;
    for (auto& [label, box] : {std::pair<juce::Label&, juce::ComboBox&>{resolutionLabel, resolution},
                               {secondsLabel, seconds}, {threadsLabel, threads}}) {
        label.setBounds(captions.removeFromLeft(third));
        box.setBounds(combos.removeFromLeft(third));
        captions.removeFromLeft(6);
        combos.removeFromLeft(6);
    }
    s.removeFromTop(4);
    for (auto* t : {&stringed, &autoCalibrate, &verify}) t->setBounds(s.removeFromTop(22));
    s.removeFromTop(8);
    section(2);
    start.setBounds(s.removeFromTop(36));
    s.removeFromTop(6);
    auto run = s.removeFromTop(28);
    const int button = (run.getWidth() - 12) / 3;
    for (auto* b : {&pause, &cancel, &retry}) { b->setBounds(run.removeFromLeft(button)); run.removeFromLeft(6); }
    s.removeFromTop(10);
    section(3);
    pair(registerPreset, saveDataset, 28);

    auto p = progressCard.reduced(14, 10);
    auto title = p.removeFromTop(24);
    percent.setBounds(title.removeFromRight(70));
    headline.setBounds(title);
    p.removeFromTop(4);
    bar.setBounds(p.removeFromTop(10));
    p.removeFromTop(8);
    detail.setBounds(p.removeFromTop(18));
    current.setBounds(p.removeFromTop(18));

    const int widths[kPages] = {70, 84, 60, 74, 150};
    for (int i = 0; i < kPages; ++i) {
        pageButtons[size_t(i)].setBounds(tabRow.removeFromLeft(widths[i]));
        tabRow.removeFromLeft(6);
    }

    const auto content = pageCard.reduced(8);
    {
        auto c = content;
        auto map = c.removeFromBottom(28);
        c.removeFromBottom(6);
        table.setBounds(c);
        fitFileColumn();
        for (auto* e : {&midiField, &loField, &hiField, &rrField}) { e->setBounds(map.removeFromLeft(50)); map.removeFromLeft(4); }
        releaseToggle.setBounds(map.removeFromLeft(128));
        apply.setBounds(map.removeFromLeft(128));
        loadMap.setBounds(map.removeFromRight(112));
        map.removeFromRight(6);
        saveMap.setBounds(map.removeFromRight(112));
    }
    activity.setBounds(content);
    report.setBounds(content);
    {
        auto c = content;
        auto row = c.removeFromBottom(40);
        c.removeFromBottom(6);
        log.setBounds(c);
        openLogFolder.setBounds(row.removeFromRight(120).withSizeKeepingCentre(120, 28));
        row.removeFromRight(6);
        copyLog.setBounds(row.removeFromRight(120).withSizeKeepingCentre(120, 28));
        row.removeFromRight(8);
        logPath.setBounds(row);
    }
    {
        auto c = content.reduced(8, 4);
        juce::TextButton* buttons[] = {&loadGeometry, &loadImpactFrf, &fitBridgeMobility, &loadMultiPortFrf,
                                       &fitCoupledBridge, &mergeDataset};
        for (size_t i = 0; i < advancedHelp.size(); ++i) {
            auto row = c.removeFromTop(30);
            buttons[i]->setBounds(row.removeFromLeft(200));
            row.removeFromLeft(12);
            advancedHelp[i].setBounds(row);
            c.removeFromTop(12);
        }
    }
}

} // namespace sfim
