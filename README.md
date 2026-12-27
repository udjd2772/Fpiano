# SFIM — 샘플 없는 악기 계측·합성 플랫폼

Windows x64용 Standalone 앱과 VST3 악기입니다. 연주할 때 PCM·샘플·웨이브테이블·IR을 전혀 쓰지 않고,
숫자로만 된 Instrument Profile(`*.sfim`, 형식 v9)을 C++20 DSP로 실시간 합성합니다.

## 처음 푸시하기
ZIP을 푼 폴더(이 README가 있는 곳)에서, GitHub에 만든 **빈 저장소** 주소를 넣어 실행합니다.

```
git init -b main
git add .
git commit -m "Initial import"
git remote add origin https://github.com/<계정>/<저장소>.git
git push -u origin main
```

웹 업로드는 `.github` 폴더가 빠지기 쉬우므로 git 또는 GitHub Desktop을 권장합니다.
푸시하면 Actions의 `windows-ci`(빌드·테스트·VST3 검증·성능·Artifact)와 `validation`(Scalar, ASan)이 시작됩니다.
결과물은 `windows-ci` 실행 화면의 Artifact `SFIM-windows-x64`입니다. `v1.0.0` 같은 태그를 푸시하면 초안 Release가 생깁니다.

## 현재 검증 상태 (중요)
| 항목 | 상태 |
|---|---|
| 코어 빌드·자동 테스트 (Linux GCC 14.2 Release, 15개 CTest 그룹) | Stage 17 최종 코어: 15/15 통과(그룹 분리 실행) |
| Clang 17 Release + AVX2 코어 빌드·테스트 (15개 CTest 그룹) | Stage 17 최종 코어: 15/15 통과(빌드 및 그룹별 실행) |
| AddressSanitizer/UBSan | Stage 17 전용 핵심 스모크 통과(누수/UB 검사); 전체 sanitizer suite 미실행 |
| Stage 10 자동 보정 | 원본 녹음 다중 시간 창 기준 감쇠·부분음 레벨 제한 보정; 2.055ms GCC / 2.344ms Clang (13 partial quick benchmark, 3회) |
| 계측 정확도 회귀 | 오프빈 440.371Hz 신호에 대해 0.08 cent 허용오차 테스트 통과, 역위상 스테레오 상쇄 방지 테스트 통과 |
| Stage 8 해머·결합 현 DSP + Stage 9 연속 댐퍼/물리 보정 | GCC·Clang Release 전체 테스트에서 RK4 해머 접촉, 1~3현 결합 정상모드, 시간 스무딩 댐퍼 회귀 통과 |
| Stage 8 계측 벤치마크(역사값) | Stage 7/8 각 5회 중앙값 비교: 평균 121.779ms → 117.803ms; p95 131.149ms → 121.727ms |
| Stage 9 계측 벤치마크 | GCC Release 평균 117.981ms / p95 120.488ms (32 부분음, 2.5초 합성 신호, 15회) |
| Stage 9 합성 quick bench | AVX2 384 voices 평균 4.177ms(단일), 2.249ms(작업자 2명); 관측 최대는 각각 10.946ms, 3.198ms. 단일 작업자에서 5.333ms 마감 초과 스파이크 있음 |
| Linux JUCE Standalone/VST3 교차 빌드 | JUCE 소스 미확보로 미완료 |
| Standalone·VST3 바이너리 및 pluginval | 미검증 |
| **MSVC 빌드, GitHub Windows Runner** | **미검증 — Windows CI 실행 필요** |
| **실제 Windows 오디오·MIDI 장치, DAW** | **미검증** |
| **청감 평가, 실제 녹음 라이브러리 계측** | **미실시** |

기본 악기는 녹음을 계측한 것이 아니라 **수식으로 설계한** 프로파일입니다. 실제 피아노와 같은 음질이라고 주장하지 않습니다.
기능별 상태와 한계는 [docs/FEATURE_MATRIX.md](docs/FEATURE_MATRIX.md), 128개 GM-inspired 뱅크의 범위는 [docs/GM_BANK.md](docs/GM_BANK.md), 기존 리뷰 내역은 [docs/REVIEW.md](docs/REVIEW.md), 이전 멀티팀브럴 안정화 내역은 [docs/REVIEW-2026-12.md](docs/REVIEW-2026-12.md)에 있습니다.
Stage 6의 위상 추적 계측·장시간 합성 위상 보정은 [docs/STAGE6-PRECISION.md](docs/STAGE6-PRECISION.md)에, Stage 7의 배음별 3중 지수 감쇠 계측·합성 및 Gram 행렬 기반 분석 최적화은 [docs/STAGE7-TRIPLE-DECAY.md](docs/STAGE7-TRIPLE-DECAY.md)에 정리되어 있습니다.

