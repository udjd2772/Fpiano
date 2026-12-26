#include "SynthesisEngine/Engine.h"

namespace sfim {

namespace {
std::array<InstrumentProfile, 128>& gmProfileBank() {
    static std::array<InstrumentProfile, 128> bank = [] {
        std::array<InstrumentProfile, 128> profiles{};
        for (int program = 0; program < 128; ++program)
            profiles[static_cast<size_t>(program)] = makeGmInstrument(program);
        return profiles;
    }();
    return bank;
}
} // namespace

Engine::Engine() : voices(new Voice[kMaxVoices + kFadeSlots]) {
    current = &gmProfileBank()[0];
    channelProfiles.fill(current);
    channelProfileOwned.fill(false);
    deferredProgram.fill(-1);
    for (size_t ch = 0; ch < 16; ++ch) {
        selectedProgram[ch].store(0, std::memory_order_relaxed);
        selectedProfile[ch].store(0, std::memory_order_relaxed);
        requestedProgram[ch].store(-1, std::memory_order_relaxed);
        pendingChannelProfiles[ch].store(nullptr, std::memory_order_relaxed);
        retiredChannelProfiles[ch].store(nullptr, std::memory_order_relaxed);
        mixerVolume[ch].store(1.0f, std::memory_order_relaxed);
        mixerPan[ch].store(0.5f, std::memory_order_relaxed);
        mixerReverb[ch].store(1.0f, std::memory_order_relaxed);
    }
}

Engine::~Engine() {
    release();
    delete pending.exchange(nullptr);
    delete retired.exchange(nullptr);
    if (currentOwned) delete current;
    for (size_t ch = 0; ch < 16; ++ch) {
        delete pendingChannelProfiles[ch].exchange(nullptr);
        delete retiredChannelProfiles[ch].exchange(nullptr);
        if (channelProfileOwned[ch]) delete channelProfiles[ch];
    }
}

void Engine::prepare(const Options& o) {
    release();
    sampleRate = std::isfinite(o.sampleRate) ? std::clamp(o.sampleRate, 8000.0, 384000.0) : 48000.0;
    int w = o.workerThreads;
    if (w < 0) w = std::max(0, static_cast<int>(std::thread::hardware_concurrency()) / 2 - 1);
    pool.start(std::min(w, kMaxWorkers));
    // Bus storage is large (per-channel stereo plus coupled-bridge source scratch).
    // Allocate only for the caller, actual persistent workers, and one merge bus.
    aggregateWorkerIndex = pool.size() + 1;
    buses = std::make_unique<Bus[]>(size_t(pool.size()) + 2);
    parallelThreshold = std::clamp(o.parallelThreshold, 1, kMaxVoices + kFadeSlots);
    kernel = selectKernel(o.allowAvx2);
    avx2 = kernel != renderPartialsScalar;
    hammer = &HammerTable::get();
    noise.prepare(sampleRate);
    for (size_t ch = 0; ch < 16; ++ch) {
        sympathetic[ch].prepare(sampleRate);
        reverb[ch].prepare(sampleRate);
        const auto* profile = channelProfiles[ch] ? channelProfiles[ch] : current;
        body[ch].configure(profile->body, sampleRate);
        bridgeMobility[ch].configure(profile->bridge, sampleRate);
        configureCoupledBridge(ch, profile);
        reverb[ch].set(profile->space.reverbT60, profile->space.reverbDamping);
    }
    dcL.prepare(sampleRate);
    dcR.prepare(sampleRate);
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) voices[i].kill();
    for (auto& channel : channelState) channel = ChannelState{};
    activeChannel = midiChannel.load(std::memory_order_relaxed);
    smoothedGain = float(dbToGain(params.get(Param::MasterVolume)));
}

void Engine::configureCoupledBridge(size_t channel, const InstrumentProfile* profile) {
    if (channel >= coupledBridgeBank.size()) return;
    if (profile) coupledBridgeBank[channel].configure(profile->coupledBridge, sampleRate);
    else coupledBridgeBank[channel].clear();
}

void Engine::release() { pool.stop(); buses.reset(); aggregateWorkerIndex = 1; }

void Engine::setProfile(std::unique_ptr<InstrumentProfile> profile) {
    if (!profile) return;
    std::string error;
    if (!profile->validate(error)) return;
    profile->sortNotes();
    delete pending.exchange(profile.release());
    // A global profile request supersedes earlier per-channel GUI requests.
    for (size_t ch = 0; ch < 16; ++ch) {
        requestedProgram[ch].store(-1, std::memory_order_relaxed);
        delete pendingChannelProfiles[ch].exchange(nullptr, std::memory_order_acq_rel);
    }
    collectGarbage();
}

