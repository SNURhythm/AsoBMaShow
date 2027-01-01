# 프레임 내 입력 순서와 노트 표시

<a name="g01"></a>

## G01 · P2 · 재현 · 같은 프레임의 드래그가 탭으로 바뀐다

[이벤트 큐](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/ApplicationEventQueue.cpp#L117)는 누름과 해제를 경계로 이동을 합치지만 [메인 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1571)는 마우스·손가락 이동만 프레임 끝(1641–1650행)으로 미룬다. 해제는 1602행 부근에서 즉시 장면으로 보낸다. 입력 장치 레지스트리와 장면이 서로 다른 순서를 받는다. [차트 뷰어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L690)는 이동 거리 갱신 전에 터치를 지우고 커서를 옮길 수 있다.

[pointers.cpp](probes/pointers.cpp)에서 높이 60인 실제 목록 행을 y=90에서 누르고 70으로 옮겨 놓았다. 정상 순서는 20만큼 스크롤하고 선택하지 않았다. 메인 루프와 같은 누름→해제→이동 순서는 2번 행을 활성화하고 스크롤이 0이었다. 장면에 전달되는 순서를 주입한 컨트롤 실험이다. 실제 기기에서 프레임을 캡처하지 않았다. 이동을 합칠 때 해제·취소·다음 누름·창 변경 전에 대기 중인 이동을 먼저 전달한다.

<a name="g02"></a>

## G02 · P2 · 재현 · 선택 스킨에서 곡 시작 전에 같은 레인의 첫 두 노트가 겹친다

[기본 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L3589)는 첫 시각의 위치를 다음 시각의 출발점으로 쓴다. [선택 스킨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7141)의 [위치 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L415)은 첫 행에서 `y`만 고치고 누적 좌표 `futureY`는 판정선에 둔다. 두 번째 이후 노트가 첫 박까지 움직이지 않는다. [시작 전 시간](../../../tests/gameplay_scroll_geometry_tests.cpp#L145)과 [표시 보정](../../../src/scene/play/GamePlayTiming.h#L75)으로 0초 이전을 표시할 때 발생한다.

[proj_scroll.cpp](probes/proj_scroll.cpp#L61)에서 120 BPM, 2배속, 0초부터 같은 레인에 0.5초 간격의 노트 네 개를 둔 PMS를 읽었다. 시작 0.5초 전 첫 두 노트의 스크롤 거리는 0.25와 0.5여야 하지만 둘 다 0.25였다. 시작 1.5초 전에는 첫 노트보다 멀리 있는 두 번째와 세 번째만 스킨에 전달됐다. 첫 위치로 누적값을 초기화하고, 음수 시각부터 0초를 통과할 때 두 표시 경로에서 간격과 보이는 노트를 대조한다.

<a name="g03"></a>

## G03 · P2 · 재현 · 지난 노트 표시를 켜도 정방향 스크롤에서 미판정 단타가 즉시 사라진다

[설정 동작](../../progress.md#L144)은 아직 판정하지 않은 단타를 유지하는 것이다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/playfield_projection_tests.cpp#L147)는 과거 쪽 범위를 직접 1로 지정한다. [실제 플레이 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7146)은 설정과 배속을 보내며 별도 범위를 주지 않는다. 따라서 [표시 범위의 하한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L47)이 0이다. [음수 거리 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1122)가 [설정 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L272)보다 먼저 실행된다.

[동일한 PMS](probes/proj_scroll.cpp#L63)의 첫 박 50ms 후, 미판정 첫 노트는 설정을 꺼도 켜도 누락됐다. [저장되는 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L1249)으로 확인한 경로이며 [직접 조작하는 화면은 없다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L85). 기존 테스트처럼 과거 범위를 주면 거리 −0.025로 돌아왔다. `dst2`가 없는 스킨에서 일반 단타의 처리 상태를 범위 검사에 반영하고, 실제 플레이와 같은 요청에 판정 완료·미판정·지뢰·숨김 노트를 함께 넣어 검증한다.

<a name="g04"></a>

## G04 · P3 · 재현 · PMS의 dst2를 쓰면 정각에 미판정 단타 한 개를 두 번 전달한다

[일반 노트 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1126)는 노트 시각이 현재보다 이전이면 제외한다. [놓친 노트가 아래로 내려오는 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1219)는 현재보다 이후이면 제외한다. 정확히 일치하는 시각에 미판정 단타는 둘 다 통과한다. [스킨은 각 항목을 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L3111)하며 [일반 쪽에만 위치 보정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L2911)이 있어 보정이 있으면 두 위치가 달라진다.

[시각 경계 실험](probes/proj_scroll.cpp#L69)에서 첫 노트 ID 5는 −1µs에 일반 1개, 0µs에 일반과 하강 각 1개, +1µs에 하강 1개였다. 500,000µs에도 ID 6이 중복됐다. 실제 출력 화면은 캡처하지 않았다. 두 경로의 동시 제출이 호환성에 필요한지 확인하고 불필요하면 하강 쪽은 정각을 지난 후 시작한다. 반투명, 위치 보정, 판정 완료 여부를 나눠 확인한다.

<a name="g05"></a>

## G05 · P3 · 측정 · PMS 하강 위치 계산은 노트가 없는 배경 이벤트까지 매번 다시 지난다

[하강 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L197)은 최근 행부터 거슬러 올라가며 각 행에서 현재까지의 구간을 다시 돈다. [노트가 있는 행인지 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1207)하는 시점은 계산이 끝난 뒤다. 하강 범위 내에 N개 행이 모이면 구간 순회가 N의 제곱에 비례한다.

[합성 pop’n bmson](probes/proj_scroll.cpp#L70)에서 연주 노트는 0초와 2초의 두 개로 고정하고 첫 1초에 배경 이벤트 시각만 늘렸다. [인덱스를 준비한 뒤 9회 측정](probes/proj_scroll.cpp#L37)한 위치 계산 중앙값은 전체 65/257/1,025/2,049행에서 `dst2`를 켜면 3.96/39.04/636.83/2,876.79µs, 끄면 모두 0.4µs 미만이었다. 결과는 각각 매회 2개, 1개로 일정했다. 고밀도 합성 사례이며 실제 곡 빈도는 조사하지 않았다. 대상 노트부터 선별하고 BPM·STOP에 따른 누적 이동 거리를 재사용한다. [기존 하강 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/playfield_projection_tests.cpp#L218)처럼 커서 이전 행의 놓친 노트도 유지해야 한다.

<a name="g06"></a>

## G06 · P3 · 측정 · 길게 이어지는 롱노트 한 개가 다른 레인의 지난 노트까지 매 프레임 다시 읽게 한다

[롱노트 머리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1011)가 지나도 꼬리가 남아 있으면 [다음 검색 시작점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1252)을 머리 위치에 붙잡는다. [다음 프레임](../../../src/scene/play/PlayfieldPresentationCoordinator.cpp#L425)은 [해당 위치부터 모든 행의 좌표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L417)와 [노트 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L715)을 다시 읽는다.

[두 레인 bmson](probes/proj_scroll.cpp#L79)에서 한쪽에 62.5ms 간격의 단타를 두고 다른 쪽 롱노트는 현재 시각보다 0.5초 뒤에 끝나게 했다. 머리가 현재 0.5초 전이면 8/32/128초 시점의 계산 9회 중앙값이 3.46/2.54/2.50µs였다. 머리가 곡 시작점에 있으면 9.54/30.42/98.00µs였다. 각 경우 9회의 반환 노트 합계는 145개였다. 128초 시점에는 검색 시작 행이 2,040에서 0으로 바뀐다. 진행 중인 롱노트만 레인별로 따로 유지하고 일반 행 검색은 전진시킨다. 여러 레인의 시작·끝 교차와 [화면 밖 꼬리 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/playfield_projection_tests.cpp#L821)를 함께 검사한다.

<a name="g07"></a>

## G07 · P2 · 재현 · SPEED가 0이나 음수이면 선택 스킨에서 노트 간격의 단위가 바뀐다

[채보의 SPEED](../../progress.md#L95)는 [현재 배속에 곱해진다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7136). [파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L5138)와 [플레이 검사](../../../src/ChartPlayability.h#L117)는 유한한 0과 음수를 허용한다. 하지만 [스킨으로 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1676)할 때는 양수 배속만 전달한다. [배속이 없을 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L2854)는 거리를 픽셀로 해석한다. [0배속의 위치 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L744)은 원래 채보상의 거리를 남기므로 0인 경우에도 단위가 맞지 않는다.

[120 BPM, 첫 0.5초에 SPEED를 유지한 뒤 1로 복귀하는 BMS](probes/proj_scroll.cpp#L89)를 125ms에 검사했다. 높이 100, 기본 2배속에서 다음 노트의 기준 변위는 SPEED가 1/0/−1일 때 +37.5/0/−37.5다. 실제 스킨 전달값에 위 공식으로 계산한 값은 +37.5/+0.1875/+0.1875였다. 실제 화면 출력은 실행하지 않았다. 유효한 0과 음수도 배속으로 전달해 픽셀 입력과 구분한다. 0을 통과하는 속도 보간에서 단타·롱노트·마디선의 위치가 함께 움직이는지 확인한다.

<a name="g08"></a>

## G08 · P3 · 측정 · Constant로 표시 시각을 제한해도 스크롤이 멈춘 구간 끝까지 매 프레임 읽는다

[Constant는 SPEED만 1로 고정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6904)하고 SCROLL은 유지한다. [화면 위 끝을 벗어날 때까지 좌표를 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L417)하므로 SCROLL이 0인 동안은 다음 시각을 계속 읽는다. [표시 시간과 페이드 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L779)는 전체 위치 목록을 만든 뒤 수행하며 [노트 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L970)에서도 반복한다.

[합성 bmson](probes/proj_scroll.cpp#L109)에서 62.5ms 간격으로 단타를 배치했다. Constant 500ms, 페이드 100ms에서 마지막 8개 직전까지 SCROLL을 0으로 둔 경우 512/2,048/8,192행의 계산 9회 중앙값은 22.50/93.79/394.88µs였다. 1로 유지하면 1.79/1.92/1.96µs였다. 각 조건 모두 9회 합산 82개 노트를 반환했다. 긴 정지 구간으로 탐색량 차이를 드러낸 실험이다. 선택 스킨에서 [페이드 종료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L305) 이후의 단타는 조기에 건너뛴다. 경계에 걸친 롱노트 끝 좌표와 PMS 하강 투명도는 이전 결과와 비교한다.

<a name="g09"></a>

## G09 · P3 · 코드 · 스킨만 사용할 때도 기본 표시 전용 레인 순서와 검색표를 만든다

[선택 스킨의 프레임 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7135)은 기본 표시 계획 작성을 끈다. 그런데 매번 [흰 건반·파란 건반·스크래치 순으로 배열을 할당하고 채운 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L2261) [결과에 한 번 더 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L602)한다. [채보 인덱스를 만들 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L555)는 순회 대상 행마다 순번으로 찾는 검색표도 만든다. 두 자료를 읽는 [순번 검색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1340)과 [레인 순서 정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1637)은 모두 [스킨 전용 경로가 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldProjection.cpp#L1258)한 뒤에 있다.

채보 교체 시에만 레인 순서를 계산해 공유하고 기본 표시 계획을 요청할 때만 순번 검색표를 준비한다. [다음 프레임 시작점](../../../src/scene/play/PlayfieldPresentationCoordinator.cpp#L178)과 배속은 선택 스킨에서도 필요하다. 기본 표시와 스킨 전환을 반복해 시작점과 레인 순서가 유지되는지, 매 프레임 배열 생성이 사라지는지 확인한다.

G02~G08은 [합성 채보 실험](probes/proj_scroll.cpp#L10)에서 실제 파서·표시 모델·투영 함수를 실행했다. G02~G04와 G07은 스킨으로 넘기는 값까지 비교했다. G05·G06·G08은 모델과 인덱스 준비가 끝난 뒤 투영 함수만 측정했다. 실제 기기 프레임 시간, 입력 판정과 화면 픽셀은 측정하지 않았다.
