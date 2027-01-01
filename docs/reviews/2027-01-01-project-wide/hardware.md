# 물리 입력 변환·장치 전환

[입력 사양](../../features/input-and-controllers.md)의 장치별 이벤트 변환과 실시간 플레이로 넘어가는 경계를 검토했다. [바인딩·메뉴·가상 컨트롤러](devices.md)와 별개로 입력이 어느 장치에서 어떤 순서와 값으로 도착하는지 살폈다. 실제 장치와 사용자 프로필은 사용하지 않았다. 합성 실험은 macOS에서 기존 데스크톱 빌드의 오브젝트에 독립 실행 파일을 연결해 수행했다. 운영체제 전용 분기는 코드로 대조하고 해당 분기가 호출하는 공통 처리기나 이식 가능한 변환 함수에 합성 값을 전달했다.

<a name="x01"></a>

## X01 · P3 · 코드 · Windows에서 패드를 연결하지 않아도 수동 플레이 중 네 슬롯을 초당 1,000회씩 조회한다

[수동 플레이 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2673)은 연결된 패드나 바인딩 유무와 관계없이 게임패드 입력을 [요청](../../../src/scene/play/RealtimeGameplayInputRegistration.cpp#L67)한다. [Windows 작업자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputBackend.cpp#L480)는 이 요청만으로 [목표 빈도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputBackend.cpp#L33)를 60Hz에서 1,000Hz로 올린다. [매번 네 슬롯을 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputBackend.cpp#L650)하며, [SDL 식별자가 비어 있어도 조회한 뒤 결과를 버린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputBackend.cpp#L659).

XInput 함수를 불러온 환경에서 키보드만 사용해도 목표 주기대로라면 초당 약 4,000회 호출한다. 놓친 주기는 건너뛰며 이는 코드로 계산한 호출 수다. 실기 시간이나 전력은 측정하지 않았다. [SDL이 슬롯을 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L885)하면 작업자를 깨우고 식별자가 있는 슬롯만 고빈도로 조회한다. 가짜 조회 함수로 패드 0·1·4개와 플레이 도중 연결·마지막 분리 때의 호출 수와 첫 버튼 전달을 함께 확인한다.

<a name="x02"></a>

## X02 · P2 · 재현 · 같은 패드를 다시 연결한 뒤 이전 연결이 사라지면 새 연결에서 누른 레인이 풀린다

같은 일련번호와 경로를 가진 SDL 인스턴스는 [하나의 장치 ID를 공유](../../../src/input/InputDeviceIdentity.cpp#L296)한다. 일반 경로는 [마지막 인스턴스가 사라질 때만 분리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L960)를 알리지만, [실시간 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L815)는 하나만 사라져도 ID를 반환한다. [게임 장면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1583)은 이 ID의 [모든 누름을 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L143)한다.

[합성 재연결 실험](probes/hw_sdl.cpp#L73)은 [기존 일반 경로 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/input_device_registry_tests.cpp#L1941)처럼 인스턴스 42에 이어 77을 연결하고 77의 버튼을 누른 채 42만 제거했다. 장면의 호출 순서로 실시간 변환기와 라우터를 실행하자 일반 분리 알림은 0건이고 77의 변환은 계속 가능했으나, 레인에는 누름과 해제가 한 번씩 전달됐다. 마지막 인스턴스인지 확인한 뒤 실시간 해제를 요청한다. 제거 알림 두 종류가 겹치거나 둘 다 한 프레임 안에 제거될 때 최종 해제가 한 번만 나오는지 확인한다.

<a name="x03"></a>

## X03 · P2 · 재현 · Windows에서 재연결된 패드의 입력이 두 경로 모두에서 끊긴다

[같은 XInput 슬롯을 재등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L885)한 뒤 이전 인스턴스를 제거하면 [일반 분리 알림과 별개로 슬롯을 지운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L963). [슬롯 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RealtimeControllerDeviceMap.h#L30)는 동일한 ID를 공유하는 두 연결을 구분하지 못한다. [Windows 작업자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputBackend.cpp#L656)는 ID 없는 슬롯에서 버튼을 발행하지 않는다. [실시간 SDL 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L750)과 [일반 SDL 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L473)은 여전히 패드 번호와 전역 XInput 사용 여부만 보고 둘 다 전달을 생략한다.

[합성 실험](probes/hw_sdl.cpp#L73)에서 XInput 사용 가능 상태로 같은 0번 슬롯의 42·77을 연결했다. 42만 제거한 뒤 77로 처음 누른 버튼은 개별 SDL 변환에 성공했지만, 슬롯 ID는 사라졌고 두 경로를 거친 실제 라우터의 누름 수는 0이었다. Windows 작업자는 코드로 확인했다. X02의 해제 시점만 고쳐도 이 증상은 남는다. 슬롯 소유 인스턴스를 추적하고 유효한 슬롯이 없을 때 SDL 전달을 유지한다. 마지막 인스턴스만 남은 상태에서 새 누름과 해제가 한 쌍씩 도착해야 한다.

<a name="x04"></a>

## X04 · P2 · 재현 · 조이스틱 방향을 한 번 바꾸면 전환 순서에 따라 추가 타건이 생기거나 스크래치 해제 방식이 달라진다

[실시간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L784)과 [일반](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L1048) 경로 모두 방향 패드의 단일 상태 변경을 위·오른쪽·아래·왼쪽 순으로 분해한다. [각 방향이 별도 입력으로 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1622)되므로, 위에서 아래로 바꾸면 위를 먼저 놓고 반대 전환에서는 위를 먼저 누른다. [논리 키의 누름 개수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L181)와 [스크래치 반전 판단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LogicalGameplayInputAdapter.cpp#L110)이 중간 상태에 따라 달라지며 [워커의 해제 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L792)에도 반전 여부가 전달된다.

[합성 방향 실험](probes/hw_sdl.cpp#L101)에서 위·아래를 같은 레인에 각각 등록하고 중립 표본 없이 위 → 아래 → 중립을 보냈다. 누름·해제가 두 쌍, 반대 순서는 한 쌍이었다. 두 방향을 각각 시계·반시계 스크래치에 배정하면 전자는 일반 해제, 후자는 반전 해제(`backSpin`)로 기록됐다. 두 경로 모두 같은 차이를 보였다. 한 표본의 변경을 묶어 논리 상태를 한 번만 계산한다. 반대 방향, 대각선 진입·이탈과 실제 중립을 거친 전환을 구분해 검증한다.

<a name="x05"></a>

## X05 · P2 · 재현 · Windows의 일부 언어 키와 미디어 키는 설정과 플레이에서 다른 키로 인식된다

[SDL의 Windows 변환](../../../SDL/src/video/windows/SDL_windowsevents.c#L235)은 [스캔 코드 0x71·0x72](../../../SDL/src/events/scancodes_windows.h#L142)를 LANG2·LANG1로, [확장 0x22](../../../SDL/src/events/scancodes_windows.h#L191)를 재생·일시 정지로 읽는다. 반면 [실시간 변환표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputMapping.cpp#L47)에는 앞의 두 키가 없고 [가상 키 0xB3](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputMapping.cpp#L92)는 재생 전용으로 바뀐다. [알 수 없는 키는 버리고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputBackend.cpp#L604) 플레이 중 [SDL 키 복사본도 차단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L452)한다.

[합성 키 실험](probes/hw_sdl.cpp#L126)에서 같은 비확장 0x72·0x71과 확장 0x22를 가정했다. SDL 기준 144·145·271로 등록한 레인에 실제 Windows 변환 함수가 돌려준 값은 0·0·262로 세 키 모두 눌리지 않았다. 대조군 A는 양쪽 모두 4로 한 번 눌렸다. 해당 코드를 보내는 키에 한정된 결과다. SDL과 같은 기본·확장 표를 사용하고 [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/windows_realtime_input_mapping_tests.cpp#L18)에 두 언어 키와 미디어 키를 추가한다.

<a name="x06"></a>

## X06 · P2 · 재현 · Windows 패드의 위쪽 스틱은 활성화 값 1.00에 도달하지 못한다

[설정 필드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1134)가 허용하는 [임계값 상한은 1.00](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputProfile.cpp#L30)이다. [SDL의 XInput 변환](../../../SDL/src/joystick/windows/SDL_xinputjoystick.c#L339)은 양쪽 Y축을 비트 반전하지만 [실시간 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputMapping.cpp#L103)은 부호만 바꾼다. 양의 최댓값 32767이 각각 −32768과 −32767이 된다. [음의 정규화 분모](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputBackend.cpp#L764)는 32768이다.

[합성 축 실험](probes/hw_sdl.cpp#L141)에서 7키 레인에 왼쪽 Y축의 음의 방향을 등록하고 1.00을 설정했다. 설정 검사에 통과했으며 같은 표본이 SDL 식으로는 −1이 되어 눌렸고, 실시간 변환에서는 −0.999969로 [활성화 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L112)을 만족하지 못했다. SDL과 두 끝점이 일치하도록 변환을 맞추고 두 스틱의 최솟값·0·최댓값을 [기존 변환 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/windows_realtime_input_mapping_tests.cpp#L33)에 추가한다.

<a name="x07"></a>

## X07 · P2 · 재현 · CoreMIDI·WinMM 재연결 직후 첫 타건이 이전 연결의 분리 알림으로 해제된다

[CoreMIDI가 같은 ID의 장치를 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/CoreMidiInputBackend.mm#L334)할 때 분리와 새 연결 알림은 [기본 대기열](../../../src/input/QueuedMidiInputBackend.h#L46)에 들어가 [다음 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/QueuedMidiInputBackend.cpp#L48)에 전달된다. [타건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/CoreMidiInputBackend.mm#L291)은 [즉시 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/QueuedMidiInputBackend.cpp#L151)된다. 장면은 뒤늦게 받은 [분리 알림으로 해당 ID의 키를 모두 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1683)한다. Windows에서도 [오류로 분리를 예약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WinMidiInputBackend.cpp#L214)한 뒤 [알림을 비우기 전에 재연결](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WinMidiInputBackend.cpp#L180)하며 [타건을 즉시 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WinMidiInputBackend.cpp#L205)한다. [기존 순서 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/midi_input_tests.cpp#L587)는 [타건도 대기열로 보낸다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/midi_input_tests.cpp#L67).

[합성 MIDI 실험](probes/hw_events.cpp#L30)에서 공통 백엔드에 분리 → 같은 ID 연결 → 노트 60 누름 → 갱신 순으로 전달했다. 실제 실시간 구독 순서는 타건 → 분리 → 연결이었다. 장치는 연결 상태지만 Note Off 없이 레인이 해제됐다. 타건 직전에 한 번 갱신하거나 [Android처럼 알림도 즉시 전달](../../../src/input/AndroidMidiInputBackend.cpp#L177)하면 분리 → 연결 → 타건으로 누름이 유지됐다. 분리·연결과 패킷을 같은 순서로 전달하고, 교체 직후 노트와 다음 해제까지 한 쌍인지 확인한다.

<a name="x08"></a>

## X08 · P2 · 재현 · 자이로를 같은 방향으로 두 번 돌리면 화면 갱신 시점에 따라 두 번째 누름이 사라진다

[iOS](../../../src/input/IOSGyroscopeInputBackend.mm#L363)와 [Android](../../../src/input/AndroidGyroscopeInputBackend.cpp#L337)는 새 표본을 먼저 처리하고 해제 시한을 확인한다. [이전 시한이 지나도 다음 단계가 먼저 완료되면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/GyroscopeTurntable.cpp#L133) 시한을 다시 설정하고, 같은 방향이므로 새 누름을 생략한다. 별도로 [화면 쪽에서 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputDeviceRegistry.cpp#L605)할 때는 [해제가 먼저 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/GyroscopeInputBackendCore.cpp#L188)될 수 있다.

[합성 회전 실험](probes/hw_events.cpp#L69)은 각도 3°, 해제 지연 60ms로 8ms마다 표본을 보냈다. 8ms와 72ms에 3°씩 움직이고 사이에는 정지했다. 첫 시한은 68ms다. 표본마다 갱신하면 8ms 누름·132ms 해제 한 쌍뿐이었다. 똑같은 표본 사이 69ms에 한 번 더 갱신하자 8ms 누름·69ms 해제·72ms 누름·132ms 해제가 됐다. 다음 표본을 처리하기 전 이미 지난 시한을 적용한다. [기존 만료 테스트](../../../tests/gyroscope_turntable_tests.cpp#L107)에 시한 직전·정각·직후의 같은 방향 표본을 추가해 화면 빈도와 무관하게 결과가 일치하는지 확인한다.

<a name="x09"></a>

## X09 · P3 · 재현 · 자이로 바인딩에는 바꿔도 무시되는 감도 항목이 세 개 있다

[장치 종류를 보지 않고 편집 항목을 고르는 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1092)은 자이로도 [일반 축과 같은 세 항목](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInputLayout.h#L55)을 표시한다. [센서 변환 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/GyroscopeTurntable.cpp#L135)는 −1·0·+1뿐이다. [유효한 데드존](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputProfile.cpp#L30)을 [적용한 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L27)도 같으므로 어떤 유효한 활성화·해제 임계값을 저장해도 동작은 동일하다.

[같은 표본을 사용한 실험](probes/hw_events.cpp#L69)에서 세 편집 항목 모두 활성 상태였다. 데드존·활성화·해제를 기본 0·0.20·0.10에서 0.80·1.00·0.90으로 바꿔도 X08의 두 조건에서 출력과 시점이 각각 같았다. 자이로에는 반전과 [실제로 영향을 주는 각도·지연](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L971)을 안내한다. 일반 스틱에서 세 항목의 편집 가능 여부와 저장값이 유지되는지도 확인한다.

<a name="x10"></a>

## X10 · P3 · 재현 · 손가락 하나의 취소로 같은 프레임의 물리 키 누름까지 사라진다

[터치 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputDeviceRegistry.cpp#L459)는 대상 손가락의 등록 여부와 관계없이 이번 프레임과 다음 프레임에 표시할 모든 일회성 입력을 비운다. [모바일 입력 전달 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1666) [프레임 상태를 넘길 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1691) 같은 구간의 키 누름까지 없어져 [스킨 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L297)에서 누른 상태와 방금 누른 상태가 갈린다.

[합성 실험](probes/hw_events.cpp#L120)에서 Enter를 누른 뒤 프레임을 넘기면 키 66의 누름 유지·신규 누름이 모두 참이었다. 중간에 별도 손가락의 취소를 넣으면 유지 상태만 참이고 신규 누름과 [프레임 누름 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputDeviceRegistry.cpp#L777)는 거짓이었다. 취소된 접촉에 속한 상태만 지우고 키·마우스와 다른 손가락의 상태를 보존한다. 전체 초기화가 필요한 [창 포커스 상실](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputDeviceRegistry.cpp#L468)과 구분해 확인한다.

<a name="x11"></a>

## X11 · P3 · 재현 · 자이로 상태 표시가 다른 장치 입력 때문에 이전 회전 방향에 머무른다

[입력 모니터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L311)는 모든 장치를 통틀어 마지막 표본 하나만 저장한다. 자이로를 선택한 상태에서 +1이 표시된 뒤 다음 갱신 전에 자이로 해제 0과 키보드 입력이 차례로 오면 [화면은 키보드 표본만 읽는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L372). 센서가 준비 상태라면 [기존 값을 유지해 출력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L381)한다. [정지 중에는 추가 표본이 발행되지 않아](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/GyroscopeTurntable.cpp#L105) 턴테이블 값은 다음 회전까지 +1로 남을 수 있다.

[합성 실험](probes/hw_events.cpp#L155)에서 준비 상태의 장치와 +1을 전달한 후 해제만 보냈을 때는 다음 표본이 자이로 0이었다. 해제 뒤 S키를 추가하자 키보드 1만 남았다. 모니터 출력까지 재현했고 화면 표시는 코드로 확인했다. 자이로 전용 마지막 값을 수신 시점에 따로 보관한다. 0 직후에 키보드·패드 입력이 연이어 와도 [자이로 카드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L932)는 0을 표시하고 일반 모니터는 마지막 물리 입력을 표시하는지 검사한다.

<a name="x12"></a>

## X12 · P2 · 재현 · Windows에서 조이스틱을 연결하자마자 누른 버튼을 놓아도 레인이 풀리지 않는다

[Windows의 등록 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2673)에서 조이스틱이 빠져 [일반 구독](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RhythmInputHandler.cpp#L317)이 [활성 상태로 남고](../../../src/scene/play/RealtimeGameplayInputRegistration.cpp#L33) [실시간 구독은 무시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1655)한다. 하지만 [SDL 이벤트 감시기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1622)는 조이스틱도 실시간 라우터에 넣는다. 연결 알림을 처리하기 전 누른 버튼은 [일단 보류](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L754)했다가 [일반 경로로 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L496)한다. 등록이 끝난 뒤 놓은 버튼은 실시간 경로에서 처리하고 일반 전달을 생략한다. 두 경로가 누름 상태를 공유하지 않는다.

[합성 실험](probes/hw_sdl.cpp#L179)은 SDL 장치를 여는 시점 전후로 버튼을 눌렀다 놓고 플랫폼별로 구독 조건을 적용했다. Windows 조건에서 일반 처리기가 [장면으로 보낼 누름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8422)은 한 건이었다. 감시기가 해제를 한 건 변환했으나 양쪽 모두 레인 해제를 발행하지 않았다. macOS·Linux 조건에서는 실시간 누름과 해제가 한 쌍이었다. Windows에서도 조이스틱의 두 경로가 한 라우터를 쓰도록 등록하고, 누름·해제가 모두 보류된 경우와 해제만 즉시 전달된 경우를 확인한다.

<a name="x13"></a>

## X13 · P2 · 재현 · 데스크톱에서 마우스 버튼을 겹쳐 누르면 한 레인이 계속 눌려 다음 타건까지 빠진다

[데스크톱의 포인터 처리기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3909)는 [모든 마우스 버튼을 같은 접촉 ID로 바꾼다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLTouchInputSource.cpp#L129). 드래그 모드를 끄고 한 레인에서 왼쪽 버튼을 누른 채 다른 레인에서 오른쪽 버튼을 누르면 [기존 레인 기록을 덮어쓴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RhythmInputHandler.cpp#L94). 먼저 놓은 버튼만 [해제 처리를 통과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLTouchInputSource.cpp#L80)한다. 일반 터치도 [취소 유예 중](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RhythmInputHandler.cpp#L294) 같은 ID의 [새 누름이 만료 예약을 지우면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RhythmInputHandler.cpp#L202) 같은 결과가 난다.

[합성 실험](probes/hw_sdl.cpp#L212)에서 레인 3·4를 차례로 누른 뒤 두 버튼을 모두 놓아도 4만 풀렸다. 다른 손가락으로 3을 새로 누르고 놓자 [누름을 생략](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LogicalGameplayInputAdapter.cpp#L226)하고 해제만 보냈다. 3의 터치를 취소하고 같은 ID로 4를 누른 경우에도 동일했다. 서로 다른 손가락으로 누른 대조군은 모두 풀렸고 다음 누름도 정상이다. 마우스에서 허용할 버튼을 명시하거나 버튼별로 구분하고, 이미 레인을 가진 ID를 재사용하기 전에 이전 누름을 정리한다. 같은 레인으로 복귀하는 경우와 새 레인으로 넘어가는 경우를 나눠 확인한다.

<a name="x14"></a>

## X14 · P2 · 코드 · Windows MIDI 장치를 한 대 더 연결하면 기존 장치의 바인딩이 끊긴다

제조사·제품·드라이버 버전·이름이 같은 장치가 늘어나면 [WinMM 열거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WinMidiInputBackend.cpp#L116)가 [장치 수에 따라 모든 ID에 순번을 붙인다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WinMidiInputBackend.cpp#L132). 한 대일 때의 ID를 A라 하면 두 대일 때는 A:1과 A:2만 남는다. [연결 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WinMidiInputBackend.cpp#L244)이 같은 장치를 새 ID로 열려고 시도한 후, [기존 A의 연결을 닫는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WinMidiInputBackend.cpp#L290). 새로 여는 데 성공해도 [ID가 일치해야 하는 기존 바인딩](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L11)은 동작하지 않는다. 두 대에서 한 대로 줄어도 양쪽 순번이 모두 사라진다.

살아 있는 연결의 식별자를 유지하고 [세션 내 추가 장치에만 별도 ID를 배정](../../../src/input/LiveMidiDeviceIdAllocator.cpp#L31)한다. 실제 장치를 구분할 수 없는 재시작 시점의 정책은 별개로 검토한다. 가짜 장치 열거로 한 대 → 두 대 → 한 대를 만들고 먼저 연결한 장치가 계속 남는 동안 ID·열린 핸들·유지 중인 노트가 보존되는지 확인한다.

<a name="x15"></a>

## X15 · P3 · 코드 · Linux에서 키보드 입력이 없어도 모든 장치를 읽고 X11 포커스를 반복 조회한다

[X11 전용 작업자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LinuxRealtimeKeyboardBackend.cpp#L46)는 [10ms 대기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LinuxRealtimeKeyboardBackend.cpp#L223)가 시간 초과로 끝나도 매번 포커스를 조회하고, 읽을 데이터가 있음을 나타내는 신호를 검사하지 않은 채 [모든 키보드에 읽기를 시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LinuxRealtimeKeyboardBackend.cpp#L234)한다. [플레이 입력 요청을 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LinuxRealtimeKeyboardBackend.cpp#L113)해도 이 반복문은 계속 실행된다. 유휴 상태에서 대기 주기만 고려하면 초당 약 100회 포커스 조회와 키보드 한 대당 약 100회 빈 읽기다. 실기 비용은 측정하지 않았다.

오류와 분리 신호는 계속 처리하면서 읽기 준비가 된 장치만 비운다. 입력이 없고 플레이도 하지 않을 때는 포커스 조회를 생략한다. 가짜 대기·읽기 함수로 시간 초과, 장치 한 대만 입력, 포커스 변경, 분리 시점의 호출 수와 눌린 키 정리를 확인한다.

<a name="x16"></a>

## X16 · P2 · 코드 · Android MIDI 장치의 여러 포트 중 일부만 열리면 실패한 포트는 재시도하지 않는다

[포트별 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowMidiManager.java#L190) 중 출력 포트 0이 정상 연결되고 포트 1이 일시적으로 열리지 않으면 1을 건너뛴다. [비어 있는 연결만 재시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowMidiManager.java#L219)하므로 0이 등록되는 순간 장치 전체가 성공 상태가 된다. 이후 [상태 변경 알림](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowMidiManager.java#L69)이 와도 [장치가 이미 연결됐다는 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowMidiManager.java#L112)에서 중단된다. 포트 1에 등록한 건반은 다시 연결할 때까지 입력을 보내지 못한다.

장치별로 누락된 포트 번호를 기록하고 정상 포트는 유지한 채 실패한 포트만 제한적으로 재시도한다. 가짜 장치에서 두 번째 포트가 처음 한 번만 실패하면 상태 변경 뒤 양쪽이 연결되고 첫 포트의 연결 알림과 타건이 중복되지 않아야 한다.

<a name="x17"></a>

## X17 · P2 · 재현 · Linux에서 키보드 두 대로 같은 키를 번갈아 누르면 두 타건이 하나로 합쳐진다

[Linux 작업자는 장치 하나의 대기 이벤트를 전부 처리하고 다음 장치로 넘어간다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LinuxRealtimeKeyboardBackend.cpp#L234). 시간 정보는 있어도 [장치 간 누름을 합산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/NativeKeyboardInputState.h#L33)하기 전에는 정렬하지 않는다. 뒤쪽 장치의 키를 놓고 앞쪽 장치에서 같은 키를 새로 누른 이벤트가 한 번의 조회에 함께 잡히면 새 누름부터 반영된다. 한 번도 손을 떼지 않은 것으로 처리되어 중간 해제와 재입력이 모두 사라진다.

[합성 키 실험](probes/hw_events.cpp#L140)에서 1번 장치의 S를 1~10ms, 0번 장치의 S를 11~20ms에 눌렀다. 10ms 해제와 11ms 누름만 같은 조회에서 장치 순서로 처리하자 1ms 누름·20ms 해제만 남았다. 시간순 대조군은 누름·해제 두 쌍이었다. 실험은 실제 병합 함수에 두 순서를 넣어 비교했다. 준비된 장치의 이벤트를 시각순으로 합쳐 전달하고, [기존의 두 장치 동시 누름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/native_keyboard_input_tests.cpp#L65)에서는 첫 누름과 마지막 해제만 보내는 동작도 유지한다.

<a name="x18"></a>

## X18 · P3 · 측정 · 자이로 상태가 변하지 않아도 표본마다 같은 장치 문자열을 할당한다

[새 시각의 표본](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/GyroscopeInputBackendCore.cpp#L167)마다 [장치 ID와 이름으로 스냅샷을 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/GyroscopeInputBackendCore.cpp#L278)한 뒤에야 [이전과 같은 상태인지 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/GyroscopeInputBackendCore.cpp#L287)한다. 장치 ID와 이름은 [고정 문자열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/GyroscopeTurntable.h#L12)이다.

[할당 실험](probes/hw_cost.cpp#L31)에서 준비 완료 뒤 [iOS 요청 주기](../../../src/input/IOSGyroscopeInputBackend.mm#L31)에 맞춰 120Hz 간격의 정지 표본 12,000건을 전달했다. 장치 알림과 축 입력이 0건인데도 일반 `operator new` 요청이 12,000회, 합계 384,000바이트였다. 같은 시각을 반복해 조기 반환시킨 대조군은 0회였다. macOS에서 공통 코드를 실행한 결과다. 연결 여부와 상태를 먼저 검사하고 바뀐 경우만 스냅샷을 만든다. 준비·보정·재시도 전환은 빠짐없이 한 번씩 발행되는지 확인한다.

<a name="x19"></a>

## X19 · P3 · 측정 · 실시간 플레이를 시작할 때도 일반 입력 판정기가 차트 전체 크기만큼 후보 공간을 예약한다

[장면은 실시간 처리기를 켜기 전에 일반 판정기를 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3920)한다. 이때 [차트의 지뢰 외 노트를 모두 세고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RhythmLaneInputController.cpp#L45) [같은 개수로 벡터 네 개와 맵 하나를 예약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RhythmLaneInputController.cpp#L120)한 뒤 다시 [키음 목록을 만들고 정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RhythmLaneInputController.cpp#L130)한다. 실시간 처리기가 켜지면 [누름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8422)과 [해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8522)는 이 판정기까지 오지 않는다.

[합성 차트 실험](probes/hw_cost.cpp#L52)에서는 7키에 50ms마다 단일 일반 노트를 배치했다. 실행 파일을 두 번 돌렸다. 표는 각 실행에서 1회 예열 후 9회 생성 시간의 중앙값과 마지막 생성 중 일반 `operator new` 요청량이다. [벡터 예약 하한](probes/hw_cost.cpp#L87)은 원소 크기와 용량의 곱으로 계산했다. 누적 요청량에는 임시 할당이 포함되며 상주 메모리는 측정하지 않았다.

| 노트 수 | 벡터 네 개의 예약 하한 | 생성 중 누적 요청 | 생성 시간 1·2차 |
| ---: | ---: | ---: | ---: |
| 1,000 | 168,168B | 213,876B | 39·39µs |
| 10,000 | 1,680,168B | 2,070,564B | 412·405µs |
| 50,000 | 8,400,168B | 10,118,804B | 3,319·3,027µs |

일반 판정 경로가 필요할 때만 후보 공간과 키음 목록을 준비한다. 레인 초기화는 분리하고, [연습 재시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2161)·리플레이·실시간 시작 실패에서 기존 판정과 첫 키음이 유지되는지 확인한다.

<a name="x20"></a>

## X20 · P3 · 측정 · 구간을 지정하지 않은 연습에서 일반 키를 놓을 때마다 차트 전체를 훑는다

[선곡 화면의 연습 명령](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3166)으로 [연습 플래그만 켠 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2515)는 [구간 정보가 없어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L412) [일반 판정 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayAuthorityPolicy.cpp#L11)를 쓴다. [키 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8572)마다 [모든 마디의 모든 타임라인에서 해당 레인의 롱노트를 찾는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RhythmLaneInputController.cpp#L626). 일반 노트뿐이어도 같은 탐색을 한다.

[같은 차트 실험](probes/hw_cost.cpp#L77)에서 0번 레인을 눌린 상태로 만든 뒤 16번 해제하는 구간을 1회 예열하고 9회 측정했다. 1회당 평균의 중앙값은 노트 1천·1만·5만 개에서 각각 3.82µs·40.38µs·661.23µs였다. 두 번째 실행에서는 각각 3.84µs·39.19µs·545.12µs였다. 실시간 워커의 해제 비용은 포함하지 않는다. 유지 중인 롱노트의 끝점을 레인별로 추적하고, 배치 변경으로 끝점이 원래 슬롯을 벗어난 경우에도 같은 결과가 나오는지 확인한다.

<a name="x21"></a>

## X21 · P3 · 코드 · 입력 설정에 변경이 없어도 매 프레임 SDL 메인 스레드에 포인터 조회를 요청한다

[설정 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L285)에서 입력 탭이 열려 있으면 [화면 재구성 요청 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L362)의 인자로 [포인터 상태 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L185)를 실행한다. [재구성 요청이 없어서 즉시 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInputRebuild.h#L34)할 때도 이미 메인 스레드에 [동기 호출](../../../src/platform/IOSApplicationRuntime.h#L80)을 보낸 뒤다. 마우스 왼쪽 버튼을 누르지 않았다면 터치 장치와 각 장치의 접촉 목록을 조회하고 해제한다. [화면 설정 타이머](lifecycle.md#e02)와 별개의 호출이다.

재구성할 요청이 있고 이전 이벤트가 끝났을 때만 포인터 조회 함수를 호출한다. 조회를 세는 대역으로 변경 없는 100프레임과 바인딩을 바꾸고 손을 떼는 프레임을 나눠 확인한다. 전자는 조회 0회, 후자는 드래그 도중 재구성이 없어야 한다.

<a name="x22"></a>

## X22 · P3 · 재현 · 축 감도 입력란에 들어갔다가 다른 곳을 누르기만 해도 저장값이 바뀐다

[편집기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1107)는 [소수점 두 자리로 반올림한 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L168)을 입력란에 넣는다. [숫자 해석](../../../src/settings/NumericInput.h#L30)은 더 많은 자릿수를 받아들이고, [입력란 밖을 눌러 편집을 끝내면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1206) 텍스트를 바꾸지 않아도 [완료 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextInputBox.cpp#L1227)이 실행된다. [표시 문자열을 다시 해석한 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1116)이 실제 저장값과 다르면 [새 값으로 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L172)한다.

[합성 실험](probes/hw_events.cpp#L179)은 패드 축의 양의 방향에 0.204를 입력하고 편집기와 같은 방식으로 표시한 0.20을 다시 전달했다. 유효한 값끼리도 저장 콜백이 두 번 실행됐다. 같은 원시값 6,600을 입력했을 때 처음에는 눌리지 않았고 두 번째에는 눌렸다. 실험은 숫자 해석·저장·입력 처리까지 실행했고, 편집 종료 조건은 코드로 확인했다. 표시 문자열이 그대로면 저장을 생략하거나 편집 시 원래 정밀도를 유지한다. 편집하지 않고 닫는 경우와 실제 값을 바꾸는 경우를 나눠 검사한다.

## 검증 대기

- [macOS 실시간 키보드](../../../src/input/MacRealtimeKeyboardBackend.mm#L139)는 보조 키의 왼쪽·오른쪽 상태 비트만 확인한다. [SDL](../../../SDL/src/video/cocoa/SDL_cocoakeyboard.m#L236)은 이 비트들이 통합 상태와 모순될 때 통합 상태를 사용한다. 실제 장치나 입력 경로가 이 조합을 전달하는지는 확인하지 못했다.
- [Linux 포커스 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LinuxRealtimeKeyboardBackend.cpp#L228) 직전의 키가 [다시 활성화한 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/NativeKeyboardInputState.h#L33)보다 오래되면 거부된다. [합성 실험](probes/hw_events.cpp#L109)에서 12ms에 포커스 복귀를 관측하면 10ms 누름이 사라졌고, 포커스 유지 중에는 통과했다. [다른 앱의 키를 거르는 의도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/native_keyboard_input_tests.cpp#L24)와 실제 창 복귀 직후의 첫 키 누락을 구분하려면 운영체제의 포커스 변경 시각과 입력 시각을 함께 확인해야 한다.
- [Android MIDI 열기 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowMidiManager.java#L175)는 요청의 세대를 확인하기 전에 장치 번호를 대기 목록에서 지운다. 같은 번호의 분리·재연결 사이에 이전 열기 결과가 도착할 수 있는지는 확인하지 못했다. [정상적인 종료·재시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L654)에서는 관리자를 새로 만들므로 그 경우는 제외한다.

## 제외한 후보

- [동일 일련번호에 서로 다른 장치 경로](../../../src/input/InputDeviceIdentity.h#L23)가 붙을 때 기존 기본 ID를 폐기하는 동작은 명시된 정책이다. X02·X03은 같은 ID를 계속 공유하는 경우만 다룬다.
- [스캔 코드 변환표](../../../src/input/InputNormalizer.cpp#L9)에서 일반 Enter 누락을 의심했으나 [현재 입력기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RhythmInputHandler.cpp#L61)가 쓰는 [스캔 코드 경로](../../../src/input/InputNormalizer.cpp#L423)는 유효한 값을 직접 통과시킨다.
- [방향 패드의 출력 버퍼가 작으면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/SDLInputBackend.cpp#L797) 일부 전환을 생략하지만 [플레이 호출부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1597)는 네 방향을 모두 담을 수 있다. [장치 분리 때 방향 상태가 남을 가능성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L190)도 비활성화 시 목록을 비우는 것으로 확인했다.
