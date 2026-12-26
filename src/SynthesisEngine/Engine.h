#pragma once
#include "Core/RealtimePool.h"
#include "DSP/ModalBank.h"
#include "DSP/BridgeMobilityBank.h"
#include "DSP/MultiPortBridgeBank.h"
#include "DSP/NoiseBursts.h"
#include "DSP/Waveguide.h"
#include "Effects/FdnReverb.h"
#include "MIDI/MidiEvent.h"
#include "VoiceManager/Voice.h"
#include <memory>

namespace sfim {

/**
    Instrument-independent synthesis engine. All sound is computed from the
    numeric InstrumentProfile; there is no sample or wavetable storage.

    Threading: prepare()/release() from a non-realtime thread while process() is
    not running. setProfile()/collectGarbage() from one control thread at any time.
    process() is realtime safe (no allocation, no lock, no I/O).
*/
class Engine {
public:
    static constexpr int kMaxVoices = 384;
    static constexpr int kFadeSlots = 32;
    static constexpr int kTailsPerKey = 4;
    static constexpr float kRestrikeDamping = 0.12f;
    static constexpr int kMaxWorkers = 15;

    Engine();
    ~Engine();

    struct Options {
        double sampleRate = 48000;
        int workerThreads = -1;   ///< -1 = automatic, 0 = single threaded
        bool allowAvx2 = true;
        int parallelThreshold = 24; ///< minimum active voices before using workers
    };
    void prepare(const Options&);
    void release();

    void setProfile(std::unique_ptr<InstrumentProfile> profile);
    void collectGarbage();
    void setPolyphony(int voices);
    /** Message-thread request. Applied at the next process block without locking or allocation. */
    void setProgramForChannel(int channel, int program);
    /** Per-channel user profile; ownership is transferred and adopted by the audio thread. */
    bool setChannelProfile(int channel, std::unique_ptr<InstrumentProfile> profile);
    struct ChannelMix { float volume = 1.0f, pan = 0.5f, reverb = 1.0f; };
    void setChannelMix(int channel, float volume, float pan, float reverb);
    ChannelMix channelMix(int channel) const;
    int polyphony() const { return limit.load(); }
    Parameters& parameters() { return params; }
    void setMidiChannel(int channel) { midiChannel.store(std::clamp(channel, 0, 16)); } ///< 0 = omni, 1..16
    int programForChannel(int channel) const {
        // -1 means the channel currently uses the user-loaded profile, not a GM program.
        if (channel < 1 || channel > 16) return -1;
        const size_t index = size_t(channel - 1);
        const int requested = requestedProgram[index].load(std::memory_order_relaxed);
        return requested >= 0 ? requested : selectedProgram[index].load(std::memory_order_relaxed);
    }
    int profileForChannel(int channel) const {
        // 0..127 are GM-inspired profiles; 128 is a user-assigned profile.
        return (channel >= 1 && channel <= 16) ? selectedProfile[size_t(channel - 1)].load(std::memory_order_relaxed) : -1;
    }

    void process(double* left, double* right, int numSamples, const MidiEvent* events, int numEvents);
    void panic() { panicFlag.store(true); }

    int activeVoices() const { return activeCount.load(); }
    float peakLeft() const { return meterL.load(); }
    float peakRight() const { return meterR.load(); }
    bool usingAvx2() const { return avx2; }
    int workers() const { return pool.size(); }
    /** Preallocated real-time worker/merge scratch in bytes; excludes voices and DSP state. */
    std::size_t realtimeWorkspaceBytes() const {
        return buses ? (std::size_t(pool.size()) + 2u) * sizeof(Bus) : 0u;
    }

private:
    static constexpr int kBuiltInProfiles = 128;
    static constexpr int kCustomProfileSlot = 128;
    struct Bus {
        alignas(32) double l[16][kChunk];
        alignas(32) double r[16][kChunk];
        // Optional calibrated bidirectional bridge sources. Each voice adds
        // Zs * Vfree at its mapped port; direct stereo is removed only after a
        // successful terminated solve, then replaced by the loaded port output.
        alignas(32) double bridgeForceNumerator[16][kMaxCoupledBridgePorts][kChunk];
        alignas(32) double bridgeRemoveLeft[16][kChunk];
        alignas(32) double bridgeRemoveRight[16][kChunk];
        uint32_t block = 0;
    };

