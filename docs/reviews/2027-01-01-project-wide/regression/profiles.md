# 프로필·시작 시 복구

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg31"></a>
## RG31 · 프로필 전환과 복구에 연속 실패한 뒤 설정을 닫으면 다시 연결할 수 없다

**P2 · 회귀 · 정적**

A에서 B로 전환하다가 A의 저장소나 서비스 복원도 실패하면 쓰기가 중단된다. 이때 설정을 닫았다 열면 새 컨트롤러의 목록 요청도 준비 상태 검사에 걸린다. 활성화 버튼이 없어 복구를 시도하는 함수에 들어가지 못한다. 이전 설정 화면의 목록이 남아 있을 때는 제외된다.

**수정과 검사**  기록 쓰기 차단은 유지한 채 검증된 이전 소유자 재연결을 목록과 독립적으로 제공한다. 설정을 재생성하고 일시적 실패를 해제한 뒤 A에만 저장되는지 확인한다.

[context.h L983](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/context.h#L983) · [ProfileSessionCoordinator.cpp L199](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ProfileSessionCoordinator.cpp#L199) · [ProfileSettingsControllerContext.cpp L14](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ProfileSettingsControllerContext.cpp#L14) · [SettingsSceneProfiles.cpp L642](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneProfiles.cpp#L642)

<a id="rg32"></a>
## RG32 · 중단된 복제 후 원본이 바뀌어도 같은 이름 요청은 예전 사본을 반환한다

**P2 · 신규 · 실행**

설치 후 완료 표시를 지우기 전에 중단한 상태로 두고 원본에 과거 기록 한 건을 추가했다. 같은 이름은 복구 메시지와 함께 이전 사본 0건을, 새 이름은 1건을 반환했다. 복구 자체는 의도된 동작이나 원본이 같은 ID로 교체된 뒤 새 요청도 구별할 수 없다. 다른 사용자 ZIP 교체는 코드로 확인했다.

**수정과 검사**  원본 세대와 복제 작업 ID로 복구와 새 요청을 구분한다. 이전 사본은 보존한다. 원본 불변·기록 추가·같은 ID로 교체한 세 경우 각각에서 복구 대상과 새 사본의 기록을 확인한다.

[PlayerProfileManager.cpp L1635](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/PlayerProfileManager.cpp#L1635) · [PlayerProfileManager.cpp L2110](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/PlayerProfileManager.cpp#L2110) · [PlayerProfileManager.cpp L2365](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/PlayerProfileManager.cpp#L2365)

재현 코드　[profile_recovery.py](probes/profile_recovery.py) · [관측값](probes/observations.md#profile-recovery)

<a id="rg33"></a>
## RG33 · 복구 중인 사본 하나가 다른 이름의 복제까지 막는다

**P3 · 회귀 · 실행**

A를 X로 복제하다 완료 표시를 남긴 뒤 X의 리플레이 DB만 임시로 치웠다. X의 이름을 확인하기 전에 전체 프로필을 검증하므로 A에서 Y를 만들 때도 X의 파일 누락 오류로 실패했다.

**수정과 검사**  복구 표시에서 요청 대상을 먼저 확인하고 그 사본만 검증한다. X는 손상 오류를 계속 알리고 Y는 정상 복제되는지 확인한다.

[PlayerProfileManager.cpp L2116](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/PlayerProfileManager.cpp#L2116) · [PlayerProfileManager.cpp L2118](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/PlayerProfileManager.cpp#L2118)

재현 코드　[profile_recovery.py](probes/profile_recovery.py) · [관측값](probes/observations.md#profile-recovery)

<a id="rg34"></a>
## RG34 · 첫 보충 작업이 잠금에 걸리면 구형 플레이 시간이 계속 빠진다

**P3 · 회귀 · 실행**

v12 점수 DB와 새 기록 33초·이전 기록 12초를 준비했다. 스캔 완료 직후 다른 연결이 잠근 상태로 조회하면 33초였다. 잠금을 풀고 다시 조회해도 33초이고 다음 스캔 완료 뒤에야 45초가 됐다. 성공 전 스캔 번호를 소비한다.

**수정과 검사**  성공 또는 정상 대기일 때만 완료 번호를 기록한다. 일시적 잠금은 짧은 지연 후 다시 시도한다. 새 스캔·재연결 없이 일반 조회로 45초가 되는지 검사한다.

[ScoreRepository.cpp L243](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ScoreRepository.cpp#L243) · [ScoreRepository.cpp L251](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ScoreRepository.cpp#L251)

재현 코드　[profile_recovery.py](probes/profile_recovery.py) · [관측값](probes/observations.md#profile-recovery)

<a id="rg35"></a>
## RG35 · 전환 실패 뒤 기존 사용자의 원격 점수 사본이 반영되지 않는다

**P3 · 회귀 · 정적**

IR 원격 사본 커밋과 점수 반영 사이에 취소된 뒤 전환과 원상복구가 모두 실패한다. A를 재연결하는 서비스 콜백 시점에는 복구 중 표시가 남아 있어 같은 소유자의 반영도 거절된다. B가 여전히 유효하지 않으면 A의 점수가 다음 재활성화·동기화·재시작까지 오래된 상태로 남을 수 있다.

**수정과 검사**  외부 요청은 계속 차단하고 소유자와 두 DB를 확인한 뒤 복구 완료 시 로컬 반영을 다시 실행한다. 세대가 다른 두 DB에서 대상 전환이 재차 실패해도 A의 점수만 갱신되는지 검사한다.

[ProfileSessionCoordinator.cpp L147](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ProfileSessionCoordinator.cpp#L147) · [context.h L983](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/context.h#L983) · [context.h L1271](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/context.h#L1271) · [IrSubmissionService.cpp L792](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ir/IrSubmissionService.cpp#L792)
