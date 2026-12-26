# 기능 매트릭스

표기: 구현 = 코드 작성, 통합 = 앱/플러그인에서 호출, 테스트 = 자동 테스트가 직접 확인.
**모든 항목의 "GitHub Runner 검증"은 아직 없음**, 오디오 장치·DAW·청감은 외부 검증이 필요합니다.

| 기능 | 구현 | 통합 | 테스트 |
|---|---|---|---|
| 복소 페이저 가산 합성, 3단 감쇠, 비조화성, 결합 현 디튠 | O | O | O |
| AVX2 커널 + Scalar 대체, 런타임 선택 | O | O | O |
| 멀티코어 보이스 병렬 처리 | O | O | O |
| 64–384 폴리포니, 보이스 스틸링, 재타건 꼬리 | O | O | O |
| 서스테인·하프페달·소스테누토·소프트 | O | O | 서스테인·소스테누토 |
| RK4 비선형 해머-현 접촉(펠트 히스테리시스·현 임피던스 축약 모델) | O | O | 접촉시간·힘·밝기 회귀 |
| 디지털 웨이브가이드 공명(Sympathetic) | O | O | 현 단위 |
| 모달 바디, FDN 리버브 | O | O | FDN만 |
| 절차적 타건·키오프·페달 잡음 | O | O | 간접 |
| 프로파일 저장·CRC32·검증 | O | O | O |
| WAV/AIFF 읽기, FLAC/OGG(JUCE) | O | O | WAV만 |
| SFZ·파일명·CSV 매핑 | O | O | O |
| VQT(36/48/96), STFT, HPSS | O | O | O |
| 배음·비조화성·감쇠·맥놀이·잔차 계측 | O | O | 합성음 왕복만 |
| 일시정지·취소·재시도, 품질 보고서 및 키/벨로시티 커버리지 요약 | O | O | O |
| 원본 대비 재합성 비교: 정렬·다중 창 엔벌로프·부분음 스펙트럼·스테레오 객관 지표 | O | O | 합성음 기준 회귀 |
| 스테레오 위치 계측(채널 에너지 비) 및 재합성 밸런스/상관도 비교 | O | O | 합성음 기준 회귀 |
| 피치벤드 범위 설정(RPN 0, 기본 ±2) | O | O | O |
| Omni 모드 Note-Off·재타건·CC120/121/123 및 주요 컨트롤러 16채널 분리 | O | O | O |
| Bank 0의 128개 GM 이름/GM-inspired 절차 프로파일 및 채널별 Program Change | O | O | O |
| 악기군별 여기 모델: 플럭 위치 스펙트럼, 보잉/앙상블 미세 변동, 말렛·브라스·리드·파이프 어택 트랜지언트 | O | O | O |
| `.sfim` 프로파일 v9 및 v1–v8 자동 마이그레이션 | O | O | O |
| 선택적 현 물리 보정: per-key geometry CSV의 길이·선밀도·선경 입력으로 장력/유효 탄성률 역산, 출처·신뢰도 기록 | O | Measurement Studio CSV UI + API | O (합성 데이터) |
| 댐퍼 접촉/해제 시간 스무딩 및 주파수별 감쇠 손실 | O | O | O |
| 공명현 루프 이득의 댐퍼 전환 스무딩 | O | O | O |
| 16채널 사용자 프로파일 개별 할당·기존 보이스 스냅샷 유지 | O | O | O |
| 16-Part Mixer: 채널별 프로그램·사용자 프리셋·레벨·팬·리버브 전송 | O | O | 코어 제어 O, GUI 미실행 |
| 채널별 모달 바디·공명 현·FDN 리버브 및 CC10 팬/CC91 전송 | O | O | O |
| VST3 상태에 채널 프로그램/프로파일/믹서 값 저장 | O | O | JUCE 미빌드 |
| VST3 MIDI 이벤트 초과 누락 카운터 표시 | O | O | X (Windows 앱 미검증) |
| 프리셋 관리 | O | O | O |
| GUI 4개 화면 | O | O | 실행 확인만 |
| WASAPI Shared/Exclusive (JUCE) | O | O | X |
| Windows MME (자체 구현) | O | O | X (실행한 적 없음) |
| VST3 Float32/64, 자동화, 상태 저장 코드 | O | O | JUCE 빌드/pluginval 미검증 |
| RK4 해머 접촉 적분 및 타건 강도별 접촉시간/스펙트럼 변화 | O | O | O |
| 1~3현 브리지 결합 고유모드(정규모드 주파수·방사 가중치·팬) | O | O | O |
| 결합 현 기반 맥놀이 제거·디튜닝 신뢰도 계측 | O | O | O |
| 계측 디튜닝 후보 고유모드 사전계산·복소 회전 누적 최적화 | O | O | 벤치마크 O |
| WAV/AIFF/FLAC 등 원본 오디오 컨테이너의 SHA-256·바이트 크기 출처 기록 | O | MeasurementJob + `.sfimdb` | O |
| `.sfimdb` 데이터셋 불러오기·병합, 동일 SHA+매핑 중복 제거 | O | Measurement Studio Load/merge | O |
| 반복 타건 에너지 엔벌로프 정렬, 지연·상관·신뢰도 | O | 오프라인 계측/검증 API | O |
| 반복 타건 통계(중앙값·센트 표준편차·비조화성 MAD) | O | `.sfimdb`·품질 보고서 | O |
| 키/벨로시티 커버리지 감사 및 구간 누락 탐지 | O | Measurement Studio 병합 보고 | O |
| 반복 타건 프로파일 강건 집계, 마이크 관점 분리 | O | MeasurementJob 결과 프로파일 | O |
| 다중 지표 재합성 평가(엔벌로프·부분음 스펙트럼·스테레오) | O | Compare with original | O |
| 고해상도 잔차 격자(384 bins, 48 bins/octave) 및 L/R 잔차·국소 위상 계측 | O | MeasurementJob | 합성 스테레오 fixture O |
| 다중 건반 지속 모달 피크 추출 및 -3 dB 대역폭 기반 Q 추정 | O | MeasurementJob→InstrumentProfile | 합성 1,777 Hz 모드 fixture O |
| 모드별 pan·스테레오 위상·confidence·provenance 저장 | O | `.sfim` profile + `.sfimdb` | 저장/복원 O |
| 모드별 equal-power 방사와 중심주파수 국소 all-pass 위상 적용 | O | ModalBank / 16 채널 | O |
| 교정된 다중 센서 임팩트 FRF CSV 가져오기 (힘 기준 SI 단위/N, coherence 포함) | O | Measurement Studio 소스 통합 (JUCE 빌드 미검증) | 합성 FRF fixture O |
| 3–32개 공간 센서 기반 모달 주파수·Q·복소 형상 추정 | O | FRF CSV → BodyMode v6 | 합성 1,734Hz 모드 fixture O |
| `.sfimdb` v2 임팩트 FRF 저장·병합 및 v1 마이그레이션 | O | Measurement Studio 데이터셋 | 저장/복원·병합 O |
| `.sfim` v6 BodyMode 공간 형상 저장 및 v1–v5 마이그레이션 | O | Profile / ModalBank | 저장/복원·레거시 호환 O |
| `.sfim` v7 브리지 포인트 mobility + v8 reciprocal multi-port + v9 calibrated per-note bridge route 저장, v1–v8 마이그레이션 | O | Profile / Measurement Studio / MultiPortBridgeBank API | 저장/복원·합성 FRF·Tustin 회귀 O |
| 측정된 모달 형상으로부터 L/R 방사량·국소 위상 구성 | O | ModalBank 프로파일 구성 경로 | 합성 공간 응답 O |

