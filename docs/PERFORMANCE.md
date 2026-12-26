# 성능

## 실시간 합성엔진

2026-12-26 Stage 9 최종 코드의 Linux 컨테이너 quick run 결과다. 논리 스레드 3개, AVX2 사용 가능, 48 kHz / 256 samples / 60 blocks / 감쇠하지 않는 피아노 배음·페달·연속 재타건 조건이다. 한 블록 실시간 마감은 5.333ms다. **이 수치는 Windows나 사용자의 PC 성능이 아니며, 짧은 벤치마크의 최대값은 스케줄러 영향을 크게 받는다.**

```
hardware threads: 3, AVX2: yes
deadline per 256-sample block at 48 kHz: 5.333 ms
simd    poly   voices  workers   mean_ms    max_ms    load_%
scalar  64     70      0           5.836     6.968    109.4%
scalar  128    134     0           7.771    14.615    145.7%
scalar  256    262     0          15.212    21.046    285.2%
scalar  384    390     0          21.107    27.014    395.8%
scalar  64     70      2           3.541    22.609     66.4%
scalar  128    134     2           4.188    23.393     78.5%
scalar  256    262     2           9.105    37.693    170.7%
scalar  384    390     2          13.086    41.499    245.4%
avx2    64     70      0           1.325     1.687     24.8%
avx2    128    134     0           1.650     2.148     30.9%
avx2    256    262     0           2.921     4.576     54.8%
avx2    384    390     0           4.177    10.946     78.3%
avx2    64     70      2           1.018     2.713     19.1%
avx2    128    134     2           1.200     1.644     22.5%
avx2    256    262     2           1.928     2.690     36.2%
avx2    384    390     2           2.249     3.198     42.2%
```

AVX2 384 voice의 평균은 4.177ms(작업자 없음), 2.249ms(작업자 2명)로 5.333ms 평균 예산 안에 있다. 이번 짧은 실행에서 작업자 2명은 관측 최대 3.198ms였으나, 단일 작업자는 10.946ms의 마감 초과 스파이크가 관측됐다. 이는 실시간 안정성을 보증하는 표본이 아니며, Windows 실기기·오디오 인터페이스에서 별도 장시간 검증이 필요하다. Scalar는 평균 처리 시간부터 실시간 마감을 넘는다.

## 계측엔진 오프라인 분석

`sfim_measure_benchmark`는 48 kHz, 2.5초, 32개 부분음으로 구성한 결정적 합성 녹음을 반복 계측한다. Linux GCC 14.2 Release, 논리 스레드 3개 환경에서 15회 측정한 최종 Stage 9 결과:

```
mean_ms=117.981 p95_ms=120.488 notes_per_second=8.48
mean_abs_tuning_cents=0.00000  (known 440 Hz synthetic reference signal)
```

이 벤치마크는 분석 처리량의 회귀 추적용이며 실제 악기 계측의 정확도·청감 품질을 뜻하지 않는다. 별도 오프빈 정밀도 테스트는 440.371Hz 톤의 기준 tuning cents 대비 0.08 cent 허용오차를 검사한다.

## 해석

측정엔진은 분석 전용 스레드에서 실행된다. FFT twiddle 재사용, 두 구간 평균, 필요 이상의 zero-padding 제거로 분석 비용을 줄이고, phase tracking으로 서브빈 주파수 정밀도를 유지한다. 합성엔진은 float SIMD 경로를 유지하고 double phase trajectory를 1,024 샘플마다 반영해 장시간 주파수 드리프트를 줄인다.

측정 환경 결과만으로 실시간 안정성·음질을 확정하지 않는다. Windows 실기기, 오디오 인터페이스 및 DAW에서 실제 버퍼 underrun, CPU·메모리, 청감 테스트가 필요하다.

## Stage 17 — 실제 엔진의 결합 브리지 재생 경로

2026-12-26, Linux GCC 14.2 Release 및 Clang 17 Release+AVX2에서 측정한 합성 스트레스 결과다. 352개 활성 보이스를 16개 MIDI 채널에 분산하고, 8포트/24모드 결합 브리지, 작업자 2명, 48 kHz / 256 samples 조건으로 실제 `Engine::process()` 콜백을 측정했다. 한 블록 마감은 5.333ms다. 각 컴파일러에서 다섯 번 실행한 값의 중앙값:

| Compiler | Median mean block time | Median p95 | Five-run maximum observed |
|---|---:|---:|---:|
| GCC 14.2 | 3.868ms | 5.494ms | 33.603ms |
| Clang 17 | 4.470ms | 6.945ms | 18.712ms |

평균 처리시간은 블록 예산 안이지만 p95는 두 컴파일러 모두 예산을 넘고, OS 스케줄링 영향을 받은 큰 최대 지연도 관측됐다. 그러므로 352개 결합 보이스에서 하드 실시간 성능을 보장하지 않는다. 이 데이터는 합성 테스트 소스 임피던스/포트 매핑으로 만든 Linux 벤치마크이며 실제 피아노 FRF나 Windows 사용자 시스템 측정값이 아니다.

`Engine::realtimeWorkspaceBytes()` 기준 작업자 2명 구성의 worker/merge scratch는 약 0.38 MiB다. 이 값은 보이스 저장소와 DSP 상태 메모리를 포함하지 않는다. 작업자 수에 맞춰 `prepare()`에서 할당하며 오디오 콜백 중 재할당하지 않는다.

Stage 17의 mapped playback 경로는 allocation-counter 회귀를 통과했다. 이는 `Engine::process()`가 해당 테스트 경로에서 동적 메모리를 할당하지 않았음을 확인하는 것이며, OS/드라이버/플러그인 전체의 무할당 또는 실시간 마감을 보장하지 않는다.
