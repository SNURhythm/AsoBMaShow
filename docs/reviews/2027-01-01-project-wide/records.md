# 프로필·점수·목표·Kombo

<a name="r01"></a>

## R01 · P2 · 측정 · 폴더 한 곳의 한 곡을 저장할 때 프로필 전체를 두 번 읽는다

- [저장 트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1068)은 `BEGIN IMMEDIATE` 후 [플레이 전후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryFolderGoals.cpp#L19) 각각 `loadEvidence`를 호출한다. [두 SELECT](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/goals/FolderGoalStore.cpp#L97)에 회원 곡이나 모드 조건이 없다. 일치하는 폴더 목표가 하나라도 있으면 나머지 곡까지 해시 맵으로 만든 뒤 버린다. 폴더 목표가 없거나 해당 곡을 포함하지 않으면 이 비용은 없다.
- [scale.cpp](probes/scale.cpp)에서 메모리 SQLite, 폴더 한 곡, 램프·점수 각 한 행씩인 해시 1천/1만/10만 개로 두 번의 조회·투영을 5회 반복했다. 첫 실행 중앙값은 각각 1.76/13.47/458.90ms였다. 디스크 저장과 UI 렌더링 시간을 포함하지 않는다.
- 필요한 폴더의 고유 해시만 조회하고 같은 트랜잭션에서 저장된 차트의 값만 다시 읽는다. 전후 동일한 회원 목록과 집계 결과, 무관한 점수 10만 건 추가 전후 읽은 행 수를 검증한다.

<a name="r02"></a>

## R02 · P1 · 재현 · 같은 경로에서 채보를 교체하면 다른 곡의 최고 기록이 따라온다

- [공통 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L520)은 SHA-256, MD5, 경로 중 **하나만** 일치해도 같은 곡으로 취급한다. [경로 일치식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartSqlExpressions.h#L148)은 두 해시가 모두 존재하면서 서로 다를 때도 참이다. [플레이의 BEST](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5649), [결과의 이전 최고 점수·램프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1301), [Kombo의 직전 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1110)이 이 조건을 쓴다.
- [records.cpp](probes/records.cpp)로 A의 190/200점, 램프 300을 저장하고, 두 해시를 모두 B로 바꿔 같은 경로에서 조회했다. B의 해시 캐시는 비어 있었지만 `LoadBestScore`는 190, `LoadBestClearScore`는 300을 반환했다. B의 경로까지 옮기면 조회 결과가 사라졌다. 기록 자체는 A 소속으로 남아 있다.
- 새 기록과 저장된 기록 양쪽에 신뢰 가능한 해시가 있으면 해당 해시 일치를 우선한다. 낮은 우선순위의 경로는 상위 식별자가 빠진 구형 기록에만 허용한다. 같은 곡 이동, 같은 경로 교체, Documents 상대 경로와 예전 경로를 분리해 검증한다.

<a name="r03"></a>

## R03 · P2 · 재현 · 같은 CN 채보의 램프가 선곡·폴더 목표와 차트 목표에서 다르다

[선곡 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L790)와 [폴더 목표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/goals/FolderGoalStore.cpp#L188)는 CN·HCN의 명시적 기록이 없으면 LN 램프를 보여 준다. [차트 목표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryGoals.cpp#L117)가 호출하는 [최고 램프 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1955)는 LN에서만 모드 0을 허용한다. [records.cpp](probes/records.cpp)에서 선택형 롱노트 채보에 LN 300만 저장하고 CN으로 바꾸자 선택기는 300, 목표 미리보기는 기록 없음이었다. 같은 300 목표도 저장됐다. 어느 쪽을 채택할지는 모드별 제품 정책에 달려 있다. 목표 편집기와 선곡에서 실제 모드 기록과 대체 표시를 구분하고, CN 실패가 명시된 경우까지 비교한다.

<a name="r04"></a>

## R04 · P2 · 측정 · 목표 표시를 새로 읽을 때 목표당 최고 기록 쿼리 두 개가 실행된다

[LoadChartGoalIndex](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryGoals.cpp#L74)는 전체 키를 읽고, 해시마다 테이블 존재 여부와 상세 목표를 다시 읽은 다음, 목표마다 최고 점수와 최고 램프 SQL을 각각 생성·준비·실행한다. [메인 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3185)와 [스킨 선택기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3740)에서 동기 호출한다.

[records.cpp](probes/records.cpp)에서 실제 저장소의 SQLite 문장을 추적했다. 해시당 목표 하나, 점수 2개만 있어도 10/100/500개 목표에서 각각 58/418/2,018문장, 그중 최고 기록 조회가 20/200/1,000번이었다. 첫 관측은 9/102/442ms였다. 목표를 한 번에 읽고 모드별로 같은 기록을 공유한다. 구형·가져온 기록, 서로 다른 점수와 램프의 출처, 한 모드의 여러 목표를 포함해 진행도 일치를 확인한다.

<a name="r05"></a>

## R05 · P2 · 재현 · IR의 더 높은 점수가 리플레이의 이전 로컬 최고점을 가린다

[최고점 SQL](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1705)은 가져온 점수를 포함해 정렬하고 [첫 행에서 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1759)한다. [이전 기록 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultPresentationUtils.h#L20)이 그 행을 제외하면 [리플레이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultPresentationUtils.h#L180)와 [결과 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1301)에 차순위 로컬 기록이 전달되지 않는다. [램프 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1966)는 SQL 안에서 출처를 먼저 제한한다.

[history.cpp](probes/history.cpp)에서 로컬 150/200점, 램프 300에 리플레이보다 오래된 IR 180점을 가져오면 이전 최고점이 150에서 없음으로 변했다. 로컬 램프는 300 그대로였다. 리플레이·결과용 EX 조회도 정렬 전에 로컬로 한정한다. 선곡·개인 목표의 가져온 기록 반영은 유지한다.

<a name="r06"></a>

## R06 · P2 · 재현 · 최근 램프 갱신 목록에서 감속 플레이가 누락된다

[최근 개선 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1595)는 EX 최고점 자격 조건 하나를 램프에도 적용한다. [캐시 정책](../../../src/repositories/ScoreCacheQueries.h#L184)과 [플레이 요약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L2571)은 두 지표를 구분한다. [history.cpp](probes/history.cpp)에서 정상 수동 플레이 설정과 재생 속도 80%로 처음 달성한 Light Assist Easy 50은 캐시와 당일 요약에는 있고 [최근 램프 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1875)에 없었다. EX 목록에는 없는 것이 정상이다. 지표별 자격을 각각 적용하고 다음 일반 플레이에서 기존 램프를 다시 갱신했다고 오판하지 않는지도 확인한다.

<a name="r07"></a>

## R07 · P3 · 재현 · 분수 초가 있는 과거 기록에서 60분 미만인 두 플레이가 서로 다른 세션이 된다

[세션 구하기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/recap/PlayRecapQuery.h#L31)가 양쪽 시각을 초 단위 정수로 바꾼 다음 3,600초 이상이면 끊는다. [명시된 경계](../../features/play-recap.md#L5)는 실제 간격이다. [history.cpp](probes/history.cpp)의 `12:00:00.900`과 `13:00:00.100`은 3,599.2초 차이지만 최신 세션에는 뒤의 한 건만 남았다. 분수 초를 포함해 저장된 행이 있어야 발생한다. 정수 초로 생성되는 경로는 해당하지 않는다. 간격 계산까지 밀리초를 보존하고 3,599.999초와 3,600.000초를 구분한다.

<a name="r08"></a>

## R08 · P2 · 측정 · Kombo 미접속 기간을 채우면서 지난 날짜 전체를 매일 다시 집계한다

[advance](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboModel.cpp#L259)는 비어 있는 날짜를 하나씩 추가하며 [recompute](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboModel.cpp#L36)에서 첫날부터 주·월·연속 기록을 매번 재구성한다. 기존 이력 H일과 공백 D일이면 H×D + D×(D+1)/2번에 가까운 날짜를 순회한다. [kombo.cpp](probes/kombo.cpp)의 과제 하나로 90/180/365/730일까지 채우는 데 첫 실행에서 1.0/3.7/21.1/97.6ms가 들었다. 첫 진입·오래 쉬고 복귀할 때 집중되는 비용이다. 마감일의 연속 기록과 동결권 차감만 순서대로 계산한 뒤 전체 누계는 한 번 재구성한다. 지연 저장, 동결권 반환과 가격 초기화 시점이 같아야 한다.

<a name="r09"></a>

## R09 · P2 · 측정 · 루틴이 있으면 한 곡을 저장할 때마다 Kombo 전 기간 JSON을 왕복한다

[저장 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboStore.cpp#L201)는 모든 날을 [파싱·검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboStore.cpp#L127)한 뒤 상태 전체를 복제하고 [다시 직렬화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboStore.cpp#L192)한다. 날짜마다 과제를 순회할 때 142행에서 매번 그날의 전체 과제 목록을 복제한 직후 하나로 교체한다. 과제 수가 늘면 복사량은 제곱으로 커진다. [점수 쓰기 트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1152) 안에서 일어난다.

[kombo.cpp](probes/kombo.cpp)에서 한 단계짜리 과제 하나, 메모리 DB, 1/90/365/730일의 저장 본문은 각각 2,892/193,619/782,944/1,565,139바이트였다. 읽기·한 플레이 처리·쓰기 3회 평균은 첫 실행에서 0.14/6.95/39.92/53.48ms였다. 실제 점수 저장 전체 시간은 별도다. 과제 단위 검증 함수를 분리하고 바뀐 날짜 및 요약만 원자적으로 갱신하는 방식을 검토한다.

<a name="r10"></a>

## R10 · P3 · 재현 · Kombo 저장 형식 번호의 소수와 범위를 벗어난 정수가 현행 버전으로 읽힌다

[로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboStore.cpp#L59)가 JSON 숫자를 `int`로 좁힌 뒤 범위를 확인한다. [kombo.cpp](probes/kombo.cpp)에서 기존 본문의 version만 7로 바꾸면 거부했지만 6.5와 4294967302는 모두 6으로 읽었다. 손상된 저장본을 다음 저장에서 덮어쓸 수 있다. 원래 JSON의 정수 여부와 1~6 범위를 확인한 뒤 변환한다.

<a name="r11"></a>

## R11 · P2 · 코드 · 요약의 같은 램프 안에서 최종 표시 제목 순서가 뒤집힌다

[쿼리와 안정 정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/recap/PlayRecapQuery.h#L85)은 DB에 저장된 제목으로 정렬한 후 램프 기준으로 묶는다. 이후 [라이브러리 메타데이터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/PlayRecapScene.cpp#L104)로 제목과 부제를 교체하고 [결과를 그대로 사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/PlayRecapScene.cpp#L166)한다. 예를 들어 같은 램프와 같은 저장 제목의 두 채보가 해시 순으로 부제 Z, A이면 화면·[PNG](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/PlayRecapScene.cpp#L445)에 Z가 먼저 나온다. [요약 사양](../../features/play-recap.md#L7)에 따라 최종 제목이 확정된 후 램프 그룹 내 정렬을 적용한다. 삭제된 곡·변경된 제목·동일 제목의 부제를 함께 검사한다.

<a name="r12"></a>

## R12 · P2 · 코드 · 요약에 표시할 난이도를 차트 수만큼 개별 조회한다

[loadChartMetadata](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/PlayRecapScene.cpp#L104)는 해시를 중복 제거하고 차트는 묶어서 조회하지만 [난이도 라벨 SQL](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2528)은 해시별로 호출한다. 설치되지 않은 곡도 124–127행에서 별도 호출한다. 고유 채보 N개면 N번이다. 필터를 사용할 때는 [각 레벨 전체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/PlayRecapScene.cpp#L89)를 읽고 나서 후보와 교집합을 구한다. 비동기 작업이지만 장기간 조회에서 기다리는 시간이 늘어난다. 후보 해시·MD5와 표 전용 기록을 임시 테이블로 조인하거나 일괄 조회한다. 라이브러리에서 제거된 채보의 라벨 유지와 호출 수를 검증한다.

<a name="r13"></a>

## R13 · P1 · 재현 · 일시적인 점수 DB 잠금이 활성 플레이어를 영구 변경한다

[시작 시 프로필 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1723)는 DB를 읽지 못하면 미래 버전만 명시적으로 중단하고, 나머지는 [백업·다른 사용자·신규 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1740)으로 진행한다. [DB 버전 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L783)가 실패한 계정은 목록에서도 제외된다. 이때 선택한 대체 ID를 `active-profile.json`에 저장한다.

[profiles.cpp](probes/profiles.cpp)에서 활성 점수 DB를 다른 연결로 `BEGIN EXCLUSIVE`한 상태에서 초기화하자 프로필 한 개일 때 새 Player를 만들었고 두 개일 때 첫 사용자로 바뀌었다. 두 경우 모두 시작은 성공했다. 잠금을 풀고 다시 실행해 원본을 포함해 두 계정이 보이게 된 뒤에도 대체 사용자가 그대로 활성 상태였다. 이후 플레이가 의도하지 않은 사용자에게 쌓일 수 있다. 원본 파일은 삭제되지 않았다. 일시적 오류는 재시도 또는 명시적 복구로 처리하고 선택을 저장하지 않는다.

<a name="r14"></a>

## R14 · P1 · 재현 · 읽을 수 있는 설정 백업이 있어도 기존 플레이어가 목록에서 사라진다

[프로필 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L759)은 `settings.json` 원본만 읽고 유효하지 않으면 계정 전체를 거부한다. [목록 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1853)에서도 같은 조건이 적용된다. [profiles.cpp](probes/profiles.cpp)에서 정상 저장을 두 번 거쳐 `settings.json.bak`을 읽을 수 있음을 확인하고 원본만 손상시켰다. 시작은 성공했으나 프로필 한 개일 때는 빈 새 계정만, 두 개일 때는 이전 사용자만 보였다. 원래 점수 파일은 남아 있었다.

기본 설정 파일 한 개의 손상을 계정 부재와 구분하고, 유효한 백업을 검사해 복구 선택지를 제공한다. 지원하지 않는 미래 버전을 옛 백업으로 대체하지 않도록 별도 검사한다.

<a name="r15"></a>

## R15 · P2 · 재현 · 활성 프로필 파일 복구가 유일한 정상 백업을 손상본으로 교체한다

[백업을 읽은 직후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1740) [일반 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L642)을 사용해 [손상된 현재 파일을 새 백업으로 승격](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AtomicFile.cpp#L552)한다. [profiles.cpp](probes/profiles.cpp)의 두 사용자 환경에서 `active-profile.json`에 `{broken`만 남기고 재시작했다. 이전 사용자를 읽어 원본은 복구됐지만 `.bak` 내용은 `{broken`으로 바뀌었다. 다시 문제가 생기면 백업에서 마지막 유효한 선택을 읽을 수 없다. 복구 전용 교체에서는 정상 백업을 보존하고 각 이름 변경 직전·직후 중단과 연속 두 번의 복구를 시험한다.

<a name="r16"></a>

## R16 · P2 · 재현 · Kombo가 Light Assist Easy 기록을 NO PLAY로 보고 다른 과제에 보상을 준다

[이전 점수와 램프를 함께 계산하는 SQL](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1105)은 램프에만 유효한 감속 플레이도 EX 기준으로 거른다. [과제 자격](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboModel.cpp#L241)이 그 결과를 쓰므로 R06의 목록 누락과 별개로 실제 적립 대상이 달라진다. [Kombo 정책](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/features/kombo.md#L192)은 표시와 동일한 유효 램프를 사용한다.

[lamp.cpp](probes/lamp.cpp)에서 전날 80%로 Light Assist Easy를 기록했고, 다음 날 동일 난이도의 두 과제에 각각 이전 램프 조건을 NO PLAY와 50으로 두었다. 플레이 전 선곡 캐시는 50이었다. 보통 속도 300 클리어 후 실제 저장된 점수는 NO PLAY에 10점, 50에 0점이었다. 각 지표를 독립적으로 집계하고 재생 속도, 구형 모드 대체, 가져온 기록과 이월 저장을 조합해 검증한다.

## 이력 규모 실험

[workload.cpp](probes/workload.cpp)는 매번 앱이 만든 새 DB에 다른 해시·경로의 오래된 로컬 기록을 1천/1만/5만 개 넣고, 새 곡 하나를 저장한 뒤 조회했다. 기간 안에 있는 차트와 결과 수는 한 개로 고정했다. `SQLITE_TRACE_PROFILE`에서 `SQLITE_STMTSTATUS_VM_STEP`과 `SQLITE_STMTSTATUS_FULLSCAN_STEP`을 누적했다. 전자는 SQLite 가상 머신의 실행 명령 수로 실제 디스크 읽기 수와 다르다. 같은 기기에서 다른 검사도 실행 중이어서 아래 비교는 명령 수를 위주로 한다.

| 연산 | 1천 건 | 1만 건 | 5만 건 |
| --- | ---: | ---: | ---: |
| 저장 중 이전 기록 SQL만 | 24,172 | 240,172 | 1,200,172 |
| 최고 EX | 18,378 | 162,378 | 802,378 |
| 최고 램프 | 17,413 | 152,413 | 752,413 |
| 개별 차트 이력 | 9,295 | 72,295 | 352,295 |
| 플레이어 이력 | 33,279 | 312,279 | 1,552,279 |
| 하루 요약 | 15,636 | 132,636 | 652,636 |
| 최근 개선 내역 | 221,486 | 2,192,486 | 10,952,486 |

<a name="r17"></a>

## R17 · P2 · 측정 · Kombo를 설정하지 않아도 매 저장마다 전곡 이력에서 직전 기록을 계산한다

[직전 기록 SQL](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1100)에서 모드를 확장하고 창 함수로 순위를 매긴 뒤에야 [루틴 부재를 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboStore.cpp#L204)하고 반환한다. 위 5만 건 실험에서는 저장 전체 1,203,457명령 중 이 문장 하나가 1,200,172명령이었다. 루틴을 만들지 않은 사용자가 새 곡을 한 번 저장한 경우다. 실제 보상 계산이 필요한 경우에만 직전 기록을 읽도록 바꾸고, 목표 이벤트 처리는 독립적으로 유지한다.

<a name="r18"></a>

## R18 · P2 · 측정 · 한 곡의 최고점과 램프를 요청해도 곡 수에 비례해 점수 테이블을 훑는다

[일치식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L520)의 경로 분기에 [저장 경로 열 앞에 접두어를 붙여 비교하는 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartSqlExpressions.h#L148)이 있다. [인덱스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L2153)가 있는 해시 두 개를 모두 제공해도 위 실험에서 각 조회의 전체 순회 단계 수가 1,291 → 10,291 → 50,291로 증가했다. [결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1301)는 두 조회를 연속 호출한다. R02의 신원 일치 정책을 정하고 가능한 경로 표현은 매개변수 쪽에서 생성해 각 인덱스로 후보를 좁힌다.

<a name="r19"></a>

## R19 · P2 · 측정 · 플레이 진입 시 단일 채보 이력의 해시 조회가 선형으로 증가한다

[판정 이력 및 마지막 플레이 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1814)가 두 번 모두 저장된 SHA-256 열에 정규화 함수를 씌운다. [게임 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3636)에서 한 채보만 조회해도 5만 건에서 50,291 전체 순회 단계가 관찰됐다. R18의 경로 조건이 없는 별도 쿼리다. 이미 정규화한 데이터에는 원래 복합 인덱스를 쓰고, 구형 데이터에 정규화 조회가 필요하면 식 인덱스나 이관을 검토한다.

<a name="r20"></a>

## R20 · P2 · 측정 · 플레이어 누계 조회가 매번 일반·코스 이력을 전부 합산한다

[전체 이력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1867)은 일반·코스 점수를 합산한 뒤 코스 테이블을 다시 순회하며 모든 출처 JSON을 해석한다. 저장된 시간이 없는 스테이지는 채보 DB까지 조회한다. [선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L699), [게임 진입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3652), [결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1338), [영상 내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L319)에서 사용한다. 위 실험은 코스가 전혀 없어도 5만 건에 1,552,279명령이었다. 프로필별 누계를 유지하거나 현재 기록과 누락 시간의 보완에 쓰인 라이브러리 버전까지 묶어 재사용한다. IR 수입·삭제가 플레이 횟수에 영향을 주지 않아야 한다.

<a name="r21"></a>

## R21 · P2 · 측정 · 하루 요약을 위해 해당 기간에 플레이하지 않은 채보까지 처리한다

[요약 쿼리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/recap/PlayRecapQuery.h#L72)의 touched 목록은 한 건이어도 예전 시도의 `lower(trim(s.chart_sha256))` 조인과 종료일 이전 조건 때문에 무관한 1건당 13명령씩 늘었다. 전체 순회 계수는 고정이므로 전체 테이블 스캔으로 단정할 수 없다. [비동기 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/PlayRecapScene.cpp#L166)지만 [저장소 잠금](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L2559)을 점유한다. 기간 내 해시·모드 집합을 먼저 구하고 필요한 기저 기록만 인덱스로 읽는다. 구형 모드 -1의 대체 규칙도 보존한다.

<a name="r22"></a>

## R22 · P2 · 측정 · 최근 갱신 목록이 전 기간의 창 함수를 서로 다른 캐시에서 재계산한다

[최근 갱신 쿼리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1587)는 모든 대상 시도의 해시별 시간순 누적 최고값을 만든 후 마지막 30일을 자른다. 위 실험에서 30일 안에 새 곡 한 번만 쳐도 과거 기록 5만 건이면 10,952,486명령이었다. [폴더 상태 작업자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L810)가 이미 조회했더라도 [디렉터리 진입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1875)에서 별도의 플래그로 동기 재조회한다. 기간에 등장한 해시에만 직전 최고값을 구하고 프로필·점수 버전·모드·현지 날짜별로 결과를 공유한다. 같은 초의 연속 갱신과 자정 경계를 확인한다.

<a name="r23"></a>

## R23 · P3 · 측정 · 같은 연결에서 점수 한 건을 읽을 때마다 스키마 검사가 반복된다

[세션 재사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepository.cpp#L188) 시 [현재 스키마 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L881)가 버전·열·인덱스·요약 테이블을 다시 조사한다. 위 실험에서 최고점, 최고 램프, 요약, 최근 기록 각각 실제 조회 한 문장을 포함해 15문장씩 실행됐다. 각 전체 순회 단계의 고정 부분은 291이었다. 세션을 열거나 스키마·마이그레이션 상태가 변경된 경우에 상세 검사를 수행하는 방식으로 빈번한 검사를 줄인다. 외부 복원이나 지연된 이관을 놓치지 않는지 함께 검증한다.

<a name="r24"></a>

## R24 · P2 · 재현 · 이전 버전 설정이나 키 매핑을 가진 비활성 프로필은 내보낼 수 없다

[내보내기 화면](../../../src/scene/ProfileSettingsController.cpp#L782)은 활성 사용자만 먼저 저장한다. [내보내기 서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1635)는 원래 JSON을 그대로 복사하면서 [목록 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1754)에 항상 최신 버전을 쓴다. 그 결과 [내보내기 직후 자체 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1803)에서 [버전 대조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1444)에 실패한다. 정상적으로 읽을 수 있는 구형 프로필도 마찬가지다.

[profile_export.cpp](probes/profile_export.cpp)에서 비활성 계정의 settings/input 버전을 8/12, 7/12, 8/11, 7/11, 다시 8/12로 바꿨다. 다섯 상태 모두 `validateProfile`에 성공했다. 중간 세 번은 `manifest and JSON component versions do not match`로 파일이 생성되지 않았고 양 끝은 성공했다. 스테이징 자료를 최신 형식으로 변환하거나 파일에 실제로 쓰인 버전을 명시한다. 원본은 바꾸지 않고 재가져오기 후 설정과 매핑이 보존되는지 확인한다.

<a name="r25"></a>

## R25 · P1 · 재현 · 프로필 전환과 복원이 연속 실패하면 표시 사용자와 점수·리플레이 저장 대상이 달라진다

[전환 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSessionCoordinator.cpp#L348)는 먼저 B를 활성 사용자로 저장하고 [서비스를 활성화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L905)한다. 서비스 활성화가 실패하면 [롤백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSessionCoordinator.cpp#L198)을 호출한다. 이때 A를 활성으로 다시 저장하는 작업까지 실패하면 오류 문구만 추가하고 DB, 입력, 설정은 A로 되돌린다. [매니저](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L2059)는 B로 남는다. [같은 사용자 전환의 조기 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSessionCoordinator.cpp#L115) 때문에 B 재선택도 불일치를 해소하지 않는다.

[profile_switch.cpp](probes/profile_switch.cpp)에서 두 합성 계정과 실제 저장소를 만들고 서비스 활성화 실패를 주입했다. 롤백 중 `WriteBootstrap`까지 실패하게 하자 매니저의 활성 계정은 B, 점수와 리플레이 경로는 모두 A였다. B로 재시도하면 서비스 활성화 호출 없이 성공했고 불일치가 유지됐다. 활성화만 실패한 대조군은 모두 A였다. 이중 실패 시 저장을 중단하고 매니저·두 저장소·서비스의 일치를 다시 확인한 후에만 복귀한다. 실제 외부 서비스 오류를 유발하지 않았다.

<a name="r26"></a>

## R26 · P2 · 재현 · 날짜가 뒤로 바뀌면 Kombo가 다음 날의 진행 상황을 표시하고 오늘 과제의 변경을 거부한다

[calendar.cpp](probes/calendar.cpp)로 2026년 5월 31일 일요일에 루틴을 설정했다. 대조군은 같은 날 한 곡을 완료했다. 비교군은 6월 1일로 진행했다가 5월 31일로 돌아와 같은 곡을 완료했다. 시스템 시계를 바꾸지 않고 모델에 현지 날짜를 전달했다. 두 경우 모두 5월 31일에 10점을 받았다. 대조군은 일·주·월 10점, 비교군은 6월 1일 기준 모두 0점이었다. 과제 수정은 비교군에서만 `Only today's assignments can be adjusted.`로 실패했다.

[날짜 진행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboModel.cpp#L259)은 이미 생성된 미래 날짜를 보존하고 [기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboModel.cpp#L350)은 해당 플레이의 날짜로 들어간다. [선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L714)은 오늘을 찾지만 [Kombo 일일 카드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/KomboScene.cpp#L393)와 [주·월 합산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboModel.cpp#L482), [수정 허용 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/kombo/KomboModel.cpp#L294)는 가장 늦은 날짜를 오늘로 본다. 같은 화면의 [활동 달력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/KomboScene.cpp#L422)도 날짜를 별도 인자로 받는다. 시차 이동·시계 정정 후 적용할 기준일을 하나로 정하고, 실제 일자별 기록을 보존한 채 표시와 편집에 공유한다.

<a name="r27"></a>

## R27 · P2 · 측정 · 한 곡의 추천 목표만 열어도 프로필 전체의 점수 등급을 두 번 계산한다

[점수 추천 후보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/goals/GoalRecommendationQuery.h#L12)는 모든 최고 기록의 다음 등급을 `AS MATERIALIZED` 테이블로 만든다. 단일 채보 필터는 이 결과를 읽는 [건수 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L3887)와 [페이지 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/goals/GoalRecommendationQuery.h#L50)에서 뒤늦게 적용된다. [곡별 추천 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L294)이 점수 그룹을 열면 두 작업을 모두 수행한다.

[recommendations.cpp](probes/recommendations.cpp)로 라이브러리에는 한 곡만 두고 서로 다른 채보에 177/200점을 기록했다. 예열 후 SQLite의 해당 쿼리에서 실행한 명령 수다. 한 곡의 24/27 등급 추천은 항상 1건, 없는 해시의 추천은 0건이었다.

| 기록 수 | 해당 곡 추천 건수 | 해당 곡 첫 페이지 | 없는 곡 추천 건수 |
| ---: | ---: | ---: | ---: |
| 1,000 | 67,101 | 69,211 | 67,044 |
| 10,000 | 670,101 | 690,211 | 670,044 |
| 50,000 | 3,350,101 | 3,450,211 | 3,350,044 |

단일 곡일 때는 등급을 계산하기 전 최고 기록 인덱스에 채보 해시 조건을 적용한다. 5만 건에서 최종 카드 하나를 위한 두 쿼리의 명령 수는 6,800,312개였다. 무관한 기록을 늘렸을 때 이 비용이 거의 일정한지 검사한다.

<a name="r28"></a>

## R28 · P2 · 코드 · 진행 중인 목표를 열어도 추천 집계를 실행하고 추천 탭으로 돌아오면 같은 페이지를 두 번 읽는다

[목표 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L304)가 [새로고침](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L326)을 먼저 호출한다. 이때 진행 중·달성 탭도 모든 등급의 추천 개수를 조회한다. R27의 동일한 5만 건 환경에서 전체 점수 추천 집계 하나는 3,400,096개 명령을 실행했다. 반대로 추천만 볼 때도 [저장된 목표 전 페이지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L359)를 읽는다.

추천 탭에서 등급을 선택한 채 [폴더 목표를 경유해 돌아오면](../../../src/scene/FolderGoalsScene.cpp#L102) [저장한 탭과 등급](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L953)이 [생성자에서 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L258)된다. 후보가 남아 있으면 [새로고침 안에서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L351) 페이지를 읽고 [초기화 직후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L306) 동일한 등급·위치로 한 번 더 읽는다. [각 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L387)이 별도 세션에서 추천·메타데이터를 읽는다. 화면에 필요한 탭의 데이터만 지연해서 읽고, 초기화 시 한 곳에서만 페이지를 요청한다. 단일 쿼리 비용 R27과 별개로 탭별 호출 횟수를 검사한다.
