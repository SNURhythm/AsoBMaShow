# 설정 저장·옵션·미리보기·화면 방향

[저장과 선곡 이벤트](probes/opt_store.cpp), [화면 복원과 저장 실패](probes/opt_display.cpp), [미리보기 차트](probes/opt_preview.cpp), [숫자 변환](probes/opt_numeric.cpp)을 임시 폴더에서 실행했다. 재현 결과는 실제 설정 객체·저장소·이벤트 처리기·생성 차트와 테스트용 오디오·화면 장치에서 관찰했다. 화면 조작과 렌더링 결과는 코드로 추적했으며 실제 기기와 프로필은 사용하지 않았다.

<a name="s01"></a>

## S01 · P2 · 재현 · 9K·24K·48K의 레인 너비를 바꿀 수 없다

[모드 목록](../../../src/settings/BuiltInNotes.h#L21)에 있는 12종 모두 [레인 탭](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L163)에서 [너비 입력·증감·초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L55)를 제공한다. [쓰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.cpp#L640)는 9·24·48에서 아무 일도 하지 않고 [읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.cpp#L615)는 항상 8을 반환한다. [저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L715)과 [방향 간 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/settings/AppearanceSections.h#L35)에도 세 모드가 빠졌다.

[모드별 실험](probes/opt_store.cpp#L10)에서 가로·세로 각각 11을 지정하자 세 모드만 8, 다른 9종은 11이었다. 세로의 [기본 너비](../../../src/settings/PresentationGeometryPolicy.h#L15)는 9.5다. [플레이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3732)와 [미리보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L56)가 같은 값을 쓴다. 모드별 저장 공간을 일원화하고 두 방향 모두에서 12종의 변경·재로드·복사·초기화를 검증한다.

<a name="s02"></a>

## S02 · P2 · 재현 · 배경 설정을 바꿔도 스킨 선곡의 BGA 표시와 다음 선택은 이전 상태를 따른다

[배경의 재생·화면 비율](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L1308)은 실제 재생 값만 바꾼다. [선곡 이미지 72·73](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectPropertyProjection.cpp#L754)은 별도의 두 값을 쓴다. [파일 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L1387)는 두 인덱스가 누락된 경우에만 재생 값에서 유도한다. 두 쌍이 있는 파일을 저장하고 읽어도 어긋난 채로 남는다.

[실험](probes/opt_store.cpp#L31)에서 기본값에 화면과 같은 대입으로 꺼짐·늘이기를 설정한 뒤 저장하고 다시 읽었다. 인덱스는 켜짐·맞춤(0·1)이었다. [스킨 이벤트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectEventController.cpp#L285)를 한 번씩 순방향으로 실행하자 자동·확장 안 함(1·2)이 됐다. [단축키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/music_select_event_controller_tests.cpp#L60)는 재생 여부를 읽어 이 문제를 피한다. 설정에서 명시적으로 바꾼 항목의 인덱스도 함께 갱신하고 AUTO와 채우기의 서로 다른 표현은 유지한다. 구형 설정 이관과 스킨→설정→스킨 왕복을 검증한다.

<a name="s03"></a>

## S03 · P2 · 코드 · 빈 스크래치 레인을 표시하도록 바꿔도 미리보기에서는 숨긴다

[5K·7K의 빈 스크래치 숨기기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L111)는 [미리보기에서도 편집](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L787)할 수 있다. 그러나 [미리보기 구성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L62)은 선택한 키 모드가 음수이면 항상 숨김을 전달한다. [추가 설정 반영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreviewAuthority.h#L16)도 이 값을 바꾸지 않는다. 같은 모드의 [플레이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3737)와 [영상 내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/ReplayVideoGameplayPreflight.cpp#L86)는 저장된 선택을 읽는다.

미리보기에서 해당 모드를 고르는 동작과 빈 레인 표시를 분리한다. 가로·세로에서 스크래치 없는 5K와 7K 각각의 켜기·끄기를 검사하고 [표시 레인과 터치 위치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/builtin_renderer_characterization_tests.cpp#L3853)가 함께 변경되는지 확인한다.

<a name="s04"></a>

## S04 · P3 · 재현 · 257번째 스크래치 없는 표를 선택하면 체크만 남고 설정은 사라진다

[표 선택 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L279)은 URL을 추가한 직후 체크하고 저장한다. [저장 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L855) [정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.cpp#L425)에서 256개를 초과하는 URL과 4,096바이트를 넘는 URL은 버린다. [저장 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileSettingsPersistenceCoordinator.cpp#L850) 때 활성 설정도 정리본으로 교체되지만 그 버튼을 갱신하지 않는다. [플레이 적용 조건](../../../src/ScratchlessGameplayPolicy.h#L22)에는 URL이 남아 있어야 한다.

[실험](probes/opt_store.cpp#L33)에서 서로 다른 짧은 URL 257개를 저장하면 성공하고, 256개만 복원되며 진단은 0개다. 기본 선택된 표도 개수에 포함된다. 제한을 선택 전에 알리고 최종 저장된 값으로 체크 상태를 그린다. 255·256·257개, 중복·긴 URL과 해제 후 재선택을 검증한다.

<a name="s05"></a>

## S05 · P3 · 재현 · 잘못된 리플레이 자동 저장 인덱스가 다른 숫자로 조용히 변환된다

[자동 저장 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L1258)은 정수 4개짜리 배열이라 [개별 정수의 범위 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L42)를 지나 [일괄 형변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L99)한다. [선곡 이벤트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectEventController.cpp#L388)가 사용하는 유효 인덱스는 0~10이다. [선곡 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectPropertyProjection.cpp#L770)에는 검증 없이 넘긴다.

[합성 파일](probes/opt_store.cpp#L51)의 `[10.75,-5,4294967297,13]`이 진단 없이 `[10,-5,1,13]`으로 읽혔다. 관찰된 영향은 스킨 설정값에 한정된다. 실제 리플레이 파일 삭제·저장을 의미하지 않는다. 원래 숫자의 정수 여부와 범위를 원소별로 확인하고, 잘못된 슬롯만 진단과 함께 기본값으로 복구한다.

<a name="s06"></a>

## S06 · P2 · 코드 · 스킨 선곡에서 코스가 금지한 옵션을 바꾸면 다른 곡의 설정까지 바뀐다

스킨 선곡에서 단위인정·랜덤 코스를 선택하고 [옵션을 열면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4469) [일반 프로필 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4403)을 표시하고 개별 차트의 롱노트 고정만 고려한다. [보조 옵션·배속·표시 시간 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4510)은 전역 설정에 저장된다. [기본 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4841)은 같은 상황에서 [배속과 제한 옵션을 잠근다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L5075). 문서에도 [NO SPEED 코스에서 저장된 표시 시간을 유지](../../features/settings-and-user-interface.md#L31)한다고 명시한다.

실제 [코스 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2439) 시 [보조 기능은 꺼지고 롱노트와 배치는 코스 제약을 따르며](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/CourseGameplaySessionBuilder.cpp#L19) [배속도 고정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2785)된다. 양쪽 선곡에서 코스별 표시 값과 변경 가능 여부를 같은 함수로 결정하고 저장 직전에도 확인한다. 두 종류의 코스에서 조작 후 일반 곡으로 돌아왔을 때 이전 프로필 설정이 남는지 검증한다.

<a name="s07"></a>

## S07 · P3 · 코드 · 고정 BPM 곡에서 BPM GUIDE만 켜도 보조 판정 경고가 나온다

배속 100%로 고정 BPM 곡을 선택하고 BPM GUIDE만 켜면 [옵션 제목](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/PlayOptionsPanelView.cpp#L510)에 [LIGHT ASSIST EASY](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L1193)가 붙는다. [기본 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4833)과 [스킨 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4413) 모두 저장값을 전달한다. [점수 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ScoreProvenance.cpp#L1161)은 [고정 BPM에서 단독 GUIDE를 제외](../../../src/AssistOptionUtils.h#L76)하므로 [규칙](../../features/settings-and-user-interface.md#L35)대로 처리된다. 확인된 영향은 안내에 한정된다.

체크 표시는 유지하고 경고에만 선택한 차트의 유효 보조 판정을 쓴다. BPM 변화 유무, GUIDE 단독·DRAG 병용, 100%·변속 재생을 조합해 제목과 기록 조건의 일치를 확인한다.

<a name="s08"></a>

## S08 · P2 · 재현 · 화면 자동 복원이 실패해도 이전 설정으로 돌아왔다고 안내한다

[전역 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1252)가 먼저 만료를 처리하고 결과를 로그에만 쓴다. [백그라운드 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1076)도 같다. [실제 백엔드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L731)가 복원 실패를 반환할 수 있는데 [관리자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/DisplaySettingsManager.cpp#L217)는 재시도 불가능한 실패도 [대기 목록에서 지운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/DisplaySettingsManager.cpp#L373). 이어 [설정 세션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L546)이 같은 처리를 하면 결과가 비어 있다. [시간 만료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L257)와 [포커스 상실](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L351)의 기본 안내 문구가 모두 복원 성공을 가리킨다.

[기존 가짜 장치를 사용한 실험](probes/opt_display.cpp#L9)에서 두 사건 각각 성공·실패를 주입했다. 네 경우 모두 설정 세션 결과 없음, 확인 창 종료, 저장 0회였다. 실패한 두 경우에만 실행 상태가 이전 값과 달랐다. 전역에서 받은 최종 결과를 설정 화면까지 전달하거나 한 곳에서만 처리한다. 자동 복원 성공·재시도·영구 실패에 따라 실제 상태와 안내가 일치하는지 검사한다.

<a name="s09"></a>

## S09 · P2 · 코드 · 시간 만료로 화면 설정이 복구돼도 드롭다운에는 취소된 값이 남는다

해상도 변경 없이 VSync나 안티앨리어싱을 바꾸고 15초를 넘긴다. [자동 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L269)는 편집본만 원래 값으로 덮고 [확인 창만 닫는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L835). [창 크기가 같으면 화면을 재구성하지 않는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L240). [수동 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L903)와 달리 [선택 표시 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L805)이 없다. 보이는 값 그대로 다시 적용해도 실제로는 복원된 편집본을 보낸다.

자동 복원 후에도 선택 컨트롤을 갱신한다. 창 크기가 그대로인 경우 시간 만료·포커스 상실·수동 취소 후 드롭다운과 편집본, 실행 상태가 모두 일치하는지 검증한다.

<a name="s10"></a>

## S10 · P3 · 재현 · 15초가 지난 뒤에도 만료 처리가 실행되기 전까지 화면 설정을 확정할 수 있다

[남은 시간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L575)이 0이어도 [유지 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L512)와 [관리자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/DisplaySettingsManager.cpp#L335)는 시각을 검사하지 않는다. [16초 전에 시작한 미리보기](probes/opt_display.cpp#L29)를 다음 만료 처리 전에 확정하니 남은 시간 0, 적용 성공, 저장 1회였다. 실제 앱에서는 [프레임 시작의 만료 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1252)과 [이벤트 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1514) 사이에 마감 시각을 지나는 경우에 해당한다. 특히 데스크톱 [1 FPS 옵션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L320)에서도 [프레임 대기 중 입력을 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2069)한다.

확정 직전에도 동일한 시계로 마감을 확인한다. 시각을 주입해 15초 직전·정각·직후에 만료 처리와 클릭 순서가 달라도 결과가 같은지 검사한다.

<a name="s11"></a>

## S11 · P2 · 재현 · 오디오·화면 설정 파일을 쓰지 못해도 저장 성공으로 안내한다

[저장 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L883)는 로그만 남기고 [세션 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L202)으로 실패를 돌려주지 않는다. [화면 설정 확정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L512)과 [오디오 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L415)은 장치 적용 결과만 반환한다. 메시지가 비어 있으면 [오디오](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L97)와 [화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L119) 모두 저장 완료를 표시한다.

[실험](probes/opt_display.cpp#L37)에서는 임시 폴더의 일반 파일 아래에 설정 경로를 지정했다. 파일 저장은 두 번 실패했지만 두 적용 결과는 모두 성공이고 메시지는 비어 있었다. 다시 실행하면 변경이 사라질 수 있다. 장치 적용 결과와 파일 저장 결과를 구분해 안내하고 재시도를 제공한다. 같은 실패 주입 후 재시도와 재로드까지 검증한다.

<a name="s12"></a>

## S12 · P2 · 코드 · 같은 화면 방향에서 창 크기나 출력 경로가 바뀌면 입력 중인 값이 사라진다

표시 시간 입력란에 새 숫자를 입력한 뒤 편집을 끝내기 전에 창을 같은 방향으로 늘리거나 유선·블루투스 출력 사이를 전환한다. [입력 완료 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L336)에서만 [실제 값이 바뀐다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L950). [방향 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L198)은 선택된 입력을 먼저 종료하지만 [일반 크기 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L239)과 [오디오 경로 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L242)은 스크롤 위치만 보존하고 [기존 뷰를 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L69)한다. 오디오 경로 변경을 보류하는 대상은 보정 중이거나 두 오프셋 입력란이 선택된 경우다.

[입력란 소멸자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L133)는 [완료 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1211)을 호출하지 않는다. 화면 재구성 전에 편집 문자열과 선택 위치를 보존하거나 같은 설정에 먼저 확정한다. 표시 시간·배경 밝기·음량의 미완료 편집에 크기 변경, 안전 영역 변경, 출력 경로 변경을 각각 적용해 값과 포커스를 확인한다.

<a name="s13"></a>

## S13 · P3 · 코드 · 현재 오디오 장치나 모니터를 다시 고르기만 해도 세부 값이 초기화된다

[선택된 항목도 활성 상태](../../../src/view/DropdownView.cpp#L395)이며 [기존 ID와 같아도 선택 콜백을 실행](../../../src/view/DropdownView.cpp#L315)한다. 현재 장치를 다시 누르면 [샘플레이트·버퍼 크기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L362)가 모두 0이 되고 현재 모니터를 다시 누르면 [해상도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L546)가 목록의 첫 항목으로 바뀐다. 예를 들어 96 kHz·64 프레임을 편집하던 사용자가 같은 장치를 다시 고르고 적용하면 두 선택이 사라진다. 적용 전에는 편집본만 바뀐다.

장치 ID가 실제로 바뀔 때만 종속 항목을 다시 고른다. 동일 항목 재선택, 다른 장치 선택, 지원하지 않는 값 복구를 분리해 검사한다.

<a name="s14"></a>

## S14 · P3 · 코드 · 세로 화면의 오디오·디스플레이 드롭다운이 없는 탭 열의 너비까지 차감한다

[세로 레이아웃](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L2380)은 탭을 위로 보내고 카드에 본문 폭을 제공한다. [오디오](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L460)와 [디스플레이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L661)는 생성 직후부터 [모든 방향에서 왼쪽 탭 열을 빼고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L778) [버튼과 메뉴 너비를 덮어쓴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L47).

가령 [기본 세로 치수](../../../src/scene/SettingsSceneShared.h#L137)에서 논리 폭 720, 높이 1,280, 좌우 안전 여백 0이면 본문 656, 스크롤 여백과 카드 안쪽 여백을 뺀 폭 600이다. 갱신 시 164와 간격 20을 더 빼서 416만 배정한다. 긴 장치 이름을 표시할 공간이 줄어든다. 카드가 받은 실제 가용 폭을 재사용하고 가로·세로 전환과 메뉴 개폐 후 수치를 검증한다.

<a name="s15"></a>

## S15 · P3 · 재현 · 미리보기 차트에 투명 노트가 없어 표시 설정을 레인에서 확인할 수 없다

[투명 노트의 스타일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneControls.cpp#L1162)과 [표시 여부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L1506)를 바꿀 수 있다. [미리보기 투영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L310)도 이 설정을 받지만 [차트 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsPreviewChart.cpp#L80)에는 해당 노트가 없다. [12종 차트 전체를 조사](probes/opt_preview.cpp#L8)한 결과 모드별 총 노트 수는 48~624개이고 투명 노트는 모두 0개였다. 정적 편집 샘플과 별개로 실제 스크롤 중의 모양은 검증할 수 없다.

[미리보기의 노트 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L117)는 투명 노트를 포함하고 [플레이 판정용 배열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplayDefinition.cpp#L155)은 제외한다. 따라서 [배열 위치를 그대로 대응시키는 코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L480)부터 분리하고 일반 미리보기의 빈 위치에 샘플을 넣는다. 표시 여부에 따라 투영 결과만 바뀌며 판정용 총 노트 수와 이후 노트의 상태가 유지되는지 검사한다.

<a name="s16"></a>

## S16 · P3 · 코드 · 미리보기와 보정을 처음 열 때 플레이 시뮬레이션을 두 번 만든다

[미리보기 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L158)이 [시뮬레이션 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L965)를 통해 렌더러를 만들고 [첫 HUD 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L237)를 한다. 이후 시작 함수가 같은 HUD 초기화를 다시 호출한다. [초기화 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L798)은 플레이 정의와 판정·게이지·이벤트 기록용 버퍼를 다시 만들고, 자동 재생이면 이벤트 목록도 다시 만든다. 일반 미리보기의 샘플 판정 이벤트도 두 번 발행한다.

[보정 진입](../../../src/scene/SettingsSceneCalibration.cpp#L45)도 같은 경로를 거친다. [실험](probes/opt_preview.cpp#L18)에서 48K·데님·32분음표 차트는 12,288개 노트였다. 생성 횟수와 노트 수를 확인했고 기기별 지연 시간은 측정하지 않았다. 초기화 책임을 한 곳으로 모으고 처음 열기·반복·모드 전환에서 생성 횟수를 각각 검사한다.

<a name="s17"></a>

## S17 · P3 · 코드 · 수동 미리보기에서 한 프레임에 터치 레이아웃을 다섯 번 만든다

자동 재생을 끄고 수동 입력을 활성화한다. 평상시 업데이트 한 번에 [입력 처리기 준비 끝](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L594)과 [바로 다음 줄](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L277)에서 각각 동기화한다. 렌더 한 번에는 [표시 설정 반영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L301), [렌더 종료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L357), [터치 라우터 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L363)에서 또 호출한다.

[레인 순서만 필요할 때도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L625) [전체 레이아웃](../../../src/scene/play/PlayfieldPresentationCoordinator.cpp#L465)을 얻는다. [내장 렌더러](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L4421)는 매번 좌표를 변환하고 레인과 스크래치 목록을 만든다. 변경 번호는 마지막 레이아웃까지 만든 뒤에야 비교한다. 먼저 변경 번호를 확인한 뒤 입력과 터치가 같은 결과를 공유하도록 한다. 정지된 배치와 회전·키 모드 변경 시 생성 횟수 및 첫 터치 위치를 확인한다.

<a name="s18"></a>

## S18 · P3 · 재현 · 잘못된 재생 방식 번호가 정상적인 타임 스트레치 옵션으로 바뀐다

[공통 열거형 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L109)가 정수를 대상 형식의 범위 검사 없이 변환한다. [재생 모드](../../../src/audio/PlaybackRate.h#L8)의 저장 형식은 8비트다. [게임](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L1416)과 [음악 플레이어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L1321) 모두 [유효성 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.cpp#L596)가 실행될 때는 원래 숫자가 사라져 있다.

[합성 파일](probes/opt_numeric.cpp#L6)에서 0·1은 그대로 유지됐고 2는 기본값 0으로 복구되며 진단이 1개였다. 그러나 257과 -255는 모두 1로 읽혔고 진단은 0개였다. 변환 전에 대상 정수형의 표현 범위와 허용된 열거값을 확인한다. 같은 읽기 함수를 쓰는 다른 열거형에도 음수·최댓값·최댓값 초과 회귀 검사를 둔다.

<a name="s19"></a>

## S19 · P3 · 측정 · 고밀도 보정에서 렌더 한 번에 노트 상태 배열 576 KiB를 새로 채운다

[매 렌더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L333) 시 [전체 노트를 담은 임시 배열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L477)을 만들고, [저장소에서 다시 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.cpp#L267)하며 각 노트의 [인덱스를 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.cpp#L218)한다. 이어 [기본 캡처](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.h#L635)가 [배열 전부를 다시 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.cpp#L431)한다. 판정 변화가 없는 프레임도 동일하다.

[합성 48K·데님·32분음표](probes/opt_preview.cpp#L18)에서 시각 모델의 노트 12,288개, 상태 하나 24바이트로 측정됐다. 두 배열의 원소 크기 합은 589,824바이트다. 초당 60회 렌더한다고 가정하면 33.75 MiB에 해당한다. 이는 배열 크기로 산출한 작업량이며 실제 프레임 시간이나 메모리 대역폭 측정은 아니다. 변경된 노트만 갱신하고 [표시용 스냅샷 공유](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.cpp#L465)를 검토한다. 긴 노트 잡기·놓기와 반복 시작의 상태 동일성, 할당 횟수를 비교한다.

<a name="s20"></a>

## S20 · P3 · 코드 · 음량만 바꿔도 모든 디스플레이의 지원 모드를 다시 조회한다

[음량 조절](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L960)이나 [오디오 메뉴 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L348)가 [전체 컨트롤 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L770)을 부른다. 오디오 모델을 만든 뒤 [진단 강제 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L725)에서 같은 모델을 다시 만든다. 화면 탭의 컨트롤이 없어도 [디스플레이 설정 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L805)을 진행한다. [고정된 화면인지 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L151)하는 단계부터 [모니터별 지원 모드 열거와 중복 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L336)가 일어난다.

오디오·화면 갱신을 분리하고 이미 만든 모델을 같은 갱신 안에서 진단에도 사용한다. 테스트 장치에 호출 횟수를 기록해 음량 조절 중 디스플레이 조회가 없고 화면 탭 진입·화면 변경 시에는 최신 정보를 반영하는지 확인한다.

## 추가 확인이 필요한 동작

- 스크래치 없는 5K를 가로에서는 5K1S에 연동하고 세로에서는 독립시켰다. [복사 실험](probes/opt_store.cpp#L19)에서 가로의 [실제 너비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.cpp#L615)는 10이지만 세로로 [복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneOrganization.cpp#L139)된 너비는 연동 전의 6이었다. [복사 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/settings/AppearanceSections.h#L35)는 모드별 원본을 읽는다. [연동 해제 시 기존 값을 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/app_settings_store_tests.cpp#L2747)하는 동작을 고려하면 원본과 현재 보이는 값 중 어느 쪽을 복사해야 하는지 명확하지 않아 확정 건수에서 제외했다.

## 검토 후 제외한 후보

- 재생 속도와 별개로 페이스메이커 미리보기는 기본 점수 차를 전달하지만 [내장 렌더러](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L5088)가 표시 모드별로 다시 계산한다.
- 미리보기에서 일반 설정의 뒤로 가기 단축키가 동작하지 않는 것은 [문서화한 입력 분리](../../features/input-and-controllers.md#L65) 및 [화면 정책](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.h#L91)과 일치한다.
- 그린 넘버 하나에 두 밀리초 값이 대응하는 경우 [입력을 바꾸지 않고 종료](../../../src/scene/SettingsSceneShared.h#L711)하면 기존 밀리초가 보존된다.
