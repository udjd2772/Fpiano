# 계측엔진

파일마다:
1. 온셋 검출, 채널별 에너지 및 좌우 상관도 측정. 단순 L/R 평균에서 발생할 수 있는 역위상 상쇄를 피하기 위해 초기 신호 RMS가 가장 큰 채널을 분석 신호로 선택한다.
2. **VQT**: 매핑 건반과 맞지 않는 에너지 경고, 밝기(스펙트럼 중심) 변화.
3. 최대 두 개의 겹치는 Hann FFT 구간의 평균 스펙트럼에서 배음 피크를 찾고, 위상 기반 미세 보정으로 서브빈 주파수를 추정한다.
4. 긴 FFT의 피크를 추적하며 `(f_h/h)² = a + aB·h²` 가중 회귀(이상치 제거)로 f1, B 추정.
5. 배음별 복소 복조 포락선 추출.
6. 2·3현 음: 처음 6개 배음에 공통인 디튠 값을 맥놀이 모델(`|cos πΔft|`, 3현 `|1+2cos 2πΔft|/3`)로 탐색.
7. 맥놀이를 제거한 포락선에 1단/2단 선형 회귀(dB)를 적용해 감쇠 추정, R² 신뢰도.
8. STFT → **HPSS** → 배음 빈을 제외한 타악 성분의 옥타브 대역 잡음과 감쇠.
9. 여러 건반에 공통으로 남는 잔차 피크 → 바디 모드(식별되지 않으면 바디 모드 없음).

## 정밀도 보강 세부사항

- 스테레오 좌우 상관도가 -0.35 미만이면 역위상/강한 위상차 경고를 기록한다. `NoteReport`는 분석에 선택된 채널 번호와 L/R 상관도를 포함한다.
- `spectrumOf`는 겹치는 Hann 구간 2개의 크기 스펙트럼을 평균한다. 단일 타격 위상이나 한 순간의 비트 널에 대한 의존성을 낮춘다.
- 초기 국소 스펙트럼 피크는 중첩된 복소 프로브의 phase advance로 미세 보정한다. trial frequency가 예측하는 phase advance를 제거하고 잔여 위상으로 주파수를 수정하되, 국소 FFT 주엽 밖으로 이동하지 못하도록 제한한다.
- twiddle factor는 thread-local FFT 크기별로 재사용한다. 분석 FFT에만 적용되며 오디오 콜백에서는 호출되지 않는다.
- zero-padding을 두 배로 늘려 실제 주파수 분해능이 증가한 것처럼 취급하지 않는다. 최종 미세 주파수는 복소 위상 추적으로 얻는다.

전체 결과는 공통 게인 하나로 정규화해 상대 다이내믹을 보존하고, 비조화성 이상치는 주변 건반 중앙값으로 바꾼다.

## 원본 대비 비교 (Compare with original)

계측한 음을 다시 합성해 원본과 배음 레벨을 초반(onset)과 약 1초 뒤(late)에서 비교하고 dB 오차를 보고서에 적는다.
배음 레벨 비교이며 청감 유사도 점수가 아니다.

## 파일 이름 규칙 (SFZ가 없을 때)

`C4`, `F#3`, `midi060` / `v100`(MIDI 벨로시티), `v3`·`vl3`(레이어 번호, 16 이하) / `rr2` / `rel` / `pedal`.
C4 = MIDI 60.

## 검증 범위와 한계

합성 파형은 정확한 정답을 아는 왕복 시험을 포함하고, 오프빈 440.371Hz 톤의 tuning cents 0.08 cent 허용오차 테스트와 역위상 스테레오 상쇄 방지 테스트를 통과했다. 이 결과는 통제된 합성/시험 신호에서의 회귀 검증이지 실제 악기 계측의 절대 오차를 의미하지 않는다.

디튠 추정은 합성에 쓰는 것과 같은 현 배치(등간격 디튠, 같은 세기)를 가정한다. 실제 녹음에는 연주자, 타건 위치, 마이크·공간, 비선형 발음, 피치 변화 등이 존재하므로 별도 기준 녹음과 청감 검증이 필요하다.


## Automatic calibration (Stage 10)

After analysis, MeasurementJob can refine each note's partial amplitude and triple-decay envelope against up to twelve source windows. The bounded fitter is confidence-gated and accepts only stable error reductions. This pass is offline; it does not run in the audio callback. It does not estimate missing geometry, microphone response, room response or material properties. See `STAGE10-AUTOMATIC-CALIBRATION.md`.
