# 합성엔진

64샘플 단위 처리. MIDI 이벤트 위치에서 블록을 나눕니다.

1. **Note On**: 프로파일의 건반·벨로시티를 보간(`InstrumentProfile::build`) → `Voice::start`.
2. **보이스**: 레인(배음×현, 최대 192)마다 SIMD용 float 회전 페이저와 `e1 + e2 + e3` 부분음별 빠른·중간·긴 감쇠 3중 지수 혼합. 8레인 SIMD.
3. **정밀 위상 기준**: 보이스별 기준 각주파수/위상 궤적은 double로 유지한다. 16개의 내부 64샘플 블록(최대 1,024샘플)마다 float SIMD 페이저를 double 기준 위상으로 재앵커한다. 피치벤드 변경 전에는 보정 대기 샘플을 먼저 반영해 위상 연속성을 보존한다.
4. **버스**: 건조 신호 + 모달 바디 + 웨이브가이드 공명 + 절차적 잡음 → FDN → 폭 → DC 차단 → 음량 → -1.4 dBFS 이상만 부드럽게 제한.

보이스 배열은 384 + 페이드용 32칸을 미리 확보합니다. 스틸은 약 4 ms 페이드,
우선순위는 키를 뗀 작은 음 → 페달 유지음 → 누르고 있는 음입니다.
같은 건반을 다시 치면 이전 음을 일부 댐핑한 꼬리로 남깁니다(건반당 최대 4개).

위상 궤적은 double로 추적하지만 파형 레인 누산과 AVX2 커널은 float 기반이다. 이는 장시간 주파수/위상 드리프트를 줄이는 변경이지 전체 엔진이 double precision이라는 의미는 아니다. 더 낮은 잡음 바닥·초고다이내믹 범위가 필요하면 double accumulation, Kahan/Neumaier 합산, 악기별 비선형 물리 모델을 별도 평가해야 한다.


Stage 7 profile v3 stores per-partial T60fast/T60mid/T60slow and midMix/slowMix. The SIMD kernel advances three envelope components for each partial; this improves measured decay-shape representation but increases per-lane arithmetic. See [STAGE7-TRIPLE-DECAY.md](STAGE7-TRIPLE-DECAY.md).


## Stage 17 — calibrated string/bridge playback boundary

- A note is coupled only when its v9 `NoteModel.bridgePort` is nonnegative, the selected `coupledBridge` has a corresponding port with positive `audioVelocityScaleMPerS`, and the note has nonzero-provenance string tension and linear density. Legacy/default profiles remain on the original direct-audio path.
- `Voice` estimates the lossless-string characteristic mechanical source impedance `Zs = sqrt(T * mu) * stringCount` from the note's supplied/measured tension `T`, linear density `mu`, and unison count. Its normalized free-velocity source is converted to m/s by the explicitly calibrated port scale. This is a Thevenin approximation; it is not a full distributed-string impedance model.
- Multiple voices sharing a port are combined as parallel mechanical source equivalents: `Zeq = sum(Zs_i)` and `Veq = sum(Zs_i * Vfree_i) / Zeq`. `MultiPortBridgeBank::processTerminated` solves `F = Zeq * (Veq - Vbridge)` implicitly with a fixed-size passive multi-port modal state. The loaded bridge velocity replaces only mapped voices' direct stereo sound, is spatially panned from bridge-port X coordinates, and then feeds the existing body/sympathetic/reverb path.
- The sample-domain force/velocity boundary is passive for the calibrated linear Thevenin/bridge model and avoids an artificial block feedback delay. The free-velocity partial oscillator states themselves are not advanced with a distributed reflected-wave string model; Stage 17 therefore provides a reduced-order loaded playback boundary, not a complete nonlinear string/bridge/soundboard digital twin.
- The port force-gain matrix is cached while per-port source impedances remain unchanged. Worker/merge audio scratch buffers are sized in `prepare()` for the actual worker count; the audio callback uses preallocated buffers and fixed-size stack arrays. `Engine::realtimeWorkspaceBytes()` reports worker/merge scratch only, excluding voices and DSP state.
