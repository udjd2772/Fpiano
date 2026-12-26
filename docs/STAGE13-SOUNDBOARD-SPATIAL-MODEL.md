# Stage 13 — Soundboard Modal Estimation and Stereo Radiation

## Scope

Stage 13 extends the Stage 12 measurement and synthesis pipeline from a coarse mono body-residual summary to a higher-resolution, stereo-aware modal estimate. The estimate is derived from ordinary note recordings; it is not a direct impact-hammer/modal-tap measurement and must not be described as a measured finite-element model of a piano soundboard.

## Analysis representation

- The body residual grid is now 384 logarithmic bins at 48 bins/octave, beginning at 50 Hz (upper edge approximately 12.6 kHz).
- Tonal partial neighbourhoods are excluded from the residual estimate so that persistent body resonances are less likely to be confused with individual string harmonics.
- Stereo recordings additionally retain left and right residual magnitude grids and a right-relative-to-left phase estimate per bin.
- The phase estimate is formed from the complex spectra in the same fixed-origin analysis window. It describes a local inter-channel phase relationship near a candidate mode; it is not a full room or microphone impulse response.
- Mono records and legacy Stage 12 datasets remain valid. New stereo arrays are optional.

## Cross-key modal extraction

MeasurementJob pools residual profiles over distinct MIDI keys, rather than treating one note's string partials as a global body mode. It looks for persistent local peaks across keys, applies a prominence threshold and non-maximum suppression, and requires sufficient key coverage before promoting a candidate.

For each accepted candidate:

- modal centre frequency comes from the high-resolution log-frequency grid with local peak interpolation;
- Q is estimated from the interpolated -3 dB width and bounded to a stable range; when a width cannot be resolved, a conservative fallback is used and confidence is reduced;
- left/right radiation balance is estimated from residual channel power and mapped to an equal-power pan coordinate;
- inter-channel phase is estimated with a weighted circular mean;
- confidence is a heuristic persistence/prominence score, not a calibrated probability;
- provenance `source=1` means estimated from broadband note residuals. It does not mean direct soundboard impact measurement. `source=2` remains reserved for direct measurement workflows.

No real piano recording set was supplied for this stage. Automated fitting was validated against deterministic synthetic stereo notes with a shared 1,777 Hz residual resonance. This verifies algorithm plumbing and expected recovery in the synthetic fixture, not the accuracy of a real instrument model.

## Synthesis path

`ModalBank` now applies each mode's gain, Q, stereo radiation balance, and local inter-channel phase. The phase offset is approximated with a first-order all-pass section whose coefficient is selected during profile configuration, not in the sample loop. Pan and phase are applied per mode after the modal resonator output is generated.

This is a compact modal/radiation approximation:

- the all-pass phase fit is local around the mode centre frequency, not broadband;
- pan is a two-channel radiation balance, not a 3-D radiation pattern;
- no measured microphone coordinates, room geometry, soundboard plate boundary conditions, bridge mobility matrix, or finite-element mesh are inferred;
- no multi-microphone time-of-arrival inversion is performed.

The engine continues to run the modal bank per MIDI channel and remains allocation-free in the audio processing loop.

## Format compatibility

- Instrument profile format remains version 5. Existing three-value body-mode entries `[hz, q, gain]` are accepted and receive `pan=-1` to preserve the legacy alternating stereo layout. New entries serialize the additional pan, phase, confidence and source fields.
- `.sfimdb` receives optional left/right residual and inter-channel phase arrays. Existing Stage 12 records without those arrays continue to load.
- Dataset grid validation accepts the new 384-bin representation while still accepting old 160-bin records.

## Verification

- GCC 14.2 Release: all 9 CTest groups passed, including `Stage13CoreSmoke`.
- Clang 17 Release + AVX2: all 9 CTest groups passed. Some groups were run separately to stay within execution limits.
- Stage 13 smoke under AddressSanitizer and UndefinedBehaviorSanitizer passed with leak detection and halt-on-error enabled.
- The full CTest suite was not run under sanitizers.
- Synthetic modal fixture: a common 1,777 Hz stereo residual mode was detected across 17 synthetic notes (MIDI 44–60), with estimated Q, pan, source and non-zero inter-channel phase.

### Measurement benchmark

Same synthetic workload for Stage 12 baseline and Stage 13, 2.5-second signal, 32 partials, 15 repetitions:

| Build | Mean | p95 | Notes/s |
|---|---:|---:|---:|
| Stage 12 baseline | 115.696 ms | 134.403 ms | 8.64 |
| Stage 13 | 112.990 ms | 120.412 ms | 8.85 |

The mean improved by approximately 2.3%; p95 improved by approximately 10.4% in this run. These are Linux synthetic benchmark results.

### 384-voice synthesis quick benchmark

48 kHz, 256 samples, AVX2; audio block deadline is 5.333 ms:

| Build | Workers | Mean | Observed maximum |
|---|---:|---:|---:|
| Stage 13 | 1 | 4.081 ms | 6.461 ms |
| Stage 13 | 2 | 2.431 ms | 6.186 ms |
| Stage 12 baseline | 1 | 4.025 ms | 6.044 ms |
| Stage 12 baseline | 2 | 2.353 ms | 10.754 ms |

The mean is below the deadline, but observed maximum spikes still exceed it at 384 voices. This is not a real-time guarantee. Lower polyphony/workloads should be profiled on the target Windows machine.

## Not verified / next work

- No real acoustic-piano measurement corpus or direct soundboard modal-impact dataset was available.
- JUCE GUI/Standalone/VST3 compilation, Windows MSVC, pluginval, audio/MIDI hardware, DAW operation and listening tests were not performed in this Linux environment.
- Full-suite ASan/UBSan was not run; only the Stage 13 smoke passed under sanitizers.
- The current spatial model is two-channel and local per mode. Stage 14 should focus on actual multi-microphone calibration, microphone coordinates, direct/room separation, bridge mobility and soundboard modal fitting from measured impulse/impact responses.
