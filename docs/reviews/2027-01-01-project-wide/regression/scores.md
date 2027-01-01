# 목표·IR·결과 표시

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg36"></a>
## RG36 · 다른 폴더의 미처리 ZIP 때문에 전곡 달성 보상을 놓친다

**P2 · 회귀 · 모의**

A에 있는 표의 유일한 곡을 설치하고 목표 200에 램프 300을 기록했다. B에 미처리 ZIP 한 건을 두면 1/1을 충족해도 표와 레벨의 최초 달성 판정이 거짓이다. 두 버전의 실제 판정 함수를 같은 Kombo 모델에 연결해 보니 각각 10점에서 0점으로 줄었다. A 폴더 목표와 보류 없는 표는 10점이었다. RG23과 달리 B도 현재 등록된 상태다.

**수정과 검사**  목표 구성과 무관한 보류 경로를 분리한다. 실제로 확인이 더 필요하면 해당 플레이와 달성 전이를 남겨 확인 시 한 번 정산한다. 미확정 항목을 성급하게 달성 처리하지 않는 대조군도 둔다.

[FolderGoalStore.cpp L39](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/goals/FolderGoalStore.cpp#L39) · [FolderGoalStore.cpp L289](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/goals/FolderGoalStore.cpp#L289) · [ScoreRepositoryQueries.cpp L1193](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ScoreRepositoryQueries.cpp#L1193) · [KomboModel.cpp L384](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/kombo/KomboModel.cpp#L384)

재현 코드　[goal_awards.py](probes/goal_awards.py) · [관측값](probes/observations.md#goal-awards)

<a id="rg37"></a>
## RG37 · 이미 서버에 있는 점수를 목표 갱신 실패 뒤 다시 보낼 수 있다

**P2 · 회귀 · 모의**

서버가 받았으나 응답이 끊겨 대기 중인 점수를 다음 동기화에서 확인한다. 점수를 저장한 뒤 목표만 실패해도 서비스에는 전체 반영 실패로 전달된다. DB 트리거를 쓴 기존 시험에서 이 경계를 확인했다. 서비스의 반영 콜백 성공·실패를 따로 모의하니 두 경우 모두 원격 사본은 1건이었지만 실패 때만 영수증이 없고 61초 뒤 재전송했다. 실제 서버의 중복 저장 여부는 측정하지 않았다.

**수정과 검사**  점수 반영과 목표 재처리를 구분한다. 확인된 점수는 영수증과 대기열을 먼저 정산하거나 정산 완료까지 전송을 보류한다. 점수 자체가 실패한 경우와 목표만 실패한 경우를 함께 검사한다.

[ScoreRepositoryIrImport.cpp L294](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ScoreRepositoryIrImport.cpp#L294) · [context.h L1354](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/context.h#L1354) · [IrSubmissionService.cpp L805](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ir/IrSubmissionService.cpp#L805) · [IrSubmissionService.cpp L1352](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ir/IrSubmissionService.cpp#L1352) · [ir_score_import_projection_tests.cpp L218](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/tests/ir_score_import_projection_tests.cpp#L218)

재현 코드　[ir_reconcile.py](probes/ir_reconcile.py) · [관측값](probes/observations.md#ir-reconcile)

<a id="rg38"></a>
## RG38 · 이전 동기화에서 확인한 영수증의 충돌이 완료 요약에서 빠진다

**P3 · 신규 · 모의**

첫 동기화에서 확인한 같은 원격 ID의 점수만 91에서 90으로 바꿨다. 영수증은 남지만 완료 요약에는 추가·삭제·모호가 모두 0건이었다. 대조 단계는 충돌을 세지만 DB 집계는 한 번도 확인하지 못한 영수증만 다시 센다.

**수정과 검사**  기존 관측 표시를 유지하고 충돌로 보존한 ID를 정산 단계에 전달한다. 과거 관측 여부가 다른 충돌 두 건이 여러 페이지에 걸쳐도 합계 2건인지 검사한다.

[IrScoreReconciliation.cpp L329](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ir/IrScoreReconciliation.cpp#L329) · [ReplayRepositoryIrRemoteScores.cpp L837](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ReplayRepositoryIrRemoteScores.cpp#L837) · [ReplayRepositoryIrRemoteScores.cpp L942](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ReplayRepositoryIrRemoteScores.cpp#L942) · [IrSettingsPresentation.cpp L35](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ir/IrSettingsPresentation.cpp#L35)

재현 코드　[ir_reconcile.py](probes/ir_reconcile.py) · [관측값](probes/observations.md#ir-reconcile)

<a id="rg39"></a>
## RG39 · 지연 제출의 모호한 응답이 API 키 교체 안내로 표시된다

**P3 · 회귀 · 모의**

인증이 성공한 작업의 응답이 불완전할 때 사용하는 `malformed_response`와 `ambiguous_partial_import`를 결과 화면의 표시 함수에 넣었다. 둘 다 실제 키 누락과 같은 인증 필요 상태와 키 교체 안내가 나왔다. 원래 작업 ID를 유지하는 처리는 유효하다.

**수정과 검사**  인증 실패와 작업 결과 확인 실패를 구분한다. 모호할 때는 진단과 원래 작업 재조회를 제공하고 새 제출은 만들지 않는다. 세 오류의 안내와 조회 동작을 따로 검사한다.

[IrSubmissionService.cpp L1227](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ir/IrSubmissionService.cpp#L1227) · [IrResultPresentation.cpp L85](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ir/IrResultPresentation.cpp#L85) · [TachiDriver.cpp L209](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ir/tachi/TachiDriver.cpp#L209)

재현 코드　[result_display.py](probes/result_display.py) · [관측값](probes/observations.md#result-display)

<a id="rg40"></a>
## RG40 · 업로드 준비 결과가 자동 새로고침과 함께 사라진다

**P3 · 회귀 · 실행**

한 건 등록·한 건 실패의 완료 문구를 만든 뒤 후보 목록을 바꾸니 문구가 비었다. 오래된 안내를 지우는 동작은 의도됐지만 장면이 준비 직후 바로 갱신을 요청하므로 방금 끝난 결과와 취소 이유를 읽을 기회가 없을 수 있다. 실제 화면에 머무는 시간은 측정하지 않았다.

**수정과 검사**  현재 목록의 경고와 최근 작업 결과를 별도로 관리한다. 빠른 자동 갱신과 다른 화면에서 돌아온 경우에 성공·부분 실패·취소 요약을 확인한다.

[IrUploadsController.cpp L273](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/IrUploadsController.cpp#L273) · [IrUploadsController.cpp L380](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/IrUploadsController.cpp#L380) · [IrUploadsScene.cpp L609](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/IrUploadsScene.cpp#L609) · [IrUploadsScene.cpp L772](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/IrUploadsScene.cpp#L772)

재현 코드　[result_display.py](probes/result_display.py) · [관측값](probes/observations.md#result-display)

<a id="rg41"></a>
## RG41 · 날짜가 첫 루틴 시작일보다 앞서면 최초 설정 화면이 반복된다

**P3 · 회귀 · 모의**

날짜 21001에 처음 설정하고 현지 날짜가 21000이 되면 오늘의 진행 행이 없다. 새 화면 조건은 이를 신규 사용자로 본다. 모델에서 다시 저장해도 적용일은 21002이고, 설정 2개와 진행 행 1개인데도 최초 화면 조건이 계속 참이다. 두 화면 조건을 같은 모델에 대입했다.

**수정과 검사**  실제 설정이 없을 때만 최초 화면을 연다. 설정만 있으면 예정일과 루틴을 표시한다. 미래 진행을 오늘로 보이지 않게 하고 날짜를 되돌린 양쪽 경우를 검사한다.

[KomboScene.cpp L385](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/KomboScene.cpp#L385) · [KomboScene.cpp L830](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/KomboScene.cpp#L830) · [KomboModel.cpp L259](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/kombo/KomboModel.cpp#L259)

재현 코드　[goal_awards.py](probes/goal_awards.py) · [관측값](probes/observations.md#goal-awards)

<a id="rg42"></a>
## RG42 · 결측이 많은 원격 게이지에서 표시점 수가 한 프레임의 버퍼 한도를 넘는다

**P2 · 조건부 · 모의**

값과 빈 항목이 번갈아 나오는 10만 표본을 그래프 함수에 넣었다. 연결선 없이 표시점만 40개에서 5만 개로 늘었다. 원 하나당 정점 21개·인덱스 60개 기준 각각 16,800,000바이트와 6,000,000바이트로 한도 16MiB와 4MiB를 초과한다. GPU에서 사진 저장 실패까지 확인하지는 않았다.

**수정과 검사**  빈 구간은 연결하지 말고 가로 픽셀별로 겹친 점을 합친다. 시작·끝·극값을 우선 보존한다. 중간의 고립점과 마지막 급등을 확인하며 실제 제출량과 결과 사진 저장을 검사한다.

[ResultGaugeHistory.cpp L162](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultGaugeHistory.cpp#L162) · [ResultGaugeGraphDrawing.h L35](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/rendering/ResultGaugeGraphDrawing.h#L35) · [SimpleBatchRenderer.cpp L279](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/rendering/SimpleBatchRenderer.cpp#L279) · [BgfxInitLimits.h L8](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/rendering/BgfxInitLimits.h#L8) · [ResultImageExporter.cpp L592](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ResultImageExporter.cpp#L592)

재현 코드　[result_display.py](probes/result_display.py) · [관측값](probes/observations.md#result-display)
