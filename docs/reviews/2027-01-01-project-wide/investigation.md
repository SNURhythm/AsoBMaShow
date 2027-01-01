# 조사 일지

## 기준과 작업 범위

- 시작 시 `develop`과 `origin/develop`은 모두 `42fcd7d5`였고 체크아웃은 깨끗했다. 기존 작업 디렉터리에서 새 브랜치로 전환했다. 소스 변경과 배포는 범위에 포함하지 않았다.
- 프로젝트 안내와 기능별 계약, 테스트 카탈로그를 확인했다. Git 추적 대상인 `src/`에는 1,544개 파일이 있다. 서브모듈과 외부 라이브러리의 내부 구현은 제외하고 프로젝트의 연동부를 검토한다. 생성된 파서 파일은 읽기 전용으로 다룬다.
- macOS arm64의 기존 `cmake-build-debug`를 재사용했다. 합성 입력과 별도 임시 경로만 사용한다. 실제 프로필, 실제 인증 정보, 외부 BMS 서비스, 업로드와 배포는 다루지 않는다.
- 전체 빌드와 CTest를 각각 `-j 6`으로 시작했다. 최초 등록 수 559개. 컴파일 데이터베이스에서 앱 소스별 명령을 추려 Clang 추가 경고와 정적 분석을 시작했다. 경고만으로 결함 판정을 내리지 않는다.

## 조사 순서와 후보

1. 프로필 복구와 파일 교체 절차, 기록, 리플레이, 목표와 Kombo, IR을 먼저 확인한다.
2. 차트 스캔·검색·가져오기·저장 공간 정리, 보관 파일의 처리량과 복구 절차를 점검한다.
3. 플레이와 코스, 입력, 시간, 연습, 소리와 영상, 스킨 및 화면 경로를 점검한다.
4. 플랫폼 코드와 빌드·테스트 도구를 검토하고, 확정 항목의 위치·재현법·우선순위 및 작업 트리를 다시 확인한다.

### 초기 후보

- `src/goals/FolderGoalStore.cpp:184-190`에서 CN·HCN에 램프가 없으면 LN 램프를 읽는다. EX 점수와 다른 폴백 정책이 의도된 것인지 선택기·차트 목표와 대조한다.
- `src/repositories/ScoreRepositoryFolderGoals.cpp:49-59`에서 과거에 달성한 폴더가 다시 달성될 때 이벤트를 돌려줄 수 있다. Kombo 적립과 결과 축하 경로의 중복 방지를 각각 확인한다.
- 같은 파일의 플레이 전후 처리와 `src/goals/FolderGoalStore.cpp:98-115`가 두 캐시의 모든 행을 두 번 읽는다. 작은 폴더와 큰 프로필로 비용을 분리해 본다.
- `src/music_select/MusicSelectFolderStatusLoader.cpp:139`가 벡터의 첫 항목을 잠금 안에서 반복 삭제한다. 실제 호출부의 요청 크기와 처리 비용을 확인한다.
- `src/AtomicFile.cpp`의 백업 교체와 복구 단계 사이 중단 가능성을 설정 로더와 대조한다.
- 폴더 목표의 필요 개수 계산은 `Progress::available`이 64비트여서 32비트 곱셈 오버플로 후보에서 제외했다.

### 첫 번째 검증

- 전체 빌드 종료 코드 0, CTest 559/559 통과, 149.35초. 라벨별 개수는 중복되므로 합산하지 않는다. 실행 명령은 아래와 같다.
  ```sh
  cmake --build cmake-build-debug -j 6
  ctest --test-dir cmake-build-debug --output-on-failure --no-tests=error -j 6
  ```
- 폴더 목표 램프는 선택기와 마찬가지로 해당 모드 → LN → 미상 순으로 읽는다. `src/repositories/ScoreRepositoryQueries.cpp:790-800,1147-1149`와 `src/repositories/ScoreCacheQueries.h:751-771`가 이를 명시한다. 램프와 EX의 폴백 차이 자체는 제외했다. 개별 차트 목표의 다른 조회 정책은 별도로 비교한다.
- 폴더 재달성은 `docs/features/personal-chart-goals.md:174-180`, `tests/ir_score_import_projection_tests.cpp:1204-1210`에 재적립 의도가 명시돼 있다. 첫 달성일은 보존된다. 중복 보상 후보에서 제외했다.
- `QuickRetrySummary.h`의 최대 틱 값은 `Projection::hellChargeTicks`가 64비트다. 일반 악보에서 32비트 합산 오버플로가 난다는 가설을 제외했다.
- 메인 루프의 동작 순서를 별도 컨트롤로 확인했다. 포인터 실험의 출력과 규모 실험의 첫 실행 결과를 각 분야 파일에 기록했다. 첫 측정은 CTest·Clang 검사와 일부 겹치므로 기기 전체의 프레임 시간으로 해석하지 않는다.

### 점수 저장소와 포인터 검증

