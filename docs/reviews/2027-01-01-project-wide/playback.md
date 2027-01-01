# 리플레이 재생과 기록의 일치 여부

합성 채보와 입력으로 재판정, 재생 세션, 장면의 소비 경로를 대조했다. [실험 실행 방법](probes/README.md)에 따라 기존 데스크톱 오브젝트를 사용한다. 실제 프로필이나 계정을 열지 않았다.

[pb_watch.cpp](probes/pb_watch.cpp)는 [기존 추출기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_terminal_scene_extract.py#L75)가 만든 `cmake-build-debug/gameplay_terminal_scene_fixture.cpp`를 읽는다. [장면 대역](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_terminal_scene_fixture.cpp#L409)에 입력을 넣고 실제 `processReplayEvents`와 판정 함수를 실행했다. 각 실험은 합성 채보의 뒤쪽에 2초와 3초 단타를 두고, 입력 검사를 통과한 뒤 첫 재판정 결과를 기준값으로 삼아 두 번째 재판정의 `matched()`를 확인했다. 아래 재판정과 Watch의 비교는 동일한 판정 이벤트를 장면이 받는 순간부터의 차이다. Q02~Q07의 장면 비교에는 화면 출력과 파일 저장이 포함되지 않았다. Q01과 Q08~Q10에는 임시 저장소의 BRD를, Q12와 Q13에는 임시 SQLite와 실제 코스 저장 서비스를 사용했다.

<a name="q01"></a>

## Q01 · P2 · 재현 · 옮긴 코스 채보가 첫 재생에는 열리지만 처음부터 다시 볼 때는 열리지 않는다

- [현재 코스 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/CourseRecordActions.cpp#L37)에서 얻은 경로로 [채보를 준비하고 해시를 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L334)한다. [재판정 결과를 재생용으로 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L509)할 때 이 경로를 저장 당시 경로로 덮어쓴다. [첫 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L8405)에서 준비한 채보를 [꺼내 쓰고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/CoursePlaySession.h#L476) 나면 [일시 정지 후 코스 다시 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6042)과 [최종 결과에서 다시 보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4112)는 옛 경로를 연다. 옛 파일이 없으면 [메인 메뉴로 돌아가거나](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5481) 결과를 닫는다.
- [pb_path.cpp](probes/pb_path.cpp)에서 `gauge_lr2`를 고정한 단타 한 개짜리 코스를 연주해 임시 SQLite와 BRD에 저장한 뒤, `before.bms`를 `moved.bms`로 이동했다. 저장된 시도를 다시 읽어 [실제 코스 소비기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumerRuntime.cpp#L12), 재판정기, Watch 세션과 재시작용 파서를 실행했다. 첫 채보는 `moved.bms`, 결과 불일치 표시는 0이었다. 현재 경로로 다시 준비하면 성공했으나 세션에서 읽은 `before.bms`는 실패했다. 옛 자리에 다른 곡을 놓은 대조군은 [판정 정책의 해시 검사](../../../src/scene/play/GameplayRulesetPolicy.cpp#L120)에서 거부됐다. 다른 곡이 실제 재생된다고 보지는 않았다.
- 저장된 점수와 경로는 보존하고, 재생 세션에서는 검증한 현재 경로와 폴더를 함께 유지한다. 곡별 이동, 압축 파일 이동, 옛 경로 재사용에 대해 첫 시작과 재시작의 일치 여부를 확인한다.

<a name="q02"></a>

## Q02 · P2 · 재현 · LR2 동시 입력 도중 HAZARD가 꺼지면 재생 결과에서 뒤 레인의 점수가 사라진다

- LR2는 [같은 갱신의 모든 레인이 끝난 뒤 실패를 확정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L379)한다. [재판정기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L396)도 한 번의 갱신에서 레인 순서대로 입력을 모두 처리한다. 반면 [Watch 이벤트 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8892)는 [이벤트 하나마다 실패를 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L9042)한다. 실패가 나면 [종료 상태가 되고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7567) [같은 시각의 다음 판정도 건너뛴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8953). 이때의 [상태가 결과 화면으로 넘어간다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7511).
- [pb_watch.cpp](probes/pb_watch.cpp)의 `hazard`에서 0번 레인 1.15초, 1번 레인 1초 단타를 모두 1초에 눌렀다. 재판정 이벤트에는 BAD와 PGREAT가 함께 있었다. 재판정은 EX 2점과 통과 2개, Watch는 EX 0점과 통과 1개에 종료 상태였다. 만료 POOR나 지뢰가 없는 두 단타만으로 발생한다.
- 재판정 시 갱신 경계를 남겨 Watch도 갱신 단위로 실패를 확정한다. 앞 레인과 뒤 레인에서 각각 실패하는 동시 입력과, 같은 프레임에 들어온 별개 갱신을 구분해 검증한다.

<a name="q03"></a>

## Q03 · P2 · 재현 · Watch에서 지뢰 피해가 다른 게이지에 빠지고 직전 판정의 수치가 덮인다

- 지뢰가 터지면 [시뮬레이션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L695)과 [결과 재구성](../../../src/ReplayResultStateBuilder.cpp#L274)은 [피해와 생존 실패를 각 게이지에 적용하고 표본을 추가](../../../src/scene/play/GameplayScoreState.h#L863)한다. [Watch의 Mine 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L9026)는 지뢰만 소진한 뒤 [활성 게이지와 이력의 마지막 값만 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L9052)한다. [코스 Watch](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5601)에서는 [장면의 게이지 상태가 다음 곡으로 넘어간다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7866).
- [pb_watch.cpp](probes/pb_watch.cpp)의 `mine`은 Beatoraja NORMAL로 1초 단타를 치고 1.35초 피해 30 지뢰를 지나 1.5초에 손을 뗀다. 재판정은 1,350,001µs에 Mine 이벤트를 생성했다. 재판정과 Watch의 NORMAL 이력은 각각 4개와 3개, 첫 값은 86.6667과 56.6667, 최종 HARD는 50과 80이었다. [J05와 J06](judgement.md)은 LR2에서 입력 사이의 지뢰·HCN을 재판정하는 시점의 문제다. 이 실험은 지뢰를 정확히 판정해 이벤트를 만든 뒤 장면에서 피해가 누락된다.
- Watch에서도 지뢰의 피해를 한 번 반영하고 그때 생긴 표본과 활성값을 동기화한다. 직전 PGREAT, 다른 게이지의 생존 실패, 자동 전환과 다음 코스 곡의 시작값을 함께 확인한다.

<a name="q04"></a>

## Q04 · P2 · 재현 · PMS에서 다시 칠 수 있는 BAD를 Watch가 노트 소진으로 처리하고 LN 시작점의 BAD는 세지 않는다

- Beatoraja 9키는 [BAD가 노트를 지우지 않으며](../../../src/scene/play/GameplayJudgeRules.cpp#L193) [판정만 즉시 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L2091)한다. [결과 재구성](../../../src/ReplayResultStateBuilder.cpp#L92)도 같은 규칙을 쓴다. [Watch](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8986)의 [입력 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L9687)는 BAD일 때도 [단타를 소진](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L2822)하거나 [LN 양 끝을 누른 상태로 만든다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L1685). `vanishBad` 검사는 입력 컨트롤러에 판정을 남길 때만 적용한다. 일반 LN의 시작점은 끝에서 채점한다는 분기까지 타면 되살릴 수 있는 BAD도 건너뛴다.
- [pb_watch.cpp](probes/pb_watch.cpp)의 `pms-head`는 1초부터 1.5초까지인 LN에 0.85초 BAD, 0.86초 해제, 1초 PGREAT를 입력했다. 첫 BAD 직후 Watch의 `IsPlayed`는 참이었다. EX는 둘 다 2점이지만 재판정과 Watch의 BAD는 각각 1개와 0개, 최종 HARD는 75.15와 80이었다. 단타 대조군 `pms-tap`은 BAD를 양쪽 모두 1개로 세고도 Watch에서 바로 `IsPlayed`가 참이 됐다.
- 채점 여부와 노트 소진 여부를 별개로 다룬다. 소진되지 않는 BAD는 노트를 누른 상태로 만들지 말고 판정과 게이지만 반영한다. 같은 노트의 성공 재입력과 그대로 놓친 경우를 각각 검증한다.

<a name="q05"></a>

## Q05 · P2 · 재현 · PMS CN 끝점을 BAD로 처리한 뒤 Watch의 통과 노트 수가 하나 적다

- [끝점 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L2284)는 끝점을 소비하고 [그 사실을 카운터에 명시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L299)한다. [페이스메이커](../../../src/scene/play/Pacemaker.h#L146) 역시 해제의 BAD를 통과로 센다. Watch는 [실제 끝점을 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L9742)한 뒤 [같은 판정 함수를 기본 인수로 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L9296)한다. [기본 규칙](../../../src/scene/play/GameplayScoreState.h#L621)은 PMS의 모든 BAD를 통과 수에서 빼므로 [완료 진행도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L9304)가 한 개 뒤처진다.
- [pb_watch.cpp](probes/pb_watch.cpp)의 `pms-tail`에서 1초 CN 시작점을 정확히 누르고 1.5초 끝점보다 250ms 먼저 손을 뗐다. 1.45초에 BAD 해제가 확정됐다. 재판정과 Watch가 EX 2점, BAD 1개, 게이지 이력 4개로 일치했지만 통과 수는 4개와 3개였다. Q04와 달리 시작점은 처음부터 정상적으로 채점됐다.
- 해제 시 끝점 소진 여부를 카운터에 전달한다. 9키에서 단타·시작점 BAD와 끝점 BAD를 나눠 노트 수와 완료 표시를 비교한다.

<a name="q06"></a>

## Q06 · P3 · 재현 · 롱노트나 스크래치의 판정이 끝나면 누르고 있는 레인까지 꺼진다

- [일반 LN 유지 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L638)는 물리 키를 떼기 전에도 Release 판정을 낸다. [LR2 양방향 스크래치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L2164)도 반대쪽 키를 누른 동안은 레인 표시를 유지한다. [재판정 이벤트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L566)에는 판정 후에도 눌린 상태인지가 남고 [키음 예약](../../../src/scene/play/ReplayKeysoundSchedule.cpp#L106)은 이를 읽는다. [Watch](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8996)와 [별도 재생 표시기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/ReplayPlayfieldPresentation.cpp#L667)는 모든 Release에서 눌림을 해제하고 [화면에도 해제를 알린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.cpp#L613).
- [pb_watch.cpp](probes/pb_watch.cpp)의 `hold`는 1.5초 LN 끝점을 지나 1.9초까지 눌렀다. `scratch`는 1초와 1.25초에 서로 다른 방향을 누르고 1.3초와 1.9초에 차례로 뗐다. 두 사례 모두 첫 Release 직후 `audioLanePressed`가 참이지만 Watch의 1.6초 `lanePressed`는 거짓이었다. EX는 두 경로가 각각 2점과 4점으로 일치했다.
- 물리 레인 상태와 판정 해제를 구분한다. 유지 완료와 한 방향 해제에서는 남은 키를 고려하고, 역방향 누르기와 마지막 키 해제까지 같은 입력으로 표시와 소리를 검증한다.

<a name="q07"></a>

## Q07 · P3 · 재현 · 첫 판정이 일반 롱노트이면 Watch의 게이지 그래프 앞에 초기값이 한 번 더 들어간다

- [일반 LN의 정상 시작점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L2110)은 아직 채점하지 않는다. Watch는 [누르기를 처리한 뒤 즉시 게이지를 동기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L8986)하며, [게이지별 이력이 비면 초기값을 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L9066)한다. [결과 그래프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultGaugeHistory.cpp#L65)는 이 게이지별 이력을 우선 사용한다.
- [pb_watch.cpp](probes/pb_watch.cpp)의 `hold`에서 1초 LN 시작점과 1.5초 끝점을 정확히 처리한 뒤 단타 두 개를 놓쳤다. 재판정의 NORMAL 이력은 첫 값 86.6667인 3개였고 Watch는 첫 값 20인 4개였다. EX와 최종 HARD는 일치했다. Q03의 지뢰와 Q04의 PMS BAD가 없는 7키 채보다.
- 게이지 값 동기화와 이력 추가를 분리하고 실제 채점이 일어난 경우에만 표본을 추가한다. 곡 첫 노트가 LN인 경우와 일반 단타 뒤에 LN이 있는 경우를 대조한다.

<a name="q08"></a>

## Q08 · P3 · 측정 · 음량 변화가 없는 단타에서도 재판정기가 입력 수의 두 배 이상인 빈 오디오 이벤트를 보관한다

- [오디오 갱신 수집](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L248)은 음량 변화가 있으면 그 값을 저장한 뒤, 변화 유무와 관계없이 [레인 -1인 항목](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayData.h#L102)을 덧붙인다. [LR2](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L414)는 갱신 시작과 끝에 각각 수집한다. [키음 예약](../../../src/scene/play/ReplayKeysoundSchedule.cpp#L80)은 각 항목을 순회하지만 레인이 음수이면 건너뛴다. 배열이 [아예 비었는지 여부](../../../src/scene/play/ReplayKeysoundSchedule.cpp#L110)는 예전 방식의 음량 계산 여부를 결정한다.
- [pb_cost.cpp](probes/pb_cost.cpp)에서 BPM 150인 125마디 LR2 채보의 단타 2,000개를 모두 맞혔다. 누름과 해제 4,000회에 오디오 갱신 8,001개가 남았다. 전부 레인이 음수였고 원소 크기 합은 320,040바이트였다. 빈 항목 한 개만 남긴 대조군에서도 키음 2,000개의 시각·WAV 번호·보이스 ID·음량 명령·음량 값이 모두 일치했다. 실제 음원은 읽지 않았다.
- 재판정 오디오 정보의 존재 여부를 별도 값으로 두거나 변화가 전혀 없는 경우에만 표시용 항목을 한 개 남긴다. 실제 음량 변화의 순서는 유지하고 HCN과 같은 시각의 복수 명령을 별도로 검증한다.

<a name="q09"></a>

## Q09 · P3 · 측정 · 코스 Retry Same이 이전 연주의 입력과 터치 기록을 계속 보관하고 곡 시작마다 복사한다

- [Retry Same의 명시된 용도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.h#L108)는 검증된 설정과 준비된 패턴으로 새 연주를 시작하는 것이다. [세션 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L220)은 모든 곡의 재생 자료를 보관한다. [다음 곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3475)과 [재시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6140) 시 [시작 옵션 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayStartOptions.h#L660)이 재생 자료 전체를 복사한 직후 포인터를 비운다. [V11](replay.md)의 채보 이중 파싱과 달리 채보 준비가 끝난 뒤의 재생 배열이다.
- [pb_cost.cpp](probes/pb_cost.cpp)는 위 단타 2,000개에 터치 4개를 8ms 간격으로 200초간 기록한 합성 코스를 임시 SQLite와 BRD에 저장했다. 실제 코스 소비기로 파일을 다시 읽어 재판정 일치를 확인한 후 Retry Same으로 열었다. 한 곡에 이벤트 4,000개 288,000바이트, 터치 100,000개 3,200,000바이트, Q08의 오디오 갱신 320,040바이트가 남았다. 원소 크기 합은 3,808,040바이트이고 새 옵션의 재생 포인터는 비었다. 원소 외 메모리와 임시 복사본은 합계에서 제외했다.
- 재시작할 때 필요한 채보·배치·판정 설정만 보존하고 공통 시작 옵션은 불변 참조에서 만든다. 이전 연주의 터치나 판정 배열 없이도 다음 곡과 일시 정지 후 재시작이 같은 배치를 쓰는지 확인한다.

<a name="q10"></a>

## Q10 · P3 · 측정 · 터치 표시를 꺼도 같은 리플레이의 좌표를 두 곳에서 복사·정렬하고 매 프레임 갱신한다

- [재생 입력 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlayback.cpp#L152)는 시간 역전을 거부한다. 그런데 [장면 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4324)는 터치 표시 설정과 무관하게 [터치 표본을 복사·정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.cpp#L282)한다. [기본 렌더러 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BuiltInPlayfieldPresentation.cpp#L15)도 [똑같이 복사·정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L5138)한다. [프레임 상태 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.cpp#L408)은 계속 [터치 좌표를 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldVisualState.cpp#L343)한다. [기본 렌더러가 받는 프레임](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L2890)에 좌표가 있으면 [표시를 껐을 때 생략하고 켜면 전달된 좌표를 그린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L2658).
- [pb_cost.cpp](probes/pb_cost.cpp)의 재판정 결과에 든 터치 표본 100,000개는 시간순이었다. 같은 표본을 표시가 꺼진 `PlayfieldVisualStateStore`에 넣고 100초의 프레임을 요청하니 `display=0 positions=4`였다. 배열 하나의 원소 크기 합은 3,200,000바이트였다. 기본 렌더러의 두 번째 복사는 코드로 확인했다.
- 재생 좌표를 소비하는 곳이 없으면 가공을 생략하고, 표시할 때는 검증된 불변 배열을 공유한다. 프레임 상태 없이 호출되는 렌더러, 재생 중 표시 전환, 되감기와 같은 시각의 여러 입력을 검증한다.

<a name="q11"></a>

## Q11 · P3 · 코드 · 같은 리플레이를 결과 화면에서 다시 보면 키음·터치·고스트 설정이 달라진다

- [기록 창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.h#L123)의 설정은 [첫 단곡 Watch](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L8187)와 [첫 코스 Watch](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L8393)에 전달된다. [단곡 결과의 다시 보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2126)는 [자동 키음을 끄고 나머지 두 설정을 비워 둔다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3873). [재생 설정 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayStartOptions.h#L411)에도 이 세 항목이 없어 [터치는 일반 설정으로, 고스트는 켜짐으로 돌아간다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3818). [코스 결과의 다시 보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4084)는 터치와 고스트는 이어받지만 자동 키음을 끈다.
- 일반 터치를 켜고 기록 창에서 터치와 고스트를 숨긴 뒤 자동 키음을 켠 경우를 두 경로에서 대조했다. 단곡은 세 항목이 모두 바뀌며 코스는 키음만 바뀐다. 자동 키음을 끄면 [채보 재생 대신 입력에 맞춰 키음을 예약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4291)하므로 놓친 노트가 있는 곡에서 들리는 소리가 달라진다. 화면 조작과 오디오 출력은 실험하지 않았다.
- 첫 Watch에 적용한 표시와 소리 설정을 결과 화면에 함께 전달한다. 두 선곡 화면에서 단곡과 코스를 각각 다시 볼 때 처음 선택한 설정이 유지되는지 확인한다.

<a name="q12"></a>

## Q12 · P2 · 재현 · Beatoraja 기본 게이지로 7키 다음에 5키나 9키를 연주하면 코스 전체를 다시 볼 수 없다

- [코스 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/CourseGameplaySessionBuilder.cpp#L19) 시 게이지를 고정하지 않으면 [CourseDefault](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/CourseConstraintUtils.h#L196)가 선택된다. [다음 곡도 같은 기본값을 사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3483)하지만 Beatoraja에서는 [키 수에 맞춰 실제 게이지 규칙이 달라진다](../../../src/scene/play/GameplayGaugeTypes.h#L339). [시뮬레이션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L115)은 이전 수치를 이어받고 규칙은 현재 곡에 맞춘다.
- [코스 진행 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseContinuation.cpp#L74)는 현재 곡의 설정과 이전 곡이 끝난 시점의 게이지 규칙이 같아야 통과시킨다. 실패하면 [장면이 해당 곡의 재생 입력을 비우고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6478) [코스 전체의 재생 자료가 빠진다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayCapture.cpp#L46). 이미 입력이 있는 자료를 [재생할 때도 같은 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L409)를 거친다.
- [pb_modes.cpp](probes/pb_modes.cpp)는 위 장면 대역과 실제 세션 생성기, 판정기, 곡별·최종 캡처 함수를 사용했다. 곡마다 2초와 3초의 단타를 정확히 눌렀다. 기본 Beatoraja의 7→5키와 7→9키는 두 번째 곡의 진행 검사가 실패했고 최종 캡처에 리플레이가 없었다. Beatoraja 7→7키, `gauge_7k`로 고정한 7→9키, LR2 기본 7→9키는 이 단계까지 코스 리플레이를 얻었다. 이후 저장 시점은 Q13에서 따로 검증했다.
- 코드상 [결과 장면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1235)은 리플레이가 없어도 캡처된 코스 결과를 [저장 서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L1035)로 보낸다. [점수 기록](../../../src/replay/CourseResultPersistence.cpp#L137)은 첨부 여부와 무관하게 진행한다.
- 통합 실험에서는 화면 조작을 생략하고 캡처한 시도를 `CourseResultPersistence`에 전달해 각 사례의 임시 SQLite 데이터베이스 두 개에 저장했다. 두 혼합 키 사례에서 각각 원래 시도 ID로 코스 결과를 다시 읽어 EX 8점을 확인했다. `course_scores`에는 같은 시도와 결과 ID에 속한 8점 행이 하나씩, `modern_replay_files`에는 참조가 0개였다. [재생 컨텍스트](../../../src/replay/CourseReplayContext.cpp#L165)로 열면 `ReplayNotAttached`가 반환됐다. **코스 결과와 점수는 보존되고 재생 파일만 빠졌다.**
- 코스가 요구한 게이지 규칙과 곡별로 결정된 규칙을 구분한다. 자동 선택 코스는 현재 곡의 키 수에 맞춰 검증하고, 고정 코스는 고정값을 유지한다. 반대 순서와 24키가 포함된 코스에서도 이전 곡의 게이지·콤보와 다음 곡의 규칙이 함께 보존되는지 확인한다.

<a name="q13"></a>

## Q13 · P2 · 재현 · 기본 게이지 코스는 같은 7키로 완주해도 저장 단계에서 리플레이 첨부가 빠진다

- [난이도표 가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L917)는 제약이 없는 코스에 `[]`를 쓴다. 게이지를 지정하지 않은 [코스 세션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/CourseGameplaySessionBuilder.cpp#L31)과 [최종 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1195)에는 `CourseDefault`가 남는다. 실제 곡은 [기본값을 구체적인 규칙으로 결정](../../../src/scene/play/GameplayGaugeRules.cpp#L198)한다. [시작 시점의 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayStartOptions.h#L605)과 [재생 설정](../../../src/replay/ReplaySetupProvenance.cpp#L55)에는 Beatoraja 7키라면 `Course7Keys`, LR2라면 `CourseLR2`가 들어간다.
- Q12와 달리 두 곡 모두 진행 검사와 입력 캡처를 통과한 뒤에 발생한다. [코스 결과 일치 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayAgreement.cpp#L80)가 구체적인 규칙과 `CourseDefault`를 직접 비교해 거부한다. [첨부를 생략](../../../src/replay/CourseReplayPersistence.cpp#L121)하고 [결과는 그대로 저장](../../../src/replay/CourseReplayPersistence.cpp#L162)한다. [재생 파일을 여는 경로](../../../src/replay/CourseReplayContext.cpp#L238)도 같은 일치 검사를 쓴다.
- [pb_modes.cpp](probes/pb_modes.cpp)의 7→7키 `[]` 코스를 두 규칙으로 저장했다. 두 경우 모두 캡처에는 재생 자료가 있었으나 저장 진단은 `course replay stage setup differs from the saved result`였다. 코스 결과를 다시 읽어 EX 8점, 연결된 8점 행 1개, 재생 파일 참조 0개를 확인했다. Beatoraja에서 LN만 지정한 코스와 LR2 7→9키도 같았다. 각각 `gauge_7k`, `gauge_lr2`를 명시한 7→7키 대조군은 재생 파일 참조가 1개였다. 별도 메모리 비교에서 코스 게이지 값만 해당 곡에 적용된 규칙으로 맞추자 일치 검사가 통과했다. 저장에는 원래 캡처를 사용했다. 저장된 파일을 다시 열어 보니, 누락 사례는 모두 `ReplayNotAttached`, 게이지를 지정한 세 대조군은 모두 `Ready`였다.
- 공통 설정과 곡별 설정을 대조할 때 저장된 규칙과 각 곡의 키 수를 기준으로 기본값을 해석한다. [곡별 플레이 기록과의 일치 검사](../../../src/replay/ReplaySetupProvenance.cpp#L101)는 유지한다. 기존 [저장 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/course_replay_persistence_tests.cpp#L157)에 실제 세션 빌더부터 거치는 기본 게이지 사례를 추가하고 파일 저장과 재생 양쪽을 확인한다.

## 기각 및 미확정

- **기각** 같은 위치의 일반 노트와 지뢰가 재생용 조회에서 서로를 덮을 수 있다고 봤다. [BMS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.hpp#L6239)와 [BMSON](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L551)에서 같은 레인과 위치의 충돌을 먼저 걸러냈다. 서로 다른 위치가 시간 반올림만으로 겹치는 경우는 확인하지 않았다.
- **기각** LR2가 [스크래치 방향 전환을 다시 입력으로 만드는 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L363)는 [실시간 워커](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L457)에서도 같은 방향별 처리와 [마지막 상태 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L486)을 거친다. 소유권 변경만으로 재생에서 판정이 더 생긴다고 결론 내릴 근거가 없었다.
- **기각** [단곡 소비기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayConsumer.cpp#L55)는 선택 후 결과가 변경되었는지 확인하고 [준비한 채보의 신원과 LN 모드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayConsumer.cpp#L89)를 대조한다. 코스에서 발견한 Q01을 단곡의 잘못된 기록 귀속으로 확대하지 않았다. [파일 예약](../../../src/replay/ReplayFileAssociationCoordinator.cpp#L86) 충돌은 [V03](replay.md)에서 다뤘다.
- **기각** [프로필 전송](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayProfileTransfer.cpp#L90)은 사용자 삭제와 미지원 코덱을 별도 집계하며 [목적지 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayProfileTransfer.cpp#L174)도 미지원 코덱의 생략을 전제로 한다. 이 동작만으로 재생 가능한 파일이 사라진다는 근거는 없다.
- **미확정** [재생 드라이버의 작업 한도](../../../src/replay/ReplayPlaybackDriver.cpp#L292)를 넘으면 이미 일부 이벤트를 넘긴 상태일 수 있다. [실제 재판정기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L119)는 해당 시도를 종료한다. 같은 드라이버를 재사용해 사용자 입력을 빠뜨리는 호출부는 찾지 못했다.