Stage 9의 선택적 현 물리 보정 API와 프로파일 v5(현재 v9로 마이그레이션), 댐퍼 접촉/해제 스무딩은 [docs/STAGE9-PHYSICAL-CALIBRATION-DAMPERS.md](docs/STAGE9-PHYSICAL-CALIBRATION-DAMPERS.md)에 정리되어 있습니다. 현 길이·선밀도 등 실제 geometry 입력이 없으면 장력·유효 탄성률을 계산하지 않습니다. 물리 confidence는 통계적 확률이 아닌 휴리스틱 점수입니다. Stage 11에서 Measurement Studio의 per-key geometry CSV 가져오기 UI를 추가했습니다. Stage 12에서는 `.sfimdb` SHA-256 원본 식별, 데이터셋 병합, 반복 타건 정렬/통계, 커버리지 감사, 다중 지표 재합성 평가를 구현했습니다. Stage 14에서 교정된 임팩트 해머 FRF와 공간 센서 좌표를 `.sfimdb` v2에 저장하고 모달 형상을 추정합니다. `.sfimdb`는 분석 메타데이터/계측 FRF 아카이브이며 원본 PCM/힘 기록은 외부 파일로 유지됩니다.

## 사용
창 높이는 600px로 고정이며 너비만 조절할 수 있습니다.

- **Play**: 악기, 파라미터 15개, 폴리포니 64/128/256/384, MIDI 채널, 건반, 레벨 미터, CPU. Omni 모드의 주요 컨트롤러·노이즈·바디 공명·공명 현·FDN 리버브는 채널별로 분리됩니다. 사용자 프리셋을 불러오면 모든 채널의 기본 프로파일로 적용됩니다.
- **16-Part Mixer**: 16개 채널별 128 GM-inspired 절차 패치 또는 사용자 프리셋, 레벨, 팬, 리버브 전송을 조절합니다. 프로그램·사용자 프로파일·믹서 값은 VST3 상태에 저장되도록 구현했습니다. Bank 0 이외는 현재 프로그램 0으로 대체됩니다. Stage 7의 각 부분음 3중 지수 감쇠 모델과 Stage 8의 RK4 해머 접촉·브리지 결합 현 정상모드 합성을 사용합니다. 계측 후보 조합은 사전 계산 및 복소 회전 누적으로 최적화했습니다. 128개 패치는 실제 GM 샘플/사운드폰트가 아니며, 절차 음색에 플럭 위치·어택 트랜지언트·보잉/패드 미세 변동 등 악기군별 여기 모델을 추가한 근사 음색입니다.
- **Presets**: 검색·카테고리·즐겨찾기·복제·이름 변경·삭제·가져오기·내보내기.
- **Measurement Studio**: 왼쪽의 1 소스 → 2 분석 설정 → 3 계측 → 4 저장 순서로 씁니다. 소스는 `Open folder...`(SFZ가 여러 개면 region이 가장 많은 것을 사용) 또는 `Open SFZ...`로 엽니다. 오른쪽 위에 단계·진행률·경과/남은 시간이, `Files`/`Activity`/`Log`/`Report` 탭에 파일별 상태, 스레드별 작업, 전체 로그, 품질 보고서가 표시됩니다. geometry CSV, 임팩트 FRF, 브리지 적합, 데이터셋 병합은 `Bridge and dataset` 탭에 있습니다. 임팩트 FRF는 이미 힘 기준 SI 단위/N로 교정된 응답이어야 하며, 일반 PCM만으로 힘 기준 FRF를 복원하지 않습니다. 서로 다른 원본 녹음은 반복 타건으로 보존하며, 동일 SHA-256과 동일 매핑만 중복 제거.

### 계측 입력 형식
WAV, AIFF, NCW, FLAC, Ogg Vorbis, Ogg Opus, MP3. SFZ는 `#include`, `#define`, 블록 주석, `default_path`, `note_offset`, `octave_offset`, `offset`, `end`를 처리합니다. SFZ는 **계측할 샘플의 매핑**으로 읽으며, 샘플을 그대로 재생하지는 않습니다. 루프, 필터, 엔벨로프 등 재생용 opcode는 무시합니다. 파일 하나는 10분까지 읽습니다.

