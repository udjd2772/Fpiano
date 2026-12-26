# Stage 7 — three-component partial decay model

## Purpose

Stage 6 measured partial decay with a single or two-slope dB fit. That representation could not reliably preserve a fast hammer/string transient, a medium soundboard/string decay, and a long aftersound at the same time. Stage 7 extends the per-partial envelope to a non-negative mixture of three exponentials.

For each partial, the amplitude envelope is:

`A(t) = A0 * [wf * exp(-ln(1000)*t/Tfast) + wm * exp(-ln(1000)*t/Tmid) + ws * exp(-ln(1000)*t/Tslow)]`

where `wf = 1 - wm - ws`, all weights are non-negative, and T60 values are measured in seconds. This is a parallel exponential mixture, not three sequential envelope phases.

## Measurement engine

- Retains the existing spectral/phase-based partial frequency, inharmonicity and decay analysis.
- Fits a compact logarithmic dictionary of T60 candidates with non-negative three-parameter least squares.
- Includes the existing fast/slow two-slope estimates as adaptive candidate values so atypical measured instruments are not forced onto the fixed grid.
- Precomputes the basis Gram matrix and data projections once per partial. Each candidate triple is then solved/scored from cached dot products rather than rescanning all envelope samples; the fixed candidate dictionary was reduced to 10 values plus adaptive fast/slow estimates.
- Accepts a three-component fit only when the linear-amplitude residual improves by at least 1.5% against the two-component baseline and each retained component has meaningful energy. This limits noise overfit and avoids pointless third-stage work.
- Stores the fitted fast/mid/slow T60 values and mid/slow weights on each partial. The fast weight is implicit (`1 - midMix - slowMix`).

## Synthesis engine

- `PartialState` now contains three envelope accumulators and three per-sample decay coefficients.
- Both Scalar and AVX2 kernels sum the three active components while keeping one shared phase accumulator per partial lane.
- The audio callback performs no new allocations for the extra envelope component.
- The double-precision phase tracker and 1,024-sample SIMD phase re-anchor from Stage 6 are retained.

## Profile format

`.sfim` profile format is now version 3. Each partial is stored as:

`[amp, cents, T60fast, T60mid, T60slow, midMix, slowMix, phase]`

Version 1 and version 2 profiles remain readable. Legacy two-component envelopes are mapped to `midMix = 0` and use the geometric mean of fast/slow T60 as a neutral unused middle time constant. Saving always writes version 3.

## Validation

- A synthetic three-component note uses target T60 values of 0.10 s, 0.85 s and 5.5 s with 0.22 middle and 0.28 slow weights.
- Measurement recovery is tested within 25 ms, 180 ms and 800 ms respectively, with weight tolerances of 0.06.
- Profile v3 round-trip and v1/v2 migration are regression-tested.
- GCC 14.2 Release and Clang 17 Release both pass the complete CTest suite (7/7). The source contains 81 registered test cases across the seven CTest groups.
- Scalar and AVX2 kernels are compared by the DSP suite when AVX2 is available.

## Scope and limitations

This stage improves measured time-varying partial envelopes. It does not yet implement a fully coupled nonlinear hammer/string contact solver, time-varying bridge impedance, spatially distributed soundboard radiation, or a complete pedal/damper contact model. It does not claim that an arbitrary acoustic instrument can be measured or reproduced with 100% fidelity. Real instrument recordings, calibrated microphones, repeatable velocity/round-robin captures, and listening validation remain necessary.

## Performance notes

Measurements below are from a Linux container and are not Windows real-time guarantees.

- Measurement quick benchmark (2.5 s synthetic note, 32 partials, 3 repeats): 122.487 ms mean / 123.821 ms p95. The same quick setup before Gram-matrix/candidate-count optimization measured 144.727 ms mean / 176.849 ms p95, a 15.4% mean reduction. A separate 15-repeat run measured 123.976 ms mean / 133.161 ms p95, with 0.00000-cent mean absolute tuning error.
- Synthesis quick benchmark (48 kHz, 256-sample block, 384 active voices, AVX2): one worker 3.966 ms mean / 8.280 ms observed max; two workers 2.378 ms mean / 3.377 ms observed max. The block deadline is 5.333 ms. The two-worker quick run stayed within the deadline, but the one-worker maximum exceeded it. Runtime scheduling and host hardware can change tail latency; no hard real-time guarantee is claimed.
- The three-component model increases per-partial arithmetic. The target Windows hardware still requires profiling, stress tests and device/DAW validation.
