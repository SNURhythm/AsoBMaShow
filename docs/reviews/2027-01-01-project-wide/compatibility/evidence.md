# 과거 기록이 남는지 확인한 실험

[판단 요약](README.md) · [항목별 색인](INDEX.md) · [도입 순서](rollout.md) · [실험 출력](probes/observations.md)

이 문서의 ‘현행’은 수정 전 앱을 가리킨다. [수정 후 같은 단곡 11건](../implementation/README.md#과거-단곡-기록-11건)은 모두 관전할 수 있었다. 구형 DB의 원시 테이블을 남기고 재개방한 결과는 [통합 검증 기록](../implementation/integration.md)에 있다.

**점수가 남는 것, 상세 결과를 여는 것, 리플레이를 재생하는 것은 별개의 조건이다.** 현행 경로에 넣은 과거 단곡 11건은 저장한 점수 그대로 요약할 수 있었다. 9건은 상세 결과를 열 수 있었고 10건은 관전 데이터를 준비할 수 있었다. BRD 파일만 빼면 같은 11건의 요약과 9건의 상세 결과가 남고 관전은 전부 불가능했다. [시험용 PMS 판독기](#pms)를 함께 쓰면 이 자료에서 관전 준비는 11건, 상세 결과는 10건으로 늘었다. BRD가 없을 때는 상세 결과만 10건으로 늘었다.

- [현행 경로와 과거 판정 비교](#historical)
- [현재 파서로 10키 PMS를 다시 연 방법](#pms)
- [채보와 리플레이 파일 없이 DB에서 확인한 정보](#facts-only)
- [버전 번호만 바꿨을 때](#versions)
- [구형 DB를 백업하고 사본만 이관했을 때](#legacy)
- [수정 전 코스 기록을 두 번 연 결과](#courses)
- [DP FLIP 재시도와 BRD 저장](#flip)
- [같은 입력에서 갈라지는 결과](#timing)
- [옛 장시간 HCN 리플레이 다시 열기](#hcn)
- [첫 박의 BPM과 보조 램프](#guide)
- [구형 이벤트와 중복처럼 보이는 시도](#tracks)
- [과거 배포본의 스키마로 진행한 이관 검사](#release)
- [실행 환경과 재현](#commands)

<a name="historical"></a>

## 1. 현행 경로에서 실제로 열리는 범위

[보관된 합성 자료](../../../../tests/fixtures/historical_replays/README.md#L3)는 과거 앱 코드로 자동 연주를 생성해 둔 시험용 데이터다. 실제 이용자의 지난 플레이나 무작위 표본이 아니다. 따라서 11건 중의 비율을 이용자 전체의 손실률로 볼 수 없다. 단곡은 모두 LR2 규칙 4를 기록하고 있다.

[현행 실험](probes/historical.cpp)은 사례마다 별도 임시 프로필을 만들었다. 보관된 시도 ID가 서로 같기 때문이다. 매니페스트와 파일을 확인한 뒤 기존 BRD를 그대로 설치하고 저장 당시의 결과를 `StageModernChartResult`로 등록했다. 같은 결과를 세 경로에 넘겼다.

1. [기록 요약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordSummary.cpp#L397)에서 저장 EX와 최대 EX를 확인했다. 이 실험은 결과 한 건을 목록 표시용 자료로 만드는 단계까지 확인한다. 정렬·페이지 조회나 선곡 최고점 표시는 별개다.
2. [상세 결과 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartRecordActions.cpp#L24)에서 현재 채보와 당시 설정을 대조하고 불러온 결과의 지문을 검사했다.
3. [런타임 관전 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayConsumer.cpp#L89)에서 채보를 준비하고 BRD를 재판정했다. 실제 화면 재생과 녹화는 실행하지 않았다.

| 자료 | 저장 EX / 최대 | 현행 재판정 EX | 관전 준비 | 상세 결과 | 주된 차이 |
| --- | ---: | ---: | --- | --- | --- |
| `ordinary` | 6/6 | 6 | 일치 | 6 | 기본 단타 |
| `fractional_stop` | 10/10 | 10 | 일치 | 10 | 소수 시각과 STOP |
| `long_notes` | 4/4 | 4 | 일치 | 4 | 롱노트 |
| `lnobj` | 4/4 | 4 | 일치 | 4 | LNOBJ |
| `random_1` | 6/6 | 6 | 일치 | 6 | 첫 번째 난수 선택 |
| `random_2` | 2/2 | 2 | 일치 | 2 | 두 번째 난수 선택 |
| `pms_path` | 8/8 | 8 | 일치 | 8 | 경로를 전달한 9키 |
| `pms_buffered` | 8/8 | 4¹ | 차단 | 차단 | 같은 바이트가 10키에서 9키로 바뀜 |
| `orphan` | 0/2 | 2 | 차이 표시 | 0 | 원래 EX 0을 유지 |
| `detached_head` | 2/2 | 2 | 차이 표시 | 차단 | 노트 1→2, 최대 EX 2→4 |
| `detached_tail` | 2/4 | 4 | 차이 표시 | 2 | 원래 EX 2를 유지 |

¹ `pms_buffered`의 4는 하위 [재판정기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L177)에 직접 전달했을 때의 진단값이다. 실제 관전 준비는 키 수가 바뀐 시점에 거부했다. **파일의 SHA-256이나 최종 EX 중 하나가 같다고 해서 같은 플레이로 간주할 수 없다.**

이후 임시 프로필에 설치한 BRD만 옮겨 같은 절차를 반복하고 원위치에 돌려놓았다. 11건 모두 파일 없음 상태가 됐고 상세 결과에서 같은 패턴 재시도 자료가 생기지 않았다. 최종 DB 레코드의 동일성, 저장 지문, 원래 BRD와 다시 읽은 바이트가 일치했다. 사용자 삭제 표시는 이 실험에 포함하지 않았다.

### 문서와 런타임의 차이

[기존 자료의 해설](../../../../tests/fixtures/historical_replays/README.md#L106)은 결과가 다르면 거부한다고 적고, [시험의 `savedPlaybackReady`](../../../../tests/historical_replay_compatibility.cpp#L341)는 `matched()`를 요구한다. 이 값은 원래 결과까지 일치하는지 볼 때 유용하다. 앱의 실제 관전 가능 여부를 알려면 아래 판단도 거쳐야 한다.

- [`playable()`](../../../../src/replay/ReplayPlaybackMaterializer.h#L54)은 재생 데이터가 있는 `Matched`와 `ResultMismatch`를 모두 허용한다. [단곡 소비기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayConsumer.cpp#L99)는 노트를 식별할 수 있어야 한다. 차이가 있는 경우 `staleResult`를 전달하고 [결과 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L654)에 표시한다. [코스도 비슷한 정책](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L456)을 쓰며 [스테이지의 내부 게이지 불일치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L385)는 거부한다.
- [분리된 끝점에 대한 이벤트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L549)는 레인과 시각만으로 가리킬 수 없는 경우가 있다. 이번 `detached_*` 두 파일은 모두 `consumerIdentityCompatible=1`이었다. 모든 분리된 노트가 허용된다는 뜻은 아니다.
- [상세 결과의 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ModernResultRecallBuilder.cpp#L87)은 난수·총 노트 수·LN 등을 검사한다. [별도의 신원 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ModernResultRecallBuilder.cpp#L258)는 저장 키 수와 해시를 대조한다. 이 때문에 관전할 수 있는 `detached_head`의 상세 결과는 열리지 않았다. 상세 재구성이 불가능하면 저장 정보만 읽는 화면을 추가할 수 있다.

<a name="pms"></a>

### 현행 파서만으로 막힌 PMS 한 건을 여는 방법

같은 `mapping.pms`를 과거에 경로로 읽어 9키로 저장한 시도와, 파일명 없이 바이트로 읽어 10키로 저장한 시도가 있다. 현행 [파서의 두 입력 방식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L3883)은 여전히 남아 있다. [시험용 판독기](probes/historical.cpp#L18)에서는 LR2 4의 이 두 사례를 대상으로 같은 채보 바이트와 같은 난수 설정을 썼다. 먼저 파일명을 포함해 읽었다. 저장한 키 수가 10이고 지금 9로 읽힌 경우에만 파일명을 넘기지 않고 다시 읽었다. 원래 경로는 그 뒤에 붙였다. EX가 맞는 쪽을 고르지 않았다.

| 보관 자료 | 현행 관전 준비 | 시험용 관전 준비 | 시험용 상세 결과, BRD 있음 / 없음 |
| --- | --- | --- | --- |
| `pms_path` | 9키, EX 8 | 9키, EX 8 | EX 8 / EX 8 |
| `pms_buffered` | 키 수 불일치로 중단 | 10키, EX 8 | EX 8 / EX 8 |

- [현행 소비자에 채보 준비 함수를 연결](probes/historical.cpp#L66)했다. 보관된 결과와 첨부를 대조하고 채보의 해시·키 수·LN과 노트 식별을 검사하는 절차는 유지했다. 10키의 첫 동시 입력 레인은 0·9·12로 돌아왔고 9키는 0·5·8을 유지했다. 두 시도 모두 결과 지문과 노트·고스트 진행·키음 시각이 저장 당시와 일치했다.
- **이벤트는 마지막 한 건에서 차이가 났다.** [대조 코드](probes/historical.cpp#L108)에서 두 시도 모두 과거 9개 중 앞의 8개가 현행 8개와 일치했다. 과거에는 마지막 롱노트가 끝난 4,375,633µs에 노트와 판정이 없는 해제 이벤트가 하나 더 있었다. 두 BRD 모두 실제 입력 전환은 8개다. 빠진 행을 물리 입력으로 추가하지 않는다. 원래 이벤트까지 대조하려면 아래의 당시 판정기를 사용한다.
- [첨부를 치운 후의 검사](probes/historical.cpp#L213)는 DB에서 결과를 다시 읽었다. [저장된 출처 정보에서 난수 설정을 복원](probes/historical.cpp#L43)하고 같은 방식으로 채보를 읽자 두 건 모두 BRD 없이 상세를 열 수 있었다. **관전 준비는 두 건 모두 파일 없음으로 중단**됐다. 같은 이름에 줄바꿈만 하나 더한 다른 파일로 바꾸면 두 시도 모두 관전과 입력 없는 상세 열기가 거부됐다. 원래 결과와 BRD는 변하지 않았다.

이 두 합성 사례는 현행 파서의 입력 방식만 선택해 해결했다. 다른 PMS에 적용하려면 당시 해석을 별도로 확인해야 한다. 기존 경로로 열리던 10건에 이 한 건을 더하면 단곡 11건의 관전 데이터를 모두 준비할 수 있다. `detached_head`의 상세 결과는 여전히 별도 해석이 필요하다. 앱에 이 기능을 추가하거나 실제 관전 화면을 확인한 것은 아니다.

<a name="facts-only"></a>

### 채보와 BRD를 모두 열 수 없을 때

[검사 코드](probes/historical.cpp#L217)에서 임시 프로필의 BRD를 치운 상태로 DB 연결을 닫고 다시 열었다. 상세 조회에는 존재하지 않는 채보 경로를 넘겼다. 원본 채보를 지우지 않았다. 같은 DB에 두 번째 쓰기 연결을 여는 방식은 [저장소의 동시 쓰기 제한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepository.cpp#L278)에 걸리므로 [기존 세션을 종료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepository.cpp#L243)하고 정상적으로 다시 열었다.

| 같은 단곡 11건을 여는 조건 | 저장된 결과 필드 대조 | 채보를 사용하는 상세 조회 | 관전 준비 |
| --- | ---: | ---: | ---: |
| 현행, 두 파일 있음 | 요약 11건 | 9건 | 10건 |
| 현행과 PMS 시험 경로, 두 파일 있음 | 요약 11건 | 10건 | 11건 |
| 현행과 PMS 시험 경로, BRD만 없음 | 요약 11건 | 10건 | 0건 |
| BRD가 없고 선택한 채보 경로도 없음 | DB에서 11건 확인 | 0건 | 0건 |

채보가 없어도 [목록 자료의 `modern` 필드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordSummary.cpp#L424)에서 DB에 저장된 결과를 읽을 수 있다. 11건 모두 시도 ID·시각, 채보 식별자와 제목, 키 수·LN 모드, EX·최대 EX·콤보·판정 수·램프, 빠름·느림, 종료 게이지·종류·이력과 결과 지문을 [보관된 값과 대조](probes/historical.cpp#L236)해 일치를 확인했다. 게이지 표본은 총 27개였다. `orphan`은 원래부터 빈 배열이었다. 관전, 같은 배치 재시도, 고스트 대결, 연습 고스트와 영상 내보내기는 모두 비활성 상태였다.

**제안**은 채보를 사용하는 상세 조회가 막힐 때 ‘저장 당시 결과 보기’를 제공하는 것이다. 예를 들어 `detached_head`는 현재 채보의 최대 EX가 4로 바뀌었다. 저장한 결과에서는 당시의 **EX 2/2**와 판정 수를 그대로 보여 줄 수 있다. 항목이 없으면 값이 없다고 표시한다. 노트 위치, 입력, 게이지 표본을 채워 넣지 않는다. 위 검사는 UI에 넘길 수 있는 데이터까지 확인했다. 이 11건은 상세 결과가 남아 있는 현대식 단곡 기록이다. [요약만 남은 더 오래된 DB](#legacy)에는 그 요약에 실제로 남은 필드만 적용한다.

### 당시 규칙으로 재생해 본 결과

[별도 실행기](probes/original_engine.py)는 [고정된 소스 목록과 파서 해시](../../../../tests/capture_historical_replays.py)를 사용했다. 커밋 `68382de1627f321aa8a56c7a961d75b4f7b974b7`의 `src`만 로컬 Git에서 임시 디렉터리로 내보내 당시 파서·판정·코덱을 빌드했다. [시험 진입점](probes/original_engine.cc)은 과거 파서의 버퍼 API를 선택하며 캡처를 다시 실행하지 않는다. 보관된 BRD, 입력, 난수 선택, 종료 시각, 결과를 읽고 시작과 종료 때 자료의 해시를 확인했다.

- 단곡 11건 전부에서 저장 결과와 재판정의 일치, 결과 지문, 변환된 이벤트 열, 채보·고스트·키음 관찰값이 일치했다. `pms_buffered`는 당시와 같은 10키와 EX 8이었다. 나머지 차이 3건도 당시 EX와 노트 수로 돌아왔다.
- 별도 코스 1개의 두 스테이지도 같은 검사를 통과했다. BRD의 입력 순서와 휴식 1초·0초를 대조하고 게이지와 콤보를 넘겨 스테이지 EX 6과 10, 종료 콤보 3과 8을 확인했다. 옛 코스 전체를 현행 프로필에 등록해 UI까지 검증한 것은 아니다.

**이 자료에 한해서는 당시 해석을 다시 선택하면 결과를 복원할 수 있었다.** 실제 배포에는 필요한 과거 파싱·판정 동작만 유지하고 해당 자료로 동등성을 시험하는 방식을 권한다. 파서 버전이 없는 파일의 당시 구현을 알아내는 문제는 남는다. 점수가 맞을 때까지 여러 구현을 시도하거나 임의의 옛 실행 파일을 불러오는 기능은 제안하지 않는다.

<a name="versions"></a>

## 2. 규칙 번호만 올려도 보이던 기록이 사라질 수 있다

[버전 실험](probes/version_edges.py)은 소스 사본에서 [LR2의 현재 버전 5](../../../../src/scene/play/GameplayRuleset.h#L14)를 6으로, [Beatoraja 4](../../../../src/scene/play/GameplayRuleset.h#L74)를 5로만 바꿨다. 이 번호들은 가정이다. 실제 규칙 업그레이드나 DB 수정은 하지 않았다. 현재 모델 문자열을 유지한 채 2~6을 대입했고, 코드에서 발췌해 컴파일한 판별 함수와 실제로 생성한 [최고점·램프 후보 SQL](../../../../src/repositories/ScoreCacheQueries.h#L165)을 메모리 SQLite에서 실행했다.

| 측정한 범위 | 현행판 | 번호만 올린 경우 | 사라지는 세대 |
| --- | --- | --- | --- |
| [재판정 가능한 LR2 모델](../../../../src/replay/ReplaySetup.cpp#L74) | 3, 4, 5 | 3, 4, 6 | 5 |
| 재판정 가능한 Beatoraja 모델 | 2, 3, 4 | 2, 3, 5 | 4 |
| LR2 최고 EX·램프 후보 | 4, 5 | 6 | 4, 5 |
| Beatoraja 최고 EX·램프 후보 | 3, 4 | 5 | 3, 4 |
| [Tachi의 LR2 버전 조건만](../../../../src/ir/tachi/TachiEligibility.h#L16) | 4, 5 | 4, 6 | 5 |

- [최고 기록의 예외는 4↔5와 3↔4로 고정](../../../../src/ScoreRulesetCompatibility.h#L9)돼 있다. 이 쌍을 새 버전으로 한 칸씩 밀어도 가장 오래된 기록이 다시 빠진다. SQL에서 제외된 행 자체는 DB에 남는다. 이 실험은 후보 포함 여부를 봤고, 전체 캐시 재구축이나 모든 화면을 실행하지는 않았다.
- 확인한 정상 연주 조건에서 `Verified`는 최고 EX와 램프 후보였다. `Modified`의 Light Assist Easy는 EX에서 제외되고 램프에는 참여했다. 옛 150과 50은 같았다. 규칙 세대와 난도 보조의 의미를 함께 유지해야 한다.
- Tachi의 버전 조건만 통과했다고 제출할 수 있는 것은 아니다. [제출 자격 검사](../../../../src/ir/tachi/TachiEligibility.cpp#L105)와 [기록 화면의 구세대 표시 예외](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordSummary.cpp#L404)도 별개다. 실험에서 계정, 제출 스냅샷, 서버는 사용하지 않았다.

**실제로 대조한 대안**은 기존에 읽던 모델 조합을 그대로 등록하고, 이전 최고 기록 보기와 새 규칙 보기를 나누는 것이다. 실험의 `separate` 행에서 모든 기존 재판정 대상이 읽기 대상으로 남았고, 이전 보기의 EX·램프 포함 여부가 실험 전 값과 일치했다. 이 부분은 선택 정책의 모형이다. 새 판정기 구현이나 서로 다른 규칙 간 실력 비교가 검증된 것은 아니다. 판정 의미가 바뀌지 않는 표시 오류는 규칙 세대를 그대로 둔다.

<a name="legacy"></a>

## 3. 구형 DB는 처음 열기 전에 사본을 확보해야 한다

[이관 실험](probes/legacy_copy.cpp)은 [기존 이관 시험](../../../../tests/replay_legacy_migration_tests.cpp)의 v2·v13 합성 DB를 각각 만들었다. 원본 연결에 WAL을 켜고 자동 체크포인트를 끈 후 제목을 변경해 커밋했다. 이 연결을 유지한 채 읽기 전용 연결과 `sqlite3_backup`으로 보존본을 만들고, 보존본에서 다시 후보 사본을 만들었다. 후보에서만 `EnsureSchema()`를 두 번 실행했다. 작업 중인 DB 파일 하나를 그대로 복사하지 않았다.

| 점검 항목 | v2에서 시작 | v13에서 시작 |
| --- | ---: | ---: |
| 원본·보존본의 구형 테이블 수¹ | 각각 6 | 각각 6 |
| 이관 전 이벤트 / 터치 / 커버 / 스테이지 연결 행 | 1 / 1 / 1 / 1 | 0 / 0 / 0 / 0 |
| 이관 후 후보 버전과 구형 테이블 수 | v21, 0개 | v21, 0개 |
| 이관 후 단곡 / 코스 요약 | 2 / 1 | 2 / 1 |
| 단곡 중 부분 요약 | 2 | 0 |
| 단곡 ID 11의 이관 전후 EX | 1234 유지 | 1111 유지 |

¹ 단곡·코스 원시 테이블, 이벤트, 터치, 레인 커버, 코스 단계 연결을 셌다. v13 시험에는 상세 행이 비어 있었다. v13에서 실제 입력이 복구됐다고 해석하면 안 된다.

두 후보에서 첫 이관과 재개방 결과가 같았다. WAL에 커밋된 제목과 단곡 EX가 남았고 무결성·외래 키 검사도 통과했다. 원본과 보존본의 버전과 구형 테이블은 그대로였다. [현행 v14 미만 이관](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L587)은 요약과 영수증을 옮긴 뒤 [원시 테이블을 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L521)한다. 이 동작은 이미 구현돼 있다. [리플레이 DB의 현재 버전은 21](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepository.h#L523), [점수 DB는 15](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ScoreRepository.h#L55)다.

[구형 요약의 기능](../../../../src/replay/ReplayCapabilities.cpp#L50)은 목록과 프로필 보존이다. 시험에서도 구형 단곡 요약은 목록 1, 상세 0, 관전 0, IR 0이었다. **보존본은 훗날 원시 자료를 읽을 선택지를 남긴다.** 실제로 원시 이벤트가 현대 BRD와 같은 입력 정보를 갖는지는 추가 대조가 필요하다. 이미 요약만 남았고 과거 사본도 없으면 이 방법으로 당시 입력을 되살릴 수 없다. 두 DB와 첨부 전체의 일관된 전환, 공간 부족과 중단 복구는 [도입 검증안](rollout.md)에서 별도로 다룬다.

<a name="courses"></a>

## 4. 코스의 공통 게이지와 곡별 게이지를 나눠 읽은 결과

[Q12](../playback.md#q12)와 [Q13](../playback.md#q13)은 새로 끝낸 시도의 BRD가 붙지 않는 경우다. [이번 시험](probes/course_profiles.cc)은 [기존 코스 실험](../probes/pb_modes.cpp)을 확장했다. 2노트씩 들어 있는 BMS·PMS 두 곡을 실제 파서로 읽고, 시뮬레이션 입력과 시험 장면의 [스테이지 완료 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6442)를 거쳤다. 수정 전 실행 파일로 프로필 11개를 만든 뒤 **수정 후보로 같은 자료를 두 번 연달아 열었다.** 후보에서 새로 종료한 시도는 별도 디렉터리에 저장해 비교했다.

[시험용 빌드](probes/course_profiles.py)는 두 가지다. 현행판은 기존 앱 오브젝트를 사용했다. 후보판은 아래 두 함수의 비교만 바꾼 임시 소스 사본을 다시 컴파일해 링크했다. 저장한 결과 문서, 코덱, 규칙 번호, DB 스키마는 동일하게 유지했다. 배포 코드 변경은 없다.

- [스테이지 사이의 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseContinuation.cpp#L74)에서 직전 게이지와 다음 게이지가 다른 경우를 다뤘다. 명시 게이지 제약이 없는 현행 Beatoraja에서만 직전·현재 두 스테이지의 키 모드별 기본 게이지와 실제 상태가 각각 일치할 때 전환을 허용했다.
- [코스와 스테이지의 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayAgreement.cpp#L80)에서 기존에 수용하던 동일 표기를 유지했다. 코스가 `CourseDefault`이고 제약과 저장 규칙이 일치하면 [규칙과 키 수에서 정해지는 값](../../../../src/scene/play/GameplayGaugeRules.cpp#L193)도 허용했다. 스테이지 설정과 [저장한 출처 정보 대조](../../../../src/replay/ReplaySetupProvenance.cpp#L101)는 유지했다. 다른 게이지와 명시 제약을 넣은 대조군은 거부됐다.

| 작성 → 읽기 | 점수 EX 8 유지 | BRD 연결 | 첨부 중 관전 준비 성공 | 미첨부 상태 |
| --- | ---: | ---: | ---: | --- |
| 수정 전 → 수정 전 | 11/11 | 3/11 | 3/3 | 8건은 처음부터 파일 참조가 없음 |
| 수정 전 → 후보 1차 | 11/11 | 3/11 | 3/3 | 8건은 결과와 스테이지 유지 |
| 수정 전 → 후보 2차 | 11/11 | 3/11 | 3/3 | 이전과 같음 |
| 후보 → 후보, 새 시도 | 11/11 | 11/11 | 11/11 | 없음 |

11건은 Beatoraja 기본 7→7, 7→5, 7→9, 5→7, 9→7과 LN 제약 7→7, 명시 `gauge_7k`의 7→9·7→7, LR2 기본 7→7·7→9와 명시 `gauge_lr2`의 7→7이다. 수정 전부터 첨부가 있던 3건은 게이지 제약이 명시된 조합이다. 모든 조합에서 결과 지문과 결과 행, 첨부 참조, 점수 행 수를 검사했다. 관전이 준비된 경우 EX 8과 콤보 4, 휴식 1초·0초, 재판정 결과 일치와 관전·같은 패턴 재시도의 스테이지별 시작 옵션을 확인했다.

**관전 준비가 성공한 뒤에도 한 가지 추가 수정이 필요했다.** [현재 코스 어댑터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/CourseReplayConsumer.cpp#L477)는 마지막 곡의 게이지 설정을 코스 공통값에 넣는다. [각 곡의 시작 옵션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayStartOptions.h#L418)은 곡별 값으로 다시 결정해 동작했다. 그러나 [내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L4600)와 같은 인자로 [초기 게이지](../../../../src/ReplayResultStateBuilder.cpp#L226)를 계산하자 Beatoraja 기본 혼합 키 4조합에서 첫 곡의 게이지 종류가 모두 달라졌다. 곡별로 재현한 `initialGaugeState.gaugeProfile`을 넘긴 대조군은 전부 일치했다. 실패 시각 계산에도 동일한 곡별 값을 넘겨야 한다. 실제 MP4, 실패 시각과 중도 종료 코스는 별도 검사가 필요하다.

**보존을 확인한 범위**는 [검사 스크립트](probes/course_profiles.py#L65)의 `course_scores`, `modern_course_results`, `modern_course_stages`, `modern_course_entries`, `modern_replay_files`다. 수정 전 자료를 기준으로 매번 다섯 테이블의 모든 열과 행을 읽기 전용 연결에서 비교했다. 두 번 모두 코스 11건과 스테이지 22개를 포함한 값이 일치했고 원래 BRD 3개의 상대 경로와 전체 바이트도 같았다. DB 파일의 물리적 배치나 다른 테이블까지 비교한 실험은 아니다. 처음부터 첨부가 없는 8건에는 점수와 스테이지를 남겼고 BRD를 만들지 않았다.

<a name="flip"></a>

## 5. BRD가 없는 DP 기록에서 다시 연주한 다음

[V25](../replay.md#v25)의 [기존 실험](../probes/rpl_recall.cpp)은 저장한 14키 FLIP 결과를 다시 열 때 첫 노트가 원래 레인 0인 것까지 확인했다. [확장 실험](probes/flip_roundtrip.cpp)에서는 결과를 임시 DB에 넣어 상세를 불러온 후 [일반 재시도가 FLIP을 복사하는 부분](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3700)과 [패턴 재사용 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3741)을 모형화했다. 버튼 조작은 하지 않았다. 다음 단계부터는 실제 시뮬레이션으로 그 차트의 5노트를 모두 맞히고 새 시도를 만들어 DB와 BRD에 저장했다. [런타임 준비 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L452)로 다시 연 뒤 입력 10개와 FLIP 옵션이 그대로인지, 두 시도의 DB 기록이 유지되는지 확인했다.

| 저장한 FLIP | 새 연주 전 교환 횟수 | 첫 레인, 새 연주 → BRD | EX, 새 연주 → 재판정 | 관전 준비 |
| --- | ---: | --- | --- | --- |
| 끔 | 0 | 0 → 0 | 10 → 10 | 일치 |
| 켬 | 0 | 0 → 8 | 10 → 0 | 차이 표시 |
| 켬 | 1 | 8 → 8 | 10 → 10 | 일치 |
| 켬 | 2 | 0 → 8 | 10 → 0 | 차이 표시 |

**신규 시도에서는** 표시용 원본과 이미 옵션을 적용한 차트를 구별한다. 원본에서 출발하면 FLIP부터 정확히 한 번 적용한다. **과거 BRD에서는** 교환 누락과 중복 적용이 같은 결과를 냈다. 점수 역산으로 원인을 구별할 수 없고 다른 정상 FLIP 플레이까지 일괄 교환하면 안 된다. 원본과 원래 점수를 남기고 기존의 차이 표시 재생을 유지한다. 이 대조는 양쪽 NORMAL 배치에 한정되며 별도 난수 배치와 실제 입력 장치 검증은 남아 있다.

<a name="timing"></a>

## 6. 동일한 BRD로 서로 다른 결과가 나온 경우

[판정 시각 실험](probes/update_history.cpp)은 합성 LR2 채보마다 두 번 시뮬레이션했다. 같은 설정과 시각의 입력을 각 실행에서 독립적인 [입력 기록기](../../../../src/replay/ReplayInputRecorder.h#L25)에 넘겼다. 한쪽에는 추가 갱신을 넣고, 다른 쪽은 입력과 종료 시각에서만 판정했다. 안내 사례에서는 같은 음수 시각 입력을 준비 동작으로 처리하는지 바꿨다.

각 칸은 **EX / 종료 게이지 / 저장 램프 순위**다. 0은 실패, 300은 일반 클리어, 800은 MAX다. 마지막 열은 두 번째 경우의 결과를 저장했다고 가정하고 현행 재판정기를 거친 값이다.

| 관련 항목 | 입력만 처리 | 경계를 반영 | 현행 재판정 |
| --- | --- | --- | --- |
| [J05](../judgement.md#j05) 지뢰를 밟은 뒤 해제 | 2 / 90 / 800 | 2 / 60 / 0 | 2 / 90 / 300 |
| J05 지뢰 뒤 첫 누름 | 2 / 72 / 0 | 2 / 90 / 800 | 2 / 72 / 0 |
| [J06](../judgement.md#j06) HCN 유지와 회복 | 4 / 60 / 0 | 4 / 100 / 800 | 4 / 60 / 0 |
| [J07](../judgement.md#j07) POOR와 다음 정타 | 2 / 94 / 300 | 2 / 100 / 300 | 2 / 94 / 300 |
| [J13](../judgement.md#j13) 안내 중 누름과 해제 | 2 / 90 / 800 | 0 / 14 / 0 | 2 / 90 / 300 |

- 지뢰와 미스는 1,501,000µs에 한 번, HCN은 1초 이후 201,000µs마다 네 번 추가 갱신했다. 안내 입력은 −10,000µs와 −5,000µs였다. 경계를 둔 쪽은 0µs부터 판정했다. 시험용 일정이며 실제 워커가 항상 이 간격으로 실행된다는 가정은 없다.
- 5쌍 모두 [BRD에 기록하는 자료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L1009)와 인코딩된 바이트가 같았지만 결과 지문이 달랐다. BRD를 해독한 뒤 **시험에서 별도로 보존한 경계**와 함께 같은 시뮬레이션을 하자 10회 모두 해당 결과·판정 이벤트를 그대로 재현했다. 확인한 경계는 단일 레인의 예다. 실제 입력 묶음·지연 보정·스크래치까지 처리할 형식은 별도 검증이 필요하다.
- 당시 판정기를 사용해도 기록되지 않은 갱신 시각은 알아낼 수 없다. BRD에 없는 정보를 저장 EX나 종료 게이지에서 역산해 과거의 사실로 기입하지 않는다. [새 녹화의 시각과 묶음 설계](judgement.md)를 적용하기 전까지는 현행 재생과 차이 표시를 유지한다.

<a name="hcn"></a>

## 7. 재판정 버퍼만 조정해 다시 열린 리플레이

[J08](../judgement.md#j08)은 **최소 수정의 호환 위험이 낮아도 과거 재생을 되살리는 효과가 큰** 예다. [이력 산정 실험](probes/hcn_budget.py)에서 [기존 합성 연주](../probes/judge_replay.cpp)의 7레인 Beatoraja HCN을 BRD로 인코딩하고 다시 읽어 같은 문서를 두 판정기에 전달했다. 노트 14개와 전환 14개를 유지하면서 HCN 길이만 바꿨다.

[현행 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L209)은 이 사례에 4,096칸을 할당한다. 시험용 사본에서는 유효한 HCN 머리마다 양수 길이를 200,000µs로 나눈 몫에 1을 더해 여유를 잡았다. 매번 남은 전체 작업 한도 안에서만 늘렸다. [게이지 시간 적분](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GameplaySimulation.cpp#L931), 판정과 검증 코드는 그대로다.

| 길이 | 원래 게이지 이력 수 | 현행 준비 | 길이 반영 | 길이 반영, 총한도 4,096 |
| ---: | ---: | --- | --- | --- |
| 1초 | 42 | 성공 | 성공 | 성공 |
| 116.6초 | 4,088 | 성공 | 성공 | 성공 |
| 116.8초 | 4,095 | 성공 | 성공 | 성공 |
| 117초 | 4,102 | 실패 | 성공 | 실패 |
| 120초 | 4,207 | 실패 | 성공 | 실패 |

다섯 경우 모두 길이를 반영한 기본 한도에서는 EX 28과 원래 게이지 이력 전체, 결과 비교가 일치했다. 기존 BRD나 규칙 번호를 고칠 필요가 없었다. 두 긴 사례는 총한도를 4,096으로 고정하면 계속 실패했다. 실험의 여유량은 전체 채보에 대한 최적 상한의 증명이 아니다. 실제 적용 전에는 세 버퍼의 합산 메모리, 동시 HCN의 최대 수, 작업 분할과 취소 응답을 측정해야 한다.

<a name="guide"></a>

## 8. 첫 박의 BPM만 고쳐도 바뀌는 기록

[P02](../formats.md#p02)의 [BPM 가이드 실험](probes/bpm_guide.cpp)은 헤더 BPM이 없고 첫 박에 120을 지정한 5노트 BMS를 사용했다. 네 개를 맞히고 마지막을 놓쳐 풀콤보가 되지 않게 했다. 같은 BRD를 읽으면서 메모리의 최저 BPM만 0→120으로 바꾸고, 기존 값으로 복원해 한 번 더 읽었다. 파일 바이트, 모델, 판정 입력과 원래 결과 지문은 유지했다. 파서 소스는 건드리지 않았다.

| 채보와 옵션 | 같은 BRD의 재판정 램프 | 각 해석으로 새 시도를 시작할 때의 자격 |
| --- | --- | --- |
| 정속, 가이드만 켬 | 50 → 300 | Modified → Verified |
| 정속, 보조 끔 | 300 → 300 | Verified 유지 |
| 정속, DRAG와 가이드 | 50 → 50 | Modified 유지 |
| 실제 120→180 변속, 가이드만 켬 | 50 → 50 | Modified 유지 |
| 실제 변속, 보조 끔 | 300 → 300 | Verified 유지 |
| 실제 변속, DRAG와 가이드 | 50 → 50 | Modified 유지 |

EX는 여섯 경우 모두 8이었다. 정속·가이드 단독에 한해 [재판정기의 보조 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L215)이 달라졌다. 당시 범위로 다시 읽으면 모두 원래 결과와 일치했다. 오른쪽 열은 [신규 시도의 출처 정보 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ScoreProvenance.cpp#L1161)과 [자격 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ScoreProvenance.cpp#L815)의 결과다. 저장해 둔 시도의 자격을 상향하거나 외부 점수를 변경한 것이 아니다. 배속 표시만 고치려면 표시용 BPM을 따로 계산한다. 규칙을 고친다면 이후 연주에 적용하고 기존 파일은 저장 시점의 해석을 유지한다.

<a name="tracks"></a>

## 9. 옛 이벤트가 있으면 요약보다 더 보여 줄 수 있다

[이벤트 판독 실험](probes/legacy_tracks.py)은 [보관된 SQLite 시험 자료](../../../../tests/fixtures/historical_replays/README.md#L58)를 읽기 전용으로 열었다. 이 파일은 **버전 표시는 13이고 이벤트 저장 구조는 2인 특수한 시험 자료**다. 앞에서 이관한 v2·v13 시험 DB와 다르다. [현행 이관에 요구되는 열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepositoryLegacyMigration.cpp#L125)을 모두 갖춘 배포본으로 보거나 버전 숫자만 바꿔 이관하지 않았다.

1. 원래 ID와 이벤트 순번으로 읽어 단곡 11건과 코스 스테이지 2건의 이벤트 79개를 추출했다. 코스는 ID 12·13을 그 순서로 참조했고 휴식은 1초·0초였다. [기존 시험과 같은 수치 형식](../../../../tests/historical_replay_compatibility.cpp#L208)으로 대조하자 13건 모두 당시 판정 이벤트 열과 일치했다. 파일 해시는 변하지 않았다.
2. 채보 SHA-256·난수 선택·EX·저장 시각으로 중복을 제거하는 대조에서는 13건이 **10건으로 줄었다**. 단곡과 같은 채보를 쓴 코스 스테이지가 있고, ID 7과 8은 ID 이외의 헤더 열이 전부 같았다. 그런데 ID 7은 레인 0·1·5·8을, ID 8은 0·1·9·12를 사용했다. 이 둘은 따로 보존해야 한다.
3. 별도 캡처에 남은 실제 입력 전환은 총 72개였다. 판정 이벤트 79개를 누름·해제 79개로 바꾸면 없는 입력을 만들게 된다. 옛 판정 시각·레인·EX·콤보·게이지의 진행은 읽을 수 있지만, 원래 물리 입력 전체나 새 공식 BRD를 얻었다고 할 수 없다.

이관 시에는 **프로필과 원본 보존 세대, 원래 테이블 종류와 ID**를 조합해 대응표를 만든다. 코스 연결은 코스 ID와 단계 순서, 원래 단곡 ID를 함께 남긴다. 재시도는 같은 세대의 같은 ID만 다시 찾는다. 채보와 노트를 확인할 수 있으면 저장된 이벤트를 관전용으로 표시하고, 확인할 수 없으면 채보 위에 얹지 않고 원래 시각별 점수 추이와 요약만 보여 주는 방법이 있다. 이 실험은 소스 자료 추출과 대조까지 수행했다.

<a name="release"></a>

## 10. 이전 배포 형식에서 이미 확보된 회귀 검사

[TestFlight 166의 시험용 정의](../../../../tests/fixtures/testflight166/README.md#L3)는 점수 DB 14와 리플레이 DB 19의 실제 테이블·트리거 구조를 담는다. 사용자 데이터가 없는 정의에 합성 행을 넣는 [기존 시험 도구](../../../../tests/support/TestFlight166Fixture.h#L31)를 사용한 검사다.

- [점수 이관](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/score_provenance_db_tests.cpp#L4221)은 이관 중 실패한 뒤 스키마와 행이 원상태인지, 재시도 후 램프와 목표·최고 기록이 남는지, 다시 열어도 같은지 확인한다.
- [단곡 이관](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/replay_repository_modern_chart_tests.cpp#L161)은 원격 점수 사본의 램프가 50으로 정규화되는 동안 저장 결과의 원래 150과 결과 지문, 제출 자료·대기 행과 파일 참조를 대조한다. 읽을 때 50과 150의 의미가 같은지도 검사한다.
- [코스 이관](../../../../tests/replay_repository_modern_course_tests.cpp#L177)은 구형 요약과 현대식 코스 결과·첨부 참조·미반영 점수 한 건을 함께 두고 이관 전후 자료와 재개방 결과를 확인한다.

세 시험 실행 파일과 구형 이관·과거 재생 시험을 다시 실행해 5/5 통과했다. 이 검사는 DB 행과 파일 참조의 보존을 다룬다. 과거 기기에서 실제 파일을 복구하거나 앱을 배포하는 절차는 포함하지 않는다.

<a name="commands"></a>

## 재현 방법과 한계

판정·점수 코드 기준은 `42fcd7d5a2153332db3530b5795855257c5d7133`이다. 이후 이 검토를 추가하기 전 커밋 `e735e041`까지의 감사 문서와 [공통 실행기](../probes/run.py)를 사용했다. macOS arm64의 기존 디버그 빌드에서 아래 명령을 저장소 루트 기준으로 실행했다.

```sh
ctest --test-dir cmake-build-debug --output-on-failure --no-tests=error -j 6
ctest --test-dir cmake-build-debug -L '^(area_profiles|area_replay)$' -j 6 --no-tests=error --output-on-failure
ctest --test-dir cmake-build-debug -R '^(foundation_provenance_db|replay_repository_modern_(chart|course)_tests|replay_legacy_migration_tests|historical_replay_compatibility_tests)$' -j 6 --no-tests=error --output-on-failure
p=docs/reviews/2027-01-01-project-wide/compatibility/probes
python3 -B "$p/run.py" --all
python3 -B "$p/version_edges.py"
python3 -B "$p/original_engine.py"
python3 -B "$p/course_profiles.py"
python3 -B "$p/hcn_budget.py"
python3 -B "$p/legacy_tracks.py"
```

- [공통 준비 방법](../probes/README.md)을 따른다. [이 폴더의 실행기](probes/run.py)는 `*.cpp` 다섯 건만 수행한다. 나머지 다섯 Python 실험은 위처럼 따로 실행한다. Python 3, SQLite의 JSON 함수, Clang과 기존 빌드의 Ninja 링크 정보·오브젝트, 생성된 장면 시험 파일 및 서브모듈을 사용한다. 과거 코드 실험에는 로컬의 해당 Git 커밋과 SDL2 헤더가 추가로 필요하다.
- 현행판 CTest는 `historical_replay_compatibility_tests`를 포함해 **559/559 통과**했다. 소요 시간은 97.75초였다. 프로필·리플레이 두 그룹을 다시 실행해 65/65 통과했다. 앞의 5건은 이 그룹에 포함된다. 시험용 변형에는 해당 실험만 실행했다. 기존 헤더의 가변 인자 매크로, 시험의 진입점 이름 변경, 기존 Swift 오브젝트의 macOS 버전 차이 등 컴파일·링크 경고가 있었다.
- [출력 모음](probes/observations.md)은 판정과 검증에 필요한 행만 남겼다. 임시 경로와 컴파일러 로그는 제외했다. 실험들은 이 소스 상태에 맞춘 관찰 도구다. 함수명·상수나 자료가 바뀌면 원문 추출부와 기대값을 재검토한다.
- 개인 프로필, 실기기, 실제 랭킹 서버와 배포 작업은 사용하지 않았다. 현행 코드의 기존 동작, 시험에서만 만든 수정 후보, 배포용 제안은 구분했다. 기존 이용자에게 어떤 경우가 얼마나 있는지는 측정하지 않았다.