### Kontakt

**암호화되지 않은** Kontakt 샘플과 악기를 계측할 수 있습니다. `Open folder...`로 라이브러리 폴더를 열거나 `Open instrument...`로 `.nki`를 직접 엽니다.

| 대상 | 상태 |
|---|---|
| NCW 샘플 (16/24/32-bit, float) | 지원. 공개 기준 WAV와 샘플 단위 일치 확인 (mid/side 블록은 실제 파일로 확인하지 못함) |
| NKI, Kontakt 5~7 | 지원. Kontakt 6.7.1이 저장한 파일 1개로 확인 |
| NKI, Kontakt 1~4 (XML) | 지원. 테스트용으로 만든 파일로만 확인 |
| NKI, Kontakt 4.2 (바이너리) | 구현했으나 확인할 파일이 없어 미검증 |
| 모노리스 (샘플 내장 NKI) | K5+ 형식은 테스트 파일로 확인, K2~4 형식은 미검증 |
| NKM (멀티) | 미지원. 악기를 하나씩 여십시오 |
| 암호화·정품 인증 라이브러리, NKX 보관 파일 | **지원하지 않음.** 보호를 해제하지 않습니다 |

읽는 정보는 샘플 파일, 루트 키, 벨로시티 범위, 라운드 로빈, 릴리즈 트리거, 시작/끝 지점입니다. 음소거된 그룹은 제외합니다. 스크립트(KSP), 키스위치, 필터, 엔벨로프, 루프는 해석하지 않으므로 여러 아티큘레이션이 든 악기는 목록을 확인한 뒤 계측하십시오. 모노리스의 샘플은 시스템 임시 폴더의 `sfim-kontakt-cache`에 풀리며, 계측 후 지워도 됩니다. 라이브러리의 라이선스가 계측 결과의 사용을 허용하는지는 사용자가 확인해야 합니다.

### 계측 로그
`%APPDATA%\SFIM\logs\measurement-날짜-시간.log`(Linux는 `~/.config/SFIM/logs`)에 모든 줄이 시각과 함께 저장됩니다. `Log` 탭에서 전체 복사와 폴더 열기를 할 수 있습니다.
- **Audio / MIDI** (Standalone): WASAPI Shared/Exclusive, Windows MME, 장치·샘플레이트·버퍼, MIDI 입력.

## 라이선스
JUCE 8을 AGPLv3로 사용하므로 이 프로젝트도 [AGPL-3.0-or-later](LICENSE)입니다. 비공개 소스로 배포·판매하려면
JUCE 상용 라이선스가 필요합니다. [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md) 참고.


## Stage 10 — 자동 보정

Measurement Studio는 분석 후 원본 녹음의 최대 12개 시간 창을 사용해 부분음 레벨과 fast/mid/slow 감쇠 포락선을 제한적으로 보정합니다. 신뢰도 게이트, 보정 상한, 개선 확인을 적용하며 안정적인 개선이 없으면 원래 분석값을 유지합니다. 원본 대비 재합성 검증은 별도 선택 단계입니다. 자세한 내용은 [Stage 10 자동 보정 문서](docs/STAGE10-AUTOMATIC-CALIBRATION.md)를 참고하세요.



## Stage 11 — Measurement Dataset and Geometry Database

- Measurement Studio can export a versioned `.sfimdb` metadata archive after analysis. It records note/noise sample provenance, key/velocity mapping, decoded audio format, measured spectral/decay/physical metrics and calibration results; it does not embed PCM.
- Per-key velocity coverage is summarized so sparse velocity layers are visible rather than silently treated as fully sampled.
- Measurement Studio can import per-key speaking length, linear density, wire diameter, optional Young's modulus and provenance from a strict SI-unit CSV. The immutable geometry snapshot is passed to worker threads; missing keys remain unknown and are not guessed.
- Playback `.sfim` is format v9 (v1–v8 migrate on load). `.sfimdb` is format v2 (v1 migrates on load). Dataset format and geometry CSV details: [Stage 11 documentation](docs/STAGE11-DATASET-VELOCITY-GEOMETRY.md).


## Stage 12 — Dataset Pipeline and Resynthesis Validation

