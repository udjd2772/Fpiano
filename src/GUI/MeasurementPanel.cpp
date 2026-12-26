#include "GUI/Panels.h"
#include "Validation/Resynthesis.h"
#include "MeasurementEngine/SoundboardImpact.h"

namespace sfim {

static juce::String fromUtf8(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }

MeasurementPanel::MeasurementPanel(Processor& p) : processor(p), samples(p.librarySamples), table("samples", this) {
    auto& header = table.getHeader();
    header.addColumn("Key", 1, 60);
    header.addColumn("Vel lo", 2, 60);
    header.addColumn("Vel hi", 3, 60);
    header.addColumn("RR", 4, 40);
    header.addColumn("Type", 5, 70);
    header.addColumn("Mic", 6, 70);
    header.addColumn("File", 7, 600);
    table.setMultipleSelectionEnabled(true);

    profileName.setText("Measured Instrument");
    nameLabel.setText("Profile name", juce::dontSendNotification);
    mapLabel.setText("Manual mapping: key / lo / hi / RR", juce::dontSendNotification);
    optionLabel.setText("VQT bins/oct, seconds, threads", juce::dontSendNotification);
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
    for (auto* e : {&log, &report}) {
        e->setMultiLine(true);
        e->setReadOnly(true);
        e->setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
    }
    log.setTextToShowWhenEmpty("Log", juce::Colours::grey);
    report.setTextToShowWhenEmpty("Quality report", juce::Colours::grey);

    choose.onClick = [this] { chooseFolder(); };
    apply.onClick = [this] { applyMapping(); };
    start.onClick = [this] { startMeasurement(); };
    pause.onClick = [this] {
        auto& job = processor.measurement();
        job.pause(!job.isPaused());
    };
    cancel.onClick = [this] { processor.measurement().cancel(); };
    retry.onClick = [this] { processor.measurement().retryFailed(); };
    registerPreset.onClick = [this] {
        InstrumentProfile profile;
        std::string error;
        if (!processor.measurement().result(profile)) { log.insertTextAtCaret("No measured profile yet\n"); return; }
        if (fittedBridgeModel) profile.bridge = *fittedBridgeModel;
        if (fittedCoupledBridgeModel) profile.coupledBridge = *fittedCoupledBridgeModel;
        if (!processor.presets().add(profile, error)) { log.insertTextAtCaret(fromUtf8(error) + "\n"); return; }
        processor.loadProfile(profile);
        log.insertTextAtCaret("Registered and loaded: " + fromUtf8(profile.name) + "\n");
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
                                             log.insertTextAtCaret("Dataset merge failed: " + fromUtf8(error) + "\n");
                                             return;
                                         }
                                         log.insertTextAtCaret("Merged measurement records: +" + juce::String(int(merge.addedNotes))
                                             + " notes, +" + juce::String(int(merge.addedNoises)) + " noises, +"
                                             + juce::String(int(merge.addedImpactResponses)) + " impact FRFs, "
                                             + juce::String(int(merge.duplicatesSkipped)) + " duplicates skipped.\n");
                                     }
                                 }
                                 if (output.notes.empty() && output.noises.empty() && output.impactResponses.empty()) {
                                     log.insertTextAtCaret("No dataset records to save. Run a measurement or load a dataset first.\n");
                                     return;
                                 }
                                 if (!output.saveFile(fc.getResult().getFullPathName().toStdString(), error))
                                     log.insertTextAtCaret(fromUtf8(error) + "\n");
                                 else {
                                     importedDataset = std::make_shared<InstrumentDataset>(output);
                                     log.insertTextAtCaret("Measurement dataset saved: " + fc.getResult().getFullPathName() + "\n");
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
                                     log.insertTextAtCaret("Dataset load failed: " + fromUtf8(error) + "\n");
                                     return;
                                 }
                                 if (importedDataset) {
                                     DatasetMergeReport merge;
                                     if (!importedDataset->mergeFrom(loaded, merge, error)) {
                                         log.insertTextAtCaret("Dataset merge failed: " + fromUtf8(error) + "\n");
                                         return;
                                     }
                                     log.insertTextAtCaret("Dataset merged: +" + juce::String(int(merge.addedNotes))
                                         + " notes, +" + juce::String(int(merge.addedNoises)) + " noises, +"
                                         + juce::String(int(merge.addedImpactResponses)) + " impact FRFs, "
                                         + juce::String(int(merge.duplicatesSkipped)) + " duplicates skipped.\n");
                                 } else {
                                     importedDataset = std::make_shared<InstrumentDataset>(std::move(loaded));
                                     log.insertTextAtCaret("Loaded dataset with " + juce::String(int(importedDataset->notes.size()))
                                         + " note records, " + juce::String(int(importedDataset->noises.size())) + " noise records and "
                                         + juce::String(int(importedDataset->impactResponses.size())) + " impact FRFs.\n");
                                 }
                                 const auto stats = importedDataset->repeatTakeStatistics();
                                 int repeated = 0;
                                 for (const auto& group : stats) if (group.takeCount > 1) ++repeated;
                                 log.insertTextAtCaret("Repeat-take groups: " + juce::String(repeated) + " / " + juce::String(int(stats.size())) + "\n");
                                 const auto coverage = importedDataset->keyCoverage();
                                 if (!coverage.empty()) {
                                     const auto audit = importedDataset->auditCoverage(coverage.front().midi, coverage.back().midi, 2);
                                     log.insertTextAtCaret("Coverage audit: " + juce::String(audit.measuredKeyCount) + "/"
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
                                     log.insertTextAtCaret("Impact FRF import failed: " + fromUtf8(error) + "\n");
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
                                         log.insertTextAtCaret("Impact FRF merge failed: " + fromUtf8(error) + "\n");
                                         return;
                                     }
                                 }
                                 SoundboardImpactFitSettings fitSettings;
                                 SoundboardImpactFitReport fitReport;
                                 std::vector<BodyMode> fitted;
                                 if (fitSoundboardImpactModes(importedDataset->impactResponses, fitSettings, fitted, fitReport, error)) {
                                     log.insertTextAtCaret("Imported " + juce::String(importedSetupCount)
                                         + " impact setup(s); fitted " + juce::String(fitReport.fittedModes)
                                         + " direct soundboard modes from " + juce::String(fitReport.sensorsUsed)
                                         + " sensor positions.\n");
                                     InstrumentProfile profile;
                                     if (processor.measurement().result(profile)) {
                                         profile.body = std::move(fitted);
                                         if (profile.validate(error)) {
                                             processor.loadProfile(profile);
                                             log.insertTextAtCaret("Directly measured modal model applied to the current measured instrument profile. Save dataset to retain FRF source data.\n");
                                         } else log.insertTextAtCaret("Profile application skipped: " + fromUtf8(error) + "\n");
                                     } else {
                                         log.insertTextAtCaret("FRFs stored. Run a note-library measurement to create a target profile before applying the fitted modes.\n");
                                     }
                                 } else {
                                     log.insertTextAtCaret("FRFs imported but modal fitting was not accepted: " + fromUtf8(error) + "\n");
                                 }
                             });
    };
    fitBridgeMobility.onClick = [this] {
        if (!importedDataset || importedDataset->impactResponses.empty()) {
            log.insertTextAtCaret("Load calibrated impact FRF data first. Bridge fitting requires a co-located velocity/force (m/s/N) sensor.\n");
            return;
        }
        InstrumentProfile profile;
        if (!processor.measurement().result(profile)) {
            log.insertTextAtCaret("Measure a note library first. The imported impact FRFs remain loaded; bridge mobility can be fitted after a target instrument profile exists.\n");
            return;
        }
        BridgeMobilityFitSettings settings;
        BridgeMobilityFitReport fitReport;
        BridgeModel bridge;
        std::string error;
        if (!fitBridgeMobilityModes(importedDataset->impactResponses, settings, bridge, fitReport, error)) {
            log.insertTextAtCaret("Bridge mobility fit not accepted: " + fromUtf8(error) + "\n");
            for (const auto& warning : fitReport.warnings)
                log.insertTextAtCaret("  - " + fromUtf8(warning) + "\n");
            return;
        }
        fittedBridgeModel = bridge;
        profile.bridge = *fittedBridgeModel;
        if (!profile.validate(error)) {
            log.insertTextAtCaret("Bridge profile application rejected: " + fromUtf8(error) + "\n");
            fittedBridgeModel.reset();
            return;
        }
        processor.loadProfile(profile);
        log.insertTextAtCaret("Applied " + juce::String(fitReport.fittedModes) + " bridge mobility modes from "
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
                                     log.insertTextAtCaret("Multi-port FRF import failed: " + fromUtf8(error) + "\n");
                                     return;
                                 }
                                 multiPortMobilityRecord = std::move(loaded);
                                 log.insertTextAtCaret("Loaded calibrated reciprocal mobility matrix: "
                                     + juce::String(int(multiPortMobilityRecord->ports.size())) + " ports, "
                                     + juce::String(multiPortMobilityRecord->fftSize / 2 + 1)
                                     + " bins. Source SHA-256 recorded.\n");
                             });
    };
    fitCoupledBridge.onClick = [this] {
        if (!multiPortMobilityRecord) {
            log.insertTextAtCaret("Load a complete calibrated multi-port velocity/force mobility matrix first.\n");
            return;
        }
        InstrumentProfile profile;
        if (!processor.measurement().result(profile)) {
            log.insertTextAtCaret("Measure a note library first; the imported multi-port FRF remains available.\n");
            return;
        }
        CoupledBridgeFitSettings settings;
        CoupledBridgeFitReport fitReport;
        CoupledBridgeModel coupled;
        std::string error;
        if (!fitCoupledBridgeModes(*multiPortMobilityRecord, settings, coupled, fitReport, error)) {
            log.insertTextAtCaret("Coupled bridge fit rejected: " + fromUtf8(error) + "\n");
            for (const auto& warning : fitReport.warnings)
                log.insertTextAtCaret("  - " + fromUtf8(warning) + "\n");
            return;
        }
        fittedCoupledBridgeModel = coupled;
        profile.coupledBridge = *fittedCoupledBridgeModel;
        if (!profile.validate(error)) {
            log.insertTextAtCaret("Coupled bridge profile rejected: " + fromUtf8(error) + "\n");
            fittedCoupledBridgeModel.reset();
            return;
        }
        processor.loadProfile(profile);
        log.insertTextAtCaret("Applied reciprocal " + juce::String(fitReport.fittedModes)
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
                                     log.insertTextAtCaret(fromUtf8(error) + "\n");
                                     return;
                                 }
                                 geometryDatabase = std::move(database);
                                 log.insertTextAtCaret("Loaded " + juce::String(int(geometryDatabase->size()))
                                                       + " per-key geometry records.\n");
                             });
    };
    saveMap.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Save mapping", juce::File(), "*.csv");
        chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                             [this](const juce::FileChooser& fc) {
                                 std::string error;
                                 if (fc.getResult() != juce::File() && !saveMappingCsv(fc.getResult().getFullPathName().toStdString(), samples, error))
                                     log.insertTextAtCaret(fromUtf8(error) + "\n");
                             });
    };
    loadMap.onClick = [this] {
        chooser = std::make_unique<juce::FileChooser>("Load mapping", juce::File(), "*.csv");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [this](const juce::FileChooser& fc) {
                                 if (fc.getResult() == juce::File()) return;
                                 std::string error;
                                 if (!loadMappingCsv(fc.getResult().getFullPathName().toStdString(), samples, error))
                                     log.insertTextAtCaret(fromUtf8(error) + "\n");
                                 table.updateContent();
                                 table.repaint();
                             });
    };

    for (auto* c : std::initializer_list<juce::Component*>{&choose, &folder, &table, &mapLabel, &midiField, &loField, &hiField,
             &rrField, &releaseToggle, &apply, &saveMap, &loadMap, &nameLabel, &profileName, &optionLabel, &resolution,
             &seconds, &threads, &stringed, &verify, &autoCalibrate, &start, &pause, &cancel, &retry, &registerPreset, &saveDataset, &mergeDataset, &loadGeometry, &loadImpactFrf, &fitBridgeMobility, &loadMultiPortFrf, &fitCoupledBridge, &bar, &log, &report})
        addAndMakeVisible(c);
    table.updateContent();
    if (!processor.measurement().isRunning() && !processor.measurement().reports().empty())
        report.setText(fromUtf8(processor.measurement().qualityReport()));
    startTimerHz(8);
}

