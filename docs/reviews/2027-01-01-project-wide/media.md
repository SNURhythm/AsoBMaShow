# 목록과 화면의 포인터 입력

<a name="m01"></a>

## M01 · P2 · 재현 · 목록이 우클릭과 휠 버튼 해제로 행을 실행한다

[RecyclerView](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L111)는 누를 때 왼쪽 버튼만 받지만 놓을 때는 왼쪽만 무시한다. 나머지 버튼의 해제가 141행의 선택 호출로 내려간다. [메인 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1658)의 곡 변경과 미리듣기, [저장 공간 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L247)의 펼치기 동작 등이 영향을 받는다. [pointers.cpp](probes/pointers.cpp)에서 오른쪽과 가운데 모두 누를 때 0회, 놓을 때 2번 행 실행을 확인했다. 왼쪽 누름만 처리하고 다른 해제는 통과시킨다.

<a name="m02"></a>

## M02 · P2 · 재현 · 누른 동안 데이터가 교체되면 다른 항목이 실행된다

[setItems와 setItemProvider](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L278)는 선택과 스크롤만 초기화하고 누른 행 번호와 손가락을 유지한다. [해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L198)는 번호만 검사한다. [저장 공간 측정 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L630)처럼 비동기로 행 순서가 바뀔 수 있다. [pointers.cpp](probes/pointers.cpp)에서 값 2를 누른 채 목록을 교체하면 같은 위치에서 손을 떼는 순간 22가 실행됐다. 교체 시 제스처를 취소하거나 누른 항목의 안정적인 ID와 데이터 세대를 대조한다.

버튼을 가진 행은 [재사용 대기열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L885)에서도 캡처가 보존됐다. [hidden_controls.cpp](probes/hidden_controls.cpp)에서 2번 행의 버튼을 누르고 목록을 비운 뒤 새 데이터에 재사용하면 102번의 새 클릭 콜백이 실행됐다. 일반 행의 선택 취소와 함께 재활용 시 자식의 포인터 입력도 취소한다.

<a name="m03"></a>

## M03 · P2 · 재현 · 두 번째 손가락이 첫 손가락의 스크롤을 가로채고 행을 연다

[RecyclerView](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L144)는 기존 활성 접촉을 확인하지 않고 ID, 누른 행, 드래그 여부를 덮어쓴다. [pointers.cpp](probes/pointers.cpp)에서 첫 손가락으로 40만큼 끌고 두 번째 손가락을 누른 뒤 놓자 3번 행이 실행됐다. 첫 손가락으로 20 더 움직여도 오프셋은 40 그대로였다. [ScrollView](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ScrollView.cpp#L338)처럼 활성 접촉이 끝날 때까지 추가 접촉을 무시하거나 다중 접촉 시 선택 제스처를 명시적으로 취소한다.

<a name="m04"></a>

## M04 · P2 · 재현 · 행 안의 버튼에서 드래그하면 목록이 멈추고 버튼이 실행될 수 있다

[목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L79)은 자식이 누름을 소비하면 드래그 시작을 기록하지 않는다. [전달 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L622)에는 손가락 이동도 없다. [버튼](../../../src/view/Button.cpp#L458)은 같은 손가락을 영역 안에서 놓으면 클릭한다. [저장 공간의 보관 파일 선택 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L79)이 있는 영역에서는 위로 스크롤하려다 [여러 곡의 선택을 바꿀 수 있다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L235).

[row_controls.cpp](probes/row_controls.cpp)에서 같은 행의 빈 곳과 버튼을 각각 25만큼 끌었다. 빈 곳에서는 스크롤 25, 클릭 0회였다. 버튼에서는 스크롤 0, 클릭 1회였다. 버튼 밖으로 60만큼 끌면 클릭도 스크롤도 없었다. 양쪽 모두 누름·이동·해제 순서를 유지해 [G01](play.md)의 이벤트 순서 문제와 분리했다. 부모가 버튼 누름을 추적하고 이동량이 기준을 넘으면 버튼을 취소한 뒤 스크롤로 전환한다.

<a name="m05"></a>

## M05 · P2 · 재현 · 목록을 벗어난 영역에서 화면에 없는 다음 행의 버튼이 작동한다

[그리기 영역](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L52)은 목록 크기로 잘리지만, [이벤트 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L79)은 목록 안인지 확인하기 전에 [여분으로 만든 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L864)까지 순회한다. [키보드 탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L397)은 이와 달리 화면에 걸친 행만 고려한다. [보관 파일 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L235) 등 행의 하위 버튼이 대상이다. 덮고 있는 형제 컨트롤이 먼저 누름을 소비하지 않을 때 발생한다.

[hidden_controls.cpp](probes/hidden_controls.cpp)에서 높이 205의 목록에 60 높이 버튼 행 6개를 뒀다. y=200과 그 아래 y=220이 모두 4번 행을 실행했다. 아예 보이지 않는 y=270의 5번도 실행됐고, 미리 만들지 않은 y=330은 실행되지 않았다. 새 누름과 클릭 확정은 목록의 실제 노출 영역으로 한정하되, 영역 밖에서 놓은 포인터의 캡처 해제는 보장한다.

<a name="m06"></a>

## M06 · P2 · 재현 · 버튼을 누른 동안 탭이 숨겨지면 다시 돌아와도 새 터치가 먹지 않는다

[페이지 숨김](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L621)은 활성 접촉을 취소하지 않는다. 숨겨진 동안 [이벤트 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L544)을 일찍 끝내므로 그 사이 놓은 손가락이 [버튼](../../../src/view/Button.cpp#L458)에 남는다. 다른 컨트롤이 해제를 소비하며 별도로 취소해 주지 않고 다음 접촉의 ID가 다르면 계속 무시된다.

[hidden_controls.cpp](probes/hidden_controls.cpp)에서 누름→숨김→해제→다시 표시 순서 뒤 서로 다른 세 손가락 ID로 누르면 0회, 숨기기 직전에 입력을 취소한 대조군은 3회 클릭됐다. 예를 들어 [음악 라이브러리 재생 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L1347)을 누른 채 [숫자 키로 탭 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L652) 시 [속도 슬라이더만 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3041)하고 나머지 [페이지는 숨긴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2716). 컨트롤에서 재현했고 장면 전환은 코드로 확인했다. 비표시로 전환할 때 해당 하위 트리의 캡처를 해제한다.
