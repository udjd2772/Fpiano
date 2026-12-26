# Stage 14 — Instrumented impact FRF and spatial modal fitting

## Scope and measurement boundary

Stage 14 adds an import-and-fit path for **externally calibrated, force-normalized frequency-response functions (FRFs)** measured with an instrumented impact hammer (or another calibrated force excitation) and spatially positioned response sensors.

This is deliberately not an audio-only estimator. A WAV recording of a piano note does not contain the measured excitation-force channel needed to calculate a force-normalized FRF. The importer therefore accepts FRF magnitude, phase and coherence that have already been calculated and calibrated by measurement software. It records the force-calibration factor as provenance, but it does not calculate force from ordinary PCM.

No real piano impact-FRF dataset was supplied during this stage. The implementation was tested using a deterministic synthetic FRF fixture; synthetic test results must not be described as physical measurements of a real soundboard.

## Data model

`.sfimdb` is now format version 2. It can retain up to 128 `SoundboardImpactRecord` setup records. Each record stores:

- setup ID and source path;
- SHA-256 and byte length of the referenced original source file;
- sample rate and FFT size;
- force-channel calibration factor and excitation XYZ coordinate;
- 3–32 response sensor positions;
- sensor response axis (X/Y/Z) and response kind (displacement, velocity or acceleration);
- full-grid FRF magnitude in SI response units per Newton, phase in radians and coherence in `[0,1]`.

The source hash and byte length are metadata supplied by the FRF exporter. CSV import validates their shape and range, but does not reopen the referenced source file and recalculate the hash. The FRF arrays are stored in `.sfimdb`; the original PCM/force recording remains external.

Dataset v1 remains readable and is migrated in memory to v2 with an empty `impactResponses` array. Saving writes v2.

## CSV interchange

Measurement Studio exposes **Load impact FRF CSV...**. The UTF-8 file must start with this header row and then use one row per sensor and FFT bin, with exactly these 20 columns. A UTF-8 BOM or comment line before the header is not supported:

```csv
setup_id,source_file,source_sha256,source_size_bytes,sample_rate,fft_size,force_calibration_n_per_unit,excitation_x_m,excitation_y_m,excitation_z_m,sensor_id,sensor_x_m,sensor_y_m,sensor_z_m,axis,response_kind,bin_index,magnitude_si_per_n,phase_rad,coherence
```

Requirements:

- FRF magnitude is already calibrated and expressed as displacement/N, velocity/N or acceleration/N according to `response_kind` (`0`, `1`, `2`).
- `axis` is `0` (X), `1` (Y) or `2` (Z).
- `fft_size` is a power of two from 512 through 16384. Each sensor must contain every bin from 0 through `fft_size/2` exactly once.
- A setup requires 3–32 unique sensor IDs, with at least 20 mm span in both X and Y coordinates.
- Coordinates use metres; phase uses radians; coherence is from 0 to 1.
- Source SHA-256 must be 64 hexadecimal characters and source byte size must be non-zero.
- The current strict CSV reader does not support quoted fields or commas inside paths/IDs. Use paths and IDs without commas. The source path is stored as provenance; the importer validates the supplied SHA-256 syntax/size but does not reopen the file to recalculate the digest.
- A fit call can combine records only when sample rate, FFT size, response axis and response kind match. Fit other axes or response kinds separately.

## Modal fitting

`fitSoundboardImpactModes`:

1. validates the record, sensor geometry, full FFT-bin coverage and FRF ranges;
2. pools coherence-weighted response power across compatible setups/sensors to find persistent modal peaks;
3. uses local log-parabolic interpolation for modal centre frequency;
4. estimates Q from the interpolated -3 dB bandwidth, with bounded fallback where the width is unresolved;
5. builds a normalized complex mode shape from the strongest eligible excitation setup, retaining each sensor's position, axis and coherence. It does not average complex shapes from different impact positions because excitation position can reverse modal sign and cause cancellation;
6. derives a two-channel pan/relative-phase approximation from the measured spatial field and creates profile modes with provenance `source=2` (directly measured FRF path).

Confidence is a heuristic fit-quality score derived from the available coherence/prominence evidence. It is not a calibrated probability or uncertainty interval. Q and modal frequency remain limited by the input FFT resolution, windowing, sensor layout, coherence, excitation placement and the simplified peak/width estimator.

## Profile and playback

`.sfim` is now format version 6. Each body-mode entry retains the prior fields and adds a spatial shape array. A shape point is serialized as:

```text
[x_m, y_m, z_m, normalized_real, normalized_imag, coherence, axis]
```

At profile configuration time, `ModalBank` uses measured (`source=2`) shape points to derive left/right radiation balance and relative phase. It then configures the existing modal resonator and local first-order all-pass approximation. Sensor-to-mode mapping and pan/phase preparation occur outside the sample loop; no dynamic allocation is added to the audio callback by the shape-processing path.

This is still a compact two-channel radiation approximation. It does not reconstruct a continuous 3-D radiation field, room response, full microphone transfer matrix, bridge mobility matrix, plate boundary conditions or finite-element model.

Profile versions 1–5 remain readable and migrate in memory to v6. Their body modes receive an empty spatial shape and preserve legacy pan behavior. Saving writes v6.

## GUI integration

The Measurement Studio `Load impact FRF CSV...` action imports compatible setups into the working `.sfimdb`, fits direct modal modes and, when a note-library profile is already available, applies those modes to the current profile. The `.sfimdb` must be saved to retain the original FRF records. If no note-library profile exists yet, the FRF data is retained and the user is asked to run a note-library measurement before applying the fitted modes.

JUCE was not available in the Linux build environment, so the GUI source integration was not compiled or executed in this stage. The core CSV, fit, profile and dataset paths were compiled and tested.

## Verification

- GCC 14.2 Release: 8 general CTest groups passed; Stage 13 and Stage 14 dedicated smoke tests passed separately (10 groups total, split across two CTest invocations).
- Clang 17 Release + AVX2: same 10 groups passed, split across two CTest invocations.
- Stage 14 synthetic fixture: four spatial sensors, a 1,734 Hz resonance, Q near 46, high coherence and complex spatial responses; verified FRF import, modal extraction, profile v6 round-trip, dataset v2 persistence/merge and invalid input rejection.
- The fixture tests algorithm plumbing and expected recovery on synthetic data. It does not establish accuracy on a real piano soundboard.
- ASan/UBSan full smoke binary was not completed because instrumented compilation of the larger measurement translation unit exceeded the execution window. No full sanitizer pass is claimed.
- Windows MSVC, JUCE Standalone/VST3, pluginval, real audio/MIDI devices, DAW operation, direct physical impact measurement and listening tests remain unverified.
