# 입력 장치와 배정

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg43"></a>
## RG43 · 조이스틱의 한 방향을 놓기만 해도 새 판에서 재시도가 다시 발생한다

**P1 · 회귀 · 모의**

위쪽에 재시도를 배정하고 오른쪽→오른쪽 위로 한 번 실행한다. 대각선을 유지한 채 새 판의 해석기로 전환해 오른쪽만 놓는다. 물리 변화는 오른쪽 해제 하나인데 전체 위치를 다시 해석해 위쪽 누름을 만든다. 일반·실시간 경로 모두 새 코드에서만 두 번째 재시도가 발생했다. 해석기를 유지하면 양쪽 모두 발생하지 않았다.

**수정과 검사**  새 해석기에 이미 눌린 방향을 동기화하되 명령은 발생시키지 않는다. 변화가 없는 방향의 재입력, 실제 중립 복귀 뒤 재입력, 복합 방향 바인딩을 함께 검사한다.

[SDLInputBackend.cpp L789](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/SDLInputBackend.cpp#L789) · [SDLInputBackend.cpp L1066](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/SDLInputBackend.cpp#L1066) · [InputBindingResolver.cpp L21](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputBindingResolver.cpp#L21) · [InputBindingResolver.cpp L54](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputBindingResolver.cpp#L54) · [GamePlayScene.cpp L5123](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GamePlayScene.cpp#L5123)

재현 코드　[input_hat.py](probes/input_hat.py) · [관측값](probes/observations.md#input-hat)

<a id="rg44"></a>
## RG44 · 같은 WinMM 포트 두 개를 차례로 연결하면 첫 배정이 끊긴다

**P2 · 회귀 · 모의**

같은 모델 두 대를 A:1과 A:2로 저장한다. 다음 실행에서 한 대부터 연결하면 열린 핸들의 A를 유지해 최종 ID가 A와 A:2가 된다. 첫 레인은 입력되지 않는다. 둘 다 연결한 채 시작하면 정상이고, 반대로 한 대씩 연결해 새로 저장해도 동시 연결 재시작에서 첫 배정이 끊긴다.

**수정과 검사**  열린 핸들의 수명과 저장된 포트 식별자를 구분한다. 단독 사용 이력과 순번 있는 배정을 모두 고려하고 모호한 경우 임의로 합치지 않는다. 단독→두 대와 두 대→재시작을 검사한다.

[WinMidiDeviceIdentity.h L23](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/WinMidiDeviceIdentity.h#L23) · [WinMidiDeviceIdentity.h L34](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/WinMidiDeviceIdentity.h#L34) · [WinMidiInputBackend.cpp L176](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/WinMidiInputBackend.cpp#L176) · [InputBindingResolver.cpp L13](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputBindingResolver.cpp#L13)

재현 코드　[input_winmm.py](probes/input_winmm.py) · [관측값](probes/observations.md#input-winmm)

<a id="rg45"></a>
## RG45 · Linux에서 두 키보드로 같은 키를 교대하면 타건 두 개가 하나로 합쳐진다

**P2 · 회귀 · 모의**

X11에서 두 번째 키보드만 대기에서 깨어난 직후 포커스를 확인하는 사이 첫 키보드가 S를 놓고 두 번째가 S를 누른다. 처음 준비된 장치만 읽어 순서가 바뀐다. 실제 작업자 루프의 S 이벤트가 1ms 누름·10ms 뗌·11ms 누름·20ms 뗌에서 처음과 끝만 남았다. 둘 다 처음부터 준비되면 정상이었다.

**수정과 검사**  한 장치가 깨어났을 때 다른 장치의 준비 상태도 다시 확인하고 수집된 이벤트를 시각 순으로 병합한다. 대기와 포커스 조회 사이에 장치가 바뀌는 경우와 유휴 시 호출 수를 함께 검사한다.

[LinuxRealtimeKeyboardBackend.cpp L225](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/LinuxRealtimeKeyboardBackend.cpp#L225) · [LinuxRealtimeKeyboardBackend.cpp L246](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/LinuxRealtimeKeyboardBackend.cpp#L246) · [NativeKeyboardInputState.h L44](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/NativeKeyboardInputState.h#L44)

재현 코드　[input_linux.py](probes/input_linux.py) · [관측값](probes/observations.md#input-linux)

<a id="rg46"></a>
## RG46 · 창 크기를 바꾸면 편집 중인 축 설정 세 값이 기본값으로 저장된다

**P2 · 회귀 · 모의**

데드존·활성화·해제가 0.05/0.65/0.30인 축의 활성화 입력을 지우거나 0까지만 쓴 채 창을 조절한다. 화면 재구성이 편집 종료를 호출한다. 이전에는 저장 0회, 지금은 1회이며 0/0.20/0.10으로 바뀌었다. 유효한 0.55를 쓴 대조군은 그 값만 바뀐다.

**수정과 검사**  같은 탭을 다시 배치할 때는 입력 초안을 유지한다. 불완전한 값을 임의로 보정해 저장하지 않는다. 빈 값·부분 숫자·유효 값에 대해 저장 콜백과 나머지 두 값을 검사한다.

[SettingsSceneLayout.cpp L250](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneLayout.cpp#L250) · [SettingsScene.cpp L261](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsScene.cpp#L261) · [SettingsSceneInput.cpp L1119](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneInput.cpp#L1119) · [InputCaptureController.cpp L185](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputCaptureController.cpp#L185) · [InputProfile.cpp L75](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputProfile.cpp#L75)

재현 코드　[input_capture.py](probes/input_capture.py) · [관측값](probes/observations.md#input-capture)

<a id="rg47"></a>
## RG47 · 입력 탭으로 돌아오면 이미 기울어진 축을 새 배정으로 저장한다

**P2 · 회귀 · 모의**

스틱을 0.80에 유지한 채 입력 탭을 떠났다 돌아와 배정을 시작하고 0.79로 조금 움직였다. 새 컨트롤러가 이전 축 상태를 잃어 즉시 저장했다. 같은 탭을 유지하거나 이전 코드를 쓰면 중립에 갔다가 다시 움직여야 저장됐다.

**수정과 검사**  새 구독자가 현재 축 상태를 먼저 받게 하거나 중립이 관측될 때까지 기존 비중립 축을 제외한다. 탭 전환 뒤 미세한 흔들림과 실제 재입력을 구분한다.

[SettingsSceneInput.cpp L318](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneInput.cpp#L318) · [InputDeviceRegistry.cpp L657](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputDeviceRegistry.cpp#L657) · [InputCaptureController.cpp L405](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputCaptureController.cpp#L405) · [InputCaptureController.cpp L427](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputCaptureController.cpp#L427)

재현 코드　[input_capture.py](probes/input_capture.py) · [관측값](probes/observations.md#input-capture)

<a id="rg48"></a>
## RG48 · X11에서 포커스가 돌아온 직후 시작하면 첫 키를 잃을 수 있다

**P3 · 회귀 · 모의**

키보드 입력 없이 마우스로 포커스를 되찾은 뒤 501ms에 연주 입력을 인계하고 503ms에 키를 눌렀다. 유휴 중 포커스 복귀를 놓쳐 첫 누름과 520ms의 해제가 모두 사라졌다. 소유권을 받은 뒤 타임아웃이 한 번 있으면 정상이다.

**수정과 검사**  연주 입력을 인계할 때 포커스와 당시 눌린 키를 확인한다. 복귀 전부터 누른 키 억제는 유지하고 인계 뒤 첫 새 타건을 보존한다.

[LinuxRealtimeKeyboardBackend.cpp L113](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/LinuxRealtimeKeyboardBackend.cpp#L113) · [LinuxRealtimeKeyboardBackend.cpp L228](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/LinuxRealtimeKeyboardBackend.cpp#L228) · [LinuxRealtimeKeyboardBackend.cpp L239](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/LinuxRealtimeKeyboardBackend.cpp#L239) · [NativeKeyboardInputState.h L87](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/NativeKeyboardInputState.h#L87)

재현 코드　[input_linux.py](probes/input_linux.py) · [관측값](probes/observations.md#input-linux)

<a id="rg49"></a>
## RG49 · 비활성 2P 배정을 지울 수 없어 자이로 요청이 남는다

**P3 · 회귀 · 모의**

싱글 7키의 2P에 자이로 스크래치만 있는 프로필에서 화면은 1P로 복사만 허용한다. 복사한 1P를 해제하고 모니터를 꺼도 2P 행이 남는다. 가능한 조작을 적용하니 센서 요청이 1이고 정지 호출은 0회였다.

**수정과 검사**  숨은 원본도 개별 해제할 수 있게 하고 실제 활성 범위만 센서 수요에 포함한다. 복사하지 않고 지우는 경우와 1P 복사 뒤 양쪽 정리를 검사한다.

[SettingsSceneInput.cpp L660](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneInput.cpp#L660) · [SettingsSceneInput.cpp L1065](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneInput.cpp#L1065) · [InputDeviceRegistry.cpp L534](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputDeviceRegistry.cpp#L534) · [GyroscopeInputBackendCore.cpp L223](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/GyroscopeInputBackendCore.cpp#L223)

재현 코드　[input_capture.py](probes/input_capture.py) · [관측값](probes/observations.md#input-capture)

<a id="rg50"></a>
## RG50 · 구버전 2P 입력을 1P로 복사하면 레인 변환이 두 번 적용된다

**P2 · 신규 · 모의**

v2의 4키 세 번째 위치가 읽을 때 2→3으로 이관된 뒤 복사 시 3→4로 다시 바뀐다. 8키는 여덟 위치 모두 잘못 복사됐다. 4·6키는 각각 한 항목이 화면에서 빠지기도 했다. 같은 위치의 v12 대조군은 모두 맞았다. 합성 행을 이관 함수에 넣었고 전체 JSON 파일은 사용하지 않았다.

**수정과 검사**  마이그레이션에서 위치와 채보 레인 표현을 일관되게 정한다. 표시와 복사 경계에서는 이미 변환했는지 확인한다. 양쪽 플레이어의 모든 위치를 구형 JSON부터 복사·저장·재개방까지 검사한다.

[InputProfileStore.cpp L536](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputProfileStore.cpp#L536) · [InputProfile.cpp L147](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputProfile.cpp#L147) · [SettingsSceneInputActions.h L65](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneInputActions.h#L65) · [InputCaptureController.cpp L227](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/input/InputCaptureController.cpp#L227)

재현 코드　[input_capture.py](probes/input_capture.py) · [관측값](probes/observations.md#input-capture)
