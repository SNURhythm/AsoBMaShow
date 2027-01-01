# 온라인 랭킹·기록 동기화·모바일 알림

실제 계정, 프로필, 모바일 기기와 외부 통신은 사용하지 않았다. 재현·측정에는 기존 데스크톱 빌드의 객체와 합성 입력을 사용했다. 각 실험은 별도 임시 디렉터리에서 실행했다. 코드로 판정한 횟수와 규모는 구현에서 계산한 값이다.

<a name="i01"></a>

## I01 · P3 · 코드 · 알림을 꺼도 기록 변경 때마다 Kombo를 다시 읽고 빈 알림 계획을 교체한다

- [기본 설정](../../../src/notifications/ReminderPreferences.h#L5)은 두 종류 모두 꺼져 있다. [알림 조정기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/notifications/ReminderCoordinator.h#L42)는 비활성 상태에서도 기록 변경 때 리비전을 비교한다. 별개로 앱 복귀 시 취소와 매초 권한 확인에서 발생하는 비용은 [N02·N03](native.md)에 정리했다.
- [결과 저장으로 리비전이 바뀌면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1172) [Kombo를 쓰기 트랜잭션으로 다시 읽고](../../../src/repositories/ScoreRepositoryKombo.cpp#L6), [리비전이 들어간 키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/notifications/ReminderCoordinator.h#L59)가 달라져 이전과 같은 빈 배열도 다시 보낸다. [UI 스레드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L393)에서 [교체할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/KomboNotifications.java#L99) PendingIntent를 56번 구하고 [알람과 알림을 각각 56번 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/KomboNotifications.java#L74)한 뒤 설정을 동기 저장한다. 기기 지연은 측정하지 않았다.
- 두 설정을 모두 끄는 전환에서는 이전 예약을 한 번 지운다. 그 뒤에는 탭 처리를 유지하고 비활성 상태에서 불필요한 조회와 교체를 건너뛴다. [계획 계산 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/reminder_plan_tests.cpp#L6)에 더해 어댑터 대역으로 비활성 중 연속 저장, 재활성화, 프로필 전환과 복귀 시 실제 교체 횟수를 검사한다.

<a name="i02"></a>

## I02 · P2 · 측정 · 같은 채보·점수·램프의 반복 기록을 대조할 때 후보 수의 곱만큼 작업한다

- [동기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L694)는 [원격 기록을 인덱싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrScoreReconciliation.cpp#L298)한 뒤 로컬 후보마다 [일치하는 모든 포인터를 집합으로 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrScoreReconciliation.cpp#L137)한다. 같은 키에 원격 후보가 둘 이상이면 결과가 모호해도 집합을 다 만든 뒤 판정한다. 이 함수가 끝나야 [다음 취소 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L704)으로 넘어간다.
- [ir_reconcile.cpp](probes/ir_reconcile.cpp)에서 동일한 7키 채보에 서로 다른 시도 ID와 원격 ID를 주고 대조 함수만 세 번 측정했다. 양쪽 각 500/1,000/2,000건일 때 점수를 모두 다르게 한 중앙값은 0.37/0.72/1.36ms, 점수도 같게 한 경우 17.31/45.60/227.67ms였다. 반복 입력에서 영수증은 0개였다. 극단적인 동점 분포를 가정한 결과다.
- 각 인덱스 버킷에는 없음·한 건·여러 건만 기록하면 된다. 두 해시나 모드에 걸쳐 서로 다른 ID가 나오거나 해시가 모순되면 매칭을 거부한다. [여러 로컬 시도가 하나의 원격 ID를 공유하는 규칙](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_score_reconciliation_tests.cpp#L376)은 유지하고 동점 수 증가에 따른 작업량도 검사한다.

<a name="i03"></a>

## I03 · P2 · 재현 · 로컬 시도 50,001개부터 원격 기록이 한 건이어도 동기화가 실패한다

- [원격 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L574)이 끝나면 서비스가 [512개씩](../../../src/ir/IrUploadCandidates.h#L17) 로컬 이력을 읽어 한 벡터에 누적한다. [원격 응답 상한 5만 건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRemoteScoreModels.h#L11)을 [로컬 누계에도 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L670)한다. [조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L827)는 스냅샷이 있는 모든 차트 결과가 대상이고 [전송 부적격도 후보로 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3517)한다. 유효한 로컬 후보가 50,001개면 98번째 페이지에서 원격 미러를 갱신하지 못하고 매번 실패한다.
- [ir_service.cpp](probes/ir_service.cpp)는 페이지 조회 대역이 전송 부적격인 합성 후보를 공급하고 실제 서비스와 임시 DB가 처리했다. 원격 1건과 로컬 50,000건에서는 98페이지를 읽어 미러 1건을 저장했다. 50,001건에서는 같은 98페이지를 읽은 뒤 `IR reconciliation candidate history is oversized`로 실패해 미러가 비었다.
- [대조 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrScoreReconciliation.cpp#L238)와 [저장소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrRemoteScores.cpp#L382)도 같은 상한을 쓴다. 원격 입력 제한은 유지하고 로컬 후보는 고정된 원격 인덱스와 페이지별로 비교한다. 전체 결과를 다 확인한 뒤 같은 세대만 확정한다. [기존 원격 초과 검사](../../../tests/ir_remote_score_models_tests.cpp#L345)에 로컬 50,000/50,001개와 원격 0/1개의 조합을 추가한다.

<a name="i04"></a>

## I04 · P3 · 재현 · 동기화에서 건너뛴 로컬 결과가 있어도 완료 화면에 경고가 없다

[결과 또는 스냅샷을 읽지 못한 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L901)이나 [두 쪽이 불일치하는 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3504)은 누락 수를 세서 [진단 문자열로 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3531)한다. 서비스는 [첫 경고만 보관](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L679)하고 이후 어디에도 전달하지 않는다. [성공 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L269)는 진단을 지운다. [ir_service.cpp](probes/ir_service.cpp)에서 50,000개 후보를 98페이지로 나눠 각 페이지에 누락 경고를 넣었을 때 최종 진단은 빈 문자열이었다. 해당 시도의 제출 여부와 영수증은 갱신되지 않아도 사용자는 그 사실을 알 수 없다. 누락 건수를 명시적으로 합산해 완료 상태와 설정 화면에 표시하고, 여러 페이지에 누락이 분산된 경우 정상 행은 계속 처리되는지 검증한다.

<a name="i05"></a>

## I05 · P2 · 코드 · 동기화 중 진행 상태 조회가 SQLite 대량 쓰기 완료까지 기다린다

[설정 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L286)은 갱신할 때마다 [대기 수와 동기화 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L570)를 읽는다. [두 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1659)는 [같은 뮤텍스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1773)가 필요하다. 작업 스레드가 이를 잡고 [전체 미러 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L723)와 [영수증 확정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L765)을 각각 수행한다. [모든 원격 행 삽입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrRemoteScores.cpp#L559)과 [트랜잭션 커밋](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrRemoteScores.cpp#L961)까지 한 번의 조회가 지연될 수 있다. DB 대기 시간도 화면 갱신을 막는다.

프로필 전환 시 쓰기 완료를 기다리는 규칙은 별도 동기화로 보존하고, 진행 상태는 짧은 잠금으로 마지막 확정본을 읽게 한다. 임시 DB에서 쓰기 잠금을 유지한 동안 상태 조회가 반환되고 전환 요청은 안전하게 대기하는지 검사한다.

<a name="i06"></a>

## I06 · P1 · 재현 · 지연 제출에서 재시도와 새 기록의 원격 영수증이 서로 바뀐다

- 이전에 실패한 1번 행을 [재시도하면 예정 시각이 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L1309)된다. 새 2번 행은 예정 시각이 비어 있어 [정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L926)에서 먼저 온다. 두 행을 한 번에 보냈다가 지연 처리 응답을 받으면 [같은 다음 조회 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L859)을 저장한다. [테이블에는](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L199) 묶음 내 순번이 없다. 다음 조회에서 [Tachi가 같은 작업을 모으는 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiDriver.cpp#L593)는 행 ID 오름차순이다.
- 서비스는 [ID 개수가 같으면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1122) **이번 조회 순서**대로 [영수증을 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1177)한다. [ir_queue.cpp](probes/ir_queue.cpp)에서 실제 저장소·서비스와 기존 테스트의 로컬 드라이버 대역으로 네 번 모두 제출 순서 2→1, 조회 순서 1→2였다. 제출 순서대로 돌려준 첫 원격 ID가 1번에, 두 번째가 2번에 남았다. [다음 동기화는 원격 ID부터 신뢰](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrScoreReconciliation.cpp#L327)하므로 두 ID가 모두 존재하면 잘못된 연결이 유지된다.
- 최초 제출 시점의 작업별 순번과 전체 건수를 영속화한다. 순서를 증명할 수 없는 기존 작업은 개별 ID 연결을 보류한다. [기존 묶음 조회 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_submission_service_tests.cpp#L1236)에 서로 다른 곡의 재시도와 신규 행을 섞고 앱 재시작 전후 각 영수증의 귀속을 검사한다.

<a name="i07"></a>

## I07 · P2 · 재현 · 삭제 확인 사이에 업로드가 시작되면 같이 보낸 다른 기록도 전송 중에 멈춘다

- [설정 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L460)은 삭제 가능 상태를 행 생성 때 검사한다. [확인 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L477)이 열린 뒤 워커가 묶음을 가져가면 [주기적 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L566)은 주로 건수와 동기화 진행 상태만 바꾼다. [DELETE는 상태 조건 없이 ID만 사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L1423)해 전송 중인 행도 지운다.
- [ir_queue.cpp](probes/ir_queue.cpp)에서 두 행을 전송 중에 멈추고 1번 삭제를 확정하자 1행이 삭제됐다. 성공 응답을 풀어도 2번은 영수증 없이 `Uploading`으로 남았다. [원자적 반영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L1126)과 [복구 시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1189)가 모두 사라진 행을 요구한다. [앱 복귀 등](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1455)으로 복구될 때까지 2번도 재시도되지 않는다.
- DB가 허용된 상태에서만 조건부 삭제하고 경합이면 목록을 다시 읽는다. [묶음 반영 실패 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_submission_service_tests.cpp#L1572)에 확인창이 열린 상태에서 전송이 시작되는 순서를 추가한다. 삭제가 거절되고 양쪽 성공 영수증이 남아야 한다.

<a name="i08"></a>

## I08 · P2 · 재현 · 원격 작업의 일부만 대기열에서 버리면 나머지 성공도 영구 실패가 된다

- [설정은 원격 결과 대기 행도 개별 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L62)할 수 있다. 2건 모두 원격 접수 후 대기 중일 때 한 건만 지우면 [다음 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiDriver.cpp#L733)는 그대로 원격 작업 전체를 대상으로 한다. [응답 검사는 남은 행 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiDriver.cpp#L215)를 기준으로 한다.
- [ir_queue.cpp](probes/ir_queue.cpp)에서 한 행이 남은 상태로 원래 두 건의 성공 ID가 오자 남은 행도 `malformed_response`로 [영구 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L893)하고 원격 작업 ID가 사라졌다. 사용자가 재시도하면 [신규 제출 상태로 복귀](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L1308)한다. I07과 달리 삭제 시점에는 전송 중인 행이 없다.
- 원격 작업 단위로 원래 행 수와 순서를 유지하고 로컬에서 버린 항목만 결과 반영 대상에서 뺀다. 2건 중 첫 행·마지막 행 삭제, 단일 행만 [즉시 재조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrResultPresentation.cpp#L69)한 경우와 ID가 생략된 응답을 회귀 검사한다.

<a name="i09"></a>

## I09 · P2 · 재현 · 저장된 랭킹 차트 ID를 재사용하면 노트 수 불일치가 통과한다

- [랭킹 서비스의 키](../../../src/ir/IrRankingModels.cpp#L75)는 노트 수를 포함한다. 그 아래 [앱의 Tachi 드라이버](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L616)가 쓰는 [영속 캐시 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/BokutachiCacheStore.cpp#L194)는 서버·모드·SHA-256만 확인한다. [저장된 ID가 있으면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiDriver.cpp#L826) [노트 수 일치 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiRankingParser.cpp#L323)를 건너뛴 뒤 [요청 측 노트 수로 만점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiRankingParser.cpp#L165)을 계산한다.
- [ir_ranking.cpp](probes/ir_ranking.cpp)에서 실제 드라이버에 고정 응답 대역을 연결했다. 서버 차트가 100노트, 150점일 때 첫 조회는 75.00%였다. 같은 해시의 요청만 200노트로 바꾸니 캐시 사용 시 37.50%로 성공했고, 캐시가 없으면 불일치로 거절했다. 로컬과 원격의 노트 수가 달라진 상황을 합성했다.
- 캐시에도 검증된 노트 수를 기록하고 불일치하거나 구버전이라 모르면 재확인한다. [기존 캐시 재사용 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/tachi_driver_tests.cpp#L1521)에 점수 동기화로 ID를 채운 경우와 앱 재시작 후 다른 노트 수로 조회한 경우를 넣는다.

<a name="i10"></a>

## I10 · P3 · 재현 · 랭킹을 새로 받아도 조회 시각이 대시로 표시된다

[빈 순위표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiDriver.cpp#L504)와 [일반 순위표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiDriver.cpp#L521) 모두 [기본 시각 0](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingModels.h#L70)을 그대로 사용한다. [서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingService.cpp#L297)도 시각을 채우지 않는다. [ir_ranking.cpp](probes/ir_ranking.cpp)의 두 성공 응답 모두 시각 0, [표시 문자열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingModal.cpp#L108)은 `—`였다. [넓은 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingModalView.cpp#L861)에서 [조회 시각 필드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingModalView.cpp#L875)가 노출돼도 정보가 없다. 첫 페이지 성공 시 실제 시각을 넣고 캐시 재사용 시 유지한다. [테스트가 시각을 직접 채우는 경우](../../../tests/ir_ranking_modal_tests.cpp#L78) 외에 실제 드라이버의 빈 결과와 새로고침을 검사한다.

<a name="i11"></a>

## I11 · P3 · 코드 · 순위표 다음 페이지마다 기존 전체의 ID 집합을 다시 만들고 행을 복사한다

[최대 2만 명](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiRankingParser.h#L15)을 [100명씩](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiRankingParser.cpp#L24) 끝까지 읽는 경우 [이전 페이지들의 모든 ID를 매번 집합에 삽입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingService.cpp#L341)하고 [순위표를 통째로 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingService.cpp#L364)한다. 100+200+…+19,900으로, 재검사와 이전 행 복사가 각각 199만 건이다. [잠금을 잡은 동안](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingService.cpp#L276) 처리해 스냅샷 조회도 기다린다. 또 [내 주변 탭](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRankingModal.cpp#L49)은 원본을 복사한 직후 표시할 몇 행으로 덮어쓴다. 페이지별 불변 데이터를 공유하고 세대별로 ID 집합을 유지한다. 주변 탭에는 필요한 범위만 옮긴다. 중복 ID 거절, 이전 스냅샷 불변성, 200페이지 합산 복사량을 확인한다.

<a name="i12"></a>

## I12 · P2 · 재현 · 스킨 선곡 화면은 가져온 원격 최고점을 랭킹의 로컬 기록으로 표시한다

- [메인 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4796)는 [검사 스크립트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/scripts/check_main_menu_ranking_flow.py#L29)가 요구하는 대로 [LR2 규칙이 맞는 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryQueries.cpp#L1760)을 찾는다. [스킨 선곡 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L695)은 통합 최고점 캐시를 읽어 [곡별 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1746)에 [최고점을 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L185)하고 [랭킹을 열 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4068) 출처와 규칙을 확인하지 않고 그대로 [Local PB](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L831)로 쓴다.
- [가져오기 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_score_import_projection_tests.cpp#L86)처럼 원격 기록만 있어도 통합 최고점은 존재한다. [ir_projection.cpp](probes/ir_projection.cpp)에서 원격 기록만 넣은 합성 채보의 두 조회 결과는 통합 190점과 LR2 기록 없음이었다. 두 화면의 조회 함수를 실행한 결과이며 화면 자체는 코드로 확인했다. 선곡 목록 자체의 통합 기록은 유지하고 랭킹 비교용 조회를 두 화면이 공유한다. 원격 단독, 로컬 LR2와 더 높은 타 규칙 기록이 공존하는 경우, LN 모드 전환을 두 진입점에서 비교한다.

<a name="i13"></a>

## I13 · P2 · 재현 · 읽을 수 없는 대기열 한 행이 다른 행의 전송과 설정 목록을 막는다

- [한 번에 최대 64건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L28)을 읽을 때 [어느 한 행의 디코딩에 실패하면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L833) 정상 행도 모두 반환 대상에서 뺀다. [서비스는 1초 후 같은 범위를 다시 읽는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L918). [상태 목록도 같은 이유로 비고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L905), [시작 시 상태 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L396)와 [설정의 삭제 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L455)에도 복구할 행이 나타나지 않는다.
- [ir_service.cpp](probes/ir_service.cpp)에서 임시 DB의 정상 두 건 중 첫 번째 [payload_json](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositorySchema.cpp#L205)을 인위적으로 `{`로 바꾸자 전송 대상과 상태 목록 모두 0건, 드라이버 호출 0회, 정상 행은 계속 대기 중이었다. 저장 손상을 주입한 시험으로 일반 사용 중 손상 발생 빈도는 알 수 없다.
- 손상 행을 전송에서 격리하고 별도 진단과 복구 수단을 제공한다. [드라이버의 개별 반려 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_submission_service_tests.cpp#L1428)보다 앞 단계인 DB 읽기에서 첫 행·중간 행이 손상돼도 정상 행은 한 번씩 처리되는지 검사한다.

<a name="i14"></a>

## I14 · P3 · 재현 · 상태 캐시가 가득 차면 오래된 기록보다 방금 등록한 기록이 먼저 사라질 수 있다

[초기 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L892)는 수정 시각순으로 [1,024개](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.h#L22)를 보관한다. 이후 삽입은 [서비스명과 시도 ID](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L307)로 정렬된 [맵](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L239)의 첫 항목을 지운다. [ir_service.cpp](probes/ir_service.cpp)에서 1,024개를 채운 뒤 정렬상 가장 앞인 ID를 넣고 하나 더 넣었다. 처음 넣은 묶음의 3번은 남았고 직전에 넣은 1번은 DB에만 남았다.

[상태 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1685)가 DB를 재확인하지 않아 [결과 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1681)이 전송 가능한 누락 항목을 [미제출로 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrResultPresentation.cpp#L29)할 수 있다. 실제 DB에서 지워지지는 않는다. 갱신 순번으로 제거 대상을 고르고 화면에 필요한 누락 항목은 비동기로 다시 확인한다. 삽입 순서와 ID 순서가 반대인 경우 재시작 전후 같은 최근 상태를 보여야 한다.

<a name="i15"></a>

## I15 · P3 · 코드 · 설정 화면을 연 채로 제출이 실패하면 실패 수만 갱신되고 재시도는 비활성 상태로 남는다

- 유일한 기록이 전송 중이면 [상태 집계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L1469)에서 별도 항목으로 분류돼 [재시도 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSettingsPresentation.cpp#L169)이 거짓이다. 그때 설정을 열면 [재시도 버튼을 끄고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L444) 삭제 목록에서도 제외한다.
- 전송이 영구 실패로 바뀌면 [프레임마다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L286) [실패 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L591)는 바뀌지만 [다시 그릴 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneIr.cpp#L605)은 기록 동기화 리비전과 대기 시간 전환뿐이다. 다른 이유로 레이아웃이 재생성될 때까지 버튼과 행은 이전 상태다. I07의 삭제 경합을 막아도 남는 문제다.
- 상태 리비전 변화를 감지해 목록과 버튼을 함께 갱신한다. [단일 시점의 버튼 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_settings_presentation_tests.cpp#L73)에 더해 설정 탭을 유지하고 업로드가 실패하거나 성공할 때 카운터·행·버튼이 함께 바뀌는지 확인한다.

<a name="i16"></a>

## I16 · P3 · 코드 · 64건을 한 번 보내기 위해 점수 객체를 4,160번 직렬화한다

같은 모드의 유효한 [64건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiBatchManual.cpp#L396)이 크기 제한 안에 들어가는 경우 [행 추가 때마다 앞의 점수 배열을 복사해 전체 JSON을 다시 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiBatchManual.cpp#L454)한다. [계획 수립](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiDriver.cpp#L575)에서 1+2+…+64개를 직렬화하고 결과에서 행 ID만 사용한다. [실제 제출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/tachi/TachiDriver.cpp#L658)에서 같은 2,080개를 다시 처리한다. 호출 횟수는 코드에서 계산했으며 시간은 측정하지 않았다.

행별 JSON과 구분자·메타데이터의 정확한 바이트 수로 누적 크기를 구하고 마지막에 한 번 합친다. 전송 직전 실제 확보한 행의 유효성 재검사는 유지한다. [기존 묶음 크기 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/tachi_batch_manual_tests.cpp#L179)에 1/32/64건 직렬화 횟수와 한도 전후 1바이트, 다중 바이트 문자열, 혼합 모드의 순서를 추가한다.

<a name="i17"></a>

## I17 · P2 · 재현 · API 키가 없고 대기열을 갱신할 수 없으면 쉬지 않고 같은 작업을 반복한다

- 저장소 읽기가 가능하고 쓸 때만 오류가 나면, [설정 차단 상태로 바꾸는 SQL](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L1058)이 실패해도 [서비스가 결과를 무시하고 현재 시각을 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1041)한다. [작업 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1286)는 대기 없이 같은 행을 다시 읽고 키 조회, 대기열 쓰기, 상태와 건수 갱신을 반복한다.
- [ir_retry.cpp](probes/ir_retry.cpp)에서 임시 DB의 차단 상태 전환만 실패하도록 트리거를 넣었다. 합성 키 조회의 26번째 호출에서 멈춰 보니 대기 함수 진입은 0회였고 행은 계속 대기 중이었다. 오류 주입을 해제하자 차단 상태로 전환됐다. 네트워크는 쓰지 않았다.
- 상태 변경 실패를 검사하고 저장 실패 시 제한된 간격으로 재시도한다. [키 누락 시 수동 전송 의도를 보존하는 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_submission_service_tests.cpp#L1788)에 쓰기 실패를 넣고 대기 전 DB 호출 횟수와 복구 후 차단 상태를 확인한다.

<a name="i18"></a>

## I18 · P2 · 재현 · 전송 직전 일시적인 DB 쓰기 실패 후 다음 작업 예약이 사라진다

- 키가 있고 유효한 묶음에서 [전송 중 상태로 전환하지 못하면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1060) 같은 조회 결과의 다음 행으로 넘어간다. 남은 행이 없으면 [다음 시각을 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L1230)하는데 [현재 시각을 초과하는 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrOutbox.cpp#L863)만 찾는다. 이미 전송할 시각이 된 행은 빠져, 이후 일정이 따로 없다면 [신호가 올 때까지 대기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L458)한다.
- [ir_retry.cpp](probes/ir_retry.cpp)에서 한 건의 전송 중 상태 변경만 실패시켰다. 행은 대기 중이고, 드라이버 호출은 0회, 대기 함수에 전달한 기한은 없었다. 실패 트리거를 없애고 별도로 변경 신호를 주자 1회 전송에 성공했다. I17과 발생 분기 및 결과가 다르다.
- [반려 행 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L974)처럼 저장소 오류에는 재조회 기한을 둔다. 상태 경합과 구별하고 동일 조회에서 같은 묶음을 반복 처리하지 않는다. [전송 후 반영 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_submission_service_tests.cpp#L1572)에 더해 전송 전 1건과 64건의 상태 변경을 실패시킨 뒤 새 기록이나 화면 전환 없이 전송이 재개되는지 확인한다.

<a name="i19"></a>

## I19 · P2 · 재현 · 원격 점수가 그대로여도 동기화 때마다 가져온 점수를 전부 교체하고 요약을 재구축한다

- 비어 있지 않은 원격 미러는 [항상 이전 세대보다 큰 번호](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrRemoteScores.cpp#L535)를 부여하고 [모든 행을 다시 쓴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryIrRemoteScores.cpp#L559). [서비스가 새 번호로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrSubmissionService.cpp#L745) [점수 DB 갱신을 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L1432)한다. [현재 상태 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryIrImport.cpp#L87)은 세대까지 같아야 하므로 이전과 내용이 같아도 [가져온 점수 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryIrImport.cpp#L204), [모든 행 재삽입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryIrImport.cpp#L219), [요약 테이블 재구축](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryIrImport.cpp#L245), [리비전 증가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepositoryIrImport.cpp#L266)가 이어진다.
- [ir_projection.cpp](probes/ir_projection.cpp)에서 내용과 시각까지 동일한 256건의 미러 교체·점수 반영·확정을 3회 실행했다. 2·3회차 모두 추가 0건, 제거 0건이었고 세대와 점수 리비전이 매번 1씩 증가했다. 두 번 모두 256행을 다시 반영했다. 같은 ID에서 다른 필드만 바뀐 상황도 배제한 입력이다.
- 동기화 완료 시각과 실제 내용 변경을 분리한다. 원격 ID뿐 아니라 점수·판정·표시 필드가 모두 같을 때만 쓰기를 생략하고 영수증 대조와 이전 실패 복구는 유지한다. [같은 세대를 두 번 주는 기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_score_import_projection_tests.cpp#L174)에 미러 교체부터 시작하는 연속 동기화와 같은 ID의 점수만 변경한 사례를 추가한다.

<a name="i20"></a>

## I20 · P2 · 재현 · 갱신 실패로 보이지 않는 기록을 전체 선택하고 업로드 준비까지 진행할 수 있다

- [기능 설명](../../features/internet-ranking.md#L38)은 결과가 준비될 때까지 선택과 업로드를 보류한다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_uploads_controller_tests.cpp#L150)대로 [컨트롤러](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsController.cpp#L297)는 읽기 실패 때 직전 목록과 선택을 보존한다. 그러나 [장면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L790)은 [오류가 있으면 목록을 숨기면서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L628) [전체 선택과 업로드의 활성 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L617)에서는 오류를 확인하지 않는다. [시작 시점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L693)에도 이 조건이 빠져 있다.
- [ir_screen.cpp](probes/ir_screen.cpp)는 실제 로딩 작업과 컨트롤러에 합성 자료를 넣고 장면에서 추출한 두 함수를 실행한다. 제출 가능한 상태로 고정하고 행의 그림과 글꼴 처리는 생략했다. 두 행 중 한 건을 고르고 다음 조회가 실패하면 목록 표시 0, 전체 선택 1, 업로드 1이었다. 전체 선택 후 준비 목록에 **두 건**이 들어갔다. 정상적으로 빈 목록을 돌려주면 두 버튼 모두 0이었다. [개별 기록 재검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L714)이나 전송은 실행하지 않았다.
- 이전 선택을 기억하되 목록을 볼 수 없는 동안 선택 확대와 업로드를 함께 막는다. 실패 뒤 성공한 목록에서 실제로 남은 선택만 복원되는지도 확인한다.

<a name="i21"></a>

## I21 · P3 · 재현 · 업로드를 한 번 준비하고 나면 새로 읽은 목록의 누락 안내가 이전 작업 결과에 가려진다

- [준비 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsController.cpp#L412) 때 설정한 상태가 [다음 목록을 교체해도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsController.cpp#L273) 남는다. [목록 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L780)는 새 안내를 보존하지만 [진행 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L611)는 이전 상태를 먼저 사용한다.
- [ir_screen.cpp](probes/ir_screen.cpp)에서 이전 1건을 대기열에 넣었다고 컨트롤러에 알린 후 다른 후보와 누락 1건의 안내를 불러왔다. 새 안내는 로드됐지만 텍스트에 전달된 내용은 `1 queued, 0 failed`였다. 이전 완료 처리를 생략하면 누락 안내가 그대로 전달됐다. 실제 화면 픽셀과 원격 대기열은 사용하지 않았다.
- 이전 작업 요약과 현재 목록의 주의 사항을 별도로 표시하거나 새로고침 완료 때 이전 상태를 정리한다. 취소 뒤 새 안내도 확인한다.


<a name="i22"></a>

## I22 · P3 · 재현 · 여러 쪽의 제외 건수와 목록 상한 안내가 첫 번째 누락 안내 하나로 줄어든다

- [저장소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryModernResults.cpp#L3390)는 각 페이지에서 빠진 행 수를 반환한다. [읽기 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrCandidateLoadTask.cpp#L27)은 첫 안내만 담고 페이지별 `omittedRows`를 누적하지 않는다. 앞의 안내가 있으면 [표시 가능한 후보 수에 도달해도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrCandidateLoadTask.cpp#L37) 그 사실을 추가하지 않는다. I21과 달리 화면에 전달되기 전부터 정보가 빠진다.
- [ir_screen.cpp](probes/ir_screen.cpp)에서 실제 읽기 작업에 페이지당 32개 자료를 제공했다. 64건에서 첫 쪽 1건, 둘째 쪽 2건을 제외하자 61건을 전달하고 누락 안내는 1건이었다. 16,416건 대조군에서는 [16,384건 한도](../../../src/ir/IrUploadCandidates.h#L16) 안내가 나왔지만 똑같이 세 건을 제외하면 16,384건을 전달하면서 1건 누락 안내만 나왔다.
- 누적 제외 수와 목록 잘림 여부를 별도로 전달한다. 진단 문자열의 존재로 어느 한쪽을 생략하지 않는다.

<a name="i23"></a>

## I23 · P3 · 측정 · 전송 준비 진행률만 바뀌어도 화면이 선택 ID 전체를 매번 비교한다

- [처리 건별 진행률](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsController.cpp#L163)은 [최신 값으로 합쳐지고](../../../src/scene/IrUploadPreparationTask.cpp#L28) 화면이 [갱신을 받을 때마다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L688) [선택 집합을 다시 전달한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/IrUploadsScene.cpp#L626). 이때 [목록](../../../src/view/IrUploadCandidateListView.cpp#L309)은 선택이 바뀌지 않아도 두 집합 전체가 같은지 확인한다.
- [ir_screen.cpp](probes/ir_screen.cpp)에서 모든 행을 고르고 목록에 한 번 반영한 뒤, 동일한 집합을 128회 다시 전달했다. 32·1,024·4,096·16,384건에서 각각 56·2,582·10,697·43,871µs가 들었다. 목록 행을 그리거나 준비 작업을 실행하지 않고 동일 집합을 비교하는 부분만 쟀다. 개별 진행률 모두가 화면 호출로 이어진다고 가정하지 않았다.
- 선택 내용이 바뀐 시점에만 목록으로 전달한다. 진행률만 바꾸는 동안 선택 상태가 유지되고 끝난 뒤 실패한 행의 재선택이 반영돼야 한다.


## 확인했지만 집계에서 제외한 항목

- [동일한 로컬 시도 여러 건에 한 원격 ID를 연결하는 동작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/ir_score_reconciliation_tests.cpp#L376)과 [동점 때문에 다음 페이지로 진행할 수 없을 때 거절하는 동작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/tachi_driver_tests.cpp#L1506)은 테스트에 명시돼 있다.
- Light Assist Easy와 Assist Easy가 외부 기록에서 구분되는지는 실제 제출 경로까지 확인되지 않았다. [보조 옵션이나 재생 변경으로 받는 등급](../../../src/scene/play/GameplayGaugeTypes.h#L146)은 [제출 적격성 검사](../../../src/ir/tachi/TachiEligibility.cpp#L172)에서 거절된다. 또한 [원격 점수 파서](../../../src/ir/tachi/TachiUserScoreParser.cpp#L276)는 두 해시를 모두 요구하므로 해시 하나만 있는 원격 입력은 이 경로의 결함으로 세지 않았다.
