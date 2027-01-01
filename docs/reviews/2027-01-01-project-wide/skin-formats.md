# 스킨 형식과 플레이 상태 전달

합성 데이터만 사용했다. [플레이 상태 실험](probes/compat_bridge.cpp)은 임시 폴더에 만든 Lua 파일을 실제 런타임으로 불러와 플레이 상태를 연결한다. 이 문서의 실험은 기존 데스크톱 `main` 오브젝트에 각각 독립 실행 파일로 연결했다. 화면을 출력하거나 점수 판정을 실행하지 않았다. 시간 측정은 각 실험을 새 임시 폴더에서 5회 독립 실행한 뒤 다섯 중앙값의 중앙값을 썼다.

<a name="w01"></a>

## W01 · P2 · 재현 · 연습에서 Lua 타이머의 경과 시간이 멈추거나 실제보다 길어진다

[연습 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7125)와 [스킨 애니메이션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinSession.cpp#L1079)은 [장면 시작과 연습 배속을 반영한 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.h#L605)을 쓴다. [플레이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L3552)와 [키 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L3471) 타이머의 시작값도 이 기준이다. 반면 Lua의 [경과 시간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinHostModules.cpp#L746)은 [현재 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinHostModules.cpp#L703)으로 [보정 전의 곡 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L2188)을 읽고 여기서 시작값을 뺀다. 같은 타이머를 쓰는 Lua 표시와 스킨 애니메이션이 어긋난다.

기존 [연습 연주](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/play_skin_state_bridge_tests.cpp#L3427)와 [메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/play_skin_state_bridge_tests.cpp#L3477) 테스트의 시계 조건에서 [Lua 콜백](probes/compat_bridge.cpp#L37)을 실행했다. 이전 곡 시각이 180초에 멈춰 있을 때 [메뉴 진입 후](probes/compat_bridge.cpp#L84) 0·250·2,000ms에서 `timer_elapsed_ms(900)`은 모두 180,000이었다. 연습 배속 200%, 장면 시작 6초, 키 입력 7초, 현재 8초인 [연주 프레임](probes/compat_bridge.cpp#L95)에서 스킨 시각은 1초였다. 플레이와 키 타이머의 시작값은 각각 −3초와 0.5초여서 경과 시간은 4,000ms와 500ms여야 한다. Lua는 각각 11,000ms와 7,500ms를 반환했다.

Lua의 `time()`과 경과 시간 계산에도 같은 스킨 시계를 사용한다. 메뉴 진입·복귀, 시작점 이동, 50·100·200% 배속에서 초·밀리초·마이크로초 단위 결과와 화면에 전달한 시각을 대조한다.

<a name="w02"></a>

## W02 · P3 · 재현 · 게이지가 정확히 30%와 60%일 때 직전 구간의 스킨 조건이 켜진다

[10% 단위 조건](../../../src/skin/beatoraja/GameplaySkinBuiltinCatalog.cpp#L556)은 하한을 포함하고 상한을 제외한다. [구간 경계 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L2167)에서 먼저 0.1을 곱해 최대 100일 때 30과 60의 하한이 각각 30.000000000000004, 60.00000000000001로 올라간다. 구간별 배경이나 경고를 전환하는 시점이 달라진다.

[합성 NORMAL 게이지](probes/compat_bridge.cpp#L110)에서 [Lua 옵션](probes/compat_bridge.cpp#L40) 230~240을 조회했다. 29.99·30·30.01에 232·232·233, 59.99·60·60.01에 235·235·236이 켜졌다. 100은 정상적으로 240이었다. 구간 번호와 최대값을 먼저 곱하고 10으로 나누거나 양변을 같은 배수로 비교한다. 모든 경계의 직전·일치·직후에 기대 구간 하나만 켜지는지 확인한다.

<a name="w03"></a>

## W03 · P3 · 측정 · 롱노트가 없는 채보에서 스킨이 존재 여부를 물을 때마다 모든 노트를 훑는다

[채보를 준비할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldChartVisualModel.cpp#L672) 이미 롱노트 유무를 보존한다. [플레이 조건 172·173](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L1929)은 조회마다 시각화 노트를 첫 롱노트까지 순회한다. 롱노트가 없거나 끝에만 있으면 Lua나 스킨 조건이 같은 프레임에 다시 물어도 처음부터 찾는다.

[합성 측정](probes/compat_bridge.cpp#L117)에서 프레임 준비를 제외하고 조건 173을 100회씩 21번 호출했다. 이 Mac에서 1회당 중앙값은 일반 노트 1천·5천·2만 개일 때 각각 0.44·2.22·8.65µs였다. 첫 노트를 롱노트 시작으로 둔 대조군은 모두 약 0.004µs였다. 단일 조건 비용이며 전체 프레임 시간을 뜻하지 않는다. 표시용 노트와 원본의 의미가 같은 경우 기존 값을 사용하고, 다른 경우 모델 생성 때 표시용 플래그를 한 번 계산한다. LN·CN·HCN과 연습 범위 적용 후 기존 결과를 대조한다.

<a name="w04"></a>

## W04 · P2 · 재현 · LR2와 JSON에서 옵션을 Random으로 골라도 항상 첫 항목만 적용한다

[설정 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinValidator.cpp#L50)은 제작자가 선언한 옵션마다 `Random`을 추가한다. [LR2](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L168)와 [JSON](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L1360)은 저장값 −1을 보존하면서 실행값에 무조건 첫 번째 선택지를 대입한다. [LR2의 조건부 파일 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L447)도 이 선택을 따른다. [Lua](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinTableDecoder.cpp#L5905)는 한 번 뽑은 값의 재사용까지 지원한다.

[합성 Decide 스킨](probes/compat_choices.cpp#L31)에 Day 920, Night 921을 선언했다. [실제 검증 및 로딩](probes/compat_choices.cpp#L76) 결과 세 형식 모두 선택 가능했고 저장값 −1을 유지했다. LR2와 JSON은 각각 별도 선택값 없는 8회 모두 920이었다. 재사용할 선택값으로 921을 전달해도 두 형식은 920을 쓰고 Lua는 921을 썼다. LR2의 실제 `#IF` 분기 결과는 1,000ms였다. Night를 직접 저장하면 같은 스킨이 2,000ms를 적용했다.

세 형식에서 공통으로 실행값을 정하고, LR2의 포함 파일·본체와 JSON의 스크립트 재처리에는 그 값을 재사용한다. 난수 공급자를 고정해 첫 항목과 둘째 항목을 모두 선택할 수 있는지, 저장값과 설정 식별자가 그대로인지 확인한다.

<a name="w05"></a>

## W05 · P2 · 재현 · JSON 스킨이 선언한 배경 파일 선택기가 설정에서 사라진다

[JSON의 파일 선언](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L1274)은 읽지만 [설정 구성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L1390) 때 선택지 목록을 항상 비워 둔다. [문서 로더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L354)가 그대로 넘기면 [검증기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinValidator.cpp#L56)가 빈 목록을 게시하고 [설정 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L719)은 해당 행을 만들지 않는다. [LR2 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L436)는 실제 폴더에서 선택지를 찾는다.

[같은 폴더의 두 BMP 파일](probes/compat_choices.cpp#L21)을 대상으로 세 형식 모두 `art/*.bmp`와 기본 파일 `bg-red.bmp`를 선언했다. [검증 결과](probes/compat_choices.cpp#L86) Lua와 LR2의 Art 목록에는 `bg-blue.bmp`, `bg-red.bmp`, `Random`이 있었다. JSON도 스킨 자체는 선택 가능했지만 Art 목록은 0개였다. 실제 UI 대신 화면이 받는 목록까지 검증했다.

JSON도 카탈로그와 세션 준비 때 같은 폴더 조회를 사용한다. 기본 파일로 전체 이름과 확장자를 뺀 이름을 각각 지정하고, 직접 선택 및 Random의 저장·재로딩을 검증한다.

<a name="w06"></a>

## W06 · P2 · 재현 · Lua 스킨에서 파일명 앞부분이 있는 와일드카드는 같은 앞부분을 두 번 붙인다

[파일 후보 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinTableDecoder.cpp#L771)는 별표 앞 문자열도 검사하고, [설정에는 파일명 전체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinTableDecoder.cpp#L5967)를 저장한다. [Lua의 경로 치환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinHostModules.cpp#L388)은 별표 앞까지 보관한 뒤 파일명을 통째로 덧붙인다. [이미지 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L224)에서도 같은 일이 발생한다. 선택기에 있는 파일을 골라도 해당 배경이나 장식이 누락될 수 있다.

[두 합성 Lua 스킨](probes/compat_choices.cpp#L52)에서 기본값은 `bg-red.bmp`이고 후보는 같은 두 파일이었다. [실행 시 경로와 읽은 바이트](probes/compat_choices.cpp#L121)를 확인했다. `art/*.bmp`의 `skin_config.get_path`는 `art/bg-red.bmp`로 끝나고 58바이트를 읽었다. `art/bg-*.bmp`는 `art/bg-bg-red.bmp`로 끝나고 0바이트를 읽었다. 모두 소문자이며, 비구성 리소스의 확장자 비교 문제인 [F06](graphics.md#f06)과 경로가 다르다.

완전한 파일명을 보관하는 경우 패턴의 마지막 경로 요소 전체를 교체한다. Lua·이미지·영상의 치환을 통일하고 디렉터리 선택 뒤에 하위 경로가 붙는 기존 사용법도 함께 검증한다.

<a name="w07"></a>

## W07 · P2 · 재현 · 자동 연주를 시작해도 플레이 스킨에는 자동 연주가 꺼졌다고 전달한다

[기록 창에서 자동 연주를 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L8085)하면 [플레이 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6985)에 `autoPlayMarkVisible`이 켜진다. [기본 렌더러](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L2796)는 이 값을 읽는다. [커스텀 스킨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L1851)은 자동 연주 모드가 없다는 전제하에 [옵션 32·33](../../../src/skin/beatoraja/GameplaySkinBuiltinCatalog.cpp#L504)을 항상 켜짐·꺼짐 순으로 고정한다. 자동 연주 표시를 옵션 33에 연결하면 보이지 않고 수동 연주용 안내가 남는다.

[플레이 상태 실험](probes/compat_bridge.cpp#L142)에서 리플레이와 연습을 제외한 일반 플레이로 설정하고 자동 연주 표시만 껐다 켰다. 두 프레임 모두 `autoplay_off=1`, `autoplay_on=0`이었고 이름으로 읽은 `autoplay_on`도 거짓이었다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/play_skin_state_bridge_tests.cpp#L971)는 자동 연주가 꺼진 경우를 검증한다. 실제 연주 모드를 스킨 조건에 반영하고 자동 연주 기록을 재생하는 경우에는 리플레이 조건과의 조합도 명시해 확인한다.

<a name="w08"></a>

## W08 · P3 · 측정 · LR2 애니메이션의 키프레임을 하나 추가할 때마다 지금까지의 전체 목록을 정렬한다

[명령 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L548) 중 [각 목적지 프레임을 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L734)할 때마다 시간순 안정 정렬을 수행한다. 이미 시간순인 입력도 끝까지 반복 정렬한다. [문서 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L561)와 [세션 로딩](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L586)에서 모두 [디코더를 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L473)한다.

[합성 LR2 명령](probes/compat_scaling.cpp#L35)으로 이미지 하나에 16ms 간격의 `DST_IMAGE`를 오름차순으로 추가했다. 파싱·출력을 제외한 모델 디코딩 11회 중앙값은 120·480·960·1,920개에서 각각 0.052·0.560·3.26·15.93ms였다. 모든 결과의 프레임 수와 마지막 시각을 확인했다. 오름차순에서는 그대로 추가하고 역순이 나온 목록만 완성 후 한 번 안정 정렬한다. 같은 시각에 겹친 키프레임의 선언 순서와 중첩 판정 객체의 프레임 순서도 확인한다.

<a name="w09"></a>

## W09 · P3 · 측정 · Lua 스킨이 이미지마다 전체 표시 목록에서 ID를 다시 찾는다

[이미지 속성 연결](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinTableDecoder.cpp#L4958)은 `ref`와 `act`를 읽을지 판단하기 위해 각 이미지의 ID를 목적지 배열 처음부터 비교한다. 이미지와 목적지가 1대1인 경우 1,920쌍에서 문자열 동등 비교가 1,844,160회 필요하다. [이후 정의별 맵 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinTableDecoder.cpp#L5534)은 앞의 탐색 비용을 줄이지 못한다.

[같은 길이의 서로 다른 ID](probes/compat_scaling.cpp#L68)를 선언 순서대로 한 번씩 참조했다. 생성된 Lua 테이블을 재사용하고 이미지 읽기와 화면 출력을 제외했다. 120·480·960·1,920쌍일 때 모델 디코딩 11회 중앙값은 각각 0.39·1.79·4.03·10.59ms였다. 시간은 모델 생성 전체를 측정했고, 비교 횟수는 반복 범위로 계산했다. 일반 목적지 ID 집합을 한 번 만들어 조회하고, 판정·노트에서만 참조하는 이미지와 중복 선언의 우선순위가 그대로인지 검사한다.

<a name="w10"></a>

## W10 · P3 · 재현 · PERFECT·GREAT·MISS가 나와도 플레이 스킨의 발생 조건이 꺼져 있다

[플레이 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6913)는 모든 판정 횟수를 전달한다. [조건 2241~2246](../../../src/skin/beatoraja/GameplaySkinBuiltinCatalog.cpp#L551) 중 [브리지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L2145)는 GOOD·BAD·POOR만 연결한다. 나머지는 [지원하되 항상 거짓인 기본값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L2172)을 반환한다. 예컨대 MISS가 발생할 때까지 유지하려고 `-2246`에 연결한 표시는 MISS 이후에도 남는다. 실제 판정이나 점수는 이 문제의 범위에 없다.

[합성 프레임](probes/compat_bridge.cpp#L154)에 여섯 판정을 각각 한 번씩 넣었다. [숫자 110~114](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L2622)와 [420](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L2945)은 전부 1이었고 조건 2241~2246은 순서대로 0·0·1·1·1·0이었다. 음수 ID 결과는 각각 그 반대였다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/play_skin_state_bridge_tests.cpp#L986)도 2246을 미구현으로 분류한다. [결과 화면과 같은 대응 관계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/ResultSkinStateBridge.cpp#L493)를 사용하고 판정별로 첫 발생 전후와 재시작 직후를 확인한다.

<a name="w11"></a>

## W11 · P3 · 재현 · 난이도표에서 고른 곡도 플레이 스킨의 table_song이 거짓이다

[난이도표에서 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L5689)하면 [플레이 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6978)에 이름·레벨·전체 이름이 들어간다. [문자열 1001~1003](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L3319)은 이를 읽지만 [조건 1008](../../../src/skin/beatoraja/GameplaySkinBuiltinCatalog.cpp#L498)은 [기본값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L2172)으로 빠진다. 이 조건을 걸어 둔 난이도표 배지와 레벨 표시가 숨겨진다.

[같은 채보](probes/compat_bridge.cpp#L167)에서 난이도표 정보를 비운 프레임과 넣은 프레임을 비교했다. 후자는 문자열 세 개가 `FixtureTable`·`Lv7`·`Lv7FixtureTable`로 정상 변경됐다. 두 경우 모두 숫자 1008과 이름 `table_song`으로 조회한 값은 0이었다. [결과 화면의 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/ResultSkinStateBridge.cpp#L492)처럼 난이도표 이름의 존재를 반영하고, 같은 곡을 일반 폴더와 난이도표에서 번갈아 실행해 검사한다.

<a name="w12"></a>

## W12 · P2 · 코드 · LR2의 24키·48키 스킨에서는 각 플레이어의 10~24번째 건반에 노트 위치를 지정할 수 없다

[스킨 유형 16·17](../../../src/skin/GameplaySkinTraits.h#L32)은 [LR2 헤더](../../../src/skin/beatoraja/Lr2SkinHeaderDecoder.cpp#L50)도 플레이용으로 받는다. [모드 정의](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L397)는 플레이어당 건반 24개와 휠 두 방향을 두고 [26·52개 레인을 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L530)한다. 하지만 [레인 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L1274)은 10의 배수를 휠에 쓰고 나머지 번호는 번호가 10 늘 때마다 26칸씩 이동한다.

번호 1~9는 인덱스 0~8에만 연결된다. 11~19는 인덱스 26~34로 가므로 1인용에서는 모두 범위 밖이며 2인용에서는 두 번째 플레이어의 앞 9개뿐이다. 20 이상인 일반 건반 번호는 이동량만으로 이미 52 이상이다. 따라서 번호 부여 관례와 관계없이 플레이어당 15개 건반에는 [노트 그림](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L1297)과 [표시 좌표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L1395)가 연결될 수 없다. [좌표 마무리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Lr2GameplaySkinDecoder.cpp#L2199) 뒤에도 [폭 기본값 0](../../../src/skin/beatoraja/BeatorajaSkinModel.h#L436)이 남아 [별도 폭 보정이 없는 노트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L2917)가 보이지 않을 수 있다.

변환식과 배열 범위를 대조했다. 실제 LR2 스킨을 실행하지 않았다. 24키용 번호 규약을 명시해 모드별로 변환하거나 이 형식에서 지원이 불가능하면 선택 전에 안내한다. 26·52개 좌표의 일대일 대응을 확인하고 7키·14키의 기존 0·10번 스크래치도 보존한다.

## 기각 항목 (집계 제외)

- BGA 설정을 꺼도 옵션 41이 켜지는 경우는 [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/play_skin_state_bridge_tests.cpp#L1273)가 자원 보유 여부와 전역 모드 72를 별개로 정의해 제외했다. [선곡 화면의 설정 갱신 문제](settings.md#s02)는 별도 경로다.
- Lua·JSON에서 `loadstart`를 읽지 않는다는 가설은 [LR2 전용 명령](../../skin-compat/beatoraja-gameplay-source-surface-v1.json#L2582)만 확인된다. [Lua](../../skin-compat/beatoraja-gameplay-source-surface-v1.json#L4647)와 [JSON](../../skin-compat/beatoraja-gameplay-source-surface-v1.json#L1462)의 목록에는 `loadend`만 있어 호환성 결함으로 보지 않았다.
- [같은 브리지에서 리듬 타이머를 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinStateBridge.cpp#L652)할 때 누적값 일부가 남는다. 그러나 실제 [메뉴 진입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2020)과 [연습 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4399)은 [스킨 세션을 교체](../../../src/scene/play/PlayfieldPresentationCoordinator.cpp#L53)하므로 다음 시도에 영향이 있다는 가설은 기각했다.