bool Engine::setChannelProfile(int channel, std::unique_ptr<InstrumentProfile> profile) {
    if (channel < 1 || channel > 16 || !profile) return false;
    std::string error;
    if (!profile->validate(error)) return false;
    profile->sortNotes();
    const size_t index = size_t(channel - 1);
    delete pendingChannelProfiles[index].exchange(profile.release(), std::memory_order_acq_rel);
    // Last control-thread request wins when a program and custom patch are queued
    // before the next audio block.
    requestedProgram[index].store(-1, std::memory_order_relaxed);
    selectedProgram[index].store(-1, std::memory_order_relaxed);
    selectedProfile[index].store(kCustomProfileSlot, std::memory_order_relaxed);
    return true;
}

void Engine::setProgramForChannel(int channel, int program) {
    if (channel < 1 || channel > 16) return;
    const size_t index = size_t(channel - 1);
    const int target = std::clamp(program, 0, 127);
    selectedProgram[index].store(target, std::memory_order_relaxed);
    selectedProfile[index].store(target, std::memory_order_relaxed);
    requestedProgram[index].store(target, std::memory_order_release);
}

void Engine::setChannelMix(int channel, float volume, float pan, float reverb) {
    if (channel < 1 || channel > 16) return;
    const size_t index = size_t(channel - 1);
    mixerVolume[index].store(std::clamp(std::isfinite(volume) ? volume : 1.0f, 0.0f, 1.5f), std::memory_order_relaxed);
    mixerPan[index].store(std::clamp(std::isfinite(pan) ? pan : 0.5f, 0.0f, 1.0f), std::memory_order_relaxed);
    mixerReverb[index].store(std::clamp(std::isfinite(reverb) ? reverb : 1.0f, 0.0f, 1.0f), std::memory_order_relaxed);
}

Engine::ChannelMix Engine::channelMix(int channel) const {
    if (channel < 1 || channel > 16) return {};
    const size_t index = size_t(channel - 1);
    return {mixerVolume[index].load(std::memory_order_relaxed),
            mixerPan[index].load(std::memory_order_relaxed),
            mixerReverb[index].load(std::memory_order_relaxed)};
}

void Engine::collectGarbage() {
    delete retired.exchange(nullptr, std::memory_order_acq_rel);
    for (size_t ch = 0; ch < 16; ++ch)
        delete retiredChannelProfiles[ch].exchange(nullptr, std::memory_order_acq_rel);
}


void Engine::setPolyphony(int v) { limit.store(std::clamp(v, 1, kMaxVoices)); }

void Engine::adoptProfile() {
    // Do not replace any profile while the message thread still owns a retired
    // snapshot. Collection is performed by the non-realtime timer.
    if (pending.load(std::memory_order_relaxed) == nullptr || (currentOwned && retired.load() != nullptr)) return;
    for (size_t ch = 0; ch < 16; ++ch)
        if (channelProfileOwned[ch] && retiredChannelProfiles[ch].load(std::memory_order_acquire) != nullptr) return;

    InstrumentProfile* next = pending.exchange(nullptr, std::memory_order_acq_rel);
    if (!next) return;
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) voices[i].kill();
    if (currentOwned) retired.store(current, std::memory_order_release);
    current = next;
    currentOwned = true;
    for (size_t ch = 0; ch < 16; ++ch) {
        if (channelProfileOwned[ch]) {
            retiredChannelProfiles[ch].store(channelProfiles[ch], std::memory_order_release);
            channelProfileOwned[ch] = false;
        }
        channelProfiles[ch] = current;
        selectedProfile[ch].store(kCustomProfileSlot, std::memory_order_relaxed);
        selectedProgram[ch].store(-1, std::memory_order_relaxed);
        channelState[ch] = ChannelState{};
        body[ch].configure(current->body, sampleRate);
        bridgeMobility[ch].configure(current->bridge, sampleRate);
        configureCoupledBridge(ch, current);
        reverb[ch].set(current->space.reverbT60, current->space.reverbDamping);
        reverb[ch].clear();
        sympathetic[ch].clear();
    }
    noise.clear();
}

void Engine::adoptChannelProfiles() {
    for (size_t ch = 0; ch < 16; ++ch) {
        if (retiredChannelProfiles[ch].load(std::memory_order_acquire) != nullptr) continue;
        InstrumentProfile* next = pendingChannelProfiles[ch].exchange(nullptr, std::memory_order_acq_rel);
        if (!next) continue;
        // A newly adopted custom patch is newer than any deferred Program Change.
        deferredProgram[ch] = -1;
        if (channelProfileOwned[ch])
            retiredChannelProfiles[ch].store(channelProfiles[ch], std::memory_order_release);
        channelProfiles[ch] = next;
        channelProfileOwned[ch] = true;
        selectedProgram[ch].store(-1, std::memory_order_relaxed);
        selectedProfile[ch].store(kCustomProfileSlot, std::memory_order_relaxed);
        body[ch].configure(next->body, sampleRate);
        bridgeMobility[ch].configure(next->bridge, sampleRate);
        configureCoupledBridge(ch, next);
        reverb[ch].set(next->space.reverbT60, next->space.reverbDamping);
        reverb[ch].clear();
        sympathetic[ch].clear();
        refreshDampers();
    }
}