## 미구현·제한
- 출력 비트 깊이 선택은 MME만 가능. WASAPI는 JUCE가 고르며 현재 값만 표시.
- Stage 13은 노트 잔차 기반 추정(source=1)을 제공한다. Stage 14는 교정된 힘 기준 임팩트 FRF와 센서 좌표로 직접 모달 데이터를 가져오는 경로(source=2)를 추가한다. 두 경로 모두 최종 재생은 compact 2채널 pan/phase 근사이며, 연속 3D 방사장·room response·유한요소/브리지 임피던스 해석을 완성한 것은 아니다. FRF 데이터는 동일 sample rate/FFT/응답축/응답종류 단위로 각각 피팅해야 한다.
- 녹음 공간(잔향)은 계측하지 않고 기본 공간 모델 사용.
- 릴리스 샘플은 키오프 잡음 평균값에만 반영. 새 댐퍼 시간 파라미터는 프로파일별 설정이 가능하지만, 실물 페달/댐퍼 계측으로 보정된 값은 아님.
- 페달 다운 샘플의 별도 분석 없음(공명은 모델로 생성). Stage 11부터 Measurement Studio에서 per-key geometry CSV를 불러와 `AnalysisSettings::stringPhysicsProvider`에 공급할 수 있다. `.sfimdb`는 PCM을 포함하지 않으며 Stage 14의 FRF 배열과 원본 파일 참조/해시만 보존한다.
- 해머-현 접촉은 RK4로 적분하는 축약된 비선형 접촉·펠트 히스테리시스 모델이다. 실제 펠트 점탄성, 해머 생크/헤드 굽힘, 접촉 위치별 유한요소 모델은 없으며, 파라미터는 실제 해머 계측으로 아직 보정되지 않았다.
- 웨이브가이드는 공명에 사용한다. 1~3현 본 진동은 브리지 결합의 축약 정상모드 주파수·방사 가중치를 가산/페이저 커널에 적용한다. 전체 현-브리지-공명판의 파동/유한요소 결합 시뮬레이션은 아니다.
- 악기군별 여기 모델은 분석적 근사 단계다. 활-현 마찰의 물리 시뮬레이션, 브라스 립/리드의 비선형 유체-구조 모델, 드럼막/말렛 바의 물리 타격 모델은 아직 없음.
- 페이저는 Float32, 믹스·필터·리버브는 Float64 (지시서의 "내부 전체 Float64"와 다름).
- 부하가 크면 새 음의 공진기 수를 줄임(128음 초과 96개, 256음 초과 48개).
- AVX-512, ICQT/ISTFT 재구성, 애프터터치 없음.
- 스테레오 계측은 채널 에너지/상관도와 재합성 밸런스 비교를 포함하지만, 마이크 간 도착 시간·위상으로 공간 음장을 복원하지는 않음.
- 브리지 결합 계수는 키 범위에 따른 기본 prior이며, 일반적인 단일/근접 마이크 녹음만으로 직접 식별했다고 볼 수 없다. `unisonDetuneConfidence`는 감쇠 잔차의 상대 개선율이지 통계적 확률이 아니다. 관측 정보가 부족하면 디튜닝을 0으로 보고해 허위 정밀도를 피한다.
- 모드휠 비브라토는 지속형(비해머) 악기에만 적용.
- SFZ는 첫 파일만 자동 선택, `#include`/`#define` 미지원. 암호화·독점 형식 미지원.
- 화면 건반(JUCE MidiKeyboardState)과 Standalone 플레이어는 JUCE 내부 잠금을 사용.
- Bank 0은 128개 GM 프로그램 번호와 이름을 제공하며, 각 번호에 절차적으로 생성된 GM-inspired 프로파일을 연결한다. 이 프로파일들은 네 가지 출발 악기 모델(피아노·전자 건반·오르간·플럭 기타)을 스펙트럼·엔벌로프·공명 파라미터로 변형한 것이며, 128개의 실제 샘플/정확한 GM 악기 재현 또는 인증된 GM 사운드뱅크가 아니다. 악기군별 플럭 위치 스펙트럼, 보잉/앙상블 미세 변동, 말렛·브라스·리드·파이프 트랜지언트가 적용된다. 다만 완전한 유체-구조/활 마찰/막 진동 물리 모델은 아니다. Bank 0 이외의 MSB/LSB는 안전하게 프로그램 0으로 대체한다. MIDI Program Change는 해당 채널에만 적용되고 기존 보이스는 시작 시점의 합성 파라미터를 유지한다. 채널별 모달 바디·공명·FDN 리버브는 새 프로그램 설정을 사용한다. 16-Part Mixer에서 채널별 프로그램 또는 사용자 프리셋, 레벨, 팬, 리버브 전송을 설정하고 플러그인 상태에 저장할 수 있으나, JUCE GUI/VST3 상태 왕복은 아직 실행 검증하지 않았다.

