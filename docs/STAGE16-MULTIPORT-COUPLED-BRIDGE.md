# Stage 16 — Reciprocal multi-port bridge state-space model

## Purpose and scope

Stage 15 fitted isolated point-mobility resonators. Stage 16 adds the data format, modal fitter and real-time state-space API for a reciprocal multi-port bridge mobility matrix. It is a low-order modal reduction from calibrated force-to-velocity FRFs, not a finite-element model and not a full bidirectional string/soundboard digital twin.

## Measurement interchange CSV

The strict CSV begins with:

```text
SFIM_MULTIPORT_MOBILITY,1
sample_rate,48000
fft_size,8192
port,P0,x_m,y_m,z_m
port,P1,x_m,y_m,z_m
port,P2,x_m,y_m,z_m
frf,bin,drive,response,real_m_per_n_s,imag_m_per_n_s,coherence
```

Each `frf` row contains one complex transfer entry and coherence for one FFT bin, drive port and response port. The matrix convention is

`H_ij(ω) = velocity(response port i) / force(drive port j)`.

The importer requires a complete ordered matrix for all positive-frequency bins, 2–8 unique ports, finite SI values, valid coordinates/coherence and a power-of-two FFT. Source path, SHA-256 of the CSV bytes and byte length are recorded. The source CSV must be kept externally; `.sfim` retains fitted model parameters and provenance, not the complete raw matrix.

## Modal fitting assumptions

The fitter validates coherence and reciprocal symmetry (`H_ij ≈ H_ji`) before fitting. It searches modal peaks using the diagonal mobility trace, obtains a -3dB bandwidth/Q estimate, then uses the symmetric real transfer matrix near the peak to estimate a dominant real port participation vector. Participation is normalized to `max(abs(phi)) = 1`; its global sign is arbitrary.

For a retained isolated mode:

`m q'' + c q' + k q = Σ_i(phi_i F_i)`

`V_i = Σ_r(phi_ri q'_r)`

The fitted effective modal values are derived from resonance frequency, Q and the modal peak mobility. These are effective single-mode parameters, not a unique inversion of a distributed bridge, and the real participation assumption does not cover arbitrary non-proportional damping or complex mode shapes.

## Real-time state-space bank

`sfim::MultiPortBridgeBank` supports up to 8 ports and 24 modes with fixed storage. `configure()` validates the model and precomputes the exact 2×2 bilinear/Tustin transition off the audio thread. `process()` receives port forces in newtons and outputs interval-average port velocities in metres per second without allocation. The output uses the midpoint of previous and updated modal velocity, so force and velocity share the same sample interval for discrete port-work accounting. Positive modal mass, damping and stiffness provide passive second-order modal subsystems. `reset()` clears state but retains configured coefficients; `clear()` removes the configuration.

The transition coefficients are the exact 2×2 bilinear transform of the modal state matrix. A regression test checks the first two impulse-response samples against the explicit Tustin coefficients, in addition to cross-port reciprocity and input-work tests.

## Profile format

`.sfim` v8 adds `coupledBridge`: source provenance, 2–8 port IDs/coordinates, reciprocity residual, and up to 24 modal values (frequency, Q, peak mobility, effective mass/damping/stiffness, confidence and normalized real participation). Versions v1–v7 remain readable; migration leaves `coupledBridge` empty. The older Stage 15 `bridge` point-mobility block remains separate and intact.

## UI and playback boundary

Measurement Studio source adds `Load multi-port FRF...` and `Fit coupled bridge...`; the fitted model is applied to the profile and can be retained when registering the preset. The JUCE GUI was not compiled in this Linux run. Stage 17 connects explicitly mapped and calibrated notes to this network through a reduced-order Thevenin playback boundary; see `STAGE17-BIDIRECTIONAL-PLAYBACK.md`.

At the end of Stage 16 the network was not connected to playback. Stage 17 adds a reduced-order Thevenin playback boundary: calibrated notes provide a free endpoint-velocity source and characteristic impedance, the multi-port bridge solve returns a loaded port velocity, and the engine substitutes that loaded signal for the mapped voices in the audible path. This connects the model to playback, but is not a distributed reflected-wave simulation inside each partial oscillator. See `STAGE17-BIDIRECTIONAL-PLAYBACK.md`.

## Synthetic validation and limits

The synthetic fixture uses a reciprocal 3-port, one-mode mobility matrix at 1,800 Hz, Q 30, effective mass 0.42 kg and normalized port participation `[1, -0.65, 0.28]`. It verifies modal recovery, reciprocity rejection, profile v8 persistence, v7 migration, strict CSV import, passive state-space behavior, cross-port transfer and Tustin coefficients. It validates implementation paths, not a real piano.

The benchmark uses 8 ports × 24 modes × 256 samples at 48 kHz. On the current Linux host, GCC 14.2 measured mean 52.0 µs, p95 92.4 µs, max 165.5 µs; Clang 17 measured mean 55.0 µs, p95 116.3 µs, max 319.2 µs. This is only the standalone bridge-bank cost, not full-engine real-time timing.

GCC 14.2 Release and Clang 17 Release+AVX2 each passed all 14 CTest groups. Full Stage 16 ASan/UBSan, JUCE GUI compilation, Windows MSVC, Standalone/VST3, pluginval, DAW/hardware and real calibrated multi-port piano FRFs remain unverified.
