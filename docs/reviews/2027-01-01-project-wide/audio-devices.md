# 오디오 출력 장치와 캐시

실제 출력 장치나 사용자 프로필은 열지 않았다. 장치 열기와 콜백은 가짜 구현으로 대체하고, 앱의 장치 선택·재시작·재생 경로를 확인했다.

<a name="o01"></a>

## O01 · P2 · 재현 · 출력 전환과 복원이 모두 실패하면 같은 장치를 다시 골라도 소리 없이 성공을 보고한다

[앱의 출력 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/ApplicationAudio.cpp#L27)에서 새 장치와 이전 장치를 모두 열지 못하면 [기존 장치가 제거된 채 시작 보류 플래그가 남는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/SharedAudioOutput.cpp#L263). [복원 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioDeviceManager.cpp#L202)로 재생을 멈춘 뒤에도 [상태 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/SharedAudioOutput.cpp#L247)는 마지막 요청을 반환한다. 이후 장치가 다시 열릴 수 있게 되어도 [같은 요청의 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioDeviceManager.cpp#L105)은 재시작을 생략한다. [서브믹스 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/SharedAudioOutput.cpp#L140)마저 장치가 없는데 성공할 수 있다.

[route_reopen.cpp](probes/route_reopen.cpp)에서 실제 Jukebox와 ApplicationAudio를 사용하고 bgfx는 Noop으로 초기화했다. 첫 출력 성공 후 두 번만 열기를 거부했다. `FailedStopped` 다음에 기존 기본값을 적용하자 `Applied`와 `startDevice().success=true`가 나왔지만 열기 시도는 여전히 3회, 열린 스트림은 0개였다. 다른 장치를 지정하자 4번째 열기가 성공해 1개가 됐다. 마지막 설정과 현재 출력의 가용성을 구분하고, 열기에 실패한 경우 시작 보류를 해제한다. 두 번 실패한 뒤 같은 요청으로 다시 열어 실제 콜백까지 진행하는 회귀 검사를 추가한다.

<a name="o02"></a>

## O02 · P2 · 재현 · 데스크톱에서 실행 중 연결한 출력 장치와 변경한 기본 장치를 다시 찾지 않는다

[PortAudio 장치 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L455)은 [팩터리를 생성할 때만 채운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L709). [설정 화면의 재조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L736)는 기존 목록을 복사하고 [기본 장치를 다시 열 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L736)도 생성 당시 표시된 항목을 선택한다. 실행 후 연결한 장치는 목록에 나타나지 않고 분리한 장치는 계속 남는다. 기본 장치가 A에서 B로 바뀐 뒤 명시적인 선택을 해제하면 여전히 A로 열기를 시도한다.

[route_catalog.cpp](probes/route_catalog.cpp)는 PortAudio 조회와 열기 함수를 가짜 구현으로 대체했다. 시스템 목록 2→3→1개에 앱은 계속 2개를 보고했고, 기본 장치를 0에서 1로 바꾼 뒤에도 0을 열었다. 전체 열거는 처음 한 번뿐이었다. 장치 변경이나 설정 재진입 시 활성 스트림을 보호하면서 지원 장치와 기본값을 함께 갱신한다. OS별 장치 목록 갱신 절차는 실기기 검사가 필요하다.

<a name="o03"></a>

## O03 · P2 · 재현 · 이름이 같은 출력 장치의 순서가 바뀌면 저장한 장치 ID가 다른 출력을 가리킨다

같은 호스트 API에 동일 이름의 USB 오디오 장치가 두 개 있으면 [표시 이름과 열거 순번만으로 ID를 만든다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L478). [드롭다운 라벨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L147)에도 둘을 구분할 정보가 없다. 앱을 재시작해 목록을 새로 읽어도 [저장한 ID를 그대로 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L746)하므로 다른 장치로 소리가 나간다.

[route_catalog.cpp](probes/route_catalog.cpp)에서 같은 이름의 x와 y 중 두 번째인 y를 선택하고 팩터리를 파괴했다. y, x 순서로 새 팩터리를 만들자 같은 ID가 x를 열었다. 두 라벨도 같았다. 운영체제별 영속 장치 식별자를 우선하고, 구별할 수 없는 경우에는 순번만으로 자동 복원하지 않도록 한다. 동일 이름 장치의 재연결·순서 교환·한쪽 제거를 검증한다.

<a name="o04"></a>

## O04 · P2 · 재현 · 저장한 장치를 찾지 못해 기본 출력으로 시작해도 채보 미리듣기는 없는 장치를 계속 연다

USB 장치를 뽑은 뒤 앱을 시작하면 [저장한 요청은 유지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L937)하고 [관리자가 실행 중인 기본 출력은 그대로 둔다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioDeviceManager.cpp#L99). 그런데 [기본 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1931)과 [스킨 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2122) 모두 저장한 요청을 별도 미리듣기 플레이어에 넣는다. [장치 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PreviewStreamPlayer.cpp#L296)에서 [기본값이 아닌 요청은 대체 출력을 시도하지 않는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L812). 전용 미리듣기 파일이 없거나 채보 합성을 선택하면 연주 출력은 사용 가능한데 채보 미리듣기는 매번 실패한다. [D15](audiovisual.md#d15)의 비동기 시작 실패보다 앞선 단계다.

[route_intent.cpp](probes/route_intent.cpp)에서 없는 장치 요청은 `Unsupported`였고 기본 출력은 유지됐다. 같은 합성 채보를 새로 만들어 실제 PreviewStreamPlayer에 전달하자 저장값으로는 열기에 실패하고 실행 중인 요청으로는 시작 요청을 수락했다. 두 화면의 호출 인자를 재구성한 검사로 재생 파형은 검사하지 않았다. 저장한 선호 장치는 보존하고 각 미리듣기 요청에는 현재 적용된 출력 설정을 복사한다. 분리한 장치로 시작한 경우와 장치 재시작에 실패해 기존 출력으로 돌아간 경우를 두 선곡 화면에서 검증한다.

<a name="o05"></a>

## O05 · P2 · 재현 · 스킨 음량만 바꿔도 시작할 때 열지 못한 장치로 전환을 다시 시도한다

저장한 장치가 지원 목록에는 있지만 시작 시 열기나 시작에 실패했고 기존 출력으로 복원된 경우다. [설정 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L387)은 마지막 정상 출력 위에서 음량만 바꾼다. 반면 [연주 스킨의 음량 쓰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinSession.cpp#L1214)는 [저장된 출력 설정까지 다시 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2214)한다. [스킨 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2976)과 [결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4591)도 같다. 저장한 장치와 실행 상태가 다르므로 [매번 연주를 중단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioDeviceManager.cpp#L111)하고 다시 열며 결과를 무시한다. 장치가 열리기 시작하면 음량 조작만으로 실제 출력이 바뀐다.

[route_intent.cpp](probes/route_intent.cpp)에서 연주 중인 가짜 세션과 실제 관리자로 스킨의 호출을 재구성했다. 최초 실패·복원 후 열기 시도는 3회였다. 마스터를 0.8, 0.6으로 바꿀 때마다 5회, 7회로 늘고 각각 정지 요청도 들어갔다. USB를 다시 열 수 있는 상태로 만든 뒤 0.4로 바꾸자 출력이 USB가 됐다. 스킨 쓰기도 음량 전용 경로를 사용하고, 장치 열기 실패 후 음량 조절로 정지·재시작·복원이 늘지 않는지 확인한다.

<a name="o06"></a>

## O06 · P3 · 코드 · 장치 설정을 고친 뒤에도 설정 화면을 다시 열면 시작 당시의 오류를 표시한다

[시작 시 저장한 적용 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L938)를 [설정 세션 생성 때마다 읽는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L205). 이후 [장치 변경에 성공](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L865)하거나 [다른 프로필로 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L543)하면 현재 상태 문구만 바뀐다. [설정 세션을 닫고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L406) 다시 열면 [초기 실패 문구가 진단란에 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L800)된다.

시작 경고는 해당 출력 요청과 프로필이 여전히 유효할 때만 표시하고 새 출력 적용이 성공하면 해제한다. 시작에 실패한 뒤 장치 교체, 음량만 변경, 프로필 교체 후 각각 재진입해 확인한다.

<a name="o07"></a>

## O07 · P2 · 재현 · 데스크톱 출력 설정을 가져오면 iOS에서 지원하는 버퍼 크기도 적용할 수 없다

[iOS는 버퍼 크기를 지원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L413)한다. 그러나 저장된 PC 장치 ID가 남아 있으면 [선택한 장치를 찾지 못해 버퍼 메뉴도 비활성화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L182)되고 [적용 버튼이 사라진다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L420). 장치 ID가 비었지만 48 kHz가 지정된 경우는 버퍼를 고를 수 있다. 이때도 [사용자가 바꿀 수 없는 주파수까지 함께 제출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L416)해서 [지원하지 않는 요청으로 거절](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioDeviceManager.cpp#L172)한다.

[route_intent.cpp](probes/route_intent.cpp)는 iOS의 지원 목록을 복제해 실제 설정 모델과 관리자를 호출했다. 장치·주파수·버퍼의 활성 여부는 각각 000, 001이었고 두 경우 모두 128프레임 적용이 거절됐다. 버퍼만 128로 요청하면 성공했다. 가져온 장치·주파수는 보존하되 적용 요청에는 실행 중인 장치와 변경 가능한 필드만 넣는다. 두 경우 모두 버퍼 변경과 저장·재시작을 검증한다.

<a name="o08"></a>

## O08 · P3 · 측정 · 스킨 선곡을 스크롤할 때 이미 로드한 효과음도 매번 파일을 다시 찾는다

[터치 스크롤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1320)과 [스크래치 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3156)에서 [재생할 때마다 경로를 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/SkinSystemSoundService.cpp#L122)하고 [확장자별 파일 존재 검사를 반복](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/SkinSystemSoundService.cpp#L67)한다. [재생 핸들 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L124)는 경로를 찾은 다음에야 쓴다. Android의 문서 폴더는 [존재 여부를 매번 Java에 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1896)한다.

[route_intent.cpp](probes/route_intent.cpp)에서 설정한 폴더의 scratch.mp3만 존재하도록 가짜 조회를 주입했다. 같은 소리를 100회 요청하는 동안 재생 콜백 100회, 존재 검사 400회였다. 실제 디스크 읽기나 Android 지연을 측정한 값은 아니다. [사운드 세트가 바뀔 때 재생성되는 서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L361)에 성공한 경로를 보관하고, 재생 실패나 명시적 새로고침 때 무효화한다. 확장자 우선순위와 설정 폴더 교체 시 새 파일 선택도 함께 검증한다.

<a name="o09"></a>

## O09 · P3 · 측정 · Club Beat를 켜고 재시도할 때마다 이미 보관한 킥과 박수를 다시 합성한다

[재시도의 연주 예약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4291)에서 [Club Beat 소리 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3872)는 항상 48 kHz의 [킥](../../../src/audio/ClubBeat.cpp#L155)과 [박수](../../../src/audio/ClubBeat.cpp#L179)를 합성하고 [PCM16으로 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L427)한다. [기존 소리가 있으면 조기 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L1118)할 때는 이미 두 인자를 계산한 뒤다.

[route_reopen.cpp](probes/route_reopen.cpp)에서 120 BPM 한 마디를 한 번 준비한 뒤 같은 Jukebox에서 껐다 켜며 41회씩 예약했다. 기존 디버그 오브젝트와 Noop 렌더러에서 중앙값은 켰을 때 814 µs, 껐을 때 0.042 µs였다. 두 PCM 모두 최초와 저장소가 같았다. 측정은 예약 전체로, 켰을 때의 박자 계획과 정렬 비용도 포함한다. 두 소리의 임시 표본 배열과 변환 배열은 합쳐서 매번 230,400바이트다. 보관 여부를 먼저 검사하거나 필요할 때만 호출되는 생성 함수를 받는다. 재시도 때 합성 횟수와 언로드 뒤 재생성을 확인한다.

<a name="o10"></a>

## O10 · P2 · 재현 · 실제 출력을 열지 못해도 데스크톱과 iOS에서 무음 백엔드가 성공으로 처리될 수 있다

[데스크톱 기본 출력 대체 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L812)와 [iOS 장치 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L194)는 miniaudio의 기본 백엔드 목록을 쓴다. [데스크톱의 빈 컨텍스트](../../../include/miniaudio.h#L43860)도 같은 초기화 함수로 들어간다. 이 목록에는 [빌드에서 활성화된 Null](../../../include/miniaudio.h#L6696)이 [최후 후보로 포함](../../../include/miniaudio.h#L44290)된다. 앞선 장치 초기화가 모두 실패해도 Null이 성공하면 [유효한 출력으로 채택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L209)한다. [Null 출력은 PCM을 버리면서 프레임을 소비](../../../include/miniaudio.h#L21331)하므로 소리가 없어도 재생 시간이 흐른다.

[route_catalog.cpp](probes/route_catalog.cpp)에서 가짜 PortAudio 목록을 비우고 miniaudio의 실제 초기화 후보를 Null 하나로 제한했다. 데스크톱 대체 출력은 오류 없이 시작·실행 중을 보고했고 480프레임 콜백이 3회 들어왔다. 콜백 횟수는 스케줄링에 따라 달라진다. iOS는 코드만 확인했다. [Android가 명시적으로 후보를 제한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L197)하는 것처럼 실제 출력 후보와 테스트용 Null을 분리하거나, 무음 상태를 사용자에게 표시하고 재시도할 수 있도록 한다. 지원되는 실제 장치가 모두 실패한 조건에서 초기화 성공 여부와 오류 표시를 확인한다. 실제 장치 실패는 유발하지 않았다.

<a name="o11"></a>

## O11 · P2 · 재현 · Android 문서 제공자가 파이프로 준 정상 키음을 캐시가 거부한다

[문서 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L967)에서 받은 [읽기 전용 파일 디스크립터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L2131)가 파이프인 경우다. [캐시가 일반 파일만 허용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DecodedAssetCache.cpp#L76)해 [디코딩 전에 잘못된 음원으로 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DecodedAssetCache.cpp#L178)한다. 채보 미리듣기는 [이 오류를 무시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PagedPreviewSource.cpp#L323)하고 [길이 0으로 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PagedPreviewSource.cpp#L285)한다. 연주에서 [같은 캐시를 사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L1059)하면 [키음 등록을 건너뛴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3202).

[route_cache.cpp](probes/route_cache.cpp)에서 Mac에 캐시의 Android 분기를 빌드하고 가짜 제공자를 주입했다. 일반 파일은 정상이고 같은 108바이트를 파이프로 주면 디코더 호출 0회로 `Audio source is unavailable.`이 나왔다. 파이프에서 순서대로 읽은 바이트는 실제 디코더가 32개 표본으로 복원했다. Android 기기별 제공자의 동작은 측정하지 않았다. 안정적인 파일 식별자를 얻을 수 없는 경우에는 [크기를 제한한 순차 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L1174)로 디코딩하고 결과 재사용은 생략한다. 일반 파일과 파이프에서 동일 PCM이 재생되는지, 취소·크기 제한도 유지되는지 확인한다.

<a name="o12"></a>

## O12 · P3 · 측정 · Linux에서 경로를 한 번 조회하면 종료할 때까지 PipeWire 연결과 전체 그래프를 다시 만든다

[앱 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L947)에 PortAudio 스트림으로 [출력 경로를 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L1542)하면 [정적 모니터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DesktopAudioRoute.cpp#L192)가 [매 조회를 마친 뒤 500ms마다 다시 깨어난다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DesktopAudioRoute.cpp#L125). Linux의 각 조회는 [새 루프·컨텍스트·연결을 만들고 두 번 동기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/LinuxAudioRoute.cpp#L105)한다. 자기 프로세스에 한정하기 전에 [전체 노드·장치·클라이언트·링크에 리스너를 붙이고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/LinuxAudioRoute.cpp#L66) [모두 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/LinuxAudioRoute.cpp#L46)한다. 경로 변화가 없거나 연주 중 프로필 선택이 보류된 동안에도 같은 작업이 반복된다.

[route_graph.cpp](probes/route_graph.cpp)에서 Linux 경로 조회를 가짜 함수로 바꾸고 실제 모니터에 한 번만 요청했다. 첫 응답 후 1.65초 동안 추가 요청 없이 3번 더 조회했다. 실제 연결·바인딩 과정은 코드로 확인했다. 고정된 그래프에서 연결 횟수를 세고 경로 변경과 서버 재시작을 주입해 확인한다. 연결과 리스너를 유지하면서 변경 이벤트로 상태를 갱신하고 [새 시도 직전의 최신 결과 보장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DesktopAudioRoute.cpp#L153)은 유지한다. 실제 Linux CPU 사용량은 측정하지 않았다.

<a name="o13"></a>

## O13 · P3 · 코드 · Android 문서 폴더의 일반 키음도 디코딩 전에 파일 전체를 메모리로 복사한다

압축 파일 밖에 있는 탐색 가능한 문서가 대상이다. [Android 문서 경로는 모두 가상 경로로 분류](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L8802)되므로 [디코더가 먼저 파일을 전부 읽어 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L385)하고 바로 아래의 [디스크립터 직접 디코딩 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L401)에 도달하지 않는다. 캐시가 비어 있으면 [처음](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DecodedAssetCache.cpp#L178)과 [마지막](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DecodedAssetCache.cpp#L221)에 식별자 확인용으로 두 번, [본문 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L10068)를 위해 [한 번 더 열어 64 KiB씩 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L1174)한다. 여러 키음을 [병렬로 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3184)할 때 인코딩된 데이터와 PCM이 함께 메모리를 차지한다.

일반 문서와 압축 파일 내부 항목을 구별해 탐색 가능한 문서는 디스크립터에서 직접 읽는다. 크기 제한과 읽기 전후의 원본 변경 검사는 유지한다. O11의 일반 파일 대조군에서 캐시 자체의 식별용 열기 2회만 직접 관측했다. Android의 본문 읽기는 코드로 확인했다. 일반 문서·압축 파일 내부 항목·파이프 각각의 제공자 호출 수, 임시 바이트와 취소 지연을 비교한다.

<a name="o14"></a>

## O14 · P2 · 재현 · Linux에서 식별 불가 출력의 모니터를 연결하면 혼합 출력이 블루투스로 바뀔 수 있다

[경로가 불분명하거나 섞이면 기존 보정값을 유지](../../features/settings-and-user-interface.md#L170)해야 한다. [PipeWire의 모든 링크](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/LinuxAudioRoute.cpp#L138)를 받는 [그래프 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioRouteGraph.h#L39)은 식별 불가 출력에 나가는 링크가 하나라도 있으면 실제 출력 장치까지 연결되는지 확인하지 않고 그 출력의 판정을 생략한다. 실제 재생 경로가 같아도 다른 쪽의 블루투스 판정만 남아 [오디오·화면 보정값과 입력 키음 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.cpp#L406)이 바뀔 수 있다.

[route_graph.cpp](probes/route_graph.cpp)에서 앱이 블루투스와 식별 불가 출력에 동시에 연결되면 결과는 미정이다. 식별 불가 출력에서 다른 출력으로 이어지지 않는 일반 노드로 링크 하나를 더하면 블루투스가 됐다. 식별 불가 출력을 경유해 식별된 블루투스 하나로만 이어지는 대조군도 블루투스였다. 실제 PipeWire 대신 상기 토폴로지를 주입했다. 각 출력부터 식별 가능한 후속 출력까지의 도달 여부를 따로 계산하고, [기존 가상 출력 경유 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/audio_route_graph_tests.cpp#L16)에 모니터·순환 링크를 추가한다.

<a name="o15"></a>

## O15 · P3 · 측정 · 채보 미리듣기를 쓰지 않아도 선곡 화면을 만들 때마다 전체 출력 장치의 주파수를 검사한다

[시작 시 등록하는 기본 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L886)의 [미리듣기 플레이어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.h#L192)와 [스킨 선곡의 플레이어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.h#L289)는 [생성자에서 플랫폼 팩터리를 새로 만든다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PreviewStreamPlayer.cpp#L276). 데스크톱에서는 [앱 공용 출력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/ApplicationAudio.cpp#L5)이 이미 초기화됐어도 [PortAudio 장치 열거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L709)와 [장치마다 주파수 6개 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L493)을 반복한다. 채보를 선택하지 않거나 [전용 파일만 재생](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1885)해도 발생한다.

[route_catalog.cpp](probes/route_catalog.cpp)에서 가짜 출력 8개를 둔 상태로 같은 방식의 팩터리를 주입한 미리듣기 플레이어 10개를 차례로 생성·파괴했다. 재생 호출 없이 장치 목록 조회 10회와 `Pa_IsFormatSupported` 480회가 있었다. 실제 장치 검사 시간은 측정하지 않았다. 채보 미리듣기를 시작할 때만 팩터리를 만들거나 O02에서 갱신하는 장치 목록을 공유한다. 시작 직후, 전용 파일 재생, 장치 변경 후 첫 채보 미리듣기의 조회 수와 선택 장치를 확인한다.

<a name="o16"></a>

## O16 · P2 · 재현 · 기존 PortAudio 스트림의 상태 조회가 계속 실패하면 정상인 다른 장치도 열 수 없다

기존 스트림은 남아 있지만 [상태 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L644)가 장치 사용 불가 오류를 반환하는 경우다. [정지를 시도하기 전에 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L621)하므로 [공용 출력 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/SharedAudioOutput.cpp#L263)가 열린 스트림을 그대로 유지한다. [복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/ApplicationAudio.cpp#L40)과 새 요청 모두 같은 스트림의 상태를 다시 조회해 여기서 멈춘다. O01과 달리 정상 장치를 새로 선택해도 열기 단계까지 진행하지 않는다.

[route_catalog.cpp](probes/route_catalog.cpp)에서 가짜 A로 시작하고 `Pa_IsStreamStopped`에만 `paDeviceUnavailable`을 주입했다. B로 전환을 세 번 시도한 결과 성공과 새 장치 열기가 모두 0회였다. A의 상태 조회가 정상으로 돌아오자 B가 즉시 열렸다. 특정 운영체제의 분리 동작을 재현한 것은 아니다. 소프트웨어 노드가 모두 멈춘 뒤에도 상태를 확인할 수 없으면 [스트림 수명 종료 때의 중단·닫기 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L572)를 활용해 콜백 종료가 보장되는 복구 경로를 제공한다. 기존 장치의 마지막 콜백과 새 장치의 첫 콜백이 겹치지 않는지도 확인한다.

<a name="o17"></a>

## O17 · P3 · 코드 · Windows와 Linux에서 대체 출력으로 재생하면 블루투스 보정값 전환이 중단된다

PortAudio 대신 [miniaudio가 실제 기본 장치를 연 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L821)다. [PortAudio 쪽](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L657)은 [Windows 세션과 Linux PipeWire 경로를 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DesktopAudioRoute.cpp#L189)하지만 [miniaudio는 데스크톱에서 항상 미정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L328)을 반환한다. [경로에 따라 보정값을 바꾸는 기능](../../features/settings-and-user-interface.md#L176)은 [이전 값을 유지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L1542)한다. 다른 프로세스의 장치나 시스템 기본 장치로 추정할 필요 없이 이 두 플랫폼의 기존 조회는 [현재 프로세스 세션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DesktopAudioRoute.cpp#L107)과 [노드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/LinuxAudioRoute.cpp#L143)를 사용한다.

프로세스별 조회를 PortAudio 스트림의 유무와 분리하고 실제로 재생 중인 miniaudio 출력도 조사한다. Null 출력과 미확정·혼합 경로는 제외한다. 가짜 PortAudio 열기를 실패시키고 대체 출력이 유선에서 블루투스로 바뀔 때 메뉴와 새 연주 직전에 보정값이 선택되는지 확인한다. O10에서 강제한 무음 출력은 이 사례의 검증으로 사용하지 않았다.

## 제외한 후보

- [미지원 설정을 가져와도 음량과 모노를 먼저 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioDeviceManager.cpp#L89)하는 동작은 [기존 회귀 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/audio_device_manager_tests.cpp#L415)와 일치한다.
- [공용 출력이 외부에서 정지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/SharedAudioOutput.cpp#L181)해도 소프트웨어 노드만 활성 상태인 경우 [일반 재생 시 실제 출력 시작을 다시 시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L2000)한다. O01과 O16은 다른 실패 조건이다.
- 장치 주파수를 여러 번 바꿀 때마다 변환된 PCM을 다시 변환하는 동작은 [메모리 절약을 위해 문서화된 선택](../../features/audio-video-and-display.md#L64)이다.
- 번들 select.wav가 없어도 [select.ogg로 대체하는 기존 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_sound_bundle_decode_tests.cpp#L617)가 있다. 파일명만 보고 누락으로 판단하지 않았다.

## 추가 확인이 필요한 항목

- [Windows 비활성 세션을 사용하는 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DesktopAudioRoute.cpp#L112)와 [PipeWire 링크의 상태를 구분하지 않는 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/LinuxAudioRoute.cpp#L60)는 실제로 유지되는 세션·링크를 확인해야 한다. 일시 정지와 장치 분리를 구분하지 않고 오판으로 집계하지 않았다.
- [디코딩 캐시에서 PCM만 퇴출한 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DecodedAssetCache.cpp#L145)는 [캐시를 비울 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DecodedAssetCache.cpp#L368)까지 메타데이터가 남는다. 실제 곡 전환을 넘어 같은 캐시가 계속 커지는 시나리오는 확인하지 못했다.

## 재현 범위

위 다섯 소스는 공통 조사 드라이버의 기존 main 오브젝트 링크 절차를 사용한다. 각 소스를 독립 실행 파일로 만들고 비어 있는 임시 작업 폴더에서 실행했다. route_catalog는 PortAudio와 운영체제 조회를 가짜 함수로 바꾸고 miniaudio는 Null 하나만 허용한다. route_graph와 route_cache는 각각 Linux 모니터와 Android 캐시 분기만 Mac에서 선택한다. 실제 장치, 사용자 설정, 외부 저장소나 네트워크는 사용하지 않았다. 제품 코드와 기존 빌드 산출물은 변경하지 않았다.
