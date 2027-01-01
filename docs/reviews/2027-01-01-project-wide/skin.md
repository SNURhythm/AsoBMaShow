# 스킨 설치·교체·선택·설정

[스킨 동작 사양](../../features/gameplay-skins.md)의 설치, 프로필·화면 방향별 설정과 선택한 스킨의 활성화를 살폈다. 렌더링과 리소스 디코딩은 [그래픽 검토](graphics.md)에 따로 정리했다.

[skin_lifecycle.cpp](probes/skin_lifecycle.cpp)는 임시 디렉터리에 새 프로필과 합성 Lua 헤더를 만들고, [앱 기본값](../../../src/skin/SkinStoragePaths.cpp#L62)대로 `liveSources=true`로 실행했다. 파일 선택기 응답은 합성했고 검증기·저장소·작업 서비스·수명주기·설정 컨트롤러·설정 저장기는 실제 구현을 사용했다. 화면의 버튼 배치는 코드로 확인했고, 버튼이 사용하는 상태와 실행 결과는 직접 측정했다. 그래픽 렌더링과 기기 터치 입력은 실행하지 않았다. K16·K17의 [비용 측정](probes/skin_projection.cpp), K18~K20의 [삭제·프로필·선곡 확인](probes/skin_gate.cpp)도 같은 데스크톱 빌드에 연결해 각각 별도의 임시 디렉터리에서 실행했다.

<a name="k01"></a>

## K01 · P2 · 재현 · 정상 스킨만 든 패키지는 설정 화면에서 삭제할 수 없다

[패키지 관리 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L445)은 사용 가능한 항목을 모두 제외한다. 정상 스킨 하나만 설치하면 [관리 화면의 삭제 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L1367)은 없다. 다른 삭제 버튼은 [현재 선택한 스킨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L1575)의 [상세 정보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L1642)에만 있다. 여기서 삭제를 확인하면 [모든 프로필의 선택 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L607)가 현재 프로필의 선택 때문에 거부한다. 안내대로 기본 스킨으로 바꾸면 상세 정보와 삭제 버튼이 함께 사라진다. 같은 패키지에 사용 불가 항목도 있는 경우에는 관리 목록에 버튼이 남는다.

재현 시 선택 전과 해제 후에는 상세 행과 관리 행이 모두 0개였다. 선택 중에는 상세 행만 1개였고 삭제 시 모든 프로필에서 선택을 해제하라는 오류가 나왔다. 관리 화면에 설치된 패키지를 사용 가능 여부와 무관하게 한 번씩 표시하고, 선택 해제 후에도 같은 위치에서 삭제하도록 한다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_skin_settings_tests.cpp#L1841)는 컨트롤러에 직접 삭제를 요청한다. 화면에서 삭제를 시작할 수 있는지도 정상 패키지, 혼합 패키지, 비활성 프로필이 사용 중인 패키지로 나누어 확인한다.

<a name="k02"></a>

## K02 · P2 · 재현 · 사용 불가 스킨의 재검사 버튼이 아무 검사도 시작하지 않는다

[관리 목록의 재검사 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L1398)은 처음부터 선택할 수 없는 스킨에도 표시된다. [컨트롤러](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L1157)는 콜백을 호출한 뒤 비동기 요청을 수락했다고 반환한다. [실제 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L1213)는 활성 프로필에서 이미 선택한 항목만 대기열에 넣는다. 처음 설치한 스킨이 검증에 실패하면 클릭해도 대기열에 들어가지 않고 진단도 갱신되지 않는다. [선택 목록 필터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L270) 때문에 선택 후 재시도할 수도 없다.

문법 오류가 있던 파일을 정상으로 고치고 재검사를 요청했다. 수락 값은 참이었지만 대기 중인 작업은 없었고 사용 불가 행이 1개 그대로였다. 전체 재탐색 후에는 0개였다. 미선택 항목을 활성화하지 않고 검사하는 경로를 마련하거나 관리 목록에서 해당 패키지 다시 읽기로 안내한다. 요청이 접수된 경우에만 수락을 반환한다. 미선택·다른 프로필에서만 선택·현재 선택의 세 경우에 검사 호출 수와 활성 선택 보존을 확인한다.

<a name="k03"></a>

## K03 · P2 · 재현 · 같은 이름의 패키지를 골랐다가 교체를 포기하면 스킨 설정이 잠긴다

[이름이 충돌하면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L519) 가져온 원본을 보관하고 `NameReady`로 전환한다. [동작 허용 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L456)은 다른 가져오기·재탐색·스킨 선택을 막고 이름 편집도 막는다. [취소 가능 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L220)는 재탐색뿐이다. [화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L1326)에는 교체 및 교체 확인만 있다. 설치를 거절하려면 예컨대 [설정 화면을 완전히 나갔다가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L384) 돌아와야 한다. [컨트롤러에서 이름을 바꾸는 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_skin_settings_tests.cpp#L639)와 실제 화면의 선택지가 다르다.

실제 충돌 시 일반 동작·이름 편집·취소가 모두 꺼지고 설치만 켜졌다. 교체를 거절하면 [기존 정리 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L994)를 통해 보관한 원본을 반환하고 즉시 다른 선택을 허용한다. 교체 확인 전후에 각각 취소해 설치본이 그대로이고 임시 파일 정리가 한 번만 실행되는지 검사한다.

<a name="k04"></a>

## K04 · P2 · 재현 · 선택 중인 패키지를 정상 교체해도 다음 곡에서 사용할 수 없다

[교체 전 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3023)는 저장된 각 설정을 새 패키지로 검증하지만, [교체 확정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3492)은 해당 패키지의 활성화 객체를 모두 제거한다. [설치 완료 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L674)는 그대로 대기 상태로 복귀한다. [전체 재탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L627)에서 하는 재활성화 예약이 빠졌다. [다음 곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L1356)은 선택된 항목을 여전히 요구한다.

정상 선택 후 Lua 주석만 추가해 같은 이름으로 교체했다. 설치 성공, 선택 유지, `presentationReady() == true`였으나 `acquireForNextChart()`가 `skin.lifecycle.activation_unavailable`을 반환했다. 별도로 재검사를 눌러야 다시 획득할 수 있었다. 교체 완료 시 해당 패키지의 현재 선택들만 다시 준비하고 끝나기 전에는 준비 완료로 표시하지 않는다. 같은 스킨을 여러 모드가 공유하는 경우, 설정이 달라지는 교체와 내용이 동일한 재설치를 함께 검사한다.

<a name="k05"></a>

## K05 · P2 · 재현 · 잘못 편집한 스킨을 다시 읽어도 이전 검증본이 유지됐다고 잘못 보고한다

[재탐색 중 오류 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3653)는 이전 항목을 그대로 유지하고 `skin_package_last_known_good_retained` 진단을 붙인다. [기존 참조도 복제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3790)한다. 하지만 [실제 앱의 파일 참조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinTreeSnapshotter.cpp#L1436)가 기억하는 것은 바뀐 파일과 같은 경로다. 이전 파일 내용이 보존되지 않는다.

선택한 Lua 파일을 편집하다가 `return {`만 남긴 상태에서 다시 읽었다. 성공으로 표시됐고 다음 곡의 스킨도 준비 완료로 반환했으나, 반환된 파일 참조를 그대로 동일한 검증기에 넣으면 실패했다. [기존 보존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_package_store_tests.cpp#L2610)는 사본을 유지하는 모드다. 직접 읽기 모드에서는 실패한 항목을 사용 불가로 표시하고 선택 자체는 보존한다. 재검사에 성공하기 전까지 이전 리비전으로 새 내용을 전달하지 않는지 확인한다.

<a name="k06"></a>

## K06 · P2 · 재현 · 같은 오류를 다시 읽을 때마다 진단 수가 두 배 이상으로 늘어 전체 재탐색을 막는다

K05와 같은 조건에서 [기본 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3663)는 이전 진단에 새 진단을 붙인다. [선택된 설정 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3741)는 그 결과를 이전 진단에 한 번 더 붙인다. [항목당 제한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L526)은 256개로, 하나라도 넘으면 [전체 목록 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L1341)가 실패한다.

한 프로필의 한 방향에서만 선택한 상태로 파일을 더 변경하지 않고 8회 재탐색했다. 저장된 진단은 4 → 12 → 28 → 60 → 124 → 252개로 늘었다. 7·8회째 모두 실패해 목록 세대가 9에 머물렀다. 새로 확인한 진단으로 교체하고 모드별 중복은 제거한다. 실패한 한 항목을 계속 둔 채 다른 패키지를 추가·변경해도 수십 회 연속 읽기가 가능한지 검증한다.

<a name="k07"></a>

## K07 · P2 · 재현 · 새로 가져온 잘못된 스킨의 오류 사유가 사라진다

[설치 시 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L2996)는 진단을 작업 결과로 옮기고 목록의 진단을 빈 배열로 만든다. 선택하지 않은 잘못된 항목은 그대로 설치된다. [성공 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L674)는 작업 결과의 진단을 버리고 [관리 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L1389)은 목록의 진단만 보여 준다. [재탐색 시의 저장 방식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3676)과 다르다.

문법 오류만 있는 Lua 파일 한 개를 새 폴더로 가져왔다. 설치는 성공했고 사용 불가 행의 진단은 0개였다. 항목별 검증 진단을 목록에 보관하고 모든 항목이 사용 불가인 경우 완료 메시지도 구분한다. 정상과 실패 항목이 섞인 패키지에서도 실패한 항목의 사유만 해당 행에 나오는지 확인한다.

<a name="k08"></a>

## K08 · P2 · 재현 · 재탐색 진단 하나가 이후 정상적인 스킨 진단 이력의 저장까지 막는다

[재탐색 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L609)은 항목 식별 정보 없이 [이력에 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L319)한다. [파일 저장 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L659)는 이력의 모든 행에 항목·리비전·설정 해시가 있어야 하므로 한 건이 빠져도 전체 교체를 거부한다. [이력 작업자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDiagnosticHistory.cpp#L48)는 반환값을 무시하고 완료 처리한다.

유효한 항목의 합성 진단 하나를 넣고 이력과 목록의 저장이 끝나자 메모리와 디스크가 각 1건이었다. Skins 루트에 `readme.txt`를 놓고 재탐색해 [폴더 밖 파일 진단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3580)을 만들었다. 같은 항목에 정상 진단을 추가하고 두 번의 쓰기 완료를 기다려도 메모리는 3건, 디스크는 첫 1건이었다. 전역 진단과 항목별 진단의 필수 값을 구분하고 저장 오류를 보고한다. 재시작 후 전역·항목별 이력을 모두 확인한다.

<a name="k09"></a>

## K09 · P3 · 재현 · 패키지 저장 과정에서 스킨 제작자가 정한 설정 순서가 바뀐다

[목록 유효성 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L460)는 중복을 확인하기 위해 [항목 배열 자체를 정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L442)한다. [화면의 그룹 구성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L403)은 제작자가 선언한 순서를 그대로 쓰도록 설계됐으나 저장 단계에서 이미 바뀌었다. Lua의 한 그룹에 서로 다른 옵션을 가리키는 `Z, A`를 지정하자 설치 직후 컨트롤러의 순서는 `A, Z`였다.

중복 여부는 별도 집합으로 검사하고, 선언 순서가 중요한 그룹과 파일 선택지는 기존 배열을 유지한다. 최초 설치와 재시작 후 항목 순서를 원본과 비교한다.

<a name="k10"></a>

## K10 · P3 · 재현 · 화면을 돌렸다가 돌아오면 바뀌지 않은 스킨 설정을 다시 저장한다

[방향 변경](../../../src/scene/SceneManager.cpp#L73)은 [활성 프로필 변경 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L1165)를 호출해 모든 선택을 다시 검사한다. [검사 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L690) 후 값이 같아도 [프로필 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L4122)을 요청하고 [저장기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSettingsPersistenceCoordinator.cpp#L226)가 설정 전체를 기록한다.

가로에만 스킨 하나를 선택하고 세로→가로로 전환했다. 전후 설정은 같았고 실제 `AppSettingsStore::Save` 호출 수가 1회 늘었다. 스킨 선택 여러 개가 있으면 순차적으로 각 항목을 처리한다. 유효한 활성화가 이미 존재하는지 먼저 확인하고, 재검사가 필요해도 설정이 그대로라면 활성화만 갱신한다. 실제 설정 보정이 필요한 경우만 파일을 저장하는지 검증한다.

<a name="k11"></a>

## K11 · P1 · 재현 · 패키지 하나를 삭제하다 중단하면 다른 패키지까지 다음 시작에서 열 수 없다

모든 플랫폼의 [기본 저장 방식](../../../src/skin/SkinStoragePaths.cpp#L62)은 설치한 폴더를 직접 읽고 [별도 리비전 사본을 만들지 않는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinTreeSnapshotter.cpp#L1487). 반면 [삭제 도중 재시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L2459) 시 이전·다음 목록에 포함된 각 항목에 대해 [비공개 리비전 사본을 요구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L2397)한다. 다른 스킨이 한 개라도 남으면 그 항목은 양쪽 목록에 모두 있어 양쪽 모두 거부된다. [앱 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L340)는 복구 성공을 전제로 하므로 다른 스킨의 사용과 재탐색도 막힌다.

[재현 코드](probes/skin_lifecycle.cpp#L212)에서 정상 패키지와 사용 불가 항목이 섞인 별도 패키지를 설치했다. 관리 목록에서 지울 수 있는 두 번째 패키지를 삭제하면서 [보관 위치로 이동한 직후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L4553) 폴더와 목록, 저널을 임시 경로에 복제했다. 원래 작업은 성공했다. 복제본에서 새 저장소를 두 번 초기화했으나 모두 `skin_package_removal_recovery_incomplete`였고 저널은 계속 남았다. 강제 종료 없이 동일 시점의 파일 상태를 복제한 실험이다.

직접 읽기 방식의 복구는 실제 설치 폴더와 작업 중 보관한 자료로 각 세대를 확인한다. 마지막 패키지 삭제와 다른 패키지가 남은 경우, 이동 전후 및 목록 교체 전후의 중단을 나누어 복구와 재시도 성공을 검증한다.

<a name="k12"></a>

## K12 · P1 · 재현 · 같은 스킨의 257번째 설정 조합부터 프로필 저장과 재검사가 반복되어 시작이 대기 상태에 머문다

[활성화 승인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L4073)은 새 설정 해시를 누적한다. 사용하지 않는 예전 값도 남는다. 프로필 저장이 성공한 뒤 [목록의 개수 제한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L524) 256개를 넘으면 [비동기 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L1152)이 거부된다. [저장소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L4245)는 이를 원본 변경으로 간주해 [재검사 요청](../../../src/skin/SkinCommitCoordinator.cpp#L333)을 남긴다. [다음 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L1267)가 같은 값을 다시 저장하고 같은 한도에 걸린다. [시작 버튼](../../../src/scene/IntroScene.cpp#L148)과 [대기 해제 조건](../../../src/scene/IntroScene.cpp#L213)은 스킨 준비 완료를 요구한다.

[실험](probes/skin_lifecycle.cpp#L235)에서 같은 스킨의 X 오프셋을 바꾸며 기본값 포함 256개 조합을 만들었다. 300으로 한 번 더 바꾸자 프로필에는 300이 반영됐지만 목록은 256개, 활성화 실패, 준비 미완료였다. 실제 설정 저장 6회를 확인한 시점에 관찰을 끊었다. 이어서 저장된 설정과 목록으로 [서비스를 새로 생성](probes/skin_lifecycle.cpp#L255)해도 입력 없이 추가 저장이 4회 있었고 그동안 준비 완료는 0회였다. 시작 화면 자체는 실행하지 않았다.

현재 선택된 설정을 보존하면서 오래된 미사용 해시를 제한 안에서 교체한다. 저장 전 목록에 반영할 수 있는지 확인하고 영구적인 용량 오류는 재시도 가능한 세대 변경과 구분한다. 255·256·257개 조합, 여러 모드 공유, 재시작에서 저장 횟수와 준비 완료를 검증한다.

<a name="k13"></a>

## K13 · P2 · 재현 · 스킨 오프셋을 편집하다 기기를 돌리면 입력이 사라진다

[화면 전환 직전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L198) 입력을 종료하면 [오프셋 입력 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L820)가 비동기 검사를 제출한다. [방향 전환 순서](../../../src/scene/SceneManager.cpp#L63)상 결과를 꺼내 저장하기 전에 [컨트롤러를 다시 연결](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L209)한다. [기존 작업 중단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L1006)이 검사 결과 수신을 취소한다. 이미 저장이 시작된 단계는 이 취소에 해당하지 않는다.

[재현](probes/skin_lifecycle.cpp#L139)에서 가로 오프셋을 84로 설정한 직후 두 방향 변경 콜백을 실행했다. 변경 요청은 수락됐지만 다시 가로로 돌아왔을 때 저장값은 0이었다. 회전 없이 같은 요청을 완료한 대조군은 84였다. 같은 프로필의 방향만 바뀔 때에는 이전 방향에서 제출한 편집을 그 방향의 저장까지 진행하고, 다른 사용자로 전환하는 경우와 구분한다.

<a name="k14"></a>

## K14 · P2 · 재현 · 설정 저장에 실패하면 실제 값만 복구되고 설정 화면은 시도했던 값을 유지한다

[프로필 저장기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSettingsPersistenceCoordinator.cpp#L597)는 저장 전에 세대를 올리고 새 값을 공개한다. [쓰기 실패 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSettingsPersistenceCoordinator.cpp#L236) 값은 복구하지만 세대는 유지한다. [컨트롤러 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L254)가 대기 중에 한 번 갱신됐으면 복구된 값을 다시 읽어도 행을 재구성하지 않는다. [오류 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L775)도 이 캐시를 무효화하지 않는다.

[저장 실패 주입](probes/skin_lifecycle.cpp#L150)으로 확대율 1을 2로 바꾼 뒤 쓰기를 잠시 보류하고 한 번 갱신했다. 실패 후 오류 메시지가 나타난 시점의 실제 프로필은 1, 화면용 행은 2였다. [실패한 세대를 재사용하지 않는 규칙](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/profile_settings_persistence_tests.cpp#L506)은 유지하고 실패를 받으면 화면용 값을 무효화하거나 복구에도 별도 세대를 부여한다. 선택·위치·표시 조건에서 저장 직전 화면 갱신 유무를 나눠 확인한다.

<a name="k15"></a>

## K15 · P3 · 재현 · 패키지를 교체·삭제한 뒤에도 다음 앱 시작까지 기존 파일이 남는다

[교체 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3502)와 [삭제 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L4577)는 이전 폴더를 다른 위치로 옮기고 작업을 끝낸다. [실제 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L1978)는 [저널 없는 다음 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L2610)에서 수행한다. 직접 읽기 모드의 [별도 정리 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L4636)도 그대로 반환한다.

[작은 합성 파일](probes/skin_lifecycle.cpp#L230)에서 교체 한 번과 삭제 한 번을 끝낸 뒤 보관 폴더의 파일 크기 합계가 354바이트였고, 저장소를 다시 초기화한 뒤 비었다. 큰 패키지일수록 교체·삭제 직후 기대한 용량을 바로 확보하기 어렵다. 디스크 블록 할당량은 측정하지 않았다. 저널 정리가 확정된 뒤 백그라운드 정리를 예약하고 실패한 경우만 다음 시작에서 재시도한다.

<a name="k16"></a>

## K16 · P2 · 측정 · 다른 설정 탭을 열어도 매 프레임 스킨 목록 전체를 문자열로 만든다

[설정 화면 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L252)이 [스킨 탭이 열렸는지 검사하기 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L283)에 매번 레이아웃 비교용 문자열을 만든다. [컨트롤러의 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.h#L69)는 [다른 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L476)에서 사용된다. 실제 [레이아웃 키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L588)는 모든 스킨의 항목 선언과 진단 이력을 다시 쓴다. [이력도 매번](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L299) [잠금 안에서 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDiagnosticHistory.cpp#L131)한다.

[합성 목록](probes/skin_projection.cpp#L9)에서 항목마다 선택지 3개인 옵션 16개를 두고 캐시가 채워진 상태로 바뀌지 않은 목록의 키 생성과 비교를 21회씩 측정했다. 이 Mac의 기존 데스크톱 빌드에서 10개는 12,281바이트와 중앙값 0.028ms, 100개는 122,892바이트와 0.269ms, 500개는 616,092바이트와 1.436ms였다. 화면 렌더링과 이력 복사는 뺀 시간이다. 스킨 화면과 미리보기가 닫혀 있으면 레이아웃 계산을 건너뛰고, 열려 있을 때도 목록·표시 방향·설정·진단 이력 세대가 바뀐 부분만 갱신한다. 대기 중에는 정적 선언 재생성이 0회인지, 상태나 설정이 변하면 해당 행이 갱신되는지 확인한다.

<a name="k17"></a>

## K17 · P3 · 측정 · 카테고리마다 설정 하나를 찾기 위해 전체 선언을 반복해서 읽는다

[상세 화면 구성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L847) 때 [각 카테고리 항목](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L408)마다 [옵션·파일·오프셋 전체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L377)를 순회한다. 선언 수와 항목 수가 함께 두 배가 되면 비교 횟수는 네 배다.

[합성 데이터](probes/skin_projection.cpp#L38)에서 옵션 하나당 서로 다른 항목 하나, 카테고리마다 항목 16개를 두었다. 목록 구성 21회 중앙값은 옵션 32개에서 0.0033ms, 128개에서 0.0373ms, 256개에서 0.1420ms였다. 개별 목록의 절대 시간은 짧다. 이름별 마지막 선언을 세 종류의 순서대로 한 번씩 덮어쓰는 조회표를 만들면 종전 우선순위를 유지하면서 반복 순회를 줄일 수 있다. 중복 이름, 미분류 항목과 K09의 선언 순서를 함께 확인한다.

<a name="k18"></a>

## K18 · P1 · 코드 · 패키지 삭제 중 블루투스 출력 전환을 감지하면 설정 화면이 멈출 수 있다

선택하지 않은 패키지를 삭제하면 [모든 프로필을 확인한 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L624) 삭제가 끝날 때까지 프로필 변경을 막는 잠금을 [컨트롤러가 보유](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L640)한다. 파일 작업이 끝나도 화면에서 [삭제 결과를 꺼내야](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L725) 잠금이 풀린다. 그 전에 화면 스레드가 [설정 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L1589)을 호출하면 [잠금이 없어질 때까지 동기 대기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSettingsPersistenceCoordinator.cpp#L819)하므로 다음 화면 갱신이 진행되지 않는다.

[진행 창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L377)이 [터치·키 입력](../../../src/view/BlockingOverlayView.h#L11)을 막으므로 삭제 중 사용자가 직접 다른 설정을 바꾸는 경우는 제외했다. 그러나 [설정 화면 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L242)에서는 진행 창과 무관하게 스킨 컨트롤러보다 먼저 오디오 출력을 확인한다. 보정과 타이밍 편집이 진행 중이지 않고 1초 주기의 [모바일 출력 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L328) 시점에 [블루투스 사용 여부가 바뀌면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.cpp#L406) [전체 설정을 동기 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L1537)한다. 삭제가 1초 이상 걸릴 필요는 없다. 이전 갱신에서 잠금을 잡은 뒤 이번 갱신에서 출력 변경을 감지하는 순서가 조건이다.

[잠금 실험](probes/skin_gate.cpp#L72)에서 같은 작업자의 후속 정리까지 완료된 뒤 화면 상태는 여전히 삭제 중이었다. 합성 프로필에서 [블루투스 사용으로 전환](probes/skin_gate.cpp#L88)된 것을 확인했다. 실험이 멈추지 않도록 별도 스레드에서 실제 설정 저장을 호출했다. 250ms 동안 대기했고 화면을 한 번 갱신하자 2초 제한 안에 성공했다. 250ms는 실험의 관찰 구간이다. 기기에서 블루투스를 전환하거나 화면을 실제로 멈추지는 않았다. 삭제 작업자가 확정·취소 시 잠금을 반환하도록 바꾸거나 저장 요청을 비동기로 넘긴다. 삭제 도중과 작업 완료 직후에 각각 출력을 바꿔서 화면 갱신과 저장이 모두 끝나는지 검증한다.

<a name="k19"></a>

## K19 · P3 · 재현 · 취소한 스킨 작업의 전체 프로필 사본을 계속 보관한다

[재탐색 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L1019)나 [화면 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L1010)은 프로필 조회를 취소하고 요청 번호를 버린다. [저장기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSettingsPersistenceCoordinator.cpp#L742)는 처리 중인 번호에만 취소 표시를 한다. [작업 완료 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSettingsPersistenceCoordinator.cpp#L369) 취소 결과도 결과표에 넣고, 이미 완료된 요청은 취소 시에도 모든 프로필·방향별 사본이 그대로 남는다. [결과를 꺼내야](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSettingsPersistenceCoordinator.cpp#L730) 지워지지만 이 두 경로는 더 이상 조회하지 않는다.

[합성 실험](probes/skin_gate.cpp#L104)에서는 작업자의 다음 응답을 먼저 받아 앞 요청의 완료를 확인했다. 앞 요청을 취소한 직후 다시 조회하니 20건 모두 전체 사본을 돌려줬다. 실험은 이 조회로 사본을 회수했다. 완료 결과까지 포기하는 별도 함수를 두고, 취소가 작업 전·진행 중·완료 후인 경우마다 관찰자가 없는 요청의 보관 건수가 0으로 돌아오는지 확인한다. [기존 취소 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/profile_settings_persistence_tests.cpp#L576)는 두 번째 요청만 확인한다.

<a name="k20"></a>

## K20 · P2 · 재현 · JSON 선곡 스킨은 검사에 통과하고도 선택과 관리 목록 양쪽에서 사라진다

[검증기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinValidator.cpp#L185)는 알려진 화면 종류와 유효한 설정이면 사용 가능하다고 판정한다. 하지만 [선곡 화면](../../../src/skin/beatoraja/MusicSelectSkinSession.cpp#L430)은 Lua만 지원하고, [선택 후보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L270)도 같은 조건을 적용한다. [관리 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L445)은 검증을 통과한 항목을 전부 제외한다.

[합성 JSON 헤더](probes/skin_gate.cpp#L35)에 `type=5`를 지정하고 비교용으로 문법이 잘못된 Lua 파일을 다른 패키지에 넣었다. 두 행 중 JSON만 사용 가능으로 분류됐고 관리 목록에는 잘못된 Lua만 남았고 선곡 후보는 0개였다. 사용 불가 패키지를 지운 뒤에도 목록 데이터에는 JSON이 남는다. 지원 대상 조합을 검증기와 선택기에서 공유하고, 지원하지 않는 형식에는 사유와 관리 수단을 제공한다. JSON·Lua의 선곡 및 플레이 조합별로 검사 결과와 실제 선택 가능 여부를 대조한다.

<a name="k21"></a>

## K21 · P3 · 코드 · 설정 한 건을 반영하는 데 전체 스킨 목록을 복제하고 같은 JSON을 두 번 만든다

[활성화 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L4064) 때 검증한 설정 조합이 이미 있는지 확인하기 전에 전체 목록을 복사한다. 새 조합이면 [상태 잠금을 보유한 채](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L4233) [비동기 저장을 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L1374)하는데, 요청을 받는 함수가 [먼저 전체 목록을 인코딩](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L1151)해 크기만 확인한다. [인코딩 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L540)는 복사본을 다시 정렬·검사하고 JSON을 만든다. [저장 작업자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L1080)가 [같은 인코딩을 반복](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageCatalog.cpp#L996)한다.

기존 조합이면 읽기 전용 목록에서 확인한 뒤 사본을 만들지 않고, 새 조합이면 검증한 바이트를 쓰기 작업에 넘긴다. 바뀐 조합의 저장이 겹칠 때 최신 세대만 공개되는지 검증하고, 기존 조합 선택과 신규 설정 변경에서 전체 인코딩이 각각 0회와 1회인지 센다. K16의 화면 갱신과 달리 이 비용은 활성화를 저장할 때 발생한다.

<a name="k22"></a>

## K22 · P2 · 코드 · 선택한 사운드 폴더 경로를 수정하지 않고 입력을 끝내도 다시 열 때 쓸 정보가 지워진다

[모바일 폴더 선택기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L358)는 선택한 경로와 함께 iOS 북마크 또는 Android 폴더 URI를 반환한다. [선택 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L234)는 두 값을 함께 저장한다. 그런데 경로 입력란을 눌렀다가 그대로 나와도 [입력 종료 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1211)가 등록된 콜백을 부른다. [경로 입력 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L1197)은 값이 같은 경우에도 북마크를 비우고 [변경을 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L934)한다.

재실행 후 [선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L332)과 [결정 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/DecideSkin.cpp#L168)에서 폴더를 다시 여는 데 필요한 북마크 처리나 URI 등록을 건너뛴다. 이 절차가 필요한 폴더의 소리는 기본 소리로 대체될 수 있다. 경로가 실제로 바뀐 경우에만 기존 참조를 비운다. 합성 경로와 참조를 저장한 뒤 무변경 종료·직접 경로 변경·선택기 재지정에서 재시작 후 값이 각각 유지·삭제·교체되는지 확인한다.

<a name="k23"></a>

## K23 · P2 · 재현 · 설치를 확정하기 전에 앱이 종료되면 임시 폴더가 새 스킨으로 등록된다

[압축 파일과 폴더의 임시 저장 위치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L1255)는 실제 설치 루트 바로 아래이고 [이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L1089)은 `import-1` 등이다. [준비가 끝난 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L659) 모든 프로필을 확인하고 설치 단계에 들어가야 [최초 저널](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3282)을 쓴다. 그 사이에 앱이 종료되면 [저널이 없는 시작 시의 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L1952)가 이 폴더를 식별하지 못한다. 이후 [재탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3560)은 일반 설치 폴더로 읽는다.

[합성 실험](probes/pkg_recovery.cpp#L44)에서 정상 Lua 파일이 든 `Pack`을 [작업 서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageOperationService.cpp#L658)로 준비했다. 저널이 생기기 전 설치 폴더와 비공개 목록의 사본을 만들었다. [정상 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageOperationService.cpp#L1162)를 수행한 원래 경로에서는 임시 폴더가 사라졌다. 사본에서 재시작 직후에는 항목이 0개였으나 재탐색 후 `import-1`이 사용 가능한 항목으로 등록됐고 두 번째 재시작에도 남았다. K11의 삭제 복구와 달리 설치 저널이 생기기 전의 문제다.

준비 시작 시점부터 앱이 만든 임시 폴더를 별도로 추적하고, 정상 설치로 확정될 때까지 재탐색에서 제외한다. 같은 형식의 이름을 사용자가 직접 만든 폴더와 구별해야 한다. 준비 도중, 프로필 확인 중, 확정 직후 각각 재시작해서 확정한 패키지만 선택 목록에 나타나는지 확인한다.

<a name="k24"></a>

## K24 · P3 · 재현 · 압축 파일 검사가 첫 파일부터 100%이고 폴더 복사는 시작하기 전에 마지막 진행률이 나온다

[압축 파일 목록을 읽을 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L1033) 지금까지 합산한 크기를 완료량과 전체량에 똑같이 넣는다. [압축 해제 중](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L2470)에는 마지막 바이트까지 보고한 뒤에야 [완료한 파일 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L2505)를 올린다. 폴더 가져오기는 [최초 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L3173)에만 진행률 콜백을 전달한다. 이후 [실제 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L3189) 및 [복사본 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L3202)에는 갱신이 없다. [작업 서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageOperationService.cpp#L646)가 마지막 값을 보관하고 [설정 창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L432)은 그 값으로 [퍼센트와 파일 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsPresentation.cpp#L625)를 표시한다.

[같은 세 파일을 ZIP과 폴더로 준비한 실험](probes/pkg_import.cpp#L57)에서 화면용 문구를 기록했다. ZIP 검사는 40바이트, 49바이트, 1MiB에서 모두 100%였고 복사 단계의 마지막 값은 100%에 파일 2개였다. 폴더에서는 첫 파일을 쓰기 전에 이미 4회의 진행률 보고가 모두 끝났고 마지막 값은 검증 100%였다. 갱신 주기에 따라 중간 문구는 화면에 보이지 않을 수 있다. 아직 총량을 모르면 읽은 파일 수만 표시하고, 각 단계에서 마지막 파일을 마친 뒤 완료를 보고한다. 폴더 복사와 복사본 검증 중에도 갱신되는지 확인한다.

<a name="k25"></a>

## K25 · P3 · 재현 · 설치할 폴더명과 임시 폴더명이 우연히 같으면 자기 자신을 기존 패키지로 오인한다

가령 첫 번째 가져오기에서 폴더 이름이 `import-1`이면 [자동으로 정한 설치 이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L516)과 [임시 폴더 이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L1089)이 같다. [설치 직전의 이름 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3085)는 설치 루트 아래의 모든 폴더를 비교한다. 방금 같은 작업이 만든 폴더도 포함하므로 [기존 이름과 충돌했다고 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3115)한다. K23과 달리 중단이나 이전 실행의 잔여물이 없어도 발생한다.

[실험](probes/pkg_recovery.cpp#L61)에서는 앞 작업을 정상 정리한 뒤 두 번째 임시 이름과 같은 `import-2` 폴더를 선택했다. 기존 패키지 수는 0개였고 첫 시도는 `skin_package_collision`으로 실패했다. 같은 폴더와 같은 설치 조건으로 재시도하자 임시 이름만 `import-3`으로 바뀌고 설치에 성공했다. 임시 이름을 정할 때 설치 대상 이름을 건너뛰고, 실제 동명 패키지가 있을 때의 교체 확인은 그대로 유지한다. 첫 시도 성공과 실제 충돌 거부를 함께 확인한다.

<a name="k26"></a>

## K26 · P3 · 측정 · 압축 파일 복사를 끝낸 뒤 같은 바이트를 처음부터 다시 읽어 비교 기준을 만든다

[원본을 임시 파일로 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L313)한 뒤 [압축 해제 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L3046)과 [해제 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L3085) 각각 [임시 파일 전체를 64KiB씩 읽는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L486). [합성 ZIP 실험](probes/pkg_import.cpp#L14)에서 원본 크기는 1,048,985바이트였다. 복사 콜백 17회와 별도로 비교용 읽기 콜백이 34회였다. 분할 크기와 파일 길이 기준으로 비교에만 2,097,970바이트를 읽었다. 압축 목록과 실제 해제에 필요한 읽기, 물리 디스크 접근량은 이 수치에 넣지 않았다.

최초 복사 시 쓰기에 성공한 버퍼로 비교 기준을 함께 계산하고, 해제 뒤의 독립적인 사본 검사와 원본 변경 판정은 유지한다. 동일한 파일에서 비교용 재읽기가 17회로 줄고 [단계별 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_archive_importer_tests.cpp#L1492)와 최종 설치 내용이 유지되는지 확인한다.

<a name="k27"></a>

## K27 · P3 · 코드 · 폴더 가져오기는 설치를 준비하는 동안 원본과 사본을 각각 두 번씩 읽는다

[직접 읽기 방식](../../../src/skin/SkinStoragePaths.cpp#L62)에서 [원본 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L3173)는 [파일 전체를 읽어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinTreeSnapshotter.cpp#L1654) 내용 식별값을 만든다. [복사 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L2731)가 원본을 다시 읽고, [복사본을 되감아](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L2769) 각 파일의 내용을 대조한다. 이어 [복사본 전체를 다시 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L3202)한다. 마지막 검사 결과가 설치 기준이고 처음 구한 원본 식별값은 이 경로에서 사용하지 않는다. [항목 목록 작성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinArchiveImporter.cpp#L2849)도 원본과 사본에서 두 번 수행한다.

원본의 필수 사전 검사를 유지하면서 내용 읽기는 복사와 합치고, 최종 사본 검사 때 파일별 대조와 목록 작성을 함께 한다. 직접 읽기 방식과 사본 방식 각각에서 작은 파일이 많은 폴더와 단일 대용량 파일의 논리적 읽기량을 비교한다. [폴더와 ZIP에서 준비한 내용의 동일성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_archive_importer_tests.cpp#L551), 복사 중 취소, 준비 완료 후 원본 변경 시 설치 내용 보존도 확인한다.

<a name="k28"></a>

## K28 · P3 · 코드 · 진행률을 보내지 않는 작업도 매번 진행률 저장소를 할당한다

[작업을 제출할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageOperationService.cpp#L463) 작업 종류와 무관하게 [잠금과 진행률 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageOperationService.cpp#L81)을 담은 공유 객체와 이를 감싸는 객체를 새로 만든다. [삭제·활성화 준비·정리·프로필 대조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageOperationService.cpp#L704)는 진행률 콜백 없이 호출한다. 특히 [스킨 설정을 검증할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L959)는 갱신되지 않을 진행률을 표시 대상으로 지정하고 [매 화면 갱신에서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L737) 잠금을 잡고 읽는다. 값은 [최초 파일 검사 상태](../../../src/skin/package/SkinPackageTypes.h#L72)에 머문다.

실제로 진행률을 보내는 요청에만 저장소를 만들고, 나머지는 단계별 상태 문구만 표시한다. 옵션 변경을 반복할 때 미사용 진행률 객체의 할당과 조회가 사라지고 압축 파일·폴더·재탐색은 [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_package_operation_service_tests.cpp#L306)처럼 여전히 독립적으로 진행률을 전달하는지 확인한다.

## 제외한 후보

- [정상 ZIP 복사 중 취소](probes/pkg_import.cpp#L86)는 취소 상태로 끝나고 준비본을 반환하지 않았다. 같은 입력으로 정상 준비한 ZIP과 폴더 모두 준비본을 해제하자 임시 폴더가 없어졌다. [작업 서비스에서 준비본 정리](probes/pkg_recovery.cpp#L57)도 성공했다. 이 결과를 K23의 중단 후 재시작과 구분한다.
- 정적 분석기의 [오류 번호 읽기 경고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinTreeSnapshotter.cpp#L893)를 검토했다. 속성 비교만 실패해도 오류 번호를 읽고, 열었던 파일을 닫은 뒤에 읽어서 이전 값이나 다른 오류가 들어갈 여지가 있다. 다만 [세 플랫폼 기본값](../../../src/skin/SkinStoragePaths.cpp#L62)은 모두 설치 폴더 직접 읽기라 [스냅숏 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinTreeSnapshotter.cpp#L1617) 및 [배포](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinTreeSnapshotter.cpp#L1487)에서 이 경로를 우회한다. 사본 방식에서도 [준비 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinTreeSnapshotter.cpp#L1843), [설치 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3443), [재탐색 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L3844) 진단은 고정 문구다. 잘못된 오류 번호가 사용자에게 보인 근거가 없어 확정 건수에서 뺐다.
- 화면 배치와 판정 표시 조건이 [설정 해시](../../../src/skin/SkinProfileSettings.cpp#L161)에 없더라도 [다음 곡에 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L1407)할 때 현재 프로필 값으로 반영한다. 이들 값만 바꾼 뒤 해시가 같다는 이유로 활성화 실패에 포함하지 않았다.
- 다른 방향의 저장값이 없을 때 [설정 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L1487)가 기본값을 쓰는 경우는 [화면에 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L562)되어 있다.

## 추가 확인

- [설치·교체 도중 재시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/package/SkinPackageStore.cpp#L2717)도 K11과 같은 검증 함수를 사용한다. 실제 중단 시점의 파일 상태를 복제한 경우는 삭제뿐이다. 설치·교체는 기존 목록 유무와 [저널 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_package_store_tests.cpp#L924)에 따른 선택을 따로 확인해야 한다.
- 기기별 실험은 하지 않았다. K13은 회전 콜백 순서, K18은 출력 전환 시 설정 분기와 저장 대기, K22는 입력 종료에서 저장까지의 소스 경로를 확인했다. 기기 회전 시 키보드 동작, 실제 오디오 경로 변경 주기와 외부 폴더 재접근은 미확인이다.