- Source audio container files are identified by SHA-256 and byte length. The hash covers the original file bytes (for example WAV/AIFF/FLAC container bytes), not decoded PCM samples. Hashing failure is recorded as missing provenance and does not silently invent an identifier.
- `.sfimdb` datasets can be imported and merged in Measurement Studio. Equal content hash plus equal note/noise mapping is deduplicated; different source files for the same mapping are kept as repeated takes. Records without hashes are retained and reported rather than guessed to be duplicates. Merges reject mismatched instrument names and are transactional in memory.
- `alignRepeatedTakes` aligns channel-energy envelopes at 1 ms hops and is polarity-insensitive. It reports lag, overlap, correlation and a heuristic confidence. It requires equal sample rates; callers must resample explicitly when rates differ. It is an onset/early-envelope aligner, not a full waveform or phase alignment algorithm.
- Repeat-take statistics report per-key/RR/velocity/microphone group medians and dispersion (including f0 spread in cents and inharmonicity MAD). Distinct microphone perspectives are not averaged together. For the playable profile, compatible takes in a selected microphone group are robustly aggregated; all original takes remain in `.sfimdb`.
- Coverage audits report missing MIDI keys, insufficient velocity layers and uncovered velocity ranges.
- Resynthesis objective combines multi-window RMS envelope error (10/40/160 ms windows), partial-level spectral error at onset/late windows and, for stereo sources, channel balance/correlation error. It also records alignment offset and compared-window count. This is an objective engineering metric, not a perceptual listening score.
- Validation: GCC 14.2 Release and Clang 17 Release+AVX2 each passed all 8 CTest groups (100 test definitions). Groups were split across invocations to fit the execution window. The new dataset/alignment smoke passed under ASan/UBSan; the full sanitizer suite was not run to completion.
- JUCE GUI/VST3 was integrated in source but not compiled in this Linux run because JUCE was unavailable. Windows MSVC, Standalone, VST3, pluginval, real MIDI/audio hardware, DAW operation and real acoustic-piano recordings remain unverified.

Details: [Stage 12 dataset pipeline](docs/STAGE12-DATASET-PIPELINE.md).

## Stage 13 — Soundboard Modal and Stereo Radiation

- The body residual grid is expanded to 384 logarithmic bins (48 bins/octave from 50 Hz to approximately 12.6 kHz). Stereo captures retain left/right residual magnitudes and a local inter-channel phase estimate.
- MeasurementJob searches for persistent residual modes across distinct MIDI keys, estimates modal centre frequency and Q from the local -3 dB width, and estimates per-mode stereo balance/phase. Confidence is a heuristic score; `source=1` denotes an estimate from note residuals, not a direct modal-impact measurement.
- ModalBank applies per-mode Q, gain, equal-power pan and a local first-order all-pass phase approximation. At Stage 13, profile v5 body-mode arrays `[hz,q,gain]` retained legacy alternating-pan behavior. Stage 14 upgraded playback profiles to v6 with optional spatial shape points; v1–v5 remain readable. Stage 15 added point-mobility bridge equivalents in v7, Stage 16 added reciprocal multi-port bridge models in v8, and Stage 17 adds per-note bridge-port routing plus an explicit calibrated audio-to-velocity scale in v9. `.sfimdb` v1 and v2 are readable, and v2 stores direct FRF arrays.
- Verification: GCC 14.2 Release and Clang 17 Release+AVX2 passed all 9 CTest groups. The Stage 13 smoke also passed under ASan/UBSan; the full sanitizer suite was not run. 384-voice quick benchmarks still show maximum block-time spikes above the 5.333 ms deadline, so no hard real-time guarantee is claimed.
- No real piano modal-impact corpus, Windows MSVC/Standalone/VST3, pluginval, DAW/hardware or listening validation was available for this stage.

Details: [Stage 13 soundboard/spatial model](docs/STAGE13-SOUNDBOARD-SPATIAL-MODEL.md).

## Stage 14 — Instrumented Impact FRF and Spatial Modal Fitting

