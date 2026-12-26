# Stage 15 — Bridge point mobility and bounded real-time coupling

## Scope

Stage 15 adds an explicit bridge point-mobility path between the synthesized string sum and the Stage 14 soundboard modal bank. It consumes existing calibrated impact-FRF records; it does not infer force from ordinary piano WAV recordings.

## Measurement input

The fitter requires a sensor row from the existing impact FRF CSV with:

- `response_kind = 1` (velocity/force, SI units m/s/N)
- sensor axis equal to the configured `requiredAxis` (default Z / board-normal)
- sensor position within `maximumPointDistanceM` (default 35 mm) of the impact excitation coordinate
- coherence above threshold across the fitted band

A remote roving-response accelerometer or acceleration/force FRF is not silently accepted as driving-point mobility. If no co-located point velocity sensor exists, fitting fails with an actionable message. The current CSV format itself is unchanged.

## Effective single-DOF estimates

For an isolated SDOF mode with mechanical impedance `Z(jw) = c + j(wm - k/w)`, the velocity/force mobility is `H_vF = 1/Z`. At resonance, `|H_vF| ~= 1/c`; using the measured -3 dB bandwidth to estimate Q gives:

- `c ~= 1 / |H_peak|` (N s/m)
- `m ~= Q / (w0 * |H_peak|)` (kg)
- `k ~= Q * w0 / |H_peak|` (N/m)

These are effective modal equivalents under an isolated, lightly coupled SDOF assumption. Closely spaced modes, multiple simultaneous inputs, sensor-axis mismatch, non-collocated sensors, nonlinearity, or unresolved bandwidth invalidate or bias this interpretation. The fitter rejects peaks whose derived values exceed safety bounds. It does not claim to identify the full distributed bridge impedance or boundary conditions.

## Profile v7

The fitted `BridgeModel` is stored in `.sfim` version 7; Stage 16 profile v8 retains this block and adds a separate reciprocal multi-port model. It contains source provenance, bounded mix, confidence heuristic and up to 24 `BridgeMode` values. Each mode retains resonance Hz, Q, measured peak mobility, effective modal mass/damping/stiffness, relative weight, and confidence heuristic. Versions 1–6 migrate with an empty point-mobility bridge model; Stage 16 v8 adds the multi-port block without changing these point-mobility equivalents. Legacy versions do not receive invented measured values.

## Real-time approximation

`BridgeMobilityBank` is configured off the audio thread. It builds up to 24 fixed resonators and normalized peak-mobility weights. For a configured mix `eta`, the audio path uses:

`y[n] = (1 - eta) x[n] + eta * sum_j(w_j * R_j{x}[n])`, with `sum(w_j)=1`.

This is a bounded, allocation-free modal coloration / transfer approximation. It is not the absolute mechanical force-to-velocity transfer function and it is not a state-space bridge FEM. The default/legacy profile has no modes and is an exact pass-through. A runtime reset clears resonator history while retaining the adopted model; profile reconfiguration clears and rebuilds the filter bank.

The engine routes the mono string sum through this bridge approximation before the soundboard ModalBank and sympathetic-string bank. Thus the Stage 15 bridge stage conditions the excitation passed to the subsequent radiating models; it does not replace Stage 14 soundboard radiation. `reset()` clears resonator history but retains the adopted configuration, so channel All Sound Off does not silently disable the bridge model. Invalid sample rates or non-finite mode values leave the bank in safe transparent bypass.

## Measurement Studio

After importing calibrated impact FRF CSV and completing a note-library measurement, `Fit bridge mobility...` fits the bridge model and applies it to the measured profile. It reports the number of accepted point-mobility setups/modes. The profile must then be registered/saved to preserve it. Starting a new note-library measurement clears the previously fitted in-memory bridge model so a calibration cannot be accidentally carried over to a different target instrument. If no suitable velocity/force sensor exists near an excitation point, the operation refuses to fabricate a bridge model. The Measurement Studio action controls are arranged in two rows so the full action set fits the 1100 px default editor width. The JUCE UI source was updated but not compiled in the current Linux environment.

## Validation

The Stage 15 synthetic fixture uses a known point-mobility resonance to check frequency, Q and the derived effective SDOF parameters; it verifies profile v7 persistence, v6 migration without fabricated bridge data, bounded real-time output, transparent legacy bypass, and rejection of acceleration/force-only data. This validates code paths against a synthetic fixture, not a real piano bridge.

## Real-time bridge-stage benchmark

A dedicated benchmark processes 16 bridge banks × 24 resonators × 256 samples at 48 kHz over 400 blocks. On the current Linux host: GCC 14.2 measured mean 143.547 µs, p95 235.526 µs and maximum 537.222 µs; Clang 17 measured mean 127.945 µs, p95 189.626 µs and maximum 2714.51 µs. The benchmark measures the bridge stage only, excluding voice rendering, soundboard modes, reverb, host callbacks and device scheduling. It is not a whole-engine deadline guarantee.

## Validation state

GCC 14.2 Release and Clang 17 Release+AVX2 each passed all 12 CTest groups in split invocations (the long regression/measurement suites were kept separate from the newer stage smoke tests). GCC Debug ASan/UBSan built and ran `Stage15CoreSmoke` with leak detection and `UBSAN_OPTIONS=halt_on_error=1`. The complete sanitizer suite was not run. A synthetic point-mobility fixture validates the fitter and SDOF formulas; no real calibrated piano bridge FRF was available. Windows MSVC, JUCE GUI/Standalone/VST3, pluginval, DAW and physical audio/MIDI device verification remain outstanding.