- 현 물리 보정의 confidence는 계측 품질에서 유도한 휴리스틱 점수이며, 보정된 통계적 확률은 아니다.
- 현 장력/유효 탄성률 역산은 균일한 원형 실선 근사다. 실제 감긴 저음현, 코어/권선 복합 구조, 브리지 이동도, 공명판 결합을 설명하지 못하며, geometry 입력이 없는 음원에서는 값을 만들지 않는다.
- 댐퍼 접촉/해제는 decay coefficient를 프로파일 시간상수로 스무딩하는 축약 모델이며, 실제 펠트 접촉 압력/면적/마찰을 풀지 않는다.


## Stage 10 additions

- Measurement Studio: optional automatic source-guided calibration toggle (enabled by default).
- Per-note calibration: multi-window partial-envelope fitting of fast/mid/slow T60, mix weights and partial level.
- Safeguards: confidence gate, bounded gain and decay parameters, stable-improvement acceptance, original-model fallback.
- Reports: before/after envelope error, refined partial count and aggregate mean error reduction.
- Automatic source-guided per-note calibration: multi-window fitting of partial amplitude and triple-decay envelope with confidence gating and bounded correction; GCC/Clang CTest and dedicated calibration benchmark verified.


## Stage 11 additions

- Versioned `.sfimdb` export stores note/noise sample provenance, key/velocity mapping, decoded audio metadata, complete per-partial models, eight noise bands, residual spectrum grid, string physical metadata and calibration results (PCM/raw STFT remain external).
- Per-key velocity-layer coverage and sparse-key warnings are included in Measurement Studio quality reporting.
- Strict per-key string geometry CSV import is connected to `AnalysisSettings::stringPhysicsProvider`; missing keys are not extrapolated.
- Dataset save/load roundtrip, provenance, physical metadata and geometry CSV range tests are covered in GCC/Clang core tests. JUCE UI compilation and Windows execution remain unverified.


