# 검사 범위와 한계

[검토 개요](README.md) · [항목별 색인](INDEX.md) · [실험 실행법](probes/README.md) · [진단 CSV](diagnostics.csv)

## 검토 대상

기준 커밋 `42fcd7d5`의 추적 경로 3,818개 중 `src/`가 1,544개다. 변경 파일 목록으로 범위를 좁히지 않았다. 실행 경로를 따라 게임 본체, 저장소, 선곡과 채보, 입력·오디오·영상·스킨, 플랫폼 연동, 빌드 스크립트, 워크플로와 검증 코드를 나누어 살폈다. 사양은 [기능 문서](../../features/personal-chart-goals.md)와 [기존 테스트](../../testing/README.md) 등 해당 항목에 연결한 자료와 대조했다.

모든 파일의 모든 분기를 실행했다는 뜻은 아니다. 외부 라이브러리·서브모듈 자체에 대한 전수 검토는 범위에 포함하지 않았다. 통합 조건을 확인할 때 SDL 같은 의존성의 관련 코드는 읽었다. 생성된 파서의 실행 결과는 [채보 형식](formats.md)에 적었고 생성 파일은 수정하지 않았다. 종료된 다운로드 기능이나 외부 BMS 서비스는 연결하지 않았다.

근거 링크 중 13개 파일은 체크아웃에 포함된 서브모듈에 있다. SDL 파일 12개는 `5cc4465c`, bgfx 파일 1개는 `bgfx.cmake`의 `fb7480cb`가 가리키는 내부 `bgfx`의 `6d0d15f2`에서 확인했다. 해당 상대 경로는 서브모듈이 초기화된 로컬 체크아웃을 기준으로 한다.

## 빌드와 테스트

macOS arm64의 기존 디버그 빌드에서 다음 명령을 순서대로 실행했다.

```sh
cmake --build cmake-build-debug -j 6
ctest --test-dir cmake-build-debug --output-on-failure --no-tests=error -j 6
```

빌드 종료 코드 0, **CTest 559개 중 559개 통과**였다. CTest가 보고한 실제 시간은 149.35초였다. 라벨이 겹치는 테스트는 중복 집계하지 않았다. 같은 경로의 채보 교체, DB 잠금 뒤 프로필 전환, 임시 폴더로 이동하는 중 새 파일이 생기는 상황처럼 다른 조건은 [독립 실험](probes/README.md)으로 확인했다. 이 실험들은 CTest에 등록하지 않았으며 종료 코드 0은 관찰을 마쳤다는 의미다.

## 컴파일 경고와 정적 분석

- 이 빌드의 `compile_commands.json`에서 실제 존재하는 `src/` 아래 소스를 경로별로 한 번 선택했다. 앱과 테스트에 같은 파일이 있으면 앱 컴파일 옵션을 우선했다. 대상은 C++ 532개, Objective-C++ 9개, C 브리지 1개로 모두 542개다. 별도로 포함된 SQLite·tinyfiledialogs 구현과 Swift는 이 검사에서 뺐다.
- 한 번은 컴파일 대신 `-fsyntax-only`와 추가 경고 옵션으로 검사했다. 형 변환·범위·열거형 분기·초기화·도달 불가능한 코드·복사와 이동·잠금 주석 등을 확인했다. 두 번째는 `--analyze -Xanalyzer -analyzer-output=text -Xanalyzer -analyzer-config -Xanalyzer mode=shallow -w`를 사용했다. 처음에 제한 시간을 넘긴 파일 한 개를 별도로 재검사해 두 검사 모두 542개를 처리했다.
- [진단 CSV](diagnostics.csv)는 경로를 정규화해 `src/` 밖의 의존성 메시지를 제외했다. 같은 도구·파일·행·열·검사·메시지를 한 줄로 합쳤다. 헤더를 포함하는 단위가 많아 반복되는 진단은 출현 횟수로 남겼다. 앱 소스에서 추가 경고 10,899회가 1,326개, 정적 분석 286회가 46개로 정리됐다. 생성 파서가 포함돼 있다.
- **이 1,372개는 검토 항목 합계에 더하지 않았다.** 정적 분석이 보고한 널 참조 중 일부는 생성·호출 조건 때문에 도달하지 않았다. 반대로 Apple 객체 수명 관련 경고는 별도 전처리 검사에서 앱과 테스트의 컴파일 설정 차이를 확인해 [N34](native.md#n34)와 [T19](tooling.md#t19)로 묶었다. [조사 일지](investigation.md)와 각 분야의 제외 목록에 판단 근거가 있다.

### 같은 조건으로 경고 확인하기

`compile_commands.json`의 각 `command`를 인자로 분리한 뒤 첫 `-o` 앞까지 유지하고, 해당 항목의 `file`과 다음 옵션을 붙였다. 작업 디렉터리는 항목의 `directory`를 사용했다. 정적 분석 때는 아래 옵션 전체를 위의 `--analyze` 명령 옵션으로 바꿨다. 이 과정은 진단을 읽기 위한 것이므로 기존 오브젝트에 덮어쓰지 않는다.

```text
-fsyntax-only -Wall -Wextra -Wunreachable-code-aggressive
-Wshadow-field-in-constructor-modified -Wimplicit-fallthrough -Wthread-safety
-Wconditional-uninitialized -Wcomma -Wmove -Wrange-loop-analysis
-Wtautological-constant-in-range-compare -Wcast-align -Wimplicit-float-conversion
-Wshorten-64-to-32 -Wfloat-conversion -Wswitch-enum -Wmissing-field-initializers
-Wno-deprecated-declarations -fno-color-diagnostics
```

## 해석 시 유의점

- 재현은 실제 함수, 저장소, 합성 이벤트, 기존 테스트 대역 또는 관련 구현을 추출해 실행한 범위다. 예컨대 시작 실패 실험은 실제 초기화 함수의 반환값을 확인했고 모바일 창 실험은 SDL의 창 생성 조건을 확인했다. 실제 단말의 특정 앱 화면이 멈추는 장면을 관찰한 것으로 확대하지 않는다.
- Android·iOS·Windows·Linux와 macOS의 구현을 대조했지만 네이티브 기기, 앱 스토어, 실제 계정과 사용자 프로필, 운영 서버로 종단 간 시험하지 않았다. 권한·백그라운드 동작, 기기별 렌더링과 입력 지연, 실제 파일 공급자의 동시 수정 처리, 외부 서비스의 응답 순서는 별도 조건이다.
- 대용량 보관 파일은 작은 합성 자료에서 읽은 바이트·파일 수·저널 행·커밋 횟수로 비교했다. 수십~수백 GB 실자료의 소요 시간을 추정하지 않았다. SQLite 및 프로필 경계는 임시 DB와 합성 파일로 시험하고 계산으로만 확인한 상한은 구분했다.
- 병렬 컴파일과 일부 실험이 겹쳤고 기존 Swift 라이브러리의 macOS 대상 버전 차이로 링크 경고가 있었다. 계측 시간은 해당 실행의 참고치다. 건수·상태·연산량과 대조군을 우선한다.
- 배포 검사는 인자 해석, 격리된 컴파일 명령, 모의 도구와 패키지 자료에 한정했다. 배포 워크플로, 서명, Firebase 업로드, TestFlight 및 Play 전송은 실행하지 않았다.
