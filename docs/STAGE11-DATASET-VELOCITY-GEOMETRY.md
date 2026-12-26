# Stage 11 — Measurement Dataset, Velocity Coverage and String Geometry

## Measurement archive (`.sfimdb`)

Stage 11 adds a separate, versioned `InstrumentDataset` archive (format version 1). It is distinct from the playback `*.sfim` profile format (still version 5).

A dataset stores metadata and measurements for each successfully analysed note sample:

- source file path and microphone tag;
- MIDI key, mapped low/high velocity range, measured layer midpoint and round-robin index;
- decoded sample rate, channel count and frame count;
- measured fundamental, inharmonicity, tuning, unison detune, string count and bridge-coupling prior;
- stereo correlation and selected analysis channel;
- confidence, decay fit, inharmonicity fit and noise SNR;
- available string geometry, derived tension/effective modulus, residual, source and confidence;
- complete per-partial records (amplitude, cents offset, phase, fast/mid/slow T60 and mix weights);
- all eight onset-noise band levels, noise T60, attack/release and pan;
- the measured residual spectrum grid used by later body-mode fitting;
- partial count and aggregate decay summaries for quick coverage/reporting;
- automatic-calibration acceptance and before/after error;
- release/pedal noise measurements as separate provenance records.

The archive does **not** contain PCM or raw full-resolution STFT frames. It does preserve the extracted partial model and residual grid, but future re-analysis requires the original audio files. Stage 12 adds a SHA-256 digest and byte size for the original audio container file. The digest covers the exact source file bytes (container/header/metadata included), not decoded PCM samples. Source paths remain provenance rather than portable embedded assets; moving the library can invalidate those paths, although the digest can identify the content again if the file is available.

The archive is validated before writing and after loading. It has bounded record counts, numeric ranges, version checks, a 64 MiB load limit, and temporary-file replacement so an incomplete write does not replace a valid archive. Stage 11 initially exported only. Stage 12 adds Measurement Studio dataset import/merge. Merge deduplicates only when both SHA-256 and the complete mapping identity match; different file hashes remain separate repeated takes. Records with no hash are preserved rather than guessed to be duplicates. A mismatched instrument name rejects the merge without partially mutating the current in-memory dataset.

## Coverage report

`InstrumentDataset::keyCoverage()` reports per-key:

- number of measured records;
- distinct measured velocity-layer midpoints;
- lowest and highest mapped velocity bounds.

The Measurement Studio quality report also summarizes the number of keys and the minimum/maximum measured layers per key, and calls out keys with only one layer. This is a coverage diagnostic, not evidence that intermediate velocities have been measured.

## Per-key string geometry CSV

Measurement Studio has a **Load geometry CSV...** action. The accepted columns are:

```csv
midi,speaking_length_m,linear_density_kg_per_m,wire_diameter_m,youngs_modulus_pa,source
```

All physical values use SI units:

- `midi`: integer 0..127;
- `speaking_length_m`: 0.05..2.5 m;
- `linear_density_kg_per_m`: 1e-6..0.1 kg/m;
- `wire_diameter_m`: 1e-4..0.02 m;
- `youngs_modulus_pa`: 0 to mean unknown/infer an effective value, or 1e9..5e11 Pa;
- `source`: `1` for user-supplied geometry, `2` for geometry measured from the instrument.

Each MIDI key may appear once. Duplicate keys, non-finite values, unsupported source codes and out-of-range values reject the file. The geometry table is captured by value through a shared immutable snapshot before measurement workers start, so workers do not reference the GUI panel lifetime.

Geometry is never guessed from pitch. If a key has no row, the provider returns no geometry and SFIM does not estimate its string tension. When geometry is present, the existing uniform-string physical inversion is used. This remains an approximation for wound bass strings, composite cores, bridge mobility and soundboard coupling.

## Stage 12 dataset pipeline additions

- `DatasetMergeReport` reports added note/noise records, skipped duplicates, repeated takes retained and records without hashes.
- `repeatTakeStatistics()` groups by MIDI, round-robin, velocity range and microphone, reporting take count, median f0, f0 standard deviation in cents, median inharmonicity, inharmonicity MAD and decay/confidence summaries. Microphone perspectives remain separate.
- `auditCoverage()` reports missing keys, keys with too few distinct velocity layers and uncovered velocity intervals.
- `alignRepeatedTakes()` creates a phase/polarity-insensitive channel-energy envelope using 1 ms hops, searches a bounded lag, and reports signed lag, overlap, correlation and heuristic confidence. It requires equal sample rates; no automatic resampling is performed. It is intended for onset/early-envelope alignment, not waveform phase alignment.
- Compatible repeat takes are robustly aggregated into the playable profile using per-parameter medians and circular phase averaging within a selected microphone perspective; all individual takes remain in `.sfimdb`.
- Resynthesis comparison records alignment offset, compared-window count, multi-window RMS envelope error (10/40/160 ms), partial-level spectral error at onset and late windows, and stereo balance/correlation error. The weighted composite is an objective engineering score, not a perceptual quality rating.

## Validation

- GCC 14.2 Release: all 8 CTest groups passed (100 test definitions); functional groups and smoke/performance groups were split across invocations to fit the execution window.
- Clang 17 Release with AVX2: all 8 CTest groups passed (100 test definitions); groups were split across invocations.
- New Stage 12 smoke: SHA-256 known vector, dataset merge/provenance/statistics round-trip and repeated-take alignment passed.
- Focused ASan/UBSan `Stage12CoreSmoke` passed with leak detection and UBSan halt-on-error enabled; this is not a full sanitizer run.
- New integration coverage: source SHA-256/size, dataset merge and dedupe, legacy Stage 11 `.sfimdb` loading, key/velocity coverage, repeated-take aggregation/provenance, resynthesis metrics, physical metadata round-trip and invalid MIDI rejection.
- New geometry tests: CSV parsing, per-key lookup, save/load and out-of-range rejection.
- The Stage 12 dataset/alignment core smoke passed under ASan/UBSan; the complete SFIM core and full CTest sanitizer run were not completed. JUCE GUI source is integrated but not compiled in this Linux run because JUCE is fetched by the app CMake path and was not available in the environment. Windows MSVC, Standalone, VST3, pluginval, physical device and real-piano recording validation remain outstanding.
