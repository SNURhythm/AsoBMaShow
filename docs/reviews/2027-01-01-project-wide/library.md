# 선곡 대기열과 저장 공간 화면

<a name="l01"></a>

## L01 · P2 · 측정 · 스킨 선택기의 폴더 상태 큐가 매 항목마다 남은 객체를 모두 옮긴다

[선택기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L777)는 폴더·검색·명령 등 대상 행을 모아 [작업 큐](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectFolderStatusLoader.cpp#L138)에 보낸다. 이 큐는 뮤텍스 안에서 벡터의 맨 앞을 삭제한다. 4천 행이면 총 7,998,000번의 이동 대입이 필요하다. 같은 잠금을 결과 회수·선택 우선순위 변경도 사용한다. 새 목록에서 기존 결과를 유지할 때도 각 ID마다 선형 탐색한다(39–50행).

[scale.cpp](probes/scale.cpp)로 DB 처리를 비운 실제 로더를 실행했다. 객체 크기는 이 빌드에서 1,816바이트다. 250/500/1천/2천/4천 행을 끝내는 시간의 첫 실행 중앙값은 4.14/6.92/16.49/63.96/398.80ms였다. 백그라운드 완료 시간이며 UI가 그 시간 동안 계속 멈춘다는 뜻은 아니다. 덱 또는 읽기 위치를 두고, ID 멤버십을 집합으로 조회한다. 선택 변경·취소·재시도 시 중복 처리 여부도 확인한다.

<a name="l02"></a>

## L02 · P2 · 코드 · 크기 측정 중 검토를 열면 나머지 곡의 크기가 계속 미확인으로 남는다

[화면 진입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L378)에서 전체 곡 측정을 시작한다. 완료 전에 일부를 골라 검토할 수 있다. [선택 검토](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L399)는 미처리 ID 집합을 지우고 [기존 작업의 결과 큐까지 폐기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageInventoryTask.cpp#L19)한다. 검토 자체는 크기를 갱신하지 않고 [완료 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L623)도 미처리 목록을 비운다. 검토를 취소하거나 선택을 바꿔도 나머지 자동 측정은 재개되지 않는다. 수동 갱신이나 앱을 백그라운드로 보냈다가 복귀하면 재측정할 수 있다. 중단 시 아직 결과가 없는 ID를 보존하고 검토 종료 후 남은 항목만 이어서 측정한다.

<a name="l03"></a>

## L03 · P3 · 재현 · 검토 예외가 이미 측정한 크기를 오류로 덮어쓴다

[정상 검토](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageInventoryTask.cpp#L58)는 측정 근거를 덮어쓰지 않도록 분리돼 있다. 예외와 스레드 시작 실패 분기에서는 모드를 구분하지 않고 빈 측정값을 실어 보낸다. [storageui.cpp](probes/storageui.cpp)에서 정상적인 크기 측정 없이 검토 작업만 시작해 예외를 주입하자 `TakeMeasurements`가 크기 미상의 한 행을 반환했다. [화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L617)이 이를 이전 크기 위에 대입하고, 검토 실패 이유는 따로 제시하지 않는다. 검토 오류와 측정 오류를 독립적으로 보고하고, 성공한 기존 측정값을 유지한다.

<a name="l04"></a>

## L04 · P2 · 측정 · 접힌 보관 파일 한 줄의 체크 표시도 전체 곡 목록을 복제한다

[선택·검색 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L426)과 [측정 결과 수신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L630)마다 [RefreshRows](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L457)가 모든 곡을 재정렬한 뒤 값으로 [SetGroups](../../../src/library/GroupedChartListModel.cpp#L23)에 전달한다. [Rebuild](../../../src/library/GroupedChartListModel.cpp#L44)가 다시 각 곡을 복사하고 [보관 파일 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/StorageArchiveList.cpp#L7)을 만든다. 결과 수신 간격 하한은 [100ms](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageInventoryTask.cpp#L96)다.

[storageui.cpp](probes/storageui.cpp)로 한 보관 파일 아래 1천/5천/1만 곡을 두고 첫 곡의 선택을 바꿨다. 출력은 헤더 한 줄이다. 정렬과 실제 렌더링은 빼고 목록 복사·재구성만 5회 중앙값 0.51/3.46/26.19ms였다. 이 빌드에서 곡 객체 하나는 동적 문자열을 제외하고도 824바이트다. 바뀐 선택 수와 집계만 갱신하고 정렬 키·목록·검색이 바뀔 때에만 행 인덱스를 재구성한다.

<a name="l05"></a>

## L05 · P3 · 코드 · 보관 파일 안의 곡 수에 비례해 같은 파일 여부를 UI 스레드에서 반복 확인한다

[그룹 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L345)가 곡마다 가상 경로를 분해한다. 곧이어 [RequestFor](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L315)가 절대 경로의 보관 파일이면 같은 경로를 두 번 더 검사하고, [측정 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L390)에서도 이를 되풀이한다. [splitVirtualPath](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L8779)는 일반 로컬 ZIP·TAR 경계에서 파일 시스템에 질의한다. 상위 파일이 하나라도 곡 수에 비례하는 일이다. 경로와 분류를 한 번만 정하고 [측정기의 경계 캐시](../../../src/storage/StorageArchiveMeasurement.cpp#L25)처럼 같은 배치에서 판별을 공유한다. 쓰기 직전의 원본 재검사는 유지한다.

백그라운드에서도 [그룹별 측정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageMeasurement.cpp#L53)이 경계 판별 뒤 매번 [캐시 키 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L10203)을 요청한다. 이 함수는 [원본 크기와 수정 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L492)을 다시 얻는다. 그룹을 보관 파일별로 합치기 전에 발생하는 비용이라 내부 색인만 공유해도 이 메타데이터 조회는 남는다.
