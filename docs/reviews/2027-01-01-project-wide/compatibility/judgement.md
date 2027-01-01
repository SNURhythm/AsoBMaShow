# 입력·판정 변경 후에도 옛 기록을 재생하는 방법

**옛 파일은 저장 당시 결과를 그대로 보여 주고, 재생 중 계산한 값이 다르면 그 차이를 표시한다.** 특히 [J05](../judgement.md#j05)–[J07](../judgement.md#j07)과 [J13](../judgement.md#j13)은 녹화하지 않은 시각 정보 때문에 지금도 불일치가 생긴다. 새 규칙을 모든 파일에 적용하면 기존에 맞던 사례까지 틀릴 수 있다. [J09](../judgement.md#j09)는 정상 종료 조건 자체가 달라지는 경우다.

## 파일을 열 때 구분할 세 가지 버전

| 구분 | 현행 코드 | 수정할 때 지킬 조건 |
| --- | --- | --- |
| 파일 참조의 `codecVersion` | [코덱 상수는 3](../../../../src/replay/BeatorajaReplayCodec.h#L53)이다. [단곡](../../../../src/replay/ChartReplayContext.cpp#L161)과 [코스](../../../../src/replay/CourseReplayContext.cpp#L185)에서 파일을 읽기 전에 일치를 요구한다. | 확장에 필드를 더할 때 이 숫자까지 올릴 필요는 없다. 컨테이너를 바꾼다면 3을 읽는 경로를 [공유](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileActionService.cpp#L31)와 [프로필 복제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayProfileTransfer.cpp#L95)에도 남긴다. |
| 스테이지별 `asobmashow.schemaVersion` | [확장 3과 4](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L33)를 읽는다. 둘 다 완료 시각이 있고 [4에만 중단 여부가 필수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L1151)다. | 추가 정보는 새 확장으로 쓰고 3·4 해석을 고정한다. 기존 파일의 중단 여부 미기록과 명시적 거짓을 구분한다. 새 버전에서 필수 필드가 빠진 경우를 옛 버전으로 오인하지 않는다. |
| `setup.ruleset`과 결과 출처의 `RulesetDescriptor` | [현재 LR2 5, Beatoraja 4](../../../../src/scene/play/GameplayRuleset.h#L67)다. [추가 허용 범위](../../../../src/replay/ReplaySetup.cpp#L74)는 지정된 채점·판정·게이지 모델과 일치하는 LR2 3·4, Beatoraja 2·3이다. | 녹화 정보만 늘면 기존 규칙 번호를 유지할 수 있다. 실제 판정 순서나 종료 정책을 바꾼다면 영향을 받는 규칙만 새 세대로 분기하고, 직전 세대의 전체 모델 조합을 읽기 목록에 먼저 추가한다. |

버전 번호만 올리면 두 문제가 남는다. 첫째, 현재 허용 목록에서 빠진 LR2 5나 Beatoraja 4는 [재판정 진입 전 거절](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L1175)된다. 둘째, 목록에만 추가해도 [구세대의 재판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L177)은 현재 정책을 요청하면서 저장된 스테이지 스냅샷을 넘기지 않는다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/replay_playback_driver_tests.cpp#L361)도 LR2 3의 원래 출처를 남긴 채 현재 규칙으로 재계산하는 동작을 확인한다. 이는 당시 판정기를 그대로 복원했다는 뜻이 아니다.

**기존 파일을 읽는 정책과 신규 점수를 만들 때 쓰는 정책을 구분한다.** 새 세대 도입 직전의 LR2 5·Beatoraja 4는 [검증한 판정창](../../../../src/scene/play/GameplayRulesetPolicy.cpp#L112)과 [게이지 TOTAL·노트 수](../../../../src/scene/play/GameplayRulesetPolicy.cpp#L193), 종전 갱신 순서를 사용한 재생을 남긴다. 더 오래된 세대는 현재 제공하는 재판정 경로를 보존하고 실제 적용한 세대를 표시한다. 기존 [정책 생성기](../../../../src/scene/play/GameplayRulesetPolicy.cpp#L150)는 현재 모델만 받으므로 구세대용 정책 선택을 별도로 추가해야 한다. 버전이 없거나 출처가 `legacy-unknown`인 요약 행은 [기록 열람 범위](../../../../src/replay/ReplayCapabilities.cpp#L50)를 유지한다. 남아 있지 않은 입력을 점수만으로 복원할 수 없다.

[저장 기록의 IR 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordSummary.cpp#L404)에는 구 LR2 4 전용 예외가 있다. LR2 5가 구세대가 되면 이 분기에서 기존 제출 상태가 숨겨질 수 있다. 이미 검증된 원본의 자격과 제출 상태를 이전과 대조한다. [새 점수의 적격성 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ScoreProvenance.cpp#L806)을 예전 결과에 다시 적용하거나, 재판정 결과로 원래 램프·시도 ID·지문·IR 스냅샷을 갱신하지 않는다. 재생 또는 재계산만으로 새 공식 기록이나 IR 제출을 생성하지 않는다.

[규칙 번호 전후 실험](evidence.md#versions)에서는 번호만 바꿔 기존 재판정 대상과 최고점 SQL의 범위가 달라지는 현상을 확인했다.

## 무엇이 달라도 재생할 수 있는가

[파일 참조와 본문 검사](../../../../src/replay/ChartReplayContext.cpp#L152), [채보·LN 모드·공유 설정 대조](../../../../src/replay/ChartReplayAgreement.cpp#L17), [실제 준비한 채보와 노트 식별 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayConsumer.cpp#L89)을 먼저 통과해야 한다. 이 조건에서 [재판정 결과 불일치](../../../../src/replay/ReplayPlaybackMaterializer.h#L54)는 이미 재생 가능하다. `staleResult`는 [재생용 객체의 점수·게이지·램프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L515)가 저장 결과와 다름을 나타낸다. 그 경고를 기록 상세와 영상 준비에서도 유지한다. EX가 같더라도 [채택 게이지 이력과 FAST/SLOW](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ModernResult.cpp#L714)를 대조한다.

[코스 재생](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L409)은 앞 곡에서 재현한 게이지·콤보·최대 콤보를 다음 곡으로 넘긴다. 한 곡에서 생긴 차이가 이후 결과에도 이어질 수 있으므로 곡별 차이와 전체 차이를 함께 표시한다. 각 곡의 입력과 결과를 임의로 섞어 저장값에 맞추지 않는다. [재판정 자체의 게이지가 모순되거나](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L385) 이어받기 검사가 실패하면 해당 사유와 원래 기록을 보여 준다.

## LR2에서 누락된 갱신 시각을 다루는 법

[실시간 워커](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L304)는 입력이 없어도 깨어난다. 1ms는 대기 인자여서 모든 갱신이 1ms 간격이었다고 단정할 수 없다. LR2의 [입력 묶음](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L389)은 같은 처리 차례 안에서 보정한 시각과 준비 여부도 비교한다. 반면 [재생 드라이버](../../../../src/replay/ReplayPlaybackDriver.cpp#L298)는 같은 곡 시각의 전환을 묶고, [재판정기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L314)는 일부 일반 LN 끝점을 따라잡은 뒤 다음 묶음의 키 상태로 지난 구간을 처리한다.

[합성 대조 실험](../probes/judge_replay.cpp#L123)은 실제 판정기를 입력 사이 1ms씩 갱신한 결과를 메모리에 캡처했다. 아래는 당시 실험값이며 전체 사용자의 불일치 빈도를 나타내지 않는다.

| 사례 | 1ms 갱신 대조군 | 현재 LR2 재판정 | 수정 후 보존할 분기 |
| --- | --- | --- | --- |
| [J05](../judgement.md#j05) 1.5초 지뢰에서 유지 후 해제 / 비운 뒤 누름 | 60 실패 / 90 MAX | 90 클리어 / 72 실패 | 지뢰가 앞서 처리된 경우와 같은 갱신에서 새 키 상태를 먼저 읽는 경우를 분리한다. |
| [J06](../judgement.md#j06) 1~2초 HCN 유지, TOTAL 40 | EX 4, 이력 6건, 100 MAX | EX 4, 이력 2건, 60 실패 | [누적 절댓값이 200ms를 넘을 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1121) 해당 방향으로 갱신당 최대 한 번 반영한다. 끝점에서 대상이 지워지는 순서도 유지한다. |
| [J07](../judgement.md#j07) 1초 미스 후 2초 정타 | POOR 다음 PGREAT, 100 | PGREAT 다음 POOR, 94 | [지난 시한을 마감하는 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1160)는 해당 갱신의 입력 처리 뒤다. 상한·하한 근처에서 순서가 결과를 바꾼다. |

**새로 녹화할 때는** 실시간 규칙을 유지할 수 있도록 스테이지별로 판정기에 전달한 갱신의 곡 시각, 입력 묶음의 범위와 순서, 필요한 지연 보정값을 함께 기록한다. 자동 갱신도 포함한다. [입력 정규화](../../../../src/replay/ReplayInputRecorder.cpp#L51)가 시각순 정렬과 중복 제거를 하므로 정규화 전 배열 위치를 최종 파일에서 그대로 참조할 수 없다. 저장할 전환과 묶음의 대응을 함께 생성해 검사하고, 같은 시각에 실제로 두 번 갱신된 경우도 구분한다. 갱신 간 차이를 압축해 크기를 제한하고 한도 초과 시 불완전한 시간표로 일치를 주장하지 않는다.

**기존 녹화에서** 당시 워커가 어느 시각에 깨어났는지는 입력과 최종 점수만으로 확정되지 않는다. 기존 순서의 재생을 유지하고, 별도 보정 재생을 제공한다면 추정임을 표시한다. 지뢰마다 무조건 갱신을 삽입하는 방식은 [750,001µs 지뢰와 750,002µs 전환을 한 갱신에서 처리한 기존 회귀 사례](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/replay_playback_driver_tests.cpp#L1056)를 깨뜨린다. 그 사례와 위 세 사례, [같은 시각의 동일 키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/replay_playback_driver_tests.cpp#L356), 중간에 손을 뗐다 다시 누른 HCN을 함께 대조한다. Beatoraja의 [구간별 유지 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L931)은 별도 대조군으로 둔다.

[별도 시각 대조](evidence.md#timing)에서 같은 BRD 바이트로 다른 결과가 나오는 5쌍을 확인했다. 기록한 갱신 시각 또는 안내 종료 경계를 함께 쓰면 각 경우의 판정 이벤트까지 재현됐다.

## 시작·종료 경계와 긴 HCN

### 시작 안내 중 타건

[J13](../judgement.md#j13)에서 [워커의 판정 활성화 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L2474)은 오디오 보정이 적용된 곡 시각이다. [안내 종료 시각](../../../../src/PreparationPlan.cpp#L82)은 메트로놈이 켜지면 0보다 이를 수 있다. 실시간에는 경계 **미만**에서 [준비 입력으로만 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L760)한다. 그러나 [저장 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayWorker.cpp#L900)에는 이 구분이 없다. [합성 사례](../probes/judge_replay.cpp#L88)에서 −10ms에 눌러 −5ms에 놓은 키가 두 규칙 모두 EX 0·게이지 14에서 재판정 EX 2·게이지 90으로 바뀌었다.

새 확장에서는 안내 비활성과 활성화 시각을 구별해 저장한다. 구 확장의 미기록 상태는 별도로 둔다. 준비 구간에는 [누름·해제와 방향별 보유 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L1737)를 재현해 경계 이후까지 이어진 키를 다시 누르지 않는다. 음수 전환을 삭제하거나 스크래치 인계용 `replayOnly`로 대신 표시하면 해제 짝과 소유권 해석이 깨진다. [준비 입력 회귀 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/realtime_gameplay_worker_tests.cpp#L2587)에 경계 전후 1µs, 음수 시각의 정상 판정, 안내 비활성, 두 방향을 누른 채 시작한 경우를 추가한다.

### 판정창이 화면 종료 여유 시간보다 긴 경우

[J09](../judgement.md#j09)에서 장면은 [5초 여유 시간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L423)을 지나면 [판정 미완료 상태에서도 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayAuthorityPolicy.cpp#L35)를 허용한다. [합성 판정 실험](../probes/judge_worker.cpp#L64)은 7키의 `#DEFEXRANK 3000`, HAZARD, 1초 단타 하나를 놓친 경우다. 6.002초에 강제 완료하면 처리 0개·램프 600이고 8초까지 진행하면 POOR 1개·실패다. 실험 범위는 종료 정책과 판정기까지다. 이 결과가 실제 DB나 IR에 남았는지는 확인되지 않았다.

새 정상 시도에서는 [일반·스크래치의 늦은 판정 한계와 1µs를 고려한 완료 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L430)를 사용해 워커가 결과를 확정한 뒤 그 시각을 남긴다. 미처리 노트를 먼저 일괄 POOR로 만들면 아직 허용된 늦은 입력을 막는다. 실시간 실패와 사용자의 명시적 중단은 각각의 종료 경로를 유지한다. 과거 파일은 [기록된 완료 시각과 중단 증거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L435)로 종료한다. 기존 600을 일괄 강등하거나 과거 BP를 다시 쓰지 않는다. 새 버전 검증에는 5초 직전·일치·직후, 마지막 허용 시각의 정타와 무입력, 중단, 일반 게이지, 코스 마지막 곡을 포함한다.

### 틱을 생략하지 않고 재생 용량을 늘리기

[J08](../judgement.md#j08)은 기존 파일이 이미 열리지 않는 경우다. [버퍼 산정 대조](evidence.md#hcn)에서는 판정 변경이나 파일 변환 없이 4,102개와 4,207개의 게이지 이력을 복원했다. [실시간 용량](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/RealtimeGameplayAuthorityPolicy.h#L76)과 [재판정 용량](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L209)의 산정식이 달라 7레인 120초 HCN에 필요한 이력 4,207건을 4,096건으로 제한한다. 파일을 변환할 필요가 없다. 레인별 HCN 길이의 합과 입력·노트 수를 기준으로 누적 이벤트와 게이지 이력을 산정한다. 한 번의 자동 처리 결과는 따로 나눠 전달하되 [같은 시각의 입력 묶음](../../../../src/replay/ReplayPlaybackDriver.cpp#L298)을 쪼개지 않는다. [기존 작업량 한도 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/replay_playback_driver_tests.cpp#L1660)는 유지하고, 한도 초과와 파일 손상을 구별한다. 4,096건 전후 및 4,207건의 이력과 EX 28을 확인한다.

## 실시간 조작과 리플레이, 연습의 차이

[저장 형식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlayback.h#L91)은 곡 시각·논리 제어·누름 여부·인계 표시를 기록한다. 터치 좌표와 커버 변화는 별개다. 저장된 입력은 [리플레이 전용 변환기](../../../../src/replay/ReplayPlaybackDriver.cpp#L61)가 읽는다. 따라서 [B04](../devices.md#b04)–[B09](../devices.md#b09)의 정지·드래그 처리와 [X04](../hardware.md#x04)·[X08](../hardware.md#x08)·[X17](../hardware.md#x17)의 장치 이벤트 순서를 고쳐도 과거 전환을 다시 조립할 이유가 없다. 옛 파일의 잘못된 중단을 취소하거나 사라진 타건을 되살릴 근거도 없다. 장치와 프로필을 교체한 뒤 같은 파일의 전환 순서, 방향 인계, 커버 이력, 결과 비교가 같은지 확인한다.

- [J01](../judgement.md#j01)·[J02](../judgement.md#j02)·[J12](../judgement.md#j12)는 자동 연주에 한해 시작점과 끝점을 고친다. 수동 재판정은 [자동 연주가 꺼져 있고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L241) [0초 HCN 통과에 대한 기존 기대](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_simulation_tests.cpp#L1423)가 있다.
- [J14](../judgement.md#j14)–[J17](../judgement.md#j17)은 [새로 만드는 자동 영상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L554)과 [합성 기록 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordSummary.cpp#L284)에 해당한다. [저장 정책](../../../../src/practice/PracticeResultFlow.cpp#L6)은 자동 연주·재생·연습의 점수와 리플레이 영구 저장을 제외한다. 연습 고스트와 [분석 자료](../../../../tests/practice_result_flow_tests.cpp#L45)는 따로 관리한다.
- [J03](../judgement.md#j03)·[J04](../judgement.md#j04)의 [0.5초 스킨 표본](../../../../src/scene/play/SkinGameplayGraphState.cpp#L476)을 고칠 때 [판정별 결과 이력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3389)은 그대로 둔다. [J23](../judgement.md#j23)의 [Quick Retry](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5692)는 재생 시 켜지지 않는다.

[J22](../judgement.md#j22)는 연습 프리셋이 남는다. [버전 1](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.h#L13)의 [시작 게이지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticePresetStore.cpp#L204)는 기본값 `null`과 명시적 0을 구분한다. 자동 전환을 끈 HARD에서 [LR2는 2% 미만](../../../../src/scene/play/GameplayGaugeRules.cpp#L76), [Beatoraja 대조 사례는 0%](../probes/judge_gauge.cpp#L22)부터 실패 상태다. 최근 설정과 이름 지정 프리셋을 읽을 때 값을 바꾸지 않는다. 시작 직전 [실패가 실제로 종료를 요구하는지](../../../../src/scene/play/GameplayScoreState.h#L943) 확인하고, 필요한 경우에만 이번 연습의 시작값 조정이나 Continue 선택을 제공한다. [프리셋 왕복 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/practice_preset_store_tests.cpp#L95)에는 0·1·2%와 기본값을, [게이지 테스트](../../../../tests/practice_rule_override_tests.cpp#L48)에는 NORMAL·Continue·Best Clear를 대조군으로 둔다.

## 기존 입력 바인딩을 잃지 않는 변경

[입력 프로필 12](../../../../src/input/InputProfile.h#L16)는 [장치 ID, 플레이어·키 모드, 동작, 물리 제어 번호와 방향, 반전, 임계값](../../../../src/input/InputProfileStore.cpp#L367)을 저장한다. 아래 변경은 프로필을 일괄 변환하지 않고 적용할 수 있다.

### 편집과 메뉴 동작

- [B01](../devices.md#b01)에서 2P가 활성화되는 모드는 [10·14·48키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/LogicalGameplayInputAdapter.cpp#L24)다. 단일 플레이에서 새 2P 등록을 막아도 예전 비활성 행은 조회와 복사가 가능하게 둔다. 1P로 옮길 때 대상 레인과 충돌을 확인하고 기존 행은 그대로 남긴다. [7키·14키 저장 후 재로드 사례](../probes/dev_bindings.cpp#L54)를 사용한다.
- [B02](../devices.md#b02)는 [반전 이후 실제로 작동하는 방향](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L38)을 중복 검사·경고·교체에 공통으로 쓴다. `Any`는 양방향과 겹친다. 이미 겹치는 두 배정은 읽을 때 자동 정리하지 않고 [교체 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputCaptureController.cpp#L110) 때 보여 준 ID만 바꾼다. [반전 축](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/input_binding_resolver_tests.cpp#L262)과 [복수 레인 동시 입력](../probes/dev_bindings.cpp#L66)을 함께 대조한다.
- [B12](../devices.md#b12)·[B13](../devices.md#b13)은 [메뉴에서 해석 가능한 동작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectInputBindingAdapter.cpp#L165)만 기본 탐색보다 우선한다. 게임 전용 일시 정지는 플레이에서 그대로 두고 메뉴에서는 동쪽 버튼의 기본 뒤로를 허용한다. 스크래치와 START가 반대 방향에 함께 지정된 축은 실제 방향을 구분하고 중립 복귀로 이동과 확인이 동시에 나오지 않게 한다. [스크래치 전용 축과 다른 키 모드의 배정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/navigation_input_tests.cpp#L359), [기존 패드 우선순위](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/navigation_input_tests.cpp#L494)를 보존한다.
- [B03](../devices.md#b03)·[X22](../hardware.md#x22)는 현재 편집기가 값을 바꾸는 문제다. [숨은 해제 임계값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputTypes.h#L115)과 충돌하는 편집은 이전 수치를 유지하며 이유를 알린다. [표시 정밀도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneInput.cpp#L168)와 편집 정밀도를 분리해 0.204가 그대로 저장되게 한다. 이미 0.20만 남은 파일에서 원래 값이나 사용자의 의도를 알아낼 수 없다.

### Windows 키·축과 MIDI 장치 식별

[X05](../hardware.md#x05)에서 숫자만 보고 미디어 키 262를 271로 교체하면 다른 키도 바뀐다. [프로필 버전 11 미만](../../../../src/input/InputProfileStore.cpp#L526)은 [SDL2 변환표](../../../../src/input/LegacyScancodeMigration.h#L9)를 한 번 거친다. 구 261은 SDL3의 재생 전용 262, 구 262는 음소거, 구 271은 브라우저 앞으로 가기다. 변환 후의 262가 실제 재생 전용 키인지 예전 Windows 해석에 맞춘 배정인지는 파일만으로 판단할 수 없다.

새 입력의 확장 0x22와 언어 키는 SDL의 [재생·일시 정지](../../../../SDL/src/events/scancodes_windows.h#L191)와 [LANG1·2](../../../../SDL/src/events/scancodes_windows.h#L142)에 맞춘다. 262만 배정된 경우에는 기존 배정을 유지하고 필요 시 물리 키를 다시 확인해 271에 복사할 수 있게 한다. 둘 다 배정됐을 때 한 번의 누름을 두 키에 동시에 전달하지 않는다. [기존 SDL2 프로필 왕복](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/input_profile_tests.cpp#L868)과 [Windows 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/windows_realtime_input_mapping_tests.cpp#L18)에 두 프로필 세대의 같은 숫자를 대조한다.

[X06](../hardware.md#x06)은 1.00에 도달하지 못하는 끝점만 맞추려면 양의 최댓값을 음의 최솟값에 대응시키고 중간값은 보존할 수 있다. [SDL의 비트 반전](../../../../SDL/src/joystick/windows/SDL_xinputjoystick.c#L339)을 전 범위에 적용하면 [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/windows_realtime_input_mapping_tests.cpp#L52)의 2,000 → −2,000이 −2,001로, 0이 −1로 바뀐다. [부호별 정규화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WindowsRealtimeInputBackend.cpp#L764) 뒤 사용자가 지정한 임계값 직전·직후도 비교한다. 기존 감도를 일괄 이동시키지 않는다.

[X14](../hardware.md#x14)에서 [WinMM ID](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/WinMidiInputBackend.cpp#L116)는 동일 모델이 한 대일 때 기본 ID, 두 대일 때 기본 ID 뒤에 `:1`과 `:2`를 붙인다. [입력 해석기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputBindingResolver.cpp#L11)는 장치 ID가 정확히 같아야 반응한다. 같은 연결이 살아 있는 동안은 기존 ID를 고정하고 추가 장치에만 충돌 없는 ID를 준다. [세션용 할당기](../../../../src/input/LiveMidiDeviceIdAllocator.cpp#L31)와 [동일 기기 재연결 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/midi_input_tests.cpp#L654)가 참고 사례다. WinMM의 열거 순번을 재시작 뒤에도 같은 물리 기기라는 근거로 사용하지 않는다. 구 순번 바인딩은 따로 남기고, 재연결이 모호하면 사용자가 건반을 눌러 어느 장치에 연결할지 확인할 수 있게 한다. 실제 Windows 기기에서 같은 모델 두 대의 재열거 순서와 핸들 유지 여부는 별도 확인이 필요하다.