void MeasurementPanel::chooseFolder() {
    chooser = std::make_unique<juce::FileChooser>("Choose a sample library folder");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                         [this](const juce::FileChooser& fc) {
                             const auto dir = fc.getResult();
                             if (!dir.isDirectory()) return;
                             folder.setText(dir.getFullPathName(), juce::dontSendNotification);
                             std::vector<std::string> warnings;
                             std::string error;
                             // Scanning only lists files and parses SFZ; decoding happens in the job.
                             if (!scanLibrary(dir.getFullPathName().toStdString(), samples, warnings, error))
                                 log.insertTextAtCaret(fromUtf8(error) + "\n");
                             for (size_t i = 0; i < std::min<size_t>(warnings.size(), 200); ++i)
                                 log.insertTextAtCaret(fromUtf8(warnings[i]) + "\n");
                             log.insertTextAtCaret("Found " + juce::String(int(samples.size())) + " samples\n");
                             profileName.setText(dir.getFileName());
                             table.updateContent();
                             table.repaint();
                         });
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
}

void MeasurementPanel::selectedRowsChanged(int row) {
    if (row < 0 || row >= int(samples.size())) return;
    releaseToggle.setToggleState(samples[size_t(row)].release, juce::dontSendNotification);
}

void MeasurementPanel::startMeasurement() {
    if (samples.empty()) { log.insertTextAtCaret("Choose a library first\n"); return; }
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
    } else {
        log.insertTextAtCaret("A measurement is already running\n");
    }
}