## Stage 12 additions

- SHA-256 content identity and source byte size are stored for note/noise records. The digest is over original container bytes, not decoded PCM.
- `.sfimdb` supports transactional in-memory merge. Same SHA-256 plus same mapping is deduplicated; distinct files remain repeated takes; un-hashed records are retained.
- Repeated takes can be aligned with a polarity-insensitive channel-energy envelope at 1 ms resolution, grouped for robust statistics, and aggregated into the playable model without merging microphone perspectives.
- The coverage audit adds missing-key, insufficient-layer and uncovered velocity-range diagnostics.
- Resynthesis comparison includes aligned multi-window RMS envelope error, partial-level spectral error, and stereo balance/correlation objective. It is not a psychoacoustic metric.
- GUI source changes are integrated but JUCE/Windows compilation remains unverified in this environment.


## Stage 13 additions

- Body residual analysis uses a 384-bin logarithmic grid (48 bins/octave, starting at 50 Hz) and preserves stereo left/right residual magnitudes plus a local inter-channel phase estimate. Old 160-bin `.sfimdb` records without stereo arrays remain readable.
- Persistent cross-key body modes estimate centre frequency, -3 dB bandwidth/Q, stereo power balance, inter-channel phase, heuristic confidence and source provenance. Modes are marked as note-residual estimates (`source=1`), not direct soundboard impact measurements.
- `ModalBank` applies per-mode gain/Q/equal-power pan and a local first-order all-pass phase approximation. Legacy 3-field profile body modes preserve the prior alternating-pan layout.
- GCC 14.2 Release and Clang 17 Release+AVX2 passed all 9 CTest groups. The Stage 13 smoke passed under ASan/UBSan; the full sanitizer suite was not completed. At 384 voices, observed maximum audio-block time can exceed 5.333 ms, so target-hardware real-time behavior remains to be profiled.

Details: [Stage 13 soundboard/spatial model](STAGE13-SOUNDBOARD-SPATIAL-MODEL.md).


- 교정된 임팩트 FRF CSV는 이미 힘 채널로 나눈 SI 단위/N 응답이어야 한다. 일반 PCM만으로 입력 FRF를 추정하지 않는다. 현재 CSV는 엄격한 20열 형식이며 따옴표가 있는 쉼표 포함 경로/ID를 지원하지 않는다.
- FRF 기반 모드 형상은 strongest excitation setup의 복소 센서 응답을 정규화해 보존한다. 서로 다른 임팩트 위치를 복소 평균하면 모드 부호가 상쇄될 수 있어 한 setup을 사용한다. confidence는 heuristic이며 실제 불확도 추정치가 아니다.
- Stage 14 synthetic FRF fixture는 알고리즘 연결과 serialization을 확인하는 용도이며 실제 피아노 공명판의 물리 검증이 아니다. 교정 해머·힘 센서·다중 가속도계/레이저 진동계 데이터가 필요하다.
- `.sfimdb` v2는 직접 FRF 배열을 저장하며 v1을 읽어 빈 impact response 목록으로 마이그레이션한다. `.sfim` v6는 각 body mode에 공간 형상 점을 저장하고 v1–v5를 빈 형상으로 마이그레이션한다.
- Stage 16 adds a strict 2–8 port reciprocal velocity/force FRF fitter and fixed-size 8-port/24-mode Tustin state-space API. Stage 17 connects explicitly mapped/calibrated notes through a reduced-order Thevenin source impedance boundary. The loaded bridge velocity changes audible output; the individual partial oscillators do not yet implement distributed reflected-wave feedback.
- Stage 17 uses `.sfim` v9 per-note bridge-port mapping and calibrated SI audio velocity scale. Old profiles migrate unconnected. GCC 14.2 and Clang 17 Release each passed all 15 CTest groups in split runs, including a no-allocation mapped-playback regression. Full Stage 17 ASan/UBSan suite (the dedicated core smoke passed), JUCE GUI build, Windows MSVC, Standalone/VST3, pluginval, DAW and real-hardware validation remain incomplete.


