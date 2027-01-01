# 리플레이·결과 저장·코스·연습·영상 내보내기

<a name="v01"></a>

## V01 · P2 · 재현 · 시작 시 복구가 같은 실패를 두 번 세고 저장 가능한 다른 점수를 건너뛴다

- [복구 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayPersistence.cpp#L310)는 처음 계산한 행 수와 매번 읽은 행 수의 합을 비교한다. [페이지 쿼리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3574)는 매번 복구 횟수가 가장 작은 행부터 읽는다. 실패한 행의 [횟수를 1 올려도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3725) 다음 페이지의 미처리 행보다 여전히 작으면 같은 행이 다시 나온다.
- [rpl_pending.cpp](probes/rpl_pending.cpp)는 실제 임시 리플레이 DB의 대기 257건 중 마지막 건에 이전 실패 2회를 기록했다. 점수 반영만 대역으로 바꿔 첫 건만 충돌시키고 기본 256건씩 복구했다. 첫 건을 두 번 호출하고 마지막 건은 0회 호출했다. 보고는 시도 257, 저장 255, 충돌 2, 대기 0이었다. DB에 남은 두 건 중 하나는 시도조차 안 한 정상 건이다. 결과 원본은 남지만 점수 반영과 그 뒤의 승인 처리가 다음 복구로 밀린다.
- 고정된 결과 ID로 쪽을 넘기거나 시작 시 대상 ID를 확정한다. [기존 300건 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_replay_persistence_tests.cpp#L736)에 서로 다른 실패 횟수와 한 행의 반복 충돌을 섞고, ID별 1회 호출 및 저장 256·충돌 1을 검증한다.

<a name="v02"></a>

## V02 · P2 · 측정 · 시작과 프로필 전환 때 삭제가 끝난 리플레이마다 빈 폴더를 만들었다 지운다

[시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2335)과 [프로필 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSessionCoordinator.cpp#L298) 시 [삭제된 파일 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3112)을 읽고 [각 소유 결과를 개별 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayProfileInventory.cpp#L32)한다. 리플레이 디렉터리가 있으면 파일마다 [격리 폴더 생성·권한 변경·디렉터리 동기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileStore.cpp#L1061)를 마친 후에야 [원래 파일의 부재를 확인하고 폴더 삭제와 동기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileStore.cpp#L1094)를 반복한다.

[rpl_pending.cpp](probes/rpl_pending.cpp)는 삭제 표시만 남기고 실제 BRD가 없는 임시 프로필에서 정리 함수를 실행했다. 빈 리플레이 디렉터리와 삭제 이력 1/32/257건에서 SQLite 문장 10/134/1,034개, 연속 3회 중앙값 0.91/13.75/274.62ms였다. 다른 작업이 함께 돌던 개발 장비에서 257건은 세 번에 212~675ms, 마지막 별도 재실행에 1,101ms로 편차가 컸다. 디렉터리 자체가 없어도 쿼리 수는 같았다. 양쪽 모두 [제거 건수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileReconciler.cpp#L64)가 1/32/257건으로 집계됐다.

삭제 의사와 실제 정리 완료를 구분한다. 다시 들어온 파일을 감지해야 한다면 존재하는 대상과 격리 파일을 먼저 추리고, 실제 삭제 직전에만 소유권을 검증한다. 연속 두 번 시작해 두 번째 실삭제 수 0, SQL 수, 나중에 돌아온 동일 파일 및 다른 내용의 파일 처리를 함께 검사한다.

<a name="v03"></a>

## V03 · P1 · 재현 · 삭제한 일반 코스의 13번째 리플레이가 LN 고정 코스의 첫 결과 저장을 막는다

- 같은 순서의 두 채보로 일반 코스를 13번 저장하고 마지막 리플레이를 정상 삭제했다. [rpl_course.cpp](probes/rpl_course.cpp)에서 같은 채보 순서로 LN 고정 코스를 처음 저장하자 일반 코스의 이력 번호 12와 LN 제약 ID 12가 모두 `replay/aaaaaaaaaabbbbbbbbbb_12.brd`를 가리켰다. 실제 파일 저장·삭제 서비스와 임시 DB를 썼다. 저장과 재시도 모두 `could not insert modern replay reference`를 반환했고 새 결과 조회가 비었다.
- [제약 번호](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/CourseConstraintUtils.h#L86)를 [코스명에 붙이는 코드](../../../src/replay/BeatorajaReplayPath.cpp#L156)와 [이력 번호](../../../src/replay/BeatorajaReplayPath.cpp#L196)가 같은 구분자를 쓴다. [이력 예약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L1756)은 이름별 순번만 본다. [삭제 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3038)는 남아 있어 [경로 유일성 제약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L705)에 걸리면 [점수 대기 행과 결과 삽입까지 롤백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L2604)된다. [재시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L1748)는 같은 예약을 되돌려 준다.
- 기존 파일 형식은 유지하고 경로 예약 시 실제 파일·저장된 참조·삭제 표시·다른 예약을 함께 확인해 빈 이력 번호로 전진한다. 선택적 파일을 끝내 못 붙여도 결과는 보전한다. 제약 10~14와 같은 숫자의 일반 이력을 두 저장 순서로 교차하고, 파일이 있는 경우와 삭제한 경우 모두 검사한다.

<a name="v04"></a>

## V04 · P2 · 코드 · 이미 저장된 코스 결과의 점수 충돌을 미저장으로 알려 준다

[점수 반영 충돌](../../../src/replay/CourseResultPersistence.cpp#L180)과 [승인 충돌](../../../src/replay/CourseResultPersistence.cpp#L155)은 결과 저장 영수증을 보존한다. [코스 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L125)은 충돌을 전부 `UnstagedConflict`로 변환하므로 [계속하면 결과가 사라진다는 문구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultPersistenceCoordinator.cpp#L24)가 나온다. 재시도를 안내하지만 [버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2028)은 [충돌 시 비활성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseResultPersistence.h#L37)이다. [세부 정보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1517)도 단곡 시도만 확인한다. 단곡과 같이 영수증이 있는 경우를 구별하고 코스 시도 ID와 가능한 조치만 표시한다. 저장 전 충돌과 반영·승인 단계 충돌에 대해 각각 결과 조회, 문구, 버튼을 대조한다.

<a name="v05"></a>

## V05 · P2 · 코드 · 리플레이를 저장하지 못했는데도 점수 대기 화면이 파일 보관을 보장한다

[단곡 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayPersistence.cpp#L171)과 [코스 저장](../../../src/replay/CourseReplayPersistence.cpp#L143)은 파일 설치에 실패해도 결과만 저장할 수 있다. 이후 점수 DB가 쓰기 실패하면 [단곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.h#L113)과 [코스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L116)가 모두 [리플레이가 안전하게 보관됐다는 문구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultPersistenceCoordinator.cpp#L18)를 보여 준다. [별도 리플레이 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultSkinApplicationOverlays.h#L5)는 점수까지 저장된 경우만 허용한다. 이때 계속하면 [다음 복구 대상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayPersistence.cpp#L292)은 점수뿐이다. 결과 보관 여부와 파일 첨부 여부를 분리해 알리고, 파일 실패 후 점수 실패를 연달아 주입해 표시와 재시작 후 파일 유무를 대조한다.

<a name="v06"></a>

## V06 · P1 · 재현 · 연습 구간을 다른 이름으로 저장하면 더 뒤쪽의 기존 프리셋이 잘린다

- [차트 뷰어의 다른 이름으로 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4402)이 [새 설정을 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L649)한다. [기존 파일을 읽는 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L388)는 이 설정의 구간 끝을 **채보 전체 길이**로 간주한다. [마지막 설정과 모든 프리셋](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L323)의 양 끝을 [이 길이 이하로 제한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeConfiguration.cpp#L991)한 다음 [파일을 덮어쓴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L658).
- [rpl_practice.cpp](probes/rpl_practice.cpp)에서 120초 채보에 60~90초를 마지막 사용 설정과 `Finish`로 저장한 뒤 1~5초를 `Start`로 추가했다. 120초 기준으로 다시 열어도 마지막 설정과 `Finish` 모두 5~5초로 훼손됐다. 최종 재실행까지 세 번의 독립 실행에서 같았다. [기존 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/practice_preset_store_tests.cpp#L94)은 앞쪽부터 추가하고 마지막 사용 설정의 끝은 비교하지 않는다.
- 새 파일의 기본값에만 새 설정을 쓰고, 기존 파일을 수정할 때는 다른 이름의 원본 범위를 보존한다. 앞뒤 순서, 부분 중첩, 완전히 분리된 구간에서 수정 대상 외 모든 프리셋과 마지막 설정의 양 끝을 재개방 후 비교한다.

<a name="v07"></a>

## V07 · P3 · 재현 · 한글 43자 프리셋 이름을 거부하면서 128자까지 된다고 안내한다

[이름 입력란](../../../src/scene/PracticePanelView.cpp#L303)의 UTF-8 문자열을 [바이트 수로 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L41)한 뒤 [문자 수 제한으로 설명](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L643)한다. [rpl_practice.cpp](probes/rpl_practice.cpp)에서 ‘곡’ 43개는 129바이트라서 거부됐다. 저장과 [이름 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L698)의 검증 단위와 안내를 일치시킨다. 한글·ASCII·이모지를 섞어 경계 안팎을 검사한다.

<a name="v08"></a>

## V08 · P2 · 측정 · 짧은 구간을 반복해도 결과 분석 때 매 반복마다 전체 채보를 다시 색인한다

[결과 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1364)은 모든 완료 시도를 [개별 분석한 다음 그룹별로 재분석](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeResultModel.cpp#L49)한다. 매번 [전체 채보에서 레인·시간 맵과 마디 정보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeAnalytics.cpp#L130)를 [새로 만든다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeAnalytics.cpp#L219). [rpl_practice.cpp](probes/rpl_practice.cpp)에서 200마디·4천 노트 중 첫 20개만 판정한 동일 조건 1/10/100회 루프를 사용했다. 모델 생성 3회 중앙값이 첫 실행에서 1.33/50.96/457.49ms, 두 번째는 0.99/5.04/248.07ms, 세 번째는 2.81/59.37/744.72ms였다. 다른 작업이 함께 도는 개발 장비에서 측정해 편차가 있으며 렌더링은 제외했다. 동일 차트에서 맵 생성은 각각 2/11/101회다. 생성한 맵 하나를 공유하고, 단일 시도 그룹은 기존 분석을 재사용한다. 혼합 배속, 판정창, 자동 플레이와 롱노트의 개별·합산 통계가 동일한지 검증한다.

<a name="v09"></a>

## V09 · P2 · 재현 · 코스가 CN을 강제해도 재생 단축키는 개인 LN 설정으로 파일을 찾는다

- [코스 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/CourseGameplaySessionBuilder.cpp#L19)은 개인 설정보다 코스 제약을 우선하고, [저장 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayCapture.cpp#L34) 그 모드와 [타입 미지정 롱노트 여부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6399)로 경로를 만든다. [슬롯 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectReplaySlots.cpp#L67)는 제약 번호만 더하고 접두사에는 개인 설정을 그대로 쓴다. [선곡 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L757)과 [실행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2847)이 모두 이 경로를 쓴다.
- [rpl_slots.cpp](probes/rpl_slots.cpp)에서 개인 LN, 코스 CN 고정, 미지정 롱노트 1개로 실제 세션과 슬롯 경로를 비교했다. 저장명은 `Caaaaaaaaaa_13.brd`, 조회명은 `aaaaaaaaaa_13.brd`였다. 저장 위치에 파일만 만든 뒤 슬롯이 비어 있었고 개인 설정을 CN으로 바꿔야 보였다. [기본 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuShortcuts.cpp#L140)는 슬롯이 없으면 [일반 플레이를 시작](../../../src/scene/MainMenuBrowsing.cpp#L224)할 수 있다. 전체 기록 목록에서의 재생은 이 현상에 포함하지 않는다.
- 코스의 실제 모드 결정 함수를 경로 생성에도 공유한다. 개인 LN/CN/HCN과 고정 제약 세 가지, 제약 없는 경우, 작성자가 타입을 지정한 노트, 백스핀을 교차 검사한다.

<a name="v10"></a>

## V10 · P2 · 측정 · 리플레이 슬롯 하나를 열 때 프로필의 모든 리플레이 참조를 읽는다

[기본 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuShortcuts.cpp#L151), [단곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2911), [코스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2860) 모두 경로를 이미 알지만 [전체 참조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3112)를 동기 조회하고 모든 경로와 소유자를 검증한 뒤 [선형 검색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectReplaySlots.cpp#L56)한다. 무관한 잘못된 참조 한 건이 [전체 조회를 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3170)시킬 수도 있다.

[rpl_slots.cpp](probes/rpl_slots.cpp)는 조회에 필요한 열만 합성하여 실 DB 스키마에 채웠다. 첫 번째 항목을 찾아도 100/1천/1만 건에서 3회 중앙값은 0.24/1.90/24.99ms였고 재실행에서는 0.24/4.40/59.36ms였다. BRD 읽기·결과 재구성은 제외했다. [경로 유일 인덱스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L705)를 이용해 한 행으로 제한하고 소유 유형, 이름, 이력 번호, 삭제 여부를 검증한다. 다른 곡의 행 수 및 손상 여부와 무관하게 선택한 슬롯의 조회량과 결과가 일정한지 확인한다.

<a name="v11"></a>

## V11 · P2 · 코드 · 코스 재생·영상 준비가 모든 채보를 두 번 읽고 두 사본을 유지한다

[첫 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L253)가 [원본을 파싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumerRuntime.cpp#L29)해 전체 차트를 보관한다. 검증 후 [두 번째 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L334)에서 첫 사본의 메타데이터만 넘기며 [실제 준비 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumerRuntime.cpp#L48)는 [파일부터 다시 파싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L757)한다. 첫 배열은 두 번째 배열이 [전부 채워질 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L443)까지 남는다. 긴 코스나 압축 채보의 Watch·내보내기 준비에서 읽기·파싱은 완료 N곡당 2N번이고 차트 2N개가 동시에 존재할 수 있다.

RANDOM 선택값과 해시가 검증된 첫 사본에 옵션을 한 번 적용하고 소유권을 넘긴다. 재파싱이 필요한 경우에도 원본은 필요한 메타데이터만 남긴다. 여러 단계·RANDOM 분기·취소·제약 조건에서 실제 파서 호출 수와 동시 생존 개수, 최종 판정 일치를 확인한다.

<a name="v12"></a>

## V12 · P2 · 재현 · 손상 리플레이 삭제가 격리 직후 중단되면 재시작에서 파일을 못 찾고 성공 처리한다

[대화형 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileActionService.cpp#L214)는 관측한 손상 파일의 해시와 크기로 [격리 폴더 이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileStore.cpp#L483)을 만든다. DB에 남는 것은 손상 전 참조와 삭제 표시뿐이다. [시작 시 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayProfileReconciliation.cpp#L17)는 원래 메타데이터로 다른 격리 폴더를 찾고, [원본 경로가 비면 성공으로 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileStore.cpp#L1092)한다. [오래된 임시 파일 청소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileStore.cpp#L1194)도 폴더를 건너뛴다.

[rpl_cleanup.cpp](probes/rpl_cleanup.cpp)의 실제 저장소에서 4바이트를 6바이트로 바꾸고 [격리 직후 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileStore.cpp#L1122)를 주입했다. 다시 열어 두 번 정리해도 매번 실패 0·삭제 1로 보고하면서 격리된 6바이트가 남았다. 손상 없는 대조군은 0바이트로 정리됐다. 삭제 표시와 함께 관측한 파일의 검증 정보를 복구 가능하게 기록한다. 정상·손상·빈 파일 각각에서 중단을 주입하고 이후 같은 경로에 생긴 다른 파일은 보전하는지 확인한다.

<a name="v13"></a>

## V13 · P3 · 재현 · 크기 상한을 넘은 BRD는 삭제 표시 후에도 정리가 반복 실패한다

[크기 상한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayLimits.h#L13)을 넘은 파일은 [관측 해시를 얻지 못하고 손상으로 분류](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileStore.cpp#L450)된다. [삭제 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileActionService.cpp#L223)는 적용되지만 [실제 파일 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileActionService.cpp#L247)는 건너뛴다. [재시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileStore.cpp#L1127)은 같은 제한으로 검증에 실패해 파일을 원위치한다. [rpl_cleanup.cpp](probes/rpl_cleanup.cpp)에서 희소 파일 67,108,865바이트를 넣으면 삭제 표시 후 두 번 모두 정리 오류 1건과 원래 논리 크기가 남았다. 이 경우는 격리 중단 지점까지 도달하지 않는다.

상한을 초과해 파일을 확인할 수 없을 때는 사용자가 수동으로 조치할 수 있게 경로와 사유를 남긴다. 교체 파일 보호와 크기 제한은 유지한다. 상한과 상한+1을 구분해 표시, 재시작 후 반복 실패, 직접 제거 후 정상 종료를 검증한다.

<a name="v14"></a>

## V14 · P2 · 재현 · 코스 영상의 마지막 곡에서 남은 오디오 길이만큼 무음이 붙는다

- [렌더러](../../../src/audio/ChartAudioRenderer.h#L95)는 마감 전 시작한 소리의 잔향을 WAV에 남긴다. 마지막 곡이 게이지 실패로 중단되지 않았고 이 소리가 플레이와 곡별 결과 시간을 넘으면, [내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4737)는 [남은 시간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L1512)만큼 마지막 구간의 길이를 늘린다. 정작 복사할 오디오 길이인 `contentDurationMicros`는 늘리지 않아 [합성 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L1255)가 나머지를 무음으로 채운다. 결과 화면을 꺼도 해당한다.
- [rpl_audio.cpp](probes/rpl_audio.cpp)는 내보내기 내부의 실제 WAV 결합 함수를 실행했다. 2초 합성 PCM의 1.5초에 크기 10,101인 단일 표본을 넣었다. 플레이 1초·잔향 1초에 해당하는 현재 호출 인자에서 2초 출력의 최댓값은 0이었다. 복사 한도도 2초로 준 대조군에서는 10,101이었다. MP4 전체 렌더링은 하지 않았다.
- 마지막 정상 곡의 복사 한도는 실제 WAV 길이와 최종 구간 길이 중 작은 값으로 정한다. 마지막 곡과 중간 곡, 게이지 실패, 결과 화면 켜기·끄기에서 경계 뒤의 표본을 비교한다.

<a name="v15"></a>

## V15 · P2 · 코드 · 코스 영상에서 각 구간을 올림한 시간이 누적돼 다음 곡의 영상이 오디오보다 늦어진다

[곡별 결과 화면 체류 시간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3241)은 마이크로초 단위다. [영상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L3667)은 [곡별 결과 화면을 켰을 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4585) 플레이·결과를 따로 프레임 단위로 올림하고 [전역 프레임 번호](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4158)를 [인코더 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L2526)에 쓴다. [오디오](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L1255)는 두 구간을 더한 뒤 [44,100Hz](../../../src/audio/ChartAudioRenderer.h#L18) 표본 단위로 한 번 올림한다.

예를 들어 60fps, 플레이 120초, 체류 1.001초라면 영상은 7,261프레임으로 121.016667초, 오디오는 5,336,145표본으로 121.001020초다. 이 조건이 5번 반복되면 6곡째부터 약 78.2ms 차이가 난다. 수식으로 산출한 예시다. 하나의 누적 시간에서 구간별 경계 프레임·표본을 정하고 60/120fps에서 구간 수에 따라 오차가 누적되지 않는지 검사한다.

<a name="v16"></a>

## V16 · P2 · 재현 · 같은 내보내기 이름의 기존 작업 폴더를 재사용한 뒤 안의 다른 파일까지 지운다

[단곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4372)과 [코스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4673)는 [제목과 초 단위 현지 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L1017)으로 작업 폴더, MP4, 로그 경로를 정한다. [폴더 생성](../../../src/Utils.cpp#L252)은 기존 디렉터리도 성공으로 처리하고 [정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L488)는 그 폴더 전체를 지운다. [로그](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L704)는 연 즉시 잘리며, [영상 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4484)도 이번 작업이 만든 파일인지 확인하지 않고 출력 경로를 삭제한다. [렌더러 미지원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L3197)처럼 MP4 생성 전 실패도 포함된다.

[rpl_audio.cpp](probes/rpl_audio.cpp)에서 ‘곡명’과 ‘曲名’은 모두 `replay`로 변환됐다. 이름과 시각이 같다고 가정해 임시 작업 폴더에 기존 표식 파일을 넣고 실제 생성·정리 함수를 호출하니 표식 파일이 없어졌다. 동시 내보내기를 재현한 것은 아니며, 같은 초의 이름 충돌이나 시계 재설정 등으로 기존 경로가 있는 경우에 해당한다. 전용 임시 위치에 배타적으로 작업 폴더를 생성하고, 완성 파일만 충돌 없는 이름으로 이동한다. 기존 MP4·로그·폴더를 두고 초기 실패, 취소와 성공 뒤 원본 보존을 확인한다.

<a name="v17"></a>

## V17 · P3 · 재현 · 리플레이의 잘못된 버전과 소수 레인 번호를 정수로 잘라 정상 값으로 읽는다

[확장 버전 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L1101), [스테이지 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L1133), [입력 레인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L682)은 [공통 필드 판독기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L403)가 정수 변환을 끝낸 뒤에 검사한다. [레인 배치 배열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L519)만 별도로 원본 정수 여부와 범위를 검사한다.

[rpl_codec.cpp](probes/rpl_codec.cpp)에서 정상 파일의 확장 필드 하나씩을 버전 3.5, 순서 0.5, 곡 수 1.5, 입력 레인 0.5, LN 모드 2.5로 바꾸고 다시 압축했다. 다섯 건 모두 정상 원본과 동일한 문서로 읽혔다. 레인 배치 배열의 2.5는 거부됐다. 버전 4,294,967,299도 이 환경에서 현 버전 3으로 읽혀 [미지원 버전의 호환 재생 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/beatoraja_replay_codec_tests.cpp#L832)를 거치지 않았다. 파일 자체의 디코딩 결과로, 저장소의 파일 해시 검증까지 통과한다는 뜻은 아니다. 정수 필드는 원본 자료형과 범위를 먼저 확인하고 필수·선택 필드에 소수, 범위 초과, 정상적인 미래 버전을 섞어 검사한다.

<a name="v18"></a>

## V18 · P2 · 코드 · 영상 인코딩이 끝날 때까지 곡별 WAV와 코스 합본 WAV가 모두 문서 폴더에 남는다

[곡별 WAV](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4696)를 전부 생성한 후 [합본](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4762)에 복사하며, [영상 인코딩이 끝난 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4793)에야 개별 파일을 지운다. [곡별](../../../src/audio/ChartAudioRenderer.cpp#L512)·[합본](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L1241) 모두 [44,100Hz, 스테레오](../../../src/audio/ChartAudioRenderer.h#L18), 16비트 PCM이다. 양쪽 길이가 각 20분이면 WAV 데이터만 211,680,000바이트씩 총 423,360,000바이트가 필요하다. 헤더, MP4, 로그를 뺀 계산값이다. 여유 공간이 적으면 출력 도중 실패할 수 있다.

[단곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4372)과 [코스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4667) 모두 임시 폴더를 Android [문서 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowDocumentsProvider.java#L116)에 노출되는 `Documents/video_exports`에 만든다. 명시적 오류 반환과 달리 [작업 단위에서 잡는 예외](../../../src/replay/ReplayExportJob.cpp#L36)나 강제 종료 뒤에는 정리되지 않을 수 있다. 앱 전용 임시 공간에서 곡별로 합본에 붙이고 사용이 끝난 WAV는 바로 지운다. 곡 수에 따른 최대 동시 파일 크기, 취소와 재시작 뒤 잔여 파일, 인코딩 중 문서 목록을 확인한다.

<a name="v19"></a>

## V19 · P2 · 코드 · 저장 결과를 열고 같은 패턴으로 재시도하면 그 곡의 음원을 준비하지 않는다

- [저장 결과 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartRecordActions.cpp#L24)은 차트와 결과를 만들고, [선곡 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L256)과 [기본 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L8936)는 그 차트를 [재사용 가능한 객체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L621)로 넘긴다. 결과를 여는 동안 해당 차트의 소리와 배경은 로드하지 않는다. [같은 패턴 재시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3650)와 [고정 패턴의 일반 재시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2143)는 이 객체가 있으면 [미디어 재준비를 생략](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3794)한다.
- 미리듣기 준비가 [끝나기 전에 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1949)되거나 저장된 RANDOM 분기와 직전 미리듣기의 음원 ID가 다른 경우다. [게임 시작 시 재예약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4291)은 기존 음원 표에 [없는 BGM을 건너뛰고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3736), [키음 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3797)도 실패한다. 같은 ID의 다른 소리가 남아 있으면 잘못된 소리를 가리킨다. 직전 실플레이에서 바로 재시도하는 경우와 구분해야 한다.
- 차트 재사용 가능 여부와 해당 차트의 미디어 준비 여부를 따로 추적한다. 저장된 결과에서는 미디어를 다시 준비하고, 서로 다른 WAV ID를 쓰는 두 RANDOM 분기에서 미리듣기가 끝나기 전·후의 재시도를 검사한다. [기존 재시도 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_terminal_scene_extract.py#L314)은 미디어 호출 전에 추출 범위가 끝난다.

<a name="v20"></a>

## V20 · P2 · 코드 · 재시도·코스 진행·연습에서 오디오 로드가 실패해도 다음 플레이로 넘어간다

[새 패턴 재시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5519), [결과 재시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3795), [다음 코스 곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3468), [저장 코스 재도전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4193), [연습](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4700)은 오디오 호출 뒤 취소 여부만 본다. [로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3556)와 [재로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3646)는 장치 정지나 배속 초기화에 실패해도 취소 플래그는 그대로 두고 실패를 반환한다. 해당 시점엔 새 곡 리소스를 읽기 전이다. [나중의 재생 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4848)는 재생 장치가 시작됐는지만 검사하므로 일시적 로드 실패가 가려질 수 있다.

[일반 곡 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2594)처럼 실제 플레이에는 성공과 취소를 모두 확인하고, 재개·재시도 가능한 상태로 돌려보낸다. 취소 없이 한 번만 로드에 실패한 경우 원래 곡과 코스 인덱스 보존 여부를 검증한다. 오디오 실패만으로 시작을 거부하지 않는 [Watch·G-Battle 정책](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/features/replays-and-video-export.md#L41)은 이 지적에서 제외했다.

<a name="v21"></a>

## V21 · P2 · 코드 · 차트 뷰어가 듣기 실패를 재생 중으로 표시하고 다음 시도에도 로드를 건너뛴다

[듣기 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4548)은 오디오 로드 실패에도 취소 플래그가 없으면 `listenAudioLoaded`를 켠다. [재생과 탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4570)의 반환값도 보지 않고 `listenActive`를 켠다. [장치 정지 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4069)나 [탐색 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4466)로 소리가 멎어도 일시 정지·정지 버튼이 나타난다. 시계가 끝까지 진행하지 않으면 [연속 화면 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L2472)도 계속된다. 로드까지 실패했다면 다음 듣기가 [잘못된 준비 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4544)를 재사용한다.

로드·재생·탐색이 성공한 단계까지만 상태를 갱신하고 실패 시 재생 표시와 커서를 해제한다. [수명 주기 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/audio_wrapper_lifecycle_tests.cpp#L1414)의 실패 대역을 화면에도 연결해 다음 시도에서 다시 로드하는지 검사한다.

<a name="v22"></a>

## V22 · P3 · 코드 · 커서부터 듣기 위해 처음부터 재생한 직후 다시 정지하고 탐색한다

[듣기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4570)는 [기본 시작 시각 0](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.h#L227)으로 재생해 [처음부터의 이벤트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4112)를 예약하고 곧바로 탐색한다. 재생 중 [탐색](../../../src/audio/JukeboxLifecycle.h#L360)은 소리를 멈추고 [선택 위치부터의 이벤트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4450)를 재등록한 뒤 장치를 다시 시작한다. 선택 위치가 처음이어도 같은 절차다. 시작 시각을 이미 받는 `play()`를 한 번 호출하면 [겹치는 소리 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4123)도 수행한다. 이전 음원이 길게 이어지는 중간 지점과 0초에서 재생 위치, 겹치는 소리 및 장치 시작 횟수를 확인한다.

<a name="v23"></a>

## V23 · P2 · 재현 · 새 패턴 재시도가 같은 경로로 교체된 다른 채보를 원래 결과의 설정으로 연다

[rpl_retry.cpp](probes/rpl_retry.cpp)에서 합성 14키 채보를 연 뒤 같은 경로에 5키 채보를 썼다. [실제 재시도 파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L784)는 이전과 SHA-256이 다른 5키 객체를 그대로 돌려줬다. [결과 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3663)은 널과 취소만 검사하고 [이전 모드·테이블·판정 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3696)을 넘긴다. [플레이 중 새 패턴 재시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L936)도 같은 경로를 새로 파싱한다. 사용자가 파일을 교체하거나 동기화하는 동안 재시도 버튼이 다른 곡을 열 수 있다. 이전 곡의 점수가 덮어써진다고 확인한 것은 아니다.

[저장 결과 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ModernResultRecallBuilder.cpp#L103)처럼 원본 파일 식별자를 비교하되 같은 파일의 새 RANDOM 분기는 허용한다. 같은 경로의 다른 파일, 경로 이동, 같은 파일의 다른 분기를 각각 검사한다.

<a name="v24"></a>

## V24 · P3 · 재현 · 결과에서 재시도할 때 채보가 사라지면 소리만 멎고 실패 안내가 없다

[rpl_retry.cpp](probes/rpl_retry.cpp)에서 채보를 지운 뒤 재시도 파서가 널을 반환했고 취소는 거짓이었다. [파일 열기 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L3861) 및 [압축 채보 읽기 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L11398)가 이 경로다. 결과에서 새 패턴을 누르면 [주크박스를 먼저 정지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3636)하고 [파싱 실패 시 참을 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3667)해 [지연 작업이 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/Scene.h#L120)된다. 파서 로그 외에는 원인을 알 수 없다. 버튼 동작은 코드로 확인했다. 파싱 성공 뒤에만 기존 재생을 멈추고, 원본 확인 실패를 결과 화면에 안내한다. 삭제와 일시적 접근 실패 후 다시 시도할 수 있는지 확인한다.

<a name="v25"></a>

## V25 · P2 · 재현 · BRD 없는 DP 기록에서 재시도하면 원본 레인으로 플레이하고 FLIP으로 기록한다

- 14키 FLIP 결과의 BRD를 지우거나 결과만 보관한 뒤 기록에서 결과를 열고 일반 재시도를 누르는 경우다. [rpl_recall.cpp](probes/rpl_recall.cpp)에서 합성 5노트 14키 결과를 실제 임시 DB에 BRD 없이 저장하고 [결과 준비 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartRecordActions.cpp#L28)를 호출했다. 저장된 FLIP 값은 참, 재시도 데이터는 비어 있었고 원본과 복원 차트의 첫 노트는 모두 레인 0이었다. [FLIP 적용](../../../src/ChartLanePreparation.h#L8) 대조군에서는 레인 8이었다.
- 버튼 뒤의 동작은 코드로 확인했다. [결과만 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ModernResultRecallBuilder.cpp#L251)하면 RANDOM과 LN은 맞추지만 FLIP은 적용하지 않는다. [선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L260)과 [기본 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L8941)는 차트를 재사용 대상으로 넘기고 재시도 데이터가 없으므로 같은 패턴 전용 버튼을 비활성으로 둔다. 그런데 [일반 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2143)은 이때 `startRetry(true)`를 호출한다. [FLIP 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3700)은 기존 결과에서 복사하고 [실제 레인 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3741)는 재사용으로 건너뛴다. [새 결과 정보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayStartOptions.h#L563)에는 참이 전달된다. 나중에 [리플레이를 열 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L452)는 실제로 레인을 바꿔 저장 당시의 배치와 어긋난다.
- 표시용 원본과 옵션 적용이 끝난 재시도용 차트를 명시적으로 구분한다. BRD가 있는 경우, 삭제한 경우, 저장 단계부터 없었던 경우를 나눠 재시도 차트의 양쪽 레인과 새 리플레이 재생 배치가 일치하는지 검사한다.

<a name="v26"></a>

## V26 · P3 · 재현 · 선곡 화면의 자동 플레이 영상이 방금 미리 들은 곡과 다른 RANDOM 분기를 쓸 수 있다

[선곡 미리듣기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L476)와 같은 곡의 [자동 플레이 보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L398)는 이미 고른 RANDOM 값을 공유한다. [내보내기 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L458)은 [그 차트를 먼저 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2185)하고 [목록 메타데이터로 다시 파싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L549)한다. [목록 DB](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartScanStore.cpp#L310)는 분기 유무만 저장하므로 선택값이 없으면 [새로 추첨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4122)한다. [기본 메뉴의 영상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L8658)은 일치하는 미리듣기 선택값을 별도로 보관한다.

[rpl_retry.cpp](probes/rpl_retry.cpp)에서 같은 SHA-256의 1노트·2노트 분기 채보로 각 호출의 인자를 재현했다. 첫 실험에서 미리듣기와 보기는 둘 다 2노트였고 내보내기 준비 32회 중 13회가 달랐다. 다시 실행했을 때는 둘 다 1노트였고 내보내기 준비 32회 중 15회가 달랐다. 난수에 따라 횟수는 달라진다. [기능 설명](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/features/replays-and-video-export.md#L42)은 보기만 명시하므로 두 메뉴 간 일관성 문제로 분류했다. 내보내기도 같은 경로의 확정 분기만 복사하고, 미리듣기가 없거나 다른 경로일 때에는 새로 추첨하는지 확인한다.

<a name="v27"></a>

## V27 · P2 · 재현 · 구버전 이관을 강제 종료하면 원본 크기의 사본이 남고 다음 시작에 다시 복사한다

- [legacy_resume.cpp](probes/legacy_resume.cpp)에서 [버전 2 합성 DB](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/replay_legacy_migration_tests.cpp#L102)의 잘못된 예제 행을 제거하고 터치 표본을 총 60,001개로 늘렸다. 자식 프로세스에서 `EnsureSchema()`를 호출하고 [단곡·코스 헤더 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L601)가 끝나 [원시 테이블을 지우기 직전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L523) SQLite 추적 콜백에서 자식만 종료했다. 원본은 버전 2와 표본 60,001개를 유지했다.
- 같은 DB로 다시 시작하자 두 시도 모두 2,351,104바이트짜리 임시 DB에서 단곡과 코스 헤더를 각각 한 행씩 읽었다. 버전 21로 이관한 본 DB는 262,144바이트였고 원래 ID의 단곡과 코스 요약은 한 건씩 보존됐다. 첫 시도의 임시 DB 2,351,104바이트, 공유 메모리 파일 32,768바이트와 빈 WAL 파일이 성공 후에도 남았다. 측정값은 파일 크기와 SQL 반환 행 수다. 물리 디스크에서 읽은 바이트 수는 측정하지 않았다.
- [임시 파일 소멸자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L2443)는 정상적으로 범위를 벗어날 때 해당 시도의 파일만 지운다. 다음 시도에는 [새 UUID](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L2463)로 [원본 전체를 다시 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L2685)한다. [Y15](startup.md#y15)의 시작 검사와 별개로 이관 도중 중단할 때마다 저장 공간을 추가로 소모한다. 이관 전용 잠금을 얻은 뒤 해당 DB의 중단된 작업을 식별해 사본과 부속 파일을 회수한다. 원본과의 일치와 완료 상태가 검증된 단계만 재사용하고, 두 번 연속 중단한 뒤에도 결과 ID와 남은 임시 파일 수를 확인한다.

<a name="v28"></a>

## V28 · P3 · 측정 · 버전 2 이관에서 곧 지울 원시 테이블 두 개를 인덱스 생성 때문에 더 읽는다

- [버전 4 미만의 코스 키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L2114)는 빈 문자열로 추가한 뒤 모든 코스에 인덱스를 만든다. [버전 5 미만의 시도 ID](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L2136)는 새 열이 모두 NULL인 상태에서 [NULL을 제외하는 인덱스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L156)를 만든다. 버전 2에는 원래 두 열 모두 없다. 이관은 [중간 스키마를 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L2337)한 뒤 [단곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L294)과 [코스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L378)를 다시 ID 순으로 읽고 [원시 테이블과 인덱스를 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L528)한다.
- [legacy_passes.cpp](probes/legacy_passes.cpp)로 중단 없는 버전 2 이관을 추적했다. 단곡과 코스를 각각 1건에서 1만 건으로 늘리자 코스 인덱스 생성에 든 SQLite 가상 머신 명령 수가 36에서 100,026으로, 단곡 인덱스는 29에서 30,026으로 늘었다. 1만 건에서 두 인덱스 생성 중 연결의 페이지 캐시 미스는 각각 219회와 456회였다. 이어진 두 헤더 조회의 전체 순회 단계 수는 각각 9,999였다. 최종 요약 수는 단곡과 코스 모두 원본과 일치했다. 캐시 미스는 물리 디스크 읽기 횟수와 다를 수 있다.
- 비용은 첫 이관에 한정된다. 두 열과 이전 대기 작업이 원래 없는 버전은 해당 버전의 스키마를 검증하고 요약을 바로 만든다. 시도 ID가 이미 있는 버전은 [제출 대기 작업 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L508)에 필요한 인덱스를 보존한다. 이관 전후의 요약 ID와 필드, 기존 제출 이력을 비교하고 버전 2에서 두 인덱스 생성문이 실행되지 않는지 확인한다.

## 검증 범위와 남은 확인

- 이 문서의 `probes/rpl_*.cpp` 9개와 `probes/legacy_*.cpp` 2개를 각각 별도 실행 파일로 만들었다. 기존 디버그 빌드의 `main` 컴파일 설정과 링크 대상을 사용하고, 프로젝트 루트·`src`·`tests` 헤더 경로와 `-O2 -g0`을 추가했다. 별도 테스트 타깃이나 추가 라이브러리는 필요하지 않았다. 테스트 파일을 포함하는 경우 기존 테스트 진입점만 개명하고 합성 데이터 생성기 등을 재사용했다. WAV 결합 함수는 내보내기 소스의 클래스 이름만 바꿔 포함했다. 기존 Swift 객체의 macOS 대상 버전 차이로 링크 경고가 있었으나 모두 실행됐다. 마지막에 실행 파일 9개를 한 번씩 다시 실행해 종료 코드 0과 관찰값을 확인했다. 종료 코드 0은 실험이 완료됐다는 뜻이다.
- 실험마다 독립된 임시 작업 폴더를 사용했다. 수치는 해당 개발 장비의 관측값이다. 전체 테스트 모음, 실제 사용자 프로필, 외부 서비스, 실제 기기·화면 자동화는 사용하지 않았다.
- **검증 대기** V14·V15의 최종 MP4 파형과 프레임 시각, Android 문서 앱에서 작업 중 노출되는 임시 파일, V19~V22의 오디오 장치 실패·복귀, V25의 실제 플레이 후 새 BRD 왕복은 기기 통합 검사가 남았다. 합성 실험에서 검증한 범위는 각 항목에 구분해 적었다.

## 제외한 후보

- [코스 전용 복구](../../../src/replay/CourseResultPersistence.cpp#L229)는 [고정 결과 ID 다음부터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L2817) 읽는다. V01은 단곡에 한정했다.
- [24곡 코스의 파일명 길이 제한](../../../src/replay/BeatorajaReplayPath.cpp#L160)은 [명시적 호환 시험](../../../tests/beatoraja_replay_path_tests.cpp#L95)이 있고 [결과만 저장하는 경로](../../../src/replay/CourseReplayPersistence.cpp#L162)도 있다. 긴 코스의 영상·재생 가능성을 별도 버그로 세지 않았다.
- 지원되는 확장과 표준 필드의 차이는 [확장 우선 계약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/beatoraja_replay_codec_tests.cpp#L812)으로 확인했다. V17은 확장 내부의 숫자 판독만 다룬다.
- [리플레이 보기와 G-Battle](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/features/replays-and-video-export.md#L41)은 오디오 실패가 있어도 취소되지 않으면 실행하는 정책이다. V20에는 실제로 사용자가 플레이하는 재시도·코스·연습만 포함했다.
