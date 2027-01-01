# 오디오·영상·렌더링·스킨·화면

## M01 · P2 · 재현 · 목록이 우클릭과 휠 버튼 해제로 행을 실행한다

[RecyclerView](../../../src/view/RecyclerView.h#L111)는 누를 때 왼쪽 버튼만 받지만 놓을 때는 왼쪽만 무시한다. 나머지 버튼의 해제가 141행의 선택 호출로 내려간다. [메인 메뉴](../../../src/scene/MainMenuScene.cpp#L1658)의 곡 변경과 미리듣기, [저장 공간 목록](../../../src/scene/StorageManagementScene.cpp#L247)의 펼치기 동작 등이 영향을 받는다. [pointers.cpp](probes/pointers.cpp)에서 오른쪽과 가운데 모두 누를 때 0회, 놓을 때 2번 행 실행을 확인했다. 왼쪽 누름만 처리하고 다른 해제는 통과시킨다.

## M02 · P2 · 재현 · 누른 동안 데이터가 교체되면 다른 항목이 실행된다

[setItems와 setItemProvider](../../../src/view/RecyclerView.h#L278)는 선택과 스크롤만 초기화하고 누른 행 번호와 손가락을 유지한다. [해제](../../../src/view/RecyclerView.h#L198)는 번호만 검사한다. [저장 공간 측정 갱신](../../../src/scene/StorageManagementScene.cpp#L630)처럼 비동기로 행 순서가 바뀔 수 있다. [pointers.cpp](probes/pointers.cpp)에서 값 2를 누른 채 목록을 교체하면 같은 위치에서 손을 떼는 순간 22가 실행됐다. 교체 시 제스처를 취소하거나 누른 항목의 안정적인 ID와 데이터 세대를 대조한다.

## M03 · P2 · 재현 · 두 번째 손가락이 첫 손가락의 스크롤을 가로채고 행을 연다

[RecyclerView](../../../src/view/RecyclerView.h#L144)는 기존 활성 접촉을 확인하지 않고 ID, 누른 행, 드래그 여부를 덮어쓴다. [pointers.cpp](probes/pointers.cpp)에서 첫 손가락으로 40만큼 끌고 두 번째 손가락을 누른 뒤 놓자 3번 행이 실행됐다. 첫 손가락으로 20 더 움직여도 오프셋은 40 그대로였다. [ScrollView](../../../src/view/ScrollView.cpp#L338)처럼 활성 접촉이 끝날 때까지 추가 접촉을 무시하거나 다중 접촉 시 선택 제스처를 명시적으로 취소한다.

## M04 · P2 · 재현 · 행 안의 버튼에서 드래그하면 목록이 멈추고 버튼이 실행될 수 있다

[목록](../../../src/view/RecyclerView.h#L79)은 자식이 누름을 소비하면 드래그 시작을 기록하지 않는다. [전달 목록](../../../src/view/RecyclerView.h#L622)에는 손가락 이동도 없다. [버튼](../../../src/view/Button.cpp#L458)은 같은 손가락을 영역 안에서 놓으면 클릭한다. [저장 공간의 보관 파일 선택 버튼](../../../src/scene/StorageManagementScene.cpp#L79)이 있는 영역에서는 위로 스크롤하려다 [여러 곡의 선택을 바꿀 수 있다](../../../src/scene/StorageManagementScene.cpp#L235).

[row_controls.cpp](probes/row_controls.cpp)에서 같은 행의 빈 곳과 버튼을 각각 25만큼 끌었다. 빈 곳에서는 스크롤 25, 클릭 0회였다. 버튼에서는 스크롤 0, 클릭 1회였다. 버튼 밖으로 60만큼 끌면 클릭도 스크롤도 없었다. 양쪽 모두 누름·이동·해제 순서를 유지해 [G01](play.md)의 이벤트 순서 문제와 분리했다. 부모가 버튼 누름을 추적하고 이동량이 기준을 넘으면 버튼을 취소한 뒤 스크롤로 전환한다.
