# 빌드·배포·검증 도구

배포 명령, 서명, 업로드, 실제 환경 파일 없이 검사했다. [인자 검사](probes/tool_args.py)는 기준 커밋의 인자 처리와 예시 파일 로딩 구간만 빈 임시 디렉터리에서 실행한다. 앱 배포 결과는 코드에서 추적했다.

<a name="t01"></a>

## T01 · P1 · 재현 · 파일 경로를 빠뜨리면 두 Firebase 도구가 `--build-only`를 삼킨다

[Android](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L78)와 [iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_firebase_deploy.sh#L50) 모두 `--env-file` 다음에 인자가 하나 있는지만 확인한다. `--env-file --build-only`를 주면 옵션을 경로로 소비하고, [Android](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L193)와 [iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_firebase_deploy.sh#L97)의 파일 로더는 그 경로에 파일이 없어도 성공한다. [인자 검사](probes/tool_args.py)에서 양쪽 모두 종료 코드 0, `BUILD_ONLY=0`이었다. 기본 설정에 인증과 서명 값이 이미 있고 빌드가 성공하면 [APK 배포](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L730) 또는 [iOS 배포](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_firebase_deploy.sh#L246)까지 진행할 수 있다. 실제 전송은 하지 않았다.

값 자리의 알려진 옵션과 명시적으로 지정한 파일의 부재를 오류로 처리한다. 옵션 순서, 빠진 경로, 존재하지 않는 파일, 정상 파일을 나누고 잘못된 입력에서는 빌드와 배포 대역이 모두 호출되지 않는지 검사한다.

<a name="t02"></a>

## T02 · P2 · 재현 · 예시 환경 파일이 명령행의 배포 대상과 테스트용 Firebase 실행 파일을 덮어쓴다

[Android](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L126)와 [iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_firebase_deploy.sh#L63)는 명령행 값을 먼저 내보낸 뒤 [Android 환경 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L680)과 [iOS 환경 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_firebase_deploy.sh#L207)을 읽는다. [인자 검사](probes/tool_args.py)에서 양쪽 모두 그룹 `qa`와 가상 테스터가 [Android 예시](../../../scripts/android_firebase_deploy.env.example#L35)·[iOS 예시](../../../scripts/ios_firebase_deploy.env.example#L23)를 읽으면 `internal`과 빈 문자열로 바뀌었다. iOS의 지정 빌드 번호 42도 사라졌다. iOS는 [항상 internal을 포함](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/ios/Xcode/AsoBMaShow/fastlane/Fastfile#L44)하지만 이 경우 추가 그룹이 빠진다. Android의 버전 번호는 별도로 복원됐다.

특히 [Android 업로드 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/android_release_workflow_tests.py#L372)는 실제 체크아웃의 스크립트에 임시 `--firebase-cli`를 넘긴다. [예시 마지막 줄](../../../scripts/android_firebase_deploy.env.example#L52)을 그대로 둔 로컬 설정이라면 임시 실행 경로가 `firebase`로 바뀐다. 인증 조건까지 맞으면 실제 CLI를 호출할 수 있다. 이 테스트는 실행하지 않았다. 모든 명시적 옵션을 로딩 후 적용하고, 테스트는 임시 루트에 복사한 스크립트와 격리된 명령 검색 경로를 사용해 실제로 어떤 대역이 어떤 인자를 받았는지 검증한다.

<a name="t03"></a>

## T03 · P3 · 코드 · 독립 설치 NDK 검사가 NDK 확인 절차 전체를 건너뛴다

[Android 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/android_release_workflow_tests.py#L332)는 가짜 NDK와 버전 파일을 만든 뒤 `--build-only --skip-build`를 동시에 준다. [배포 스크립트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L691)는 이 조합에서 도구 및 [버전 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L399)을 건너뛰며 [빌드 없이 성공](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L726)한다. 파일이 없거나 버전이 달라도 이 테스트가 검증하는 종료 코드는 같다. [기존 임시 Gradle 대역](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/android_play_workflow_tests.py#L154)을 재사용해 `--build-only`만 주고 올바른 독립 설치에서는 한 번, 잘못된 버전이나 도구 파일이 없는 경우에는 0번 호출되는지 확인한다. 서로 모순되는 두 플래그는 [Play 도구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_play_deploy.sh#L38)처럼 거부한다.

<a name="t04"></a>

## T04 · P2 · 재현 · Ninja 증분 빌드에서 실행 파일에 이전 커밋 번호와 변경 여부가 남는다

- [기본 프리셋](../../../CMakePresets.json#L5)의 Ninja에서는 [갱신 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/cmake/BuildIdentity.cmake#L21)이 [빌드 식별 정보 오브젝트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L434)보다 먼저 실행되지만 변경 대상 헤더가 작업 산출물로 등록되어 있지 않다. Ninja가 기존 헤더 시각으로 컴파일 필요 여부를 결정한 뒤 [스크립트](../../../cmake/GenerateBuildIdentityConfig.cmake#L65)가 헤더를 바꾸면 다음 빌드에서야 오브젝트가 갱신된다. [스킨 검증](../../../src/BuildIdentity.cpp#L70)도 컴파일된 변경 여부를 신뢰한다.
- [격리된 검사](probes/tool_identity.py)에서 실제 CMake 모듈과 `BuildIdentity.cpp`에 읽기 전용 Git 대역을 붙였다. CMake 4.5.2, Ninja 1.13.2에서 커밋 A·변경 없음에서 B·변경 있음으로 바꾼 직후 헤더는 B·0, 실행 파일은 A·1이었다. 한 번 더 빌드하면 B·0이었다. 조사 당시 공유 디렉터리에서도 생성 헤더가 `42fcd7d5…`·1인데 `main`과 대상 오브젝트의 문자열은 모두 `2b3ad563…`·0이었다.
- 헤더를 갱신 작업의 `BYPRODUCTS`로 등록하고 오브젝트가 생성 헤더를 파일 의존성으로 추적하도록 한다. [기존 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/build_identity_refresh_tests.py#L73)는 생성기를 지정하지 않는다. Ninja를 명시해 커밋과 변경 여부가 각각 바뀐 첫 빌드의 값, 그대로인 다음 빌드에서 재컴파일·재링크가 없는지도 확인한다.

<a name="t05"></a>

## T05 · P2 · 측정 · 데스크톱에서 리소스만 바꾸면 갱신이 누락되고 삭제한 파일도 남는다

[일반 실행 파일과 macOS 번들](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L639)은 링크 후에만 `assets`를 복사한다. 리소스 자체가 링크 입력이 아니어서 소스와 빌드 식별 정보가 같은 상태에서 리소스만 편집하면 복사 작업이 실행되지 않는다. 링크가 일어나도 지정된 WAV 두 개만 지운 뒤 기존 트리에 덮어쓴다. 삭제한 파일이 계속 열려 누락을 감추거나 새 번들에 옛 콘텐츠가 들어갈 수 있다.

조사 시점에 `assets`는 일반 파일 102개, 53,326,266바이트였다. `cmake-build-debug/assets`와 상대 경로·크기만 비교했을 때 원본에 없는 파일이 13개, 12,279,947바이트였다. 예전 글꼴 3개와 `audio/streak` 아래 파일 등이 남아 있었다. 빌드가 관리하는 파일 목록과 변경된 입력을 추적해 필요한 파일만 동기화한다. 링크 없이 추가·수정·이름 변경·삭제한 뒤 깨끗한 빌드의 파일 목록과 내용이 일치하는지 검사한다.

<a name="t06"></a>

## T06 · P2 · 코드 · 데스크톱 일반 설치에 셰이더가 빠진다

[빌드용 복사 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L694)은 실행 파일 옆에 셰이더를 만들지만 [설치 규칙](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L710)은 실행 파일과 `assets`만 설치한다. 현재 일반 macOS 빌드의 `cmake_install.cmake`에도 `bin/main`과 `bin/assets`만 있다. 새 설치 경로에서는 [상대 경로를 여는 로더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/ShaderManager.h#L45)에 필요한 `shaders/metal` 등이 없어 파일 열기 예외가 난다. 앱 내부에 리소스를 복사하는 macOS 번들은 이 조건에서 제외한다. 일반 설치에 대상별 셰이더를 포함하고 빈 임시 설치 경로에서 기본 셰이더를 읽는 검사를 추가한다.

<a name="t07"></a>

## T07 · P2 · 재현 · 안내대로 내보낸 Play 버전 코드가 예시 환경 파일의 빈 값으로 지워진다

[Android 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/README.md#L181)대로 셸에서 `ANDROID_VERSION_CODE=123`을 내보내고 [예시 파일](../../../scripts/android_firebase_deploy.env.example#L14)의 버전 항목을 비워 두면 [Play 도구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_play_deploy.sh#L43)는 파일을 읽고 CI 카운터만 복원한다. [인자 검사](probes/tool_args.py)에서 동일한 123이 파일이 없을 때는 통과하고 예시 파일을 읽으면 누락 오류로 끝났다. 파일에 이전 번호가 남으면 그 값이 우선한다. [빌드 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/fastlane/Fastfile#L21)에서 다른 스크립트가 같은 파일을 다시 읽는 점도 고려해야 한다. 호출 시 명시한 버전 코드를 보존하고 빌드까지 확정값을 인자로 넘긴다. 내보낸 값과 파일 값이 공백·동일·충돌인 경우를 나눠 실제 Gradle 대역까지 확인한다.

<a name="t08"></a>

## T08 · P2 · 코드 · Android 재전송 시 지정한 버전과 파일 안의 버전을 대조하지 않는다

[재전송 절차](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/README.md#L207)는 원래 빌드의 버전 번호와 보관 파일을 함께 지정한다. [Play 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_play_deploy.sh#L57)은 숫자 범위만 확인하며, [업로드 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/fastlane/Fastfile#L36)는 파일 크기와 [업로드 키 서명](../../../scripts/android_sign_bundle.py#L40)만 확인한다. 같은 키로 서명한 다른 버전의 AAB를 복원해도 요청한 번호와 달라서 중단하는 경로가 없다. [Firebase APK](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L734)도 파일 유무만 확인하고 [로그](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/android_firebase_deploy.sh#L676)에 인자로 받은 번호를 쓴다. 원격 서비스에서 실제로 수락된다는 뜻은 아니다.

APK와 AAB의 매니페스트에서 패키지명·버전 코드를 읽어 확정값과 비교하거나, 빌드 결과의 파일별 해시와 버전이 든 보관 기록을 대조한다. [기존 전송 대역 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/android_play_workflow_tests.py#L115)에 같은 키, 다른 코드의 보관 파일을 추가해 대역 호출이 0번인지 검사한다.

<a name="t09"></a>

## T09 · P3 · 재현 · 내용이 0바이트인 필수 네이티브 라이브러리도 Android 배포 전 검사를 통과한다

[릴리스 작업](../../../.github/workflows/android-play-deploy.yml#L56)의 [패키지 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/android_native_libraries_tests.py#L8)는 ZIP 경로로만 집합을 만든다. [합성 검사](probes/tool_packages.py)에서 각 필수 `.so` 3개를 전부 0바이트로 넣어도 APK·AAB 모두 `PASS`였다. [기존 CI 대역](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/android_play_workflow_tests.py#L239)도 라이브러리 본문은 임의 문자열이다. 압축 항목 크기와 ELF 헤더의 대상 아키텍처를 확인하고 빈 항목, 잘못된 아키텍처, 동일 이름 중복을 나눠 검사한다.

<a name="t10"></a>

## T10 · P2 · 재현 · 셰이더가 참조하는 정의만 고치면 로컬 컴파일이 생략된다

[컴파일러 인자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/shader_src/make.py#L58)는 `vs_artwork_glow.sc`에 별도 varying 정의를 넘긴다. 하지만 [재컴파일 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/shader_src/make.py#L30)은 최상위 소스와 출력 파일의 수정 시각만 비교한다. [합성 검사](probes/tool_packages.py)에서 소스·바이너리·정의 파일 시각을 1000·1001·1002로 두고 실패하는 컴파일러 대역을 지정했다. 정의 파일만 최신인 경우 실행 결과가 0이었고 소스 시각을 1003으로 바꾸자 1이었다. [공통 헤더](../../../shader_src/fs_skin_quad.sc#L3) 변경에도 같은 문제가 있다. [Windows CI](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/.github/workflows/compile-shaders.yml#L79)는 전체 정리 후 컴파일하므로 로컬 증분 빌드에 한정된다. 포함 파일·varying 정의·빌드 옵션을 입력에 포함하고 각각만 바꾸는 검사를 둔다.

추가로 별도 복사본에서 로컬 shadercRelease를 사용했다. [fs_simple.sc](../../../shader_src/fs_simple.sc)를 정상 컴파일한 뒤 포함된 `bgfx_shader.sh` 끝에 `#error SHARED_HEADER_EDIT`를 넣었다. 공통 파일만 바꾼 실행은 종료 코드 0이었다. 최상위 파일의 수정 시각도 갱신하자 공통 파일 732행에서 컴파일 오류가 발생해 종료 코드 1이 됐다.

<a name="t11"></a>

## T11 · P1 · 재현 · Release 전처리가 미리듣기 테스트의 시작 호출을 지우고 콜백 실행은 남긴다

- [macOS CI](../../../.github/workflows/macos-build.yml#L66)는 Release 빌드 후 CTest를 실행한다. [공통 등록 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L8895)는 `NDEBUG`를 해제하지만 [미리듣기와 음악 타임라인 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L4829)는 직접 등록한다. [별도 적용 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L9994)는 이 옵션을 보완하지 않는다. [릴리스 계약 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/cross_platform_release_contract_tests.py#L398)도 공통 함수 안의 옵션만 확인한다.
- [첫 시나리오](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/preview_stream_player_tests.cpp#L566)의 [시작 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/preview_stream_player_tests.cpp#L150)는 `player.Start`를 `assert` 안에 넣었다. [전처리 검사](probes/tool_assertions.py)에서 `-DNDEBUG`이면 이 줄이 `((void)0)`이 되지만 [바로 뒤의 pump](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/preview_stream_player_tests.cpp#L268)는 남았다. 3초 대기 후에도 [실제 시작 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PreviewStreamPlayer.cpp#L296)를 통한 [콜백 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/preview_stream_player_tests.cpp#L129)이 없어 [널 함수 포인터 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/preview_stream_player_tests.cpp#L85)에 도달한다. 실패하는 호출 자체나 원격 CI는 실행하지 않았다.
- 같은 방식으로 이번 Debug 컴파일 명령에서 `-UNDEBUG`가 없는 C++ 테스트 중 `assert`를 쓰는 파일이 7개였다. 원문 기준 182곳이며 플랫폼별 조건부 코드도 포함한다. 나머지 6개는 `native_document`, `archive_source_access`, `ios_music_stream_timeline`, `readme_translation`, `portrait_playfield_framing`, `presentation_orientation_state`다. 예를 들어 [화면 방향 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/presentation_orientation_state_tests.cpp#L12)는 방향 갱신과 확인이 모두 빠져도 성공 문구를 출력한다.
- 초기화·상태 변경을 단언문 밖으로 옮기고 직접 등록한 대상까지 테스트 공통 옵션을 적용한다. Release에서 첫 콜백이 실제로 실행되는지와, 틀린 기대값을 주면 7개 대상 모두 실패하는지를 검사한다.

<a name="t12"></a>

## T12 · P3 · 재현 · 시작 절차와 프로필 검증 스크립트가 현재 구현에서 항상 실패한다

읽기 전용으로 두 스크립트를 각각 실행해 종료 코드 1을 확인했다. [시작 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/check_application_startup_gate.sh#L61)는 인자 없는 DB 초기화와 예전 세 콜백을 전제로 하나 [실제 시작 절차](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2308)에는 저장소 인자와 저장공간 복구·종료·리플레이 정리가 있다. [프로필 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/check_profile_validation_policy.sh#L46)는 열거형이 네 항목으로 끝나야 통과하며 [덮어쓰기 복구 정책](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L33)을 모른다. 두 검사 모두 기대 일치 1건, 실제 0건에서 중단했다. CTest 559개에는 두 스크립트가 포함되지 않는다. 동작 테스트로 이미 대체한 검사는 제거하고 나머지는 현재의 콜백 순서와 복구 조건을 검사하도록 바꿔 해당 그룹에 등록한다.

<a name="t13"></a>

## T13 · P3 · 측정 · Android 앱 빌드가 실행하지 않을 테스트 수천 개의 컴파일 명령까지 생성한다

[Gradle](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/build.gradle#L126)은 `main`만 요청하지만 [테스트 기본값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L16)을 끄지 않는다. [테스트 블록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L757)은 호스트 Python과 추가 패키지를 필수로 찾고 [오브젝트 공유](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L9953) 대상에서 Android는 빠진다. 기존 2026-12-20자 arm64-v8a RelWithDebInfo 캐시에서 두 테스트 옵션은 ON이었다. `compile_commands.json`의 5,450개 중 `CMakeFiles/<이름>_tests.dir/`가 있는 명령은 4,249개, 대상은 419개였다. 이 수치는 기존 생성 그래프의 크기이며 현재 커밋에서 실제로 수행한 컴파일 횟수나 소요 시간이 아니다.

앱 전용 Gradle 구성에서 `-DASOBMASHOW_BUILD_TESTS=OFF`를 전달하고 호스트 검증 구성은 유지한다. 동일한 NDK·의존성에서 구성 시간, 생성 파일 크기, `main`의 컴파일 인자와 APK/AAB 내 필수 라이브러리를 비교한다.

<a name="t14"></a>

## T14 · P2 · 코드 · iOS 스킨 검증용 기기 설치 경로가 Pods 빌드 대상을 열지 않는다

[기기 설치 도구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_build_install_for_skin_acceptance.sh#L84)는 전용 DerivedData에서 단독 `.xcodeproj`를 연다. 앱은 [빌드 산출물인 libPods-AsoBMaShow.a](../../../ios/Xcode/AsoBMaShow/AsoBMaShow.xcodeproj/project.pbxproj#L620)를 [링크](../../../ios/Xcode/AsoBMaShow/AsoBMaShow.xcodeproj/project.pbxproj#L821)하지만 [프로젝트 참조](../../../ios/Xcode/AsoBMaShow/AsoBMaShow.xcodeproj/project.pbxproj#L1120)에 Pods가 없고 [워크스페이스](../../../ios/Xcode/AsoBMaShow/AsoBMaShow.xcworkspace/contents.xcworkspacedata#L7)에만 있다. 초기화는 [Pods 설치·복원](../../../scripts/ios_init.sh#L105)만 하므로 빈 출력 디렉터리에서는 이 라이브러리를 만들 단계가 없다. 도구는 빌드 진단도 버리고 일반 실패 문구만 출력한다.

[일반 iOS 빌드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_firebase_deploy.sh#L188)처럼 워크스페이스와 스킴을 지정한다. [기존 빌드 대역](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ios_build_setup_tests.py#L514)에서 워크스페이스 인자를 검증하고 별도 빈 DerivedData에서 기기 설치 없이 의존성 연결을 검사한다. 실제 기기 빌드는 실행하지 않았다.

<a name="t15"></a>

## T15 · P2 · 재현 · iOS utf8proc 교체 실패 시 기존 프레임워크가 사라지거나 헤더와 버전이 갈린다

[교체 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_utf8proc.py#L531)는 새 파일을 임시 복사한 뒤 기존 프레임워크만 백업한다. [예외 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_utf8proc.py#L545)는 백업 여부나 교체 진행 단계에 상관없이 대상 프레임워크를 지우고 헤더는 복구하지 않는다. [실패 주입 검사](probes/tool_ios_publish.py)에서 기존 한 쌍에 새 버전을 적용하다 최초 복사에서 공간 부족을 모의하자 프레임워크가 사라졌다. 교체 직후 검증이 실패하면 예전 프레임워크와 새 헤더가 남았다. 생성물이므로 다시 준비할 수 있지만 중간 상태에서 빌드하면 안 된다.

임시 파일 두 개를 먼저 검증하고 각 대상의 백업·교체 여부를 기록한다. 실패 시 실제로 바꾼 대상만 역순 복구한다. 복사·이동·사후 검증 각각에 실패를 넣어 두 파일 모두 원래 버전인지 확인한다.

<a name="t16"></a>

## T16 · P2 · 재현 · Apple 패키지 의존성 도구가 실패해도 검사를 통과한다

[iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_artifact_audit.sh#L245)와 [macOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/macos_artifact_audit.sh#L141) 모두 `otool -L` 파이프라인을 프로세스 치환으로 읽는다. 생성 단계가 실패하고 표준 출력이 없으면 반복문은 검사할 의존성이 없는 경우와 똑같이 끝난다. [기존 무서명 iOS 앱 픽스처를 이용한 검사](probes/tool_ios_audit.py)에서 `otool -l`은 실제 도구로 실행하고 `-L`만 종료 코드 17로 실패시켰다. 대역의 실행을 확인했는데도 최종 결과는 종료 코드 0과 `iOS artifact audit passed`였다. macOS는 동일 구조를 코드로 확인했다.

의존성 목록을 별도로 받아 도구 및 파이프라인의 성공을 먼저 확인한다. 주 실행 파일과 내장 프레임워크 각각에서 출력 전 실패, 일부 출력 후 실패, 정상적인 빈 목록을 분리해 검사한다.

<a name="t17"></a>

## T17 · P3 · 재현 · iOS 배포 전 검사에서 빌드 번호가 누락돼도 성공한다

[릴리스 체크리스트](../../../docs/ios-first-release-checklist.md#L68)는 실제 아카이브의 고유 빌드 번호 확인을 요구한다. [TestFlight](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/ios/Xcode/AsoBMaShow/fastlane/Fastfile#L212)와 [Firebase](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/ios/Xcode/AsoBMaShow/fastlane/Fastfile#L163)가 각각 번호를 정하지만 [검사에 전달하는 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/ios/Xcode/AsoBMaShow/fastlane/Fastfile#L110)은 커밋·구성·소스 상태뿐이다. [iOS 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_artifact_audit.sh#L77)에서 마케팅 버전은 읽지만 빌드 번호는 읽지 않는다. [무서명 검사](probes/tool_ios_audit.py)에서 `CFBundleVersion`을 제거한 앱이 통과했다. 배포 경로에서 할당한 번호와 결과물 값을 대조하고, 누락·다른 값·일치하는 값으로 검사한다. 수동 체크리스트에서 잡을 수 있는 사항이다.

<a name="t18"></a>

## T18 · P3 · 재현 · 새 스킨 셰이더가 없어도 생성·패키지 검사가 통과한다

[거리장 글꼴](../../../src/rendering/SkinQuadBatchRenderer.cpp#L153)과 [NV12 스킨 영상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L125)은 각각 `fs_skin_distance_field.bin`, `fs_skin_video_nv12.bin`을 사용한다. [생성 워크플로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/.github/workflows/compile-shaders.yml#L81)와 [iOS 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/ios_artifact_audit.sh#L161)는 `skin_quad`, `skin_yuvrgb` 두 쌍만 검사한다. [검사 도구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/verify_skin_shader_outputs.py#L162)는 항상 동일 이름의 정점·프래그먼트 쌍을 요구해 기존 정점 셰이더를 공유하는 새 파일을 그대로 추가하기도 어렵다. [macOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/macos_artifact_audit.sh#L101)는 디렉터리 유무만 본다.

[무서명 iOS 검사](probes/tool_ios_audit.py)에서 기존 네 파일만 넣은 앱이 통과했다. 현재 저장소에는 두 파일 모두 있으며, 패키지에서 빠졌을 때를 검증한 결과다. 백엔드별 실제 프로그램 조합을 한 목록으로 관리해 각 단계에서 필요한 파일을 누락·빈 파일 사례로 검사한다.

<a name="t19"></a>

## T19 · P3 · 재현 · macOS의 Foundation 테스트 세 대상이 앱과 다른 메모리 관리 방식으로 컴파일된다

[CMake 프로젝트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L8)는 C와 C++만 활성화한다. [첫 번째 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L8786)와 [두 번째 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L8802)는 Objective-C++ 언어로 분류된 단위에만 `-fobjc-arc`를 준다. 이 macOS 프리셋의 두 대상 모두 `.mm` 파일을 C++ 규칙으로 컴파일해 해당 인자를 받지 못했다.

[tool_arc.py](probes/tool_arc.py)로 실제 명령의 옵션을 가져와 짧은 입력의 `__has_feature(objc_arc)`를 전처리했다. 두 테스트 모두 0, ARC를 명시한 대조군은 1이었다. 이 구성이면 [할당한 문자열](../../../src/skin/beatoraja/LuaSkinFoundationHttpTransport.mm#L185)에 대응하는 해제가 없다는 정적 분석 경고와 맞아떨어진다. [iOS 타깃](../../../ios/Xcode/AsoBMaShow/AsoBMaShow.xcodeproj/project.pbxproj#L1841)은 ARC가 켜진 별도 빌드다. 앱에서 누수가 발생한다고 판단하지 않았다. [다른 Apple 소스의 파일별 옵션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L51)과 맞추거나 CMake에서 언어를 활성화하고, 두 빌드에서 동일한 메모리 관리 방식을 검사한다.

[정규식 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L8753)도 동일한 전처리 확인에서 ARC가 꺼져 있었다. 이 대상은 플래그를 별도로 지정하지 않는다. [정규식 생성과 검색](../../../src/skin/beatoraja/LuaSkinJavaPatternFoundation.mm#L29)에 대한 Clang 객체 수명 경고는 원래 옵션에서 3건, ARC를 명시하면 0건이었다. 세 테스트 모두 Apple 구현을 검사할 때 실제 iOS 타깃과 같은 메모리 관리 조건을 쓰는지 확인한다.

## 보류·제외

- [iOS 릴리스 선택식](../../../scripts/ios_release_verify.sh#L73)의 68개 이름은 기존 CTest 559개에서 모두 확인했다. 지정 빌드 대상 61개에도 대응하지 않는 항목이 없었다. 별도 Metal 샘플링 테스트는 같은 실행 파일을 쓰지만 릴리스 필수 범위인지는 보류했다.
- [Pods 캐시 교체](../../../scripts/ios_pods_cache.sh#L78)의 동시 작성 문제와 [Windows 설정 도구](../../../scripts/windows_init.ps1#L51)의 CMake 실패 전달 여부는 해당 환경에서 추가 검증이 필요해 집계에서 제외했다. 실제 원격 CI와 기기, 서명·전송 과정은 실행하지 않았다.
