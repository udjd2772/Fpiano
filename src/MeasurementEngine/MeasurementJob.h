#pragma once
#include "MeasurementEngine/Analyzer.h"
#include "MeasurementEngine/InstrumentDataset.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <thread>

namespace sfim {

/** Snapshot of a running or finished measurement, for progress displays. */
struct MeasurementStatus {
    enum class Stage { Idle, Measuring, Assembling, Completed, Failed, Cancelled };
    struct Worker {
        std::string file;        ///< empty when the thread is waiting
        std::string step;        ///< "decoding", "analysing note", ...
        double seconds = 0;      ///< time spent on the current file
    };
    Stage stage = Stage::Idle;
    size_t total = 0, done = 0, succeeded = 0, failed = 0; ///< of the current batch
    double elapsedSeconds = 0;       ///< excluding pauses
    double remainingSeconds = -1;    ///< -1 while unknown
    bool paused = false, cancelling = false;
    std::string assemblyStep;
    std::vector<Worker> workers;
};

/** Background, multithreaded library measurement with pause, cancel and retry. */
class MeasurementJob {
public:
    ~MeasurementJob() { cancel(); wait(); }

    bool start(std::vector<SampleRef> samples, AnalysisSettings settings, std::string profileName,
               AudioLoader loader = loadAudioFile);
    /** Re-measures only the samples that failed. */
    bool retryFailed();
    void pause(bool shouldPause);
    bool isPaused() const { return paused.load(); }
    void cancel();
    void wait();

    bool isRunning() const { return running.load(); }
    float progress() const { return total ? float(done.load()) / float(total) : 0.0f; }
    int failedCount() const;
    /** Lines added since the previous takeLog() call. */
    std::vector<std::string> takeLog();
    /** The complete log from line `first` on; nothing is dropped or shortened. */
    std::vector<std::string> logLines(size_t first) const;
    /** Also writes every line, time-stamped, to this file (appending). Earlier lines are written first. */
    bool setLogFile(const std::string& utf8Path, std::string& error);
    std::string logFilePath() const;
    /** Adds a line to the log; safe from any thread. */
    void note(const std::string& message) { log(message); }
    MeasurementStatus status() const;
    enum class FileState : unsigned char { None, Waiting, Running, Done, Failed };
    /** State of entry `index` of the list passed to start(). None when path/offset no longer match that entry.
        Call from the thread that calls start(). */
    FileState fileState(size_t index, const std::string& path, long long offset) const;
    /** Valid after completion: returns false if no note could be measured. */
    bool result(InstrumentProfile&) const;
    std::vector<NoteReport> reports() const;
    std::string qualityReport() const;
    /** Snapshot measured source provenance and metrics; PCM is not copied. */
    InstrumentDataset dataset() const;
    bool saveDataset(const std::string& utf8Path, std::string& error) const;

private:
    void launch(std::vector<size_t> todo);
    void worker(size_t slot);
    void assemble();
    void log(const std::string&);

    std::vector<SampleRef> samples;
    AnalysisSettings settings;
    std::string name;
    AudioLoader loader;

    mutable std::mutex mutex;
    std::condition_variable cv;
    std::vector<size_t> queue, failed;
    std::vector<SampleAnalysis> measured;
    std::vector<NoiseMeasurement> releases, pedals;
    std::vector<MeasuredNoiseRecord> noiseRecords;
    std::vector<std::string> qualityWarnings;
    InstrumentProfile profile;
    bool haveProfile = false;
    size_t next = 0, total = 0;
    std::atomic<size_t> done{0};
    std::atomic<int> alive{0};
    std::atomic<bool> running{false}, cancelled{false}, paused{false};

    // Log and progress have their own lock so the UI stays responsive while `mutex` is held by assemble().
    using Clock = std::chrono::steady_clock;
    struct Slot { std::string file, step; Clock::time_point since; };
    void step(size_t slot, const std::string& file, const char* what);
    void setFileState(size_t index, FileState);
    void assemblyStep(const std::string&);
    void finish(MeasurementStatus::Stage);
    double elapsedLocked() const;
    mutable std::mutex statusMutex;
    std::vector<std::string> history;
    size_t taken = 0;
    std::ofstream logFile;
    std::string logPath;
    std::vector<Slot> slots;
    std::vector<FileState> fileStates;
    MeasurementStatus::Stage stage = MeasurementStatus::Stage::Idle;
    std::string assembling;
    size_t succeededCount = 0, failedInBatch = 0;
    Clock::time_point started, pausedSince, finished;
    Clock::duration pausedTotal{};
    std::vector<std::thread> threads;
};

} // namespace sfim
