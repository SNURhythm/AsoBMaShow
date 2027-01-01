# 언어 전환·문자 입력·리드미 번역

기준 커밋과 판정은 [공통 기준](README.md)을 따른다. 합성 문자열과 임시 파일만 사용했다. 외부 주소를 열거나 번역 모델을 내려받지 않았다.

<a name="h01"></a>

## H01 · P2 · 재현 · 전각 공백 뒤의 설명과 다음 주소까지 첫 링크에 붙는다

[문서 링크 경계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/DocumentLinks.h#L19)는 ASCII 공백과 일부 구두점만 인식한다. [주소 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformOpen.h#L17)도 전각 공백을 통과시키므로 [리드미에서 열 주소](../../../src/scene/ChartReadmeModal.cpp#L377)와 [표준 번역에서 제외할 구간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ReadmeTranslation.cpp#L26)이 함께 길어진다.

[합성 입력](probes/lang_links.cpp)에서 `https://example.invalid/a　次の説明`은 전부 하나의 링크였고 번역할 조각이 0개였다. 같은 공백으로 두 주소를 나란히 쓰면 링크가 한 개만 나왔다. 일반 공백은 설명을 정상 분리했다. UTF-8 문자 경계에서 U+3000·U+00A0 등 공백을 구분하고, 공백 없는 일본어 경로는 그대로 유지하는지 검사한다.

<a name="h02"></a>

## H02 · P2 · 코드 · 음악 탭에서 이름이나 타이머에 숫자를 입력하면 다른 페이지로 넘어간다

[공통 키 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SceneNavigation.cpp#L89)는 편집 중 수식키 없는 숫자를 화면으로 넘긴다. [메인 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L760)에서 이를 받은 [음악 탭](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L647)은 편집 여부와 무관하게 숫자열 1~4를 페이지 전환으로 처리한다. [페이지 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3041)은 편집을 끝내지 않고 [원래 페이지를 숨긴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2715). 숨은 입력란에는 [뒤이은 문자 이벤트가 전달되지 않는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L544).

[취침 타이머](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2031)에 15를 입력하려고 상단 숫자 1을 누르면 라이브러리로 이동한다. [재생 목록 이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L1468)에서 2를 눌러도 즐겨찾기로 이동한다. 편집 중에는 해당 입력란을 먼저 처리한다. [현재 단축키 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/main_menu_tabs_tests.py#L911)에 수식키 없는 숫자 누름·문자 입력·뗌 순서를 추가하고 Ctrl+숫자 전환은 유지한다.

<a name="h03"></a>

## H03 · P2 · 코드 · 앱 언어를 바꿔도 음악 탭의 클럽 비트와 재생 방식은 이전 언어로 남는다

음악 탭을 한 번 열고 플레이 탭으로 돌아오면 [기존 음악 화면이 보존](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L845)된다. [메뉴를 유지하고 설정을 열어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L2580) [언어를 바꾸면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L1640) [복귀 시 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1212)이 호출되지만 [클럽 비트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L1892)는 생성 당시 번역한 값을 [일반 문자열로 저장](../../../src/view/CheckboxButtonContent.cpp#L29)하며 [재갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4121)은 체크와 색상만 바꾼다. [재생 방식 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4085)도 번역한 문자열을 저장하고 [언어 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L511)은 [목록의 재생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2693)을 호출하지 않는다.

[실제 체크박스 실험](probes/lang_input.cpp)에서 한국어 전환과 체크 상태 변경 후에도 영어 `Club Beat`가 남았다. 영어에서 한국어로 바꾼 뒤 플레이어로 곧바로 돌아가면 [클럽 비트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L987)와 모드 선택기가 다른 문구와 섞인다. [플레이 옵션의 같은 체크박스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/PlayOptionsPanelView.cpp#L370)처럼 번역 키를 보관한다. 탭을 유지한 채 언어를 전환하고 두 라벨·선택 항목과 재생 상태를 함께 확인한다.

<a name="h04"></a>

## H04 · P2 · 재현 · 한 글자짜리 단어를 지우면 옆 단어까지 지운다

[프로필 이름 수정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L703)과 [검색어 편집](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L2210) 등에 쓰는 입력란은 [Ctrl·Alt와 백스페이스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L361) 또는 [Delete](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L383)를 받으면 먼저 한 글자 이동한 뒤 공백과 단어를 건너뛴다. 첫 글자만으로 단어가 끝나면 그 다음 공백을 넘어 이웃 단어까지 삭제한다.

[입력 실험](probes/lang_input.cpp)에서 `가 나` 끝의 Ctrl+백스페이스와 처음의 Ctrl+Delete는 모두 빈 문자열을 남겼다. 끝의 단어가 두 글자인 `a ab`에서는 앞의 `a `가 남았다. 전각 공백으로 구분한 `가　나다`는 두 방향 다 전부 사라졌다. 원래 커서 위치에서 공백과 단어를 순서대로 판단하고 유니코드 공백도 처리한다. 한 글자·두 글자·연속 공백을 양방향으로 지워 다른 단어가 남는지 확인한다.

<a name="h05"></a>

## H05 · P3 · 재현 · 조합이 끝난 한 글자도 유니코드 표현에 따라 삭제 결과가 달라진다

[이전·다음 위치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L234)는 UTF-8 코드 포인트 하나씩 이동한다. [확정 문자열의 백스페이스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L357)에서 [같은 실험](probes/lang_input.cpp)으로 완성형 `が`는 한 번에 지워졌지만 `か`와 결합 탁점으로 표현한 글자는 `か`가 남았다. 분해형 `가`는 `ᄀ`가, 가족 이모지는 마지막에 보이지 않는 U+200D가 남았다. [기존 조합 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/text_input_box_tests.cpp#L216)는 확정 직후까지만 확인한다.

[재생목록 이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L1506) 등을 편집할 때 글자 일부만 선택·삭제할 수 있다. 플랫폼 기본 편집기가 없는 경로에서 확장 자소 군집 단위로 커서를 옮기고 같은 경계를 선택·삭제에 사용한다. 결합 탁점·분해형 한글·이모지 앞뒤에서 좌우 이동과 양방향 삭제를 확인한다.

<a name="h06"></a>

## H06 · P2 · 재현 · 문자열 끝을 클릭해도 커서가 앞 글자에 놓인다

[커서 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L688)는 앞쪽 문자열 전체의 폭을 쓰지만 [클릭 위치 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L706)은 각 문자 폭을 따로 재어 더한다. 문자 간격과 반올림 차이가 쌓이면 두 좌표가 달라진다. [마우스 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L455)과 [터치 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L581)이 이 판정을 공유한다.

[기본 글꼴 18 크기의 입력란](probes/lang_input.cpp)에서 `AV` 아홉 쌍 뒤에 `z`를 붙이고 왼쪽 여백 12와 아홉 쌍 전체의 측정 폭을 더한 위치를 클릭한 뒤 `|`를 넣었다. 결과는 `…A|Vz`였다. 같은 방식으로 한글은 `…사|z`가 됐다. 입력란의 커서 표시와 클릭이 같은 경계 좌표를 사용하도록 한다. 문자열 각 경계의 표시 위치를 다시 클릭해 원래 위치로 돌아오는지 검사한다.

<a name="h07"></a>

## H07 · P2 · 재현 · 폴더에 끊어진 음원 링크가 하나 있으면 정상 리드미도 열 수 없다

[로컬 문서 탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartReadme.cpp#L121)은 확장자로 거르기 전에 모든 항목의 링크 대상을 조회한다. 하나라도 실패하면 [모든 문서 경로를 지우고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartReadme.cpp#L129) [읽기 오류를 표시](../../../src/scene/ChartReadmeModal.cpp#L507)한다. [임시 폴더 실험](probes/lang_input.cpp)에서 정상 채보와 `artist.txt`만 있을 때 문서 한 개를 찾았다. 존재하지 않는 `gone.wav`를 가리키는 `old.wav`를 추가하면 0개와 `Unavailable`이 반환됐고, 링크를 지우면 다시 한 개를 찾았다.

이름부터 검사하고 개별 항목의 대상 조회 실패와 폴더 순회 실패를 구분한다. [기존 탐색 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_readme_tests.cpp#L32)에 끊어진 음원 링크·문서 링크와 정상 문서를 함께 둔다.

<a name="h08"></a>

## H08 · P2 · 재현 · 설정 검색에서 일본어 전각 공백과 분해형 탁점이 일치하지 않는다

[설정 검색창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneOrganization.cpp#L313)은 [ASCII만 소문자로 바꾸고 네 종류의 공백만 분리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSearch.h#L86)한 뒤 바이트 부분 문자열을 찾는다. [실제 번역표와 검색 함수](probes/lang_input.cpp)에서 일본어 `オーディオ カウントイン`은 한 건, 중간 공백만 U+3000으로 바꾸면 0건이었다. `オーディオ`는 13건이지만 같은 표시의 분해형 `オーディオ`는 0건이었다.

검색어와 검색 대상에 같은 유니코드 정규화와 공백 처리를 적용한다. 사용자가 입력한 원문은 보존한다. [기존 다섯 언어 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/app_settings_store_tests.cpp#L3341)에 전각 공백과 분해형 한글·가나를 넣어 목적지와 순서가 같은지 확인한다.

<a name="h09"></a>

## H09 · P3 · 재현 · 첫 실행에서 언어 저장에 실패해도 체크 표시만 새 언어로 이동한다

[선택 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/NewcomerTutorialView.cpp#L173)가 언어를 먼저 바꾼다. [저장 실패 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuTutorial.cpp#L28) 실제 설정은 되돌리지만 [체크 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/NewcomerTutorialView.cpp#L258)는 시도한 값을 따른다. [실제 안내 화면의 저장 콜백에 실패를 반환](probes/lang_input.cpp)하면 한국어가 계속 적용되면서 한국어 선택은 꺼지고 일본어 선택만 켜졌다. 오류 안내는 나타난다.

마지막으로 저장된 선택과 재시도할 값을 구분한다. [기존 실패 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/newcomer_tutorial_view_tests.cpp#L60)는 화면이 열려 있는지 확인한 뒤 성공 시점에만 체크 표시를 본다. 실패 직후와 재시도 완료 후에도 본문·선택 표시·저장값을 함께 검사한다.

<a name="h10"></a>

## H10 · P3 · 재현 · 첫 화면에서 언어를 선택하고 시작하면 같은 설정을 두 번 저장한다

[선택 직후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/NewcomerTutorialView.cpp#L176)와 [시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/NewcomerTutorialView.cpp#L188) 또는 [건너뛰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/NewcomerTutorialView.cpp#L213)에서 같은 저장을 호출한다. [콜백 횟수 실험](probes/lang_input.cpp)에서 일본어를 한 번 선택하고 시작하자 저장 요청이 두 번 왔다. 실제 콜백은 매번 [기존 파일 검사와 원자적 쓰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ApplicationUiStateStore.cpp#L171) 및 [메인 메뉴 언어 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuTutorial.cpp#L33)을 실행한다. 두 번째 쓰기만 실패해도 이미 선택이 저장된 사용자가 진행할 수 없다.

같은 선택이 저장된 뒤에는 쓰기를 건너뛴다. 아직 선택하지 않았거나 직전 저장에 실패했다면 현재의 저장·재시도 동작을 유지한다. 성공 후 시작·건너뛰기 각각의 언어 저장 횟수와 별도의 안내 완료 저장을 구분해 검사한다.

<a name="h11"></a>

## H11 · P3 · 재현 · 미리보기의 수치 편집에서 엔터와 포커스 이동으로 종료 콜백이 두 번 실행된다

[설정 미리보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.h#L91)는 공통 키 탐색을 끄므로 [직접 키 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L422)가 엔터를 받는다. 이때 [편집 종료 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L869)은 실행하지만 선택을 해제하지 않는다. 바깥을 누르면 [종료 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1211)에서 한 번 더 전달한다. [직접 이벤트 실험](probes/lang_input.cpp)에서 엔터 직후 종료 횟수 1·선택 유지, 이후 편집을 끝내면 종료 횟수 2·선택 해제였다.

[미리보기 스크롤 탭](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L762)의 [SUDDEN+·HIDDEN+·LIFT](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L488)는 [값이 같아도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L465) [저장을 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L883)한다. [공통 확인 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L161)처럼 제출과 종료를 한 경로로 합친다. 엔터 반복·외부 클릭·컨트롤러 확인에서 같은 수정에 대해 수신과 저장이 한 번인지 확인한다.

<a name="h12"></a>

## H12 · P2 · 코드 · iOS에서 마지막 입력 직후 외부 버튼을 누르면 직전 문자열을 적용할 수 있다

- [기본 편집기의 변경·제출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L1114)은 원문과 선택 범위를 [별도 큐](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L1162)에 넣는다. 앱 스레드는 [프레임 앞부분에서 큐를 읽은 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1157) [SDL 이벤트를 읽는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1553).
- 그 사이에 변경 통지가 들어오고 이어 외부 버튼 누름이 같은 프레임의 SDL 배치에 포함되면 [포인터 리스너](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1206)가 [편집기를 먼저 닫는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1214). [통지 없이 닫기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L1208)가 [대기 중인 변경을 비운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/GenerationMailbox.h#L19). 예를 들어 [프로필 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L806)은 마지막 변경 전의 이름을 넘긴다.
- 소멸 시 통지 폐기와 살아 있는 입력란의 정상 종료를 구분한다. 정상 종료에는 같은 세대의 최종 상태를 한 번 반영한다. 큐를 읽은 직후 변경·외부 누름을 차례로 넣어 적용 이름을 검사하고, 소멸·주소 재사용 때 이전 통지는 계속 차단하는지 본다. 기기에서의 발생 빈도는 측정하지 않았다.

<a name="h13"></a>

## H13 · P2 · 재현 · 번역표의 여러 줄 항목을 정렬하면 서로 다른 키의 번역이 뒤바뀐다

[커밋 전 정렬](../../../.githooks/pre-commit#L3)은 [항목의 첫 줄만 정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/sort_translation_keys.py#L15)하고 [인덱스와 작업 파일에 각각 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/sort_translation_keys.py#L51)한다. 한 항목을 영어 뒤에서 줄바꿈한 유효한 C++ 초기화식 두 개를 역순으로 놓고 [정렬 함수만 실행](probes/lang_catalog.py)했다. 정렬 뒤 `test.alpha.label`의 영어는 `Alpha`지만 한국어·일본어·중국어 두 열에 모두 `Zulu`의 번역이 붙었다. 반대 항목도 뒤바뀌었다. 기존 번역표는 정렬 전후가 같았다.

전체 항목을 묶어 정렬하거나 여러 줄을 지원하지 않는다면 두 파일 모두 쓰기 전에 중단한다. [현행 커밋 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/localization_catalog_tests.py#L34)는 한 줄짜리 예시만 쓴다. [표 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/localization_catalog_tests.py#L76)가 이후에 실패해도 이미 바뀐 원문은 복구되지 않는다. 작업 파일에만 줄바꿈이 들어간 경우까지 두 파일의 키별 번역 보존을 확인한다.

<a name="h14"></a>

## H14 · P2 · 코드 · 클립보드 복사가 실패해도 잘라내기가 선택한 원문을 지운다

[잘라내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L345)는 [복사 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L787)에서 [SDL의 복사 성공 여부](../../../SDL/include/SDL3/SDL_clipboard.h#L94)를 버리고 바로 선택 범위를 삭제한다. [프로필 이름 수정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L706) 중 전체 선택 후 잘라내기에서 복사가 실패하면 입력 중인 이름과 임시 편집값 모두 지워진다. 저장된 프로필 자체는 적용 전까지 유지된다.

[문서 복사](../../../src/scene/ChartReadmeModal.cpp#L326)처럼 성공 여부를 사용한다. 실패하면 원문·선택 범위·커서를 보존하고 실패를 알린다. 실제 클립보드 대신 실패와 성공을 차례로 반환하는 대역으로 변경 통지 횟수까지 검사한다.

<a name="h15"></a>

## H15 · P2 · 코드 · Android에서 시스템 언어를 바꿔도 실행 중인 앱의 자동 언어가 그대로다

[매니페스트](../../../android/app/src/main/AndroidManifest.xml#L104)는 언어 변경 시 액티비티를 유지한다. [앱의 설정 변경 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L442)가 [SDL의 처리](../../../SDL/android-project/app/src/main/java/org/libsdl/app/SDLActivity.java#L673)를 호출해 [언어 변경 이벤트](../../../SDL/src/core/android/SDL_android.c#L1511)가 발생한다. 제품 코드에는 이 이벤트를 처리하는 곳이 없다. [기기 언어 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/PlatformLocale.h#L13)은 [시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L613), [설정 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L1640), [첫 실행 언어 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuTutorial.cpp#L33)에서만 이뤄진다.

언어가 `system`인 상태로 앱을 유지하고 기기 기본 언어를 한국어에서 일본어로 바꾸면 [화면이 감시하는 언어 변경 번호](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/Scene.h#L45)도 바뀌지 않는다. 자동 선택일 때만 이벤트 수신 후 기기 언어 목록을 다시 읽고, [같은 언어면 변경 번호를 유지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Localization.cpp#L14)한다. 자동·명시 선택 각각에 대해 백그라운드 왕복과 입력 중인 내용 보존을 확인한다.

<a name="h16"></a>

## H16 · P2 · 코드 · 편집 중이 아닌 칸의 위치 변경이 한글·일본어 후보창 위치를 덮어쓴다

[재생 목록 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L1468)과 [이름 수정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L1506)은 같은 화면에 있다. [창 크기 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L681)으로 [가로와 세로 배치를 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L591)하면 [각 입력란의 이동·크기 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L615)이 [커서 위치를 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L876)하고 선택 여부와 무관하게 [같은 창의 입력 영역을 지정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L210)한다.

선택되지 않은 입력란의 배치가 나중에 바뀌면 [SDL에 저장된 위치](../../../SDL/src/video/SDL_video.c#L5880)가 그 칸으로 바뀐다. [Windows 입력기](../../../SDL/src/video/windows/SDL_windowskeyboard.c#L724)는 이 위치로 후보창을 배치한다. 칸별 좌표 계산은 유지하고 선택한 칸만 시스템에 전달한다. [편집 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L145)은 선택 직후에도 갱신한다. 두 칸을 두고 첫 칸 조합 중 둘째 칸의 크기·문구를 바꾼 뒤 창의 입력 영역이 첫 칸에 남는지 검사한다.

<a name="h17"></a>

## H17 · P2 · 코드 · 조합 중 Esc가 검색창 전체를 닫아 입력한 검색어를 잃는다

SDL이 조합 중 Esc 누름을 전달하면 [공통 키 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SceneNavigation.cpp#L91)가 화면에 넘긴다. [곡 선택 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1455)은 [입력란의 조합 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L321)보다 먼저 [검색창을 닫는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2057). [다시 열 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2050) 이미 확정했던 검색어까지 비운다. [음악 탭](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L648)도 같은 키를 [화면 나가기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4766)로 처리한다.

조합이 남아 있으면 편집기가 먼저 Esc를 처리하게 한다. 확정 문자열·조합 문자열·Esc를 순서대로 보내 첫 Esc에서 조합만 사라지고, 조합이 없을 때 기존 뒤로 가기가 동작하는지 검사한다. 운영체제 입력기가 Esc를 먼저 소비하는 경우는 해당하지 않는다.

<a name="h18"></a>

## H18 · P2 · 재현 · 최대 BPM을 한 자리씩 입력하면 최소·최대값 모두 다른 수로 바뀐다

[최대 BPM 입력란](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartFilterSortPanelView.cpp#L418)은 글자마다 [값 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3880)을 호출한다. 첫 자리만으로 최소값보다 작으면 [숫자와 원문을 함께 교환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartRecordFilters.h#L74)한다. [갱신된 두 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3769)을 [같은 입력란에 다시 쓰고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartFilterSortPanelView.cpp#L490) [커서를 맨 뒤로 보낸다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L220).

[실제 값 변경 함수를 분리한 실험](probes/lang_numbers.py)에서 최소 120을 먼저 정하고 최대 칸 끝에 `1`·`8`·`0`을 차례로 붙이자 범위가 `1~120` → `1~1208` → `1~12080`이 됐다. 한 번에 `180`을 넣으면 `120~180`이었다. 편집 중 원문은 고정하고 필요하면 조회용 사본만 정렬한다. [현재 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_record_filters_tests.cpp#L210)의 완성된 두 값 외에 한 자리씩 입력·붙여넣기·역순 입력 후 확인·포커스 이동을 비교한다.

<a name="h19"></a>

## H19 · P2 · 재현 · 전각 숫자로 지정한 BPM 제한이 화면에만 남고 필터에는 적용되지 않는다

[숫자 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L296)이 빈 입력과 변환 실패를 모두 빈 선택값으로 반환한다. [필터 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3871)은 입력 원문을 그대로 두면서 [해당 제한을 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartRecordFilters.h#L65)하고 목록을 다시 불러온다.

[숫자 실험](probes/lang_numbers.py)에서 `150`은 150, `１５０`과 `150,5`는 표시값만 남고 적용값이 없었다. `0x80`은 128로 적용됐다. 전각 숫자 등 지원할 표기와 소수점 형식을 정하고, 해석할 수 없는 값은 빈칸과 구별해 입력 오류를 표시한다. 최소·최대 양쪽에 대해 오류·빈칸·정상 수치 입력 후 실제 필터 조건을 확인한다.

<a name="h20"></a>

## H20 · P2 · 재현 · 취침 타이머에서 소수점 오타가 다른 시간으로 적용된다

[취침 타이머](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2031)는 [숫자 사이 쉼표를 건너뛰고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L182) 단위가 없으면 [분 단위로 누적](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L207)한다. 숫자 사이 구분 기호가 필요하지 않아 중복 소수점도 다음 숫자로 읽는다. [실제 분석 함수](probes/lang_numbers.py)에서 `1.5h`와 `1h,30m`은 모두 90분이었고 `1,5h`는 301분, `1..5h`는 31분이었다. [적용 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4132)은 성공한 결과를 그대로 예약한다.

쉼표가 소수점으로 쓰이는 환경에서 의도보다 3시간 31분 더 재생될 수 있다. 명시한 단위를 잇는 경우와 숫자의 소수 구분을 분리한다. 모호한 표기는 오류로 안내하고 기존 예약을 유지한다. 위 네 입력과 연속 단위 `1h30m`을 함께 검사한다.

<a name="h21"></a>

## H21 · P3 · 재현 · 양수인 취침 시간을 0으로 반올림해 기존 예약을 해제한다

[양수 검사 후 마이크로초 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L225)을 실행하면 [합성 입력](probes/lang_numbers.py) `0s`는 오류지만 `0.0000001s`는 성공과 0을 반환한다. [화면은 값의 존재만 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4134)한다. [음악 서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1195)는 0을 예약 해제로 처리한다.

변환한 정수값도 검사한다. [서비스의 0 해제 규약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/music_player_sleep_timer_fixture.cpp#L122)은 유지하면서 입력란에 이전 예약이 있는 경우 0·0.1·1마이크로초 단위의 경계값과 별도 해제 버튼을 검증한다.

<a name="h22"></a>

## H22 · P3 · 재현 · 영어 재생 목록과 대기열에서 한 곡도 복수형으로 표시한다

[목록 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L404)과 [대기열·목록 요약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2580)은 [고정 복수형 번역](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L1081)에 숫자를 삽입한다. [실제 번역 함수 실험](probes/lang_numbers.py)에서 한 곡씩 있는 목록 한 개는 `1 tracks`, `A · 1 lists · 1 tracks`로 나왔다.

[기존 복수형 지원](../../../src/i18n/Localization.h#L93)을 활용해 목록 수와 곡 수를 각각 처리하고 문장 전체의 어순은 언어별로 유지한다. [다른 수량 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/localization_tests.cpp#L36)처럼 0·1·2를 검사하되 목록 수와 곡 수가 서로 다를 때도 확인한다.

<a name="h23"></a>

## H23 · P3 · 재현 · 전각 공백만으로 재생 목록 이름을 지정할 수 있다

[이름 수정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3127)은 [공백을 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L140)한 뒤 비어 있으면 거절한다. [저장소의 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1184)도 [바이트 단위 공백 판별](../../../src/BmsMetadataText.h#L16)을 쓴다. [두 함수 실험](probes/lang_numbers.py)에서 일반 공백 한 개는 양쪽 모두 0바이트였지만 전각 공백은 3바이트, U+00A0은 2바이트가 남았다.

아직 같은 이름이 없다면 [그대로 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1213)되며 [목록의 이름 대체 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L403)도 통과해 제목이 비어 보인다. 화면과 저장소에서 공백뿐인 이름을 같은 기준으로 판단하고 이름 중간의 공백은 보존한다. [생성·변경 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/music_playlist_repository_tests.cpp#L227)에 일반·전각·줄바꿈 방지 공백을 추가한다.

<a name="h24"></a>

## H24 · P2 · 코드 · 긴 검색어를 편집하면 커서와 조합 중인 글자가 입력란 밖으로 사라진다

[메인 검색란](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L2178)과 [설정 검색란](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneOrganization.cpp#L270)은 지우기 버튼을 켠다. 내용이 있으면 [오른쪽 48을 비우고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L889) [남은 영역 안으로 본문·선택·커서를 자른다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L675). [시작점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextView.cpp#L577)은 왼쪽 여백에 고정되고 [커서 위치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L688)는 그 지점에서 앞쪽 문자열 폭만큼 이동한다. 커서에 맞춰 보이는 부분을 옮기는 처리가 없다.

예를 들어 폭 200에 왼쪽 여백 42인 메인 검색란에서 앞부분의 폭이 110을 넘으면 끝에서 편집한 내용이 보이지 않는다. [조합 밑줄](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L936)도 같은 위치를 쓴다. 한 줄 편집의 가로 이동량을 관리해 커서와 조합 위치를 보이는 범위에 두고, 클릭 위치에는 역으로 적용한다. 좁은 칸에서 긴 한글·일본어 입력 후 Home·End·선택·지우기를 확인한다.

<a name="h25"></a>

## H25 · P3 · 코드 · 최대 BPM 입력란 위에서 마우스 포인터가 기본 화살표로 돌아간다

[두 입력란을 추가하는 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartFilterSortPanelView.cpp#L429)와 [표시 순서가 같을 때의 정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L1036)에 따라 [마우스 이동은 역순으로 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L554)된다. 드래그하지 않고 최대값 칸 위에 마우스를 두면 [최대값 칸이 글자 선택 포인터로 바꾸고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L497) [이벤트를 계속 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L604)한다. 최소값 칸은 자기 영역 밖이라고 판단해 [기본 화살표로 되돌린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L30).

입력란별로 포인터를 바꾸는 대신 최종 대상이 정해진 뒤 한 번 적용한다. 두 칸 사이를 이동할 때 각각의 안쪽과 바깥에서 포인터 종류, 같은 칸 안에서 이동할 때 변경 호출 횟수를 확인한다.

<a name="h26"></a>

## H26 · P3 · 코드 · 곡 선택의 폴더 로딩과 재시도 안내가 앱 언어와 무관하게 영어로 나온다

[폴더 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1593), [페이지 조회 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1651), [폴더 조회 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1672), [검색 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2071)가 고정 영어 문장을 [앱이 생성하는 상태창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1525)에 그대로 전달한다. 일본어 검색창을 쓰더라도 재시도 방법은 영어로만 보이며 [언어 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L628)도 이 값을 갱신하지 않는다.

[같은 화면의 검색 제목](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2001)처럼 번역 키와 인수를 보관하고 폴더명과 진단 원문은 그대로 삽입한다. [현재 폴더 로딩 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/music_select_scene_directory_loading_fixture.cpp#L304)는 받은 문자열만 저장한다. 로딩·실패 상태에서 언어를 바꿔 작업을 다시 시작하지 않고 안내만 바뀌는지 확인한다.

<a name="h27"></a>

## H27 · P3 · 코드 · 재생 목록 이름이 겹치면 실패 이유만 영어로 표시한다

빈 이름은 [선택 언어로 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3130)하지만 [다른 목록이 이미 쓰는 이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1052)을 입력하면 [저장 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1204) 후 [서비스가 만든 고정 영어 문구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L521)를 [그대로 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3145)해 [상태창에 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2776)한다. 생성 실패도 [같은 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L458)를 쓴다.

서비스가 실패 종류를 넘기고 화면이 그에 맞는 안내를 번역하도록 한다. 중복 이름과 저장 실패를 각각 일으켜 현재 언어의 안내가 표시되고 입력한 이름이 번역 키와 같더라도 원문이 유지되는지 확인한다.

<a name="h28"></a>

## H28 · P3 · 코드 · 번역 추가 지침대로 작성하면 두 중국어 열이 빠진다

[지원 언어 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/localization/README.md#L3)와 [번역 항목 형식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/localization/README.md#L14)은 세 언어만 나열한다. 실제 [언어 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L1649)은 중국어 간체와 번체도 제공한다. 문서대로 네 필드만 쓰면 [다섯 언어 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/localization_catalog_tests.py#L94)가 실패한다. [두 포인터가 빠진 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Localization.cpp#L29)를 허용해 빌드한 경우에는 중국어 선택 시 [첫 바이트 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Localization.cpp#L59)에서 널 포인터를 읽을 수 있다. 현재 표는 검사에 통과했다.

문서와 예시를 실제 열 순서로 맞춘다. 열이 부족하면 빌드 또는 정렬 전에 거부하고, 빈 문자열의 영어 대체 규칙과 번역표 검사의 비어 있지 않아야 한다는 조건을 구별해 설명한다.

<a name="h29"></a>

## H29 · P3 · 코드 · iOS 검색 입력란에 번역된 용도 설명을 전달하지 않는다

[메인 메뉴의 검색 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L2190)는 별도 텍스트 뷰다. [iOS 편집기 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.hpp#L61)에 안내 문자열을 넣을 자리가 있지만 [호출부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1035)는 본문·선택·크기만 채운다. [UIKit 입력란](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L922)은 접근성 라벨을 지정하지 않으며 [빈 안내 문구를 받는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L947).

이 입력란을 통해서는 보조 기술이 앱에서 번역한 검색 용도를 전달받지 못한다. 입력값과 분리된 접근성 이름과 빈칸 안내를 설정한다. 검색어가 없을 때와 있을 때 모두 언어를 바꿔 UIKit의 입력란 속성과 VoiceOver 안내를 확인한다. 실제 음성 출력은 점검하지 않았다.

<a name="h30"></a>

## H30 · P2 · 코드 · 안내를 다시 열고 바로 건너뛰면 시스템 언어 설정이 고정 언어로 바뀐다

안내를 완료한 사용자가 [설정에서 시스템 언어를 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L1649)하고 [첫 화면에서 안내를 다시 열면](../../../src/scene/IntroScene.cpp#L91) [같은 안내 화면을 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1058)한다. [초기 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/NewcomerTutorialView.cpp#L67)은 저장된 `system`을 구분하지 않고 현재 표시 언어만 읽는다. 사용자가 언어 버튼을 전혀 누르지 않고 [건너뛰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/NewcomerTutorialView.cpp#L211)를 눌러도 [표시 언어를 설정 파일에 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuTutorial.cpp#L20)한다.

예를 들어 시스템 언어가 한국어라면 `system`이 `ko`가 된다. H15와 달리 기기 언어를 바꾼 뒤 앱을 재시작해도 한국어로 고정된다. 안내를 다시 열 때는 실제 설정값을 전달하고 사용자가 언어를 새로 고르지 않으면 유지한다. [기존 첫 실행·건너뛰기 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/newcomer_tutorial_view_tests.cpp#L117)에 자동 언어를 설정한 기존 사용자의 안내 재실행을 별도로 넣는다.

## 제외한 후보와 추가 확인

- Android 번역 완료·취소 후 원문 보관, 표준 번역 전송량, URL 뒤 괄호 처리 비용, 잘못된 도메인·프로토콜 인식은 [플랫폼 검토의 N27·N29~N31](native.md)에서 다룬다. H01은 정상 주소 뒤의 유니코드 공백을 구별하지 못하는 경우다.
- Android 문서 트리 경로가 로컬 파일 검사에서 거부된다는 가설은 [가상 경로 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L8802)를 확인해 제외했다. [인코딩 자동 판별](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartReadme.cpp#L163)은 두 인코딩 모두 유효한 옛 문서를 일본어로 먼저 해석한다. [기존 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_readme_tests.cpp#L99)와 수동 한글 선택 경로를 고려해 모호한 바이트열 자체는 오류로 세지 않았다.
- 문서 링크가 터치 취소 뒤 눌린 채로 남는다는 가설은 [공통 취소 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L549)과 [문서 뷰 처리](../../../src/view/DocumentTextReader.h#L186)를 확인해 제외했다.
- iOS [활성 창을 얻지 못할 때의 조기 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L1194)은 이미 [편집 상태를 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1030)한 뒤다. 실제 사용 중 [대체 창 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L213)까지 실패하는 시점을 확인하지 못해 집계에서 제외했다.

## 검증 방법과 한계

- 저장소 루트에서 `python3 -B docs/reviews/2027-01-01-project-wide/probes/run.py lang_input lang_links`로 C++ 실험을 각각 임시 폴더에서 다시 실행할 수 있다. 이번 조사에서 입력 실험은 기존 macOS 디버그 오브젝트와 연결해 bgfx 무출력 모드로 실행했고, 링크 실험은 문서 링크·번역 분리 구현만 따로 컴파일했다.
- `python3 -B docs/reviews/2027-01-01-project-wide/probes/lang_catalog.py`는 번역표 정렬 함수를 메모리에서 호출한다. `python3 -B tests/localization_catalog_tests.py LocalizationCatalogTests`는 3건 모두 통과했다. 실제 커밋 훅은 실행하지 않았다.
- `python3 -B docs/reviews/2027-01-01-project-wide/probes/lang_numbers.py`는 제품의 시간·BPM 분석, 범위 정렬, 입력 변경 함수와 번역 구현을 임시 파일에서 컴파일한다. BPM 목록 조회와 화면 갱신은 비워 두고 칸의 새 문자열 끝에 다음 글자를 붙였다. 전체 화면·DB·오디오 서비스 실행 결과는 포함하지 않았다.
- 기기별 키보드·화면 읽기·네트워크 번역은 실행하지 않았다. 클립보드와 개인 파일은 사용하지 않았다.
