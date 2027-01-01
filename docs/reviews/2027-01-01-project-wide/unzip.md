# 압축 풀기와 중단 후 복구

[보관 파일과 저장 공간 검토](archive.md)에서 다룬 항목은 제외했다. 곡 선택 화면과 기본 메뉴가 사용하는 압축 풀기 작업, 진행 창, 라이브러리 복구 경로를 대조했다.

[공통 실행기](probes/run.py)에서 `unzip_flow`를 실행했다. [독립 재현 코드](probes/unzip_flow.cpp)는 기존 작업 테스트처럼 작은 합성 ZIP을 솔리드 압축 파일로 등록하고, 임시 SQLite DB와 bgfx Noop을 사용한다. 모바일 기기나 실제 화면에 그린 픽셀은 확인하지 않았다.

<a name="z01"></a>

## Z01 · P2 · 측정 · 일괄 압축 풀기의 마지막 색인에서 복구 기록을 폴더 수만큼 전부 다시 읽는다

- [일괄 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L355)은 출력 폴더마다 복구 기록을 하나씩 남기고 [모든 폴더의 색인이 끝난 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L456)에야 지운다. [재시작 복구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ArchiveUnzipRecovery.cpp#L168)도 같은 순서다.
- [스캐너](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1636)는 루트 폴더마다 [미완료 출력의 하위 경로인지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L109) 확인하며 [복구 테이블 전체를 경로 객체로 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1177)한다. 완료한 폴더 N개와 그에 해당하는 기록 N개면 이 단계에서 N²행을 읽는다. 각 상위 폴더에 대해서도 모든 기록과 경로 일치 여부를 비교한다. 이때 [일괄 색인은 취소할 수 없다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L264).
- [일괄 작업 실험](probes/unzip_flow.cpp#L75)에서 ZIP 4/8/16개를 각각 한 번에 풀었다. SQLite 추적으로 확인한 복구 목록 조회는 각각 4/8/16회, 반환된 합계는 16/64/256행이었다.
- 작업 잠금을 보유한 색인 구간에서는 복구 목록을 한 번 불러오고 정규화한 후보 경로와 파일 식별 정보로 대조한다. 같은 파일을 가리키는 별칭과 미완료 폴더의 채보가 계속 제외되는지 확인하면서, 폴더 수를 두 배로 늘렸을 때 조회 행 수도 두 배 이내인지 검사한다.

<a name="z02"></a>

## Z02 · P3 · 재현 · 단일 압축 풀기 진행률이 100%에서 98%로 내려간다

- [일반 추출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L11202)과 [기존 폴더 재사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L11025) 모두 100%를 보낸다. [단일 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L524)은 이를 그대로 전달한 뒤 새 DB 세션을 열고 [라이브러리 갱신부터 98%](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L558)를 다시 보낸다. 이 단계에서도 취소되거나 실패할 수 있다.
- [두 번 연속 실행](probes/unzip_flow.cpp#L94)했을 때 첫 실행은 `Unzip complete 1 → Refreshing library 0.98`, 재사용은 `Using existing unzipped folder 1 → Refreshing library 0.98` 순이었다. 수치는 진행 콜백에서 기록했다.
- [진행 창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L261)은 프레임마다 최신 값만 표시한다. 두 진행 보고 사이에 화면이 갱신되면 완료를 표시한 다음 막대가 줄어든다. [일괄 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L336)처럼 추출 단계의 비율을 제한하고 색인 성공 후 100%를 표시한다. 최초·재사용의 진행률이 모두 단조 증가하며 취소 전 100%를 보내지 않는지 검사한다.

<a name="z03"></a>

## Z03 · P3 · 재현 · 종료된 단일 작업에도 ‘압축 파일 처리 중’이 남는다

- [결과 반영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L287)이 합계 없이 [진행 중 안내를 설정하는 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L444)를 호출한다. 그 뒤 원본 삭제를 제안하거나 일괄 결과일 때만 설명을 바꾼다. 단일 작업의 취소·실패·기존 폴더 재사용에서는 닫기 버튼이 나와도 [처리 중 문구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L599)가 남는다. [원본 삭제 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L300)도 마찬가지다.
- [실제 진행 창의 텍스트](probes/unzip_flow.cpp#L134)를 읽었다. 이미 풀린 ZIP을 재사용했을 때 작업이 종료된 상태에서 제목은 `Unzip Complete`, 비율은 `100%`, 상세는 `Working on archive`로 함께 남았다.
- 종료 상태에서는 진행 설명을 지우거나 원본 보존·삭제 결과만 표시한다. 각 경우 실제 창에서 작업 종료 후 진행 중 문구가 남지 않는지 검사한다.

<a name="z04"></a>

## Z04 · P2 · 재현 · 취소 직후 재시도하면 복구가 끝난 뒤 같은 압축 파일이 두 폴더에 풀린다

- [단일 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L522)을 중간에 취소하고 복구가 실행되기 전에 같은 작업을 다시 시작한다. 미완료 폴더가 남아 있어 두 번째 시도는 다음 번호의 폴더에 성공한다. 이후 [라이브러리 복구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L239)가 [미완료 폴더만 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ArchiveUnzipRecovery.cpp#L135)한다. 다음에 원본을 유지하면서 또 풀면 [후보 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L11013)가 빈 첫 번째 이름에서 끝나고 바로 뒤의 완료 폴더를 찾지 않는다.
- [실험](probes/unzip_flow.cpp#L158)에서는 16개 채보를 풀던 중 취소한 폴더가 `retry`, 즉시 재시도한 폴더가 `retry 2`였다. 복구 함수를 실행한 다음 다시 풀자 기존 폴더 재사용값은 거짓이었고 `retry`가 다시 생겼다. DB의 채보 행은 16개에서 32개로 늘었다. 이 수치는 경로별 행 수이며 선곡 목록의 표시 수는 확인하지 않았다.
- 첫 번째 빈 후보를 기억하되 동일 원본의 완료 폴더가 더 있는지 확인한 뒤 새로 쓸 경로를 결정한다. [기존 취소 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/archive_unzip_operation_tests.cpp#L505)는 복구 후 재시도한다. 순서를 바꾼 경우도 추가하고 원본 삭제를 요청해 의도적으로 새로 푸는 경우와 구별한다.

<a name="z05"></a>

## Z05 · P2 · 재현 · 기존에 풀어 둔 폴더에서 옮긴 채보를 압축 풀기 결과가 계속 가리킨다

- 압축을 푼 후 그 안의 채보만 다른 폴더로 옮기고 전체 스캔 전에 같은 파일을 다시 연다. [완료 표시가 일치하면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L11018) 폴더를 재사용한다. [후속 색인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L562)은 [새 항목 추가 전용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L448)이라 [기존 채보 정보를 읽어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L539) [사라진 경로를 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1409)하지 않는다. [그 폴더의 첫 DB 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L586)을 찾아 [기본 메뉴 자동 선택 대상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L6330)으로 돌려준다.
- [유일한 채보를 옮긴 실험](probes/unzip_flow.cpp#L151)에서 성공과 재사용 값은 모두 참이고, 해당 폴더에 채보가 없는데 DB에는 1행이 남았다. 반환된 `chartPath`는 더 이상 존재하지 않는 `0.bms`였다. 메뉴 선택 동작은 코드로만 확인했다. [기존 재사용 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/archive_unzip_operation_tests.cpp#L828)는 미디어만 제거하고 채보는 유지한다.
- 재사용할 때 해당 폴더 안에서만 현재 파일과 기존 행을 대조한다. 접근할 수 없는 폴더는 누락으로 단정하지 않는다. 채보를 전부 또는 일부만 옮긴 경우에 자동 선택 결과가 비어 있거나 실제로 남은 채보인지 확인한다.

<a name="z06"></a>

## Z06 · P3 · 측정 · 스킨 선곡에서 압축 풀기 창을 닫아도 매번 상위 뷰까지 다시 배치한다

- [창을 처음 만든 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2381) [선곡 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3524)마다 창이 숨겨져 있어도 `resize`를 호출한다. [패널 배치 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L333)은 크기가 그대로여도 [최상위 뷰를 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L983)하고 [자식 뷰까지 순회](../../../src/view/View.cpp#L904)하게 한다.
- [창을 숨긴 뒤](probes/unzip_flow.cpp#L144) 같은 크기로 갱신 100회에 부모의 `onLayout`을 100회 호출했다. 실제 스킨 전체의 프레임 시간은 측정하지 않았다. 이 경로는 [U10의 기록 창](results.md#u10)과 별도라 기록 창을 열지 않아도 발생한다.
- 숨김 중에는 크기 갱신을 건너뛰고 표시할 때나 화면·안전 영역·버튼 구성이 바뀔 때만 배치한다. 작업 결과를 받는 `update`는 계속 실행하고 숨긴 뒤의 반복 배치 횟수와 회전 후 다시 열 때의 배치를 확인한다.

<a name="z07"></a>

## Z07 · P3 · 재현 · 창 너비가 바뀌면 진행 막대가 테두리보다 길어진다

- [진행률 보고 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L438) 채울 너비를 절댓값으로 계산한다. [화면의 너비 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L328)은 바깥 막대만 조정한다. 다음 보고 전까지 이전 크기가 남고, 완료 결과를 보고 있을 때는 새 보고가 오지 않는다.
- [실제 창의 레이아웃](probes/unzip_flow.cpp#L137)에서 100% 상태로 너비를 1,920에서 480으로 줄였다. 바깥 막대는 654에서 410으로 줄었지만 안쪽 채움 너비는 계속 650이었다. 수치는 논리 좌표다. [기존 크기 변경 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/archive_unzip_modal_tests.cpp#L136)는 막대가 숨겨진 선택 단계만 확인한다.
- 마지막 비율을 저장해 크기 변경 시에도 적용한다. 진행 중과 완료 후에 가로·세로 전환을 양방향으로 수행하고 채운 너비와 숫자로 표시한 비율이 일치하는지 확인한다.

<a name="z08"></a>

## Z08 · P3 · 측정 · 바뀌지 않은 완료 폴더를 재사용해도 채보를 전부 다시 쓰고 라이브러리 버전을 올린다

- [재사용 성공 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L562)에도 추가 전용 색인을 실행한다. [기존 레코드를 불러오지 않아](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L534) [다시 파싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1386)하고 [채보 행을 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1292)한다. [같은 경로의 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartScanStore.cpp#L207)에 값이 달라졌을 때만 쓰는 조건이 없고, [변경 건수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartScanStore.cpp#L675)에 포함된다.
- [변경 없이 재사용한 실험](probes/unzip_flow.cpp#L121)에서 채보 1개에 쓰기 1회, 라이브러리 버전 증가 1회, 변경 알림 1회를 확인했다. 작업의 `libraryChanged`도 참이었다. [진행 창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L308)은 이 값과 무관하게 단일 성공에 새로고침을 요청하기도 한다.
- 외부 수정 확인은 유지하되 비교 결과가 같은 행은 갱신하지 않는다. [기본 메뉴의 선택 이동](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4500)은 데이터 변경 알림과 구별한다. 폴더를 그대로 재사용하거나 채보 1개만 수정해 다시 열었을 때 쓰기 건수가 각각 0과 1인지 확인한다.

<a name="z09"></a>

## Z09 · P2 · 측정 · 미완료 폴더를 복구할 때 한 폴더 전체를 지울 때까지 일시 정지 요청을 확인하지 않는다

- [라이브러리 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L244)은 복구에 정지 확인 함수를 넘긴다. [기록 단위 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ArchiveUnzipRecovery.cpp#L80)을 한 뒤 [정리 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ArchiveUnzipRecovery.cpp#L21)는 정지 인자를 받지 않고 하위 디렉터리를 통째로 재귀 삭제한다. 한 건의 복구라도 파일 수가 많으면 삭제가 끝날 때까지 작업 잠금을 계속 보유한다.
- [취소한 작업의 임시 폴더](probes/unzip_flow.cpp#L176)에서 확인 함수가 호출될 때 남은 항목 수를 기록했다. 한 실행에서 표시 파일·하위 폴더 포함 18, 18, 0, 0개 순이었다. 취소 시점에 따라 첫 개수는 달라질 수 있다. 실제 기기에서 정지까지 걸린 시간은 재지 않았다.
- 삭제를 일정한 개수로 나눠 정지를 확인한다. 도중에 멈추면 미완료 표시와 복구 기록을 유지하고 다음 실행에서 남은 파일만 정리하는지 확인한다.

## 추가 확인과 제외

- [일괄 추출 취소 후 이미 풀린 폴더의 색인을 계속하는 동작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L438)은 [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/archive_unzip_operation_tests.cpp#L1683)와 [창 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipModal.cpp#L391)에 명시돼 있다. 취소 자체가 작동하지 않는다고 판단하지 않았다.
- [원본 삭제를 요청한 일괄 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ArchiveUnzipOperation.cpp#L352)은 기존 완료 폴더를 믿고 원본을 지우지 않도록 항상 새로 푼다. [재사용 폴더의 원본을 지우지 않는 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/archive_unzip_operation_tests.cpp#L850)와 일치하며 Z04에서 제외했다.
- [최종 정리 실패 시 삭제 건수와 실패 건수가 동시에 증가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/archive_unzip_operation_tests.cpp#L1728)할 수 있다. [문구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L536)가 삭제와 새로고침 실패를 함께 세므로 별도 집계 오류로 보지 않았다.
