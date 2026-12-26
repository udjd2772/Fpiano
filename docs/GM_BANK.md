# 128-Program Procedural GM-Inspired Bank

SFIM now exposes all 128 General MIDI program names in Bank 0 and generates a corresponding analytic `InstrumentProfile` for each program. The profiles are created from four physically-inspired source archetypes (acoustic piano, electric keyboard, sustained organ, and plucked-string/guitar), then varied using program-family spectral shaping, attack/decay/release, inharmonicity, detuning, modal-body, and noise parameters.

## Scope and compatibility

- Program numbers are 0–127; MIDI Program Change is zero-based in the engine API.
- Bank 0 (MSB=0, LSB=0) selects the procedural program bank.
- Non-zero bank selections safely fall back to Bank 0 program 0 until variation banks are implemented.
- Program names follow the conventional 128-entry GM naming order.
- The generated patches are **GM-inspired procedural patches, not a certified General MIDI sound set**. They are not sampled instruments, SoundFonts, GS/XG banks, or faithful recreations of all 128 instrument families.
- The current synthesis model remains partial/resonator based. Profile format v2 introduced family-specific analytic excitation: pluck-point spectral shaping, bounded bow/ensemble/pad pressure movement, and per-family resonant attack transients for mallet, brass, reed, pipe, and effects groups. Profile format v3 adds a measured/synthesized three-exponential partial decay model (fast, intermediate, slow). These are controlled approximations, not full finite-difference string, lip-reed, bow-friction, membrane, or sampled sound-effect simulations.

## Routing

Each MIDI channel has its own selected program or user-assigned profile. Program Change affects only the addressed channel. Existing voices keep the synthesis state copied when they started; subsequent notes use the newly selected patch. Channel body modes, sympathetic resonance, and FDN reverb are also routed per channel.

The 16-Part Mixer exposes per-channel patch selection, user preset assignment, level, pan, and reverb send. Channel program/profile and mixer values are embedded in plugin state so a DAW project can restore the setup.

## Next quality steps

1. Replace the current analytic family exciter approximations with dedicated physical models (bow friction, brass lip/reed, struck membrane and mallet bars).
2. Add variation banks and explicit Bank Select persistence.
3. Add per-channel EQ and more effect sends.
4. Add a MIDI/host-state round-trip integration test once the JUCE target can be built in CI.
5. Perform listening tests and compare against licensed reference material; no such subjective comparison is claimed by the present automated tests.
