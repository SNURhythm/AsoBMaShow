# 스킨이 열리지 않을 때도 예전 리플레이를 보는 방법

이 범위에서 **저장된 점수나 리플레이를 새 규칙으로 바꿀 이유는 없다.** [리플레이 데이터](../../../../src/ReplayData.h#L111)는 채보 난수, 레인 배치, 판정과 입력 표본을 담는다. 사용 당시의 스킨 패키지와 추첨 결과까지 담지는 않는다. [스킨 세션 생성](../../../../src/scene/play/GameplaySkinSessionFactory.cpp#L82)은 기본 스킨을 고른 경우와 선택한 스킨이 실패한 경우를 구별한다. [영상 내보내기](../../../../src/scene/play/ReplayVideoGameplayPreflight.cpp#L536)도 후자면 준비를 중단할 수 있다. 여기서 실패한 것은 현재 화면 구성이다.

**제안**은 스킨 오류를 알린 뒤 ‘이번만 기본 스킨으로 보기’ 또는 ‘기본 스킨으로 다시 내보내기’를 제공하는 것이다. [기존 선택 유지 원칙](../../../features/gameplay-skins.md#L63)에 따라 현재 작업에만 적용하고 선택, 옵션, 원본 리플레이, 점수와 IR 자료는 그대로 둔다. 별도로 검증한 재생 가능 데이터만 사용한다. 과거 판정 규칙에 맞는 재생 여부와 원본 무결성 검사는 유지하며, 감상이나 영상 제작 결과를 새 공식 기록으로 제출하지 않는다.

회귀 검증에서는 같은 합성 리플레이를 기본 스킨과 선택 스킨으로 열어 [판정별 횟수](../../../../tests/replay_playfield_presentation_tests.cpp#L833), [게이지 하한](../../../../tests/replay_playfield_presentation_tests.cpp#L938), [레인 커버 이벤트 순서](../../../../tests/replay_playfield_presentation_tests.cpp#L1185), 최종 점수와 콤보를 비교한다. 코스는 스테이지별로 확인한다. [스킨 전환 애니메이션에 따라 영상 길이가 달라질 수 있어](../../../../src/scene/play/ReplayVideoGameplayPreflight.cpp#L330) 같은 곡 시각을 기준으로 삼는다. 당시의 배경·폰트·추첨 순서가 남지 않았다면 과거 화면을 그대로 복원할 수 없다.

## 패키지를 복구한 다음 설정을 읽는다

### [K11](../skin.md#k11) 삭제 중단과 설치·교체 중단

현재 [기본 저장소](../../../../src/skin/SkinStoragePaths.cpp#L62)는 `Documents/Skins`의 설치본을 직접 읽는다. 평소 시작할 때는 [목록과 경로로 참조를 되살리지만](../../../../src/skin/package/SkinPackageStore.cpp#L2296), 중단 복구 때는 [목록의 모든 항목에 비공개 사본을 요구](../../../../src/skin/package/SkinPackageStore.cpp#L2397)한다. 다른 패키지 하나만 남아도 이전·이후 목록이 둘 다 탈락한 것은 [삭제 중간 상태를 복제한 실험](../probes/skin_lifecycle.cpp#L212)에서 확인됐다. [설치·교체의 새 세대 판정](../../../../src/skin/package/SkinPackageStore.cpp#L2717)도 이 검사와 별도의 `newRevisionValid` 조건을 사용한다. 설치·교체 중단은 코드만 검토했고 같은 상태를 복제해 보지는 않았다.

다음 순서로 복구하면 예전 자료에 없는 표식을 새 필수값으로 요구하지 않아도 된다.

1. [목록과 진단 파일](../../../../src/skin/package/SkinPackageCatalog.cpp#L44), [저널](../../../../src/skin/package/SkinPackageStore.cpp#L55)은 모두 `schemaVersion=1`이다. [삭제](../../../../src/skin/package/SkinPackageStore.cpp#L2049)와 [설치·교체](../../../../src/skin/package/SkinPackageStore.cpp#L1999) 저널에는 저장 방식 필드가 없다. 기존 저장소의 방식과 작업 경로, 실제 보관본을 대조한다. 사본이 없다는 사실만으로 직접 읽기라고 판단할 수 없다. 다음 버전부터 저장 방식을 명시하더라도 버전 1 저널을 계속 읽는다. [버전 자체가 없거나 모르는 파일](../../../../src/skin/package/SkinPackageMetadata.h#L19)은 원문과 복구 후보를 보관하고 진단한다.
2. 먼저 기존 저널의 `operationId`, 패키지 키, 작업 경로와 [목록 원문 해시 및 두 세대 번호](../../../../src/skin/package/SkinPackageStore.cpp#L2366)를 대조한다. 정렬 변경이나 진단 정리로 목록을 다시 인코딩하는 작업은 복구 이후로 미룬다. 삭제 대상은 [설치 위치 또는 이동한 폴더](../../../../src/skin/package/SkinPackageStore.cpp#L2440)와 `oldTreeDigest`를 확인한다. 직접 읽기에서는 작업 대상의 일치하는 실제 설치·준비·보관본을, 사본 방식에서는 검증된 리비전을 근거로 쓴다. 작업 밖의 직접 읽기 항목은 변경하지 않고, 활성화 전까지 재검증을 미룰 수 있다.
3. 삭제 전 목록과 원본을 복구할 수 있으면 [기존 세대 선택 기준](../../../../src/skin/package/SkinPackageStore.cpp#L2465)을 따른다. 이미 새 목록이 확정되고 폴더가 사라졌다면 삭제 완료 상태를 유지한다. 두 세대 모두 확인할 수 없으면 임의로 초기화하지 않는다. 선택한 세대의 경로·목록·참조가 일치하고 정리까지 성공한 뒤에만 저널을 지운다. [K15](../skin.md#k15)의 즉시 정리도 이 시점 이후로 한정한다.

[삭제 전후 세대 테스트](../../../../tests/skin_package_store_tests.cpp#L1142)와 [설치 테스트](../../../../tests/skin_package_store_tests.cpp#L924)를 직접 읽기와 사본 방식 각각에 적용한다. 마지막 패키지와 다른 패키지가 남는 경우, 이동·목록 공개 전후, 복구 중 재중단을 나눠 두 번 재시작한 결과를 비교한다. 저널이 없고 새 목록도 없을 때만 [기존 `_runtime/catalog/catalog.json` 승계](../../../../src/skin/package/SkinPackageStore.cpp#L2575)를 유지한다. [이전 전체 리비전을 복사하지 않는 조건](../../../../tests/skin_package_store_tests.cpp#L1904)도 그대로 둔다.

### [K23](../skin.md#k23) 저널 이전의 준비 폴더

현재는 [설치 루트에 임시 폴더를 먼저 만들고](../../../../src/skin/package/SkinArchiveImporter.cpp#L1251) [실제 설치 때 저널을 쓴다](../../../../src/skin/package/SkinPackageStore.cpp#L3282). 기존 `import-1`은 사용자가 만든 정상 패키지일 수도, 앱이 남긴 준비본일 수도 있다. 폴더 이름이나 목록 등재 여부만으로 둘을 구별할 수 없다.

새 준비 작업은 비공개 저장소에 작업 번호와 예정 경로를 먼저 기록하고, 폴더를 확보한 뒤 실제 폴더의 식별 정보와 준비 상태를 기록한다. 설치 저널로 인계가 끝날 때까지 두 기록을 연결한다. 확인된 준비본만 재탐색에서 제외하고, 작업의 소유가 불명확하거나 이미 등록·선택된 자료는 보존한다. [K25](../skin.md#k25)는 새 임시 이름을 정할 때만 설치 대상과 충돌을 피하면 된다. [기존 합성 사례](../probes/pkg_recovery.cpp#L44)에 같은 이름 형식의 수동 설치본을 함께 두고 준비 중·인계 중·설치 직후에 각각 재시작한다. 기존 설치본의 경로와 선택이 유지돼야 한다.

## 프로필의 선택과 패키지 목록을 구분한다

현재 앱 설정은 [버전 8](../../../../src/AppSettingsStore.h#L20)이다. [예전 단일 화면 설정](../../../../src/AppSettingsStore.cpp#L1526)은 `presentations` 블록이 없을 때 세로 스킨에도 물려준다. [`selectedSkinEntries`가 있으면](../../../../src/AppSettingsStore.cpp#L350) 빈 맵도 명시적 선택 해제로 존중한다. 없으면 `selectedGameplayEntries`를 읽고, [옛 7키 선택](../../../../src/skin/SkinProfileSettings.cpp#L241)은 활성화한 경우에만 대상 0으로 옮긴다. [설정 버전 4 예제](../../../../tests/app_settings_store_tests.cpp#L1036)와 [모드별 독립 저장](../../../../tests/app_settings_store_tests.cpp#L943)을 대조군으로 삼는다.

[패키지명과 상대 경로](../../../../src/AppSettingsStore.cpp#L202)가 항목을 식별한다. [`ASOBMSKIN-CONFIG-V1`](../../../../src/skin/SkinProfileSettings.cpp#L161)은 이름별 `options`, `filePaths`, `offsets`로 계산한다. 뷰포트와 FAST/SLOW·밀리초 조건은 이 해시 밖에 있다. [실행 전에 프로필에서 읽는 값](../../../../src/skin/GameplaySkinLifecycle.cpp#L1407)까지 별도로 대조한다. [K09](../skin.md#k09)에서는 [화면의 선택 번호를 실제 파일명으로 변환](../../../../src/scene/SettingsSceneSkins.cpp#L751)한 뒤 저장하므로 순서 복원에 따른 설정 이관은 필요 없다. 이미 정렬된 목록에서 제작자의 선언 순서는 역산할 수 없다.

### [K12](../skin.md#k12) 프로필에만 저장된 257번째 조합

[항목별 한도 256개](../../../../src/skin/package/SkinPackageCatalog.cpp#L524)를 넘는 경우 [프로필 저장](../../../../src/skin/package/SkinPackageStore.cpp#L4122)이 먼저 끝나고 [목록 등록 실패](../../../../src/skin/package/SkinPackageStore.cpp#L4245)가 원본 변경으로 처리된다. [다음 곡을 열려면](../../../../src/skin/package/SkinPackageStore.cpp#L4294) 해당 설정 해시가 목록에도 있어야 한다. [재시작 실험](../probes/skin_lifecycle.cpp#L235)에서 남은 자료는 256개짜리 정상 목록과 이미 X=300인 프로필이다.

제안하는 복구 기준은 저장된 프로필의 실제 선택이다. 모든 프로필의 가로·세로 모드별 설정, 현재 사용 중인 세션과 승인 대기 중인 조합을 확인한다. 누락된 선택은 현재 패키지에서 다시 검증해 목록에 넣고, 참조 없는 해시만 교체한다. [`validatedConfigurationDigests`](../../../../src/skin/package/SkinPackageCatalog.cpp#L390)는 [정렬해 저장](../../../../src/skin/package/SkinPackageCatalog.cpp#L442)하므로 첫 원소가 가장 오래됐다고 볼 수 없다. 프로필이 이미 맞으면 중복 저장하지 않는다. 신규 편집은 저장 전에 목록 용량을 확인한다. 참조 중인 값만으로 한도를 넘으면 새 변경을 보류하고, 별도 한도 확장 없이 기존 값을 밀어내거나 자동 재시도하지 않는다. 255·256·257개와 다중 프로필을 나눠 이전 값 보존, 재시작 후 준비 완료, 같은 값의 반복 저장 0회를 검증한다.

### [K04](../skin.md#k04) 교체와 [K05](../skin.md#k05) 직접 편집

현재 [교체 전 검사](../../../../src/skin/package/SkinPackageStore.cpp#L3023)는 선택한 항목이 사라지면 교체를 거부하지만 [확정 시 기존 활성화를 지운다](../../../../src/skin/package/SkinPackageStore.cpp#L3492). 단순 교체 후 다음 곡을 열 수 없는 현상은 재현됐다. 자동 재활성화를 도입할 때는 기존 옵션의 손실에 주의한다. [선언과 대조한 값으로 설정을 교체](../../../../src/skin/package/SkinPackageStore.cpp#L3999)하는 경로에서 [변경된 옵션의 기본값이나 허용된 오프셋만](../../../../src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L1343) 남을 수 있다.

* 교체 시 원래 선택과 새로 검증한 설정을 프로필·방향·모드별로 비교한다. 같은 값이면 해당 항목만 다시 준비하고 완료 후 사용 가능으로 표시한다. 값이 달라지면 교체 전에 기존 리비전별 설정을 비공개 사본으로 남기고 새 값은 별도로 적용한다. 새 선언에 없는 항목을 임의로 다른 옵션과 연결하지 않는다. 주석만 고친 버전과 특정 선택지를 제거한 버전을 각각 설치하고, 이전 패키지를 다시 제공했을 때 설정이 돌아오는지 확인한다.
* 직접 편집은 [옛 참조가 같은 경로를 유지](../../../../src/skin/package/SkinTreeSnapshotter.cpp#L1436)한다. 손상되면 선택은 두고 검증 전까지 활성화를 막는다. 검증 가능한 사본이 남은 방식은 [기존 정상본 유지 테스트](../../../../tests/skin_package_store_tests.cpp#L2610)처럼 처리한다. 덮어쓴 파일은 해시나 설정 사본으로 복원할 수 없다.
* [K20](../skin.md#k20)의 JSON 선곡은 [세션 자체가 Lua만 지원](../../../../src/skin/beatoraja/MusicSelectSkinSession.cpp#L430)한다. 미지원 사유와 관리 행을 보여 주고 기존 설치본은 보존한다. [K22](../skin.md#k22)의 폴더 참조는 [무변경 입력 종료 때 지우는 동작](../../../../src/scene/SettingsSceneSkins.cpp#L1197)만 고친다. 이미 잃은 모바일 북마크·URI는 경로 문자열만으로 재구성할 수 없다.

### [K08](../skin.md#k08) 진단 이력의 저장 형식

[재탐색 진단](../../../../src/skin/GameplaySkinLifecycle.cpp#L609)에는 항목 식별 정보가 없다. [버전 1 이력](../../../../src/skin/package/SkinPackageCatalog.cpp#L659)은 모든 행에 항목과 두 해시를 요구하고, [작업자](../../../../src/skin/beatoraja/SkinDiagnosticHistory.cpp#L48)는 쓰기 실패도 완료로 처리한다. 기존 `diagnostic-history.json`은 항목별로 계속 읽고 쓴다. 제안은 전역 이력을 별도 비공개 파일에 분리해 항목 식별자를 꾸며 내지 않는 것이다. [기존 건수 제한](../../../../tests/skin_diagnostic_history_tests.cpp#L112)과 [재시작 테스트](../../../../tests/skin_diagnostic_history_tests.cpp#L186)에 두 종류의 교차 저장과 한쪽 쓰기 실패를 추가한다. 이미 저장되지 않은 과거 진단은 복원할 수 없다. [K06](../skin.md#k06)·[K07](../skin.md#k07)의 현재 검사 사유는 목록의 기존 진단 배열로 처리할 수 있다.

## 스킨 옵션과 실제로 고른 파일

### [W04](../skin-formats.md#w04) Random과 코스 영상

현재 [LR2](../../../../src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L168)와 [JSON](../../../../src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L1360)은 `-1`을 저장하지만 첫 선택지로 실행한다. [Lua](../../../../src/skin/beatoraja/LuaSkinTableDecoder.cpp#L5905)는 저장값과 실행값을 구분한다. [코스 영상 준비](../../../../src/scene/play/ReplayVideoGameplayPreflight.cpp#L585)는 스테이지별 스킨 타이밍과 [실제로 뽑힌 값](../../../../src/skin/beatoraja/BeatorajaSkinConfiguration.h#L25)을 보관해 [영상 생성 때 다시 전달](../../../../src/ReplayVideoExporter.cpp#L3854)한다. 이 정보는 해당 내보내기 작업까지만 유효하다.

제안은 세 형식 모두 프로필과 해시에 옵션 `-1`, 파일 `Random`을 남기고 실행값만 따로 정하는 것이다. 이름·선언 위치·파일 패턴과 후보를 대조해 [LR2의 조건부 포함 파일과 본체](../../../../src/skin/beatoraja/Lr2SkinCsvParser.h#L53), [JSON의 스크립트 재해석](../../../../src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L319), 코스 준비와 출력에 같은 결과를 쓴다. 선택한 분기의 자원도 정상 검증한다. 사전 검사 이후 고정한 파일이 없어지면 해당 영상 작업을 다시 준비한다. 중간에 새 파일을 뽑아 출력을 이어 가지 않는다. 과거 첫 선택지가 필요하면 저장값을 바꾸지 않고 그 세션에서만 해당 항목을 지정할 수 있다. 채보와 레인 배치의 난수를 여기에 쓰지 않는다. [920·921 합성 예제](../probes/compat_choices.cpp#L31)로 각각 1초·2초가 선택되는지와 [Lua 대조군](../../../../tests/lua_skin_table_decoder_tests.cpp#L1087)처럼 재사용 전후 프로필 값과 설정 해시가 같은지 본다.

### [W05](../skin-formats.md#w05)·[W06](../skin-formats.md#w06) 파일 이름과 경로

* [JSON은 기존 파일명과 기본값을 그대로 받아](../../../../src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L1385) 빈 선택 목록과 함께 보낼 수 있다. [화면은 저장값이 후보에 없으면 첫 항목을 표시](../../../../src/scene/SettingsSceneSkins.cpp#L722)한다. 실제 파일명 일치를 우선하고, 확장자를 뺀 기본값은 후보가 유일할 때만 실행용 이름으로 연결한다. [LR2의 과거 기본값 재해석](../../../../src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L428)을 참고하되 같은 문자열을 사용자가 직접 저장했는지는 구분할 수 없다. 후보가 없거나 여러 개면 기존 값을 표시하고 재선택 전까지 원문을 유지한다. [목록의 파일 선택지 한도](../../../../src/skin/package/SkinPackageCatalog.cpp#L478)도 지켜야 한다. 파일 256개에 Random을 추가하면 목록 한도를 넘는다. 이때는 후보를 화면에서 별도로 조회해 전체 패키지의 등록 실패를 피한다.
* `art/bg-*.bmp`와 `bg-red.bmp`는 `art/bg-red.bmp`로 연결한다. [후보 경로 생성](../../../../src/skin/beatoraja/LuaSkinTableDecoder.cpp#L798), [Lua 조회](../../../../src/skin/beatoraja/LuaSkinHostModules.cpp#L388), [이미지](../../../../src/skin/beatoraja/SkinResourceCatalog.cpp#L224), [영상](../../../../src/skin/beatoraja/SkinMovieCatalog.cpp#L125)에서 같은 규칙을 사용한다. 폴더 패턴 뒤의 경로는 남긴다. [경로 해석만으로는 파일 존재를 확인할 수 없으므로](../../../../src/skin/beatoraja/LuaSkinFileSystem.cpp#L1012) 실제 디렉터리 목록과 대조한다. 기존 중복 접두사 경로만 실제로 존재한다면 패키지 안의 검증된 기존 경로를 계속 허용하고, 두 파일이 다르면 자동으로 다른 파일을 선택하지 않는다. [중복 선언](../../../../tests/lua_skin_table_decoder_tests.cpp#L895)과 [상대 경로 규칙](../../../../tests/lua_skin_table_decoder_tests.cpp#L1209)도 유지한다.
* 명시적 파일 설정이 없는 [F06](../graphics.md#f06)·[F10](../graphics.md#f10)은 별도 경로다. [후보 접미사 비교](../../../../src/skin/beatoraja/SkinResourceCatalog.cpp#L190)만 대소문자를 맞추고 실제 파일명은 보존한다. 새로 읽게 된 선택 자원 때문에 필수 노트를 불러오지 못하는 일이 없도록 세션 한도 안에서 필수 자원을 우선한다. [이미지 준비](../../../../src/skin/beatoraja/PlaySkinSession.cpp#L777)와 [영상 준비](../../../../src/skin/beatoraja/PlaySkinSession.cpp#L818)가 같은 소스 ID에 대해 하나의 경로를 공유하게 한다. 기존 실행값 구조는 선언된 옵션과 파일만 보관하므로 임의 소스 경로까지 영상 준비와 출력에서 맞추려면 작업 안에 별도로 보관해야 한다. [혼합 파일 실험](../probes/gfx_movies.cpp#L76)처럼 PNG와 MP4를 함께 둘 때, 지원되는 정상 자원이라면 한 종류만 준비돼야 한다.

### [F04](../graphics.md#f04) 글꼴 한도와 캐시

[TTF 원본 비용](../../../../src/skin/beatoraja/SkinResourceCatalog.cpp#L825)이 [캐시 적중](../../../../src/skin/beatoraja/SkinResourceCatalog.cpp#L1185) 시 빠진다. 한 글꼴을 아홉 스타일로 쓴 [합성 사례](../probes/gfx_fonts.cpp#L151)는 처음에 실패하고 재시도 때만 열렸다. 같은 원본의 바이트를 공유하고 한 세션에서 한 번만 계산하되, 각 스타일의 아틀라스와 작업량은 계속 개별 계산한다. 별도로 복제한 바이트는 복제한 만큼 한도에 포함한다. [현재 한도](../../../../src/skin/beatoraja/SkinResourceCatalog.h#L47) 전후에 최초·반복·캐시 삭제 후 결과가 같아야 한다. [비트맵 글꼴 테스트](../../../../tests/skin_resource_catalog_tests.cpp#L3615)가 대조군이다. [F03](../graphics.md#f03)의 바뀐 파일을 옛 캐시로 덮거나 [F05](../graphics.md#f05)의 손상된 필수 이미지를 허용할 필요는 없다.

## 외부 스크립트의 분기와 화면 좌표

[W01](../skin-formats.md#w01)의 연습 시계에서 [`time()`이 반환하는 곡 시각](../../../../src/skin/beatoraja/PlaySkinStateBridge.cpp#L2188)과 [타이머가 쓰는 장면 시각](../../../../src/scene/play/PlayfieldVisualState.h#L605)이 섞인다. [경과 시간](../../../../src/skin/beatoraja/LuaSkinHostModules.cpp#L739)은 타이머 시작과 같은 시계로 계산한다. 기존 스크립트가 직접 호출하는 `time()`까지 바꾸면 수동 배속 보정과 겹칠 수 있다. 기존 호출의 반환 기준을 유지하고 장면 시각을 별도 함수로 제공하는 방법이 있다. 이미 직접 보정하는 스킨의 존재 여부는 확인되지 않았다. [연습 200% 테스트](../../../../tests/play_skin_state_bridge_tests.cpp#L3427)에 [Lua 호출 실험](../probes/compat_bridge.cpp#L95)을 더해 곡 시각 8초, 장면 시작 6초, 키 입력 7초일 때 플레이 경과 4초와 키 경과 0.5초를 함께 확인한다. 꺼진 타이머의 [경과 시간 반환값 −1](../../../../tests/lua_skin_host_modules_tests.cpp#L2195)과 시각 0을 구분한다.

[스킨의 초기 실행](../../../../src/skin/beatoraja/PlaySkinSession.cpp#L696)이나 이후 콜백은 [`main_state.option`](../../../../src/skin/beatoraja/LuaSkinHostModules.cpp#L598)으로 상태를 읽어 분기할 수 있다. 다음은 실제로 값이 고정돼 있던 조건들이다. 같은 스크립트가 기존과 다른 분기를 실행할 수 있다. 실제로 배포된 스킨에서 이 때문에 오류가 났는지는 확인되지 않았다. 오류를 그대로 유지하는 공통 모드를 추가할 근거는 없다.

| 항목 | 현재 동작과 바꿀 범위 | 확인할 조합 |
| --- | --- | --- |
| [W07](../skin-formats.md#w07) | [32·33은 수동으로 고정](../../../../src/skin/beatoraja/PlaySkinStateBridge.cpp#L1851)돼 있다. 플레이 장면의 [자동 연주 표시](../../../../src/scene/play/GamePlayScene.cpp#L6985)를 읽되 재생 조건 82·84와 독립적으로 처리한다. | 일반·자동 연주 및 각각의 리플레이에서 32·33은 서로 반대다. [결과 화면](../../../../src/skin/beatoraja/ResultSkinStateBridge.cpp#L486)은 기존대로 둘 다 거짓이다. |
| [W10](../skin-formats.md#w10) | [2241·2242·2246이 빠진 상태](../../../../src/skin/beatoraja/PlaySkinStateBridge.cpp#L2145)다. [결과 화면의 대응](../../../../src/skin/beatoraja/ResultSkinStateBridge.cpp#L493)대로 PGreat·Great·Kpoor 횟수만 읽는다. | [기존 미구현 조건 검사](../../../../tests/play_skin_state_bridge_tests.cpp#L986)를 첫 발생 전·후와 재시작으로 나눠 −2246도 함께 확인한다. |
| [W11](../skin-formats.md#w11) | [이름과 번호](../../../../src/skin/beatoraja/GameplaySkinBuiltinCatalog.cpp#L498)는 이미 연결돼 있다. [1008의 기본 거짓](../../../../src/skin/beatoraja/PlaySkinStateBridge.cpp#L2172)을 전달된 표 이름 유무로 바꾼다. | 폴더와 난이도표에서 같은 곡을 열어 문자열과 조건을 비교한다. 과거 재생에 표 정보가 없으면 현재 소속을 추정해 넣지 않는다. |

[W12](../skin-formats.md#w12)는 LR2의 [유형 16·17](../../../../src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L397)에서 [기존 번호 변환](../../../../src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L1274)을 일괄 교체하면 특히 문제가 된다. 예를 들어 48키에서 11은 현재 두 번째 플레이어 첫 건반이다. 번호 규약은 실물 패키지로 확인되지 않았다. 명시적 확장 표식이 없는 파일은 기존 번호를 유지하고, 겹치지 않는 번호 규약이 확인되면 [노트 그림](../../../../src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L1297)과 [좌표](../../../../src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L1395)에 같은 변환을 적용한다. 26·52개 위치와 7·14키의 기존 스크래치를 검증한다. 입력 바인딩과 기록된 레인 번호는 그대로 둔다.

[W02](../skin-formats.md#w02)의 구간 경계는 하한 포함 규칙을 그대로 적용하는 반올림 수정이다. [G01](../play.md#g01)은 [현재 입력 전달 순서](../../../../src/main.cpp#L1571)만 고친다. [저장된 터치 표본](../../../../src/scene/play/ReplayVideoGameplayPreflight.cpp#L533)은 다시 정렬하지 않는다. [G03](../play.md#g03)·[G04](../play.md#g04)·[G07](../play.md#g07)은 노트를 그릴 시점·개수·위치에 한정한다. [투영 실험](../probes/proj_scroll.cpp#L61)처럼 판정선 전후를 확인하고, [배속 미지정 시 픽셀을 받는 경로](../../../../src/skin/beatoraja/Skin2DRenderer.cpp#L2854)는 유효한 배속 0과 구분한다.
