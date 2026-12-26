# Stage 17 — calibrated string/bridge playback boundary

## Scope

Stage 17 connects the Stage 16 reciprocal multi-port bridge mobility model to the audible playback path. Only explicitly mapped and calibrated notes are routed through the new boundary. All other notes retain the legacy direct-audio path.

This is a reduced-order Thevenin source/load connection at the bridge ports. It is a meaningful step beyond a post-mix resonator coloration, but it is not a full nonlinear string/bridge/soundboard digital twin and it does not inject reflected waves back into every additive partial oscillator state.

## Profile v9 routing and calibration

`.sfim` v9 adds:

- `NoteModel.bridgePort`: `-1` leaves a note on the legacy path; `0..portCount-1` maps it to a measured bridge port.
- `CoupledBridgePort.audioVelocityScaleMPerS`: calibrated metres/second represented by one full-scale normalized synthesized source sample at that port. A zero scale disables playback coupling.

Versions v1–v8 migrate with `bridgePort=-1` and scale zero. Migration does not infer a physical route or an audio-to-SI calibration.

A mapped note is accepted only when the profile contains a valid reciprocal multi-port bridge model, the selected port has a positive finite scale, and the note contains nonzero-provenance string tension and linear density. The route therefore requires explicitly supplied/user or measured physical string parameters.

## Reduced-order string source

For each mapped voice, the source impedance is approximated by the lossless-string characteristic mechanical impedance:

`Zs = sqrt(T * mu) * stringCount`

where `T` is string tension (N), `mu` is linear density (kg/m), and `stringCount` is the parallel unison count. This is an ideal-string approximation; it omits frequency-dependent losses, finite speaking-length reflections, duplex sections and wound-string core/winding dynamics.

The free endpoint-velocity source is formed from the voice's normalized mono output and the calibrated port scale:

`Vfree_i[n] = 0.5 * (left_i[n] + right_i[n]) * audioVelocityScaleMPerS`

The current partial bank remains the free-running source waveform. Its internal partial states are not modified by a distributed reflected-wave solution. The port source impedance provides the reduced-order loading seen at the bridge boundary.

## Multi-voice port aggregation

Voices mapped to the same mechanical port are represented as parallel Thevenin sources. Their equivalent parameters are:

`Zeq = sum_i(Zs_i)`

`Veq = sum_i(Zs_i * Vfree_i) / Zeq`

The engine collects each voice's `Zs_i * Vfree_i` contribution and its direct stereo contribution in worker-private scratch buses. Worker buses are merged deterministically before the port solve. Unmapped voices on the same channel are not removed from the direct signal.

## Implicit bridge termination

The modal bridge bank has a free state-velocity response `Vstate` and a precomputed Tustin feedthrough matrix `D`. During one sample interval:

`Vbridge = Vstate + D * F`

`F = Zeq * (Veq - Vbridge)`

For multiple ports this is solved as a fixed-size symmetric positive-definite system using the transformed matrix:

`(I + sqrt(Z) * D * sqrt(Z)) * g = sqrt(Z) * (Veq - Vstate)`

`F = sqrt(Z) * g`

The force-gain matrix is cached while the per-port source impedances remain unchanged. The sample loop uses fixed-size arrays and performs no allocation or locking. `MultiPortBridgeBank` remains limited to eight ports and 24 retained modes.

The loaded bridge velocity is converted back through the calibrated port scale, spatially panned using port X coordinates, and substituted for the direct stereo signal of mapped voices. The resulting channel signal then continues through the existing body/soundboard modal, sympathetic-string and reverb stages. When no mapped voices or bridge tail are active, the coupled bridge solver is skipped.

## Realtime workspace

`Engine::prepare()` allocates worker and merge buses for the actual number of persistent workers rather than always reserving the maximum worker count. The audio callback only uses these preallocated buffers and fixed-size local arrays. `Engine::realtimeWorkspaceBytes()` reports worker/merge scratch size, excluding voices and other DSP state. On the validation host, a two-worker Engine reported approximately 0.38 MiB of this scratch.

A dedicated synthesis regression monitors the global allocation counter while a calibrated mapped note is started, rendered, released and allowed to decay. The mapped playback path passed without allocation in `Engine::process()`. The existing single-thread/multithread parity test also passes.

## Synthetic validation and performance

The Stage 17 fixture contains a synthetic two-port bridge model and one mapped MIDI note. It checks profile v9 serialization, v8 migration without fabricated routing, the Thevenin continuity relation `Vfree - Vloaded = F/Z`, source-work accounting, finite loaded audio, and a difference from the legacy unconnected output. Synthetic fixture values are not measurements of a real piano.

The end-to-end stress benchmark uses 352 active voices spread over 16 MIDI channels, an eight-port/24-mode bridge model, two workers, AVX2, 48 kHz and 256-sample blocks. Five Linux-host runs gave:

- GCC 14.2 median mean block time: about 3.87 ms; median p95: about 5.49 ms.
- Clang 17 median mean block time: about 4.47 ms; median p95: about 6.95 ms.
- The 256-sample deadline is 5.333 ms. Tail latency and scheduler outliers exceeded this deadline, so hard real-time at 352 mapped voices is not claimed.

## Known limitations

1. The source impedance is the ideal lossless-string characteristic approximation `sqrt(T*mu)` multiplied by unison count, not a measured frequency-dependent string driving-point impedance.
2. The partial oscillator states generate a free velocity waveform; the bridge force is solved at the shared boundary, but reflected waves are not propagated back into each partial oscillator's internal state. A distributed waveguide/string-state feedback model remains future work.
3. The port velocity scale must be measured or explicitly calibrated for each port. Built-in GM-inspired profiles have no such calibration and remain on the legacy path.
4. Program/profile changes while old mapped voices are still active can change the channel's shared bridge model; a future profile-generation bank or controlled crossfade is needed for seamless per-voice bridge-model snapshots.
5. No calibrated physical piano FRFs, real instrument listening comparisons, Windows MSVC, JUCE GUI/Standalone/VST3, pluginval or DAW tests were available in this environment. The dedicated Stage 17 core smoke passed with ASan/UBSan and leak detection enabled; the full sanitizer suite was not run.

## Validation summary

- GCC 14.2 Release: all 15 CTest groups passed in split runs.
- Clang 17 Release + AVX2: all 15 CTest groups passed in split runs.
- Synthesis allocation regression: passed for mapped playback.
- Stage 17 core smoke: passed profile routing, passive Thevenin termination and audible Engine integration.
- ASan/UBSan: full Stage 17 suite not run.