- Measurement Studio adds `Load impact FRF CSV...` for multi-sensor, force-normalized FRFs produced by an instrumented impact hammer or calibrated force excitation. The input must already be calibrated in SI response units per Newton; ordinary note PCM alone cannot provide the force reference.
- `.sfimdb` is format v2 and stores up to 128 impact setups with source path/hash/byte length, force-calibration provenance, excitation coordinates, sensor coordinates/axis/response kind, FRF magnitude, phase and coherence. `.sfimdb` v1 remains readable and migrates in memory.
- The modal fitter validates complete FFT-bin grids, 3–32 sensors, spatial coverage in both board axes, coherence and compatible response types. It estimates modal centre frequency, -3 dB Q and normalized complex spatial mode shape. Complex shape is taken from the strongest eligible excitation setup rather than averaging across impact locations, avoiding sign cancellation.
- `.sfim` is now profile format v6. Body modes can store spatial points `[x,y,z,real,imag,coherence,axis]`. Versions 1–5 remain readable and migrate with empty spatial shapes.
- `ModalBank` uses the measured spatial shape to derive a compact left/right radiation balance and local phase approximation during profile configuration. This is not a continuous 3-D radiation model or finite-element simulation.
- Validation: GCC 14.2 Release and Clang 17 Release+AVX2 passed all 10 CTest groups, split into two invocations (first 8 standard groups, then Stage 13/14 smoke groups). The Stage 14 synthetic fixture includes a 1,734 Hz modal response, Q near 46, 4 sensor positions, coherence and complex shape; this validates data flow, not a real piano measurement.
- The Stage 14 ASan/UBSan build did not complete within the compilation time limit. JUCE GUI/Standalone/VST3 was not compiled in this Linux run; Windows MSVC, pluginval, audio/MIDI hardware, DAW and real impact-hammer/soundboard measurements remain unverified.

Details: [Stage 14 impact modal fitting](docs/STAGE14-IMPACT-MODAL-SPATIAL-FIT.md).


## Stage 15 — bridge point mobility

The core fits effective single-DOF bridge modal equivalents from calibrated co-located velocity/force FRFs and applies a bounded real-time mobility coloration stage before the soundboard modal bank. The fitter rejects remote or acceleration/force-only records. `.sfim` profile version 7 introduced point-mobility bridge equivalents; Stage 16 advanced to v8 and Stage 17 advances to v9 while retaining v1–v8 migration. Measurement Studio exposes a dedicated fit/apply action; its action controls are split across two rows to fit the 1100 px default editor width.

`BridgeMobilityBank` has a fixed 24-resonator capacity, performs no allocation in the audio callback, bypasses safely for absent/invalid configuration, and retains adopted configuration across runtime `reset()`. A 16-channel × 24-mode × 256-sample bridge-only benchmark measured GCC mean 143.5 µs / p95 235.5 µs / max 537.2 µs and Clang mean 127.9 µs / p95 189.6 µs / max 2714.5 µs on this Linux host. This measures only the bridge stage and is not a whole-engine real-time guarantee.

Validation: GCC 14.2 Release and Clang 17 Release+AVX2 each passed all 12 CTest groups, split into smaller invocations. GCC Debug ASan/UBSan `Stage15CoreSmoke` also passed with leak detection and UBSan halt-on-error. JUCE GUI/Standalone/VST3 was not compiled; Windows MSVC, pluginval, audio/MIDI hardware, DAW operation and actual calibrated piano bridge measurements remain unverified. The model uses isolated-SDOF effective equivalents and a bounded resonator coloration approximation, not a full bridge FEM or unique inversion of distributed mechanical impedance. See `docs/STAGE15-BRIDGE-MOBILITY.md`.


## Stage 16 — Reciprocal multi-port bridge state-space