void MeasurementPanel::timerCallback() {
    auto& job = processor.measurement();
    const bool running = job.isRunning();
    progress = job.progress();
    for (const auto& m : job.takeLog()) { log.moveCaretToEnd(); log.insertTextAtCaret(fromUtf8(m) + "\n"); }
    if (wasRunning && !running) report.setText(fromUtf8(job.qualityReport()));
    wasRunning = running;
    start.setEnabled(!running);
    choose.setEnabled(!running);
    pause.setEnabled(running);
    pause.setButtonText(job.isPaused() ? "Resume" : "Pause");
    cancel.setEnabled(running);
    retry.setEnabled(!running && job.failedCount() > 0);
    if (running)
        optionLabel.setText("Measuring... audio CPU " + juce::String(processor.cpuLoad() * 100.0, 0) + "%", juce::dontSendNotification);
    else
        optionLabel.setText("VQT bins/oct, seconds, threads", juce::dontSendNotification);
}

void MeasurementPanel::paintRowBackground(juce::Graphics& g, int row, int, int, bool selected) {
    if (selected) g.fillAll(juce::Colours::steelblue.withAlpha(0.5f));
    else if (row % 2) g.fillAll(juce::Colours::white.withAlpha(0.04f));
}

void MeasurementPanel::paintCell(juce::Graphics& g, int row, int column, int w, int h, bool) {
    if (row < 0 || row >= int(samples.size())) return;
    const auto& s = samples[size_t(row)];
    juce::String text;
    switch (column) {
        case 1: text = s.midi >= 0 ? juce::MidiMessage::getMidiNoteName(s.midi, true, true, 4) : juce::String("?"); break;
        case 2: text = juce::String(s.loVel); break;
        case 3: text = juce::String(s.hiVel); break;
        case 4: text = juce::String(s.roundRobin + 1); break;
        case 5: text = s.pedal ? "pedal" : s.release ? "release" : "note"; break;
        case 6: text = fromUtf8(s.mic); break;
        default: text = fromUtf8(s.path); break;
    }
    g.setColour(s.midi < 0 && !s.pedal ? juce::Colours::orange : juce::Colours::white);
    g.drawText(text, 4, 0, w - 8, h, juce::Justification::centredLeft);
}

