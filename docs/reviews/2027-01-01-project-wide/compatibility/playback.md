# 저장한 점수와 리플레이를 함께 보존하는 방법

**먼저 차이를 세 곳으로 나눈다.** 저장 점수와 재판정 결과가 다르면 검증된 입력을 계속 볼 수 있는 경우가 있다. 재판정과 관전 화면만 다르면 관전의 이벤트 처리를 고친다. 애초에 입력을 보관하지 못했거나 사용자가 지웠다면 점수와 가능한 결과 조회를 유지한다. 이 세 경우에 동일한 ‘리플레이 무효’ 처리를 적용하면 정상 기록까지 잃는다.

## 현재 동작과 새로 열어 줄 범위

| 상황 | 현재 코드에서 확인한 동작 | 수정 방향 |
| --- | --- | --- |
| 검증된 BRD와 재판정 결과가 저장 점수와 일치 | [단곡 소비기](../../../../src/replay/ChartReplayConsumer.cpp#L97)와 [코스 소비기](../../../../src/replay/CourseReplayConsumer.cpp#L373)가 재생 자료를 준비한다. | 기존 기능을 유지한다. 같은 채보·옵션·입력으로 관전 장면도 동일한 판정과 게이지에 도달해야 한다. |
| 검증과 재판정은 성공했지만 저장 점수와 차이 발생 | [playable()](../../../../src/replay/ReplayPlaybackMaterializer.h#L54)은 `ResultMismatch`도 받아들인다. [단곡](../../../../src/replay/ChartReplayConsumer.cpp#L107)과 [코스](../../../../src/replay/CourseReplayConsumer.cpp#L468)는 `staleResult`를 넘기고 [결과 화면](../../../../src/scene/ResultScene.cpp#L654)은 차이를 표시한다. | 기존 관전·재시도 등 이미 제공되는 기능을 유지한다. 저장 점수와 이번 재판정의 EX·판정 수·게이지가 각각 무엇인지 보여 준다. 차이만으로 원본이나 제출 자격을 바꾸지 않는다. |
| 채보 신원, 입력, 원본 연결, 판정 대상 또는 코스 진행 상태를 확인할 수 없음 | [결과와 파일의 일치 검사](../../../../src/replay/ChartReplayContext.cpp#L154), [노트 식별 가능 여부](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L550), [재판정한 게이지와 시뮬레이션 상태의 일치](../../../../src/replay/CourseReplayConsumer.cpp#L385)가 각각 별도로 요구된다. | 불일치 원인을 표시하고 원본을 보존한다. 확인된 옛 형식이나 규칙으로 이 검사를 충족시킬 수 있는 경우에만 새 관전 경로를 제공한다. |
| 첨부 없음·사용자 삭제·원본 파일 없음 | [첨부와 삭제 상태](../../../../src/replay/ChartReplayContext.cpp#L139)는 구분된다. [저장 결과 열기](../../../../src/scene/ChartRecordActions.cpp#L24)는 BRD가 없어도 시도한다. [구형 요약](../../../../src/replay/ReplayCapabilities.cpp#L50)은 목록과 프로필 보존만 지원한다. | 결과 열기에는 여전히 채보와 저장 조건의 일치가 필요하다. 실패하더라도 목록을 남기고 어떤 자료가 없는지 알린다. 점수에서 입력을 추정하거나 삭제한 파일을 다시 붙이지 않는다. |

[과거 BRD 대조 결과](evidence.md)와 [기존 코스 시험](../../../../tests/course_replay_consumer_tests.cpp#L384)을 함께 기준으로 삼는다. 코스 시험은 재판정 점수 12와 저장 점수 14가 달라도 관전과 같은 패턴 재시도를 허용하고, 재판정 내부의 게이지 불일치는 거부한다. [과거 자료 시험의 savedPlaybackReady](../../../../tests/historical_replay_compatibility.cpp#L341)는 `matched()`를 요구하는 별도 비교값이다. 이 값으로 실제 메뉴가 열리는지 판단하면 차이를 표시하며 재생하는 경우를 놓친다.

[원본 파일 없이 DB에서 다시 연 단곡 11건](evidence.md#facts-only)은 저장 결과의 지문과 판정 수, 게이지 이력이 모두 남았다. 기존 상세를 열기 어려울 때에는 이 값을 읽는 결과 보기를 추가할 수 있다. 프로필에 요약만 남은 옛 형식은 판정 이력까지 있다고 가정하지 않는다.

### 당시 규칙을 별도로 재현할 때

현재 [규칙 식별자](../../../../src/scene/play/GameplayRuleset.h#L67)는 LR2 5와 Beatoraja 4다. [구형 입력 허용 목록](../../../../src/replay/ReplaySetup.cpp#L74)은 점수 모델 `asobmashow-v1`에 더해 LR2 3·4의 `lr2-v1`·`lr2-gauge-v1`, Beatoraja 2·3의 `bms-rank-v1`·`beatoraja-profile-gauge-v2`를 대조한다. 이 조건을 통과한 옛 입력에는 [현재 규칙을 다시 구성](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L177)하고 [실행용 판정창·게이지를 별도로 전달](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L520)한다. [회귀 시험](../../../../tests/replay_playback_driver_tests.cpp#L361)도 이때 저장한 연주 정보가 변하지 않는지 본다. 구버전 번호가 남아 있다는 사실만으로 과거 판정 알고리즘까지 실행됐다고 볼 수 없다.

[10키 PMS의 시험용 판독기](evidence.md#pms)는 현행 파서의 파일명 없는 입력 방식만으로 관전용 채보와 결과 상세를 재현했다. BRD가 사라진 뒤에는 DB에서 읽은 난수 설정으로 상세만 복구했다. 같은 이름의 파일로 교체한 경우에는 양쪽 모두 원래 채보인지 확인하는 검사에서 걸러졌다.

**제안하는 추가 선택지는 ‘당시 규칙으로 관전’이다.** 기존 재생과 별도로 다음 조건을 둔다.

1. 결과 지문, 파일 소유자·경로·크기·해시, 입력 순서·범위, 채보 해시와 키 수, RANDOM 선택, LN, 양쪽 배치와 시드를 확인한다. [저장한 설정과의 비교](../../../../src/replay/ReplaySetupProvenance.cpp#L89)는 그대로 거친다. 당시 파서가 필요한 경우 해당 파서로도 저장된 채보 신원과 노트 연결을 확인해야 한다. 판정 버전에서 파서 버전을 추측하거나 점수가 비슷한 다른 채보를 대입하지 않는다.
2. 규칙이 실제로 바뀌는 새 연주부터 판정 버전을 올리고 직전 버전도 정확한 모델 조합으로 읽을 수 있도록 남긴다. 관전용 구현은 저장한 판정창·후보 선택·게이지 TOTAL·코스 제약과 해당 세대의 입력 처리 순서를 함께 사용한다. 판정창만 복사해도 당시의 동시 입력·지뢰·LN 소진 방식까지 복원되지는 않는다. 새 파일에 파서와 배치 알고리즘의 세대를 기록한다면 구형에서 빠진 값은 ‘미상’으로 둔다.
3. 옛 구현과 고정한 과거 입력으로 노트 대응, 곡별 판정·통과 수·게이지 이력, 코스 누적값과 마지막 종료 이유를 비교한다. 확인된 범위만 당시 규칙으로 표시한다. 당시 구현이 없으면 정상적으로 검증을 마친 현재 규칙 재생을 유지하고, 재현할 수 없는 차이는 표시한다. [현재 정책 생성기](../../../../src/scene/play/GameplayRulesetPolicy.cpp#L147)의 규칙 검사를 전역으로 느슨하게 바꾸지 않는다.
4. 이 **추가 경로에만** 관전 전용 상태를 붙이고 일시 정지·재시작·다음 곡·결과 다시 보기까지 전달한다. [관전의 저장 차단](../../../../src/practice/PracticeResultFlow.cpp#L6)과 [결과 저장 분기](../../../../src/scene/play/GamePlayScene.cpp#L7275)를 모두 확인한다. 여기서 만든 임시 점수로 시도·최고 기록·목표·보상·IR를 추가하거나 기존 증거를 교체하지 않는다. 새로 직접 연주할 때는 현행 검사를 거쳐 새 시도 ID를 만든다. [기존 LR2 4의 IR 상태](../../../../src/ResultRecordSummary.cpp#L404)는 제공자가 저장 당시 증거로 별도 검증한 경우에 보존되며 관전 성공 여부로 부여되지 않는다.

## BRD를 읽을 수 있는 범위와 숫자 검사

[V17](../replay.md#v17)에서는 서로 다른 세 종류의 버전을 구분해야 한다.

| 위치 | 현재 의미와 주의점 |
| --- | --- |
| DB의 `modern_replay_files.codec_version` | [코덱 상수](../../../../src/replay/BeatorajaReplayCodec.h#L53)는 3이다. [단곡](../../../../src/replay/ChartReplayContext.cpp#L161)·[코스](../../../../src/replay/CourseReplayContext.cpp#L185)·[파일 작업](../../../../src/replay/ReplayFileActionService.cpp#L31)이 상수와 비교한다. [프로필 복사](../../../../src/replay/ReplayProfileTransfer.cpp#L94)는 미지원 코덱의 파일을 생략한다. 단순히 상수를 4로 바꾸면 정상 3의 재생과 복사가 함께 영향을 받는다. |
| BRD의 `asobmashow.schemaVersion` | [인코더](../../../../src/replay/BeatorajaReplayCodec.cpp#L1009)는 중단 여부를 기록하지 않은 경우 3, `aborted`가 명시된 경우 거짓이어도 4를 쓴다. [읽기](../../../../src/replay/BeatorajaReplayCodec.cpp#L1151)는 4에서 이 필드를 요구하고 3에서 필드가 함께 오면 거부한다. 둘 다 참조 코덱 3으로 읽는다. |
| `setup.ruleset.version` | 판정 세대를 나타낸다. [규칙과 입력 검증](../../../../src/replay/BeatorajaReplayCodec.cpp#L1175)이 성공해야 한다. 파일 확장 버전으로 판정 세대를 대신 정할 수 없다. |

숫자 검사 강화에는 코덱 번호를 바꿀 필요가 없다. [공통 판독기](../../../../src/replay/BeatorajaReplayCodec.cpp#L403)는 현재 형 변환을 먼저 한다. [합성 실험](../probes/rpl_codec.cpp)에서 3.5가 3, 레인 0.5가 0, 4,294,967,299가 이 환경에서 3으로 읽혔다. 기존 DB의 검증된 파일이 실제로 이런 값을 담았다는 증거는 없다. 필수·선택 정수, [기본 필드](../../../../src/replay/BeatorajaReplayCodec.cpp#L773), [RANDOM 배열 원소](../../../../src/replay/BeatorajaReplayCodec.cpp#L902)를 변환 전에 대상 부호와 범위까지 검사한다. [레인 배열](../../../../src/replay/BeatorajaReplayCodec.cpp#L519)처럼 소수를 정수로 자르지 않고, 터치 좌표처럼 실수인 필드는 별도 규칙으로 읽는다. 잘못된 숫자를 미지원 버전으로 취급해 다른 형식으로 자동 재생하지 않는다.

### 외부 Beatoraja 자료

- **코덱과 메뉴의 차이.** [BRD 읽기](../../../../src/replay/BeatorajaReplayCodec.cpp#L1324)는 gzip으로 압축한 JSON 단곡 객체 또는 코스 배열을 받는다. [기본 필드](../../../../src/replay/BeatorajaReplayCodec.cpp#L861)인 `sha256`·`mode`·`gauge`를 읽는다. `mode`는 [LN 종류 0·1·2](../../../../src/replay/BeatorajaLongNoteMode.h#L22)이고 키 수는 곡별로 외부에서 지정한다. 현재 [레이아웃 목록](../../../../src/replay/ReplayKeyMode.h#L25)은 4·5·6·7·8·9·10·14·24·48키다. [기본 keyinput](../../../../src/replay/BeatorajaReplayCodec.cpp#L336)은 Base64URL과 gzip을 풀어 부호 있는 키 코드 1바이트와 시각 8바이트를 단위로 읽는다. 파일명이나 확장자만으로 일반 JSON·임의 키 배치를 받아들이는 경로는 확인되지 않았다.
- **기본 정보만 있는 파일.** [확장이 없는 경우와 정상 정수인 미지원 확장](../../../../src/replay/BeatorajaReplayCodec.cpp#L1079)은 신뢰할 수 있는 곡별 종료 시각이 있어야 기본 정보로 읽을 수 있다. [버전 999 시험](../../../../tests/beatoraja_replay_codec_tests.cpp#L831)의 단곡은 `unsupportedAsoExtension`과 `stockOnly`가 함께 참이다. 실제 저장 결과를 여는 [단곡](../../../../src/replay/ChartReplayContext.cpp#L181)과 [코스](../../../../src/replay/CourseReplayContext.cpp#L205)는 종료 시각 배열을 채우지 않고 미지원 확장을 거부한다. [ImportedStockBrd 정책](../../../../src/replay/ReplayCapabilities.cpp#L56)은 검증된 외부 파일에 관전·공유·복사·삭제·프로필 전송을 허용한다. 모든 외부 파일을 메뉴에서 가져올 수 있다는 뜻은 아니다.
- **기본 정보로 재생하는 한계.** [판독기가 채우는 값](../../../../src/replay/BeatorajaReplayCodec.cpp#L893)은 현행 Beatoraja·배속 100%·후보 선택 `Lowest`다. [곡별 출처](../../../../src/replay/BeatorajaReplayCodec.cpp#L1399)가 섞인 코스에서 기본 정보만 읽은 곡은 뒤 휴식을 0으로 둔다. 이 기본값을 당시의 정확한 설정으로 단정할 수 없다.
- **보존할 과거 표기.** 기본 구조를 먼저 읽은 뒤 지원하는 확장이 있으면 [확장의 채보·옵션·배치 정보가 우선](../../../../tests/beatoraja_replay_codec_tests.cpp#L802)한다. 입력 전 구간의 눌림을 0초에 모으는 [기본 형식 변환](../../../../src/replay/BeatorajaReplayCodec.cpp#L240)은 음수 시각을 포함한 원래 입력과 다를 수 있다. [기존 DP 2P의 전체 번호와 플레이어별 번호](../../../../src/replay/BeatorajaReplayCodec.cpp#L834), [알려진 키보드 휠 표시 행](../../../../src/replay/BeatorajaReplayCodec.cpp#L811), [초기 설정에서 상속하는 옛 레인 커버](../../../../tests/beatoraja_replay_codec_tests.cpp#L866)는 계속 읽는다. 이미 지원하던 표기를 새 유효성 검사로 밀어내지 않도록 별도 대조군으로 둔다.
- **향후 외부 관전 경로.** 외부 자료에 일치하는 채보와 분기, 키 수, 확정 가능한 종료 범위가 있을 때 기본 정보만으로 관전한 사실을 알린다. [크기·깊이·개수 제한](../../../../src/replay/ReplayLimits.h#L13)과 [입력·스크래치 인계 순서](../../../../src/replay/ReplayPlayback.cpp#L69)를 검증하고 원본 바이트를 유지한다. 해당 BRD를 유사한 로컬 결과의 누락 파일로 채택하지 않는다. 추후 참조 코덱을 늘릴 때는 쓰는 버전과 읽을 수 있는 버전 목록을 나누고 [목적지 검증](../../../../src/replay/ReplayProfileTransfer.cpp#L174)까지 같은 목록과 원래 메타데이터를 사용한다.

## 관전 결과와 재판정 결과가 다른 사례

[기존 관전 실험](../probes/pb_watch.cpp)은 이미 재판정에 성공한 동일 이벤트를 장면에 전달했다. 다음 수정은 BRD나 과거 공식 점수를 변환하지 않고 관전 처리에 적용할 수 있다. 과거 관전 화면의 오류를 당시 규칙으로 등록할 근거는 없다.

| 사례 | 관전에서 바뀌어야 하는 처리 | 기존 실험에 추가할 확인 |
| --- | --- | --- |
| [Q02](../playback.md#q02) LR2 동시 입력 | [시뮬레이션](../../../../src/scene/play/GameplaySimulation.cpp#L379)이 한 번의 갱신을 마친 위치를 메모리의 이벤트 묶음에 표시한다. [이벤트마다 하는 실패 확정](../../../../src/scene/play/GamePlayScene.cpp#L9042)은 그 경계에서만 한다. | HAZARD 실패와 뒤 레인 PGREAT가 같은 갱신이면 EX 2·통과 2를 유지한다. 같은 영상 프레임에 들어온 별개 갱신을 하나로 합치지 않는다. |
| [Q03](../playback.md#q03) 지뢰 | [결과 재구성](../../../../src/ReplayResultStateBuilder.cpp#L274)과 같이 지뢰 피해를 [모든 게이지에 한 번 적용](../../../../src/scene/play/GameplayScoreState.h#L863)하고 표본을 추가한다. | 피해 30 사례의 HARD 50과 NORMAL 이력 4개, 직전 PGREAT의 표본, 자동 전환·다음 곡 시작값을 비교한다. |
| [Q04](../playback.md#q04)·[Q05](../playback.md#q05) PMS BAD | [소진 여부와 채점 여부](../../../../src/scene/play/GameplaySimulation.cpp#L2091)를 분리한다. 다시 칠 수 있는 단타와 LN 시작점 BAD는 채점하고 누름 상태를 바꾸지 않는다. 실제로 소진한 CN 끝점은 [통과 수에 명시적으로 반영](../../../../src/scene/play/GameplaySimulation.cpp#L299)한다. | 시작 BAD 뒤 성공·만료를 나누고, 끝점 BAD는 EX 2·BAD 1·통과 4를 확인한다. [기본 인수](../../../../src/scene/play/GameplayScoreState.h#L619)만으로 모든 PMS BAD를 일괄 처리하지 않는다. |

[Q06](../playback.md#q06)·[Q07](../playback.md#q07)은 누름 표시와 그래프를 고친다. [Q08](../playback.md#q08)은 ‘오디오 갱신이 있었으나 음량 변화 없음’과 ‘갱신 정보 자체가 없음’을 구분해야 [기존 키음 계산](../../../../src/scene/play/ReplayKeysoundSchedule.cpp#L110)이 유지된다. [Q09](../playback.md#q09)·[Q10](../playback.md#q10)의 임시 배열을 줄이거나 [Q11](../playback.md#q11)의 관전 설정을 이어받을 때도 저장한 입력과 판정 세대는 바꾸지 않는다.

## 코스에서 점수만 남은 두 경로

[Q12](../playback.md#q12)와 [Q13](../playback.md#q13)은 저장 실패 시점이 다르다. [합성 코스](../probes/pb_modes.cpp)에서 두 경로 모두 기존 시도에 EX 8의 코스 점수 한 행과 BRD 참조 0개가 남았다. `ReplayNotAttached`는 파일이 연결되지 않았다는 뜻이다. 여기에 판정 호환 모드를 적용해도 사라진 입력은 생기지 않는다.

1. **곡 전환 중 누락.** [직전 규칙과의 비교](../../../../src/replay/CourseContinuation.cpp#L74)가 Beatoraja 기본 7→5키·7→9키에서 실패하면 [해당 곡 입력을 비우고](../../../../src/scene/play/GamePlayScene.cpp#L6478) [전체 코스 첨부를 생략](../../../../src/replay/CourseReplayCapture.cpp#L46)한다. 제안은 공통으로 요청한 게이지와 이번 곡에 실제 적용한 게이지를 구분하는 것이다. [시뮬레이션](../../../../src/scene/play/GameplaySimulation.cpp#L115)처럼 직전 수치·실패 상태·콤보·최대 콤보를 이어받고, 규칙은 이번 곡에 맞춘다.
2. **캡처 후 누락.** 7→7키에서도 공통 `CourseDefault`와 [곡별 확정값](../../../../src/scene/play/GamePlayStartOptions.h#L605)을 [그대로 비교](../../../../src/replay/CourseReplayAgreement.cpp#L80)하면 [파일 연결만 생략하고 결과는 저장](../../../../src/replay/CourseReplayPersistence.cpp#L121)한다. [읽기도 같은 검사](../../../../src/replay/CourseReplayContext.cpp#L238)를 쓴다. 기존에 허용하던 같은 표기는 계속 읽고, 두 값이 다르면 공통값이 기본 설정인 경우에 한해 저장된 규칙과 해당 곡 키 수로 판정한 값인지 확인한다. [곡별 연주 정보와 BRD](../../../../src/replay/ReplaySetupProvenance.cpp#L101)는 정확히 일치해야 한다.

[게이지 결정 함수](../../../../src/scene/play/GameplayGaugeRules.cpp#L193)에 따르면 기본 LR2는 `CourseLR2`, 기본 Beatoraja는 [키 수별 규칙](../../../../src/scene/play/GameplayGaugeTypes.h#L339)을 사용한다. 명시한 `gauge_7k` 같은 제약은 그대로 적용한다. 알려진 구형 코스에는 [저장한 제약에서 현재 재판정용 게이지를 얻는 분기](../../../../src/replay/CourseReplayConsumer.cpp#L368)가 있으므로 원래 설정 비교와 실행용 값 계산을 분리한다. [마지막 곡의 값](../../../../src/replay/CourseReplayConsumer.cpp#L478)을 전체 코스의 요청으로 되돌려 쓰지 않도록 재시작·[영상의 실패 시각](../../../../src/ReplayVideoExporter.cpp#L4600)도 곡별로 비교한다.

[수정 전 코스 기록을 임시 후보판에서 두 번 열었다](evidence.md#courses). 기존 11건의 점수와 22개 스테이지가 그대로였고, 원래 첨부된 3개는 바이트가 같고 모두 관전 준비에 성공했다. 나머지 8건에는 처음부터 입력 파일이 없었다. 후보판에서 새로 연주한 11건은 모두 첨부되고 다시 열렸다. 혼합 키 4건에서 영상용 초기 게이지는 곡별로 넘겨야 했다.

검증은 7→5·9·24키와 역순, 7→7키, 명시 제약, LR2 기본, 중간 실패를 교차한다. 첫 곡부터 완료한 곡까지만 순서·휴식·배치·게이지와 콤보를 확인한다. 고친 버전의 새 시도는 정상적인 코스라면 BRD 참조 한 건이 생기고 재개방·관전·영상 준비까지 성공해야 한다. 과거 미첨부 행은 시도 ID·점수·첨부 0건을 유지한다.


## 경로가 바뀌어도 같은 곡을 여는 방법

### 코스 재시작과 새 패턴

[Q01](../playback.md#q01)의 [이동 실험](../probes/pb_path.cpp)에서 `before.bms`를 `moved.bms`로 옮긴 뒤 첫 재생 준비는 성공했다. [현재 선곡 경로](../../../../src/scene/CourseRecordActions.cpp#L37)에서 [해시·키 수·LN을 확인](../../../../src/replay/CourseReplayConsumer.cpp#L354)했지만, [재생 자료를 만들 때](../../../../src/replay/ReplayPlaybackMaterializer.cpp#L509) 저장 당시 경로로 덮어썼다. 준비한 객체를 한 번 꺼낸 뒤 [일시 정지 후 재시작](../../../../src/scene/play/GamePlayScene.cpp#L6042)과 [결과 다시 보기](../../../../src/scene/ResultScene.cpp#L4112)에서 옛 경로를 다시 연다.

**저장 경로를 수정하면 결과 지문이 달라진다.** [단곡의 경로](../../../../src/ModernResult.cpp#L229)는 [코스의 각 곡 지문 계산](../../../../src/ModernResult.cpp#L699)에도 들어간다. 곡 순번과 해시별로 검증한 현재 경로·폴더를 [재생 세션](../../../../src/replay/CourseReplayConsumer.cpp#L187)에 별도로 넘긴다. 같은 채보가 코스에 반복되면 각 순번의 분기와 배치를 보존한다. 파일을 다시 열 때는 신원을 재확인하고 옛 자리에 생긴 다른 곡은 [현재 신원 검사](../../../../src/scene/play/GameplayRulesetPolicy.cpp#L120)에서도 거부된다. [V11](../replay.md#v11)의 재파싱을 줄일 때도 옵션은 한 번만 적용한다. [V19](../replay.md#v19)의 음원·배경은 그 분기에 맞게 다시 준비한다.

[V23](../replay.md#v23)의 [새 패턴 재시도](../../../../src/PlayOptionUtils.h#L784)는 동일 경로에 놓인 다른 5키 채보까지 14키 결과에서 열었다. 새 연주에는 원본 해시와 적용 가능한 모드를 확인하되, 같은 파일의 새 RANDOM 분기에서는 노트 수가 달라질 수 있다. [저장 결과를 열 때의 최대 점수 검사](../../../../src/ModernResultRecallBuilder.cpp#L103)는 당시 분기를 재현할 때 유지한다. [V24](../replay.md#v24)처럼 원본을 찾지 못하면 기존 결과를 열어 두고 재시도 실패를 알린다.

### BRD 없는 DP 결과와 FLIP

[V25](../replay.md#v25)의 [14키 합성 결과](../probes/rpl_recall.cpp)는 FLIP이 참이고 재시도 데이터가 없었다. [채보와 결과만 복원](../../../../src/ModernResultRecallBuilder.cpp#L251)하면 첫 노트는 레인 0, FLIP을 적용한 대조군은 8이다. 여기까지는 실험에서 확인했다. [일반 재시도](../../../../src/scene/ResultScene.cpp#L2143)가 표시용 채보를 재사용해 [FLIP 값은 복사](../../../../src/scene/ResultScene.cpp#L3700)하고 [실제 교체를 건너뛰는 경로](../../../../src/scene/ResultScene.cpp#L3741)는 코드에서 확인했다. 이후 새 BRD를 저장하고 [다시 열 때 FLIP을 적용](../../../../src/PlayOptionUtils.h#L452)하면 배치가 어긋날 수 있다. [후속 합성 실험](evidence.md#flip)은 버튼을 누른 뒤의 상태를 구성해 새 시도를 시뮬레이션하고 실제 BRD로 저장·재개방했다. 교환을 생략하거나 두 번 하면 EX 10이 관전 재판정에서 0으로 바뀌고 한 번 하면 10을 유지했다. 실제 버튼·장치 입력은 검증이 남았다.

- 새 연주를 준비할 때 표시용 원본인지 옵션 적용이 끝난 채보인지 명시한다. 원본에 확정된 FLIP과 양쪽 배치·시드를 정해진 순서로 한 번 적용한다. BRD 정상·사용자 삭제·첫 저장부터 미첨부를 나눠 실제 레인과 새 BRD를 다시 연 레인이 같은지 확인한다.
- [U11](../results.md#u11)의 옵션·시드 표시는 [점수에 남은 정보](../../../../src/ResultRecordFormatting.h#L69)로 복원한다. 이 정보만으로 같은 패턴 재시도 권한을 추가하지 않는다. 과거에 잘못 표시된 연주를 정상 FLIP과 구분할 증거가 없다면 일괄 교환하거나 점수가 맞는 쪽을 골라 원본을 수정하지 않는다. 검증에 성공한 기존 재생과 차이 표시를 유지한다.
- [U05](../results.md#u05)의 BP는 [BAD + POOR + KPOOR + 전체 노트 수 − 통과 수](../../../../src/ModernResult.cpp#L334)로 저장한다. 저장값이 있으면 우선한다. 없는 결과는 [복원할 때 통과 수를 전체로 놓는 처리](../../../../src/ModernResultRecallBuilder.cpp#L185)만으로 실제 통과 수를 알 수 없다. 판정 합과 계산 한계를 표시하고 [지문에 조건부로 포함되는 BP](../../../../src/ModernResult.cpp#L250)를 소급 기입하지 않는다.

## BRD 파일명과 저장 결과의 연결

[V03](../replay.md#v03)의 [합성 코스](../probes/rpl_course.cpp)에서는 일반 코스의 13번째 파일을 삭제한 뒤 같은 곡의 LN 고정 코스 첫 결과를 저장할 수 없었다. [단곡은 해시 전체](../../../../src/replay/BeatorajaReplayPath.cpp#L82)를 쓰지만 [코스는 각 해시 앞 10자와 제약 번호](../../../../src/replay/BeatorajaReplayPath.cpp#L117)를 결합한다. [이력 0은 생략하고 양수는 밑줄 뒤에 붙인다](../../../../src/replay/BeatorajaReplayPath.cpp#L182). 일반 이력 12와 [LN 제약 12](../../../../src/CourseConstraintUtils.h#L86)의 이력 0이 모두 `replay/aaaaaaaaaabbbbbbbbbb_12.brd`가 된다.

[예약](../../../../src/repositories/ReplayRepositorySchema.cpp#L731)과 [확정 참조](../../../../src/repositories/ReplayRepositorySchema.cpp#L705)는 테이블별로 경로가 유일하다. [기존 예약을 재사용](../../../../src/repositories/ReplayRepositoryModernResults.cpp#L1748)하거나 [같은 기본 이름의 다음 순번만 선택](../../../../src/repositories/ReplayRepositoryModernResults.cpp#L1756)하면 다른 이름의 [삭제 표시](../../../../src/repositories/ReplayRepositoryModernResults.cpp#L3038)를 놓친다. [파일이 이미 있을 때의 재시도](../../../../src/replay/ReplayFileAssociationCoordinator.cpp#L192)도 빈 경로에 남은 참조를 해결하지 못한다. [결과 삽입까지 롤백](../../../../src/repositories/ReplayRepositoryModernResults.cpp#L2604)된 경우 BRD만으로 공식 결과를 복원할 수 없다.

**새 예약부터 바꾼다.** 기존 경로·순번·삭제 표시는 그대로 둔다. 쓰기 트랜잭션 안에서 두 테이블 전체의 상대 경로를 확인하고 충돌하면 이번 이름의 다음 빈 순번을 찾는다. 파일 설치도 덮어쓰기 없이 제한된 횟수만 재시도한다. 옛 예약이 이미 충돌하면 시도 ID·소유한 파일의 해시와 크기·코덱을 대조하고 그 작업의 소유가 확인된 경우에만 예약을 정리한다. [기존 파일과 소유가 불명확한 파일](../../../../src/replay/ReplayFileAssociationCoordinator.cpp#L234)은 남긴다. 설치 전이라 소유 정보가 아직 없는 예약은 해당 시도의 미사용 예약만 해제하고 실제 파일은 지우지 않는다. 첨부 경로만 확보하지 못했고 결과 자체의 검증이 끝났다면 결과와 점수 대기는 저장한다. 시도 ID나 결과 내용 자체의 충돌은 계속 막는다. 제약 10~14와 일반 이력을 양방향으로 저장하고, 삭제 뒤와 예약 직후 재시작에서도 경로당 소유자가 하나인지 검사한다.

[V09](../replay.md#v09)·[V10](../replay.md#v10)의 단축키는 [코스 제약을 먼저 적용](../../../../src/scene/CourseGameplaySessionBuilder.cpp#L19)한 뒤 저장 때와 동일한 [타입 미지정 LN·백스핀 조건](../../../../src/replay/BeatorajaLongNoteMode.h#L31)으로 조회한다. [개인 LN에 CN을 강제한 경우](../probes/rpl_slots.cpp)에는 `Caaaaaaaaaa_13.brd`가 맞다. [현재 조회](../../../../src/music_select/MusicSelectReplaySlots.cpp#L67)의 접두사 오류를 고치기 위해 파일을 옮길 필요가 없다. 경로로 한 건을 찾더라도 [소유 결과와 이름·순번의 일치](../../../../src/replay/ReplayReferenceAgreement.cpp#L75)와 삭제 표시를 확인한다. 슬롯과 전체 이력은 별개다. 원하는 슬롯이 없으면 [일반 연주로 넘어가는 경우](../../../../src/scene/MainMenuShortcuts.cpp#L144)를 막고 기록 목록을 안내한다.

## 재시작할 때 복구할 것

### 점수 반영 대기와 첨부 실패

[V01](../replay.md#v01)의 [기존 단곡 대기 행](../../../../src/repositories/ReplayRepositorySchema.cpp#L764)에는 `attempt_id`와 고유한 `modern_chart_result_id`가 있다. [복구 시도 횟수순 조회](../../../../src/repositories/ReplayRepositoryModernResults.cpp#L3574)는 실패 후 순서가 바뀐다. [처음 센 개수](../../../../src/replay/ChartReplayPersistence.cpp#L310)까지 읽었다고 모든 행을 처리한 것은 아니다. [합성 257건](../probes/rpl_pending.cpp) 중 첫 행만 충돌하고 마지막 행에 이전 실패 2회가 있으면 첫 행이 두 번, 마지막은 한 번도 호출되지 않았다.

[코스 복구](../../../../src/replay/CourseResultPersistence.cpp#L229)처럼 마지막으로 읽은 결과 ID를 기준으로 다음 묶음을 가져온다. 시작할 때 상한 ID를 정하고 기존 행의 실패 횟수는 보존한다. 이번에 충돌해도 다음 ID로 진행하고 다음 시작에서 다시 시도한다. 새 점수를 반영했거나 같은 내용이 이미 있음을 확인했을 때만 두 ID로 대기를 해제한다. 점수 반영 직후 승인 전에 중단해도 같은 시도를 두 번 집계하지 않아야 한다. [기존 300건 시험](../../../../tests/chart_replay_persistence_tests.cpp#L736)에 위 사례를 추가해 저장 256건·충돌 1건·미방문 0건을 확인한다.

[V04](../replay.md#v04)의 [코스 저장 영수증](../../../../src/replay/CourseResultPersistence.cpp#L155)은 점수 승인 충돌 뒤에도 남을 수 있다. 화면에는 저장 전 충돌, 결과가 남은 시도의 점수 반영 상태, 파일 첨부 여부를 구분해 보여 준다. [V05](../replay.md#v05)처럼 [단곡](../../../../src/replay/ChartReplayPersistence.cpp#L179)·[코스](../../../../src/replay/CourseReplayPersistence.cpp#L162)에서 첨부 실패 뒤 점수 쓰기도 실패했다면 재시작 때 복구할 자료는 점수뿐이다.

### 삭제 요청을 마무리할 때

[V12](../replay.md#v12)에서 [사용자가 삭제할 때 확인한 파일](../../../../src/replay/ReplayFileActionService.cpp#L214)이 저장 당시와 다를 수 있다. [격리 폴더 이름](../../../../src/replay/ReplayFileStore.cpp#L483)은 실제 관측한 상대 경로·해시·크기·코덱으로 만들지만, [시작 시 정리](../../../../src/replay/ReplayProfileReconciliation.cpp#L17)는 원래 참조를 쓴다. [4바이트에서 6바이트로 바뀐 실험](../probes/rpl_cleanup.cpp)에서는 격리 직후 중단하자 두 번 정리해도 6바이트가 남았다.

1. 이후 스키마에서 삭제 작업용 표를 추가한다. 기존 참조와 같은 트랜잭션에서 삭제 표시를 남기고 대상 ID·관측 정보·진행 상태를 기록한다. 원본 파일 정보는 유지한다. [관측된 빈 파일](../../../../src/replay/ReplayFileStore.cpp#L192)은 크기 0을 허용하되 ‘확인하지 못함’과 구분한다.
2. 재시작 때 같은 작업의 격리 파일과 원위치를 확인한다. 관측값이 맞는 파일만 제거하고 정리와 디렉터리 동기화가 끝난 뒤 작업을 완료한다. 새로 들어온 다른 파일과 기존 삭제 표시는 보존한다. [V02](../replay.md#v02)처럼 양쪽에 파일이 없으면 [빈 폴더 생성](../../../../src/replay/ReplayFileStore.cpp#L1061)과 실삭제 집계를 생략한다.
3. 과거 삭제에는 관측 정보가 없다. 저장 당시 정보와 대조해 소유를 확인할 수 있는 경우만 자동 정리한다. 확인할 수 없는 옛 격리 폴더를 경로 모양으로 일괄 제거하거나 성공으로 집계하지 않는다. [V13](../replay.md#v13)의 [64MiB 초과 파일](../../../../src/replay/ReplayFileStore.cpp#L453)은 관측 해시도 없으므로 사유와 경로를 안내한다. 교체 파일 보호와 재생 크기 상한을 유지한다.

## 연습 프리셋의 이전 구간

[V06](../replay.md#v06)은 [스키마 1](../../../../src/practice/PracticePresetStore.h#L13)을 유지하면서 고칠 수 있다. [다른 이름으로 저장](../../../../src/practice/PracticePresetStore.cpp#L649)할 때 [새 구간의 끝을 읽기 상한으로 전달](../../../../src/practice/PracticePresetStore.cpp#L390)해 [기존 범위까지 제한](../../../../src/practice/PracticeConfiguration.cpp#L991)한다. [120초 채보 실험](../probes/rpl_practice.cpp)에서 1~5초의 `Start`를 추가하자 기존 60~90초의 `Finish`와 `lastUsed`가 5~5초가 됐다.

새 설정은 파일이 없을 때만 `lastUsed`의 기본값으로 쓴다. 기존 파일은 다른 편집 경로처럼 새 구간의 제한 없이 읽고, 채보 전체 길이가 확인되면 편집한 항목의 범위를 검증한다. 나머지 ID·이름·배속·구간은 유지한다. [V07](../replay.md#v07)은 [UTF-8 128바이트](../../../../src/practice/PracticePresetStore.cpp#L41)라는 단위를 안내한다. [기존 판독 한도](../../../../src/practice/PracticePresetStore.cpp#L335) 안에서 정상적으로 저장한 옛 프리셋은 이름이 한글이거나 이모지를 포함해도 그대로 읽는다.

이미 잘렸다면 다음 저장 전 [같은 해시의 `.json.bak`](../../../../tests/practice_preset_store_tests.cpp#L118)에 이전 범위가 남아 있을 수 있다. 양쪽 원본을 보전한 채 채보 해시·스키마·프리셋 ID와 나머지 설정을 비교하고 복구 후보를 보여 준다. 선택한 구간만 되돌려 새 `Start`를 잃지 않게 한다. 백업은 [임시 파일로 분류](../../../../tests/practice_preset_store_tests.cpp#L207)되므로 다른 프로필에 남아 있다고 가정할 수 없다. 5~5초만으로 60~90초를 추론할 수 없다.

## 구형 SQLite의 요약 전환과 원본 보존

[V27](../replay.md#v27)과 [V28](../replay.md#v28)을 고치기 전에도 **버전 14 이전의 리플레이 상세는 이관 후 본 DB에 남지 않는다.** [현재 버전은 21](../../../../src/repositories/ReplayRepository.h#L523)이다. [경로 기반 준비](../../../../src/repositories/ReplayRepositorySchema.cpp#L3022)는 버전 0이면서 사용자 스키마가 없는 경우만 새 DB로 만들고, 기존 19 이상은 일반 이관으로, 그보다 오래된 DB는 임시 복사와 압축을 거쳐 처리한다. 버전 0이라도 기존 표가 있다면 내용을 확인해야 한다.

### 상세를 보존할 마지막 시점

[v2·v13 사본 대조](evidence.md#legacy)에서 이관 후 단곡·코스 요약은 남았다. 이관 후보에서 원시 테이블이 사라졌고 보존본에는 커밋된 WAL 내용과 함께 남았다.

[요약 전환](../../../../src/repositories/ReplayRepositoryLegacyMigration.cpp#L587)은 구형 단곡·코스의 원래 ID와 헤더를 `legacy_chart_result_summaries`와 `legacy_course_result_summaries`에 보존한다. [IR 제출 영수증](../../../../src/repositories/ReplayRepositoryLegacyMigration.cpp#L484)은 소유 관계를 바꿔 복사한다. [아직 활성화되지 않은 구형 전용 제출](../../../../src/repositories/ReplayRepositoryLegacyMigration.cpp#L508)은 같은 시도의 `modern_chart_results` 행가 없으면 `legacy_result_cutover` 사유로 중지한다. 이후 [옛 점수 대기·코스 곡 연결·이벤트·터치·레인 커버·원래 헤더 표](../../../../src/repositories/ReplayRepositoryLegacyMigration.cpp#L521)를 제거한다. 이 단계가 지난 DB에서 요약만으로 당시 입력이나 코스 순서를 복구할 수 없다.

**제안은 이관 전에 원본을 별도로 보존하는 것이다.** 배타 잠금 아래 WAL 반영분을 포함한 일관된 SQLite 사본을 만들어 사용자 프로필에 귀속되는 전용 보관 위치에 읽기 전용으로 둔다. 원본 세대별 한 사본으로 제한하고 공간과 일치 여부를 확인한다. 사본 보존이 실패하면 본 DB 교체 전에 멈추고 원본을 유지한다. 정리 대상인 이관 임시 파일과 구분하고 보관 크기와 삭제 선택을 제공한다. 이 사본은 제출 대기를 실행하는 DB로 열지 않는다.

[버전 2 예시](../../../../tests/replay_legacy_migration_tests.cpp#L116)의 이벤트에는 노트 시각·판정·게이지·콤보·점수가 들어 있다. 모든 키의 실제 눌림과 해제를 복원할 수 있다고 가정하면 안 된다. 별도 판독기가 같은 프로필과 원래 단곡·코스 ID, 채보와 분기, 곡 순서와 휴식, 이벤트 순서·대상·범위를 확인한 경우에만 과거 이벤트를 보여 주는 관전을 제안한다. 원본이 없거나 정보가 부족하면 요약을 유지한다. 이 이벤트에서 공식 BRD나 제출 가능한 새 점수를 만들지 않는다.

### 중단 재개와 이관 비용을 줄일 때

- **V27.** [배타 잠금과 원본 복사](../../../../src/repositories/ReplayRepositorySchema.cpp#L2665) 후 [현재 버전보다 하나 낮은 표시](../../../../src/repositories/ReplayRepositorySchema.cpp#L2713)를 거쳐 설치와 WAL 체크포인트가 끝나면 21로 확정한다. [임시 파일 정리](../../../../src/repositories/ReplayRepositorySchema.cpp#L2443)는 정상적인 범위 종료에 의존한다. [버전 2 중단 실험](../probes/legacy_resume.cpp)에서 터치 60,001건의 본 DB는 살아 있었지만 재실행 성공 뒤 첫 사본과 부속 파일이 남았다. 작업 ID, 프로필과 원본 DB 식별 정보, 일관된 원본 시점, 원본·목표 버전, 소유한 임시 경로, 마지막으로 확정한 단계를 작은 복구 기록에 둔다. 다시 잠근 뒤 원본이 그대로이고 사본의 해당 단계가 검증된 경우에만 재개한다. 기존 복구 기록이 없거나 원본이 바뀌었다면 본 DB를 기준으로 처리한다. 파일명·버전 20만 보고 설치하거나 외부 사본까지 지우지 않는다. [단계별 실패 시험](../../../../tests/replay_legacy_migration_tests.cpp#L1468)에 연속 두 번 중단과 원본 변경을 추가해 원본 보존, 결과 ID·개수·영수증·외래 키, 작업 파일 수를 확인한다.
- **V28.** 버전 2는 [버전 4 미만에 추가하는 빈 코스 키](../../../../src/repositories/ReplayRepositorySchema.cpp#L2114)와 [5 미만에서 추가할 수 있는 NULL 시도 ID](../../../../src/repositories/ReplayRepositorySchema.cpp#L2136)를 색인한 직후 표를 지운다. [1만 건 실험](../probes/legacy_passes.cpp)에서 이 비용이 측정됐다. 실제 열과 관련 대기 작업이 모두 없는 스키마만 따로 검증해 바로 요약을 만든다. [현재의 중간 스키마 검사](../../../../src/repositories/ReplayRepositorySchema.cpp#L2337)를 일괄 생략하지 않는다. 시도 ID가 이미 있는 자료는 기존 제출·영수증 처리 경로에 남긴다. [버전 2 미만의 최대 콤보](../../../../src/repositories/ReplayRepositoryLegacyMigration.cpp#L329), [3 미만의 규칙 정보](../../../../src/repositories/ReplayRepositoryLegacyMigration.cpp#L236), [빈 코스 키](../../../../src/repositories/ReplayRepositoryLegacyMigration.cpp#L404)는 기존 방식대로 누락값과 `partial`로 보존한다. 통상 경로와 새 경로의 모든 요약 필드·IR 상태·순서를 대조한 뒤 불필요한 색인 두 개가 생성되지 않는지 확인한다.
