// Analytically designed instruments. These are physics-informed formulas,
// NOT measurements of any recording.
#include "Profiles/InstrumentProfile.h"
#include "Core/Common.h"

namespace sfim {

InstrumentProfile makeDefaultPiano() {
    InstrumentProfile p;
    p.name = "Concert Grand (designed)";
    p.category = "Piano";
    p.exciter.family = 0;
    for (int key = 21; key <= 108; key += 3) {
        for (const float vel : {0.25f, 0.62f, 1.0f}) {
            const double x = (key - 21) / 87.0;
            NoteModel n;
            n.midi = key; n.velocity = vel;
            // Railsback-style stretch: flat bass, sharp treble.
            const double stretch = 18.0 * std::pow((key - 66) / 42.0, 3.0);
            n.f0 = static_cast<float>(midiToHz(key + stretch / 100.0));
            // Inharmonicity: minimum in the tenor, rising both ways.
            n.inharmonicity = static_cast<float>(std::exp(-0.0846 * key - 3.64) + std::exp(0.0936 * key - 13.6));
            n.inharmonicity = std::clamp(n.inharmonicity, 5.0e-5f, 0.02f);
            n.strings = key < 33 ? 1 : (key < 45 ? 2 : 3);
            n.detuneCents = static_cast<float>(0.35 + 0.9 * x); n.bridgeCoupling = static_cast<float>(0.00045 + 0.00025 * x);
            n.attackMs = static_cast<float>(4.0 - 3.0 * x - 0.8 * vel);
            n.releaseT60 = static_cast<float>(0.45 - 0.3 * x);
            const double baseSlow = 28.0 * std::exp(-3.0 * x) + 0.9;
            const double strike = 1.0 / 8.3; // hammer strike position
            int count = 0;
            double sum = 0.0;
            for (int h = 1; h <= kMaxPartials; ++h) {
                const double f = h * n.f0 * std::sqrt((1.0 + n.inharmonicity * h * h) / (1.0 + n.inharmonicity));
                if (f > 15000.0) break;
                auto& q = n.partials[static_cast<size_t>(h - 1)];
                const double comb = std::abs(std::sin(kPi * h * strike)) + 0.04;
                const double tilt = 1.0 / std::pow(double(h), 0.85);
                const double cutoff = (700.0 + 5200.0 * vel * vel) * (0.7 + 0.8 * x);
                const double hammer = 1.0 / (1.0 + std::pow(f / cutoff, 2.0));
                // Soundboard radiates the lowest fundamentals weakly.
                const double radiation = (f * f) / (f * f + 70.0 * 70.0);
                q.amp = static_cast<float>(comb * tilt * hammer * radiation);
                const double loss = 1.0 + 0.12 * (h - 1) + std::pow(f / 3500.0, 2.0);
                q.t60Slow = static_cast<float>(std::max(0.08, baseSlow / loss));
                q.t60Fast = static_cast<float>(std::max(0.05, baseSlow * 0.22 / loss));
                q.t60Mid = static_cast<float>(std::sqrt(double(q.t60Fast) * q.t60Slow));
                q.midMix = 0.16f; q.slowMix = 0.28f;
                q.phase = 0.0f;
                sum += q.amp * q.amp;
                count = h;
            }
            n.partialCount = std::max(1, count);
            const double target = 0.11 * std::pow(double(vel), 1.6) * (1.0 - 0.3 * x);
            const float g = static_cast<float>(target / std::sqrt(std::max(sum, 1.0e-12)));
            for (int i = 0; i < n.partialCount; ++i) n.partials[static_cast<size_t>(i)].amp *= g;
            for (int b = 0; b < kNoiseBands; ++b) {
                const double f = kNoiseBandHz[static_cast<size_t>(b)];
                const double centre = 500.0 + 3500.0 * x + 1500.0 * vel;
                const double shape = std::exp(-0.5 * std::pow(std::log2(f / centre) / 1.6, 2.0));
                n.noiseAmp[static_cast<size_t>(b)] = static_cast<float>(0.012 * shape * vel * vel);
            }
            n.noiseT60 = static_cast<float>(0.09 - 0.05 * x);
            p.notes.push_back(n);
        }
    }
    // Log-spaced soundboard modes with slight irregularity.
    for (int i = 0; i < 24; ++i) {
        const double hz = 55.0 * std::pow(2.0, i * 0.245) * (1.0 + 0.03 * std::sin(i * 2.7));
        p.body.push_back({static_cast<float>(hz), static_cast<float>(18.0 + 1.4 * i),
                          static_cast<float>(0.10 / (1.0 + i * 0.07)), -1.0f, 0.0f, 0.0f, 0, {}});
    }
    p.sortNotes();
    return p;
}

namespace {
InstrumentProfile designedTone(const std::string& name, const std::string& category,
                               const std::vector<std::pair<int, float>>& harmonics,
                               double slow, bool sustaining, double attackMs, double release) {
    InstrumentProfile p;
    p.name = name; p.category = category; p.hammered = false; p.sustaining = sustaining;
    p.lowestUndamped = 128;
    p.mechanical.thumpAmp = 0; p.mechanical.pedalAmp = 0; p.mechanical.keyOffAmp = 0.002f;
    for (int key = 24; key <= 96; key += 12) {
        for (const float vel : {0.3f, 1.0f}) {
            NoteModel n;
            n.midi = key; n.velocity = vel; n.f0 = static_cast<float>(midiToHz(key));
            n.inharmonicity = sustaining ? 0.0f : 0.00002f;
            n.strings = 1; n.detuneCents = 0; n.bridgeCoupling = 0.0f; n.attackMs = static_cast<float>(attackMs);
            n.releaseT60 = static_cast<float>(release);
            for (const auto& [h, a] : harmonics) {
                if (h * n.f0 > 16000.0f) continue;
                auto& q = n.partials[static_cast<size_t>(h - 1)];
                q.amp = static_cast<float>(0.08 * a * (sustaining ? 1.0 : std::pow(double(vel), 0.4 + 0.25 * h)) * (0.4 + 0.6 * vel));
                const double loss = 1.0 + 0.25 * (h - 1) + (key - 24) / 36.0;
                q.t60Slow = static_cast<float>(slow / loss);
                q.t60Fast = static_cast<float>(slow * 0.3 / loss);
                q.t60Mid = static_cast<float>(std::sqrt(double(q.t60Fast) * q.t60Slow));
                q.midMix = 0.14f; q.slowMix = 0.45f;
                n.partialCount = std::max(n.partialCount, h);
            }
            if (n.partialCount > 0) p.notes.push_back(n);
        }
    }
    p.sortNotes();
    return p;
}
} // namespace

InstrumentProfile makeElectricPiano() {
    auto p = designedTone("Tine Electric Piano (designed)", "Keyboard",
                          {{1, 1.0f}, {2, 0.35f}, {3, 0.12f}, {4, 0.08f}, {7, 0.14f}}, 9.0, false, 1.5, 0.2);
    p.space.reverbMix = 0.15f;
    p.exciter.family = 1; p.exciter.transientAmp = 0.004f; p.exciter.transientHz = 3200.0f;
    return p;
}

InstrumentProfile makeDrawbarOrgan() {
    auto p = designedTone("Drawbar Organ (designed)", "Organ",
                          {{1, 1.0f}, {2, 0.8f}, {3, 0.6f}, {4, 0.4f}, {6, 0.3f}, {8, 0.25f}}, 10.0, true, 6.0, 0.05);
    p.space.reverbMix = 0.2f;
    p.exciter.family = 2;
    return p;
}

InstrumentProfile makeNylonGuitar() {
    std::vector<std::pair<int, float>> h;
    for (int k = 1; k <= 20; ++k)
        h.push_back({k, static_cast<float>(std::abs(std::sin(kPi * k / 5.0)) / std::pow(double(k), 1.3) + 0.002)});
    auto p = designedTone("Nylon Plucked String (designed)", "Guitar", h, 6.0, false, 1.0, 0.12);
    p.body = {{98, 22, 0.35f, -1.0f, 0.0f, 0.0f, 0, {}},
              {196, 28, 0.25f, -1.0f, 0.0f, 0.0f, 0, {}},
              {392, 30, 0.12f, -1.0f, 0.0f, 0.0f, 0, {}}};
    p.exciter.family = 3; p.exciter.pluckPosition = 0.22f;
    p.exciter.transientAmp = 0.012f; p.exciter.transientHz = 3600.0f;
    p.exciter.transientT60 = 0.022f;
    return p;
}


namespace {
constexpr std::array<const char*, 128> kGmNames{
    "Acoustic Grand Piano", "Bright Acoustic Piano", "Electric Grand Piano", "Honky-tonk Piano",
    "Electric Piano 1", "Electric Piano 2", "Harpsichord", "Clavinet",
    "Celesta", "Glockenspiel", "Music Box", "Vibraphone", "Marimba", "Xylophone", "Tubular Bells", "Dulcimer",
    "Drawbar Organ", "Percussive Organ", "Rock Organ", "Church Organ", "Reed Organ", "Accordion", "Harmonica", "Tango Accordion",
    "Acoustic Guitar (nylon)", "Acoustic Guitar (steel)", "Electric Guitar (jazz)", "Electric Guitar (clean)",
    "Electric Guitar (muted)", "Overdriven Guitar", "Distortion Guitar", "Guitar harmonics",
    "Acoustic Bass", "Electric Bass (finger)", "Electric Bass (pick)", "Fretless Bass", "Slap Bass 1", "Slap Bass 2", "Synth Bass 1", "Synth Bass 2",
    "Violin", "Viola", "Cello", "Contrabass", "Tremolo Strings", "Pizzicato Strings", "Orchestral Harp", "Timpani",
    "String Ensemble 1", "String Ensemble 2", "SynthStrings 1", "SynthStrings 2", "Choir Aahs", "Voice Oohs", "Synth Voice", "Orchestra Hit",
    "Trumpet", "Trombone", "Tuba", "Muted Trumpet", "French Horn", "Brass Section", "SynthBrass 1", "SynthBrass 2",
    "Soprano Sax", "Alto Sax", "Tenor Sax", "Baritone Sax", "Oboe", "English Horn", "Bassoon", "Clarinet",
    "Piccolo", "Flute", "Recorder", "Pan Flute", "Blown Bottle", "Shakuhachi", "Whistle", "Ocarina",
    "Lead 1 (square)", "Lead 2 (sawtooth)", "Lead 3 (calliope)", "Lead 4 (chiff)", "Lead 5 (charang)", "Lead 6 (voice)", "Lead 7 (fifths)", "Lead 8 (bass + lead)",
    "Pad 1 (new age)", "Pad 2 (warm)", "Pad 3 (polysynth)", "Pad 4 (choir)", "Pad 5 (bowed)", "Pad 6 (metallic)", "Pad 7 (halo)", "Pad 8 (sweep)",
    "FX 1 (rain)", "FX 2 (soundtrack)", "FX 3 (crystal)", "FX 4 (atmosphere)", "FX 5 (brightness)", "FX 6 (goblins)", "FX 7 (echoes)", "FX 8 (sci-fi)",
    "Sitar", "Banjo", "Shamisen", "Koto", "Kalimba", "Bag pipe", "Fiddle", "Shanai",
    "Tinkle Bell", "Agogo", "Steel Drums", "Woodblock", "Taiko Drum", "Melodic Tom", "Synth Drum", "Reverse Cymbal",
    "Guitar Fret Noise", "Breath Noise", "Seashore", "Bird Tweet", "Telephone Ring", "Helicopter", "Applause", "Gunshot"
};

const char* gmCategory(int family) {
    static constexpr const char* categories[16]{
        "Piano", "Chromatic Percussion", "Organ", "Guitar", "Bass", "Strings", "Ensemble", "Brass",
        "Reed", "Pipe", "Synth Lead", "Synth Pad", "Synth Effects", "Ethnic", "Percussive", "Sound Effects"
    };
    return categories[std::clamp(family, 0, 15)];
}
} // namespace

const char* gmProgramName(int program) {
    return kGmNames[static_cast<size_t>(std::clamp(program, 0, 127))];
}

InstrumentProfile makeGmInstrument(int program) {
    program = std::clamp(program, 0, 127);
    const int family = program / 8;
    const int variation = program % 8;

    // These are analytically generated GM-inspired timbres. The four original
    // profiles are used as physically-informed starting points, then each patch
    // receives a distinct spectral/envelope/body configuration.
    static const InstrumentProfile piano = makeDefaultPiano();
    static const InstrumentProfile electric = makeElectricPiano();
    static const InstrumentProfile organ = makeDrawbarOrgan();
    static const InstrumentProfile guitar = makeNylonGuitar();

    const InstrumentProfile* source = &piano;
    switch (family) {
        case 1: case 14: case 15: source = &electric; break;
        case 2: case 5: case 6: case 7: case 8: case 9: case 10: case 11: case 12:
            source = &organ; break;
        case 3: case 4: case 13: source = &guitar; break;
        default: break;
    }
    InstrumentProfile p = *source;
    p.name = gmProgramName(program);
    p.category = gmCategory(family);
    p.library = "SFIM Procedural GM-inspired bank";
    p.qualityScore = 0.45f; // designed model, not a measured instrument library
    p.exciter.family = family;
    p.exciter.transientAmp = 0.0f;
    p.exciter.modulationDepth = 0.0f;
    switch (family) {
        case 1: case 14: // struck bars / mallet-like attacks
            p.exciter.transientAmp = 0.018f; p.exciter.transientHz = 4200.0f;
            p.exciter.transientQ = 1.1f; p.exciter.transientT60 = 0.045f;
            break;
        case 3: // plucked guitars
            p.exciter.pluckPosition = 0.19f + 0.018f * variation;
            p.exciter.transientAmp = 0.014f; p.exciter.transientHz = 3200.0f;
            p.exciter.transientT60 = 0.024f;
            break;
        case 4: case 13: // bass and ethnic plucked strings
            p.exciter.pluckPosition = 0.13f + 0.014f * variation;
            p.exciter.transientAmp = 0.009f; p.exciter.transientHz = 2100.0f;
            p.exciter.transientT60 = 0.032f;
            break;
        case 5: // bowed strings: controlled bow-pressure micro-variation
            p.exciter.modulationDepth = 0.008f + 0.0012f * variation;
            p.exciter.modulationRate = 4.4f + 0.22f * variation;
            p.exciter.transientAmp = 0.003f; p.exciter.transientHz = 1300.0f;
            p.exciter.transientT60 = 0.055f;
            break;
        case 6: // ensemble: slow shared-energy swell
            p.exciter.modulationDepth = 0.004f + 0.0005f * variation;
            p.exciter.modulationRate = 0.22f + 0.035f * variation;
            break;
        case 7: // brass lip onset
            p.exciter.transientAmp = 0.022f; p.exciter.transientHz = 1800.0f;
            p.exciter.transientQ = 0.9f; p.exciter.transientT60 = 0.065f;
            break;
        case 8: // reed onset
            p.exciter.transientAmp = 0.016f; p.exciter.transientHz = 2500.0f;
            p.exciter.transientQ = 1.3f; p.exciter.transientT60 = 0.04f;
            break;
        case 9: // breath edge for pipe / flute family
            p.exciter.transientAmp = 0.012f; p.exciter.transientHz = 5200.0f;
            p.exciter.transientQ = 0.8f; p.exciter.transientT60 = 0.09f;
            break;
        case 11: // pad: very slow, shallow level movement
            p.exciter.modulationDepth = 0.0035f + 0.00035f * variation;
            p.exciter.modulationRate = 0.12f + 0.02f * variation;
            break;
        case 12: case 15: // effects and unpitched/noise-like GM programs
            p.exciter.transientAmp = family == 15 ? 0.045f : 0.025f;
            p.exciter.transientHz = family == 15 ? 6200.0f : 3600.0f;
            p.exciter.transientQ = 0.7f; p.exciter.transientT60 = 0.11f;
            break;
        default: break;
    }

    const bool sustaining = family == 2 || family == 5 || family == 6 || family == 7 ||
                            family == 8 || family == 9 || family == 10 || family == 11;
    p.sustaining = sustaining;
    p.hammered = family == 0;
    p.lowestUndamped = sustaining ? 128 : (family == 0 ? 90 : 128);

    const double spectralTilt = -0.42 + 0.12 * variation + 0.035 * (family % 4);
    const double brightness = 0.72 + 0.085 * variation;
    const double decayScale = (sustaining ? 1.15 : 0.72) + 0.12 * variation;
    const double attackAdd = sustaining ? (2.0 + variation * 2.2) : (variation * 0.45);
    const double releaseScale = sustaining ? (1.2 + variation * 0.16) : (0.72 + variation * 0.09);
    const double inharmonicScale = family == 1 || family == 14 ? (1.0 + variation * 0.45) : 1.0;
    const double detune = (family == 5 || family == 6 || family == 11) ? (0.3 + variation * 0.24) : 0.0;

    for (auto& note : p.notes) {
        note.attackMs = static_cast<float>(std::clamp(double(note.attackMs) + attackAdd, 0.0, 250.0));
        note.releaseT60 = static_cast<float>(std::clamp(double(note.releaseT60) * releaseScale, 0.01, 20.0));
        note.inharmonicity = static_cast<float>(std::clamp(double(note.inharmonicity) * inharmonicScale, 0.0, 0.05));
        note.detuneCents = static_cast<float>(std::clamp(double(note.detuneCents) + detune, 0.0, 20.0));

        double energy = 0.0;
        for (int h = 1; h <= note.partialCount; ++h) {
            auto& partial = note.partials[static_cast<size_t>(h - 1)];
            const double order = double(h);
            double shape = std::pow(order, spectralTilt);
            if (family == 1) {
                // Mallet/bell families: stronger upper inharmonic modes.
                shape *= 0.78 + 0.42 * std::abs(std::sin(order * (0.31 + 0.025 * variation)));
                partial.cents = static_cast<float>(std::clamp(double(partial.cents) + (order - 1.0) * (1.5 + variation * 0.65), -200.0, 200.0));
            } else if (family == 7 || family == 8) {
                // Brass/reed-like spectra emphasize odd/even harmonic structure.
                shape *= (h & 1) ? (1.08 + variation * 0.025) : (0.76 + variation * 0.035);
            } else if (family == 9) {
                // Flute/pipe family: keep the fundamental dominant.
                shape *= 1.0 / (1.0 + 0.12 * (h - 1));
            } else if (family == 10 || family == 11) {
                // Synth lead/pad: deliberately stable, smooth spectra.
                shape *= 0.92 + 0.08 * std::cos(order * (0.18 + variation * 0.01));
            }
            partial.amp = static_cast<float>(std::clamp(double(partial.amp) * shape * brightness, 0.0, 4.0));
            partial.t60Fast = static_cast<float>(std::clamp(double(partial.t60Fast) * decayScale, 0.005, 120.0));
            partial.t60Mid = static_cast<float>(std::clamp(double(partial.t60Mid) * decayScale, 0.005, 120.0));
            partial.t60Slow = static_cast<float>(std::clamp(double(partial.t60Slow) * decayScale, 0.005, 120.0));
            partial.midMix = static_cast<float>(std::clamp(double(partial.midMix) + (sustaining ? 0.03 : -0.02) + variation * 0.004, 0.0, 0.3));
            partial.slowMix = static_cast<float>(std::clamp(double(partial.slowMix) + (sustaining ? 0.12 : -0.04) + variation * 0.012, 0.0, 0.85));
            if (partial.midMix + partial.slowMix > 0.95f) partial.midMix = 0.95f - partial.slowMix;
            energy += double(partial.amp) * partial.amp;
        }
        // Keep perceived loudness in a predictable range after spectral shaping.
        const double norm = 1.0 / std::sqrt(std::max(energy, 1.0e-12));
        const double target = 0.85 + variation * 0.018;
        for (int h = 0; h < note.partialCount; ++h)
            note.partials[static_cast<size_t>(h)].amp = static_cast<float>(note.partials[static_cast<size_t>(h)].amp * norm * target);
        for (auto& noise : note.noiseAmp) noise = static_cast<float>(std::clamp(double(noise) * (0.35 + variation * 0.12), 0.0, 2.0));
        note.noiseT60 = static_cast<float>(std::clamp(double(note.noiseT60) * (0.65 + variation * 0.12), 0.001, 10.0));
    }

    // Shift and recolour the modal body per patch while staying inside the
    // validated frequency/Q/gain limits.
    const double bodyShift = std::pow(2.0, (variation - 3.5) / 24.0);
    for (auto& mode : p.body) {
        mode.hz = static_cast<float>(std::clamp(double(mode.hz) * bodyShift, 10.0, 19000.0));
        mode.q = static_cast<float>(std::clamp(double(mode.q) * (0.82 + variation * 0.055), 0.3, 500.0));
        mode.gain = static_cast<float>(std::clamp(double(mode.gain) * (0.72 + variation * 0.07), 0.0, 4.0));
    }
    p.space.reverbT60 = static_cast<float>(std::clamp(double(p.space.reverbT60) * (0.8 + variation * 0.16), 0.05, 20.0));
    p.space.reverbMix = static_cast<float>(std::clamp(double(p.space.reverbMix) + (family == 11 ? 0.16 : 0.035 * variation), 0.0, 1.0));
    p.mechanical.keyOffAmp *= family == 0 ? 1.0f : 0.35f;
    p.mechanical.pedalAmp *= family == 0 ? 1.0f : 0.25f;
    p.mechanical.thumpAmp *= family == 0 ? 1.0f : 0.3f;
    p.sortNotes();
    return p;
}

} // namespace sfim