void MeasurementPanel::resized() {
    auto r = getLocalBounds().reduced(8);
    auto top = r.removeFromTop(28);
    choose.setBounds(top.removeFromLeft(200));
    folder.setBounds(top);
    r.removeFromTop(4);
    auto bottom = r.removeFromBottom(r.getHeight() * 2 / 5);
    table.setBounds(r.removeFromTop(r.getHeight() - 128));
    auto map = r.removeFromTop(30).reduced(0, 2);
    mapLabel.setBounds(map.removeFromLeft(240));
    for (auto* e : {&midiField, &loField, &hiField, &rrField}) e->setBounds(map.removeFromLeft(56).reduced(2, 0));
    releaseToggle.setBounds(map.removeFromLeft(130));
    apply.setBounds(map.removeFromLeft(140).reduced(2, 0));
    saveMap.setBounds(map.removeFromLeft(130).reduced(2, 0));
    loadMap.setBounds(map.removeFromLeft(130).reduced(2, 0));
    auto options = r.removeFromTop(30).reduced(0, 2);
    nameLabel.setBounds(options.removeFromLeft(90));
    profileName.setBounds(options.removeFromLeft(200));
    optionLabel.setBounds(options.removeFromLeft(230));
    for (auto* c : {&resolution, &seconds, &threads}) c->setBounds(options.removeFromLeft(70).reduced(2, 0));
    stringed.setBounds(options.removeFromLeft(170));
    // Two compact action rows keep every Measurement Studio action visible at
    // the editor's 1100 px default width instead of pushing controls off-screen.
    auto runTop = r.removeFromTop(30).reduced(0, 1);
    for (auto* b : {&start, &pause, &cancel, &retry}) b->setBounds(runTop.removeFromLeft(82).reduced(2, 0));
    registerPreset.setBounds(runTop.removeFromLeft(112).reduced(2, 0));
    saveDataset.setBounds(runTop.removeFromLeft(112).reduced(2, 0));

    auto runBottom = r.removeFromTop(30).reduced(0, 1);
    loadGeometry.setBounds(runBottom.removeFromLeft(112).reduced(2, 0));
    loadImpactFrf.setBounds(runBottom.removeFromLeft(132).reduced(2, 0));
    fitBridgeMobility.setBounds(runBottom.removeFromLeft(136).reduced(2, 0));
    loadMultiPortFrf.setBounds(runBottom.removeFromLeft(142).reduced(2, 0));
    fitCoupledBridge.setBounds(runBottom.removeFromLeft(132).reduced(2, 0));
    mergeDataset.setBounds(runBottom.removeFromLeft(116).reduced(2, 0));
    verify.setBounds(runBottom.removeFromLeft(96));
    autoCalibrate.setBounds(runBottom.removeFromLeft(94));
    bar.setBounds(runBottom.reduced(6, 2));
    log.setBounds(bottom.removeFromLeft(bottom.getWidth() / 2).reduced(2));
    report.setBounds(bottom.reduced(2));
}

} // namespace sfim
