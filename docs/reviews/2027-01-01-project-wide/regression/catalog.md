# 선곡·난이도표·채보 해석

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg21"></a>
## RG21 · 기본 선곡에서 같은 경로의 채보를 갱신한 직후 첫 시작이 취소된다

**P2 · 회귀 · 정적**

A의 미리듣기가 준비된 뒤 같은 경로에 B를 덮어쓰고 F2로 갱신한다. B의 제목으로 바뀌어도 A의 파싱 결과와 재킷·음원이 남는다. 경로만 보고 A를 재사용하다가 새 해시 검사에서 거절되어 재선택만 예약된다. B의 기록에 A를 저장한다는 증거는 없다.

**수정과 검사**  같은 경로라도 해시가 바뀌면 기존 준비물과 늦게 도착한 미리듣기를 폐기한다. 한 번의 시작 요청으로 새 채보를 읽고 검증하는지 검사한다.

[MainMenuScene.cpp L4206](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MainMenuScene.cpp#L4206) · [MainMenuScene.cpp L5681](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MainMenuScene.cpp#L5681) · [MainMenuScene.cpp L8440](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MainMenuScene.cpp#L8440) · [MainMenuPreviewController.cpp L36](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MainMenuPreviewController.cpp#L36)

<a id="rg22"></a>
## RG22 · 이동한 iOS 외부 폴더를 다시 검색해도 사라진 옛 경로가 선택된다

**P2 · 회귀 · 모의**

등록 위치 A에서 Z로 옮기고 북마크가 Z를 열었다고 가정해 실제 스캐너에 Z를 넘겼다. 스냅샷 범위에서 A가 빠져 재구축 두 번 뒤에도 두 행이 남았다. 같은 해시와 우선순위에서 정렬상 빠른 A가 일반 목록과 난이도표 모두에서 선택됐다. iOS 북마크 자체는 실행하지 않았다.

**수정과 검사**  등록 키와 실제 접근한 루트를 함께 전달한다. 이동과 탐색 성공이 확인된 등록의 옛 경로만 교체한다. 별도로 등록된 오프라인 폴더와 작업 취소 시 목록은 보존한다.

[ChartLibraryScanner.cpp L682](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L682) · [ChartLibraryPlatform.cpp L65](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryPlatform.cpp#L65) · [iOSNatives.mm L3972](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/iOSNatives.mm#L3972) · [ChartSqlExpressions.h L271](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ChartSqlExpressions.h#L271)

재현 코드　[catalog.py](probes/catalog.py) · [관측값](probes/observations.md#catalog)

<a id="rg23"></a>
## RG23 · 이미 해제한 폴더의 미처리 ZIP이 다른 난이도표 목표를 계속 보류시킨다

**P2 · 회귀 · 실행**

확인되지 않은 ZIP 하나를 스캔 완료 처리에 전달한 뒤 상위 폴더의 등록과 색인을 해제했다. `chart_scan_pending`에는 한 건이 남았다. 목표 조회는 난이도표라면 보류 행 하나로도 중단한다. 다음 정상 전체 검색 완료 시에는 0건으로 돌아왔다. 알림·달성일 경로는 코드로 추적했다.

**수정과 검사**  등록 해제 트랜잭션에서 어느 등록에도 속하지 않는 보류 경로만 함께 정리한다. 별도 등록한 하위 폴더는 남기고, 무관한 표의 첫 달성 처리와 실패 시 롤백을 검사한다.

[ChartRepository.cpp L1286](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ChartRepository.cpp#L1286) · [ChartRepository.cpp L1581](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ChartRepository.cpp#L1581) · [ChartScanStore.cpp L1467](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ChartScanStore.cpp#L1467) · [FolderGoalStore.cpp L28](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/goals/FolderGoalStore.cpp#L28)

재현 코드　[catalog.py](probes/catalog.py) · [관측값](probes/observations.md#catalog)

<a id="rg24"></a>
## RG24 · 로컬 난이도표 F2 갱신 뒤 펼친 레벨과 곡 수가 예전 값이다

**P3 · 신규 · 정적**

로컬 표를 펼친 상태에서 원본의 레벨과 곡 수를 바꾸고 표에 포커스를 둔 채 F2를 누른다. 새로 허용된 로컬 갱신은 DB와 변경 번호까지 갱신하지만 폴더 갱신 요청은 최초 가져오기에만 전달된다.

**수정과 검사**  표 교체 성공 후 폴더와 램프도 갱신한다. 레벨 추가·삭제 뒤 다른 화면에 다녀오지 않아도 한 번의 F2로 두 목록이 일치하는지 확인한다.

[DifficultyTableImporter.cpp L1150](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/DifficultyTableImporter.cpp#L1150) · [DifficultyTableImporter.cpp L1381](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/DifficultyTableImporter.cpp#L1381) · [ChartLibraryOperations.cpp L139](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryOperations.cpp#L139) · [context.h L644](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/context.h#L644)

<a id="rg25"></a>
## RG25 · 유효한 SHA-256 옆의 잘못된 MD5가 설치된 곡을 가린다

**P3 · 회귀 · 실행**

로컬 표에 올바른 SHA-256과 보조 값 `-` 또는 `0`이 함께 있으면 가져오기는 허용하지만 조회는 두 해시가 충돌한다고 본다. 양쪽 실제 SQL에서 빈 MD5와 일치하는 MD5는 모두 연결됐다. 잘못된 보조 값은 수정 후에만 미설치로 나왔다.

**수정과 검사**  원문을 보존하면서 조회용 값의 형식을 검증한다. 이미 설치한 표와 새 표 모두에서 잘못된 표식은 제외하고, 서로 다른 곡의 유효한 해시 두 개가 함께 오면 계속 거절한다.

[DifficultyTableImporter.cpp L940](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/DifficultyTableImporter.cpp#L940) · [ChartSqlExpressions.h L219](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ChartSqlExpressions.h#L219) · [ChartSqlExpressions.h L241](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/ChartSqlExpressions.h#L241)

재현 코드　[catalog.py](probes/catalog.py) · [관측값](probes/observations.md#catalog)

<a id="rg26"></a>
## RG26 · 새 파서가 인식하는 ZIP 내부 채보가 업데이트 뒤 일반 검색에서 빠진다

**P2 · 신규 · 실행**

이전 파서가 놓친 UTF-8 BOM 채보와 알려진 곡을 한 ZIP에 두고 인식 버전 2의 캐시를 복원했다. 파서 세대만 바뀌어 이미 등록된 경로만 다시 읽는다. 두 번 새로고침해도 한 곡이고 수동 재구축 뒤 두 곡이 됐다. 알려진 곡이 0개일 때는 RG18까지 겹친다.

**수정과 검사**  인식 가능한 파일 집합이 바뀔 때 인식 버전도 올려 누락 후보만 한 번 찾는다. 기존에 등록된 곡 수가 0과 1인 경우 모두 검사하고 두 번째 정상 검색에서 불필요한 본문 읽기가 없는지 확인한다.

[ChartLibraryScanner.cpp L77](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L77) · [ChartLibraryScanner.cpp L849](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L849) · [ChartLibraryScanner.cpp L1725](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L1725) · [ChartLibraryScanner.cpp L1787](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L1787)

재현 코드　[scan_resume.py](probes/scan_resume.py) · [관측값](probes/observations.md#scan-resume)

<a id="rg27"></a>
## RG27 · RANDOM 분기를 바꾼 연습에서 이전 기록의 헤더·게이지가 남는다

**P2 · 회귀 · 모의**

1번 분기는 BPM 120과 노트 1개, 2번은 채널 03의 BPM 120과 노트 2개다. 1번의 고스트를 연 뒤 2번으로 바꾸면 화면의 고스트와 별개로 이전 해석 정보가 남는다. 동일한 2번을 새로 읽을 때 시작·최소·최대 BPM은 120/120/120, 이전 설정으로는 0/0/120이다. 별도 정책 실험에서는 게이지 계산에 1번의 노트 수가 남았다. 화면 전환은 정적으로 확인했다.

**수정과 검사**  분기를 바꿀 때 녹화 출처와 판정 설정을 함께 해제하고 새로 계산한다. 파일 해시가 같아도 RANDOM 값과 채보 구성이 다르면 이전 게이지를 재사용하지 않는다. 원래 분기로 돌아갈 때도 검사한다.

[ChartViewerScene.cpp L2889](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartViewerScene.cpp#L2889) · [ChartViewerScene.cpp L2924](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartViewerScene.cpp#L2924) · [ChartViewerScene.cpp L4428](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartViewerScene.cpp#L4428) · [PlayOptionUtils.h L700](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/PlayOptionUtils.h#L700) · [GameplayRulesetPolicy.cpp L206](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/GameplayRulesetPolicy.cpp#L206)

재현 코드　[source_viewer.py](probes/source_viewer.py) · [관측값](probes/observations.md#source-viewer)

<a id="rg28"></a>
## RG28 · 3박자 BMSON에서 노트 밀도만 높여도 기본 준비 시간이 두 마디가 된다

**P2 · 회귀 · 실행**

120 BPM·해상도 240·720펄스 한 마디에서 4마디×6음과 5마디×3음은 일반 준비와 연습 모두 1.5초였다. 5마디×6음은 클릭 수가 6으로 바뀌어도 BPM이 120이라 둘 다 3초가 됐다. 원래 BMSON의 기본값은 4박·2초였다.

**수정과 검사**  파서 원본에서 추정 클릭 수와 속도를 함께 맞춘다. 연습 기본값은 곡의 실제 격자를 따른다. 4·5마디 경계, BMS와 BMSON, 사용자가 저장한 명시적 카운트인을 검사한다. 생성본은 직접 편집하지 않는다.

[bms_parser.cpp L490](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/bms_parser.cpp#L490) · [bms_parser.cpp L4915](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/bms_parser.cpp#L4915) · [PrepMetronome.cpp L263](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/PrepMetronome.cpp#L263) · [ChartViewerScene.cpp L3966](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartViewerScene.cpp#L3966)

재현 코드　[source_viewer.py](probes/source_viewer.py) · [관측값](probes/observations.md#source-viewer)

<a id="rg29"></a>
## RG29 · STOP 직후 매우 짧은 마디에서 소스 강조가 빠진다

**P3 · 회귀 · 실행**

120 BPM, STOP 192, 마디 배율 0.0000015에서 두 번째 노트 시각 2,000,001µs부터 300ms를 비교했다. 이전 강조 함수는 02·03을, 새 함수는 03만 찾았다. 배율 0.000001에서는 둘 다 놓쳤고 0.002에서는 양쪽이 일치했다. 박자 위치의 허용 오차가 STOP 양쪽을 합친다.

**수정과 검사**  실제 타임라인과 일치하는 지점은 그 정수 시각을 우선하고 중간값 보간에만 오차를 적용한다. 경계 양쪽의 강조와 캔버스 위치를 함께 검사한다.

[ChartViewerTiming.h L61](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartViewerTiming.h#L61) · [ChartSourceDocument.h L150](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartSourceDocument.h#L150)

재현 코드　[source_viewer.py](probes/source_viewer.py) · [관측값](probes/observations.md#source-viewer)

<a id="rg30"></a>
## RG30 · 텍스트 BMS의 사용자 태그가 RANDOM 메뉴와 강조를 끈다

**P3 · 회귀 · 실행**

일반 BMS에 `%bmson.version custom` 또는 `@bmson.version 1.0.0`만 추가했다. 파서는 여전히 RANDOM을 한 번 소비했지만 메타데이터 키를 형식 표식으로 오인해 옵션과 강조 영역이 각각 1개에서 0개로 줄었다. 이전 강조 함수는 모두 1개였다.

**수정과 검사**  사용자가 입력하는 키와 파서가 확정한 형식을 구분한다. 정상 BMSON, 확장자가 다른 JSON, 같은 키가 든 BMS에서 인코딩과 메뉴·강조가 일치하는지 검사한다.

[ChartSourceDocument.h L11](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartSourceDocument.h#L11) · [ChartSourceDocument.h L117](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartSourceDocument.h#L117) · [ChartSourceDocument.h L137](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartSourceDocument.h#L137) · [ChartViewerScene.cpp L2640](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ChartViewerScene.cpp#L2640)

재현 코드　[source_viewer.py](probes/source_viewer.py) · [관측값](probes/observations.md#source-viewer)
