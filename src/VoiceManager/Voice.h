#pragma once
#include "DSP/HammerModel.h"
#include "DSP/CoupledStrings.h"
#include "DSP/PartialKernel.h"
#include "Profiles/InstrumentProfile.h"
#include "SynthesisEngine/Parameters.h"

namespace sfim {

struct NoteOnContext {
    double sampleRate = 48000;
    const InstrumentProfile* profile = nullptr;
    const Parameters* params = nullptr;
    float velocity = 0.7f;   ///< after the velocity curve
    const HammerTable* hammer = nullptr;
    bool soft = false;       ///< una corda
    int maxLanes = kMaxLanes;
};

/** One sounding key: a resonator bank plus damper state. All storage is inline. */
class Voice {
public:
    enum class State { Idle, Held, Sustained, Released, Stolen };

    void start(const NoteOnContext&, const NoteModel&);
    /** 0 = damper fully lifted, 1 = fully down. */
    void setDamping(float amount);
    void setBend(double ratio);
    void setControllerGain(float gain);
    void steal();
    void kill() { state = State::Idle; lanes = 0; phaseCorrectionCounter = 0; phaseSamplesSinceCorrection = 0;
                  bridgePort_ = -1; bridgeSourceImpedance_ = bridgeVelocityScale_ = 0.0; }
    /** Adds up to kChunk samples into left/right. Optional bridge buffers receive
        Zs * Vfree and the direct stereo contribution to be replaced by the loaded port response. */
    void render(KernelFn kernel, double* left, double* right, int n,
                double* bridgeForceNumerator = nullptr,
                double* bridgeRemoveLeft = nullptr,
                double* bridgeRemoveRight = nullptr);

    bool active() const { return state != State::Idle; }
    int bridgePort() const { return bridgePort_; }
    double bridgeSourceImpedance() const { return bridgeSourceImpedance_; }
    float level() const { return lastLevel; }

    State state = State::Idle;
    int note = -1;
    int channel = 1; ///< MIDI source channel (1..16), used for channel-correct note-off/re-strike.
    int lowestUndamped = 90;
    bool hammered = true;
    MechanicalModel mechanical{}; ///< profile snapshot; note-off remains correct after Program Change
    uint64_t age = 0;
    bool keyDown = false, sostenutoHeld = false;
    bool restruck = false; ///< tail of a key that has been struck again

private:
    void updateDecays();
    void advanceDamper(int samples);
    PartialState bank{};
    // Frequency and absolute phase are double precision. The AVX2 kernel still
    // rotates float phasors, which are periodically re-anchored to this state.
    double baseOmega[kMaxLanes]{}, stepOmega[kMaxLanes]{}, phase[kMaxLanes]{};
    float base1[kMaxLanes]{}, base2[kMaxLanes]{}, base3[kMaxLanes]{}, releaseRate[kMaxLanes]{};
    int lanes = 0;
    int phaseCorrectionCounter = 0;
    int phaseSamplesSinceCorrection = 0;
    float damping = 0, dampingTarget = 0, lastLevel = 0;
    double voiceSampleRate = 48000.0;
    double bendRatio = 1.0;
    float gain = 1, attackGain = 0, attackStep = 1, stealStep = 0;
    float controllerGain = 1, smoothedControllerGain = 1;
    // A recurrence oscillator gives bowed/ensemble/pad patches deterministic,
    // low-cost pressure movement without per-sample trigonometric calls.
    float modulationDepth = 0.0f, modSin = 0.0f, modCos = 1.0f;
    float modSinStep = 0.0f, modCosStep = 1.0f;
    int bridgePort_ = -1;
    double bridgeSourceImpedance_ = 0.0; ///< Ns/m, from measured tension and linear density
    double bridgeVelocityScale_ = 0.0;   ///< m/s per full-scale synth sample, calibrated at this bridge port
};

} // namespace sfim
