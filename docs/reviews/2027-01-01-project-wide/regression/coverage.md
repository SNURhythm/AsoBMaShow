# 검토 범위와 중복 처리

[검토 요약](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

13개 검토 그룹이 원래 수정 목록과 실제 호출부를 독립적으로 검토했다. 85개 제보가 아래의 각 행에 한 번씩 등장한다. 같은 코드와 같은 증상을 보고한 항목은 번호 하나를 공유한다. 각 그룹의 제보 순서는 CSV의 `reviews` 열에서 그룹 이름 뒤의 숫자로 찾을 수 있다. 예를 들어 `archive6 catalog2`는 두 그룹의 제보가 같은 RG15를 가리킨다는 뜻이다.

| 그룹 | 검토 영역 | 제보 수 | 제보 번호순으로 연결한 결과 |
| --- | --- | ---: | --- |
| `archive` | 압축 파일·스캔 복구 | 7 | [RG16](archives.md#rg16) · [RG17](archives.md#rg17) · [RG18](archives.md#rg18) · [RG19](archives.md#rg19) · [RG14](archives.md#rg14) · [RG15](archives.md#rg15) · [RG20](archives.md#rg20) |
| `catalog` | 선곡·난이도표·목록 | 8 | [RG21](catalog.md#rg21) · [RG15](archives.md#rg15) · [RG22](catalog.md#rg22) · [RG08](records.md#rg08) · [RG23](catalog.md#rg23) · [RG18](archives.md#rg18) · [RG24](catalog.md#rg24) · [RG25](catalog.md#rg25) |
| `parser` | 채보 형식·뷰어 | 7 | [RG01](records.md#rg01) · [RG05](records.md#rg05) · [RG26](catalog.md#rg26) · [RG27](catalog.md#rg27) · [RG28](catalog.md#rg28) · [RG29](catalog.md#rg29) · [RG30](catalog.md#rg30) |
| `profile` | 프로필·기동 | 6 | [RG31](profiles.md#rg31) · [RG32](profiles.md#rg32) · [RG02](records.md#rg02) · [RG33](profiles.md#rg33) · [RG34](profiles.md#rg34) · [RG35](profiles.md#rg35) |
| `replay` | 저장·재생·코스 | 5 | [RG04](records.md#rg04) · [RG02](records.md#rg02) · [RG07](records.md#rg07) · [RG06](records.md#rg06) · [RG03](records.md#rg03) |
| `judge` | 판정·게이지·자동 연주 | 5 | [RG09](judgement.md#rg09) · [RG10](judgement.md#rg10) · [RG11](judgement.md#rg11) · [RG12](judgement.md#rg12) · [RG13](judgement.md#rg13) |
| `score` | 점수·목표·IR | 8 | [RG36](scores.md#rg36) · [RG66](media.md#rg66) · [RG37](scores.md#rg37) · [RG38](scores.md#rg38) · [RG39](scores.md#rg39) · [RG40](scores.md#rg40) · [RG41](scores.md#rg41) · [RG42](scores.md#rg42) |
| `input` | 입력·장치 | 8 | [RG43](input.md#rg43) · [RG44](input.md#rg44) · [RG45](input.md#rg45) · [RG46](input.md#rg46) · [RG47](input.md#rg47) · [RG48](input.md#rg48) · [RG49](input.md#rg49) · [RG50](input.md#rg50) |
| `skins` | 스킨·렌더링 | 5 | [RG51](interface.md#rg51) · [RG52](interface.md#rg52) · [RG53](interface.md#rg53) · [RG54](interface.md#rg54) · [RG55](interface.md#rg55) |
| `ui` | 설정·터치·문서 | 4 | [RG56](interface.md#rg56) · [RG57](interface.md#rg57) · [RG58](interface.md#rg58) · [RG59](interface.md#rg59) |
| `media` | 음악 플레이어·출력·내보내기 | 12 | [RG60](media.md#rg60) · [RG61](media.md#rg61) · [RG62](media.md#rg62) · [RG63](media.md#rg63) · [RG64](media.md#rg64) · [RG65](media.md#rg65) · [RG66](media.md#rg66) · [RG67](media.md#rg67) · [RG68](media.md#rg68) · [RG69](media.md#rg69) · [RG70](media.md#rg70) · [RG71](media.md#rg71) |
| `native` | 모바일·이벤트·권한 | 7 | [RG73](mobile.md#rg73) · [RG74](mobile.md#rg74) · [RG75](mobile.md#rg75) · [RG68](media.md#rg68) · [RG61](media.md#rg61) · [RG76](mobile.md#rg76) · [RG59](interface.md#rg59) |
| `build` | 플랫폼·빌드·검증 도구 | 3 | [RG66](media.md#rg66) · [RG65](media.md#rg65) · [RG72](media.md#rg72) |

## 함께 집계한 항목

- [RG02](records.md#rg02) 구형 이벤트 하나의 끊긴 참조가 정상 리플레이까지 가린다 — 저장·재생·코스, 프로필·기동
- [RG15](archives.md#rg15) 파서 갱신 중 ZIP 뒤쪽의 읽기 오류가 이전에 성공한 색인까지 지운다 — 압축 파일·스캔 복구, 선곡·난이도표·목록
- [RG18](archives.md#rg18) 곡이 없을 때 수동 재구축도 0곡 캐시를 재사용한다 — 압축 파일·스캔 복구, 선곡·난이도표·목록
- [RG59](interface.md#rg59) 한글·한자 설명 뒤의 붙여 쓴 주소가 링크와 번역 보호에서 빠진다 — 설정·터치·문서, 모바일·이벤트·권한
- [RG61](media.md#rg61) 새 스트림을 연 다음 재생에 실패하면 A의 제목으로 B가 들린다 — 음악 플레이어·출력·내보내기, 모바일·이벤트·권한
- [RG65](media.md#rg65) 공용 임시 폴더를 쓰는 Linux에서 두 번째 사용자의 영상 내보내기가 막힌다 — 음악 플레이어·출력·내보내기, 플랫폼·빌드·검증 도구
- [RG66](media.md#rg66) 하드 링크를 허용하지 않는 Windows·Linux 저장소에서 결과 PNG를 저장할 수 없다 — 음악 플레이어·출력·내보내기, 점수·목표·IR, 플랫폼·빌드·검증 도구
- [RG68](media.md#rg68) Android에서 자동 넘김이 실패하면 소리가 멈춰도 포커스와 알림이 남는다 — 음악 플레이어·출력·내보내기, 모바일·이벤트·권한

## 검토 기준과 제외한 경우

- 앱의 최초 기준은 `42fcd7d5`이고 수정 직전은 `cec7b762`다. 그 사이 바뀐 파일 195개는 모두 문서 경로에 있다. 수정 후 기준은 `62287429`다. 원래 [26개 분야](../README.md)와 [556개 항목별 수정 내역](../implementation/status.csv)에 연결된 기능을 검토하고, 이전과 새 구현이 만나는 호출부·실패 복구·재개방도 살폈다. 모든 변경 줄과 모든 기기 조합을 실행했다는 뜻은 아니다.
- 채보 파서는 별도 저장소의 `ecc050c`와 `66452bf`를 대조했다. 이 저장소에서 실행한 재현은 수정 후 앱에 포함된 생성본을 쓴다. [RG28](catalog.md#rg28)의 생성본 링크는 확인용이다. 수정할 때는 파서 원본부터 고쳐야 한다.
- [기존 통합 실험](../implementation/integration.md)과 같은 자료로 구형 단곡과 코스를 다시 검사했다. 저장소에 있는 합성 자료와 구버전 테스트 자료만 썼다. 구형 PMS 두 자료는 새 G-Battle 기록을 만든 뒤 DB를 닫았다 열어 원래 기록과 함께 확인했다. 실제 사용자 프로필을 수정하지 않았다.
- [표시 조합](probes/judge/projection.cpp) 7,140개에서 전체 순회와 최적화된 순회의 비교 항목이 일치했다. [고밀도 입력](probes/judge/dense.cpp)도 두 규칙, 50·100·150·200% 속도, 정상·중도 종료를 조합한 16건에서 대조 시뮬레이션과 워커의 이벤트가 일치했다. 이 결과만으로 중복 명령이나 지연 보정이 들어오는 다른 순서를 보장할 수는 없다.
- [RG14](archives.md#rg14)와 [RG15](archives.md#rg15)는 작은 합성 ZIP만 썼다. 같은 실험을 세 번 더 돌렸고 두 경우 모두 누락과 복구 수치가 같았다. 전자는 정상 원본으로도 중단 위치가 남는 사례다. 후자는 임시 ZIP에 읽기 오류를 일으킨 뒤 미리 저장한 원본을 복원했다. 실제 대규모 아카이브의 성능 수치로 해석하면 안 된다.
- [RG37](scores.md#rg37)에서 원격 점수 한 건을 다시 보낸 사실은 모의 드라이버 호출로 확인했다. 실제 서비스가 중복을 거부할지는 검증하지 않았다. [RG74](mobile.md#rg74)도 공급자의 요청 횟수만 센다. 저장 원본을 실제로 삭제한 결과는 없다.
- 기존 기능의 잘못된 동작과 변경으로 새로 생긴 부분을 분리했다. [RG57](interface.md#rg57)의 빈 행 드래그, [RG76](mobile.md#rg76)의 기존 대기 작업 충돌은 별도 회귀에 더하지 않았다. [RG05](records.md#rg05)의 과거 실행 규칙 거부는 기존 문제로 표시했다. 새 접근 경로가 열린 뒤의 호환성을 확인할 수 있도록 목록에는 남겼다.
- 이번 검토에서 실행한 빌드는 macOS 디버그다. Windows·Linux 장치 열거, Android 포커스·권한·알림, iOS 북마크, 실제 GL·GLES 화면과 영상 파일의 방향, 실제 저장 볼륨 조합은 후속 기기 검증 대상이다. [앞선 모바일 빌드와 기기 검사](../implementation/integration.md)는 그때의 커밋에서 수행한 별도 결과다. 이번 작업에서 배포나 외부 서비스 호출은 하지 않았다.

## 구버전 기록 재검사

검토용 자료를 추가한 `99322ca1`에서 다시 검사했다. 앱 코드는 `62287429`와 같다. 전체 디버그 빌드가 끝난 뒤 저장소 루트에서 아래 두 명령을 순서대로 실행했다. 각 프로그램은 임시 디렉터리에서 검사용 DB와 첨부를 만든다.

- [단곡 검사](../implementation/verify_historical.py) — `python3 -B docs/reviews/2027-01-01-project-wide/implementation/verify_historical.py`
- [코스 검사](../implementation/verify_courses.py) — `python3 -B docs/reviews/2027-01-01-project-wide/implementation/verify_courses.py`

| 검사 | 관측 결과 |
| --- | --- |
| 구버전 단곡 11건 | 현재 DB와 TestFlight 166의 리플레이 v19 이관 경로에서 각각 11건 모두 관전할 수 있었다. 저장 점수와 지문이 보존됐다. 각 경로에서 같은 길이로 손상시킨 파일을 거부했고 원래 첨부를 돌려놓자 다시 열렸다. |
| 재판정 차이 | 두 경로 모두 `orphan`, `detached_head`, `detached_tail`에서만 저장 결과와 재판정이 달랐다. 기존 통합 실험에서도 달랐던 세 건이다. [RG09](judgement.md#rg09)의 새 입력 순서 문제와 구분했다. |
| 구버전 코스 11건 | `cec7b762`로 작성한 코스를 두 번 열고, 점수 v14·리플레이 v19 이관 경로에서도 두 번 열었다. 22개 단계와 결과·참조·점수, 원래 있던 BRD 3개가 그대로였다. 첨부가 없던 8건은 결과만 남았다. |
| 새 코스 대조군 | 두 곡에 기본 해석을 쓴 11건과 둘째 곡의 헤더 해석을 바꾼 11건 모두 첨부를 만들고 다시 열 수 있었다. |

## 제품 항목과 별개로 남은 테스트 공백

1. [프로필 내보내기 실패 주입](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/tests/profile_archive_tests.cpp#L3333) 7번은 새 파일로 교체한 뒤 복구 이름 변경도 실패시킨다. [검사 조건](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/tests/profile_archive_tests.cpp#L3388)은 이때 목적지의 기존 내용을 검사하지 않고, 남은 백업을 발견했을 때만 원래 바이트를 대조한다. 같은 개수의 임시 파일만 남아도 검사가 통과할 수 있다. 복구 시도 횟수, 백업이 정확히 하나인지와 그 내용, 재시작 복원을 직접 검사하는 편이 좋다. 실제 백업 유실은 관측하지 않았다.
2. [빌드 정보 검사](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/tests/build_identity_refresh_tests.py#L94)와 [자산 검사](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/tests/build_identity_refresh_tests.py#L39)는 모두 Ninja가 없으면 건너뛴다. 이전 빌드 정보 검사는 기본 생성기로도 돌았다. 다른 생성기를 지원하는 환경에서는 기본 생성기 검사를 분리하거나 건너뛴 이유를 상위 결과에 드러내면 된다. 이번 실행 환경에는 Ninja가 있다.
