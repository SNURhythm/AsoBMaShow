# 설정과 입력을 고쳐도 기존 기록을 열 수 있게 하려면

이 범위에서 **점수나 리플레이를 다시 저장할 이유는 없다.** 가장 큰 위험은 작은 설정 오류 하나를 프로필 전체의 오류로 처리하는 것이다. 그렇게 바꾸면 점수와 리플레이가 멀쩡해도 해당 프로필로 전환하거나 백업을 가져올 수 없다. 레인 너비와 배경 선택은 기존 사용자가 보던 화면과 입력 위치를, 재생 목록은 이름과 곡의 연결을 보존해야 한다.

## 오류가 난 설정만 분리해서 읽기

현재 [프로필 설정 버전은 8](../../../../src/AppSettingsStore.h#L20)이다. [일반 JSON 로더](../../../../src/VersionedJson.cpp#L76)는 버전이 생략되면 0부터 [기존 이관 순서](../../../../src/AppSettingsStore.cpp#L1573)를 적용한다. 설정값 하나가 범위를 벗어나면 [진단을 남겨도 로드에 성공할 수 있다](../../../../src/AppSettingsStore.cpp#L1685). 이 처리를 유지해야 [프로필 활성화](../../../../src/PlayerProfileManager.cpp#L759)와 [가져오기](../../../../src/ProfileArchive.cpp#L1417)가 함께 가능하다.

수정 시에는 다음 범위를 구분한다.

- 읽을 수 있는 설정 문서에서 값 하나만 잘못됐다면 해당 키와 배열 위치에 진단을 남기고 `Loaded`를 유지한다. 원본 파일은 읽기만 한다. [전체 설정 저장](../../../../src/AppSettingsStore.cpp#L1729)은 객체를 다시 직렬화하므로 다른 항목을 저장해도 잘못된 원문이 사라질 수 있다. 명시적으로 고치기 전에는 해당 필드의 원문을 보존하거나 최초 교체 직전에 원본을 별도 보관한다.
- 깨진 JSON, 지원 버전 초과, 보관 파일의 무결성 오류는 기존 실패 처리를 따른다. 단독 JSON과 달리 [보관 파일](../../../../src/ProfileArchive.cpp#L1436)은 구성 파일의 버전이 명시돼 있고 목록의 버전과 같아야 한다. 원본에서 대조를 마친 뒤 [가져오기 작업 폴더](../../../../src/ProfileArchive.cpp#L2072)에서만 필요한 변환을 한다.
- [옛 프로필 보관 파일 예제](../../../../tests/profile_archive_tests.cpp#L2670)의 설정 버전 0, 현행 버전 8, 별도 설정 파일의 버전 생략을 나눠 확인한다. 오류가 한 칸에만 있는 경우에도 원래 프로필의 시도 ID와 리플레이 연결이 열리고, [미래 버전과 손상 문서](../../../../tests/profile_archive_tests.cpp#L2486)는 그대로 거절되어야 한다.

### [S05](../settings.md#s05) 자동 저장 인덱스와 리플레이 파일

`autoSaveReplay`는 [정수 네 개](../../../../src/AppSettings.h#L239)로, [스킨 이벤트 321~324](../../../../src/music_select/MusicSelectEventController.cpp#L383)가 각 값을 0~10으로 순환시킨다. [선곡](../../../../src/music_select/MusicSelectPropertyProjection.cpp#L768), [플레이](../../../../src/skin/beatoraja/PlaySkinStateBridge.cpp#L2273), [결과](../../../../src/skin/beatoraja/ResultSkinStateBridge.cpp#L827)에서 이 숫자를 스킨에 전달한다. [리플레이 화면의 재생·내보내기 설정](../../../../src/AppSettingsStore.cpp#L1278)은 별개다. 네 칸으로 실제 리플레이 파일을 삭제하거나 보존 여부를 결정하는 경로는 확인되지 않았다.

현재 [배열 일괄 변환](../../../../src/AppSettingsStore.cpp#L99)은 [합성 입력](../probes/opt_store.cpp#L51)의 소수와 큰 정수를 10과 1로 바꿔 버린다. 각 위치에서 원래 숫자가 정수이고 0~10인지 확인한 후 대입한다. 예를 들어 `[10,10.75,4294967297,3]`은 실행 중에만 `[10,0,0,3]`으로 읽고 두 오류 위치를 알린다. 잘못된 칸을 빼서 뒤의 선택을 앞으로 당기지 않는다. [정상 배열 왕복](../../../../tests/app_settings_store_tests.cpp#L542)과 함께 파일이 없는 결과도 목록에 남는지 확인한다. 잘못된 숫자가 이미 1로 바뀌어 저장됐다면 사용자가 직접 선택한 1과 구별할 수 없다.

### [S18](../settings.md#s18) 현재의 재생 방식과 과거 시도의 방식

[정수에서 열거형으로 변환](../../../../src/AppSettingsStore.cpp#L109)한 뒤에는 [8비트 재생 방식](../../../../src/audio/PlaybackRate.h#L8)의 257과 -255가 모두 1이 된다. [기존 실험](../probes/opt_numeric.cpp#L6)은 게임과 음악 플레이어 설정을 각각 읽었다. 프로필의 `selectedPlaybackMode`와 `musicPlayerPlaybackMode`를 독립적으로 검사하고 정수 0은 Pitch Shift, 1은 Time Stretch로 유지한다. 범위 밖이면 변환 전에 해당 항목만 기본값 0으로 처리한다. 재생 속도는 별도 백분율로 [50~200%의 5% 단위](../../../../src/AppSettings.cpp#L593)를 유지한다. 키가 없는 [구형 설정의 기본값은 100%와 Pitch Shift](../../../../tests/app_settings_store_tests.cpp#L1996)다.

기록을 사용할 때는 어떤 값이 기준인지 구분한다.

| 동작 | 기존 기준과 회귀 조건 |
| --- | --- |
| 저장된 단일 곡 재생 | [결과에 저장된 속도와 방식](../../../../src/ScoreProvenance.cpp#L259)을 [리플레이 설정과 대조](../../../../src/replay/ReplaySetupProvenance.cpp#L106)하고 [시작 옵션을 복원](../../../../src/scene/play/GamePlayStartOptions.h#L411)한다. 프로필이 100%·Pitch Shift여도 [75%·Time Stretch 기록](../../../../tests/gameplay_playback_startup_tests.cpp#L288)은 그대로 재생해야 한다. |
| 코스 재생 | [스테이지의 기록을 복원한 뒤](../../../../src/scene/play/GamePlayStartOptions.h#L646) [코스 공통 규칙](../../../../src/CoursePlaySession.h#L23)의 100%·Pitch Shift를 적용한다. 일반 곡 배속이나 설정 복구 결과를 코스에 복사하지 않는다. |
| 고스트 대결과 새 자동 플레이 | [고스트 대결](../../../../src/scene/MusicSelectSceneRecords.cpp#L208)은 상대 기록을 읽되 [새 시도의 배속](../../../../src/scene/MusicSelectGhostBattle.h#L28)을 따로 받는다. [새 자동 플레이](../../../../src/scene/MusicSelectSceneRecords.cpp#L390)도 현재 설정을 쓴다. 새 시도의 방식이 바뀌어도 상대 기록의 판정과 원본은 바뀌지 않아야 한다. |

[리플레이 확장의 숫자 해석](../../../../src/replay/BeatorajaReplayCodec.cpp#L591)은 별도 코드다. 여기에 프로필의 기본값 복구를 적용하면 저장된 시도의 사실을 추정하게 된다. 위 수정에서는 리플레이의 규칙 버전, 옵션 대조, 무결성 검사를 유지한다. 설정 오류를 근거로 과거 시도를 재판정해 공식 기록이나 IR에 다시 올리지 않는다.

## 예전 레인 위치와 배경 선택 유지

### [S01](../settings.md#s01) 키가 없는 세 모드의 너비

현재 [12개 모드](../../../../src/settings/BuiltInNotes.h#L21) 중 9K·24K·48K는 [너비를 읽으면 항상 8](../../../../src/AppSettings.cpp#L615)이고 [저장할 필드가 없다](../../../../src/AppSettingsStore.cpp#L715). 따라서 예전 세로 프로필에 [세로 기본값 9.5](../../../../src/settings/PresentationGeometryPolicy.h#L15)를 그대로 적용하면 첫 실행부터 [터치 레인 계산](../../../../src/input/RhythmInputHandler.cpp#L604)이 달라질 수 있다. 사용자가 과거에 입력했으나 저장되지 않은 너비는 알아낼 수 없다.

**제안**은 `presentations.landscape`와 `presentations.portrait`에 `playAreaWidth9K`, `playAreaWidth24K`, `playAreaWidth48K`를 선택 필드로 추가하는 것이다. 다른 너비와 같은 실수 단위를 쓰며 가로 범위 4~12, 세로 범위 2~16을 유지한다. 이 변경만으로 프로필 버전을 올릴 필요는 없다.

1. 옛 파일을 읽을 때 세 모드의 두 방향 초기값만 8로 둔 뒤 명시된 키를 읽는다. [방향 블록이 없는 JSON](../../../../src/AppSettingsStore.cpp#L1526)과 [옛 설정 파일 변환](../../../../src/PlayerProfileManager.cpp#L1314)에도 같은 처리를 적용한다. 새 프로필 생성과 사용자가 요청한 초기화에는 가로 8, 세로 9.5를 쓴다.
2. 가로·세로 복사에는 [선택한 모드만 바꾸는 규칙](../../../../src/settings/AppearanceSections.h#L20)을 적용한다. 세로 15를 가로로 옮기면 가로만 12가 된다. [스크래치 없는 모드의 연동을 해제할 때 복원할 값](../../../../tests/app_settings_store_tests.cpp#L2745)과 다른 아홉 모드의 키를 보존한다.
3. [너비 변경 실험](../probes/opt_store.cpp#L10)에 옛 파일 읽기, 변경 없는 저장, 11 지정, 재로드, 복사, 초기화를 추가한다. [구버전 저장기](../../../../src/AppSettingsStore.cpp#L715)는 새 필드를 다시 쓰지 않으므로 구버전으로 돌아가 저장하면 추가된 세 모드의 값이 사라질 수 있다. 복귀 전 새 설정 사본을 보관해야 그 값을 복원할 수 있다.

너비는 [영상 출력](../../../../src/ReplayVideoExporter.cpp#L446)에도 반영된다. 과거 플레이의 화면은 달라질 수 있지만 [재판정은 저장된 논리 입력과 키 모드](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L296)를 쓴다. [터치 표시 좌표](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L571)를 새 너비로 레인에 다시 배정하지 않는다. 같은 리플레이의 입력 시각·판정 수·점수와 원본 바이트가 너비 변경 전후에 같아야 한다.

### [S02](../settings.md#s02) 한쪽 값에서 다른 쪽을 복원할 수 없는 배경 설정

[실제 재생 설정](../../../../src/scene/SettingsSceneLayout.cpp#L1308)과 [스킨 이미지 72·73](../../../../src/music_select/MusicSelectPropertyProjection.cpp#L754)은 표현할 수 있는 상태 수가 다르다. [현행 로더](../../../../src/AppSettingsStore.cpp#L1387)는 누락된 인덱스만 유도한다. [명시한 인덱스를 별도로 유지하는 기존 테스트](../../../../tests/app_settings_store_tests.cpp#L813)도 있다.

| 필드 | 읽기와 다음 선택에 쓸 기준 |
| --- | --- |
| `bgaEnabled`와 `skinBgaMode` | 꺼짐은 2, 켜짐은 0이다. 켜짐과 함께 저장된 AUTO 1은 1로 유지한다. 켜짐만으로 0과 1을 구분할 수 없다. |
| `bgaDisplayMode`와 `skinBgaExpandMode` | [저장값](../../../../src/AppSettings.h#L35)의 Stretch 2는 스킨 0, Fit 0과 Fill 1은 스킨 1, NoExpand 3은 스킨 2에 대응한다. 스킨 1만 보고 실제 Fill을 Fit으로 바꾸면 화면 잘림 방식이 바뀐다. |

불일치가 있는 예전 파일은 어느 화면에서 마지막으로 바꿨는지 알 수 없다. 실제 재생값을 유지하고, **스킨 표시와 다음 순환의 시작값**만 위 기준으로 함께 계산하는 방안을 권한다. [옛 설정 파일](../../../../src/AppSettings.cpp#L760)은 스킨 인덱스 없이 재생값만 읽으므로 같은 대응을 사용한다. 설정에서 한쪽을 직접 바꾸면 그 쌍만 저장하고 [스킨 이벤트와 단축키](../../../../src/music_select/MusicSelectEventController.cpp#L282)는 서로 다른 순환·토글 동작을 유지한다.

[기존 실험](../probes/opt_store.cpp#L31)의 꺼짐·늘이기와 스킨 0·1 조합은 화면에서 2·0을 가리켜야 한다. 두 스킨 이벤트를 각각 정방향으로 한 번 실행하면 0·1로 이동한다. 대조군으로 AUTO·Fill을 저장하고 다른 옵션만 바꾼 뒤 [AUTO 유지](../../../../tests/music_select_event_controller_tests.cpp#L63)와 [Fill 유지](../../../../tests/app_settings_store_tests.cpp#L796)를 확인한다.

## [H23](../localization.md#h23) 공백으로만 된 재생 목록도 기존 ID로 열기

[합성 문자열 실험](../probes/lang_numbers.py#L56)에서 이름의 U+3000과 U+00A0은 일반 공백과 달리 남았다. [목록 테이블](../../../../src/repositories/MusicPlaylistRepository.cpp#L1050)은 이름에 고유 제약을 두고 곡은 `playlist_id`에 연결한다. [목록 생성](../../../../src/repositories/MusicPlaylistRepository.cpp#L1145)은 빈 이름을 `My Playlist`로 바꾸며 같은 이름이 이미 있으면 그 ID를 돌려준다. 따라서 공백 제거 규칙을 바꾼 뒤 옛 이름을 이 함수로 다시 찾으면 다른 목록의 ID를 얻을 수 있다. [여러 곡을 함께 저장하는 경로](../../../../src/repositories/MusicPlaylistRepository.cpp#L1891)는 그 ID에 곡을 추가한다. 이런 혼동은 수정 방식에 따른 위험이며 기존 실험은 문자열 변환까지만 확인했다.

- 기존 행은 [원본 이름과 ID](../../../../src/repositories/MusicPlaylistRepository.cpp#L1242)로 읽는다. 이름 전체가 공백인 경우 화면에서만 ‘이름 없는 목록 #17’처럼 구별한다. 목록 선택과 곡 추가는 ID를 쓰고 표시용 이름을 저장소에 돌려주지 않는다.
- 신규 작성 시 화면과 저장소가 같은 기준으로 공백뿐인지 판별한다. [생성 시 자동 이름](../../../../src/scene/MusicPlayerScene.cpp#L3057), [대기열 복사 시 중복 없는 이름](../../../../src/scene/MusicPlayerScene.cpp#L3016), [이름 변경 시 빈칸 거절](../../../../src/repositories/MusicPlaylistRepository.cpp#L1184)을 구분한다. 다른 이름의 내부 공백이나 유니코드 표현은 그대로 둔다.
- [목록 저장 테스트](../../../../tests/music_playlist_repository_tests.cpp#L227)에 전각 공백, 줄바꿈 방지 공백, `My Playlist` 세 목록을 함께 둔다. 목록별 곡 순서와 선택 ID를 읽고 다시 연 뒤 대조한다. 한 목록만 명시적으로 개명하고 다른 목록과 이름이 겹치면 [H27](../localization.md#h27)의 안내만 번역하고 데이터는 보존한다.

## 이미 저장된 값과 다음 조작 구분

다음 사례는 새 동작을 고치면 된다. 과거에 의도와 다르게 저장된 값을 추정해 일괄 복원할 근거는 없다.

- **[S04](../settings.md#s04) 표 선택**은 [모드별 256개와 URL당 4,096바이트](../../../../src/AppSettings.cpp#L425) 한도를 선택 전에 검사한다. [공통 키에서 5K·7K로 옮기는 기존 처리](../../../../src/AppSettingsStore.cpp#L1418)와 [사용자 지정·빈 목록·모드별 우선순위](../../../../tests/app_settings_store_tests.cpp#L3137)를 유지한다. 저장되지 않은 257번째 URL을 추측해 켜면 [입력 프로필 선택](../../../../src/scene/play/GamePlayScene.cpp#L3496)이 바뀔 수 있다. [S03](../settings.md#s03)은 미리보기만 [플레이의 빈 레인 표시 설정](../../../../src/scene/play/GamePlayScene.cpp#L3737)을 따르게 한다.
- **[S06](../settings.md#s06) 코스 제약과 [S07](../settings.md#s07) 보조 경고**는 선곡에서만 처리한다. [코스 시작 시 보조 해제와 배치·롱노트 제한](../../../../src/scene/CourseGameplaySessionBuilder.cpp#L19), [고정 BPM의 단독 GUIDE를 제외하는 점수 처리](../../../../src/ScoreProvenance.cpp#L1161)는 이미 적용된다. [수정 전 프로필에 저장된 배속과 표시 시간](../../../../src/scene/MusicSelectScene.cpp#L4515)을 일반 곡에 남겨 두고 NO SPEED 코스의 잠긴 조작만 막는다. 기존 램프를 다시 계산하지 않는다.
- **[S12](../settings.md#s12) 재배치와 [H11](../localization.md#h11) 편집 종료**에서 초안의 단위와 편집 대상을 보존한다. [그린 넘버 600은 1,000ms와 1,001ms 모두에 대응](../../../../tests/app_settings_store_tests.cpp#L1777)하므로 바뀌지 않은 편집에는 [기존 밀리초 유지 처리](../../../../src/scene/SettingsSceneShared.h#L709)를 쓴다. [레인 커버](../../../../src/scene/SettingsSceneLayout.cpp#L451)는 입력 250이 SUDDEN+에서는 25%, HIDDEN+와 LIFT에서는 비율 0.25다. 중복 제출을 없애면서 저장 단위를 바꾸지 않는다.
- **[S08](../settings.md#s08)~[S13](../settings.md#s13)의 화면 복원과 장치 변경**은 실행 상태, 편집본, 마지막 저장본을 구분해 알리고 [같은 활성 프로필](../../../../src/ProfileSettingsPersistenceCoordinator.cpp#L824)에서만 쓰기를 재시도한다.
- **[H30](../localization.md#h30) 안내 재실행**에서 이미 `ko`로 저장된 경우 자동 선택이 덮였는지 직접 고른 것인지 알 수 없다. [앱 공용 상태 버전 1](../../../../src/ApplicationUiState.h#L17)의 `language`를 그대로 넘기고 선택 없이 다시 건너뛰면 보존한다. [언어 키가 없으면 system](../../../../tests/application_ui_state_store_tests.cpp#L91)을 유지한다. [H15](../localization.md#h15)의 기기 언어 변경에는 자동 선택만 [다시 해석](../../../../src/i18n/PlatformLocale.h#L13)한다. [H09](../localization.md#h09)·[H10](../localization.md#h10)은 실패 시 이전 선택을 표시하고 성공한 선택의 중복 저장만 생략한다. [첫 실행의 중국어 선택](../../../../tests/newcomer_tutorial_view_tests.cpp#L107)과 재실행을 구별한다.
- **[H05](../localization.md#h05) 문자 삭제와 [H08](../localization.md#h08) 검색**은 [원문상의 이동 경계](../../../../src/view/TextInputBox.cpp#L234)와 [비교용 문자열](../../../../src/scene/SettingsSearch.h#L86)만 바꾼다. 같은 글자로 보이는 두 저장 이름을 합치지 않는다. [H18](../localization.md#h18)·[H19](../localization.md#h19)의 숫자는 [목록 조회 조건](../../../../src/repositories/ChartRepositoryQueries.cpp#L705)이고 [H20](../localization.md#h20)·[H21](../localization.md#h21)의 예약은 [현재 실행의 마감 시각](../../../../src/audio/MusicPlayerService.cpp#L1195)이다. 과거 채보나 기록의 시간 단위와 무관하다.
- **[M01](../media.md#m01)~[M06](../media.md#m06) 포인터 입력**은 [목록 선택](../../../../src/view/RecyclerView.h#L111)과 [하위 버튼](../../../../src/view/Button.cpp#L458)의 현재 접촉을 다룬다. 데이터가 교체되거나 버튼이 숨겨지면 진행 중인 누름을 취소한다. [저장 공간 행](../../../../src/scene/StorageManagementScene.cpp#L234)에서 스크롤이 선택을 바꾸지 않는지 확인한다. 이 변경을 과거 리플레이 입력이나 게임 플레이의 다중 터치에 적용하지 않는다.
