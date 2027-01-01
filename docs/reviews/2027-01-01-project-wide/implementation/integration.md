# 통합 검증 기록

[감사 항목](../findings.csv)과 [구버전 자료에 미치는 영향](../compatibility/matrix.csv)을 [수정 이력](status.csv)에 대조했다. 코드 변경의 출발점은 `cec7b762`다. 호환성은 새 앱에서 이전 기록을 읽는 방향으로 점검한다.

## 플랫폼별 빌드·배포 도구와 외부 스킨 검증

macOS에서 각 스크립트를 `python3 -B`로 실행했다. 아래의 226개 검사는 모두 통과했다. 워크플로 테스트는 임시 프로젝트와 대역을 사용한다. Android 서명 검사는 일회용 키를 생성하며 스킨 검사는 외부 자료를 들여오지 않고 검증 도구 자체를 시험한다. 외부 서비스에 빌드나 자격 증명을 보내지 않았다.

| 검사 | 통과 |
| --- | ---: |
| [iOS 빌드 설정](../../../../tests/ios_build_setup_tests.py) | 61 |
| [iOS 배포 절차](../../../../tests/ios_release_workflow_tests.py) | 21 |
| [iOS 패키지 검사](../../../../tests/ios_artifact_audit_tests.py) | 20 |
| [Android 릴리스 절차](../../../../tests/android_release_workflow_tests.py) | 21 |
| [Android Play 절차](../../../../tests/android_play_workflow_tests.py) | 31 |
| [macOS 패키지 검사](../../../../tests/macos_artifact_audit_tests.py) | 9 |
| [플랫폼 공통 릴리스 조건](../../../../tests/cross_platform_release_contract_tests.py) | 33 |
| [Android 번들 서명](../../../../tests/android_bundle_signing_tests.py) | 4 |
| [스킨 검증 도구](../../../../tests/skin_acceptance_contract_tests.py) | 26 |

## 서로 다른 수정이 만나는 지점

- **프로필 복구(R25).** [전환 시험](../../../../tests/profile_switch_tests.cpp)에서 목록을 다시 그리면서 선택 문자열을 바꾸고, 캐시 갱신 중 다른 DB를 연결하고, 이전 플레이어 캐시 복원을 실패시켰다. 세 경우 모두 수정 전에는 실패했다. `31f18869`에서 전환을 요청한 ID를 별도로 보관하고 점수·리플레이 DB의 소유자를 다시 확인한다. 복원에 실패하면 양쪽 저장소를 중지하고 완전히 복구된 다음에만 다시 사용한다.
- **스킨 선택 조건(K20).** [혼합 스킨 시험](../../../../tests/play_skin_session_tests.cpp)에서 선곡용 LR2 한 개를 플레이용으로 세어 같은 검사가 10번 실패했다. `851cf038`에서 플레이용 10개는 선택할 수 있어야 하며 LR2 선곡용 1개는 목록에 남되 `skin.music_select.lua_required`를 알려야 한다고 검사한다. 스킨 테스트 11개가 모두 통과했다.
- **채보 교체와 점수 연결(C04·R02).** 수정 시각을 복원한 같은 크기의 다른 파일도 일반 갱신에서 감지한다. [v19→v20 갱신 시험](catalog.md)에서는 갱신 전의 해시로 잘못된 채보를 실행할 수 없고, 같은 경로에 설치된 새 채보에 예전 최고점이 붙지 않는다. 기존 점수와 리플레이는 원래 채보의 해시를 유지한다.

## 구버전 자료로 진행한 실험

[단곡·코스 실험](README.md)에는 관전 준비, 재판정 결과, 점수·지문·첨부 일치 여부와 합성 DB의 이관 결과를 각각 기록했다. [판정별 실험](judgement.md)은 이전 형식에 빠진 갱신 시각을 구분한다. [기록 보관과 영상](replays.md)에는 삭제 중단 후 재시도, 파일 없는 점수의 조회와 실제 인코더를 사용한 영상·음성 검사가 있다.