- Adds a strict calibrated multi-port velocity/force mobility CSV importer. The complete complex matrix is stored as `H_ij = velocity(response i) / force(drive j)` with coherence for every FFT bin and ordered drive/response port pair. Two to eight ports are supported; incomplete matrices and strongly non-reciprocal data are rejected.
- Fits reciprocal modal poles from synthetic or measured multi-port mobility data. It estimates modal centre frequency, Q, normalized real port participation, peak mobility, and effective mass/damping/stiffness under an isolated-mode/real-mode-shape assumption. This is a low-order modal reduction, not a unique inverse of a distributed bridge FEM.
- Adds `MultiPortBridgeBank`, a fixed-capacity, allocation-free real-time state-space mobility realization (up to 8 force/velocity ports and 24 modes). The exact bilinear/Tustin state transition is precomputed at configuration time. The output is the interval-average modal velocity (midpoint of previous and updated velocity), consistent with the trapezoidal force integration and discrete port-work calculation. Positive mass, damping and stiffness yield passive modal subsystems; regression checks the first two samples against explicit Tustin coefficients, cross-port reciprocity and input work.
- `.sfim` profile format is now v8. The new `coupledBridge` block stores port coordinates, source file path/hash/byte length, reciprocity residual, and mode frequency/Q/peak mobility/effective mass/damping/stiffness/confidence/port participation. Versions 1–7 remain readable; migration leaves the coupled model empty and does not invent measurement data. `.sfimdb` remains v2. The original multi-port FRF CSV remains an external source file; the profile stores provenance and fitted parameters, not the full raw matrix.
- Measurement Studio source adds `Load multi-port FRF...` and `Fit coupled bridge...`. Stage 17 connects explicitly mapped/calibrated notes through a reduced-order Thevenin source-impedance boundary: the loaded bridge velocity replaces the mapped voices' direct audio in playback. This is not a full distributed reflected-wave simulation inside each partial oscillator; see [Stage 17](docs/STAGE17-BIDIRECTIONAL-PLAYBACK.md). The JUCE GUI was not compiled in this Linux validation.
- The fitter's synthetic regression uses a reciprocal 3-port / 1-mode fixture at 1,800 Hz, Q 30, effective mass 0.42 kg, and port participations `[1, -0.65, 0.28]`. It checks mode recovery, strong non-reciprocity rejection, profile v8 round-trip, v7 migration, complete CSV import, Tustin transition coefficients, cross-port response, reciprocity, and positive input work. This is algorithm/path validation against a synthetic fixture, not a real piano measurement.
- Multi-port DSP benchmark: 8 ports × 24 modes × 256 samples at 48 kHz; GCC 14.2 mean 52.0 µs / p95 92.4 µs / max 165.5 µs; Clang 17 mean 55.0 µs / p95 116.3 µs / max 319.2 µs on this Linux host. It measures the standalone multi-port network only, not the full synthesizer.
- Validation: GCC 14.2 Release and Clang 17 Release+AVX2 each passed all 14 CTest groups. The exact Tustin state-transition formula has a direct two-sample regression check. Stage 16 ASan/UBSan and the full JUCE/Windows/DAW path were not run. Real calibrated multi-port bridge FRFs and physical listening comparisons remain unavailable.

Details: [Stage 16 reciprocal multi-port bridge model](docs/STAGE16-MULTIPORT-COUPLED-BRIDGE.md).


## Stage 17 — calibrated coupled playback boundary

- `.sfim` profile v9 adds `NoteModel.bridgePort` and `CoupledBridgePort.audioVelocityScaleMPerS`. Versions v1–v8 migrate with no mapped notes and zero velocity scales; existing profiles do not silently activate the new playback path.
- A note is routed only when its bridge port, calibrated m/s-per-full-scale scale, and nonzero-provenance string tension/linear-density data are present. Source impedance uses the ideal lossless-string characteristic approximation `sqrt(T * mu) * stringCount`.
- Voices sharing one bridge port are aggregated as Thevenin sources. The engine implicitly solves the loaded port velocity against the reciprocal multi-port bridge model, removes the mapped voices' direct stereo contribution, and replaces it with the loaded bridge velocity before the existing soundboard/sympathetic/reverb stages. Unmapped notes keep the legacy path.
- The source-impedance force map is cached for stable voice sets. Worker and aggregate scratch buses are now allocated in `prepare()` for the actual worker count instead of always reserving the maximum 17 buses. At two workers the benchmarked worker/merge scratch is about 0.38 MiB (does not include voices or DSP state).
- A synthesis regression checks that the mapped playback path does not allocate during `Engine::process()`. A dedicated synthetic fixture checks the boundary equation, energy accounting, finite output, legacy v8 migration and that the audible Engine output differs from the unconnected legacy path.
- GCC 14.2 Release and Clang 17 Release+AVX2 each passed all 15 CTest groups in split runs. The end-to-end synthetic benchmark uses 352 voices, 16 MIDI channels, 8 bridge ports, 24 bridge modes, two workers and 256-sample/48 kHz blocks. Across five runs, GCC median mean/p95 were about 3.87/5.49 ms; Clang median mean/p95 about 4.47/6.95 ms. The 5.333 ms block deadline is not met consistently, and scheduler outliers were observed; no hard real-time guarantee is claimed.
- The calibration fixtures are synthetic/user-supplied examples, not measured piano data. The string source is a reduced-order Thevenin equivalent: the returned bridge loading changes the audible loaded port velocity, but the individual additive partial oscillators do not yet implement distributed reflected-wave propagation or full internal string-state feedback. No complete physical digital twin is claimed.
- Windows MSVC, JUCE GUI/Standalone/VST3, pluginval, DAW/hardware and real calibrated piano measurements remain unverified. The dedicated Stage 17 core smoke passed under ASan/UBSan with leak detection; the full sanitizer suite was not run.

Details: [Stage 17 bidirectional playback boundary](docs/STAGE17-BIDIRECTIONAL-PLAYBACK.md).
