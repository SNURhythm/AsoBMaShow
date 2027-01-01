# 회귀 재현과 대조 방법

[검토 요약](../README.md) · [안내와 결과가 있는 전체 목록](../index.md) · [출력 발췌](observations.md)

**이 도구는 검토 시점의 현상을 다시 확인한다.** [verify.py](verify.py)는 정상 대조군과 결함을 드러낸 값이 모두 문서와 일치할 때 성공한다. 후속 패치로 결과가 달라질 때는 해당 기능의 제품 테스트에서 수정된 기대값을 검사한다. 이 자료를 일반 CTest의 통과 조건으로 사용하지 않는다.

## 실행 환경

검토한 앱은 `62287429096c8ff44cc6a0787df553ab597342eb`, 비교 기준은 `cec7b762ccc9edc27a85b51e656e900c0f315e7b`다. 두 커밋을 로컬에서 읽을 수 있고 검토한 버전의 소스와 디버그 빌드가 있어야 한다. 문서만 추가한 커밋에서도 같은 방법으로 실행할 수 있다. 소스의 일부를 잘라 쓰거나 생성된 테스트 파일을 사용하는 프로그램은 다른 버전에서 동작하지 않을 수 있다.

macOS arm64, Apple Clang, CMake의 debug 프리셋과 Ninja, Python 3.11 이상, JDK 17 이상을 사용한다. [SAF 검사](saf_pause.py)는 `javac --release 17`로 컴파일한다. ZIP의 동시 읽기 검사는 작업자가 둘 이상인 환경을 사용한다. 해당 버전의 전체 디버그 빌드가 이미 준비돼 있다면 아래 첫 줄을 생략할 수 있다. 각 명령은 저장소 루트에서 순서대로 실행한다.

```sh
cmake --build cmake-build-debug -j 6
review=docs/reviews/2027-01-01-project-wide/regression/probes
python3 -B "$review/verify.py"
```

다음 명령으로 다섯 P1 사례만 대조할 수 있다. 둘째 줄은 단일 프로그램의 원시 출력을 보고 싶을 때 쓴다.

```sh
python3 -B "$review/verify.py" pms_battle legacy_event scan_resume input_hat
python3 -B "$review/pms_battle.py"
```

[공통 컴파일 도구](review_probe.py)는 기존 `compile_commands.json`과 Ninja의 링크 명령에서 컴파일 옵션과 테스트 오브젝트를 읽는다. 새 프로그램은 임시 폴더에서 실행한다. 과거 구현을 비교할 때는 `git show`로 필요한 파일을 읽어 해당 부분만 교체하며 체크아웃은 전환하지 않는다. 전체 구버전 앱을 실행해 비교한 결과로 해석하면 안 된다.

## 무엇을 모의했는가

| 범위 | 실행한 부분 | 실험에서 대신 제공한 것 |
| --- | --- | --- |
| [G-Battle](pms_battle.py) | 과거 BRD 읽기, 시작 옵션·규칙·출처, 재판정, 저장소의 준비·설치·재개방, 결과와 관전 조회 | 저장소의 두 PMS 자료와 새 입력을 썼다. UI에서 실제 연주하지 않았다. |
| [DB 이관](legacy_event.py) · [대기 복구](pending_recovery.py) | 이전과 현재 이관 구현, 실제 SQLite와 복구 순회 | 임시 DB에 누락된 부모 또는 잘못된 타입 한 건을 넣었다. 후자의 점수 기록 콜백은 성공을 반환한다. |
| [재시도](live_retry.py) · [키음](retry_audio.py) | 결과 화면에서 추출한 준비 로직과 별도의 실제 Jukebox 로드·스케줄링 | 결과 화면의 미디어 콜백과 오디오 장치를 대체했다. 키음 파일만 임시 폴더 안에서 이동했다. |
| [코스 크기](course_size.py) | 실제 3단계 코덱과 입력 전용 대조군 | 제한을 축소했다. 실사용 한도까지 메모리를 할당하지 않았다. |
| [판정과 표시](judge_replay.py) | 워커, 코덱, 재판정, 요약, 자동 연주, 표시 모델, 인계 컨트롤러 | 입력·곡 시계를 제어했다. 워커 이벤트와 같은 순서로 진행한 별도 시뮬레이션으로 결과를 만들었다. 별도 터치 좌표나 커버가 없는 사례도 포함된다. |
| [ZIP](scan_resume.py) · [압축 해제](unzip_recovery.py) | 실제 스캐너·저장소·복구 코드 | v18 열과 재개 상태를 재구성했다. 임시 ZIP에서만 읽기 오류를 만들고 원래 바이트와 시각을 복원했다. 완료 표시의 이름 변경 직전 상태는 파일 배치로 재현했다. |
| [목록](catalog.py) · [채보](source_viewer.py) | 스캐너와 SQL, BMSON·BMS 파서, 준비 시간, 강조 함수 | 이동한 북마크의 새 경로를 직접 넘겼다. 분기 전환 뒤 남은 헤더 설정도 직접 주입했다. |
| [프로필](profile_recovery.py) · [스킨](skin_preferences.py) | 중단된 복제, 실제 DB 쓰기 잠금, 패키지 설치·활성화와 파일 선택 | 기존 테스트용 중단 지점과 [합성 스킨·설정 소유자](skin_preferences.cpp)를 썼다. 재시작은 저장된 상태에서 다시 활성화하는 절차다. |
| [목표](goal_awards.py) · [IR](ir_reconcile.py) · [결과](result_display.py) | SQLite 목표 집계, Kombo 보상, IR 서비스·영수증, 표시 모델·그래프 생성 | 테스트용 원격 드라이버와 HTTP 클라이언트, 가상 시계와 반영 콜백을 썼다. 정점·인덱스 바이트는 생성된 점 수로 계산했다. |
| 입력·설정·목록 조작 | 이전과 현재의 이벤트 변환, 해석기, 컨트롤러와 선택된 화면 로직 | 장치 열거·키보드·포인터·창·저장 콜백과 화면 상태를 대체했다. 실제 OS 장치나 사용자 설정 파일을 변경하지 않는다. |
| 음악·출력·파일 공개 | 큐와 스트림 전환, 장치 선택, 최종 출력 경로 | 저장 실패, 출력 장치와 포커스, 하드 링크 실패와 다른 소유자 비교를 모의했다. [파일 공개](media_publish.py)는 테스트 자식 프로세스의 파일 크기 한도만 잠시 바꾼다. |
| [Android SAF](saf_pause.py) | 실제 파일 검증·삭제 메서드 본문과 진행 제어 클래스 | 조회 중에 상태를 바꾼다. 삭제 메서드는 메모리의 호출 수만 증가시킨다. |

판정 검사의 세부 입력은 [명령 중복](judge/commands.cpp), [지연 입력](judge/late.cpp), [백스핀 인계](judge/handoff.cpp), [혼합 BMSON](judge/bmson.cpp), [회복 간격](judge/cadence.cpp), [표시 조합](judge/projection.cpp), [고밀도 입력](judge/dense.cpp)에 있다. 나머지 프로그램은 [실험별 연결표](observations.md)에서 찾을 수 있다.