- `probes/records.cpp`에서 실제 스키마 생성과 `SaveProjectedScore`를 사용했다. 같은 경로 교체, CN 목표와 램프, 목표 수에 따른 SQL 호출을 R02–R04에 기록했다. `tests/ir_score_import_projection_tests.cpp:839`는 차트 목표에서 경로를 제거한 경우만 보장해 일반 기록 조회 문제를 잡지 못한다.
- 포인터 추가 관찰로, 목록을 40만큼 끌다 두 번째 손가락을 누르고 놓으면 3번 행이 활성화되고 첫 접촉의 다음 이동은 무시됐다. `RecyclerView.h:144-164`가 두 번째 누름에 기존 접촉을 덮어쓴다. 다중 접촉 정책과 비교한다.
- `BgaTranscoder.cpp:439,516,537`의 fallthrough 경고는 `unsupported()`가 항상 예외를 던져 제외했다. 데스크톱 `NativeMusicPlayer.cpp:264`의 도달 불가 경고도 모바일 전용 구현의 조건부 컴파일 결과다. `ResultPersistenceCoordinator.cpp:265`에는 이미 모든 분기가 반환한 뒤 남은 방어적 반환이 있다. 동작상 실패로 세지 않았다.
- 추가 확인 대상은 IR 가져오기 이후 로컬 최고 기록의 소실 여부, 최근 램프 개선 목록의 증거 필터, 플레이 요약의 정렬·쿼리 비용, 프로필 단계별 실패 복구다.

### 두 번째 검증과 조사 분담

- [history.cpp](probes/history.cpp), [kombo.cpp](probes/kombo.cpp), [profiles.cpp](probes/profiles.cpp)를 실제 앱 오브젝트와 연결해 임시 경로에서 실행했다. R05–R15에 결과와 관련 코드를 나눠 기록했다. 추가 접촉은 ScrollView 동작과 대조해 M03으로 분류했다.
- IR의 연속 동기화가 같은 밀리초라서 동일한 세대 번호를 만들 수 있다는 가설은 제외했다. `src/repositories/ReplayRepositoryIrRemoteScores.cpp:516-534`는 현재 시각과 직전 세대 + 1 중 큰 값을 사용한다.
- 사용자가 병렬 조사를 요청해 보관 파일·저장 공간, 라이브러리·검색, 판정, 코스·리플레이, 음향·영상, 렌더링·스킨, 플랫폼 통합, 빌드·CI, IR을 독립적으로 점검한다. 프로필·개인 기록·루틴·설정·일반 입력·UI 및 진단 결과는 별도로 계속 확인한다.

### 비용 계측과 추가 대조

- `probes/workload.cpp`는 점수 저장소의 실제 SQLite 문장과 실행 단계를 수집했다. R17–R23에 결과를 기록했다. `probes/lamp.cpp`의 첫 시도는 별도 DB 연결이 남아 재열기가 거부됐다. 합성 설정을 저장한 연결을 닫고 재실행해 R16의 잘못된 과제 보상을 확인했다.
- 일자 변경 시 이전 날짜 갱신 목록이 계속 남는다는 가설은 `MusicSelectScene.cpp:3412-3416`에서 날짜 변경 때 라이브러리를 다시 읽으므로 제외했다. `AppSettingsStore.cpp`의 `aeryDifficultyTablesSeeded`는 구형 값 읽기 전용이다. `context.h:639`와 `ApplicationUiStateStore.cpp:119`에 이관 처리가 있어 누락으로 세지 않았다.
- Clang 경고 중 `ChartViewerScene.cpp:3242,3924,3977`은 비교 직후의 `unique_ptr`, `MainMenuScene.cpp:831`은 널 자식 삽입이 거부되는 뷰 트리와 초기화된 화면이다. 실현 가능한 널 경로를 찾지 못해 제외했다. `BuildIdentity.cpp:80-81`은 현재 컴파일 상수에 이미 구분자가 들어 있어 발생한 경고다.
- 저장 공간의 선택 검토·화면 갱신을 L02–L05에 기록했다. `StorageTask::Start`의 rvalue 참조 때문에 실패 시 재시도 자료가 사라질 수 있다는 가설은 제외했다. `StorageTask.cpp:7-50`에서 진입 거부 시 이동하지 않고 스레드 생성 실패 시 요청을 원상 복구한다.

### 프로필 내보내기와 병렬 조사

- JSON 버전의 내보내기 경로를 대조했다. 현재 버전 대조군과 한 단계 이전 설정·입력 문서를 각각 사용한 결과는 R24다. 가져오기에서만 구형 JSON을 최신 형식으로 다시 저장하는 경로도 확인했다.
- 보관 파일 조사는 네 항목을 저장한 뒤 한 차례 중단됐다. 사용자의 요청으로 기존 담당이 동일한 파일에서 조사를 재개했다. 추가로 입력 장치와 지역화 경로를 분리해 조사한다.
- C++ 관찰 코드를 공통 실행기로 묶었다. 이 환경의 컴파일 데이터베이스에서 output이 절대 경로인 경우도 처리했다. 기준 커밋의 소스를 사용하고, 프로그램마다 다른 임시 작업 디렉터리를 둔다.