int Engine::resolveProgram(int bankMsb, int bankLsb, int program) const {
    // The first GM bank is implemented with 128 procedural GM-inspired patches.
    // Other banks safely fall back to program zero until variation banks exist.
    if (bankMsb != 0 || bankLsb != 0) return 0;
    return std::clamp(program, 0, 127);
}

void Engine::selectProgram(int channel, int program) {
    if (channel < 1 || channel > 16) return;
    const size_t index = size_t(channel - 1);
    auto& state = channelState[index];
    if (channelProfileOwned[index]) {
        if (retiredChannelProfiles[index].load(std::memory_order_acquire) != nullptr) {
            deferredProgram[index] = program;
            return;
        }
        retiredChannelProfiles[index].store(channelProfiles[index], std::memory_order_release);
        channelProfileOwned[index] = false;
    }
    const int slot = resolveProgram(state.bankMsb, state.bankLsb, program);
    channelProfiles[index] = &gmProfileBank()[size_t(slot)];
    selectedProgram[index].store(slot, std::memory_order_relaxed);
    selectedProfile[index].store(slot, std::memory_order_relaxed);
    deferredProgram[index] = -1;
    const auto& profile = *channelProfiles[index];
    body[index].configure(profile.body, sampleRate);
    bridgeMobility[index].configure(profile.bridge, sampleRate);
    configureCoupledBridge(index, &profile);
    reverb[index].set(profile.space.reverbT60, profile.space.reverbDamping);
    sympathetic[index].clear();
    refreshDampers();
}

void Engine::noteOn(int note, int velocity, int channel) {
    if (channel < 1 || channel > 16) return;
    const auto* profile = channelProfiles[size_t(channel - 1)];
    if (!profile) return;
    const float curve = params.get(Param::Velocity);
    const float vel = std::pow(velocity / 127.0f, std::pow(3.0f, 0.5f - curve));
    profile->build(note, vel, roundRobin[size_t(channel - 1)][size_t(note)]++, scratch);
    if (scratch.partialCount == 0) return;

    // Re-strike: the hammer partly damps the previous vibration, whose tail keeps
    // ringing as its own voice (at most kTailsPerKey per key).
    int tails = 0, oldestTail = -1;
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) {
        Voice& v = voices[i];
        if (!v.active() || v.note != note || v.channel != channel || v.state == Voice::State::Stolen) continue;
        v.keyDown = false;
        v.sostenutoHeld = false;
        v.restruck = true;
        const auto& controls = channelState[size_t(channel - 1)];
        v.setDamping(std::max(controls.sustain >= 0.75f ? kRestrikeDamping : 1.0f, kRestrikeDamping));
        v.state = Voice::State::Released;
        ++tails;
        if (oldestTail < 0 || v.age < voices[oldestTail].age) oldestTail = i;
    }
    if (tails > kTailsPerKey) voices[oldestTail].steal();

    const int poly = limit.load();
    int count = 0, freeSlot = -1, victim = -1;
    double victimScore = 1.0e300;
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) {
        Voice& v = voices[i];
        if (!v.active()) { if (freeSlot < 0) freeSlot = i; continue; }
        if (v.state == Voice::State::Stolen) continue;
        ++count;
        const double score = stealScore(v);
        if (score < victimScore) { victimScore = score; victim = i; }
    }
    if (count >= poly && victim >= 0) voices[victim].steal();
    if (freeSlot < 0) { // every fade slot busy: reuse the quietest stolen voice
        float quietest = 1.0e30f;
        for (int i = 0; i < kMaxVoices + kFadeSlots; ++i)
            if (voices[i].state == Voice::State::Stolen && voices[i].level() < quietest) {
                quietest = voices[i].level(); freeSlot = i;
            }
    }
    if (freeSlot < 0) return;

    NoteOnContext ctx;
    ctx.sampleRate = sampleRate;
    ctx.profile = profile;
    ctx.params = &params;
    ctx.velocity = vel;
    const auto& controls = channelState[size_t(channel - 1)];
    ctx.soft = controls.soft;
    ctx.maxLanes = maxLanes;
    ctx.hammer = hammer;
    Voice& v = voices[freeSlot];
    v.start(ctx, scratch);
    v.channel = channel;
    v.age = ++noteCounter;
    v.setBend(std::pow(2.0, controls.bendSemitones / 12.0));
    v.setControllerGain(controls.gain());

    const double pan = std::clamp(0.5 + (note - 64) / 160.0, 0.15, 0.85);
    const double hammerAmt = params.get(Param::HammerNoise)
                             * std::pow(std::max(0.02f, vel) / std::max(0.02f, scratch.velocity), 1.3);
    for (size_t b = 0; b < kNoiseBands; ++b)
        noise.trigger(kNoiseBandHz[b], 1.4, scratch.noiseAmp[b] * hammerAmt, scratch.noiseT60, pan, channel);
    // Family-specific attack exciter: pick, mallet, breath, reed and brass
    // transients all share the fixed, allocation-free resonant-noise pool.
    const auto& ex = profile->exciter;
    if (ex.transientAmp > 1.0e-6f)
        noise.trigger(ex.transientHz, ex.transientQ,
                      ex.transientAmp * std::sqrt(std::max(0.02f, vel)) * params.get(Param::HammerNoise),
                      ex.transientT60, pan, channel);
    const auto& m = profile->mechanical;
    noise.trigger(m.thumpHz, 2.0, m.thumpAmp * vel * params.get(Param::MechanicalNoise), m.thumpT60, pan, channel);
    sympathetic[size_t(channel - 1)].setDamper(note, true);
}

