# Stage 12 — Source Identity, Dataset Merge, Repeat Takes and Resynthesis Validation

Stage 12 turns the Stage 11 `.sfimdb` archive into a usable measurement-data pipeline. It does not embed source audio; it improves provenance, safe merging, repeat-take handling, coverage diagnostics and objective comparison against resynthesis.

## 1. Original-source identity

Every successfully analyzed note/noise file receives:

- SHA-256 digest of the original audio file bytes;
- original file byte length;
- the pre-existing path, microphone and mapping metadata.

The digest covers the source container exactly as stored on disk (for example, WAV/AIFF/FLAC headers, metadata and payload). It is **not** a hash of decoded PCM samples. These provenance and objective-score fields are additive optional fields in the existing `.sfimdb` format version 1; legacy Stage 11 archives without them remain readable. A file that cannot be hashed remains analyzable but has an empty digest and is reported as missing provenance. No identity is fabricated.

The source path is still needed to reopen the original recording. `.sfimdb` does not embed PCM. A hash identifies matching content but cannot restore a missing source file.

## 2. Dataset import and merge

`InstrumentDataset::mergeFrom()` performs an in-memory transactional merge:

- instrument names must match;
- note dedupe identity is SHA-256 plus MIDI, velocity range, round-robin and microphone mapping;
- noise dedupe identity is SHA-256 plus noise type and microphone;
- distinct file hashes with the same musical mapping remain as repeated takes;
- records without hashes are retained, not deduplicated by guess;
- the report counts added notes/noises, skipped duplicates, retained repeated takes and un-hashed records.

Measurement Studio exposes `Load/merge dataset...`. The imported dataset stays available in the panel session and is combined with the current measurement when saved. Existing Stage 11 archives remain readable because Stage 12 fields are optional/additive in the current dataset format.

## 3. Repeat-take alignment and statistics

`alignRepeatedTakes()`:

- calculates a channel-energy RMS envelope with approximately 1 ms hops;
- searches a bounded time lag (default ±150 ms);
- is insensitive to waveform polarity and small phase differences;
- reports signed lag, overlap, normalized envelope correlation and a heuristic confidence.

The algorithm requires matching sample rates. Callers must resample explicitly before alignment if rates differ. It aligns the onset/early envelope; it does not phase-align the raw waveform or compensate for differing room/microphone impulse responses.

`repeatTakeStatistics()` groups records by MIDI, round-robin, velocity range and microphone. It reports median f0, f0 spread in cents, median inharmonicity, inharmonicity MAD, slow-decay summaries and mean confidence. Microphone perspectives are deliberately kept separate.

For the playable model, `MeasurementJob::assemble()` aggregates compatible repeats in a selected microphone perspective using per-parameter robust medians; phase uses circular averaging. The individual source takes are still preserved in `.sfimdb`. The profile is therefore a compact representative model, not a lossless representation of every performance variation.

## 4. Coverage audit

`auditCoverage()` reports:

- missing MIDI keys in a requested key range;
- keys with fewer than a requested number of measured velocity layers;
- uncovered velocity intervals for each key.

The audit reports measured coverage only; it does not infer that unmeasured intermediate velocities are represented correctly.

## 5. Resynthesis objective

`scoreResynthesis()` now aligns the synthesized note and original recording using the onset envelope and records:

- alignment offset;
- multi-window RMS envelope error, using 10/40/160 ms windows;
- partial-level spectral error around onset and a late window;
- stereo left/right balance error and channel-correlation error where stereo source is available;
- the number of compared envelope windows;
- a weighted composite objective.

The composite weights envelope/spectral/stereo as 0.4/0.4/0.2 when stereo is available, and envelope/spectral as 0.5/0.5 for mono. This is an engineering objective in dB-like error units, **not** a psychoacoustic metric or a claim of perceptual equivalence. Its values depend on the current partial model and analysis windows.

## 6. Tests and known limitations

The Stage 12 tests cover SHA-256 known vectors, file provenance, dataset round-trip, transactional merge, duplicate suppression, legacy Stage 11 dataset loading, repeat-take statistics, key/velocity coverage audit, polarity-inverted delayed take alignment, robust aggregation into the playable profile and multi-metric resynthesis fields.

GCC 14.2 Release and Clang 17 Release+AVX2 passed all 8 CTest groups (100 test definitions). Groups were run in two invocations to fit the available execution window. The focused `Stage12CoreSmoke` passed under ASan/UBSan with leak detection and UBSan halt-on-error. The complete test suite was not run under sanitizers.

JUCE GUI source was updated but not compiled in this Linux environment because JUCE was unavailable. Windows MSVC, Standalone, VST3, pluginval, physical audio/MIDI devices, DAW behavior and real acoustic-piano recordings remain unverified. No supplied real-piano dataset was used, so no real-instrument accuracy claim is made.
