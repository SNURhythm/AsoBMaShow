# 앱 시작·프로필 이전과 복구

<a name="y01"></a>

## Y01 · P2 · 재현 · 채보 재구축을 기다리는 구형 점수 DB 때문에 프로필 가져오기와 전환이 실패한다

[점수 이관](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L1725)은 채보 재구축이 진행 중이면 플레이 시간 채우기를 미루고 성공을 반환한다. 이때 [스키마 버전은 12에 머문다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L2424). [기존 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/score_provenance_db_tests.cpp#L1879)에서도 이 상태로 새 점수를 쓸 수 있다. 그러나 [설치 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L2303)과 [전환 확정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L2042)은 [현재 버전과 정확히 같아야 한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L795). 따라서 [가져오기에서 지원하는](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1469) 버전 4~12의 점수 DB가 이 경로를 타면 준비한 사본을 지운다. 기존 비활성 계정을 골랐을 때도 [이관과 복구까지 한 뒤 전환을 되돌린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSessionCoordinator.cpp#L346).

[start_profiles.cpp](probes/start_profiles.cpp#L118)에서 로컬 점수 한 건이 있는 버전 12의 합성 DB와 이를 담은 프로필을 사용했다. 재구축 표시가 1이면 가져오기와 전환 모두 ‘profile database schema is not current’로 실패하고 기존 계정이 유지됐다. 표시를 0으로 바꾸고 같은 파일과 같은 계정으로 재시도하자 둘 다 성공하고 버전이 15로 올라갔다. 필수 구조 이관 완료와 플레이 시간 보충 대기를 별도로 표현한다. 재구축 중에도 가져온 점수와 새 플레이를 읽고 쓸 수 있고, 재구축 완료 후 빈 시간만 채우는지 검사한다. 설정과 입력 파일은 최신 버전이었다. 이전 설정 버전으로 내보내기에 실패하는 경우는 [R24](records.md)에 기록했다.

<a name="y02"></a>

## Y02 · P2 · 재현 · 구형 프로필 복제에 실패했다고 표시해도 같은 이름의 복제본이 계속 생긴다

[복제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1930)는 구버전 원본을 허용하고 [점수 DB 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1420)가 성공하면 계속한다. Y01과 같은 이관 보류 상태에서 [최종 디렉터리로 이동한 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L900) 처음으로 [현재 버전 여부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L846)를 확인한다. [거부 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L910) 복제본이 남고 [목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1849)은 그 버전을 허용한다. 실패를 보고 다시 누르면 UUID가 다른 사본이 생겨 점수 DB와 리플레이만큼 공간을 더 쓴다.

[start_profiles.cpp](probes/start_profiles.cpp#L155)에서 플레이어 2명 중 버전 12인 계정을 두 차례 복제했다. 두 번 모두 ‘profile database schema is not current’로 실패했지만 목록은 2 → 3 → 4명이 됐다. 재구축 대기를 해제하자 한 번에 성공했다. 최종 경로에 설치하기 전에 사본이 필요한 조건을 만족하는지 확인한다. 설치 후 확인이 실패했을 때는 실제 디스크 상태에 맞춰 기존 사본과 새 사본을 구별해 표시한다. 중단 후 재시작과 같은 이름으로 재시도한 경우에도 실패한 작업이 목록에 새 플레이어를 남기는지 확인한다.

<a name="y03"></a>

## Y03 · P1 · 재현 · 한 곡의 연습 프리셋이 커지면 다음 시작에서 플레이어가 목록에서 사라진다

[다른 이름으로 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4407)은 [기존 배열에 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L657)한 뒤 [JSON을 저장](../../../src/VersionedJson.cpp#L144)한다. 이름 길이 제한은 있지만 전체 개수나 직렬화 후 크기는 제한하지 않는다. [프로필 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L474)은 이 파일이나 백업 하나라도 1 MiB를 넘으면 [해당 프로필을 통째로 거절](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L755)한다. 정상 저장 후에도 [다음 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1727)과 [플레이어 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1871)에서 기존 계정을 선택할 수 없게 된다. 점수 DB는 디스크에 남는다.

[start_profiles.cpp](probes/start_profiles.cpp#L209)에서 실제 저장한 항목의 구조를 이용해 ID가 다른 유효한 1,668개를 만들었다. 1,048,092바이트일 때 프로필과 휴대용 프리셋 검증이 모두 성공했다. 실제 저장기로 한 개를 더 추가하면 1,048,720바이트가 됐다. 프리셋 자체는 정상 로드됐지만 다시 시작하면 새 플레이어가 선택됐다. 저장 전에 실제 인코딩 크기를 검사하고 실패할 경우 기존 파일과 백업을 유지한다. 이미 한도를 넘은 자료에는 프리셋만 정리하거나 별도로 복구하는 경로를 제공한다. 유효한 설정과 점수 DB는 계속 접근할 수 있어야 한다.

<a name="y04"></a>

## Y04 · P2 · 재현 · 7,229곡의 연습 설정이 있으면 작은 프로필도 내보낼 수 없다

[연습 구간 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4121)은 이름 있는 프리셋 없이도 [곡별 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L274)을 만든다. [내보내기 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L667)과 [검사 파일 작성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L956)에서 고정 5개 파일에 390바이트, 연습 파일은 한 줄마다 64 + 2 + 9 + 64 + 5 + 1 = 145바이트가 든다. 7,228곡이면 1,048,450바이트, 7,229곡이면 1,048,595바이트다. 마지막 값이 [메타데이터 한도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.h#L45)를 19바이트 넘어서 [내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1775)가 실패한다. 개별 프리셋과 두 DB가 작아도 같다.

[start_export.cpp](probes/start_export.cpp#L111)에서 마지막 연습 구간을 저장한 파일을 바탕으로 채보 식별자가 다른 연습 파일 7,228개를 만들었다. 검사 파일 크기는 계산과 같은 1,048,450바이트였고 7,977,527바이트의 ZIP을 내보냈다. 같은 구조로 한 곡을 추가하면 ‘profile export exceeds the size limit’로 실패했다. 검사 파일을 스트리밍으로 처리하고 허용 규모를 안내하거나 목록을 분할한다. 7,228곡과 7,229곡을 각각 내보내고 다시 가져와 연습 설정과 일반 점수가 모두 남는지 확인한다.

<a name="y05"></a>

## Y05 · P2 · 재현 · 이관을 마친 뒤에도 채보 DB에 쓰는 동안 무관한 점수 저장이 실패한다

[플레이 시간을 이관할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L1717) 점수 연결에 채보 DB를 붙인다. [분리 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L1622)는 트랜잭션 중이면 즉시 반환한다. [커밋 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L2433)에도 이 연결을 [세션에서 재사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepository.cpp#L155)한다. [채보 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartScanStore.cpp#L637) 등 다른 연결의 쓰기가 길어지면 점수만 쓰는 [BEGIN IMMEDIATE](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1068)도 채보 쓰기 잠금을 기다린다.

[start_profiles.cpp](probes/start_profiles.cpp#L189)에서 버전 12 → 15 전환 뒤 별도 연결로 채보 DB 쓰기 트랜잭션을 열었다. 첫 시도의 점수 반영은 1.45초 후 ‘database is locked’로 실패했다. 점수 연결을 닫았다 다시 열고 동일한 채보 잠금 조건에서 같은 점수를 반영하면 3.98ms 만에 성공했다. 대기 결과가 재시도로 복구될 수 있어 영구 유실로 집계하지 않는다. 자신이 붙인 DB만 최상위 이관 커밋 뒤 분리하고, 외부 트랜잭션 안에서 호출된 경우에도 런타임 연결에 남지 않는지 검사한다.

<a name="y06"></a>

## Y06 · P2 · 측정 · 플레이 시간 이관 대기 중에는 단순 조회마다 점수 DB 전체를 다시 복사한다

[현재 버전 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L888)를 통과하지 못하는 버전 12에서는 [다음 조회 때마다 연결을 버리고 다시 연다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepository.cpp#L188). [다시 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L749)는 점수 DB와 쓰기 로그가 있으면 둘을 [임시 폴더에 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L620)하고 원본과 [두 차례 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L670)한다. 현행 세션의 [스키마 검사 비용(R23)](records.md)에 더해 조회마다 실제 DB 크기만큼 임시 공간을 쓰고 이관을 다시 시도한다.

[start_profiles.cpp](probes/start_profiles.cpp#L167)에서 점수 한 행, 새 플레이 없음, 미리 열린 세션으로 누계를 3번 조회했다. SQLite 연결 생성과 SQL 실행은 이관 대기 중 9회·363문장, 이관 완료 후 0회·57문장이었다. 쓰기용 즉시 트랜잭션도 각각 3회·0회였다. 이관이 보류된 연결을 재사용하고 채보 재구축 완료나 별도 재시도 시점에만 이관을 실행한다. 대기 중 읽기 비용과 새 점수 보존을 함께 확인한다.

<a name="y07"></a>

## Y07 · P2 · 측정 · 프로필 복제 한 번에 점수 테이블의 행 수와 두 DB의 무결성을 각각 네 번 검사한다

[화면에서 직접 호출하는 복제](../../../src/scene/ProfileSettingsController.cpp#L505)에서 [원본 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1930) 후 [SQLite 복사 함수](../../../src/ProfileDatabaseTools.cpp#L276)가 원본·사본의 모든 테이블 행 수와 사본 무결성을 확인한다. [호출자는](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1410) 새 연결로 원본과 사본 행 수를 다시 읽고 [스키마 이관 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1438), [설치 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L846)에도 무결성을 확인한다.

[start_profiles.cpp](probes/start_profiles.cpp#L155)에서 정상 복제 1회에 점수 행 수와 코스 점수 행 수를 각각 4번, 전체 무결성 검사를 8번 실행했다. 원본이 첫 검증 뒤 바뀌면 일관된 사본도 두 번째 대조에서 탈락할 수 있다. 복사 함수가 검증한 시점의 행 수를 전달하고 두 번째 원본 대조를 생략한다. 이관·계정별 자료 정리 뒤에 필요한 최종 검증은 유지한다.

<a name="y08"></a>

## Y08 · P2 · 측정 · 프로필 하나를 지울 때 다른 플레이어 전원의 점수와 리플레이 DB를 끝까지 검사한다

[삭제 확인](../../../src/scene/ProfileSettingsController.cpp#L649) 뒤 [삭제 대상 검사와 전체 목록 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1994)가 연이어 실행된다. [관리 모드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L57)라서 [두 DB 전체 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L807)를 모든 계정에 적용한다. [덮어쓰기 가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L2106)도 마지막 한 명인지 확인하려고 같은 방식으로 모든 사용자를 재검증한다.

[start_profiles.cpp](probes/start_profiles.cpp#L205)에서 플레이어 6명 중 한 명을 지울 때 무결성 검사가 16회 실행됐다. 삭제 대상에 2회, 전체 목록에 12회, [삭제 대기 경로로 옮긴 대상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1012)에 2회다. 삭제 대상 외에 온전한 계정이 하나만 있어도 마지막 계정 여부는 판별할 수 있다. 활성 계정을 우선 확인하고 필요한 경우에만 다음 후보로 넘어간다. 손상된 계정과 정상 계정이 섞였을 때 마지막 정상 프로필은 계속 보호하는지 검증한다.

<a name="y09"></a>

## Y09 · P1 · 재현 · 실행 중 커진 필수 DB가 다음 시작부터 용량 제한으로 열리지 않는다

[시작 전 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L749)는 기존 DB에 WAL이 없어도 격리 사본을 요구한다. [한도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L401)는 DB와 WAL 합계 512 MiB에서 보조 공간 64 KiB를 뺀 536,805,376바이트다. 이를 넘으면 [열기 전에 거부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L572)한다. 이 경로를 [채보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1303), [점수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositorySchema.cpp#L103), [리플레이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L2747), [음악 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L988)이 공유한다. [하나만 실패해도 앱이 종료](../../../src/ApplicationStartup.cpp#L56)되므로 실행 중 정상적인 추가로 이 크기를 넘기면 다음 실행에서 앱 내 정리도 할 수 없다. [프로필 전송 한도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.h#L46)는 DB당 2 GiB다.

[start_profiles.cpp](probes/start_profiles.cpp#L248)에서 512 MiB 희소 파일로 먼저 확인한 뒤 [start_capacity.cpp](probes/start_capacity.cpp#L37)에서 SQLite가 직접 페이지를 할당하고 반환한 정상 DB로 검증했다. 선택 실행하는 두 번째 프로브에는 **임시 공간 1 GiB 이상**이 필요하다. DB 크기가 537,751,552바이트일 때 131,287페이지 중 131,244개가 빈 페이지였다. 점수 150과 무결성 검사 성공, 프로필 초기화를 확인한 뒤 실제 저장소 네 곳을 초기화하자 점수만 ‘database family exceeds schema preflight snapshot budget’로 실패했고 시작 함수가 코드 1로 종료됐다. 합성 DB를 `VACUUM`으로 176,128바이트까지 줄이자 점수와 무결성을 유지하면서 네 저장소가 모두 열리고 준비 콜백과 종료 코드 0을 확인했다.

[기존 경계 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/score_provenance_db_tests.cpp#L4107)은 임시 복사량 제한에 따른 거부를 확인한다. 임시 공간을 제한하면서도 큰 DB를 열 수 있도록 검사 방법을 분리하거나 한도 도달 전 정리와 복구를 제공한다. 큰 라이브러리의 정상 종료 후 재시작, WAL에만 최근 변경이 있는 경우와 구형 리플레이 DB의 첫 이관을 확인한다.

<a name="y10"></a>

## Y10 · P2 · 재현 · 선곡 도구 모음 좌표 하나가 잘못되면 언어·알림·튜토리얼·난이도 표 설치 이력도 초기화된다

[공용 상태 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ApplicationUiStateStore.cpp#L135)에서 도구 모음 전체가 없으면 앞서 읽은 설정을 보존하지만, 객체 안에 좌표 하나만 없으면 [이미 읽은 상태 전체를 비운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ApplicationUiStateStore.cpp#L154). [앱 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L593)은 이 기본값을 채택한다. [기본 난이도 표를 설치한 뒤 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2115)하는 경로가 있어 다음 실행에서도 초기화된 상태를 사용할 수 있다. [저장기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ApplicationUiStateStore.cpp#L174)는 미래 버전 외에는 덮어쓰기를 허용한다.

[start_profiles.cpp](probes/start_profiles.cpp#L274)에서 두 합성 파일을 읽고 같은 저장기로 다시 저장했다. 도구 모음을 생략한 대조군은 언어 ko, 일일 알림 켜짐, 튜토리얼 완료, 설치 버전 2를 유지했다. x만 생략한 파일은 system, 꺼짐, 미완료, 버전 0이 됐다. 읽기에 실패한 설정만 기본값으로 대체하고 다른 필드와 정상 백업을 유지한다. 도구 모음 객체 전체 생략, 개별 좌표 누락, 잘못된 표시 모드를 각각 저장 후 다시 열어 유효했던 언어와 알림, 표 설치 이력이 유지되는지 검증한다.

<a name="y11"></a>

## Y11 · P2 · 측정 · 앱 시작 때 연습 파일마다 같은 상위 폴더 두 곳의 실제 경로를 다시 구한다

[정상 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1729)도 [연습 폴더 전수 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L454)를 동기 실행한다. 각 파일과 백업마다 [공통 루트 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L316)가 [앱·프로필 루트의 실제 경로 두 개](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L283)를 새로 확인하고 중간 경로를 다시 순회한다. [플레이어 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayerProfileManager.cpp#L1871)을 열면 비활성 계정에도 같은 작업을 수행한다.

[start_profiles.cpp](probes/start_profiles.cpp#L300)에서 한 계정에 마지막 구간만 담은 연습 파일 1개·100개·500개를 두고 정상 초기화를 3번씩 실행했다. 이 파일들 때문에 추가되는 루트 실제 경로 계산은 각각 2회·200회·1,000회다. 초기화 시간의 중앙값은 8.15·12.85·163.76ms였다. 다른 작업이 병행된 Mac에서의 소요 시간이며 이 수치 전부가 루트 확인에 걸린 시간은 아니다. 한 번의 폴더 검사에서 이미 확인한 공통 상위 폴더를 재사용하고 개별 파일의 종류·크기 검증은 유지한다.

<a name="y12"></a>

## Y12 · P3 · 측정 · 중단된 프로필 내보내기 정리가 끝날 때까지 설정 화면의 첫 표시를 기다린다

[설정 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L159)가 탭을 가리지 않고 [정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L156)를 동기 호출한다. [24시간 지난 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileExportStaging.h#L24)은 [전체 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileExportStaging.cpp#L1134)과 [폴더 내용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileExportStaging.cpp#L448)을 순서대로 지운다. 내보내기 중 앱이 종료돼 작업 폴더에 리플레이 파일이 남으면 이후 설정 진입에 비용이 집중된다.

[start_profiles.cpp](probes/start_profiles.cpp#L332)에서 48시간 경과, 하위 폴더 두 개와 작은 모의 파일 하나가 남은 작업 1·100·500개를 정리했다. 각 조건에서 한 번씩 실행해 모두 제거했고 각각 1.28·318·1,181ms가 걸렸다. 잦은 중단을 가정한 규모 실험이며 실제 기기 발생 빈도나 설정 화면 전체의 지연을 측정한 값은 아니다. 사용 중인 경로와 보존 기한 판정은 유지하고 청소 자체를 설정 첫 화면 표시와 분리한다.

<a name="y13"></a>

## Y13 · P2 · 코드 · 내보내기 한도를 넘은 리플레이도 모두 복사한 뒤에야 용량 초과를 알린다

[프로필 내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1659)는 DB 사본에서 [개별 파일 크기](../../../src/replay/ReplayFileLifecycle.h#L13)가 포함된 목록을 읽고, [대상 리플레이를 하나씩 읽어 작업 폴더에 설치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayProfileTransfer.cpp#L84)한다. 이 단계에 총량 검사가 없다. 연습 파일을 복사하고 검사 목록까지 만든 뒤 [전체 크기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1774)를 처음으로 [4 GiB 한도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.h#L48)와 비교한다. 예를 들어 서로 다른 전송 가능 파일 4,097개가 각 1 MiB라면 리플레이만으로 한도를 넘는다. 여유 공간이 충분하면 4 GiB 넘게 읽고 복사한 뒤 작업 폴더를 지우고, 공간이 부족하면 앞서 복사 오류로 중단될 수 있다.

원본이 실제로 있는 파일만 포함해 삭제·미지원 형식·누락·중복 경로를 제외한 크기를 먼저 합산한다. 복사 중에도 실제 누계를 제한한다. 한도 근처에서 몇 개는 누락된 목록과 모두 온전하지만 한도를 넘는 목록을 구분하고, 후자에서는 본문 복사가 시작되지 않는지 검증한다. 4 GiB 예시는 코드상 계산이며 대용량 파일을 생성하지 않았다.

<a name="y14"></a>

## Y14 · P2 · 측정 · 프로필 ZIP을 검증할 때 원본 외에 같은 내용의 사본 세 벌을 보관한다

[작업 폴더에 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1635)한 뒤 [무압축 ZIP](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1079)을 만들고, [같은 폴더 아래에 모두 풀어 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1801)한다. [기존 내보내기 백업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1875)과 새 파일 교체가 끝나야 [두 작업 사본을 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1928)한다. 용량 한도 안에서 성공하는 프로필도 내보낼 파일보다 훨씬 큰 임시 공간이 필요하다.

[start_export.cpp](probes/start_export.cpp#L53)에서 실제 교체 직전의 작업 파일 크기를 합산했다. 연습 파일이 없는 새 프로필은 ZIP 554,371바이트에 작업 폴더와 검증 폴더 각각 618,903바이트로 합계 1,792,177바이트였다. 같은 대상에 다시 내보내면 백업을 포함해 2,346,548바이트였다. 원본과 기존 대상 자체는 합산에서 제외했다. 이는 파일 길이의 합계로 실제 디스크 할당량은 파일 시스템에 따라 달라진다. ZIP 동기화가 끝나면 최초 작업 사본을 먼저 비우고 검증 후에는 검증용 사본을 해제한다. 기존 ZIP 복구 보장과 저용량 환경의 성공 여부를 함께 확인한다.

<a name="y15"></a>

## Y15 · P2 · 측정 · 최신 버전 DB도 앱 시작 전 검사에서 파일 크기의 최소 다섯 배를 읽는다

[필수 저장소 초기화](../../../src/AppDatabaseInitializer.h#L63)에서 기존 DB에 쓰기 로그가 없고 버전이 최신이어도 [격리 사본 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L749)를 거친다. 전체 파일을 [복사할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L427) 한 번, 사본을 열기 [전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L639)과 [후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L670)에 [두 파일을 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/SqliteRAII.h#L470)하면서 각각 두 번 분량을 읽는다. SQLite 자체 조회를 빼고도 파일 크기의 다섯 배를 읽고 한 배를 쓴다. 이관 대기로 연결을 계속 다시 여는 Y06과 별개로 정상 시작 한 번에도 드는 비용이다.

[start_export.cpp](probes/start_export.cpp#L26)에서 동일한 현행 스키마에 WAL이 없는 점수 DB의 사전 검사를 5번씩 실행했다. 파일 크기가 176,128바이트일 때 중앙값은 1.91ms, SQLite에 빈 페이지를 추가해 16,973,824바이트가 되면 66.24ms였다. 앱 전체 시간이나 물리 디스크 읽기량은 측정하지 않았다. 원본이 바뀌지 않았음을 보장할 수 있는 읽기 전용 경로를 검토한다. 변경 도중·미래 버전·WAL에 남은 변경을 구분하는 검사를 유지하고 실제 읽은 바이트와 임시 공간을 함께 비교한다.

<a name="y16"></a>

## Y16 · P3 · 코드 · 프로필 내보내기에서 허용한 ZIP이 문서 저장 단계의 크기 제한에 걸릴 수 있다

[내보내기 본문 한도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1774)는 4 GiB이고 [문서 저장 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L374)은 ZIP 파일 전체에 [1 MiB의 추가 여유](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.h#L49)만 둔다. [저장 창을 열기 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1443)에 [완성된 파일 크기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1961)를 비교한다. ZIP은 [무압축](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.cpp#L1080)이고 경로와 헤더 크기는 파일 수에 따라 커진다.

[Y04의 실제 ZIP](probes/start_export.cpp#L53)에서 7,228개 설정을 포함한 본문은 5,837,035바이트였고 ZIP은 7,977,527바이트였다. 차이 2,140,492바이트는 추가 여유보다 1,091,916바이트 크다. 이 구성을 유지한 채 리플레이를 더해 본문이 4 GiB에서 1 MiB 모자란 크기가 되면 기존 헤더만으로도 문서 한도를 43,340바이트 초과한다. 대용량 경계는 계산으로 확인했고 실제 문서 창은 열지 않았다. 파일 수와 압축 형식에 맞게 두 한도를 일치시키고, 최종 파일이 문서 저장과 다시 가져오기에서 모두 허용되는지 확인한다.

## 검증 범위와 제외한 후보

[재현 안내](probes/README.md)에 따라 macOS arm64의 기존 빌드 산출물과 합성 입력을 사용했다. 각 프로그램은 별도 임시 작업 폴더, 홈, 임시 경로에서 실행했다. 앱 화면과 실제 사용자 자료, 외부 서비스는 사용하지 않았다. 실행할 때는 저장소 루트에서 아래와 같이 관찰 대상을 지정한다. `start_export`에는 512 MiB, `start_capacity`에는 1 GiB 이상의 여유 공간이 필요하다. [공용 실행기](probes/run.py#L131)의 `--all`에도 두 항목이 포함된다.

```sh
review=docs/reviews/2027-01-01-project-wide/probes
python3 "$review/run.py" start_profiles start_export start_capacity
```

- Y01·Y02·Y05·Y06은 현행 점수 DB에 로컬 점수를 넣고 버전과 재구축 상태를 [기존 지연 이관 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/score_provenance_db_tests.cpp#L1877)에 맞췄다. 과거 배포판의 모든 테이블 구조를 복원하지는 않았다. 가져오기에는 [SQLite 사본을 담은 ZIP](probes/start_profiles.cpp#L81)을 사용했다. WAL 변경분이 빠질 수 있는 초기 단순 파일 읽기 결과는 제외했다.
- [실제 시작 시 결과 복구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L969)에서 복구 건수가 중복되는 경우는 [V01](replay.md)에 있다. [온라인 서비스 시작 실패](../../../src/ApplicationResultRecovery.cpp#L10)와 [리플레이 정리 실패](../../../src/ApplicationStartup.cpp#L81)가 앱 시작을 막지 않는 동작은 의도한 설계다. [이전 결과 생성 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultPersistenceModel.cpp#L370)는 [단위 시험](../../../tests/result_persistence_model_tests.cpp#L365) 외에 현재 앱에서 호출하는 경로를 찾지 못해 실행 비용을 집계하지 않았다.
- [JSON 버전 검사](../../../src/VersionedJson.cpp#L79)는 미래 버전과 음수, 정수가 아닌 값을 구분한다. Y10의 초기화는 이후 공용 상태를 해석할 때 발생한다. [내보내기 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileExportStaging.cpp#L1143)는 사용 중인 작업을 건너뛴다. Y12에서는 오래된 미사용 폴더만 측정했다.
- 일시적인 DB 잠금으로 인한 계정 변경과 설정·활성 계정 백업 복구 문제는 [R13~R15](records.md)에 있다. 시작 화면의 회전과 복구 안내는 [E14·E15](lifecycle.md), 문서 선택기 이후의 플랫폼별 실패는 [N23~N26](native.md)에 있어 여기서 다시 세지 않았다.
