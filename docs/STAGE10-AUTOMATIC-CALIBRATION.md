# Stage 10 — Automatic source-guided envelope calibration

## Purpose

Stage 9 measured a note model and registered it as a preset. Stage 10 adds a bounded refinement pass that compares each measured partial's multi-window source envelope with the SFIM three-component decay model before the note enters the assembled instrument profile.

The process is offline and runs on measurement worker threads. It is not called from the audio callback.

## Processing flow

1. Decode a mapped source recording.
2. Analyze pitch, inharmonicity, partial amplitudes, decay components, stereo perspective and noise as before.
3. Select the analysis channel recorded by the analyzer (falling back to the highest-energy channel if unavailable).
4. Probe each audible partial at up to twelve post-onset time windows from 45 ms to 2.2 s.
5. Fit the three T60 values, middle/slow energy mix and partial amplitude using bounded coordinate descent.
6. Retain an update only when that partial's robust envelope error improves by more than 0.08 dB and the aggregate accepted update improves by more than 0.05 dB.
7. Run the optional resynthesis verifier against the calibrated model, then add the model to the measured instrument profile.

## Constraints and safety rails

- Calibration is skipped for low-confidence note measurements.
- Partial gain correction is limited by `calibrationMaxCorrectionDb` (default ±4 dB; hard-limited to ±8 dB).
- T60 values and mix ratios are range-limited and energy weights remain non-negative.
- Insufficient or noisy windows are skipped rather than filled with guessed values.
- If the fit does not improve stably, the original analyzer output is retained.
- Calibration modifies only partial envelope parameters and level. It does not infer new geometry, material properties, bridge coupling, body modes, microphone position, or room acoustics.
- No source PCM is stored in the instrument profile; only the resulting numeric parameters are retained.

## UI

Measurement Studio now exposes an `Auto calibrate` toggle. It is enabled by default. Unchecking it preserves the Stage 9 analysis-only behavior. The existing `Compare with original` verifier remains a separate optional end-to-end resynthesis metric.

## Reporting

The measurement quality report states how many notes and partials were refined and the mean reduction in the multi-window envelope error. Per-note reports carry before/after envelope error, accepted correction state and changed-partial count.

These envelope errors are an objective model-fit metric, not a perceptual listening score. The optional resynthesis verifier remains a separate metric and is also not a listening test.

## Validation

Two new measurement tests cover:
- recovery after deliberate partial-level and triple-decay perturbations;
- confidence gating, confirming low-confidence input is not accepted for calibration.

The integration pipeline also checks that the automatic-calibration stage is reported after MeasurementJob completion.

## Measured benchmark (Linux container)

The dedicated calibration benchmark used 13 audible partials, three warm-up analyses outside the timed section, and 15 timed refinement runs on the same synthetic source recording:

| Compiler | Mean | p95 | Accepted runs |
|---|---:|---:|---:|
| GCC Release | 2.068 ms | 2.456 ms | 15/15 |
| Clang 17 Release + AVX2 | 2.333 ms | 2.722 ms | 15/15 |

These are offline refinement costs for one note in this benchmark fixture, not real-time audio callback costs and not a guarantee for a dense 64-partial recording.
