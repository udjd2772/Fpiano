# 외부 의존성

| 구성 | 버전 | 라이선스 | 비고 |
|---|---|---|---|
| JUCE | 8.0.13 (`7c9d3783…`) | AGPLv3 또는 JUCE 8 상용 | https://juce.com/legal/juce-8-licence/ |
| VST3 SDK | JUCE에 포함된 사본 | MIT (Steinberg, 2025) | VST는 Steinberg 상표 |
| FLAC, Ogg Vorbis | JUCE에 포함 | BSD 계열 | 계측 시 디코딩 |
| libogg 1.3.5, libopus 1.5.2, opusfile 0.12 | CMake가 커밋 고정으로 내려받음 | BSD-3-Clause | 계측 시 Ogg Opus 디코딩, `SFIM_ENABLE_OPUS` |
| pluginval | 1.0.4 (CI에서만, 해시 고정) | GPLv3 | 배포물에 포함 안 함 |

상업 배포 전에 각 라이선스 원문을 직접 확인하십시오. 법률 자문이 아닙니다.