## Stage 15 — Bridge coupling

- Calibrated driving-point velocity/force FRF fitting for isolated bridge mobility modes.
- Effective single-DOF modal mass, damping and stiffness estimates with measured provenance.
- `.sfim` v7 point-mobility and v8 reciprocal multi-port bridge model persistence; v1–v7 migration without fabricated bridge measurements.
- Fixed-size, allocation-free BridgeMobilityBank ahead of soundboard ModalBank.
- Measurement Studio action to fit/apply bridge mobility from imported impact FRFs.
- No full distributed bridge impedance inversion, FEM, or real-piano validation is claimed.


## Stage 15 — Bridge point mobility (current)

- Import calibrated, co-located velocity/force point-mobility FRFs only; remote or acceleration/force-only sensors are rejected for driving-point fitting.
- Fit resonance, -3 dB Q and isolated-SDOF effective modal mass, damping and stiffness; mark the values as effective equivalents, not distributed-bridge identification.
- `.sfim` profile v9 stores Stage 15 point-mobility, Stage 16 reciprocal multi-port models, and Stage 17 per-note `bridgePort` plus port SI velocity scale; v1–v8 migrate with no playback mapping or invented calibration scale.
- The fixed-capacity `BridgeMobilityBank` has 24 modes, no audio-thread allocation, safe bypass for invalid configurations, and reset semantics that retain model configuration.
- Measurement Studio `Fit bridge mobility...` applies the fitted model to a measured profile; action controls use two rows at the default editor width. JUCE GUI compilation was not available in this environment.
- GCC 14.2 Release and Clang 17 Release+AVX2 passed all 12 CTest groups in split runs. GCC Debug ASan/UBSan passed the dedicated Stage15CoreSmoke. The bridge-only 16-channel/24-mode benchmark measured GCC 143.5 µs mean / 235.5 µs p95 and Clang 127.9 µs mean / 189.6 µs p95 for a 256-sample block.
- Actual calibrated piano point-mobility measurements, Windows MSVC, Standalone/VST3, pluginval, DAW and hardware checks remain outstanding. This is not a bridge FEM or complete distributed-impedance inversion.

Details: [Stage 15 bridge mobility](STAGE15-BRIDGE-MOBILITY.md).


## Stage 17 — audible string/bridge boundary

| 기능 | 구현 | 통합 | 테스트 |
|---|---|---|---|
| `.sfim` v9 per-note `bridgePort` 및 port `audioVelocityScaleMPerS`, v1–v8 안전 마이그레이션 | O | Profile / Engine | 저장·복원·구버전 미활성화 O |
| 현 물리량 기반 이상 현 characteristic source impedance | O | Voice | 파라미터 검증 및 합성 fixture O |
| 동일 포트 보이스 Thevenin source aggregation | O | Engine render path | 다중 note/port 경계식 O |
| 양방향 multi-port bridge load solver와 audio replacement | O | Engine → body/sympathetic/reverb | Audible-output difference, energy accounting O |
| 매핑된 playback의 audio callback 무할당 | O | `Engine::process()` | allocation-counter regression O |
| worker scratch를 실제 작업자 수에 맞춰 prepare-time 할당 | O | Engine prepare/release | multithread parity + workspace benchmark O |

**제한:** 이것은 이상 현 characteristic impedance를 이용한 Thevenin 경계 축약 모델이다. 각 부분음 oscillator 안에 분포 반사파를 재주입하거나 실제 현의 공간파동 방정식을 푸는 모델은 아니다. 실제 피아노 교정 geometry, port velocity scale, multi-port FRF가 필요하며 합성 fixture 결과를 실물 정확도로 해석하지 않는다.
