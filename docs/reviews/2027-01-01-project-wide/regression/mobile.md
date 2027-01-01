# Android 생명주기·파일 이동·등록

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg73"></a>
## RG73 · Android에서 종료 이벤트를 처리한 뒤 최대 1초를 더 기다린다

**P2 · 회귀 · 정적**

백그라운드 전환과 두 종료 신호를 한 차례에 소비해 종료·렌더링 중단 플래그가 모두 켜진다. 오디오와 대기 작업이 없으면 종료 검사보다 앞선 대기 분기가 빈 큐를 다시 기다린다. 이전 상한 16ms가 1,000ms로 늘어 SDL의 종료 대기 시간과 같아졌다. 실제 크래시나 기록 유실을 관측하지 않았다.

**수정과 검사**  중단 상태로 대기하기 전에 종료 요청을 확인한다. 중단·종료 두 신호를 미리 넣고 모두 소비한 경우와 대기 중에 종료가 도착한 경우를 함께 검사한다.

[SDLApplicationRuntime.cpp L259](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/platform/SDLApplicationRuntime.cpp#L259) · [ApplicationEventQueue.cpp L278](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/platform/ApplicationEventQueue.cpp#L278) · [main.cpp L1622](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/main.cpp#L1622) · [main.cpp L1765](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/main.cpp#L1765)

<a id="rg74"></a>
## RG74 · Android 폴더 이동 중 일시정지한 뒤에도 새 원본 삭제 요청을 보낸다

**P2 · 회귀 · 모의**

복사 검증 뒤 추가된 개별 파일 조회가 반환되기 직전에 상태를 바꿨다. 진행·정지·취소 순으로 모의 공급자의 삭제 요청은 1·1·0회였다. 정지 시 같은 세대의 진행 허가는 거짓이지만 조회 뒤에는 취소만 검사한다. 첫 조회 취소 시에는 삭제 시도 표시가 먼저 켜져 복사본이 남을 수도 있다. 실제 파일 삭제나 유실은 확인하지 않았다.

**수정과 검사**  마지막 공급자 조회 뒤 세대와 진행 허가를 다시 확인한다. 정지했다면 잠금을 풀고 재개 시 원본·사본을 재검증한다. 실제 삭제 요청 직전에만 시도 표시를 남긴다. 진행·정지·취소·조회 오류를 각각 검사한다.

[SafChartFolderSource.java L71](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/SafChartFolderSource.java#L71) · [ChartFolderImport.java L253](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/ChartFolderImport.java#L253) · [ChartImportCopyControl.java L46](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/ChartImportCopyControl.java#L46) · [ChartFolderImport.java L164](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/ChartFolderImport.java#L164)

재현 코드　[saf_pause.py](probes/saf_pause.py) · [관측값](probes/observations.md#saf-pause)

<a id="rg75"></a>
## RG75 · Android에서 Documents 위치가 바뀌면 사용 중인 폴더 권한을 반환할 수 있다

**P2 · 회귀 · 정적**

외장 Documents A에서 같은 폴더를 라이브러리와 사운드 세트에 쓴 뒤 라이브러리만 해제한다. 권한 반환 후보는 앱 공통 저장소에 남는다. 다음 실행에서 이미 초기화한 내부 Documents B로 전환되면 현재 B의 참조만 확인해 권한을 반환할 수 있다. A로 돌아오면 다시 선택해야 한다. 파일 자체가 삭제되지는 않는다.

**수정과 검사**  권한 후보와 참조를 소유 루트에 연결한다. 다른 루트를 확인할 수 없으면 반환을 보류하고 재등록 시 영속 후보도 취소한다. A→B→A 재기동과 최종 참조를 해제한 경우를 확인한다.

[AsoBMaShowActivity.java L3390](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3390) · [AndroidNatives.cpp L1927](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/AndroidNatives.cpp#L1927) · [AndroidNatives.cpp L1950](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/AndroidNatives.cpp#L1950) · [StorageApplicationIntegration.cpp L175](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/storage/StorageApplicationIntegration.cpp#L175) · [ChartLibraryPlatform.cpp L180](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryPlatform.cpp#L180)

<a id="rg76"></a>
## RG76 · 폴더 추가가 대기 중일 때 등록을 지우면 채보만 다시 색인된다

**P2 · 회귀 · 정적**

Android 전체 파일 접근 빌드에서 다른 작업이 진행 중일 때 SAF 폴더 B를 등록하고 스캔 전 등록을 해제한다. 이미 등록했다는 플래그 때문에 대기 작업은 등록을 건너뛰면서 옛 경로를 검색한다. 이전에는 등록도 재생성되는 문제가 있었다. 지금은 설정에 없는 채보가 남고 뒤이어 접근 권한까지 반환될 수 있다. 제한 빌드의 폴더 복사는 제외된다.

**수정과 검사**  시작 직전 등록 경로·북마크와 등록 세대를 확인해 철회한 요청을 폐기한다. 스캔 중 해제도 순서를 맞추거나 확정 전에 다시 확인한다. 재등록과 별도 상위 등록은 유지한다.

[ChartLibraryPlatform.cpp L147](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryPlatform.cpp#L147) · [ChartLibraryPlatform.cpp L287](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryPlatform.cpp#L287) · [ChartLibraryOperations.cpp L214](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryOperations.cpp#L214) · [ChartLibraryOperations.cpp L332](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryOperations.cpp#L332) · [AndroidTreeAccess.h L95](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/AndroidTreeAccess.h#L95)