void Engine::enforcePolyphony() {
    const int poly = limit.load();
    int count = 0;
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i)
        count += voices[i].active() && voices[i].state != Voice::State::Stolen ? 1 : 0;
    for (; count > poly; --count) {
        int victim = -1;
        double best = 1.0e300;
        for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) {
            const Voice& v = voices[i];
            if (!v.active() || v.state == Voice::State::Stolen) continue;
            const double score = stealScore(v);
            if (score < best) { best = score; victim = i; }
        }
        if (victim < 0) return;
        voices[victim].steal();
    }
}

double Engine::stealScore(const Voice& v) {
    return (v.keyDown ? 1.0e6 : (v.state == Voice::State::Sustained ? 1.0e3 : 0.0))
           + v.level() * 100.0 + double(v.age) * 1.0e-9;
}

void Engine::noteOff(int note, int channel) {
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) {
        Voice& v = voices[i];
        if (!v.active() || v.note != note || v.channel != channel || !v.keyDown) continue;
        v.keyDown = false;
        const auto& m = v.mechanical;
        noise.trigger(m.keyOffHz, 1.5, m.keyOffAmp * params.get(Param::MechanicalNoise), m.keyOffT60,
                      std::clamp(0.5 + (note - 64) / 160.0, 0.15, 0.85), channel);
    }
    refreshDampers();
}

void Engine::refreshDampers() {
    bool lifted[16][128]{};
    bool anyPedalLifted[16]{};
    for (size_t ch = 0; ch < 16; ++ch) {
        const auto& controls = channelState[ch];
        const float pedalDamping = std::clamp((0.75f - controls.sustain) / 0.6f, 0.0f, 1.0f);
        anyPedalLifted[ch] = pedalDamping < 0.5f;
    }
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) {
        Voice& v = voices[i];
        if (!v.active() || v.state == Voice::State::Stolen) continue;
        const size_t ch = size_t(std::clamp(v.channel, 1, 16) - 1);
        const auto& controls = channelState[ch];
        const float pedalDamping = std::clamp((0.75f - controls.sustain) / 0.6f, 0.0f, 1.0f);
        float d = 0;
        if (!v.keyDown && !v.sostenutoHeld && v.note < v.lowestUndamped) d = pedalDamping;
        if (v.restruck) d = std::max(d, kRestrikeDamping);
        v.setDamping(d);
        v.state = v.keyDown ? Voice::State::Held : (d < 0.5f ? Voice::State::Sustained : Voice::State::Released);
        if (v.keyDown || v.sostenutoHeld) lifted[ch][v.note] = true;
    }
    for (size_t ch = 0; ch < 16; ++ch) {
        const auto* profile = channelProfiles[ch];
        if (!profile) continue;
        for (int k = SympatheticBank::kLow; k < SympatheticBank::kLow + SympatheticBank::kCount; ++k)
            sympathetic[ch].setDamper(k, profile->hammered &&
                                          (lifted[ch][k] || anyPedalLifted[ch] || k >= profile->lowestUndamped));
    }
}

void Engine::allNotesOff(int channel) {
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) {
        Voice& voice = voices[i];
        if (channel != 0 && voice.channel != channel) continue;
        voice.keyDown = false;
        voice.sostenutoHeld = false;
    }
    refreshDampers(); // the sustain pedal still holds released notes
}

