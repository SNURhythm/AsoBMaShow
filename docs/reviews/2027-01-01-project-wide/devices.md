# 입력 장치·바인딩·컨트롤러

[입력 사양](../../features/input-and-controllers.md)의 물리 이벤트부터 프로필 저장과 논리 입력까지 검토했다. 실제 기기나 사용자 프로필은 사용하지 않았다. [dev_bindings.cpp](probes/dev_bindings.cpp)는 가상 백엔드로 입력을 보내고 임시 JSON을 저장한 뒤 다시 읽어 실제 플레이 라우터의 출력을 비교한다. 레인 번호는 별도 표시가 없으면 내부 번호다.

<a name="b01"></a>

## B01 · P2 · 재현 · 단일 플레이 모드에서 2P로 등록한 키가 플레이 중 동작하지 않는다

[플레이어 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L430)은 모든 모드에 1P·2P를 제공한다. [모드 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L638)도 기존 플레이어를 유지하며 [바인딩 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1029)은 선택값을 그대로 전달한다. [실시간 플레이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2605)와 [설정 미리보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L569)의 [활성 범위](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LogicalGameplayInputAdapter.cpp#L24)는 10·14·48키에서만 2P를 포함한다.

[실험](probes/dev_bindings.cpp)에서 2P 첫 행에 패드 버튼을 등록하자 7키와 14키 모두 한 건씩 저장됐다. 같은 버튼을 누르면 14키는 레인 8을 눌렀고 7키는 아무 신호도 보내지 않았다. 단일 모드에서 1P로 선택을 제한하고, 2P에서 모드를 전환할 때 선택 표시와 실제 편집 범위가 함께 바뀌는지 확인한다. 기존 비활성 바인딩의 임의 삭제는 피한다.

<a name="b02"></a>

## B02 · P2 · 재현 · 축 반전 뒤 충돌 경고가 실제 입력 방향과 반대로 뜬다

[축 반전 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1158)은 [반전 여부만 수정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L199)한다. [게임의 방향 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L38)은 반전을 적용한 후 부호를 사용하지만 [중복 검사와 충돌 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L354), [비교식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputProfile.cpp#L177), [교체 시 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L118)는 저장된 방향만 비교한다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/input_binding_resolver_tests.cpp#L265)는 반전 후 단일 입력의 활성화만 확인한다.

[실험](probes/dev_bindings.cpp)에서 양의 축을 레인 0에 등록해 반전한 뒤 음의 축을 레인 1에 등록했다. 경고 없이 두 건이 저장되고 −1 한 번에 두 레인이 함께 눌렸다. 어느 쪽에도 반응하지 않는 +1을 레인 2에 등록할 때는 도리어 충돌 한 건이 떴다. 실제로 반응하는 방향을 기준으로 중복 검사·반전·교체를 통일하고 반전 전후에 각각 한 방향만 작동하는지 검증한다.

<a name="b03"></a>

## B03 · P2 · 재현 · MIDI 타건 감도를 높이면 오히려 약한 입력이 사라진다

[MIDI 노트 편집기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInputLayout.h#L60)는 활성화 임계값만 보여 준다. [입력값 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L168) 시 [숨겨진 해제 임계값 0.10](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputTypes.h#L116) 이하를 넣으면 [순서 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputProfile.cpp#L87)가 전체 임계값을 기본값으로 되돌린다. 편집기는 이때 생긴 진단을 버린다. [노트의 세기](../../../src/input/MidiMessageParser.cpp#L183)는 타건 속도값을 127로 나눈 값이다.

[실험](probes/dev_bindings.cpp)에서 속도값 100으로 등록한 노트에 0.11을 설정하면 속도값 15도 눌렸다. 0.05로 낮추면 오류 메시지 없이 0.20이 저장되고 같은 15가 무시됐다. MIDI 노트의 해제 임계값을 활성화 값에 맞춰 조정하거나 편집 전에 제약을 명시하고 유효하지 않은 변경만 거부한다. 약한 타건과 속도값 0으로 보내는 해제, 저장 후 재로드를 함께 확인한다.

<a name="b04"></a>

## B04 · P1 · 재현 · 일시 정지 중 START·SELECT를 놓아도 긴 동시 누름으로 판정해 플레이를 중단할 수 있다

- [정지 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4992)가 [실시간 라우터를 비활성화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2758)한 동안에도 [키 이벤트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1679)는 들어온다. START·SELECT는 두 경로로 전달된다. [일반 명령 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5157)는 해제를 무시하며, [조작 상태를 갱신하는 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1524)는 [비활성 상태에서 출력이 끊긴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RealtimePhysicalInputRouter.cpp#L195). [재개 시 동기화 대상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RealtimePhysicalInputRouter.cpp#L15)에는 레인과 스크래치만 있다. [Android 전용 경로](../../../src/input/AndroidRealtimeInputGate.h#L31)는 정지 전에 해제하므로 이 조건에서 제외했다.
- [dev_pause.cpp](probes/dev_pause.cpp)는 실제 라우터와 [START·SELECT 상태 기계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/StartSelectControl.h#L311)를 연결하고 장면의 [이벤트 선별 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1181)을 적용했다. 7키 기본 Q·W를 100·110ms에 누르고 150ms에 일시 정지한 뒤 200·210ms에 두 키를 놓았다. 1,200ms에 검사하자 종료 명령이 한 번 발생했다. 정지 없는 대조군은 0번이었다. Q만 같은 방식으로 놓고 재개한 후 S를 누르면 배속 변경 명령 −1도 나왔다.
- [장면은 정지 중에도 이 명령을 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7701)하고 일반 플레이에서 [종료 명령을 실행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5279)해 [남은 노트를 실패 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5332)한다. 실험은 종료 명령까지 확인했다. 일반 레인의 보유 정책과 별도로 정지 시 시스템 키 상태를 해제하고 타이머도 취소한다. 정지 전후 Q·W의 누름·해제, 장치 분리, 재개 후 첫 일반 키와 리플레이의 해제 짝을 확인한다.

<a name="b05"></a>

## B05 · P2 · 재현 · 일시 정지 중 스크래치를 반대로 바꾸면 손을 뗀 뒤에도 레인 커버가 움직인다

[반대 방향으로 누른 채 재개](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/RealtimePhysicalInputRouter.cpp#L87)하면 방향 교체를 리플레이 전용으로 보낸다. [장면의 명령 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1194)는 이때 스크래치를 무시한다. 이어서 반대 방향을 놓으면 [기존 방향과 다르므로 해제가 무시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/StartSelectControl.h#L279)되고, 이후 START를 누를 때 [반복 조정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/StartSelectControl.h#L284)이 시작된다.

[dev_pause.cpp](probes/dev_pause.cpp)에서 오른쪽 Shift를 누르고 정지 중 왼쪽 Shift로 교체했다. 재개 후 왼쪽 Shift까지 놓고 Q만 누른 채 두 번 검사하자 커버 조정량은 합계 +11이었다. 정지 없는 대조군은 0이었다. [적용 배율](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5259)은 1단위당 0.1%p다. 방향 교체 시 조작 상태도 동기화하고 재개 시 마지막으로 전달한 방향을 갱신한다. 양방향 교체와 연속 두 번 정지, 최종 해제 후 START·SELECT만 눌러도 추가 조정이 없는지 검사한다.

<a name="b06"></a>

## B06 · P2 · 재현 · 드래그로 이미 눌린 레인에 진입하면 다른 손가락까지 모두 해제된다

- [드래그 모드가 적용된 모바일 레이아웃](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2488)에서 누른 레인을 다른 손가락으로 다시 [직접 누르면 무시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L933)한다. 같은 곳으로 [이동하면 기존 레인을 먼저 놓고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L1025) [목적지 점유를 실패로 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L670)한다. [라우터의 복구 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L879)을 받은 [장면은 입력을 중단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1741)하고 [전체 접촉을 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2977)한다.
- [dev_touch.cpp](probes/dev_touch.cpp)는 실제 7키 가상 컨트롤러를 만들고 레인 0·1을 유지한 채 세 번째 손가락으로 2에서 0으로 이동했다. 모든 이벤트 전달이 성공했는데도 복구 요청이 나왔다. 장면처럼 `cancelAll`을 호출하자 레인 2에 이어 0·1도 해제됐다. 처음부터 0을 중복해서 누른 대조군에는 요청도 해제도 없었다.
- 다른 손가락이 차지한 레인은 정상적인 이동 중 충돌로 처리한다. 세 번째 손가락이 다시 빈 레인으로 움직이면 새로 누를 수 있고, 무관한 롱노트는 계속 유지되며 실제 전송 실패만 복구를 요청하는지 검사한다.

<a name="b07"></a>

## B07 · P2 · 재현 · 드래그 모드에서 반시계 방향으로 한 번 긁으면 스크래치가 여러 번 눌린다

[플릭](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L776)과 [회전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L855)은 현재 방향을 손가락의 리플레이 정보에 저장한다. 다음 [이동 시 같은 영역인지 판단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L1008)할 때 이 방향까지 영역의 [기본 시계 방향](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlayback.h#L38)과 비교한다. 반시계 방향이면 같은 레인 안에서도 매번 새 영역으로 처리해 해제하고 동작을 다시 기다린다.

[dev_touch.cpp](probes/dev_touch.cpp)에서 [1P 가상 플래터](../../../src/scene/play/VirtualControllerLayout.cpp#L211)를 10ms에 누르고 같은 방향으로 네 번 이동한 뒤 60ms에 놓았다. 드래그를 켜고 위로 움직이면 20·40ms에 눌리고 30·50ms에 해제됐다. 아래 방향과 드래그를 끈 양방향은 모두 20ms에 누르고 60ms에 해제했다. 영역의 고정 정보와 진행 중인 방향을 분리한다. [탭과 플래터 사이 이동](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/realtime_touch_input_router_tests.cpp#L1107)은 유지하며 두 방향의 연속 이동·실제 반전·회전 정지 시점을 확인한다.

<a name="b08"></a>

## B08 · P2 · 재현 · 가상 턴테이블을 4° 돌리면 시작 위치에 따라 회전량이 0단계 또는 2단계가 된다

[가상 플래터](../../../src/scene/play/VirtualControllerLayout.cpp#L219)는 정원이며 화면 좌표로 바꾸면 [가로·세로 반지름이 다르다](../../../src/scene/play/VirtualControllerLayout.cpp#L382). [중앙 무시 영역](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L44)은 반지름으로 나누지만 [시작 각도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L694)와 [이동 각도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L798)는 화면 비율의 영향을 그대로 받는다. [3°마다 발생하는 신호](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L13)가 위치마다 달라진다.

[dev_touch.cpp](probes/dev_touch.cpp)에서 가로세로 배율을 1로 두고 반지름 75% 지점을 실제 4°씩 돌렸다. 900×900에서는 오른쪽과 아래 모두 4°로 인식해 한 번씩 눌렸다. 1600×900에서는 오른쪽에서 7.09°로 인식해 두 단계와 누름 한 번, 아래에서 2.25°로 인식해 단계와 누름 모두 0이었다. 두 각도를 계산할 때 각각 X·Y 반지름으로 거리를 나눈다. 가로·세로 화면과 서로 다른 시작점에서 각도·누름·START 조정량을 대조한다.

<a name="b09"></a>

## B09 · P3 · 재현 · 가상 START·SELECT에서 빈 곳을 거쳐 같은 버튼으로 돌아오면 다시 눌리지 않는다

[가상 시스템 버튼](../../../src/scene/play/VirtualControllerLayout.cpp#L182)은 공통 레인 번호 −1과 각기 다른 리플레이 식별자를 쓴다. 드래그 중 [빈 영역으로 나가면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L1001) [해제 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L724)가 레인을 −1로 바꾸고 이전 식별자를 남긴다. 같은 버튼으로 돌아가면 [동일 영역 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L1015)를 통과해 새 누름을 생략한다.

[dev_touch.cpp](probes/dev_touch.cpp)의 START → 빈 곳 → START는 누름·해제 두 건만 출력했다. 마지막 목적지를 SELECT로 바꾸면 세 번째 누름까지 나왔다. 소유권 해제와 함께 영역 식별자를 비우고 같은 버튼 재진입과 빈 곳에 머무는 동안 다른 손가락이 누르는 경우를 검사한다. [기존 직접 이동 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/realtime_touch_input_router_tests.cpp#L2792)는 중간에 빈 곳을 거치지 않는다.

<a name="b10"></a>

## B10 · P3 · 코드 · 바인딩 교체 경고에 목록과 다른 레인 번호가 뜬다

[설정 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInputActions.h#L48)은 각 플레이어의 첫 행을 1로 표시하고 별도로 실제 레인을 계산한다. [충돌 경고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1261)는 [실제 레인 번호를 그대로 출력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L145)한다. 7키 첫 행에 등록한 버튼을 다른 행에 다시 지정하면 [안내 문구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L1812)에는 레인 0이 나온다. 14키 2P의 첫 행은 레인 8로 나온다. 교체를 누르면 [첫 행의 바인딩이 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L118)된다.

범위와 동작으로 목록에 표시한 이름을 찾아 경고에서도 쓴다. [기존 목록 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/view_layout_tests.cpp#L1226)에 양쪽 플레이어와 스크래치 없는 모드, 예전 디지털 스크래치의 경고 문구가 실제 교체 대상과 일치하는지 추가한다.

<a name="b11"></a>

## B11 · P3 · 코드 · 자이로 바인딩이 없어도 프로필·IR 설정을 열면 센서 측정을 요청한다

[기본 진입 탭](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L73)이 프로필이나 IR일 때도 [입력 모니터를 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L183)하고 [매번 활성 탭을 확인하기 전에 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L349)한다. [입력 탭에서 나갈 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneOrganization.cpp#L40)는 등록 대기만 취소하고 [설정 장면을 닫을 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L417) 구독을 해제한다. 그동안 [모니터의 구독](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L63)만으로 [센서 활성화 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputDeviceRegistry.cpp#L532)이 충족된다.

지원 기기에서는 [Android 백엔드](../../../src/input/AndroidGyroscopeInputBackend.cpp#L277)도 이 요청을 받는다. iOS는 [초당 120회 간격](../../../src/input/IOSGyroscopeInputBackend.mm#L31)을 지정하고 [동작 측정을 요청](../../../src/input/IOSGyroscopeInputBackend.mm#L289)한다. 실제 표본 빈도와 전력은 측정하지 않았다. 입력 탭이 보이는 동안에만 모니터 수요를 유지한다. [기존 구독 수명 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/input_capture_controller_tests.cpp#L169)를 장면 탭 전환까지 확장해 바인딩 없는 경우에만 입력 탭 이탈 시 측정이 멈추는지 확인한다.

<a name="b12"></a>

## B12 · P2 · 재현 · 게임패드 동쪽 버튼에 일시 정지를 등록하면 그 버튼의 메뉴 뒤로 가기 기능이 사라진다

[설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInputActions.h#L89)에서 7키 일시 정지를 동쪽 버튼에 등록한 후 같은 배열로 [메뉴 탐색을 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SceneNavigation.cpp#L34)하면 [등록된 패드 버튼 전체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/NavigationInput.cpp#L16)를 [표준 탐색에서 제외](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/NavigationInput.cpp#L164)한다. 키보드와 달리 해당 동작이 메뉴용인지 확인하지 않는다. [메뉴 해석기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectInputBindingAdapter.cpp#L169)는 START·SELECT와 [레인·스크래치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectInputBindingAdapter.cpp#L59)만 처리한다.

[dev_nav.cpp](probes/dev_nav.cpp)에서 같은 버튼에 대해 미등록 시 [사양에 따른 뒤로](../../features/input-and-controllers.md#L52), 일시 정지 등록 시 명령·이동·단축키 전부 없음, 레인 1 등록 시 뒤로와 단축키 한 건을 확인했다. 메뉴에서 해석 가능한 동작이 있을 때만 기본 탐색을 대체한다. [기존 패드 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/navigation_input_tests.cpp#L494)에 일시 정지·재시도·커버 조절 전용 버튼과 일반 레인 버튼을 함께 둔 경우를 추가한다.

<a name="b13"></a>

## B13 · P2 · 재현 · 같은 축의 한 방향에 스크래치를 등록하면 반대 방향의 START가 메뉴에서 사라진다

[축의 반대 방향은 별도로 등록 가능](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputProfile.cpp#L177)하다. 그러나 [메뉴 탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/NavigationInput.cpp#L202) 중 [아날로그 스크래치가 처리되면 일반 바인딩은 건너뛴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectInputBindingAdapter.cpp#L128). [장치와 축 번호만 같으면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectInputBindingAdapter.cpp#L9) 스크래치가 [해당 축을 전부 소비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectInputBindingAdapter.cpp#L199)한다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/navigation_input_tests.cpp#L359)는 같은 축을 서로 다른 키 모드에 등록한다.

[dev_nav.cpp](probes/dev_nav.cpp)에서 7키 왼쪽 스틱 X축을 0 → −0.8 → 0으로 움직였다. 음의 방향 START만 있으면 확인 명령이 나왔다. 양의 방향에 시계 방향 스크래치를 추가하면 확인 명령은 사라지고 스틱을 놓을 때 기본 설정에서 이동량 −89가 나왔다. 스크래치만 아날로그 경로로 보내고 나머지 바인딩은 일반 해석기에 전달한다. 축 양쪽에 서로 다른 동작을 등록할 때의 이동 정책도 명시하고 같은 모드·다른 모드와 양방향 스크래치 전용 조합을 함께 검사한다.

<a name="b14"></a>

## B14 · P2 · 재현 · 설정에서 바꾼 메뉴 버튼이 장면을 나갔다 돌아와야 적용된다

[장면을 연결할 때](../../../src/scene/SceneManager.cpp#L34) [탐색기를 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SceneNavigation.cpp#L11)하면서 [프로필을 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectInputBindingAdapter.h#L49)한다. 이후 등록을 마치면 [저장과 자이로 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L805)을 거쳐 [활성 프로필을 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L405)한다. 캡처 중 [호출되는 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SceneNavigation.cpp#L172)는 [입력 상태만 비운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/NavigationInput.cpp#L397). 같은 설정 장면에서는 새 바인딩을 다시 읽지 않는다.

[dev_bindings.cpp](probes/dev_bindings.cpp)에서 메뉴 탐색기를 만든 후 패드 동쪽 버튼에 START를 등록해 저장했다. 입력 상태를 비운 기존 탐색기는 해당 버튼을 뒤로, 같은 프로필로 새로 만든 탐색기는 확인으로 처리했다. 확인하려고 누른 버튼이 설정 화면에서 뒤로 동작할 수 있다. 저장 성공이나 프로필 교체가 끝난 시점에 기존 키의 누름 상태를 정리하고 새 구성을 적용한다. 등록·교체·삭제·저장 실패 직후 같은 설정 탭과 다음 장면에 동일한 명령이 전달되는지 확인한다.

## 검증 대기

- [기본 플레이 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L4444)은 균등 분할할 레인 배열을 넘긴다. [가상 버튼을 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1037)하면 [이미 영역이 있다는 이유로 균등 분할을 생략](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L529)한다. 명시적 영역이 있는 스킨에서는 [가상 버튼 밖의 스킨 영역도 사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeTouchInputRouter.cpp#L430)한다. 두 화면에서 가상 버튼 밖의 플레이 필드도 함께 눌러야 하는지 확인이 필요하다.
- [장치 선택](../../features/settings-and-user-interface.md#L243)은 [목록을 필터링](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1039)해도 [등록 대상을 해당 장치로 제한하지 않는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L1029). 다른 패드를 누르면 새 바인딩이 현재 목록에 보이지 않을 수 있다. 장치 필터가 표시만 제어하는지 등록 범위까지 제한하는지에 따라 판단이 달라진다.

## 제외한 후보

- [축 등록 기준 0.20](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/input_capture_controller_tests.cpp#L432)과 [MIDI 제어 신호 등록 기준 0.50](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/input_capture_controller_tests.cpp#L947)의 차이는 기존 테스트가 명시한 동작이다. B03은 등록 후 노트의 감도 편집을 다룬다.
- 프로필 버전은 [음수·실수 검사 후 부호 없는 64비트 정수로 비교](../../../src/input/InputProfileStore.cpp#L454)하므로 큰 버전을 현재 버전으로 잘못 읽는 경로를 찾지 못했다.
- [등록 중 메뉴 입력 차단 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.h#L91)은 저장 직후에도 유지되며 [이후 갱신에서 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L351)된다. 등록에 쓴 한 번의 누름이 즉시 메뉴를 실행한다는 증거는 없었다. B14는 등록 완료 후 다시 눌렀을 때의 결과다.
