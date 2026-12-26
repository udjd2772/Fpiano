#include "Profiles/InstrumentProfile.h"
#include "Core/Common.h"
#include "Core/Sha256.h"
#include <filesystem>
#include <fstream>
#include <sstream>
#include <set>

namespace sfim {

uint32_t crc32(const std::string& data) {
    uint32_t c = 0xffffffffu;
    for (const unsigned char byte : data) {
        c ^= byte;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

bool InstrumentProfile::validate(std::string& error) const {
    const auto bad = [&](const std::string& m) { error = m; return false; };
    const auto in = [](float v, float lo, float hi) { return std::isfinite(v) && v >= lo && v <= hi; };
    const auto safeText = [](const std::string& value, size_t maxBytes, bool required) {
        if ((required && value.empty()) || value.size() > maxBytes) return false;
        for (const unsigned char c : value) if (c < 0x20 || c == 0x7F) return false;
        return true;
    };
    if (!safeText(name, 256, true) || !safeText(category, 128, false)
        || !safeText(library, 256, false) || !safeText(engineVersion, 64, false))
        return bad("profile metadata is empty, oversized, or contains control characters");
    if (formatVersion != kProfileFormatVersion) return bad("unsupported profile format version");
    if (notes.empty()) return bad("profile has no notes");
    if (notes.size() > 20000 || body.size() > 64 || bridge.modes.size() > 24) return bad("profile is too large");
    if (lowestUndamped < 0 || lowestUndamped > 128 || !in(qualityScore, 0, 1))
        return bad("profile quality or damper range out of range");
    const auto& mech = mechanical;
    if (!in(mech.keyOffAmp, 0, 2) || !in(mech.keyOffHz, 10, 20000) || !in(mech.keyOffT60, 0.001f, 10)
        || !in(mech.pedalAmp, 0, 2) || !in(mech.pedalHz, 10, 20000) || !in(mech.pedalT60, 0.001f, 10)
        || !in(mech.thumpAmp, 0, 2) || !in(mech.thumpHz, 10, 20000) || !in(mech.thumpT60, 0.001f, 10)
        || !in(mech.damperContactMs, 0.2f, 1000) || !in(mech.damperReleaseMs, 0.2f, 1000)
        || !in(mech.damperPressure, 0.1f, 2.0f) || !in(mech.damperPartialLoss, 0.0f, 1.0f))
        return bad("mechanical/damper model out of range");
    if (!in(space.reverbT60, 0.05f, 20) || !in(space.reverbDamping, 0, 1) || !in(space.reverbMix, 0, 1) || !in(space.width, 0, 2))
        return bad("space model out of range");
    if (exciter.family < 0 || exciter.family > 15 || !in(exciter.pluckPosition, 0.02f, 0.48f)
        || !in(exciter.transientAmp, 0, 0.25f) || !in(exciter.transientHz, 20, 20000)
        || !in(exciter.transientQ, 0.3f, 30) || !in(exciter.transientT60, 0.001f, 2)
        || !in(exciter.modulationDepth, 0, 0.08f) || !in(exciter.modulationRate, 0.05f, 12))
        return bad("exciter model out of range");
    for (const auto& m : body) {
        if (!in(m.hz, 10, 20000) || !in(m.q, 0.3f, 500) || !in(m.gain, 0, 4)
            || !in(m.pan, -1, 1) || !in(m.stereoPhase, -3.141593f, 3.141593f)
            || !in(m.confidence, 0, 1) || m.source < 0 || m.source > 2 || m.shape.size() > 64)
            return bad("body mode out of range");
        for (const auto& point : m.shape)
            if (!in(point.xM, -10, 10) || !in(point.yM, -10, 10) || !in(point.zM, -10, 10)
                || !in(point.real, -2, 2) || !in(point.imag, -2, 2)
                || !in(point.coherence, 0, 1) || point.axis < 0 || point.axis > 2)
                return bad("body modal shape point out of range");
    }
    if (bridge.source < 0 || bridge.source > 2 || !in(bridge.mix, 0.0f, 0.6f)
        || !in(bridge.confidence, 0.0f, 1.0f) || !in(bridge.fitResidualDb, -1.0f, 300.0f))
        return bad("bridge mobility model out of range");
    if (bridge.source == 2 && bridge.modes.empty()) return bad("measured bridge model has no modes");
    double bridgeWeightSum = 0.0;
    for (const auto& bm : bridge.modes) {
        if (!in(bm.hz, 10.0f, 20000.0f) || !in(bm.q, 0.5f, 500.0f)
            || !in(bm.peakMobilityMPerSN, 1.0e-12f, 1.0e6f)
            || !in(bm.effectiveMassKg, 0.0f, 1.0e6f)
            || !in(bm.dampingNsPerM, 0.0f, 1.0e12f)
            || !in(bm.stiffnessNPerM, 0.0f, 1.0e16f)
            || !in(bm.relativeWeight, 0.0f, 1.0f) || !in(bm.confidence, 0.0f, 1.0f))
            return bad("bridge modal parameter out of range");
        bridgeWeightSum += bm.relativeWeight;
    }
    if (!bridge.modes.empty() && (bridgeWeightSum < 0.99 || bridgeWeightSum > 1.01))
        return bad("bridge modal relative weights must sum to one");

    const auto& coupled = coupledBridge;
    if (coupled.source < 0 || coupled.source > 2 || coupled.portCount < 0
        || coupled.portCount > kMaxCoupledBridgePorts || coupled.ports.size() > kMaxCoupledBridgePorts
        || coupled.modes.size() > kMaxCoupledBridgeModes
        || !in(coupled.confidence, 0.0f, 1.0f)
        || !in(coupled.reciprocityResidual, -1.0f, 1.0f))
        return bad("coupled bridge metadata out of range");
    if (coupled.source == 0) {
        if (coupled.portCount != 0 || !coupled.ports.empty() || !coupled.modes.empty())
            return bad("empty coupled bridge source cannot contain ports or modes");
    } else {
        if (coupled.portCount < 2 || coupled.ports.size() != size_t(coupled.portCount)
            || coupled.modes.empty()) return bad("coupled bridge requires 2..8 ports and at least one mode");
        if (coupled.source == 2 && (!isSha256Hex(coupled.sourceSha256) || coupled.sourceFile.empty()
            || coupled.sourceFile.size() > 32768 || coupled.sourceSizeBytes == 0
            || !safeText(coupled.sourceFile, 32768, true)))
            return bad("measured coupled bridge requires a safe source path, SHA-256 and byte size");
        std::set<std::string> portIds;
        for (const auto& port : coupled.ports) {
            if (port.id.empty() || port.id.size() > 64 || !portIds.insert(port.id).second
                || !in(port.xM, -5, 5) || !in(port.yM, -5, 5) || !in(port.zM, -5, 5)
                || !in(port.audioVelocityScaleMPerS, 0.0f, 100.0f))
                return bad("coupled bridge port ID, coordinate, or velocity calibration out of range");
        }
        for (const auto& mode : coupled.modes) {
            if (!in(mode.hz, 10, 20000) || !in(mode.q, 0.5f, 500)
                || !in(mode.peakMobilityMPerSN, 1.0e-12f, 1.0e6f)
                || !in(mode.effectiveMassKg, 1.0e-9f, 1.0e7f)
                || !in(mode.dampingNsPerM, 1.0e-9f, 1.0e12f)
                || !in(mode.stiffnessNPerM, 1.0e-6f, 1.0e16f)
                || !in(mode.confidence, 0, 1)) return bad("coupled bridge mode parameter out of range");
            const double omega = std::sqrt(double(mode.stiffnessNPerM) / double(mode.effectiveMassKg));
            const double expectedOmega = 2.0 * kPi * double(mode.hz);
            const double expectedDamping = double(mode.effectiveMassKg) * expectedOmega / double(mode.q);
            if (!std::isfinite(omega) || std::abs(omega / expectedOmega - 1.0) > 0.03
                || std::abs(double(mode.dampingNsPerM) / expectedDamping - 1.0) > 0.08
                || std::abs(double(mode.peakMobilityMPerSN) * double(mode.dampingNsPerM) - 1.0) > 0.08)
                return bad("coupled bridge mass/damping/stiffness are internally inconsistent");
            float maxParticipation = 0.0f;
            for (int i = 0; i < coupled.portCount; ++i) {
                const float value = mode.participation[size_t(i)];
                if (!in(value, -1.0f, 1.0f)) return bad("coupled bridge participation out of range");
                maxParticipation = std::max(maxParticipation, std::abs(value));
            }
            if (maxParticipation < 0.99f || maxParticipation > 1.01f)
                return bad("coupled bridge mode shape must be normalized to unit peak");
        }
    }
    for (const auto& n : notes) {
        const std::string at = " (note " + std::to_string(n.midi) + ")";
        if (n.midi < 0 || n.midi > 127 || !in(n.velocity, 0, 1) || n.roundRobin < 0 || n.roundRobin > 1000000)
            return bad("key, velocity, or round-robin index out of range" + at);
        if (!in(n.f0, 5, 16000) || !in(n.inharmonicity, 0, 0.05f)) return bad("pitch data out of range" + at);
        if (n.bridgePort < -1 || n.bridgePort >= coupled.portCount)
            return bad("note bridge port mapping out of range" + at);
        if (n.bridgePort >= 0) {
            const auto& sp = n.stringPhysics;
            if (coupled.source == 0 || size_t(n.bridgePort) >= coupled.ports.size()
                || coupled.ports[size_t(n.bridgePort)].audioVelocityScaleMPerS <= 0.0f
                || sp.source == 0 || sp.tensionN <= 0.0f || sp.linearDensityKgPerM <= 0.0f)
                return bad("bidirectional bridge mapping requires calibrated port scale and string physics" + at);
        }
        if (n.strings < 1 || n.strings > 3 || !in(n.detuneCents, 0, 50)
            || !in(n.bridgeCoupling, 0, 0.02f)) return bad("string data out of range" + at);
        if (n.partialCount < 1 || n.partialCount > kMaxPartials) return bad("partial count out of range" + at);
        if (!in(n.pan, -1, 1)) return bad("pan out of range" + at);
        if (!in(n.attackMs, 0, 5000) || !in(n.releaseT60, 0.005f, 30) || !in(n.noiseT60, 0.001f, 10)
            || !in(n.confidence, 0, 1)) return bad("envelope or confidence out of range" + at);
        for (int i = 0; i < n.partialCount; ++i) {
            const auto& p = n.partials[static_cast<size_t>(i)];
            if (!in(p.amp, 0, 4) || !in(p.cents, -200, 200) || !in(p.t60Fast, 0.005f, 120)
                || !in(p.t60Mid, 0.005f, 120) || !in(p.t60Slow, 0.005f, 120)
                || !in(p.midMix, 0, 1) || !in(p.slowMix, 0, 1)
                || p.midMix + p.slowMix > 1.00001f || !in(p.phase, -7, 7))
                return bad("partial out of range" + at);
        }
        for (const float a : n.noiseAmp) if (!in(a, 0, 2)) return bad("noise data out of range" + at);
        const auto& sp = n.stringPhysics;
        if (!in(sp.speakingLengthM, 0, 2.5f) || !in(sp.linearDensityKgPerM, 0, 0.05f)
            || !in(sp.wireDiameterM, 0, 0.01f) || !in(sp.youngsModulusPa, 0, 5.0e11f)
            || !in(sp.tensionN, 0, 50000) || !in(sp.inharmonicityResidual, 0, 100)
            || !in(sp.confidence, 0, 1) || sp.source < 0 || sp.source > 2)
            return bad("physical string calibration data out of range" + at);
        if ((sp.speakingLengthM > 0) != (sp.linearDensityKgPerM > 0))
            return bad("physical string calibration requires both length and linear density" + at);
        if (sp.speakingLengthM > 0 && (sp.speakingLengthM < 0.05f || sp.linearDensityKgPerM < 1.0e-5f))
            return bad("physical string geometry is below supported limits" + at);
        if (sp.wireDiameterM > 0 && (sp.speakingLengthM <= 0 || sp.wireDiameterM < 0.0001f))
            return bad("wire diameter requires valid speaking length and linear density" + at);
        if (sp.youngsModulusPa > 0 && sp.youngsModulusPa < 1.0e9f)
            return bad("Young's modulus is below the supported material range" + at);
        if (sp.source != 0 && sp.speakingLengthM <= 0)
            return bad("physical string provenance requires a geometry specification" + at);
    }
    error.clear();
    return true;
}

void InstrumentProfile::sortNotes() {
    std::stable_sort(notes.begin(), notes.end(), [](const NoteModel& a, const NoteModel& b) {
        if (a.midi != b.midi) return a.midi < b.midi;
        if (a.velocity != b.velocity) return a.velocity < b.velocity;
        return a.roundRobin < b.roundRobin;
    });
}

namespace {
float logMix(float a, float b, float t) {
    return std::exp(std::log(std::max(a, 1.0e-9f)) * (1 - t) + std::log(std::max(b, 1.0e-9f)) * t);
}
float mix(float a, float b, float t) { return a + (b - a) * t; }

void blend(const NoteModel& a, const NoteModel& b, float t, NoteModel& o) {
    const NoteModel& near = t < 0.5f ? a : b;
    o.strings = near.strings;
    o.bridgePort = near.bridgePort;
    // Physical geometry is key-specific and is not interpolated across unlike
    // string gauges. Keep the nearest measured/user-specified calibration.
    o.stringPhysics = near.stringPhysics;
    o.f0 = logMix(a.f0, b.f0, t);
    o.inharmonicity = logMix(a.inharmonicity, b.inharmonicity, t);
    o.detuneCents = mix(a.detuneCents, b.detuneCents, t);
    o.bridgeCoupling = mix(a.bridgeCoupling, b.bridgeCoupling, t);
    o.attackMs = mix(a.attackMs, b.attackMs, t);
    o.releaseT60 = logMix(a.releaseT60, b.releaseT60, t);
    o.noiseT60 = logMix(a.noiseT60, b.noiseT60, t);
    o.confidence = mix(a.confidence, b.confidence, t);
    o.pan = (a.pan >= 0 && b.pan >= 0) ? mix(a.pan, b.pan, t) : near.pan;
    for (size_t i = 0; i < kNoiseBands; ++i) o.noiseAmp[i] = mix(a.noiseAmp[i], b.noiseAmp[i], t);
    o.partialCount = std::max(a.partialCount, b.partialCount);
    for (int i = 0; i < o.partialCount; ++i) {
        const auto k = static_cast<size_t>(i);
        const PartialModel& pa = i < a.partialCount ? a.partials[k] : b.partials[k];
        const PartialModel& pb = i < b.partialCount ? b.partials[k] : a.partials[k];
        const float aa = i < a.partialCount ? pa.amp : 0.0f, ab = i < b.partialCount ? pb.amp : 0.0f;
        auto& p = o.partials[k];
        p.amp = mix(aa, ab, t);
        p.cents = mix(pa.cents, pb.cents, t);
        p.t60Fast = logMix(pa.t60Fast, pb.t60Fast, t);
        p.t60Mid = logMix(pa.t60Mid, pb.t60Mid, t);
        p.t60Slow = logMix(pa.t60Slow, pb.t60Slow, t);
        p.midMix = mix(pa.midMix, pb.midMix, t);
        p.slowMix = mix(pa.slowMix, pb.slowMix, t);
        const float mixSum = p.midMix + p.slowMix;
        if (mixSum > 1.0f) { p.midMix /= mixSum; p.slowMix /= mixSum; }
        p.phase = (t < 0.5f ? pa : pb).phase;
    }
}
} // namespace

void InstrumentProfile::build(int midi, float velocity, unsigned rr, NoteModel& out) const {
    if (notes.empty()) { out.partialCount = 0; return; }
    const auto lower = [this](int m) {
        return std::lower_bound(notes.begin(), notes.end(), m,
                                [](const NoteModel& n, int key) { return n.midi < key; }) - notes.begin();
    };
    const auto size = static_cast<std::ptrdiff_t>(notes.size());
    std::ptrdiff_t hi = lower(midi);
    if (hi == size) hi = lower(notes.back().midi);
    int hiKey = notes[static_cast<size_t>(hi)].midi, loKey = hiKey;
    if (hiKey > midi && hi > 0) loKey = notes[static_cast<size_t>(hi - 1)].midi;

    // Velocity interpolation inside one measured key.
    NoteModel tmp[2];
    const auto atKey = [&](int key, NoteModel& result) {
        const std::ptrdiff_t first = lower(key);
        const NoteModel* below = nullptr;
        const NoteModel* above = nullptr;
        for (auto i = first; i < size && notes[static_cast<size_t>(i)].midi == key; ++i) {
            const auto& n = notes[static_cast<size_t>(i)];
            if (n.velocity <= velocity) { if (!below || n.velocity > below->velocity) below = &n; }
            else if (!above || n.velocity < above->velocity) above = &n;
        }
        const auto pick = [&](const NoteModel* layer) {
            unsigned count = 0;
            for (auto i = first; i < size && notes[static_cast<size_t>(i)].midi == key; ++i)
                count += notes[static_cast<size_t>(i)].velocity == layer->velocity ? 1u : 0u;
            unsigned want = count ? rr % count : 0u;
            for (auto i = first; i < size && notes[static_cast<size_t>(i)].midi == key; ++i)
                if (notes[static_cast<size_t>(i)].velocity == layer->velocity && want-- == 0u)
                    return &notes[static_cast<size_t>(i)];
            return layer;
        };
        if (below && above) {
            const NoteModel *a = pick(below), *b = pick(above);
            const float t = (velocity - a->velocity) / std::max(1.0e-4f, b->velocity - a->velocity);
            blend(*a, *b, t, result);
            result.velocity = velocity;
        } else {
            result = *pick(below ? below : above);
        }
        result.midi = key;
    };

    atKey(hiKey, tmp[1]);
    if (loKey == hiKey) out = tmp[1];
    else {
        atKey(loKey, tmp[0]);
        const float t = static_cast<float>(midi - loKey) / static_cast<float>(hiKey - loKey);
        blend(tmp[0], tmp[1], t, out);
        out.velocity = mix(tmp[0].velocity, tmp[1].velocity, t);
    }
    // Transpose from the interpolated key to the requested key.
    const float keyOfModel = (loKey == hiKey) ? static_cast<float>(hiKey) : static_cast<float>(midi);
    out.f0 *= std::pow(2.0f, (static_cast<float>(midi) - keyOfModel) / 12.0f);
    out.midi = midi;
}

std::string InstrumentProfile::serialize() const {
    Json j = Json::object();
    j.set("name", name).set("category", category).set("library", library).set("engineVersion", engineVersion)
     .set("formatVersion", formatVersion).set("hammered", hammered).set("sustaining", sustaining)
     .set("lowestUndamped", lowestUndamped).set("quality", double(qualityScore));
    const auto vec = [](std::initializer_list<float> v) { Json a = Json::array(); for (float x : v) a.push(double(x)); return a; };
    const auto& m = mechanical;
    j.set("mechanical", vec({m.keyOffAmp, m.keyOffHz, m.keyOffT60, m.pedalAmp, m.pedalHz, m.pedalT60,
                              m.thumpAmp, m.thumpHz, m.thumpT60, m.damperContactMs, m.damperReleaseMs,
                              m.damperPressure, m.damperPartialLoss}));
    j.set("space", vec({space.reverbT60, space.reverbDamping, space.reverbMix, space.width}));
    j.set("exciter", vec({float(exciter.family), exciter.pluckPosition, exciter.transientAmp,
                           exciter.transientHz, exciter.transientQ, exciter.transientT60,
                           exciter.modulationDepth, exciter.modulationRate}));
    Json modes = Json::array();
    for (const auto& b : body) {
        Json mode = vec({b.hz, b.q, b.gain, b.pan, b.stereoPhase, b.confidence, float(b.source)});
        Json shape = Json::array();
        for (const auto& point : b.shape)
            shape.push(vec({point.xM, point.yM, point.zM, point.real, point.imag, point.coherence, float(point.axis)}));
        mode.push(std::move(shape));
        modes.push(std::move(mode));
    }
    j.set("body", modes);
    Json bridgeInfo = vec({float(bridge.source), bridge.mix, bridge.confidence, bridge.fitResidualDb});
    Json bridgeModes = Json::array();
    for (const auto& bm : bridge.modes)
        bridgeModes.push(vec({bm.hz, bm.q, bm.peakMobilityMPerSN, bm.effectiveMassKg,
                              bm.dampingNsPerM, bm.stiffnessNPerM, bm.relativeWeight, bm.confidence}));
    j.set("bridge", bridgeInfo).set("bridgeModes", bridgeModes);
    Json coupledInfo = Json::object();
    coupledInfo.set("source", coupledBridge.source).set("portCount", coupledBridge.portCount)
        .set("confidence", double(coupledBridge.confidence))
        .set("reciprocityResidual", double(coupledBridge.reciprocityResidual))
        .set("sourceFile", coupledBridge.sourceFile).set("sourceSha256", coupledBridge.sourceSha256)
        .set("sourceSizeBytes", double(coupledBridge.sourceSizeBytes));
    Json coupledPorts = Json::array();
    for (const auto& port : coupledBridge.ports) {
        Json item = Json::object();
        item.set("id", port.id).set("xM", double(port.xM)).set("yM", double(port.yM)).set("zM", double(port.zM))
            .set("audioVelocityScaleMPerS", double(port.audioVelocityScaleMPerS));
        coupledPorts.push(std::move(item));
    }
    Json coupledModes = Json::array();
    for (const auto& mode : coupledBridge.modes) {
        Json item = vec({mode.hz, mode.q, mode.peakMobilityMPerSN, mode.effectiveMassKg,
                         mode.dampingNsPerM, mode.stiffnessNPerM, mode.confidence});
        Json participation = Json::array();
        for (int i = 0; i < coupledBridge.portCount; ++i)
            participation.push(double(mode.participation[size_t(i)]));
        item.push(std::move(participation));
        coupledModes.push(std::move(item));
    }
    coupledInfo.set("ports", coupledPorts).set("modes", coupledModes);
    j.set("coupledBridge", coupledInfo);
    Json list = Json::array();
    for (const auto& n : notes) {
        Json o = Json::object();
        o.set("key", n.midi).set("vel", double(n.velocity)).set("rr", n.roundRobin)
         .set("bridgePort", n.bridgePort)
         .set("tone", vec({n.f0, n.inharmonicity, float(n.strings), n.detuneCents, n.attackMs, n.releaseT60, n.noiseT60, n.confidence, n.pan, n.bridgeCoupling}));
        const auto& sp = n.stringPhysics;
        o.set("stringPhysics", vec({sp.speakingLengthM, sp.linearDensityKgPerM, sp.wireDiameterM,
                                      sp.youngsModulusPa, sp.tensionN, sp.inharmonicityResidual,
                                      sp.confidence, float(sp.source)}));
        Json noise = Json::array();
        for (float a : n.noiseAmp) noise.push(double(a));
        o.set("noise", noise);
        Json ps = Json::array();
        for (int i = 0; i < n.partialCount; ++i) {
            const auto& p = n.partials[static_cast<size_t>(i)];
            ps.push(vec({p.amp, p.cents, p.t60Fast, p.t60Mid, p.t60Slow, p.midMix, p.slowMix, p.phase}));
        }
        o.set("partials", ps);
        list.push(o);
    }
    j.set("notes", list);
    const std::string payload = j.dump();
    return "SFIMPROFILE " + std::to_string(crc32(payload)) + "\n" + payload;
}

bool InstrumentProfile::deserialize(const std::string& text, InstrumentProfile& out, std::string& error) {
    const auto nl = text.find('\n');
    if (text.rfind("SFIMPROFILE ", 0) != 0 || nl == std::string::npos) { error = "not an instrument profile"; return false; }
    const std::string payload = text.substr(nl + 1);
    if (text.substr(12, nl - 12) != std::to_string(crc32(payload))) { error = "integrity check failed (file is corrupt or edited)"; return false; }
    Json j;
    if (!Json::parse(payload, j, error)) return false;
    const auto at = [](const Json& a, size_t i, float fallback = 0.0f) {
        // Converting an out-of-range double to float is undefined: clamp first.
        return i < a.elements().size() ? static_cast<float>(std::clamp(a.elements()[i].num(), -1.0e9, 1.0e9)) : fallback;
    };
    InstrumentProfile p;
    p.name = j["name"].str("Untitled"); p.category = j["category"].str(); p.library = j["library"].str();
    p.engineVersion = j["engineVersion"].str();
    const double sourceVersionValue = j["formatVersion"].num(1);
    if (!std::isfinite(sourceVersionValue) || std::floor(sourceVersionValue) != sourceVersionValue
        || (sourceVersionValue != 1.0 && sourceVersionValue != 2.0 && sourceVersionValue != 3.0
            && sourceVersionValue != 4.0 && sourceVersionValue != 5.0 && sourceVersionValue != 6.0
            && sourceVersionValue != 7.0 && sourceVersionValue != 8.0
            && sourceVersionValue != double(kProfileFormatVersion))) {
        error = "unsupported profile format version";
        return false;
    }
    const int sourceVersion = static_cast<int>(sourceVersionValue);
    // Version 1 had no exciter block. Infer a safe legacy family and migrate in memory.
    p.formatVersion = kProfileFormatVersion;
    p.hammered = j["hammered"].flag(true); p.sustaining = j["sustaining"].flag(false);
    p.lowestUndamped = static_cast<int>(std::clamp(j["lowestUndamped"].num(90), 0.0, 128.0));
    if (sourceVersion >= 2) {
        const Json& x = j["exciter"];
        const double familyValue = x.elements().empty() ? -1.0 : x.elements()[0].num(-1.0);
        if (!std::isfinite(familyValue) || std::floor(familyValue) != familyValue
            || familyValue < 0.0 || familyValue > 15.0) {
            error = "exciter family must be an integer in 0..15";
            return false;
        }
        p.exciter.family = static_cast<int>(familyValue);
        p.exciter.pluckPosition = at(x, 1);
        p.exciter.transientAmp = at(x, 2);
        p.exciter.transientHz = at(x, 3);
        p.exciter.transientQ = at(x, 4);
        p.exciter.transientT60 = at(x, 5);
        p.exciter.modulationDepth = at(x, 6);
        p.exciter.modulationRate = at(x, 7);
    } else {
        p.exciter.family = p.hammered ? 0 : (p.sustaining ? 2 : 3);
    }
    p.qualityScore = static_cast<float>(std::clamp(j["quality"].num(1), 0.0, 1.0));
    const Json& m = j["mechanical"];
    p.mechanical = {at(m,0), at(m,1), at(m,2), at(m,3), at(m,4), at(m,5), at(m,6), at(m,7), at(m,8),
                    sourceVersion >= 5 ? at(m,9) : 9.0f,
                    sourceVersion >= 5 ? at(m,10) : 7.0f,
                    sourceVersion >= 5 ? at(m,11) : 1.0f,
                    sourceVersion >= 5 ? at(m,12) : 0.04f};
    const Json& s = j["space"];
    p.space = {at(s,0), at(s,1), at(s,2), at(s,3)};
    for (const auto& b : j["body"].elements()) {
        BodyMode mode;
        mode.hz = at(b, 0, 100.0f); mode.q = at(b, 1, 20.0f); mode.gain = at(b, 2, 0.1f);
        // Legacy profiles contain only hz/q/gain. Preserve their historical
        // alternating stereo layout unless measured radiation data is present.
        if (b.isArray() && b.elements().size() >= 4) mode.pan = at(b, 3, -1.0f);
        if (b.isArray() && b.elements().size() >= 5) mode.stereoPhase = at(b, 4, 0.0f);
        if (b.isArray() && b.elements().size() >= 6) mode.confidence = at(b, 5, 0.0f);
        if (b.isArray() && b.elements().size() >= 7) mode.source = int(std::clamp(at(b, 6), 0.0f, 2.0f));
        if (sourceVersion >= 6 && b.isArray() && b.elements().size() >= 8 && b.elements()[7].isArray()) {
            for (const auto& rawPoint : b.elements()[7].elements()) {
                if (!rawPoint.isArray() || rawPoint.elements().size() < 7) { error = "invalid modal shape point"; return false; }
                ModalShapePoint point;
                point.xM = at(rawPoint, 0); point.yM = at(rawPoint, 1); point.zM = at(rawPoint, 2);
                point.real = at(rawPoint, 3); point.imag = at(rawPoint, 4); point.coherence = at(rawPoint, 5);
                const float axisValue = at(rawPoint, 6, -1.0f);
                if (!std::isfinite(axisValue) || std::floor(axisValue) != axisValue || axisValue < 0.0f || axisValue > 2.0f) {
                    error = "modal shape axis must be an integer in 0..2"; return false;
                }
                point.axis = int(axisValue);
                mode.shape.push_back(point);
            }
        }
        p.body.push_back(std::move(mode));
    }
    if (sourceVersion >= 7) {
        const Json& bridgeInfo = j["bridge"];
        const float source = at(bridgeInfo, 0, 0.0f);
        if (!std::isfinite(source) || std::floor(source) != source || source < 0 || source > 2) {
            error = "bridge model source must be an integer in 0..2";
            return false;
        }
        p.bridge.source = int(source);
        p.bridge.mix = at(bridgeInfo, 1, 0.18f);
        p.bridge.confidence = at(bridgeInfo, 2, 0.0f);
        p.bridge.fitResidualDb = at(bridgeInfo, 3, -1.0f);
        for (const auto& rawMode : j["bridgeModes"].elements()) {
            if (!rawMode.isArray() || rawMode.elements().size() < 8) {
                error = "invalid bridge mode entry";
                return false;
            }
            BridgeMode bm;
            bm.hz = at(rawMode, 0); bm.q = at(rawMode, 1); bm.peakMobilityMPerSN = at(rawMode, 2);
            bm.effectiveMassKg = at(rawMode, 3); bm.dampingNsPerM = at(rawMode, 4);
            bm.stiffnessNPerM = at(rawMode, 5); bm.relativeWeight = at(rawMode, 6); bm.confidence = at(rawMode, 7);
            p.bridge.modes.push_back(bm);
        }
    }
    if (sourceVersion >= 8) {
        const Json& c = j["coupledBridge"];
        const double source = c["source"].num(0.0);
        const double portCount = c["portCount"].num(0.0);
        if (!std::isfinite(source) || std::floor(source) != source || source < 0 || source > 2
            || !std::isfinite(portCount) || std::floor(portCount) != portCount
            || portCount < 0 || portCount > kMaxCoupledBridgePorts) {
            error = "coupled bridge source or port count out of range"; return false;
        }
        p.coupledBridge.source = int(source);
        p.coupledBridge.portCount = int(portCount);
        p.coupledBridge.confidence = float(c["confidence"].num(0.0));
        p.coupledBridge.reciprocityResidual = float(c["reciprocityResidual"].num(-1.0));
        p.coupledBridge.sourceFile = c["sourceFile"].str();
        p.coupledBridge.sourceSha256 = c["sourceSha256"].str();
        const double sourceBytes = c["sourceSizeBytes"].num(0.0);
        if (!std::isfinite(sourceBytes) || sourceBytes < 0 || sourceBytes > 1.0e12 || std::floor(sourceBytes) != sourceBytes) {
            error = "coupled bridge source size out of range"; return false;
        }
        p.coupledBridge.sourceSizeBytes = uint64_t(sourceBytes);
        for (const auto& rawPort : c["ports"].elements()) {
            if (!rawPort.isObject()) { error = "invalid coupled bridge port"; return false; }
            CoupledBridgePort port;
            port.id = rawPort["id"].str();
            const auto safeFloat = [](const Json& value, float fallback = 0.0f) {
                return static_cast<float>(std::clamp(value.num(fallback), -1.0e6, 1.0e6));
            };
            port.xM = safeFloat(rawPort["xM"]); port.yM = safeFloat(rawPort["yM"]); port.zM = safeFloat(rawPort["zM"]);
            if (sourceVersion >= 9) port.audioVelocityScaleMPerS = safeFloat(rawPort["audioVelocityScaleMPerS"]);
            p.coupledBridge.ports.push_back(std::move(port));
        }
        for (const auto& rawMode : c["modes"].elements()) {
            if (!rawMode.isArray() || rawMode.elements().size() < 8) { error = "invalid coupled bridge mode"; return false; }
            CoupledBridgeMode mode;
            mode.hz = at(rawMode, 0); mode.q = at(rawMode, 1); mode.peakMobilityMPerSN = at(rawMode, 2);
            mode.effectiveMassKg = at(rawMode, 3); mode.dampingNsPerM = at(rawMode, 4);
            mode.stiffnessNPerM = at(rawMode, 5); mode.confidence = at(rawMode, 6);
            const auto& shape = rawMode.elements()[7].elements();
            if (shape.size() != size_t(p.coupledBridge.portCount)) { error = "coupled bridge shape size mismatch"; return false; }
            for (size_t i = 0; i < shape.size(); ++i) mode.participation[i] = float(std::clamp(shape[i].num(), -1.0, 1.0));
            p.coupledBridge.modes.push_back(mode);
        }
    }
    for (const auto& o : j["notes"].elements()) {
        NoteModel n;
        n.midi = static_cast<int>(std::clamp(o["key"].num(-1), -1.0, 128.0));
        n.velocity = static_cast<float>(std::clamp(o["vel"].num(), -1.0, 2.0));
        n.roundRobin = static_cast<int>(std::clamp(o["rr"].num(), 0.0, 64.0));
        const Json& t = o["tone"];
        n.f0 = at(t,0); n.inharmonicity = at(t,1); n.strings = static_cast<int>(std::clamp(at(t,2), 0.0f, 8.0f));
        n.detuneCents = at(t,3); n.attackMs = at(t,4); n.releaseT60 = at(t,5); n.noiseT60 = at(t,6); n.confidence = at(t,7);
        n.pan = t.elements().size() > 8 ? at(t,8) : -1.0f; // absent in 1.0 files
        // v4 stores an explicit bridge-coupling prior. Older profiles are
        // migrated with a conservative weak-coupling default for unison strings.
        n.bridgeCoupling = sourceVersion >= 4 ? at(t,9)
                            : (n.strings > 1 && p.hammered ? 0.00065f : 0.0f);
        n.bridgePort = sourceVersion >= 9 ? static_cast<int>(std::clamp(o["bridgePort"].num(-1), -1.0, 7.0)) : -1;
        if (sourceVersion >= 5) {
            const Json& sp = o["stringPhysics"];
            n.stringPhysics.speakingLengthM = at(sp, 0);
            n.stringPhysics.linearDensityKgPerM = at(sp, 1);
            n.stringPhysics.wireDiameterM = at(sp, 2);
            n.stringPhysics.youngsModulusPa = at(sp, 3);
            n.stringPhysics.tensionN = at(sp, 4);
            n.stringPhysics.inharmonicityResidual = at(sp, 5);
            n.stringPhysics.confidence = at(sp, 6);
            const float source = at(sp, 7);
            if (!std::isfinite(source) || std::floor(source) != source || source < 0 || source > 2) {
                error = "physical string source must be an integer in 0..2";
                return false;
            }
            n.stringPhysics.source = static_cast<int>(source);
        }
        for (size_t i = 0; i < kNoiseBands; ++i) n.noiseAmp[i] = at(o["noise"], i);
        const auto& ps = o["partials"].elements();
        if (ps.size() > static_cast<size_t>(kMaxPartials)) { error = "too many partials"; return false; }
        n.partialCount = static_cast<int>(ps.size());
        for (size_t i = 0; i < ps.size(); ++i) {
            auto& partial = n.partials[i];
            if (sourceVersion >= 3) {
                partial.amp = at(ps[i], 0); partial.cents = at(ps[i], 1);
                partial.t60Fast = at(ps[i], 2); partial.t60Mid = at(ps[i], 3);
                partial.t60Slow = at(ps[i], 4); partial.midMix = at(ps[i], 5);
                partial.slowMix = at(ps[i], 6); partial.phase = at(ps[i], 7);
            } else {
                // v1/v2 stored a two-exponential model: [amp,cents,tFast,tSlow,slowMix,phase].
                partial.amp = at(ps[i], 0); partial.cents = at(ps[i], 1);
                partial.t60Fast = at(ps[i], 2); partial.t60Slow = at(ps[i], 3);
                partial.t60Mid = std::sqrt(std::max(0.005f, partial.t60Fast) * std::max(0.005f, partial.t60Slow));
                partial.midMix = 0.0f; partial.slowMix = at(ps[i], 4); partial.phase = at(ps[i], 5);
            }
        }
        p.notes.push_back(n);
    }
    p.sortNotes();
    if (!p.validate(error)) return false;
    out = std::move(p);
    return true;
}

static std::filesystem::path u8(const std::string& s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

bool InstrumentProfile::saveFile(const std::string& path, std::string& error) const {
    if (!validate(error)) return false;
    const auto target = u8(path);
    auto temp = target; temp += ".tmp";
    {
        std::ofstream f(temp, std::ios::binary);
        const std::string s = serialize();
        f.write(s.data(), static_cast<std::streamsize>(s.size()));
        if (!f) { error = "cannot write " + path; return false; }
    }
    std::error_code ec;
    std::filesystem::rename(temp, target, ec);
    if (ec) { error = "cannot replace " + path + ": " + ec.message(); return false; }
    return true;
}

bool InstrumentProfile::loadFile(const std::string& path, InstrumentProfile& out, std::string& error) {
    std::error_code ec;
    const auto size = std::filesystem::file_size(u8(path), ec);
    if (ec || size > 256u * 1024u * 1024u) { error = "missing or oversized file: " + path; return false; }
    std::ifstream f(u8(path), std::ios::binary);
    std::ostringstream ss; ss << f.rdbuf();
    if (!f) { error = "cannot read " + path; return false; }
    return deserialize(ss.str(), out, error);
}

} // namespace sfim