void Engine::handle(const MidiEvent& e) {
    const int type = e.status & 0xF0, channel = (e.status & 0x0F) + 1;
    const int wanted = midiChannel.load(std::memory_order_relaxed);
    if (wanted != 0 && channel != wanted) return;
    auto& controls = channelState[size_t(channel - 1)];
    const int d1 = e.data1 & 127, d2 = e.data2 & 127;
    if (type == 0x90 && d2 > 0) noteOn(d1, d2, channel);
    else if (type == 0x80 || type == 0x90) noteOff(d1, channel);
    else if (type == 0xC0) selectProgram(channel, d1);
    else if (type == 0xE0) controls.bendSemitones = float(((d1 | (d2 << 7)) - 8192) / 8192.0 * controls.bendRange);
    else if (type == 0xB0) {
        switch (d1) {
            case 0: controls.bankMsb = d2; break;
            case 1: controls.modWheel = d2 / 127.0f; break;
            case 10: controls.pan = d2 / 127.0f; break;
            case 32: controls.bankLsb = d2; break;
            case 7: {
                const float value = d2 / 127.0f;
                controls.volumeCc = value * value * 1.61f;
                break;
            }
            case 11: {
                const float value = d2 / 127.0f;
                controls.expression = value * value;
                break;
            }
            case 64: {
                const float v = d2 / 127.0f;
                const auto* profile = channelProfiles[size_t(channel - 1)];
                if (profile && (v >= 0.5f) != (controls.sustain >= 0.5f)) {
                    const auto& m = profile->mechanical;
                    noise.trigger(m.pedalHz, 1.0, m.pedalAmp * params.get(Param::PedalNoise) * (v >= 0.5f ? 1.0 : 0.6), m.pedalT60, 0.45, channel);
                }
                controls.sustain = v;
                refreshDampers();
                break;
            }
            case 66: {
                const bool pressed = d2 >= 64;
                if (pressed != controls.sostenutoDown) { // capture this channel's held keys only on pedal press
                    controls.sostenutoDown = pressed;
                    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) {
                        Voice& v = voices[i];
                        if (v.active() && v.channel == channel)
                            v.sostenutoHeld = pressed && v.keyDown;
                    }
                    refreshDampers();
                }
                break;
            }
            case 67: controls.soft = d2 >= 64; break;
            case 91: controls.reverbSend = d2 / 127.0f; break;
            case 101: controls.rpnMsb = d2; break;
            case 100: controls.rpnLsb = d2; break;
            case 6: if (controls.rpnMsb == 0 && controls.rpnLsb == 0) controls.bendRange = float(std::min(d2, 48)); break; // RPN 0
            case 120:
                // All Sound Off is channel-scoped, including that channel's effect tails.
                for (int i = 0; i < kMaxVoices + kFadeSlots; ++i)
                    if (voices[i].active() && voices[i].channel == channel) voices[i].kill();
                noise.clearChannel(channel);
                sympathetic[size_t(channel - 1)].clear();
                reverb[size_t(channel - 1)].clear();
                body[size_t(channel - 1)].clear();
                bridgeMobility[size_t(channel - 1)].reset();
                coupledBridgeBank[size_t(channel - 1)].reset();
                refreshDampers();
                break;
            case 121: {
                // Reset channel controllers without releasing physically held keys.
                controls.sustain = 0;
                controls.bendSemitones = 0;
                controls.bendRange = 2;
                controls.expression = 1;
                controls.volumeCc = 1;
                controls.modWheel = 0;
                controls.soft = false;
                controls.sostenutoDown = false;
                controls.pan = 0.5f;
                controls.reverbSend = 1.0f;
                controls.bankMsb = controls.bankLsb = 0;
                controls.rpnMsb = controls.rpnLsb = 127;
                for (int i = 0; i < kMaxVoices + kFadeSlots; ++i)
                    if (voices[i].active() && voices[i].channel == channel) voices[i].sostenutoHeld = false;
                refreshDampers();
                break;
            }
            case 123: allNotesOff(channel); break;
            default: break;
        }
    }
}

void Engine::renderJob(void* self, int item, int worker) {
    auto& e = *static_cast<Engine*>(self);
    Bus& bus = e.buses[size_t(worker)];
    if (bus.block != e.blockId) {
        for (int ch = 0; ch < 16; ++ch) {
            std::fill_n(bus.l[ch], e.jobSamples, 0.0);
            std::fill_n(bus.r[ch], e.jobSamples, 0.0);
            std::fill_n(bus.bridgeRemoveLeft[ch], e.jobSamples, 0.0);
            std::fill_n(bus.bridgeRemoveRight[ch], e.jobSamples, 0.0);
            for (int port = 0; port < kMaxCoupledBridgePorts; ++port)
                std::fill_n(bus.bridgeForceNumerator[ch][port], e.jobSamples, 0.0);
        }
        bus.block = e.blockId;
    }
    Voice& voice = e.voices[e.activeList[size_t(item)]];
    const size_t ch = size_t(std::clamp(voice.channel, 1, 16) - 1);
    const int port = voice.bridgePort();
    if (port >= 0 && port < kMaxCoupledBridgePorts) {
        voice.render(e.kernel, bus.l[ch], bus.r[ch], e.jobSamples,
                     bus.bridgeForceNumerator[ch][port],
                     bus.bridgeRemoveLeft[ch], bus.bridgeRemoveRight[ch]);
    } else {
        voice.render(e.kernel, bus.l[ch], bus.r[ch], e.jobSamples);
    }
}