    void adoptProfile();
    void adoptChannelProfiles();
    int resolveProgram(int bankMsb, int bankLsb, int program) const;
    void selectProgram(int channel, int program);
    void handle(const MidiEvent&);
    void noteOn(int note, int velocity, int channel);
    void noteOff(int note, int channel);
    void refreshDampers();
    void allNotesOff(int channel = 0); ///< channel 0 releases every MIDI channel.
    void enforcePolyphony();
    static double stealScore(const Voice&);
    void renderChunk(double* l, double* r, int n);
    void configureCoupledBridge(size_t channel, const InstrumentProfile* profile);
    static void renderJob(void* self, int item, int worker);

    Parameters params;
    std::unique_ptr<Voice[]> voices;
    std::array<int, kMaxVoices + kFadeSlots> activeList{};
    std::atomic<InstrumentProfile*> pending{nullptr}, retired{nullptr};
    InstrumentProfile* current = nullptr;
    bool currentOwned = false;
    std::array<InstrumentProfile*, 16> channelProfiles{}; // audio-thread owned after prepare
    std::array<bool, 16> channelProfileOwned{}; // audio-thread only
    std::array<std::atomic<InstrumentProfile*>, 16> pendingChannelProfiles{};
    std::array<std::atomic<InstrumentProfile*>, 16> retiredChannelProfiles{};
    std::array<std::atomic<int>, 16> requestedProgram{};
    std::array<int, 16> deferredProgram{}; // audio-thread only; used while a retired profile is awaiting collection
    NoteModel scratch;
    const HammerTable* hammer = nullptr;
    NoiseBursts noise;
    std::array<ModalBank, 16> body{};
    std::array<BridgeMobilityBank, 16> bridgeMobility{};
    std::array<MultiPortBridgeBank, 16> coupledBridgeBank{};
    std::array<SympatheticBank, 16> sympathetic{};
    std::array<FdnReverb, 16> reverb{};
    DcBlocker dcL, dcR;
    RealtimePool pool;
    // Worker buses are sized during prepare(): caller + actual workers + one aggregate bus.
    std::unique_ptr<Bus[]> buses;
    int aggregateWorkerIndex = 1;
    KernelFn kernel = renderPartialsScalar;
    double sampleRate = 48000;
    int jobSamples = 0, parallelThreshold = 24, maxLanes = kMaxLanes;
    uint32_t blockId = 0;
    uint64_t noteCounter = 0;
    std::array<std::array<unsigned, 128>, 16> roundRobin{};
    struct ChannelState {
        float sustain = 0;
        float bendSemitones = 0;
        float bendRange = 2;
        float expression = 1;
        float volumeCc = 1;
        float modWheel = 0;
        double modPhase = 0;
        bool soft = false;
        bool sostenutoDown = false;
        int rpnMsb = 127;
        int rpnLsb = 127;
        int bankMsb = 0;
        int bankLsb = 0;
        float pan = 0.5f;
        float reverbSend = 1.0f;
        float mixerVolume = 1.0f;
        float mixerPan = 0.5f;
        float mixerReverb = 1.0f;

        float gain() const { return volumeCc * expression * mixerVolume; }
    };
    std::array<ChannelState, 16> channelState{};
    std::array<std::atomic<int>, 16> selectedProgram{};
    std::array<std::atomic<int>, 16> selectedProfile{};
    std::array<std::atomic<float>, 16> mixerVolume{};
    std::array<std::atomic<float>, 16> mixerPan{};
    std::array<std::atomic<float>, 16> mixerReverb{};
    float smoothedGain = 1;
    bool avx2 = false;
    int activeChannel = 0;
    std::atomic<int> limit{128}, activeCount{0}, midiChannel{0};
    std::atomic<float> meterL{0}, meterR{0};
    std::atomic<bool> panicFlag{false};
};

} // namespace sfim
