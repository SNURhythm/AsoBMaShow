# 채보를 고쳐도 과거 연주와 코스를 다시 찾는 방법

**파일의 해시가 같아도 당시 채보와 판정은 달라질 수 있다.** [P01](../formats.md#p01)과 [P02](../formats.md#p02)는 원본이 같은 상태에서의 위험이다. [C04](../catalog.md#c04)는 반대로 같은 경로에 다른 파일이 들어온 경우다. [C33](../catalog.md#c33)에서는 같은 이름을 쓰는 두 코스의 실제 연주 순서가 다르다. 이 세 경우를 한 가지 키 변경으로 처리하면 과거 기록을 잃거나 다른 연주에 붙이게 된다.

## 원본 바이트와 파서의 해석을 나눠 보관한다

### 첫 줄이 달라지는 경우

[P01의 합성 예제](../probes/fmt_source.cpp#L88)는 UTF-8 BOM 뒤 첫 줄에 유일한 BPM을 두면 열리지 않고, 제목을 두면 제목만 빠지는 경우를 확인했다. 전자는 새로 지원되는 곡이다. 후자처럼 예전에도 열렸던 파일에는 저장 기록이 있을 수 있다. [첫 문자가 #인지 보는 코드](../../../../src/bms_parser.cpp#L4107)와 [BASE 사전 처리](../../../../src/bms_parser.cpp#L4060)를 보면, 첫 줄이 노트·분기·롱노트·판정 지시문인 경우 보정 후 기존 연주와 달라질 가능성이 있다. 가령 첫 줄의 `#BASE 62`를 읽게 되면 이후에 대소문자가 다른 키음 번호를 구분하므로 노트 수가 같아도 키음이 달라질 수 있다. 이 경우들은 추가 검증 대상이다.

- [BMS 해시](../../../../src/bms_parser.cpp#L4005)와 [bmson 해시](../../../../src/bms_parser.cpp#L169)는 BOM과 줄바꿈을 포함한 최초 바이트로 계속 계산한다. 새 BMS 해석은 디코딩한 뒤 선두 BOM만 한 번 건너뛴다. 원본 파일을 수정하거나 BOM 유무가 다른 두 파일의 기록을 합치지 않는다.
- 재현용 반례로 BOM 뒤에 `#00012:01`, `#BPM 120`, `#00011:0102`를 차례로 둔다. 예전 파서는 첫 레인을 놓쳐 두 노트만 보며, 수정한 파서는 세 노트를 읽을 것으로 예상된다. 이때 만점 4로 저장한 시도는 만점 6인 새 채보로 결과 화면을 복원할 수 없다. [결과 복원](../../../../src/ModernResultRecallBuilder.cpp#L92)이 분기 배열·노트 수·모드와 [저장 만점](../../../../src/ModernResultRecallBuilder.cpp#L117)을 대조하기 때문이다. 이전 해석으로 다시 열 수 있게 하고 계산된 만점을 과거 점수에 덮어쓰지 않는다.
- [P11](../formats.md#p11)의 `{artist memo}`는 기존 [형식 판별](../../../../src/bms_parser.cpp#L702)에서 JSON으로 처리돼 실패한다. 텍스트 확장자를 무조건 우선하면 반대로 `.bms`라는 이름으로 읽히던 유효한 bmson을 잃는다. 기존 JSON 성공 경로를 우선 유지하고, 텍스트 확장자에 설명 행과 유효한 BMS·PMS 지시문이 확인될 때만 추가로 해석한다. 손상된 bmson이나 취소된 읽기를 다른 형식으로 성공 처리하지 않는다. [일반 로드](../../../../src/bms_parser.cpp#L3893)와 [색인용 스캔](../../../../src/bms_parser.cpp#L3921)에 같은 판별을 적용하고 [아카이브 내부 파일명](../../../../src/PlayOptionUtils.h#L568)도 전달한다. 과거에 이름이 다른 JSON으로 플레이한 실제 사례의 빈도는 알 수 없다.

### BPM 범위가 램프에 들어가는 경우

[첫 BPM을 메모리에서 바꾼 대조 실험](evidence.md#guide)에서 정속·가이드 단독에 한해 EX 8을 유지하면서 램프가 50에서 300으로 바뀌었다. 원래 범위로 다시 읽으면 일치했다.

[P02](../formats.md#p02)의 `#00003:78` 예제는 헤더 BPM 없이 첫 박에서 120을 정한다. [초기 템포](../../../../src/bms_parser.cpp#L4298)는 대체되지만 [최솟값](../../../../src/bms_parser.cpp#L4348)은 0에서 시작한다. [표시·배속 실험](../probes/fmt_timing.cpp#L56) 외에 다음 코드 경로도 영향을 받는다.

1. [보조 옵션](../../../../src/AssistOptionUtils.h#L68)은 `minimumBpm < maximumBpm`일 때 BPM Guide 단독에 효과가 있다고 본다. [기록 생성](../../../../src/ScoreProvenance.cpp#L1161)은 유효한 옵션을 저장하고 [리플레이 설정](../../../../src/replay/ReplaySetupProvenance.cpp#L53)이 이를 이어받는다. [점수 자격 판정](../../../../src/ScoreProvenance.cpp#L815)에도 이 옵션이 들어간다. 다른 제한이 없는 경우 신규 시도는 수정 후 `Modified`에서 `Verified`로 달라질 수 있으므로 기존 시도에 새 자격을 소급하지 않는다.
2. [재판정](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L215)은 저장 옵션에 **다시 읽은 채보의 최소·최대 BPM**을 넣는다. 0~120을 120~120으로 고치면, 보통 속도·일반 게이지로 클리어한 경우 옛 Light Assist Easy(50)가 일반 클리어로 달라질 수 있다. [램프 규칙](../../../../src/scene/play/GameplayGaugeTypes.h#L140)과 [정속·변속 대조 테스트](../../../../tests/gameplay_score_state_tests.cpp#L223)로부터 예상한 결과다. 이 채보의 과거 리플레이로 직접 확인된 값은 아니다.
3. 헤더의 BPM 부재 여부를 남기고 표시와 START 배속에는 유효한 첫 템포를 사용한다. 판정까지 바꿀 때는 신규 시도에만 새 범위 규칙을 적용하고, 과거 재현은 원래 범위와 저장 옵션으로 계산한다. 가이드 끄기, DRAG 병용, 재생률 변경, 실제 120→180 변속을 대조군으로 둔다. 과거 램프를 상향하거나 새 기록을 부여하지 않는다.

[P09](../formats.md#p09)의 지뢰는 [MAIN 배속 집계](../../../../src/scene/play/BeatorajaHiSpeedChart.cpp#L13)에서만 빼면 된다. [플레이 화면의 초기 배속](../../../../src/scene/play/GamePlayScene.cpp#L3619)이 달라져도 음원 재생률·노트 시각·보조 옵션이 같아야 한다. [P10](../formats.md#p10)은 동률 순서를 지키며 같은 계산을 빠르게 하는 작업이다.

### 어떤 판정을 기존 재생으로 인정할지

[단계별 기록](../../../../src/ScoreProvenance.h#L63)과 [리플레이 설정](../../../../src/replay/ReplaySetup.h#L35)에 키 모드, 분기 값·시드·난수 생성기, 적용한 롱노트 모드, 양쪽 레인 옵션, 판정 규칙 등이 나뉘어 남는다. 별도 파서 버전은 없다. 판정 규칙의 버전([LR2 v5](../../../../src/scene/play/GameplayRuleset.h#L14)·[beatoraja v4](../../../../src/scene/play/GameplayRuleset.h#L74)), [점수 증명 스키마](../../../../src/ScoreProvenance.h#L88), [채보 DB 이관 번호](../../../../src/repositories/ChartRepository.cpp#L792)는 각기 다른 정보를 나타낸다. 숫자로 파서 세대를 역산할 수 없다.

현행 규칙의 재판정은 [기록된 판정 구간](../../../../src/scene/play/GameplayRulesetPolicy.cpp#L124)과 [게이지의 노트 수·TOTAL](../../../../src/scene/play/GameplayRulesetPolicy.cpp#L193)을 쓸 수 있다. 그러나 [실제 노트와 만점](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L201)은 다시 파싱한 채보에서 얻는다. 또 [과거 규칙으로 식별된 경우](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L177)에는 현재 규칙으로 재판정하는 경로가 있다. 이 경로를 당시의 판정 엔진으로 설명하면 안 된다.

**권장 처리 순서**

1. 새로 저장하는 시도부터 버전이 명시된 확장에 채보 해석 방식과 원본 형식, BPM Guide에 적용한 범위 규칙을 기록한다. 선택한 분기에서 레인·마이크로초·노트 종류·롱노트 양 끝·지뢰·STOP 순서를 대조할 수 있는 요약값을 보관하면 만점만 우연히 같은 경우도 구별할 수 있다. 기존 파일에는 추정한 버전을 써넣지 않는다. [이전 스키마로 지문을 계산하는 코드](../../../../src/ScoreProvenance.cpp#L907)를 유지하고 인증된 결과와 IR 스냅샷을 재직렬화하지 않는다.
2. 구형 자료에서는 저장된 점수·리플레이의 무결성과 원본 채보의 일치 여부를 먼저 검증한다. 차이가 생기는 지시문이 있을 때만 알려진 구형 해석과 현재 해석을 같은 원본·선택값으로 대조한다. 결과 복원과 리플레이 준비에 같은 해석을 사용한다. 판정·게이지·노트 수가 일치해도 과거 시간표를 입증할 정보가 부족하면 정확한 재현으로 단정하지 않는다.
3. [현재 단곡 소비자](../../../../src/replay/ChartReplayConsumer.cpp#L89)는 채보 식별·키와 롱노트 모드를 대조한다. 검증을 통과하고 노트를 표현할 수 있으면 결과 차이는 `staleResult`로 표시해 재생할 수 있다. [실행 경로 테스트](../../../../tests/replay_playback_driver_tests.cpp#L1297)는 이 차이와 표현 불가능한 노트를 구분한다. [과거 비교 도구의 savedPlaybackReady](../../../../tests/historical_replay_compatibility.cpp#L341)는 점수까지 일치해야 참이므로 이 값만으로 현재 앱의 재생 가능 여부를 판단하지 않는다.
4. 결과가 어긋나면 저장된 결과와 현재 규칙으로 계산한 값을 나란히 표시하고 참고 재생으로 제한한다. 공식 시도·최고점·목표 달성·보상·IR 제출을 만들지 않는다. 원본을 구할 수 없거나 입력 파일이 빠졌거나 이벤트가 가리키는 노트를 구별할 수 없으면 기존 기록과 사유만 보여 준다. 판정 합계에서 입력 시각을 만들어내지 않는다.

[예전 프로그램으로 만든 합성 비교 자료](../../../../tests/fixtures/historical_replays/README.md#L80)에는 같은 해시의 PMS를 버퍼로 읽었을 때 10키와 9키로 달라진 사례가 있다. [현행 파서로 이 두 사례를 대조](evidence.md#pms)했을 때 저장된 키 수와 난수 설정을 이용해 9키와 10키를 각각 재현했다. 키 수와 채보 해시는 계속 검사했다. 분리된 롱노트에서는 레인·시각이 다 맞아도 판정 결과가 달랐다. [기존 비교 항목](../../../../tests/historical_replay_compatibility.cpp#L307)에 앞의 BOM·첫 박 템포·잘못 붙은 확장자 사례를 추가해 원래 파일과 저장 결과 지문, 고스트 진행, 키음 시각, 재판정 결과를 각각 비교한다.

### 노트 수와 시간은 저장된 단위로 대조한다

| 대상 | 지금 알 수 있는 값 | 과거 자료를 읽을 때 지킬 기준 |
| --- | --- | --- |
| [단계별 기록 v6](../../../../src/ScoreProvenance.cpp#L1106) | 적용한 노트 수와 `PlayLength`에서 소수부를 버린 초 단위 `playDurationSeconds` | 1.999초가 1초로 저장돼도 마지막 0.999초의 입력을 잘라내지 않는다. [이전 스키마](../../../../src/ScoreProvenance.cpp#L971)의 시간 부재를 실제 0초로 확정하지 않는다. |
| [코스에서 끝낸 단계](../../../../src/PlayOptionUtils.h#L691)와 [남은 단계](../../../../src/PlayOptionUtils.h#L741) | 완료 단계는 저장 만점의 절반과 해당 결과의 곡 길이, 나머지는 준비한 채보에서 구한 노트 수와 길이 | [저장된 단계별 사실](../../../../src/replay/CourseReplayConsumer.cpp#L184)의 마이크로초와 노트 수를 우선한다. 현행 라이브러리의 대표 분기 값으로 총량을 갱신하지 않는다. |
| [채보·판정·리플레이의 종료 시각](../../../../src/ChartPlaybackDuration.h#L65) | 채보는 총길이·연주 길이·타임라인의 최댓값, 판정은 마지막 타임라인과 늦은 POOR 허용 시간, 리플레이 범위에는 입력·노트·터치·레인 커버 시각도 포함된다. | 기록된 초 수를 재생 중단 시각으로 쓰지 않는다. [재판정 완료 시점](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L119)까지 진행시켜 끝의 롱노트 해제와 지연 입력을 확인한다. |

[P12](../formats.md#p12)의 표기 난이도, [P16](../formats.md#p16)의 추정 박자는 판정 규칙을 바꾸지 않고 고칠 수 있다. 다만 [결과 지문 v1](../../../../src/ResultPersistenceModel.cpp#L421)에는 [과거 메타데이터의 해당 필드](../../../../src/ResultPersistenceModel.cpp#L113)까지 들어가므로 기존 결과에서 교체하지 않는다. [연습 프리셋 v1](../../../../src/practice/PracticePresetStore.h#L13)이 [없는 경우](../../../../src/scene/ChartViewerScene.cpp#L4207)에 한해 120 BPM 3박자의 기본 준비 시간을 2초에서 1.5초로 고친다. 저장한 0박·4박은 그대로다. [P26](../formats.md#p26)은 140 BPM의 3초 경계에서 빈 셀 `00`의 강조만 바뀌어야 한다. 연습 구간과 노트 시각을 이동할 이유가 없다.

### 뷰어의 선택을 고쳐도 저장 분기와 배치는 유지한다

- [P03](../formats.md#p03)·P04·P05·P22의 [분기 메뉴](../../../../src/scene/ChartViewerScene.cpp#L4938)는 보이는 행의 순서와 [파서가 소비한 차례](../../../../src/bms_parser.cpp#L4121)를 연결하면 된다. [중첩 실험](../probes/fmt_source.cpp#L85)의 `[2,1,3]`에서는 숨은 분기도 1을 소비하므로 마지막 행이 3을 가리킨다. [파서와 일치시키는 기존 테스트](../../../../tests/chart_source_tests.cpp#L50)와 [리플레이 설정 검증](../../../../src/replay/ReplaySetupProvenance.cpp#L89)을 보존한다. 건너뛴 분기를 저장 배열에서 빼거나 시드만으로 배열을 다시 만들면 다른 레인을 고를 수 있다.
- [P14](../formats.md#p14)·P23에서 [저장 고스트](../../../../src/scene/ChartViewerScene.cpp#L3663)는 이미 배치된 채보를 받는다. 뷰어가 새로 파싱해 시작하는 자동 연주에만 누락된 반전을 전달한다. [저장 재생 경로](../../../../src/PlayOptionUtils.h#L450)는 FLIP 뒤 1P·2P 순서로 배치한다. [v5부터 필수인 반전 값](../../../../src/ScoreProvenance.cpp#L1012)을 현재 설정으로 덮지 않고 이전 버전은 종전의 기본값을 쓴다. [DP 실험](../probes/fmt_timing.cpp#L72)에서 2P MIRROR와 FLIP을 켜면 레인 14·6이 유지되어야 하며, SP를 거친 뒤에도 양쪽의 시드가 남아야 한다.
- [P18](../formats.md#p18)에서는 [새 연습의 고정 모드](../../../../src/scene/ChartViewerScene.cpp#L4646)를 현재 분기에서 읽는다. [P24](../formats.md#p24)는 [장면에서 보관한 연습 고스트](../../../../src/scene/ChartViewerScene.cpp#L3566)를 다시 열 때 [저장 고스트와 같은 준비 과정](../../../../src/PlayOptionUtils.h#L754)을 적용한다. [단타와 롱노트 실험](../probes/fmt_meter.cpp#L84)에서 LN 2노트와 HCN 3노트를 구별한다. 두 문제 모두 과거 시도의 모드를 바꾸지 않고 해결할 수 있다.

## 파일을 교체해도 점수와 목표는 원래 채보에 남긴다

### 같은 경로에서 A가 B로 바뀌었을 때

[C04](../catalog.md#c04)·[C05](../catalog.md#c05)의 [합성 실험](../probes/cat_scan.cpp#L34)에서는 이미 색인한 일반 파일을 덮었을 때 일반 검색·범위 갱신·무노트 교체의 결과가 달랐다. [일반 검색](../../../../src/ChartLibraryScanner.cpp#L1373)은 등록된 경로를 건너뛴다. 범위 갱신이 유효한 B를 읽으면 [같은 경로의 메타데이터](../../../../src/repositories/ChartScanStore.cpp#L207)가 B의 해시로 바뀐다. [파싱 실패·식별 불가·노트 없음](../../../../src/ChartLibraryScanner.cpp#L755)은 모두 빈 결과를 돌려준다. 이 세 경우를 일괄 삭제로 바꾸면 오프라인이거나 읽기가 중단된 A까지 사라져 보인다. [폴더의 미리듣기 파일](../../../../src/ChartLibraryScanner.cpp#L1285)만 바뀌었다면 명시적인 `#PREVIEW`를 보존하고 대체 경로만 갱신한다.

| 재검색 결과 | 권장하는 색인 갱신 | 과거 기록과의 관계 |
| --- | --- | --- |
| 같은 원본, 해석만 달라짐 | 기존 추가일과 원본 해시를 유지하고 파서 세대가 지난 행의 메타데이터를 다시 만든다. | 이전 모드의 기록도 조회할 수 있어야 한다. 만점·판정이 달라진 경우 신구 기록을 따로 표시한다. |
| 같은 경로, 다른 원본 B 확인 | 이 경로에 B를 등록하고 [C20](../catalog.md#c20)의 선택 상세도 해당 행으로 갱신한다. | A의 시도·리플레이·목표는 A의 해시에 남는다. 다른 경로에서 A가 확인되면 다시 연결한다. B의 기록은 B로만 찾는다. |
| 읽기 취소·권한 상실·파싱 불확실 | 직전 정상 행을 확인 대기로 보존한다. [추가 전용 검색의 기존 동작](../../../../tests/chart_library_scanner_tests.cpp#L2193)을 유지한다. | A의 파일로 B를 열지 않도록 재생 직전에 해시를 확인한다. 일시적으로 사라진 항목을 목표 달성의 근거로 쓰지 않는다. |
| 교체된 원본에 유효한 채보가 없다고 확정 | 완료된 범위에서만 옛 경로의 색인을 제외한다. [지뢰만 있는 채보](../../../../src/ChartLibraryScanner.cpp#L199)와 특정 분기만 비는 경우를 구별한다. | 사라진 파일의 과거 기록을 미설치 상태로 열람한다. 파일이 돌아오기 전에는 연주를 복원할 수 없다. |

[최고 기록](../../../../src/repositories/ScoreRepositoryQueries.cpp#L877)은 정규화한 SHA-256과 롱노트 모드로 찾는다. [모드 선택](../../../../src/repositories/ScoreRepositoryQueries.cpp#L547)은 롱노트·백스핀이 없으면 0, 있으면 고정 모드나 선택 모드를 쓴다. [개별 목표](../../../../src/goals/ChartGoalStore.cpp#L129)에는 해시와 행 ID 또는 해시와 모드가 필요하다. P01로 첫 롱노트가 새로 보이는 경우처럼 모드가 0에서 바뀌어도 예전 행을 새 모드에 일괄 이관하지 않는다. 새 규칙을 구분할 때는 [최고 기록 호환 범위](../../../../src/repositories/ScoreCacheQueries.h#L165)도 함께 점검한다. 영향 없는 채보는 기존 최고점을 유지하고, 보조 램프가 인정되는 시도라도 EX 점수의 자격을 별도로 확인한다.

### 색인 이관과 목표의 최초 달성일

[채보 DB v13·14](../../../../src/repositories/ChartRepository.cpp#L792)에는 파서 변화로 메타데이터를 무효화한 전례가 있다. 이때도 [경로별 추가일](../../../../src/repositories/ChartRepository.cpp#L391)은 다시 산출할 수 없어 별도 보관했다. [v18](../../../../src/repositories/ChartRepository.cpp#L842)은 iOS 경로 이관이다. [아카이브 인식 버전 2](../../../../src/ChartLibraryScanner.cpp#L64)는 누락된 채보를 찾으며 기존 행은 다시 읽지 않는다. 따라서 인식 번호만 높여서는 기존 P01·P02 행을 교정할 수 없다.

다음 이관에서는 색인 행에 해석 버전과 일반 파일의 크기·수정 시각을 추가할 수 있다. 정보가 없는 옛 행은 미확인으로 두고 접근할 수 있을 때 확인한다. 크기·수정 시각은 변경 후보를 추리는 값으로만 사용한다. 같은 크기와 시각으로 교체한 경우에도 강제 갱신과 재생 전에는 원본을 검증한다. 아카이브는 기존 색인을 재사용해 누락 항목과 해석이 바뀔 수 있는 채보만 읽고, 필요한 경우 선택 시 갱신한다. [기존의 전체 초기화](../../../../src/repositories/ChartRepository.cpp#L1639)는 폴더·아카이브 캐시·진행 위치도 지우므로 이 작업에 사용하지 않는다. C06·C07·C15·C21~23·C31은 범위를 제한하고 성공한 변경만 공개하면 별도의 점수 이관 없이 고칠 수 있다.

**폴더 목표는 조회만으로도 이력이 생길 수 있다.** [폴더 목표 v1~3](../../../../src/goals/FolderGoalStore.cpp#L36)은 출처와 대상 조건을 저장한다. v1의 범위 기반 키와 v2·3의 명시적 ID, 수정 번호, 설정일과 최초 달성일을 그대로 읽어야 한다. 실제 소속은 [폴더 경로 또는 표의 출처·레벨](../../../../src/goals/FolderGoalStore.cpp#L128)로 다시 구한다. [설치된 채보를 기준으로 계산하는 목표](../../../../src/goals/FolderGoal.cpp#L96)는 예를 들어 두 곡 중 A만 클리어했을 때 B가 제외되면 1/2에서 1/1이 된다. 100% 목표라면 [목록을 열 때](../../../../src/repositories/ScoreRepositoryFolderGoals.cpp#L94) 처음으로 달성 시각이 저장될 수 있다.

이 사례는 코드에서 추론한 검증 시나리오다. B의 읽기 실패·실제 제외·복원 세 경우에 현재 분모와 기존 달성일을 각각 비교한다. 스캔·표 교체가 진행 중이거나 해시 충돌이 미확정인 동안은 최초 달성일 쓰기를 보류한다. 확정 후 소속 변경으로 처음 달성한 사실은 그 원인과 함께 이력에만 남긴다. 이미 달성한 시각은 복원 뒤에도 보존하고, [실제 점수 저장](../../../../src/repositories/ScoreRepositoryFolderGoals.cpp#L46) 때만 동일한 소속을 기준으로 연주 전후를 비교한다. 당시 구성원을 저장하지 않은 과거 자료에서 최초 달성 순간의 정확한 분모는 복구할 수 없다.

### 별표의 경로가 재사용된 경우

[C01](../catalog.md#c01)의 [합성 실험](../probes/cat_identity.cpp#L34)에서 A를 옮기고 원래 자리에 B를 놓으면 [경로 또는 해시로 찾는 별표](../../../../src/repositories/ChartSqlExpressions.h#L67)가 B에도 걸린다. [삭제 조건](../../../../src/repositories/ChartRepositoryQueries.cpp#L343)까지 같은 문제가 있으며 [경로를 기본 키로 쓰므로](../../../../src/repositories/ChartRepository.cpp#L1424) [추가할 때도 A가 덮일 수 있다](../../../../src/repositories/ChartRepositoryQueries.cpp#L2671).

1. 조회·개수·추가·해제에서 동일하게 SHA-256을 우선한다. 비교할 SHA-256이 없으면 저장 MD5를 사용하고, 해시 없는 옛 별표만 [기존 경로 표기](../../../../src/repositories/ChartSqlExpressions.h#L52)로 찾는다. 옛 경로만으로 당시 파일의 정체를 확정할 수 없어 자동으로 해시를 채우지 않는다.
2. A의 새 경로가 검증된 경우 별표의 추가 시각을 보존해 옮긴 뒤 B를 넣는다. 새 경로가 없으면 해시 기준으로 별도 보존하는 테이블을 추가하고 기존 행과 함께 조회한다. 이관과 추가·해제는 트랜잭션으로 처리하며 중간 중단 후 재시도해도 한 건만 보여야 한다.
3. [v5의 리뷰 병합](../../../../src/repositories/ChartRepository.cpp#L589)은 SHA-256이 있는 채보에 별표 비트 2를 추가했다. [경로만 남은 별표](../../../../src/repositories/ChartRepositoryQueries.cpp#L359)에 가상의 리뷰를 만들지 않는다. B에 별표를 추가·해제해도 A의 별표·리뷰와 B의 다른 비트가 남아야 한다. [비트 15→13 테스트](../../../../tests/chart_repository_tests.cpp#L763)와 C02의 폴더별 곡 단위 전환을 함께 확인한다.

## 난이도표의 출처와 실제로 연주한 코스를 구분한다

### 두 해시가 다른 파일을 가리키는 경우

[C03](../catalog.md#c03)의 [합성 예제](../probes/cat_identity.cpp#L66)처럼 한 항목에 A의 SHA-256과 B의 MD5를 적으면 [경로 선택](../../../../src/repositories/ChartSqlExpressions.h#L212)은 둘 중 하나만 맞아도 후보에 넣고 파일 출처 순으로 고른다. [선곡 목록](../../../../src/repositories/ChartRepositoryQueries.cpp#L99)과 [코스](../../../../src/repositories/ChartRepositoryQueries.cpp#L150)는 표에 적힌 해시를 우선하고 [폴더 목표](../../../../src/goals/FolderGoalStore.cpp#L149)는 설치 파일의 SHA-256을 우선한다. B의 경로를 반환하면서 A의 램프를 보여 줄 수 있다.

수정 시 표에 적힌 원래 두 해시와 설치 파일의 경로·해시 쌍을 따로 보관한다. 다음 세 조건을 조회·위치 찾기·목표·코스에 공통 적용한다.

| 설치 후보 | 호환 처리 |
| --- | --- |
| 제공된 해시가 하나이거나 두 해시가 같은 파일을 가리킴 | 기존의 대표 복사본 우선순위를 적용하고 경로·제목·두 해시는 같은 행에서 읽는다. |
| 표의 SHA-256은 미설치이고 MD5로만 찾을 수 있음 | [기존 폴더 목표 테스트](../../../../tests/folder_goal_tests.cpp#L227)는 이때 직접 설치된 파일을 아카이브보다 먼저 고른다. 이전 연결은 확인 전이라는 표시와 함께 탐색·기존 목표 조회에 유지한다. 이 연결로 표의 SHA-256을 바꾸거나 타 채보의 점수·재생을 승인하지 않는다. |
| 각 해시가 서로 다른 설치 파일을 지목함 | 충돌 항목으로 남기고 자동 연결과 달성 확정을 보류한다. 설치된 A와 B의 개별 기록은 계속 조회한다. 원본 표가 교정되면 해당 항목만 다시 연결하고 과거 시도의 해시는 유지한다. |

[목표 추천 쿼리](../../../../src/goals/GoalRecommendationQuery.h#L39)와 [채보의 소속 표 조회](../../../../src/repositories/ChartRepositoryDifficulty.cpp#L483)도 어느 한쪽이 맞으면 포함한다. 여기까지 같은 기준으로 점검해야 새 연주의 [표별 스크래치 제외 설정](../../../../src/ScratchlessGameplayPolicy.h#L20)이 A와 B에 동시에 걸리는 일을 피할 수 있다. 예전 리플레이는 당시 기록한 설정으로 연다. [C13](../catalog.md#c13)의 램프 정렬은 [논리 등급](../../../../src/ClearLampOrder.h#L15)만 적용한다. Light Assist Easy 50과 옛 별칭 150은 동률이며 스킨 ID는 3이다. Assist Easy 100의 스킨 ID는 2다. 페이지 순서를 고치기 위해 저장 결과를 다시 쓰지 않는다.

### 빠진 단계를 복구하는 경우

[C33의 실험](../probes/cat_courses.cpp#L25)에서 중간 B의 제목만 있는 A·B·C는 [두 해시가 모두 비어 있으면 건너뛰는 코드](../../../../src/DifficultyTableImporter.cpp#L945) 때문에 A·C로 등록된다. B의 해시가 있지만 미설치인 경우에는 세 단계가 남는다. 두 자료의 차이는 복원 가능 여부를 결정한다.

- **같은 코스는 기존 키를 유지한다.** [코스 키](../../../../src/CourseIdentity.cpp#L140)는 `course:v1:` 뒤에 [단계 수·순서별 해시](../../../../src/CourseIdentity.cpp#L54)와 [속도·판정·게이지·롱노트 제약](../../../../src/CourseIdentity.cpp#L125)으로 계산한 값을 붙인다. [같은 구성](../../../../src/CourseIdentity.cpp#L228)이라면 [표 교체 시](../../../../src/repositories/ChartRepositoryDifficulty.cpp#L848) 기존 키와 ID를 유지한다. 양쪽 SHA-256이 있으면 그것으로 비교하고 한쪽에만 있으면 공통 MD5를 쓸 수 있다. 해시가 보강된 같은 코스나 [표시 이름만 바뀐 코스](../../../../tests/course_identity_tests.cpp#L151)는 계속 연결된다. [C35](../catalog.md#c35)의 제목 중복 수정에도 적용된다.
- **구성이 달라지면 새 키를 쓴다.** A·C 완료 기록을 A·B·C의 기록에 합치지 않는다. 교체 전에 옛 키·순서·각 해시·제약·표시명과 당시 ID의 연결을 보관한다. 새 표에서 해시 없는 B는 미확정 위치로 남겨 시작할 수 없게 하고 해시가 확보되면 세 곡의 키를 사용한다. [현재의 자동 증가 ID](../../../../src/repositories/ChartRepositoryDifficulty.cpp#L336)를 그대로 쓰고 달라진 구성에 옛 ID를 강제로 주지 않는다. [키가 비어 있는 구형 기록](../../../../src/repositories/ScoreRepositoryQueries.cpp#L764)은 [램프](../../../../src/repositories/ScoreRepositoryQueries.cpp#L853)와 [옵션 점수](../../../../src/repositories/ScoreRepositoryQueries.cpp#L2079)에서 숫자 ID로도 합쳐지기 때문이다.
- **근거가 부족하면 연결을 보류한다.** [옛 문자열 키 해석](../../../../src/repositories/ScoreRepositoryQueries.cpp#L2357)처럼 순서와 제약을 검증해 [후보 키가 하나일 때](../../../../src/repositories/ScoreRepositoryQueries.cpp#L2390)만 연결한다. 누락 직전의 원본 표나 그에 준하는 근거가 없으면 진짜 A·C 코스와 잘못 축약된 A·C가 같은 정의로 남을 수 있다. 과거 시도를 둘 중 한 출처로 임의 배정하거나 B의 판정과 플레이 시간을 채워 넣을 수 없다. 연결 불명 이력으로 남기고 당시 확인되는 범위만 보여 준다.

[코스 재생](../../../../src/replay/CourseReplayConsumer.cpp#L241)은 완료한 단계의 경로만 요구한다. [저장된 앞부분의 구성 검증](../../../../src/replay/CourseReplayContext.cpp#L128)을 유지하면 A·C 완주와 A·B·C에서 A·B만 끝낸 경우를 구별해 재생할 수 있다. 현재 난이도표가 갱신되거나 사라져도 저장된 순서로 파일을 다시 찾게 한다. [재판정 12점과 저장된 14점이 공존하는 테스트](../../../../tests/course_replay_consumer_tests.cpp#L411)를 기준으로 A·C, A·B·C, A·B·A처럼 반복하는 코스, 제약만 다른 코스의 완료 수·최고 램프·재생 결과를 각각 대조한다.

### 빈 표와 삭제한 로컬 표

[C08](../catalog.md#c08)의 [파서](../../../../src/DifficultyTableImporter.cpp#L836)는 빈 본문을 빈 배열로 간주하며 [코스는 헤더](../../../../src/DifficultyTableImporter.cpp#L905)에서 읽는다. [기존 출처의 갱신](../../../../src/repositories/ChartRepositoryDifficulty.cpp#L654)은 이전 내용을 지운 뒤 새 내용을 넣으므로 잘못 성공한 빈 응답도 [교체 트랜잭션](../../../../src/repositories/ChartRepositoryDifficulty.cpp#L819)을 통과할 수 있다. 응답 누락·오류 객체·전부 잘못된 항목은 교체 전에 거부한다. 명시적으로 빈 배열을 보낸 경우와 지원되는 코스 전용 자료는 구별해 읽는다. [저장 실패 시 원복 테스트](../../../../tests/difficulty_table_importer_tests.cpp#L384)에 잘못된 응답을 추가해 표 ID·내용·갱신 시각·기존 코스와 목표가 모두 유지되는지 본다.

[C29](../catalog.md#c29)는 [설정에서 등록을 지워도](../../../../src/scene/SettingsSceneTables.cpp#L484) [다음 검색에 로컬 파일을 다시 가져온다](../../../../src/library/ChartLibraryOperations.cpp#L280). 이전처럼 자동 등록을 유지하려면 DB에서만 지워지고 다음 검색 때 다시 나타난다는 점을 삭제 전에 알린다. 지속적인 제외를 지원할 경우 옛 DB에 표가 없는 이유를 추정하지 않는다. 이후 사용자가 명시적으로 자동 등록에서 제외한 출처만 저장하고, 다시 등록하면 해당 제외를 해제한다. 원본 파일을 삭제하지 않는다.

C25·C28에서는 [통합 파일과 분리형 헤더의 원본 경로](../../../../src/DifficultyTableImporter.cpp#L1366)를 계속 `source_url`로 쓴다. [참조 데이터 파일](../../../../src/DifficultyTableImporter.cpp#L1403)까지 포함한 변경 여부와 해석 버전, 등록이 유지되는지 확인한 후 무변경 검색만 생략한다. 별도 변경 정보가 없는 옛 자료는 최초 비교가 필요하다. C10·C34의 빈 레벨은 표시 문구를 번역해도 저장값은 빈 문자열로 둔다. 표를 제외하고 다시 등록한 뒤 숫자 ID가 달라져도 같은 출처·레벨의 기존 목표와 스크래치 제외 설정이 다시 연결되어야 한다.
