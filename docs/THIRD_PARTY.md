# 외부 의존성

| 구성 | 버전 | 라이선스 | 비고 |
|---|---|---|---|
| JUCE | 8.0.13 (`7c9d3783…`) | AGPLv3 또는 JUCE 8 상용 | https://juce.com/legal/juce-8-licence/ |
| VST3 SDK | JUCE에 포함된 사본 | MIT (Steinberg, 2025) | VST는 Steinberg 상표 |
| FLAC, Ogg Vorbis | JUCE에 포함 | BSD 계열 | 계측 시 디코딩 |
| zlib | 1.3.1 (51b7f2ab) | zlib | Kontakt 1~4 악기의 XML 압축 해제 |
| libogg 1.3.5, libopus 1.5.2, opusfile 0.12 | CMake가 커밋 고정으로 내려받음 | BSD-3-Clause | 계측 시 Ogg Opus 디코딩, `SFIM_ENABLE_OPUS` |
| pluginval | 1.0.4 (CI에서만, 해시 고정) | GPLv3 | 배포물에 포함 안 함 |

상업 배포 전에 각 라이선스 원문을 직접 확인하십시오. 법률 자문이 아닙니다.

## Kontakt 가져오기의 참고 자료

- [monomadic/ncw](https://github.com/monomadic/ncw) (MIT OR Apache-2.0): NCW 형식 설명을 참고해 자체 구현했습니다. `tests/fixtures/kontakt`의 `.ncw`/`.wav`는 이 저장소의 테스트 파일이며 MIT 고지(`NCW-FIXTURES-LICENSE.txt`)를 함께 둡니다.
- [ConvertWithMoss](https://github.com/git-moss/ConvertWithMoss) (LGPL-3.0, Juergen Mossgraber): NKI/모노리스 구조를 파악하는 데 참고했고 코드는 C++로 새로 작성했습니다. `Kontakt680Template.nki`는 이 저장소의 템플릿 파일로, 테스트에만 사용합니다.

Kontakt, NCW, NKI는 Native Instruments의 상표 또는 형식이며 이 프로젝트는 Native Instruments와 관련이 없습니다.
