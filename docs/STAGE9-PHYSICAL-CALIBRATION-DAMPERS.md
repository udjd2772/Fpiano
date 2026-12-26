# Stage 9 — physical string calibration and continuous damper transitions

## Scope and limitations

Stage 9 does not claim a complete finite-element piano model. It adds a path for geometry/material inputs to be kept separate from audio-derived estimates, a first-order physical inversion for uniform strings, and time-continuous damper behavior. Geometry is never inferred from a single close-miked audio recording alone.

## 1. Physical calibration path

`src/DSP/StringPhysics.h` implements the uniform-string approximation:

- The analyzer's fitted stiff-string model normalizes the measured fundamental as `fMeasured = fIdeal * sqrt(1 + B)`. Therefore `fIdeal = fMeasured / sqrt(1 + B)` is used before tension inversion.
- `T = 4 * L^2 * fIdeal^2 * mu` for tension from speaking length and linear density.
- `B = pi^2 * E * I / (T * L^2)` with circular-wire `I = pi * d^4 / 64`.
- If E is not supplied, an effective modulus can be inferred from measured inharmonicity B and known geometry.
- If E is supplied, the report contains the relative discrepancy between predicted and measured B.

The equations omit wound-string construction, nonuniform core/winding geometry, duplex segments, bridge impedance and soundboard mobility. An inferred modulus is an effective model parameter, not a material assay.

`AnalysisSettings::stringPhysicsProvider` is an optional non-realtime callback. It returns only known geometry/material information for a key and must label provenance as `1` (user-supplied) or `2` (measured). The analyzer derives tension and, where possible, an effective modulus from the audio-measured f0 and inharmonicity. Reports keep the estimated tension, effective modulus, residual and confidence separate from the waveform-measured values. The physical confidence is a heuristic quality score derived from the audio confidence and inharmonicity-fit quality; it is not a statistically calibrated probability. If the geometry is unavailable or out of range, physical inversion is skipped with a warning.

The provider API is available to `MeasurementJob` through `AnalysisSettings`; the Measurement Studio UI does not yet expose geometry entry fields.

## 2. Profile format v5

Each `NoteModel` can carry optional speaking length, linear density, wire diameter, Young's modulus, derived tension, relative inharmonicity residual, confidence and geometry provenance. Physical values are key-specific and therefore retain the nearest measured/user-specified geometry rather than being linearly interpolated across unlike string gauges.

The mechanical profile adds damper contact time, damper release time, pressure multiplier and frequency-dependent additional loss. Versions 1–4 migrate with safe damper defaults and no invented physical geometry. All new fields are range-validated and included in the profile CRC payload.

## 3. Continuous damper behavior

A MIDI key release or sustain pedal movement sets a target damping amount. `Voice::advanceDamper` approaches that target with an exponential time constant selected from the profile's damper-contact or damper-release time. The SIMD coefficient bank is updated once per render chunk, not per sample, so no allocation or lock is introduced in the audio callback.

The sympathetic waveguide bank now smooths loop-gain changes over an 8 ms time constant when its damper state changes. This avoids an abrupt coefficient discontinuity in a ringing sympathetic string.

The existing CC64/CC66 channel-scoped capture logic remains unchanged; this stage changes the acoustic transition after pedal/key state updates, not MIDI capture semantics.

## 4. Tests

Added tests cover:

- tension and effective modulus inversion from known uniform-string geometry;
- analyzer propagation of user-supplied geometry provenance and confidence;
- profile v5 round-trip of physical calibration and damper values;
- v4 migration without invented physical data;
- release behavior for distinct damper contact times;
- smooth waveguide loop-gain transition after damper movement.

## 5. Known limitations

- Physical geometry entry is API-only; no Measurement Studio input panel exists yet.
- The current geometry model is a uniform solid-wire approximation; wound bass strings and composite cores need separate structures.
- Damper action is represented as a smoothed decay coefficient, not a detailed felt-string contact simulation with measured pressure/position.
- Real instrument geometry, wire gauges, hammer force, damper timings and bridge mobility have not been supplied or measured. No generated defaults are labeled as measured.
- Windows MSVC/JUCE Standalone/VST3, pluginval, actual MIDI/audio devices and listening tests remain unverified.
