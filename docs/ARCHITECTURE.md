# 아키텍처

```
라이브러리 ─► MeasurementEngine ─► InstrumentProfile(숫자) ─► SynthesisEngine ─► 출력
                                     ▲ PresetLibrary             ▲ MIDI, Parameters
```
- `sfim_core` (JUCE 비의존): `Core, DSP, Effects, MIDI, Profiles, Presets, VoiceManager, SynthesisEngine, MeasurementEngine`
- `VST3/PluginProcessor`: 플러그인과 Standalone이 공유하는 유일한 프로세서. `GUI/`가 그 편집기.
- `Standalone/`, `Audio/`: 장치 관리와 MME.

두 엔진은 `InstrumentProfile`로만 연결되며 원본 PCM은 넘어가지 않습니다.

MIDI Omni 모드에서는 16개 채널의 Note/Voice 소유권과 주요 컨트롤러 상태(서스테인·소스테누토·피치벤드/RPN·모드휠·볼륨·익스프레션·소프트페달·팬·리버브 전송)를 분리합니다. Bank Select(MSB/LSB)와 Program Change는 채널별로 처리합니다. Bank 0은 128개 GM 프로그램 번호/이름과 128개의 GM-inspired 절차 프로파일을 제공합니다. 각 채널은 프로그램 0..127 중 하나 또는 사용자 프로파일을 선택합니다. Bank 0이 아닌 MSB/LSB는 안전하게 프로그램 0으로 대체합니다. 각 채널은 별도 프로파일 포인터, 모달 바디, 공명 현, FDN 리버브와 노이즈 버스를 가집니다. 프로파일 v2는 악기군별 여기 파라미터(플럭 위치, 어택 트랜지언트, 미세 변조)를 포함하며, 보이스는 시작 시 악기별 배음 모델과 기계 노이즈/댐퍼 정보를 스냅샷으로 복사하므로 프로그램 변경이 기존 보이스를 강제 종료하지 않습니다. 다만 같은 채널의 기존 잔향/바디/공명은 프로그램 변경 후 해당 채널의 새 이펙트 네트워크를 공유합니다.

`src/Validation`은 계측 결과를 합성엔진으로 다시 렌더해 원본과 비교하는 선택 모듈입니다. 계측엔진은 합성엔진을
직접 참조하지 않고 `AnalysisSettings::verifier` 콜백으로만 호출합니다.

## 스레드
| 스레드 | 역할 |
|---|---|
| 오디오 | `Engine::process` — 엔진 내부는 할당·잠금·파일 접근 없음 (할당은 테스트로 확인) |
| RealtimePool 작업자 | 보이스 렌더. (epoch, index) CAS로 작업 분배 |
| 메시지/호스트 | 프로파일 교체, 상태 저장 (mutex는 여기서만) |
| 계측 작업자 | 파일 단위 병렬 분석 |

프로파일 교체는 `pending → current → retired` 원자 포인터로 넘기고, 해제는 제어 스레드가 합니다.


## 악기군별 여기 모델 (프로파일 v2)

프로파일에는 16 GM 계열을 나타내는 여기 설정이 저장된다. 플럭 계열은 스트링 구간의 여기 위치에 따른 sinc 형태 모달 가중치를 사용하고, 보잉/앙상블/패드는 고정 크기 상태의 재귀 변조기를 사용한다. 말렛·브라스·리드·파이프·FX는 고정 크기 공진 노이즈 버스로 별도 어택 트랜지언트를 낸다. 이 모델은 오디오 스레드에서 할당 없이 실행되는 제어 가능한 근사 합성이다. 완전한 활 마찰·립/리드 비선형 모델이나 드럼막 시뮬레이션은 아직 구현하지 않았다.
