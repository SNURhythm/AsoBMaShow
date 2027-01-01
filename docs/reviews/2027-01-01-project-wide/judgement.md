# 판정·게이지·자동 연주·배치

아래 실험은 macOS arm64에서 기존 데스크톱 빌드와 합성 채보를 사용했다. 판정기·워커의 출력과 장면에서 그 값을 사용하는 경로를 구분했다. 기기 입력이나 실제 플레이 기록은 사용하지 않았다.

[공통 실행 절차](probes/README.md)에 따라 `run.py`에 `judge_clock judge_long judge_replay judge_worker judge_autoplay judge_seek judge_gauge`를 전달하면 판정 실험 7개를 실행할 수 있다.

<a name="j01"></a>

## J01 · P2 · 재현 · LR2 자동 연주에서 연습 시작점에 놓인 노트가 POOR가 된다

- [차트 뷰어의 자동 연주](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4725)는 선택 시각을 연습 시작점으로 보낸다. [허용 구간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.h#L76)은 시작을 포함한다. [초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L658)는 시작점 **전**의 노트만 건너뛰고 마지막 갱신 시각을 시작점으로 설정한다. 그런데 [LR2 통과 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1036)는 그 시각과 같은 노트까지 커서에서 빼고, 시각이 더 큰 노트만 [자동 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L738)에 전달한다.
- [judge_clock.cpp](probes/judge_clock.cpp)에서 1초와 2초에 단타를 두고 구간을 [1초, 3초)로 설정했다. LR2 자동 연주는 PGREAT 1, POOR 1, EX 2/4였다. 같은 채보의 전체 구간과 Beatoraja의 동일 구간은 EX 4/4였다. 1초부터 2초까지인 CN도 시작점을 놓쳤다. 전체 연주에서도 첫 갱신 전 음수 시각 샘플이 없고 첫 노트가 0초이면 같은 결과가 났다.
- 수동 판정의 지뢰·HCN 통과 규칙을 유지하면서 자동 입력의 시작점은 별도로 포함한다. 0초와 임의 시작점에서 단타·LN·CN을 각각 시작점 전후 1µs까지 비교한다.

<a name="j02"></a>

## J02 · P2 · 재현 · LR2 자동 연주에서 CN·HCN 끝점이 워커 지연으로 BAD가 된다

[워커](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L993)가 읽은 현재 시각을 [LR2 통과 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1085)가 밀린 모든 노트에 넘긴다. 단타와 머리는 PGREAT로 고정하지만 [CN·HCN 끝점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L724)은 [실제 갱신 시각으로 다시 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L619)한다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_simulation_tests.cpp#L3593)는 끝점에 정확히 갱신한다.

[judge_clock.cpp](probes/judge_clock.cpp)에서 LR2 RANK 2의 1–2초 CN을 자동 연주했다. 2초에 갱신하면 EX 4/4, 2.100001초에 갱신하면 BAD 1, EX 2/4였다. 같은 지연에서 Beatoraja는 4/4를 유지했다. 이는 갱신 간격을 주입한 결과이며 실제 지연 빈도는 측정하지 않았다. 자동 연주에 한해 끝점 판정에는 원래 노트 시각을 사용하고, 시각 효과의 표시 시각은 분리한다. 지연이 타이밍 창 직전·직후일 때 양쪽 끝점의 판정과 FAST/SLOW를 확인한다.

<a name="j03"></a>

## J03 · P2 · 재현 · LR2 실시간 플레이의 스킨 게이지 그래프가 초기값에서 멈춘다

- [그래프 초기화](../../../src/scene/play/SkinGameplayGraphState.cpp#L463)는 0초 표본 한 개만 추가한다. 이후 [0.5초마다 표본을 추가하는 함수](../../../src/scene/play/SkinGameplayGraphState.cpp#L476)를 시뮬레이션에서 부르는 곳은 [Beatoraja 구간 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L981)뿐이다. [LR2 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1364)는 먼저 반환한다. 수동 입력 경로도 같은 LR2 갱신을 쓰며 [장면의 보조 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6835)은 실시간 워커가 있으면 생략한다.
- [judge_clock.cpp](probes/judge_clock.cpp)의 1초·2초 단타에서 2.35초까지 진행했다. 양쪽 모두 현재 게이지 100이었으나 LR2의 표본은 `[20]`, Beatoraja는 `[20,20,20,100,100]`이었다. [스킨 그래프 렌더러](../../../src/skin/beatoraja/SkinGaugeGraphRenderer.cpp#L129)는 두 점 미만이면 배경만 돌려준다. [판정별로 따로 저장하는 결과 이력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3389)까지 사라진다는 뜻은 아니다.
- LR2에서도 각 갱신의 판정·지뢰·HCN 변화 전에 경과한 표본을 채운다. 수동 및 자동 연주에서 무입력 구간, 표본과 같은 시각의 판정, 게이지 전환 후 전체 시계열을 비교한다.

<a name="j04"></a>

## J04 · P3 · 재현 · Beatoraja 구간 연주에서 첫 판정으로 시작 전 게이지가 바뀐다

[시뮬레이션 시작 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L680)은 구간 시작점으로 이동하지만 [게이지 표본 시계](../../../src/scene/play/SkinGameplayGraphState.cpp#L469)는 0초에 머문다. 시작점과 첫 노트가 같으면 [길이 0인 구간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L899)에서 표본 추가를 건너뛴다. 첫 판정으로 게이지가 바뀐 뒤 [다음 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L981)에서 [밀린 표본을 현재 값으로 채운다](../../../src/scene/play/SkinGameplayGraphState.cpp#L484).

[judge_clock.cpp](probes/judge_clock.cpp)에서 1초·2초 단타를 Beatoraja로 자동 연주했다. 전체 구간에서는 0.5초 간격으로 `[20,20,20,100,100]`을 얻었다. 1초부터 시작하면 `[20,100,100,100,100]`이 되어 0.5초에도 이미 100으로 표시된다. 초기화할 때 첫 입력 전까지의 표본을 초기 게이지로 채우거나 구간 그래프의 기준 시각을 명시한다. 구간 첫 노트가 표본 경계와 일치하거나 1µs씩 벗어난 경우를 비교한다.

<a name="j05"></a>

## J05 · P2 · 재현 · LR2 리플레이가 다음 키 상태를 이전 지뢰에 적용해 성공과 실패를 뒤집는다

- [실시간 워커](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L304)는 입력이 없어도 주기적으로 진행한다. [리플레이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L99)는 입력 묶음과 종료 시각을 전달하며 [시각 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L335)은 시각만 저장한다. [일부 일반 LN 끝점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L314)을 제외하면 [다음 입력의 최종 키 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L400)를 이미 지난 구간 전체에 넘긴다. [지뢰 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L695)은 [그 상태를 우선 사용한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1021).
- [judge_replay.cpp](probes/judge_replay.cpp)는 합성 7키 채보를 실제 판정기로 1ms 간격으로 진행하고, 결과를 메모리에서 캡처한 뒤 같은 물리 입력 시각과 설정으로 다시 판정한다. NORMAL, TOTAL 70, 지뢰 피해 30, 같은 레인에 1.5초 지뢰를 놓았다.

| 입력과 노트 | 실시간 방식 | LR2 재판정 |
| --- | --- | --- |
| 1초 단타를 누르고 2초에 뗌 | 60 실패 | 90 클리어 |
| 지뢰 전후로 아무 키도 누르지 않고 2초에 단타 | 90 MAX | 72 실패 |

두 경우 모두 EX 2는 같았다. J05–J07 네 사례 모두 Beatoraja 대조군은 원본과 일치했다. LR2는 [불일치로 분류](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L143)한 뒤에도 재생할 수 있고 [재생용 결과에 재계산한 게이지와 램프를 넣는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L515). 이 실험에서 저장 원본을 덮어쓰지는 않았다.

입력 사이의 판정 갱신 경계를 보존하거나 실시간과 재생이 같은 시간표에 맞춰 진행하도록 한다. 기존 [같은 갱신 안의 입력 우선 사례](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/replay_playback_driver_tests.cpp#L1056)도 유지하면서 여러 갱신에 걸친 유지·해제 양방향을 검사한다.

<a name="j06"></a>

## J06 · P2 · 재현 · LR2 리플레이에서 HCN을 끝까지 눌러도 중간 회복이 사라진다

[LR2 끝점 통과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1075)가 회복·감소 대상과 누적 시간을 먼저 지운다. [현재 갱신의 유지 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1101)은 활성 HCN에만 갱신당 최대 한 번 적용된다. [입력 묶음 간 갱신을 생략](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L413)하면 머리와 끝점 사이에 다른 입력이 없는 HCN은 유지 판정을 한 번도 받지 않는다.

[judge_replay.cpp](probes/judge_replay.cpp)의 `hcn`은 TOTAL 40에서 1초에 누르고 2초에 뗀다. 양쪽 모두 EX 4/4를 받았다. 실시간 방식은 게이지 이력 6건, 100 MAX였고 LR2 재판정은 2건, 60 실패였다. J05의 시간표를 정할 때 [한 번에 한 틱인 규칙](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1121)을 보존한다. 연속 유지·중간 해제·재입력을 각각 200ms 배수 경계 양쪽에서 비교하고 회복 및 감소 횟수와 최종 램프까지 대조한다.

<a name="j07"></a>

## J07 · P2 · 재현 · LR2 리플레이에서 끝난 POOR 판정이 다음 노트의 PGREAT 뒤로 밀린다

[입력 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L416)이 끝나야 [이전 노트의 POOR 마감 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1160)를 한다. 앞선 판정 시한부터 다음 입력 사이의 갱신이 없으면 이미 끝났어야 할 미스가 늦게 반영된다. 게이지 상한이나 하한에 닿으면 같은 판정 개수라도 최종 값이 달라진다.

[judge_replay.cpp](probes/judge_replay.cpp)의 `miss`에서 TOTAL 200, 1초의 단타는 놓치고 2초에 다른 레인의 단타만 정확히 눌렀다. 실시간 방식은 POOR 후 PGREAT로 최종 100, LR2 재판정은 PGREAT 후 POOR로 94였다. EX 2와 램프 300은 같아도 [결과 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ModernResult.cpp#L714)는 실패한다. 시한을 지난 앞선 갱신과 입력이 실제로 같은 갱신에 속하는 경우를 구분하고, 상·하한 근처에서 게이지 이력의 순서와 콤보도 검증한다.

<a name="j08"></a>

## J08 · P2 · 재현 · 긴 HCN을 여러 레인에서 유지하면 기록한 Beatoraja 리플레이를 열 수 없다

- [실시간 용량 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayAuthorityPolicy.h#L76)은 길이에 따라 초당 256개를 더한다. [재판정 용량 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L209)은 노트 수와 입력 수만으로 산정해 [이벤트·자동 처리·게이지 이력에 동일하게 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L242)한다. Beatoraja는 [유지 구간을 모두 적분](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L931)하므로 키를 가만히 누른 경우에도 레인별로 약 200ms마다 이벤트가 생긴다.
- [judge_replay.cpp](probes/judge_replay.cpp)의 `7-hcn`에서 1초에 7레인 HCN을 동시에 누르고 121초에 모두 뗐다. 판정 노트 14개, 키 전환 14개다. 실시간 방식은 EX 28, 게이지 이력 4,207건을 정상 캡처했다. 재판정 용량은 4,096건이다. [입력 처리 중 한도 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L392)가 실패해 `Replay input batch sink rejected input.`을 반환했고 `playable=0`이었다.
- 전체 작업 상한을 유지하되 HCN 총 유지 시간으로 필요한 누적 용량을 계산하고 한 번의 자동 처리도 나누어 실행한다. 4,096건 전후와 전체 작업 상한 초과를 구분해 재생 성공 여부와 실패 사유를 확인한다.

<a name="j09"></a>

## J09 · P2 · 재현 · Beatoraja의 긴 판정창에서 마지막 노트를 놓쳐도 HAZARD가 풀콤보로 끝난다

- [파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L5056)는 양수 DEFEXRANK를 받고 [판정 정책](../../../src/scene/play/GameplayRulesetPolicy.cpp#L93)은 7키의 경우 지정값의 75%를 적용한다. [기존 테스트](../../../tests/gameplay_ruleset_policy_tests.cpp#L614)도 긴 판정창을 지원한다. `#DEFEXRANK 3000`은 일반 노트의 BAD 늦은 쪽 경계를 6.3초로 늘린다.
- [자연 종료 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L423)은 마지막 노트에서 5초 뒤다. [결과 건너뛰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7221)는 처리한 노트 수를 확인하는데 [자연 종료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7746)는 [판정 미완료 상태에도 종료를 허용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayAuthorityPolicy.cpp#L35)한다. [워커](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L253)는 남은 시한까지 진행하지 않고 [결과를 고정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L282)한다. HAZARD에서 살아 있으면 [기본 램프가 풀콤보](../../../src/scene/play/GameplayGaugeTypes.h#L311)다. [완료 램프 계산](../../../src/scene/play/GameplayScoreState.h#L923)도 콤보가 부족할 때 이 값을 그대로 돌려준다.
- [judge_worker.cpp](probes/judge_worker.cpp)의 `deadline`은 1초 단타 하나에 아무 입력도 주지 않는다. 6.002초에 장면의 시간 만료 조건을 전달하고 실제 종료 정책과 판정기를 실행하면 처리 0/1, POOR 0, 게이지 100, 랭프 600이다. 8초까지 판정기를 진행한 대조군은 처리 1/1, POOR 1, 게이지 0, 실패였다. 장면 전환과 DB 저장은 실행하지 않았다.
- 정상 종료에는 남은 판정을 먼저 처리한다. 지원하는 판정창에 맞춰 종료 시각을 늦추거나 완료 직전에 미처리 노트를 명시적으로 확정한다. 판정 늦은 쪽 경계가 5초 전후인 일반·스크래치 노트로 HAZARD 및 일반 게이지의 처리 수와 램프를 확인한다.

<a name="j10"></a>

## J10 · P3 · 측정 · 곡 종료 후 마지막 판정 통계 때문에 워커가 같은 상태를 계속 발행한다

[마지막 갱신에서 노트를 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1168)하고 종료가 확정되면 [다음 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1355)은 통계를 초기화하기 전에 반환한다. [변경 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L1013)가 이전의 `notesExamined`를 계속 읽으므로 [워커가 깨어날 때마다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L304) 새 세대를 발행한다. 이때 [최근 판정 이력도 다시 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L1111)한다. [결과 대기 중](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayAuthorityPolicy.cpp#L39)에도 워커는 동작한다.

[judge_worker.cpp](probes/judge_worker.cpp)의 `terminalUpdates`에서 단타 1개를 두고 실제 워커의 시계를 0.5초에 고정했다가 1.5초로 옮겼다. 고정 시각별 100ms 동안 새 판정은 모두 0건이었다. 두 차례 실행에서 종료 전 발행은 양쪽 모두 0회, 종료 후 LR2 31·42회, Beatoraja 25·36회였다. 횟수는 스케줄링에 따라 달라진다. 종료 조기 반환 앞에서 통계를 초기화하거나 변경 여부를 해당 호출의 결과로 전달한다. 종료 후 무입력일 때 발행이 멈추고 새 키 입력에는 여전히 반응하는지 검사한다.

<a name="j11"></a>

## J11 · P3 · 측정 · Beatoraja 게이지 표본을 발행할 때마다 워커의 벡터가 재할당된다

[누적기](../../../src/scene/play/SkinGameplayGraphState.cpp#L324)는 게이지별 저장 공간을 확보하지만 [워커의 세 스냅샷](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L103)은 첫 표본만 있는 그래프를 대입해 초기화한다. [표본 추가로 버전이 바뀔 때마다](../../../src/scene/play/SkinGameplayGraphState.cpp#L496) [그래프 전체 대입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L1091)이 다시 일어난다.

[judge_worker.cpp](probes/judge_worker.cpp)의 `growth`는 첫 노트 이전의 합성 시계를 0.5초씩 총 120초 진행하고 매 표본을 워커가 게시할 때까지 기다린다. 이 Mac의 libc++에서 스냅샷 버퍼 3개와 게이지 9종을 추적했다. 각 버퍼 최초 관측을 제외하고도 `capacity()`가 **2,133회** 늘었다. 이는 현 환경의 용량 증가 횟수다. 프레임 손실이나 기기 지연은 측정하지 않았다.

스냅샷 쪽도 곡 길이와 표본 상한에 맞춰 미리 공간을 확보하고, 이어 붙일 수 있는 표본은 바뀐 구간만 복사한다. 세 버퍼를 여러 번 순환시켜 최초 확보 이후의 추가 할당과 기존 표본의 보존을 함께 검증한다.

<a name="j12"></a>

## J12 · P2 · 재현 · LR2 자동 연주에서 같은 레인의 다음 LN이 앞선 판정을 지운다

자동 연주는 [일반 LN 머리에서 점수를 보류하고 레인에 끝점 하나를 보관](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L747)한다. [LR2 통과 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1085)는 일반 LN 끝점을 뒤로 미루고 다음 머리까지 먼저 처리한다. 두 노트 사이에 갱신이 없으면 첫 끝점이 덮어써진다. [갱신 마지막 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1143)는 두 번째 끝점만 보고, [늦은 POOR 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L846)는 첫 끝점을 판정 없이 소진한다.

[judge_long.cpp](probes/judge_long.cpp)의 `adjacent`는 한 레인에 1.000–1.100초와 1.130–1.230초 LN을 놓았다. 1.100초 다음에 바로 1.130초를 갱신하면 LR2는 EX 2/4, 처리 1/2, POOR 0으로 끝났다. 그 사이에 1.110초 갱신을 넣으면 EX 4/4, 처리 2/2였다. Beatoraja는 두 경우 모두 4/4였다. 자동 연주에서는 다음 머리를 등록하기 전에 시각이 지난 일반 LN을 확정한다. 갱신 한 번에 여러 LN과 단타를 함께 통과하는 경우에도 각 LN이 정확히 한 번씩 점수에 반영되어야 한다.

<a name="j13"></a>

## J13 · P2 · 재현 · 시작 안내 중 눌렀다 뗀 키가 리플레이에서는 첫 노트로 채점된다

- [시작 레인 표시 켜짐·준비 메트로놈 꺼짐](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.h#L187)에서 [준비 계획](../../../src/PreparationPlan.cpp#L82)의 안내 종료는 0초다. [실시간 워커](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2474)는 그 전에 [판정 없이 빔과 소리를 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L853)한다. [기존 회귀 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/realtime_gameplay_worker_tests.cpp#L2587)도 이때 점수가 바뀌지 않아야 한다고 명시한다.
- [입력 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L900)에는 판정 활성화 시각이나 준비 입력 구분이 없다. [정규화](../../../src/replay/ReplayInputRecorder.cpp#L46)는 유효한 음수 시각도 보존한다. [재판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L377)은 이를 일반 입력으로 처리한다.
- [judge_replay.cpp](probes/judge_replay.cpp)의 `preparation`에서 0초 단타 하나에 −10ms 누름, −5ms 뗌을 보냈다. 실제 워커의 점수가 0임을 확인하고, 수집한 두 전환을 정규화했다. 준비 전용 경로로 같은 입력을 처리한 판정기를 곡 끝까지 진행해 결과를 캡처했다. LR2와 Beatoraja 모두 **EX 0, 게이지 14, 실패 → 재판정 EX 2, 게이지 90, 클리어**였다.
- 재생에 필요한 활성화 경계를 기록하고 그 이전 입력은 준비 경로로 전달한다. 음수 시각이라도 메트로놈 구간은 채점 대상일 수 있다. 안내 켜짐·꺼짐, 경계 1µs 전후, 준비 중 누른 키를 계속 유지하는 경우를 비교한다.

<a name="j14"></a>

## J14 · P2 · 재현 · 선곡 화면의 기록 창에서 자동 연주와 영상 내보내기가 2P 배치와 FLIP을 무시한다

같은 선곡 화면의 [일반 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2565)은 좌우 반전 후 1P·2P 옵션을 따로 적용한다. 반면 기록 창의 [시작 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L382)는 2P에 1P 값을 복제한다. [자동 연주](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L415)와 [내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L554)도 [1P 값 하나만 받는 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L491)를 써서 두 쪽에 같은 값을 전달하며 FLIP도 생략한다.

[judge_autoplay.cpp](probes/judge_autoplay.cpp)의 `dp`는 14키 채보의 0번·9번 레인에 서로 다른 단타를 두고 두 호출 형태를 직접 실행한다. 1P NORMAL, 2P MIRROR의 결과는 각각 0·13번이고 FLIP도 켜면 14·1번이다. 기록 창 호출은 두 경우 모두 **0·9번, 2P NORMAL**이었다. 창을 열 때 두 옵션과 FLIP을 함께 보존하고 결정 화면, [기록 요약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectRecords.h#L20), 차트 변환, 내보내기에 같은 값을 쓴다. 10키·14키에서 비대칭 배치와 양쪽을 직접 지정하는 ASSIGN을 함께 검증한다.

<a name="j15"></a>

## J15 · P3 · 재현 · FLIP을 적용한 자동 연주 영상도 결과 스킨에는 반전 꺼짐을 전달한다

[메인 메뉴 내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L8690)는 J14와 달리 실제 배치에 FLIP을 적용한다. 그러나 [자동 연주 리플레이 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayAutoPlay.h#L108)은 FLIP 인자를 받지 않고 [출처 정보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayAutoPlay.h#L134)에도 넣지 않는다. [영상 결과 스킨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L310)은 이 값으로 [스킨 숫자 속성 54](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/ResultSkinStateBridge.cpp#L770)를 채운다.

[judge_autoplay.cpp](probes/judge_autoplay.cpp)에서 메인 메뉴와 같은 호출로 레인이 14·1번으로 바뀌었지만 생성한 리플레이는 `doublePlayFlip=false`였다. 내보낼 때 적용한 옵션을 리플레이에도 전달하고, 실제 레인과 스킨 속성을 각각 확인한다. 영상 인코딩이나 스킨 화면은 실행하지 않았다.

<a name="j16"></a>

## J16 · P2 · 재현 · 자동 연주 영상용 리플레이에서 HCN 유지 회복이 빠진다

[자동 연주용 리플레이 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayAutoPlay.h#L186)은 CN과 HCN에 공통으로 머리·끝점의 PGREAT만 기록한다. [실시간 게이지 틱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L876)에 해당하는 이벤트가 빠지므로 [영상의 플레이 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/ReplayPlayfieldPresentation.cpp#L412)과 [결과 재구성](../../../src/ReplayResultStateBuilder.cpp#L264)에 회복 값이 도달하지 않는다.

[judge_autoplay.cpp](probes/judge_autoplay.cpp)의 `gauge`는 1–2초 HCN 하나, TOTAL 40, NORMAL을 1ms 간격으로 자동 연주한다. LR2와 Beatoraja 모두 실시간 방식에서 이벤트 6건, EX 4, 게이지 100을 얻었다. 영상에 넘길 리플레이는 이벤트 2건, EX 4, 게이지 60으로 실패에 해당했다. 일반 CN 대조군은 두 경로 모두 2건과 60이었다. 재판정 입력이 생략된 J06과 달리 여기서는 자동 연주 자료 생성 시점부터 회복 정보가 없다. 영상용 자동 연주도 판정기의 게이지 이벤트를 사용하고, 여러 HCN과 동시 단타가 섞인 경우 중간 이력까지 대조한다.

<a name="j17"></a>

## J17 · P3 · 재현 · 자동 연주 요약은 게이지가 클리어 기준 미만이어도 MAX 필터에 걸린다

[자동 연주 요약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayAutoPlay.h#L83)은 최종 게이지를 계산한 뒤 램프 계산에는 고정된 풀콤보 랭크를 넘긴다. [기록 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordSummary.cpp#L302)은 이 램프를 채택하고 [필터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayRecordFilters.h#L199)가 그대로 비교한다. [완료 램프 정책](../../features/gameplay-and-scoring.md#L60)은 먼저 게이지 클리어를 요구한다.

[judge_autoplay.cpp](probes/judge_autoplay.cpp)의 일반 CN 대조군은 HCN 유지가 없어 J16의 영향을 받지 않는다. LR2·Beatoraja 모두 TOTAL 40, NORMAL에서 EX 4/4, 게이지 60, 실시간 및 영상용 결과는 실패다. 같은 채보의 자동 연주 요약은 **게이지 60, 램프 800**, MAX 필터 일치, FAILED 필터 불일치였다. 메타데이터만으로 확정 가능한 경우에도 해당 게이지의 클리어 여부부터 계산하고, HCN처럼 본문이 필요한 경우에는 추정치와 확정된 램프를 구분한다. 저 TOTAL과 기준값 전후의 요약·필터·영상 결과를 비교한다.

<a name="j18"></a>

## J18 · P2 · 재현 · 연습 구간을 지난 다른 키 입력으로 HCN 회복이 한 번 더 발생한다

- [자동 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L993)은 구간 끝에서 1µs를 뺀 시각으로 제한한다. [먼저 처리하는 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L306)은 [LR2](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L523)와 [Beatoraja](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L772) 모두 입력 시각까지 판정기를 진행한다. [키 누름의 구간 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1948)보다 먼저다. 이미 진행한 판정은 [시간을 뒤로 돌려도 취소되지 않는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1360).
- [기본 화면의 첫 연습](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2024)처럼 범위를 넘는 HCN이 채보에 남아 있는 경우다. [스킨 메뉴가 양쪽 끝을 배경음으로 옮긴 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeConfiguration.cpp#L410)는 제외한다. [judge_seek.cpp](probes/judge_seek.cpp)의 `practiceBoundary`에서 연습 범위는 [0.5초, 1.2초), HCN은 1–2초다. 실제 워커에 합성 시계를 연결하고, 1,199,999µs까지 같은 입력을 전달했다. 워커를 잠시 멈춰 다음 갱신의 순서를 고정했다. 입력 없이 종료하면 게이지 40, 다른 레인을 1,200,001µs에 눌러 종료하면 양쪽 규칙 모두 **그 시각의 게이지 이벤트와 최종 50**을 얻었다. EX는 모두 2였다.
- 입력 경로도 동일한 종료 시각으로 제한하고 경계에 도달하면 추가 입력보다 구간 마무리를 먼저 한다. 끝점 1µs 전·일치·1µs 후의 입력과 무입력을 대조하고 모든 게이지 이벤트가 범위 안에 있는지 확인한다.

<a name="j19"></a>

## J19 · P3 · 측정 · 구간 이동 뒤 첫 입력과 LR2 첫 갱신이 건너뛴 노트를 다시 훑는다

[초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L658)는 구간 시작 전 노트를 처리하고 전역 커서만 옮긴다. 레인별 커서는 처음에 남아 [LR2 자동 POOR 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1160)와 [첫 키음 후보 검색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1538)이 제외한 노트를 다시 방문한다. [워커는 키음을 재생하지 않는 설정에서도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L806) 먼저 후보를 조회한다.

[judge_seek.cpp](probes/judge_seek.cpp)의 `prefix`는 한 레인에 50ms 간격으로 단타를 놓고 구간 안에는 단타 하나만 남겼다. 실제 판정기의 `notesExamined`를 읽었다. 각 경우 EX 2였다.

| 구간 이전 노트 | LR2 첫 갱신 | Beatoraja 첫 갱신 | 양쪽 첫 키음 후보 검색 | 이어진 실제 누름 검색 |
| ---: | ---: | ---: | ---: | ---: |
| 100 | 100 | 0 | 102 | 2 |
| 1,000 | 1,000 | 0 | 1,002 | 2 |
| 10,000 | 10,000 | 0 | 10,002 | 2 |
| 50,000 | 50,000 | 0 | 50,002 | 2 |

구간을 초기화하면서 레인별 누름·미스 커서도 첫 유효 노트에 맞춘다. 구간 이전 노트 수를 늘려도 첫 검색 횟수가 일정하고, 시작점의 노트와 일반 LN의 연결 관계가 보존되는지 확인한다.

<a name="j20"></a>

## J20 · P3 · 측정 · LR2가 쓰지 않는 전역 POOR 시한 목록을 매 시도마다 정렬한다

[생성자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L149)는 모든 규칙에서 전체 노트 ID 목록을 복사하고 자동 POOR 시한으로 정렬한다. [LR2 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1364)은 이 목록을 읽는 분기 전에 반환하며 [레인별 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1160)로 미스를 처리한다. [구간 이동](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L676)에서도 전역 미스 커서를 조정하지만 LR2에서는 이후 쓰지 않는다.

[judge_seek.cpp](probes/judge_seek.cpp)는 실제 LR2 정의와 판정기로 같은 정렬식을 별도 실행해 시한 계산 횟수를 세었다. 이 Mac의 libc++에서 10,001개에 99,428회, 50,001개에 597,450회였다. 정렬 결과는 두 경우 모두 [기존 시간순 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplayDefinition.cpp#L219)과 같았다. 생성자 자체에 계측 코드를 넣지는 않았다. LR2에서 이 전용 목록의 생성과 커서 이동을 생략하고, Beatoraja의 일반·스크래치 마감 순서가 바뀌는 회귀 사례를 유지한다.

<a name="j21"></a>

## J21 · P3 · 측정 · 실시간 플레이 준비 중 같은 노트 식별 목록을 연달아 다시 만든다

[실시간 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2503)가 [판정 정의를 만들며](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplayDefinition.cpp#L167) 호출한 [노트 식별 함수](../../../src/ChartPlayability.h#L58)를 [장면의 조회표 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2521)에서 다시 호출한다. 사이에 채보를 바꾸는 동작은 없다. 매 호출마다 전체 일반·지뢰 슬롯과 LN 짝을 순회하며 포인터 집합과 벡터를 만든다.

[judge_seek.cpp](probes/judge_seek.cpp)에서 단타만 있는 합성 채보의 식별 함수를 11회씩 두 차례 실행했다. 각 실행의 중앙값은 1,001개에서 66·72µs, 10,001개에서 798·820µs, 50,001개에서 24.9·4.0ms였다. 동시 작업이 있는 개발 환경이라 큰 채보에서 편차가 컸다. 전체 로딩 시간과 예상 절감률은 측정하지 않았다. 한 번 만든 목록을 판정 정의와 장면이 함께 사용하도록 전달한다. 별도 스레드에 원본 포인터를 넘기지 않으면서 분리된 LN 짝과 지뢰가 같은 ID를 얻는지 검증한다.

<a name="j22"></a>

## J22 · P2 · 재현 · 연습 시작부터 실패한 HARD 게이지로도 마지막 노트까지 채점한다

[연습 슬라이더](../../../src/scene/PracticePanelView.cpp#L585)와 [설정 보정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeConfiguration.cpp#L1018)은 0%를 허용한다. [연습 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4750) 때 [지정한 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4358)이 [실패 기준](../../../src/scene/play/GameplayScoreState.h#L965)에 이르면 [초기 상태부터 실패](../../../src/scene/play/GameplayScoreState.h#L748)다. [기존 테스트](../../../tests/practice_rule_override_tests.cpp#L48)에서도 이를 확인한다. [LR2의 HARD](../../../src/scene/play/GameplayGaugeRules.cpp#L76)는 1%도 해당한다.

[판정기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L115)는 [해당 게이지 상태를 물려받고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2549) 이후 [정상에서 실패로 바뀐 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L330)에만 중단을 요청한다. 이미 실패했으면 이 전환이 일어나지 않는다. [실시간 장면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7772)은 [종료 사유가 없으면 대기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayAuthorityPolicy.cpp#L35)하며 [실패 연출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7012)은 게이지 상태를 직접 본다.

[judge_gauge.cpp](probes/judge_gauge.cpp)의 `startingGauge`에서 HARD, 자동 전환 꺼짐, 구간 [0.5초, 2.5초)로 1초 단타를 놓치고 2초 단타를 정확히 눌렀다. LR2 0·1%와 Beatoraja 0%는 처음부터 실패 상태인데도 **EX 2, 게이지 0, 연습 정상 종료**였다. LR2 2%와 Beatoraja 1·2%는 첫 미스에 실패 종료하고 EX 0이었다. 판정기의 종료 사유까지 확인했다. 시작 시 생존 가능한 값만 선택하도록 하거나 복원 직후 활성 게이지의 실패를 종료 사유에 반영한다. NORMAL 0%와 Continue 설정 등 계속 진행해야 하는 경우를 함께 검사한다.

<a name="j23"></a>

## J23 · P3 · 재현 · 남은 HCN 회복 횟수만 줄면 Quick Retry 판단이 늦어진다

[Quick Retry 정책](../../features/settings-and-user-interface.md#L121)은 목표가 불가능해지는 즉시 재시도하며 [HCN 회복 가능성](../../features/settings-and-user-interface.md#L143)도 계산한다. [판정기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L258)는 [남은 회복 횟수](../../../src/scene/play/QuickRetryProjection.h#L66)를 갱신하지만 [워커의 변경 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L1013)에 이 값이 없다. [새 상태가 발행될 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L1089)만 값이 복사된다. [장면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3281)은 [직전 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5750)으로 [재시도 여부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5778)를 정한다.

[judge_gauge.cpp](probes/judge_gauge.cpp)의 `retry`에서 7키, TOTAL 300, NORMAL, 1.000–1.460초 HCN 하나에 입력을 주지 않았다. LR2와 Beatoraja 모두 1.211초에는 게이지 8, 남은 회복 1회로 판정기와 워커 모두 게이지 클리어 목표가 가능했다. 1.270초에는 게이지가 그대로인 채 **판정기 0회·재시도, 워커 1회·계속**으로 갈렸다. 워커가 같은 시각을 네 차례 이상 읽은 뒤에도 같았다. 1.430초에 게이지가 떨어지자 두 값이 일치했다. 실제 워커 출력과 재시도 함수를 대조했고 장면 재시작은 실행하지 않았다.

예측값 발행이 켜진 경우에만 값 변화나 버전도 검사한다. 다른 판정이 없어도 마지막 회복 기회가 사라질 때 한 번 발행하고, 그 뒤 같은 시각에 중복 발행하지 않는지 확인한다.

<a name="j24"></a>

## J24 · P3 · 코드 · 키음을 자동으로 재생할 때도 입력마다 판정 후보를 두 번 찾는다

[자동 키음 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2574)에서는 입력에 따라 소리를 예약할 필요가 없다. 그래도 [워커](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L806)는 일반 키를 새로 누를 때 [예약용 후보 검색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1851)을 먼저 하고 설정을 확인한다. 이 경우 [예약 확정 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L833)는 바로 반환한다. [실제 입력 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L862)는 [판정 후보와 필요시 대체 키음까지 다시 검색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1997)한다. J19에서 구간 앞쪽의 노트를 건너뛰도록 개선해도 이 중복 호출은 남는다.

입력 키음을 쓰는 경우에만 미리 검색한다. 자동 키음의 켜짐·꺼짐별로 예약 호출 수를 세고, 보정 레인·연타·HCN 재입력에서 점수와 기록된 입력 및 소리 제어가 그대로인지 확인한다.

<a name="j25"></a>

## J25 · P3 · 코드 · 스크래치 레인 목록을 노트마다 새로 만든다

[판정 정의 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplayDefinition.cpp#L142)과 [노트 수 재계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/CoursePlaySession.h#L234)은 노트마다 [스크래치 판별 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/CoursePlaySession.h#L148)를 호출한다. 채보 내에서 같은 [레인 벡터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.hpp#L359)를 매번 값으로 생성한다. [양쪽 배치를 따로 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L478)하면 [배치 변환 후 재계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L439)도 반복된다. 컴파일러에 따른 실제 힙 할당 횟수는 측정하지 않았다.

[화면용 집계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldChartVisualModel.cpp#L348)와 같이 순회 전에 한 번만 만들고 재사용한다. 9키의 빈 목록, SP·DP 스크래치와 24·48키 휠 모두에서 노트 수와 판정 역할이 같고 목록 생성 횟수가 노트 수에 비례하지 않는지 검사한다.

## 확정 건수에서 제외한 항목

- Clang의 [BPM 가이드 널 참조 경고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3760)는 삼항식이 [리플레이 포인터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayStartOptions.h#L80)를 먼저 검사하며 양쪽 모두 문자열 값인 [리플레이 옵션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayData.h#L133)과 [일반 옵션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayStartOptions.h#L91)을 사용한다. [연습 종료 시 레인 참조 경고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6551)는 [목록 생성부](../../../src/scene/play/PracticeNoteFinalizer.h#L32)가 널 노트를 제외하고 유효한 포인터만 추가한다. 두 경고 모두 현재 경로에서 널이 전달되는 근거를 찾지 못했다.
- [judge_long.cpp](probes/judge_long.cpp)의 `release`에서 Beatoraja RANK 3의 5키 CN 끝점은 150,001µs 늦게, 9키는 183,001µs 늦게 떼면 [끝점 판정창](../../../src/scene/play/GameplayJudgeRules.cpp#L158)으로는 GOOD이지만 [일반 노트의 자동 POOR 시한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1397)이 먼저 온다. 7키 183,001µs는 GOOD이었다. 호환 대상도 자동 마감을 우선하는지 확인이 필요하다.
- [판정기 최종 요약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L424)은 최대 콤보를 사용하고 [완료 램프 정책](../../../src/scene/play/GameplayScoreState.h#L923)은 Beatoraja에서 남은 콤보를 본다. 현재 제품 코드에서 이 요약을 읽는 호출을 찾지 못했고 [결과 캡처](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ModernResult.cpp#L333)는 완료 램프를 직접 계산한다.
- Best Clear에서 Quick Retry가 [지정한 하한 게이지로 판단](../../features/settings-and-user-interface.md#L126)하는 동작은 [기존 테스트](../../../tests/gameplay_score_state_tests.cpp#L410)에도 명시돼 있다. LR2 수동 연주에서 [0초 통과 구간을 제외](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1040)하는 동작도 [테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_simulation_tests.cpp#L1423)에서 확인했다. J01은 자동 입력이 누락되는 경우만 다룬다.
