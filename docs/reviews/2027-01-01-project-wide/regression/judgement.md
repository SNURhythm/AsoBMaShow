# 판정·자동 연주

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg09"></a>
## RG09 · LR2 중복 START·SELECT 때문에 재판정에서 지뢰를 피한 것으로 나온다

**P2 · 회귀 · 실행**

1.500초 지뢰와 1.501초 단타 사이인 1.5005초에 두 장치의 같은 명령이 중복된다. 원시 입력 6개가 4개로 줄어도 명령만 있던 시각이 남아 재생 때 자동 판정이 한 번 더 진행된다. 워커 순서로는 72/FAILED, v5 재판정은 90/NORMAL이었다. 입력만 쓰는 경로는 일치했다. 같은 시각에 실제 자동 갱신을 넣은 대조군은 별도 터치 표본 없이 같은 바이트로 저장됐지만 실제 결과는 90/MAX였다.

**수정과 검사**  녹화 시 명령 전용 묶음과 실제 갱신을 구분하고 정규화 뒤 사라진 명령의 참조만 정리한다. 빈 갱신을 전부 버리면 대조군이 깨진다. 기존 파일은 원래 점수와 재판정 차이를 구분해 보여 준다. 물리 키와 가상 키의 실제 동시 사용은 기기에서 검사한다.

[RealtimeGameplayWorker.cpp L551](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/RealtimeGameplayWorker.cpp#L551) · [RealtimeGameplayWorker.cpp L577](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/RealtimeGameplayWorker.cpp#L577) · [ReplayInputRecorder.cpp L77](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayInputRecorder.cpp#L77) · [ReplayPlaybackMaterializer.cpp L541](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayPlaybackMaterializer.cpp#L541)

재현 코드　[judge_replay.py](probes/judge_replay.py) · [관측값](probes/observations.md#judge-replay)

<a id="rg10"></a>
## RG10 · BMSON 자동 연주가 FAILED로 표시되거나 램프 필터에서 빠진다

**P3 · 회귀 · 실행**

기본 LN이 1이고 개별 노트가 HCN인 채보에서 자동 연주와 내보내기는 두 규칙 모두 EX 4/4, MAX였다. 목록은 기본 모드만 봐 회복이 빠진 게이지로 FAILED를 확정했다. 반대로 홀드가 전혀 없는 단타만 있더라도 메뉴에서 모드 3을 대입하면 필터에서 제외됐다.

**수정과 검사**  실제 HCN 존재 여부를 메타데이터에 반영한다. 혼합 형식에서 결과를 모르면 FAILED로 단정하지 않는다. 홀드 없는 경우와 개별 HCN이 있는 경우 모두 목록·필터·영상에서 비교한다.

[ReplayAutoPlay.h L55](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayAutoPlay.h#L55) · [ReplayAutoPlay.h L87](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayAutoPlay.h#L87) · [ReplayAutoPlay.h L166](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayAutoPlay.h#L166)

재현 코드　[judge_replay.py](probes/judge_replay.py) · [관측값](probes/observations.md#judge-replay)

<a id="rg11"></a>
## RG11 · Beatoraja에서 늦은 보정 입력으로 확정된 MISS가 재생 때 뒤집힌다

**P3 · 조건부 · 실행**

워커에 1.211초까지 진행시킨 뒤 2ms를 보정할 입력을 보냈다. 실시간 POOR 2개·게이지 8이 v5에서 BAD 1개·POOR 1개·게이지 11로 바뀌었다. 자동 판정 전에 같은 입력을 먼저 보내면 같은 BRD 바이트로 다른 결과가 난다. 입력별 보정량에는 이미 처리한 판정의 순서가 없다. 보정량을 직접 받는 API에서 재현했고 일반 타임스탬프 경로는 0을 넘긴다.

**수정과 검사**  자동 판정이 보정 시각을 이미 지났을 때 마지막 확정 시각 또는 처리 순서를 보존한다. 같은 원시 시각에서 자동 MISS 전후를 대조한다. 이전 점수는 재계산해 덮어쓰지 않는다.

[RealtimeGameplayWorker.cpp L926](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/RealtimeGameplayWorker.cpp#L926) · [RealtimeGameplayWorker.cpp L953](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/RealtimeGameplayWorker.cpp#L953) · [ReplayPlaybackMaterializer.cpp L462](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayPlaybackMaterializer.cpp#L462) · [GamePlayScene.cpp L8398](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GamePlayScene.cpp#L8398)

재현 코드　[judge_replay.py](probes/judge_replay.py) · [관측값](probes/observations.md#judge-replay)

<a id="rg12"></a>
## RG12 · LR2 자동 연주 영상에서 200ms 경계의 HCN 회복 횟수가 달라진다

**P3 · 조건부 · 실행**

HCN 길이가 200,100µs일 때 새 영상용 결과는 정확히 200ms에 회복을 반영해 86.132/MAX였다. 1ms 기준 실제 판정과 구 영상용 결과는 72.9056/FAILED였다. 실제 판정은 갱신 간격을 누적하다 꼬리를 먼저 제거할 수 있다. 100µs와 1.5ms 간격에서는 새 결과와 일치했다. 인코딩 전의 입력 값을 비교했다.

**수정과 검사**  영상 자동 연주의 기준 간격과 시작 시점을 정하고 같은 판정기를 적용한다. 200ms 전후와 여러 시작 위상에서 검사한다. 모든 기기의 연주가 같은 결과를 낸다고 가정하지 않는다.

[ReplayAutoPlay.h L175](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayAutoPlay.h#L175) · [GameplaySimulation.cpp L1114](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GameplaySimulation.cpp#L1114) · [GameplaySimulation.cpp L1135](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GameplaySimulation.cpp#L1135)

재현 코드　[judge_replay.py](probes/judge_replay.py) · [관측값](probes/observations.md#judge-replay)

<a id="rg13"></a>
## RG13 · 백스핀만 있는 채보를 홀드 중 인계하면 첫 릴리스를 놓친다

**P3 · 조건부 · 실행**

이미 눌린 BMSON 백스핀을 동기 컨트롤러에 넘겨 2초에 뗐다. 구 컨트롤러는 꼬리를 PGREAT로 판정했지만 현재는 홀드가 남았다. 첫 릴리스 때 일반 롱노트 수만 보고 인덱스 준비를 건너뛴다. 일반 키와 사전 준비 호출을 거친 백스핀은 성공했다. 통상 게임 시작에서는 미리 준비한다.

**수정과 검사**  인계 준비 조건에 백스핀을 포함한다. 집계가 끝난 백스핀 전용 채보에서 사전 준비 유무와 첫 릴리스 뒤 홀드 해제까지 확인한다.

[RhythmLaneInputController.cpp L634](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/RhythmLaneInputController.cpp#L634) · [GamePlayScene.cpp L2380](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GamePlayScene.cpp#L2380)

재현 코드　[judge_replay.py](probes/judge_replay.py) · [관측값](probes/observations.md#judge-replay)
