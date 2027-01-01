# 기록·리플레이·코스

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg01"></a>
## RG01 · 구형 10키 PMS로 G-Battle을 마치면 새 기록을 다시 열 수 없다

**P1 · 신규 · 실행**

LR2 v4의 10키 BRD를 불러오고 복원된 채보로 새 판을 시작한다. 새 결과는 v5·10키로 저장되지만 파일명 없이 읽던 매핑은 v4에만 적용된다. 저장소를 닫았다 다시 열면 같은 파일이 9키가 되어 관전과 상세 조회가 모두 거부됐다. 원래 10키 기록과 대조군인 9키 기록은 계속 열렸다.

**수정과 검사**  새 시도에 실제 매핑을 단계별로 보존한다. 표식 없는 과거 자료에만 기존 호환 규칙을 적용한다. 9키·10키 모두 저장 후 재개방, 첨부 없는 결과 조회, 다른 파일 거부까지 검사한다.

[PlayOptionUtils.h L682](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/PlayOptionUtils.h#L682) · [MusicSelectSceneRecords.cpp L210](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MusicSelectSceneRecords.cpp#L210) · [GamePlayStartOptions.h L642](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GamePlayStartOptions.h#L642) · [ChartReplayConsumer.cpp L90](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ChartReplayConsumer.cpp#L90) · [ModernResultRecallBuilder.cpp L137](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ModernResultRecallBuilder.cpp#L137)

재현 코드　[pms_battle.py](probes/pms_battle.py) · [관측값](probes/observations.md#pms-battle)

<a id="rg02"></a>
## RG02 · 구형 이벤트 하나의 끊긴 참조가 정상 리플레이까지 가린다

**P1 · 회귀 · 실행**

외래 키가 있는 v2 DB에 정상 기록 11과 부모 22가 없는 이벤트를 함께 뒀다. 이전 이관 코드는 두 번 모두 스키마 21을 열었다. 지금은 원본 보관 테이블까지 전체 외래 키 검사에 걸려 두 번 모두 v2로 롤백됐다. 점수 1234와 이벤트 두 개는 남아 있다. v14 전 이관이 대상이고 정상 대조군은 두 버전 모두 성공했다.

**수정과 검사**  이관 전부터 부모가 없던 보관 행을 원래 ID와 값 그대로 격리한다. 활성 행과 새 위반은 계속 검사한다. 이벤트와 코스 단계가 각각 끊긴 DB에서 정상 기록 조회와 재개방, 격리 행 보존을 확인한다.

[ReplayRepositoryLegacyMigration.cpp L538](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ReplayRepositoryLegacyMigration.cpp#L538) · [ReplayRepositoryLegacyMigration.cpp L632](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ReplayRepositoryLegacyMigration.cpp#L632) · [ReplayRepositorySchema.cpp L2330](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ReplayRepositorySchema.cpp#L2330) · [ReplayRepository.cpp L212](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ReplayRepository.cpp#L212)

재현 코드　[legacy_event.py](probes/legacy_event.py) · [관측값](probes/observations.md#legacy-event)

<a id="rg03"></a>
## RG03 · 잘못된 결과 ID 한 건이 정상 점수의 복구까지 막는다

**P2 · 회귀 · 실행**

싱글 점수 쓰기 세 건을 대기시킨 다음 두 번째의 소유 ID만 문자열로 바꿨다. DB는 열렸지만 첫 페이지의 최댓값에 정수를 요구해 복구 시도와 반영이 각각 3건에서 0건이 됐다. 이미 불완전한 DB에서 나타나며 정상 저장으로 이런 행이 생긴다는 증거는 없다.

**수정과 검사**  정수인 소유 ID만 페이지 경계 계산에 쓰고 잘못된 행은 진단과 함께 보존한다. 잘못된 값이 첫 행과 중간 행일 때 나머지 두 건이 정확히 한 번씩 반영되는지 검사한다.

[ReplayRepositoryModernResults.cpp L3744](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ReplayRepositoryModernResults.cpp#L3744) · [ReplayRepositoryModernResults.cpp L3779](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ReplayRepositoryModernResults.cpp#L3779) · [ChartReplayPersistence.cpp L306](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ChartReplayPersistence.cpp#L306)

재현 코드　[pending_recovery.py](probes/pending_recovery.py) · [관측값](probes/observations.md#pending-recovery)

<a id="rg04"></a>
## RG04 · 방금 저장한 결과에서 재시도하면 준비된 음원을 잃을 수 있다

**P2 · 회귀 · 실행**

저장 성공 직후에도 시도 ID가 생긴다. 결과 화면은 ID만 보고 기록 목록에서 열었다고 판단해 같은 패턴 재시도 때 음원을 다시 읽는다. 기존 코드의 추가 로드 0회가 1회로 늘었다. 따로 실제 Jukebox에서 준비된 WAV를 옮기고 다시 로드하자 성공을 반환했지만 재생 가능한 소리는 1개에서 0개가 됐다.

**수정과 검사**  열었던 화면과 준비된 음원의 소유 채보를 구분한다. 다시 읽어야 할 때는 현재 위치와 채보를 먼저 확인한다. 저장 성공·실패와 기록 목록 진입 각각에서 폴더 이동 뒤 재시도와 오류 복귀를 검사한다.

[ResultScene.cpp L3688](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultScene.cpp#L3688) · [ResultScene.cpp L3833](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultScene.cpp#L3833) · [GamePlayScene.cpp L7519](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GamePlayScene.cpp#L7519) · [Jukebox.cpp L3124](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/Jukebox.cpp#L3124)

재현 코드　[live_retry.py](probes/live_retry.py) · [retry_audio.py](probes/retry_audio.py) · [관측값](probes/observations.md#live-retry)

<a id="rg05"></a>
## RG05 · 과거 LR2 v4 상세 화면에서 재시도·구간 연습에 필요한 정책을 만들 수 없다

**P2 · 기존 · 실행**

10키 PMS의 상세 조회가 가능해져 이전부터 있던 제약이 드러났다. 재시도와 연습은 저장 당시의 v4를 새 판의 실행 규칙으로 요구한다. 실제 정책 함수는 9키·10키 모두 거부했다. 관전은 별도 정책으로 동작한다. 연습 화면 전환은 코드로 확인했다.

**수정과 검사**  채보 복원 규칙과 새 판의 실행 규칙을 분리한다. RG01의 매핑도 보존한다. 원본 점수·지문과 BRD를 바꾸지 않고 재시도와 구간 연습을 시작하는지 확인한다.

[ResultScene.cpp L3750](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultScene.cpp#L3750) · [ResultScene.cpp L3972](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultScene.cpp#L3972) · [ChartViewerScene.cpp L4530](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartViewerScene.cpp#L4530) · [GameplayRulesetPolicy.cpp L151](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GameplayRulesetPolicy.cpp#L151)

재현 코드　[pms_battle.py](probes/pms_battle.py) · [관측값](probes/observations.md#pms-battle)

<a id="rg06"></a>
## RG06 · 코스 다음 곡 로드에 실패하면 재시도까지의 휴식이 빠진다

**P3 · 신규 · 정적**

결과를 본 지 2초에 다음 곡으로 넘어가다가 음원 로드에 실패하고 10초 뒤 다시 진행한다. 새 실패 복귀 경로는 단계 인덱스만 되돌리고 휴식을 확정한 표시를 남긴다. 저장과 관전에는 실제 12초 중 2초만 남고 한 시간 상한도 다시 검사하지 않는다.

**수정과 검사**  실패 때 확정 표시를 되돌리거나 준비 성공 때 직전 진행 요청 시각을 확정한다. 실제 휴식 기록 함수와 가상 시계로 실패 뒤 재진입과 상한을 검사한다.

[ResultScene.cpp L3220](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultScene.cpp#L3220) · [ResultScene.cpp L3395](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultScene.cpp#L3395) · [ResultScene.cpp L3468](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultScene.cpp#L3468) · [CoursePlaySession.h L666](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/CoursePlaySession.h#L666)

<a id="rg07"></a>
## RG07 · 추가 판정 시각이 용량 경계를 넘기면 코스 첨부 전체를 잃을 수 있다

**P3 · 조건부 · 실행**

같은 세 단계 코스의 JSON이 입력만 둘 때 7,316바이트, 시각을 넣을 때 7,727바이트였다. 한도를 7,521바이트로 줄이자 전자는 재디코딩까지 성공했고 후자만 거부됐다. 개수 초과 시와 달리 최종 크기 초과 시 선택 정보를 빼고 재시도하지 않는다. 기본 256MiB 한도에서 실제 장시간 코스로 재현한 결과는 아니다.

**수정과 검사**  새 로컬 녹화가 용량만 초과했다면 선택 시각과 그 참조를 함께 뺀 형식으로 한 번 더 시도하고 정확도 저하를 알린다. 입력 원본과 점수를 보존하고 두 형식 모두 초과할 때의 안내를 검사한다.

[CourseReplayCapture.cpp L46](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/CourseReplayCapture.cpp#L46) · [ReplayPlayback.cpp L281](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayPlayback.cpp#L281) · [BeatorajaReplayCodec.cpp L1270](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/BeatorajaReplayCodec.cpp#L1270) · [CourseReplayPersistence.cpp L140](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/CourseReplayPersistence.cpp#L140)

재현 코드　[course_size.py](probes/course_size.py) · [관측값](probes/observations.md#course-size)

<a id="rg08"></a>
## RG08 · 난이도표를 다시 가져오면 예전 단축 코스의 기록을 찾을 수 없다

**P2 · 회귀 · 정적**

예전에는 A·제목만 있는 항목·C를 A·C로 저장했다. 새 가져오기는 세 자리를 유지하고 이전 구성을 `retired_difficulty_courses`에 보관하지만 앱에는 이 표를 읽는 경로가 없다. 동일 구성의 다른 활성 코스가 없으면 기본·스킨 선곡에서 모두 예전 결과와 리플레이로 들어갈 수 없다. B가 확인돼도 A·B·C는 별도 코스다.

**수정과 검사**  보관한 ID와 키로 읽기 전용 기록 목록을 제공한다. 저장 당시의 단계 순서·제약과 파일을 확인해 재생하고 새 코스의 기록과 분리한다. 동일 원본 자동 갱신과 B 보강을 모두 검사한다.

[DifficultyTableImporter.cpp L1017](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/DifficultyTableImporter.cpp#L1017) · [ChartRepositoryDifficulty.cpp L744](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ChartRepositoryDifficulty.cpp#L744) · [ResultRecordsLoader.cpp L21](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultRecordsLoader.cpp#L21) · [MusicSelectSceneRecords.cpp L42](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MusicSelectSceneRecords.cpp#L42) · [MusicSelectReplaySlots.cpp L64](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/music_select/MusicSelectReplaySlots.cpp#L64)