void Engine::renderChunk(double* l, double* r, int n) {
    // Controller state is per MIDI channel, including modulation phase.
    for (auto& controls : channelState)
        controls.modPhase = std::fmod(controls.modPhase + kTwoPi * 5.5 * n / sampleRate, kTwoPi);

    int count = 0;
    std::array<std::array<double, kMaxCoupledBridgePorts>, 16> sourceImpedance{};
    for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) {
        Voice& voice = voices[i];
        if (!voice.active()) continue;
        const auto& controls = channelState[size_t(std::clamp(voice.channel, 1, 16) - 1)];
        const double depth = !voice.hammered ? 0.006 * controls.modWheel : 0.0;
        const double bend = std::pow(2.0, controls.bendSemitones / 12.0)
                            * (1.0 + depth * std::sin(controls.modPhase));
        voice.setBend(bend);
        voice.setControllerGain(controls.gain());
        const size_t ch = size_t(std::clamp(voice.channel, 1, 16) - 1);
        const int port = voice.bridgePort();
        if (port >= 0 && port < kMaxCoupledBridgePorts)
            sourceImpedance[ch][size_t(port)] += voice.bridgeSourceImpedance();
        activeList[size_t(count++)] = i;
    }

    const int target = limit.load();
    maxLanes = count > 256 ? 48 : (count > 128 ? 96 : (target > 256 ? 144 : kMaxLanes));
    ++blockId;
    jobSamples = n;
    Bus& aggregate = buses[size_t(aggregateWorkerIndex)];
    auto clearBus = [&](Bus& bus) {
        for (int ch = 0; ch < 16; ++ch) {
            std::fill_n(bus.l[ch], n, 0.0);
            std::fill_n(bus.r[ch], n, 0.0);
            std::fill_n(bus.bridgeRemoveLeft[ch], n, 0.0);
            std::fill_n(bus.bridgeRemoveRight[ch], n, 0.0);
            for (int port = 0; port < kMaxCoupledBridgePorts; ++port)
                std::fill_n(bus.bridgeForceNumerator[ch][port], n, 0.0);
        }
        bus.block = blockId;
    };
    clearBus(aggregate);

    if (pool.size() > 0 && count >= parallelThreshold && n >= 16) {
        pool.run(&Engine::renderJob, this, count);
        // Worker buses are private. Merge them into the reserved aggregate bus.
        // RealtimePool uses worker 0 on the caller and worker IDs 1..size() on
        // persistent threads. The aggregate bus has a separate reserved index.
        for (int worker = 0; worker <= pool.size(); ++worker) {
            const Bus& bus = buses[size_t(worker)];
            if (bus.block != blockId) continue;
            for (int ch = 0; ch < 16; ++ch) {
                for (int sample = 0; sample < n; ++sample) {
                    aggregate.l[ch][sample] += bus.l[ch][sample];
                    aggregate.r[ch][sample] += bus.r[ch][sample];
                    aggregate.bridgeRemoveLeft[ch][sample] += bus.bridgeRemoveLeft[ch][sample];
                    aggregate.bridgeRemoveRight[ch][sample] += bus.bridgeRemoveRight[ch][sample];
                    for (int port = 0; port < kMaxCoupledBridgePorts; ++port)
                        aggregate.bridgeForceNumerator[ch][port][sample] += bus.bridgeForceNumerator[ch][port][sample];
                }
            }
        }
    } else {
        // The reserved final bus is also the deterministic single-thread path.
        for (int i = 0; i < count; ++i) renderJob(this, i, aggregateWorkerIndex);
    }
    activeCount.store(count, std::memory_order_relaxed);

    double noiseL[16][kChunk]{};
    double noiseR[16][kChunk]{};
    std::array<double*, 16> noiseLeft{}, noiseRight{};
    for (size_t ch = 0; ch < 16; ++ch) {
        noiseLeft[ch] = noiseL[ch];
        noiseRight[ch] = noiseR[ch];
    }
    noise.process(noiseLeft, noiseRight, n);

    double sendL[16][kChunk]{};
    double sendR[16][kChunk]{};
    std::fill_n(l, n, 0.0);
    std::fill_n(r, n, 0.0);
    for (size_t ch = 0; ch < 16; ++ch) {
        const auto* profile = channelProfiles[ch];
        if (!profile) continue;
        double* channelL = aggregate.l[ch];
        double* channelR = aggregate.r[ch];
        bool coupledPlayback = false;
        const bool hadCoupledTail = coupledBridgeBank[ch].hasState();
        const auto& coupled = profile->coupledBridge;
        if (coupledBridgeBank[ch].configured() && coupled.portCount >= 2
            && coupled.ports.size() == size_t(coupled.portCount)) {
            std::array<double, kMaxCoupledBridgePorts> z{};
            bool hasMappedSource = false;
            for (int port = 0; port < coupled.portCount; ++port) {
                z[size_t(port)] = sourceImpedance[ch][size_t(port)];
                hasMappedSource = hasMappedSource || z[size_t(port)] > 0.0;
            }
            // Do not advance a configured but currently unused bridge. This is
            // important for mixed projects where only some MIDI channels have
            // measured string-to-port routes.
            if (hasMappedSource || hadCoupledTail) {
                std::array<std::array<double, kChunk>, kMaxCoupledBridgePorts> freeVelocity{};
                std::array<std::array<double, kChunk>, kMaxCoupledBridgePorts> loadedVelocity{};
                std::array<const double*, kMaxCoupledBridgePorts> input{};
                std::array<double*, kMaxCoupledBridgePorts> output{};
                for (int port = 0; port < coupled.portCount; ++port) {
                    input[size_t(port)] = freeVelocity[size_t(port)].data();
                    output[size_t(port)] = loadedVelocity[size_t(port)].data();
                    if (z[size_t(port)] > 0.0) {
                        const double invZ = 1.0 / z[size_t(port)];
                        for (int sample = 0; sample < n; ++sample)
                            freeVelocity[size_t(port)][size_t(sample)] =
                                aggregate.bridgeForceNumerator[ch][port][sample] * invZ;
                    }
                }
                if (coupledBridgeBank[ch].processTerminated(input.data(), z.data(), output.data(), nullptr, n)) {
                    // Replace only voices explicitly mapped to calibrated bridge ports.
                    // Unmapped voices on the same MIDI channel remain on the legacy path.
                    bool anyMapped = false;
                    for (int port = 0; port < coupled.portCount; ++port)
                        anyMapped = anyMapped || z[size_t(port)] > 0.0;
                    if (anyMapped) {
                        for (int sample = 0; sample < n; ++sample) {
                            channelL[sample] -= aggregate.bridgeRemoveLeft[ch][sample];
                            channelR[sample] -= aggregate.bridgeRemoveRight[ch][sample];
                        }
                    }
                    float minX = coupled.ports.front().xM, maxX = minX;
                    for (const auto& port : coupled.ports) {
                        minX = std::min(minX, port.xM);
                        maxX = std::max(maxX, port.xM);
                    }
                    for (int port = 0; port < coupled.portCount; ++port) {
                        const double scale = coupled.ports[size_t(port)].audioVelocityScaleMPerS;
                        if (!(scale > 0.0)) continue;
                        const double pan = maxX - minX > 1.0e-6f
                            ? std::clamp((double(coupled.ports[size_t(port)].xM) - minX) / (maxX - minX), 0.0, 1.0)
                            : 0.5;
                        const double panL = std::cos(pan * kPi * 0.5) * 1.4142135623730951;
                        const double panR = std::sin(pan * kPi * 0.5) * 1.4142135623730951;
                        for (int sample = 0; sample < n; ++sample) {
                            const double audio = loadedVelocity[size_t(port)][size_t(sample)] / scale;
                            channelL[sample] += audio * panL;
                            channelR[sample] += audio * panR;
                        }
                    }
                    coupledPlayback = anyMapped || hadCoupledTail || coupledBridgeBank[ch].hasState();
                }
            }
        }

        double bridge[kChunk]{};
        double bridgeShaped[kChunk]{};
        for (int i = 0; i < n; ++i)
            bridge[i] = 0.5 * (channelL[i] + channelR[i]);
        if (coupledPlayback) {
            // The multi-port terminated bank already represents the calibrated
            // bridge boundary; do not apply the legacy one-way bridge coloration twice.
            std::copy_n(bridge, n, bridgeShaped);
        } else {
            bridgeMobility[ch].process(bridge, bridgeShaped, n);
        }
        body[ch].process(bridgeShaped, channelL, channelR, n, 0.35 * params.get(Param::Resonance));
        sympathetic[ch].process(bridgeShaped, channelL, channelR, n, double(params.get(Param::Sympathetic)));

        const auto& controls = channelState[ch];
        const double pan = std::clamp(double(controls.pan + controls.mixerPan - 0.5f), 0.0, 1.0);
        // Constant-centre balance law: neutral at centre, attenuate the opposite side.
        const double panL = pan > 0.5 ? std::cos((pan - 0.5) * kPi) : 1.0;
        const double panR = pan < 0.5 ? std::cos((0.5 - pan) * kPi) : 1.0;
        const double channelGain = controls.gain();
        const double sendGain = std::clamp(double(controls.reverbSend * controls.mixerReverb), 0.0, 1.0);
        for (int i = 0; i < n; ++i) {
            const double dryL = (channelL[i] + noiseL[ch][i] * channelGain) * panL;
            const double dryR = (channelR[i] + noiseR[ch][i] * channelGain) * panR;
            l[i] += dryL;
            r[i] += dryR;
            sendL[ch][i] = dryL * sendGain;
            sendR[ch][i] = dryR * sendGain;
        }
    }

    // Each MIDI channel owns its body, sympathetic strings and reverb tail.
    const double globalReverb = params.get(Param::Reverb);
    for (size_t ch = 0; ch < 16; ++ch) {
        const auto* profile = channelProfiles[ch];
        if (!profile) continue;
        reverb[ch].processSend(sendL[ch], sendR[ch], l, r, n,
                               double(profile->space.reverbMix) * globalReverb);
    }

    const float targetGain = float(dbToGain(params.get(Param::MasterVolume)));
    const double width = params.get(Param::Width);
    for (int i = 0; i < n; ++i) {
        smoothedGain += 0.002f * (targetGain - smoothedGain);
        const double mid = 0.5 * (l[i] + r[i]), side = 0.5 * (l[i] - r[i]) * width;
        double a = dcL.process(mid + side) * smoothedGain, b = dcR.process(mid - side) * smoothedGain;
        // Transparent below -1.4 dBFS, smooth saturation above.
        const auto limitSample = [](double x) {
            const double m = std::abs(x);
            if (m <= 0.85) return x;
            return std::copysign(0.85 + 0.15 * std::tanh((m - 0.85) / 0.15), x);
        };
        a = limitSample(a); b = limitSample(b);
        l[i] = a; r[i] = b;
    }
}

void Engine::process(double* left, double* right, int numSamples, const MidiEvent* events, int numEvents) {
    ScopedNoDenormals noDenormals;
    if (numSamples <= 0 || left == nullptr || right == nullptr) {
        meterL.store(0.0f, std::memory_order_relaxed);
        meterR.store(0.0f, std::memory_order_relaxed);
        return;
    }
    if (events == nullptr || numEvents < 0) numEvents = 0;
    adoptProfile();
    adoptChannelProfiles();
    for (size_t ch = 0; ch < 16; ++ch) {
        channelState[ch].mixerVolume = mixerVolume[ch].load(std::memory_order_relaxed);
        channelState[ch].mixerPan = mixerPan[ch].load(std::memory_order_relaxed);
        channelState[ch].mixerReverb = mixerReverb[ch].load(std::memory_order_relaxed);
        if (deferredProgram[ch] >= 0 && retiredChannelProfiles[ch].load(std::memory_order_acquire) == nullptr)
            selectProgram(int(ch + 1), deferredProgram[ch]);
        const int requested = requestedProgram[ch].exchange(-1, std::memory_order_acq_rel);
        if (requested >= 0) {
            channelState[ch].bankMsb = 0;
            channelState[ch].bankLsb = 0;
            selectProgram(int(ch + 1), requested);
        }
    }
    if (panicFlag.exchange(false)) {
        for (int i = 0; i < kMaxVoices + kFadeSlots; ++i) voices[i].kill();
        noise.clear();
        for (size_t ch = 0; ch < 16; ++ch) {
            sympathetic[ch].clear(); reverb[ch].clear(); body[ch].clear(); bridgeMobility[ch].reset(); coupledBridgeBank[ch].reset();
        }
        dcL.prepare(sampleRate); dcR.prepare(sampleRate);
        for (auto& controls : channelState) controls = ChannelState{};
        refreshDampers();
    }
    const int channel = midiChannel.load(std::memory_order_relaxed);
    if (channel != activeChannel) { // note-offs of the old filter selection may never arrive
        activeChannel = channel;
        allNotesOff();
        for (auto& controls : channelState) {
            controls.sustain = 0;
            controls.sostenutoDown = false;
        }
        for (int i = 0; i < kMaxVoices + kFadeSlots; ++i)
            voices[i].sostenutoHeld = false;
        refreshDampers();
    }
    enforcePolyphony();
    int pos = 0, ev = 0;
    float pl = 0, pr = 0;
    while (pos < numSamples) {
        while (ev < numEvents && events[ev].offset <= pos) handle(events[ev++]);
        int n = std::min(kChunk, numSamples - pos);
        if (ev < numEvents) n = std::min(n, std::max(1, events[ev].offset - pos));
        renderChunk(left + pos, right + pos, n);
        for (int i = 0; i < n; ++i) {
            pl = std::max(pl, float(std::abs(left[pos + i])));
            pr = std::max(pr, float(std::abs(right[pos + i])));
        }
        pos += n;
    }
    while (ev < numEvents) handle(events[ev++]);
    meterL.store(pl, std::memory_order_relaxed);
    meterR.store(pr, std::memory_order_relaxed);
}

} // namespace sfim
