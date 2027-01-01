# 곡 스캔·난이도표·검색·선곡

프로브는 빈 임시 디렉터리에서 합성 SQLite DB와 가짜 경로 또는 직접 만든 BMS로 실행했다. 난이도표의 URL은 식별 문자열로만 썼다. 실제 서비스에 연결하지 않았다. 측정치는 macOS에서 기존 디버그 빌드의 구현을 연결한 결과다. 여러 작업이 동시에 실행돼 소요 시간 대신 행 수와 SQLite VM 명령 수를 기준으로 삼았다.

<a name="c01"></a>

## C01 · P2 · 재현 · 곡을 옮긴 뒤 옛 경로의 다른 곡에서 즐겨찾기를 해제하면 원래 곡의 별표도 사라진다

[PLAY 즐겨찾기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3627)는 [경로·SHA-256·MD5 중 하나만 맞으면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartSqlExpressions.h#L67) 곡을 포함한다. [별표 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4650)는 [같은 경로에 저장된 행까지 지우지만](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L343) 스킨용 [리뷰 비트는 현재 SHA-256에서만 내린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2692).

[cat_identity.cpp](probes/cat_identity.cpp)에서 A를 즐겨찾기로 지정하고 같은 경로를 B로 교체한 뒤 다른 경로에 A를 넣었다. [MUSIC](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L39)은 한 곡, PLAY는 두 곡이었다. B를 해제하면 A의 일반 별표는 0, 리뷰는 2로 갈라졌다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_repository_tests.cpp#L763)는 한 경로에 같은 곡을 둔다. 두 행 모두 해시가 있을 때는 그 일치 여부로 판정하고 구형 경로 전용 항목의 예외를 조회와 삭제에 똑같이 적용한다. 이동 후 경로 재사용과 구형 경로 항목을 각각 검증한다.

<a name="c02"></a>

## C02 · P2 · 재현 · 스킨에서 중복 설치한 곡의 비대표 폴더를 열면 곡 전체 즐겨찾기 대상에서 선택한 채보가 빠진다

[물리 폴더](../../../src/music_select/MusicSelectPhysicalDirectory.cpp#L129)는 [해당 폴더 안에서 대표 경로를 고른다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1641). 반면 [곡 단위 즐겨찾기·숨김](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2955)은 선택한 폴더를 지정하고 기본 조회를 호출해 [라이브러리 전체에서 우선순위가 낮은 복사본을 거른다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1148).

[cat_identity.cpp](probes/cat_identity.cpp)에서 같은 해시를 두 폴더에 넣고 나중 경로를 열었을 때 선택기는 그 파일 한 개를 반환했으나 변경 루프의 대상은 0개였다. 같은 조건에 `rawSongData=true`를 주면 1개다. [저장소 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_repository_tests.cpp#L1543)가 두 조회의 차이를 이미 명시한다. 곡 단위 변경에서는 원본 행을 조회한 뒤 SHA-256별 한 번씩 처리한다. 우선 복사본이 다른 폴더에 있는 경우를 포함해 즐겨찾기와 숨김을 각각 전환해 본다.

<a name="c03"></a>

## C03 · P2 · 재현 · 난이도표의 두 해시가 서로 다른 채보를 가리키면 경로와 SHA-256이 섞인다

[가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L442)는 두 해시를 따로 정규화한다. [기본 선곡의 난이도표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3630)는 [둘 중 하나가 일치하는 설치 경로를 소스 우선순위와 경로순으로 고른 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartSqlExpressions.h#L203) [해시는 난이도표의 값을 먼저 사용한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L99). [스킨 통계용 원본 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1093)는 SHA-256이 있으면 MD5를 대체 키로 쓰지 않는다.

[cat_identity.cpp](probes/cat_identity.cpp)의 표에 A의 SHA-256과 B의 MD5를 잘못 짝지은 항목을 넣었다. 기본 목록은 B의 제목과 경로에 A의 SHA-256을 반환했다. 같은 경로를 다시 읽으면 SHA-256은 B였고, 원본 조회는 A를 반환했으며 A의 `FindDifficultyEntryIndex`는 −1이었다. 외부 표 데이터에 오류가 있어야 발생한다. 일치 우선순위와 충돌 정책을 통일하고 설치된 채보는 파일에서 얻은 식별자끼리만 짝지어 반환한다. 두 해시가 충돌하거나 하나만 있는 표와 코스에서 목록·통계·인덱스를 대조한다.

<a name="c04"></a>

## C04 · P2 · 재현 · 일반 새로고침에서 같은 경로에 덮어쓴 BMS와 새 미리듣기 파일을 놓친다

[파일 복사 안내의 새로고침](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L6629)은 [재구축 옵션 없이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L6343) [일반 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L358)을 요청한다. [기존 일반 파일 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1373)는 파일 크기나 수정 시각을 비교하지 않고 문서 유무만 갱신한 뒤 반환한다. [폴더의 preview 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1285)도 다시 파싱한 행에만 반영된다.

[cat_scan.cpp](probes/cat_scan.cpp)에서 첫 곡을 더 긴 BMS로 덮어쓰고 `preview.ogg`와 `notes.txt`를 추가했다. 새로고침은 완료·변경 1건을 보고했지만 문서 비트만 1로 바뀌었다. 제목은 여전히 Initial, SHA-256 앞 8자는 `c18ad28f`, 미리듣기는 비어 있었다. 같은 폴더의 [범위 지정 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L174)은 새 제목과 `39d117cf`, `preview.ogg`를 반환했다. 일반 파일에도 변경 판정용 메타데이터를 보존하고 폴더별 대체 미리듣기 변경은 명시적 `#PREVIEW`와 구분해 갱신한다. 무변경 재검색의 읽기량도 함께 검증한다.

<a name="c05"></a>

## C05 · P2 · 재현 · 폴더를 다시 읽어도 노트가 사라진 파일이 이전 채보로 남는다

[스킨의 폴더 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3381)에서도 [기존 행을 발견 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1364)한 뒤 파싱한다. [노트 없는 파일을 건너뛰면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L759) [적용부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1349)는 아무 작업도 하지 않는다. [삭제 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1413)에서는 이미 발견한 경로여서 제외된다.

[cat_scan.cpp](probes/cat_scan.cpp)에서 정상 채보를 제목 한 줄로 교체했다. `ScanScopedWithResult`가 완료·커밋 성공과 변경 0건을 반환했고, 원래 제목·해시의 행이 1개 남았다. [기존 추가 전용 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_library_scanner_tests.cpp#L2193)는 실패 시 기존 행을 남기는 동작을 의도한다. 범위 지정 갱신에서는 읽기 실패와 정상적으로 읽었지만 채보가 아닌 경우를 구분하고 후자에 한해 기존 행을 제거하거나 재생 불가로 표시한다. 취소와 일시적인 저장 장치 오류도 분리해 검증한다.

<a name="c06"></a>

## C06 · P2 · 재현 · 폴더 하나를 추가할 때 연결이 끊긴 다른 폴더의 캐시까지 지워진다

[폴더 선택기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L150)는 새 폴더를 [단일 루트로 만들어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L230) [전체 모드로 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L358)한다. [기존 행 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L533)는 이 모드에서 모든 루트를 읽는다. [방문하지 않은 폴더도 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1745)하므로 미연결 볼륨처럼 경로가 오류 없이 존재하지 않으면 [기존 행이 삭제된다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1433). 새 폴더가 작아도 다른 루트의 일반 파일마다 존재 확인이 따른다.

[cat_scan.cpp](probes/cat_scan.cpp)에서 등록해 둔 루트의 이름을 임시로 바꿔 미연결 상태를 모사했다. 다른 폴더에 한 곡을 추가하고 그 폴더만 스캔하자 완료·변경 2건, DB에는 새 곡 한 개만 남았다. 기존 루트를 복원하고 다시 스캔해야 두 곡이 됐다. 원본 파일은 건드리지 않는다. 추가 작업과 [Android 가져오기 후의 단일 대상 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L678)은 실제 대상 범위로 기존 행 조회와 삭제를 제한한다. 다른 루트에 대한 파일 조회 횟수와 그곳의 체크포인트 보존을 확인한다.

<a name="c07"></a>

## C07 · P2 · 재현 · 재구축 시 등록 폴더 한 곳이 없으면 정상 폴더의 곡 목록까지 사라진다

[설정의 재구축](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L780)은 [루트 검증 전에 캐시를 비운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L326). [여러 DELETE](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1639)가 후속 스캔과 별도로 확정된다. [없는 루트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1623)가 하나라도 있으면 [스캔이 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L1744)해 정상 루트의 준비된 행도 반영되지 않는다.

[cat_scan.cpp](probes/cat_scan.cpp)에서 각 한 곡씩 있는 등록 폴더 2개 중 하나를 잠시 옮겼다. 실제 재구축과 같은 순서로 `ClearChartMeta` 후 정상 루트부터 두 곳을 스캔하자 완료·커밋 모두 거짓이고 DB의 채보가 2개에서 0개가 됐다. 원본과 점수는 남는다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_library_scanner_tests.cpp#L1672)는 사전 삭제 없이 재구축 필요 플래그를 검사한다. 루트 검증에 성공한 뒤 새 색인을 만들고 교체가 끝날 때까지 기존 색인을 유지한다. 스캔 도중 연결 해제·취소·DB 오류에도 직전 정상 목록을 조회할 수 있어야 한다.

<a name="c08"></a>

## C08 · P2 · 재현 · 난이도표 갱신이 오류 응답이나 빈 본문으로 기존 곡을 덮어쓴다

[설정에서 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L437)하면 [기존 URL을 다시 가져온다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1311). [파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L836)는 빈 본문을 빈 배열로 바꾼다. JSON 문법만 맞으면 지원하지 않는 구조나 해시가 없는 행뿐인 데이터도 [곡이 하나도 없는 문서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L857)로 반환한다. [갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1276)은 이 문서로 [이전 내용을 먼저 비우고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryDifficulty.cpp#L679) [빈 삽입 루프도 커밋](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryDifficulty.cpp#L833)한다.

[cat_tables.cpp](probes/cat_tables.cpp)의 모의 응답으로 두 곡이 든 표를 매번 복원한 뒤 갱신했다. 문법 오류인 `{`는 실패하고 2곡을 보존했다. `{"error":"backend unavailable"}`, `null`, 길이 0인 본문, 제목만 있는 배열은 각각 성공하고 0곡이 됐다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/difficulty_table_importer_tests.cpp#L339)는 잘못된 헤더를 검사한다. 데이터 구조와 유효한 행 수를 교체 전에 검증하고, 명시적인 빈 표와 코스 전용 표는 별도 정책으로 처리한다. 오류 응답 전후의 곡·코스 행과 갱신 시각을 비교한다.

<a name="c09"></a>

## C09 · P2 · 재현 · COURSE의 미분류 그룹에 다른 그룹의 스테이지까지 나타난다

[그룹 구분자가 없는 코스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L707)는 빈 문자열 그룹이다. 같은 표에 이런 코스가 두 개 이상이면 [미분류 폴더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3420)가 생긴다. [자식 코스 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryDifficulty.cpp#L1059)는 빈 문자열과 정확히 일치시키지만, [폴더 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3650) 후 [우측 목록 쿼리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1240)는 빈 문자열이면 그룹 조건을 생략한다.

[cat_tables.cpp](probes/cat_tables.cpp)에서 한 곡씩 있는 One, Two, Named *3을 가져왔다. 빈 그룹의 코스는 2개였지만 같은 그룹의 스테이지 수는 3이었다. Named 그룹은 둘 다 1이었다. 코스 표 전체와 빈 이름의 그룹을 구분할 수 있도록 그룹 조건을 선택형 값으로 두고, 해당 그룹의 목록·검색·선택 복원 결과에 다른 그룹의 곡이 없는지 확인한다.

<a name="c10"></a>

## C10 · P2 · 재현 · 레벨 이름이 빈 난이도표 행의 램프와 건수가 잘못된 키에 모인다

[레벨 누락은 빈 문자열로 허용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L438)되며 [목록은 이를 명시적으로 구분](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3633)한다. [램프 집계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L3766)는 표가 바뀔 때 현재 레벨과 키를 모두 비운다. 빈 문자열이 정렬상 첫 레벨이면 값이 같아 키를 계산하지 않고, [건수를 빈 키에 넣는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L3792). [선곡 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3334)은 `level:<표 ID>:`를 찾아 표시하므로 해당 레벨의 램프별 하위 폴더도 빠진다.

[cat_tables.cpp](probes/cat_tables.cpp)에서 빈 레벨과 레벨 1은 각각 한 곡이었다. `level:1:`에는 집계가 없고 빈 키의 미플레이 수만 1이었다. 표 전환 시 첫 행에서 무조건 키를 계산한다. [램프별 폴더 쿼리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3638)도 부모가 레벨 폴더이면 빈 문자열에 `exactTableLevel`을 지정해야 다른 레벨이 섞이지 않는다. 두 표에 각각 빈 레벨과 일반 레벨을 두고 램프 및 하위 건수·목록을 대조한다.

<a name="c11"></a>

## C11 · P3 · 재현 · 난이도표 목록에서 새 항목을 전부 실패해도 건너뛴 항목이 있으면 성공한다

[목록 가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1144)는 자기 자신을 가리키는 URL과 이미 설치된 URL을 모두 건너뛴 것으로 세고, [한 건만 건너뛰어도 성공](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1220)한다. [설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L398)에서는 실패 수를 담은 요약이 보이지만 완료 상태는 성공이다. [백그라운드 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L126)은 성공하면 상세 오류를 버린다.

[cat_tables.cpp](probes/cat_tables.cpp)에서 기존 표 하나와 가져오기 실패 한 건은 `Imported 0, skipped 1 of 2 tables. Failed 1.`에 참을 반환했다. 자기 자신뿐인 목록도 참이었다. [전부 이미 설치된 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/difficulty_table_importer_tests.cpp#L668)의 정상 동작을 유지하되, 잘못된 참조와 새 표의 실제 실패는 구분한다. 신규 0건일 때 모두 설치됨·전부 실패·재귀 참조를 각각 검사한다.

<a name="c12"></a>

## C12 · P2 · 코드 · 설정에서 난이도표 작업을 중단해도 다운로드와 저장이 계속되고 종료가 기다린다

[설정의 가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L391)와 [갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L437)은 중단 토큰을 진행 표시와 결과 발행에만 사용한다. [장면 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L408)는 [중단 요청 직후 스레드를 기다리지만](../../../src/scene/SettingsLibraryTask.cpp#L44), 가져오기 구현이 제공하는 [전송 중단 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L218)과 [교체 직전 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1273)는 이 호출에서 비어 있다. 데스크톱의 [전송 시간제한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L211)은 요청 하나에 25초이고 목록은 여러 번 요청할 수 있다. 실제 네트워크 지연은 측정하지 않았다.

[공용 작업의 구현](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L104)처럼 토큰을 취소 검사에 전달한다. 모의 전송을 중간에 멈춘 뒤 설정을 종료해 후속 요청과 DB 변경이 없는지, 작업 대기 시간이 실제 전송 시간제한에 종속되는지 검사한다.

<a name="c13"></a>

## C13 · P2 · 재현 · 스킨의 페이지식 선곡에서 Assist Easy와 Light Assist Easy 순서가 뒤집힌다

[스킨 폴더·검색의 페이지 조회](../../../src/music_select/MusicSelectPhysicalDirectory.cpp#L166)는 CLEAR 정렬 시 [표시용 Beatoraja ID를 그대로 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1824)해 [숫자순으로 정렬한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1899). 반면 [일괄 목록](../../../src/music_select/MusicSelectBarManager.cpp#L196)과 [곡 인덱스](../../../src/music_select/MusicSelectSongIndex.cpp#L293)는 [표시용 2와 3의 순서를 바꾼다](../../../src/music_select/MusicSelectLampOrder.h#L4).

[cat_identity.cpp](probes/cat_identity.cpp)에서 논리 등급 50과 100 두 개만 두고 오름차순으로 조회하자 100, 50 순서였다. [곡 인덱스 테스트](../../../tests/music_select_song_index_tests.cpp#L171)와 달리 [페이지 조회 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_selector_query_tests.cpp#L585)의 등급 범위는 두 값을 포함하지 않는다. 스킨에 공급하는 ID는 유지하고 SQL 정렬 키에만 같은 순서를 적용한다. 50·100과 별칭 150을 넣고 오름차순·내림차순에서 목록, 페이지 경계와 위치 찾기가 일치하는지 대조한다.

<a name="c14"></a>

## C14 · P3 · 재현 · 전체 곡 폴더의 개수에 숨겨진 복사본도 포함된다

[기본 메뉴의 전체 곡 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3171)는 [원본 행 개수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2731)를 사용해 [폴더에 표시](../../../src/view/LibraryFolderItemView.cpp#L146)한다. 폴더를 열면 [실제 목록 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4129)는 [대표 경로만](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1148) 반환하고 [폴더의 램프 집계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L3732)도 같은 방식으로 중복을 거른다.

[cat_identity.cpp](probes/cat_identity.cpp)에서 A, B와 A의 복사본을 설치한 경우 폴더 수치는 3, 필터 없는 목록은 2, 미플레이도 2였다. 폴더 수치에 목록과 동일한 조회 조건이나 이미 계산한 대표 곡 수를 쓴다. [복사본 선택 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_repository_tests.cpp#L1543)에 전체 폴더 표시 수와 램프 합계를 함께 검사한다.

<a name="c15"></a>

## C15 · P2 · 재현 · 상위 폴더 등록을 해제하면 별도로 등록한 하위 폴더의 채보도 사라진다

[선곡은 중첩된 등록 경로를 지원한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L311). [설정에서 상위 폴더를 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L695)하면 [한 트랜잭션 안에서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1263) [경로 아래의 모든 채보를 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1532)하고 [등록 정보는 상위 것만 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L2096)한다. 나머지 등록 폴더에서 접근할 수 있는지 확인하지 않는다.

[cat_identity.cpp](probes/cat_identity.cpp)에서 부모와 자식을 모두 등록하고 부모를 해제했다. 자식은 유효한 등록 목록에 남았지만 자식의 채보를 포함해 3건을 지워 전체 0건이 됐다. 원본 파일이 아닌 캐시 삭제다. [서로 떨어진 경로 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_repository_tests.cpp#L2904)에 중첩된 일반 파일과 아카이브를 추가한다. 남은 루트에서 접근 가능한 경로는 보존하거나 그 범위를 즉시 다시 읽고, 반대로 자식만 해제하는 경우도 검사한다.

<a name="c16"></a>

## C16 · P2 · 측정 · 한 곡짜리 폴더를 해제할 때 모든 곡의 메타데이터를 제목순으로 읽는다

[등록 해제 트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1272)에서 [전체 채보를 벡터에 읽은 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1537) 각 경로를 비교한다. [조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2537)는 삭제에 쓰이지 않는 제목순 정렬과 전체 열을 포함한다. 미리 확보하는 벡터 크기도 결과 행 수가 아니라 열 수다.

[cat_costs.cpp](probes/cat_costs.cpp)에서 대상 1곡과 다른 경로의 1천·1만·5만 곡을 넣었다. SQLite 행 추적에서 40열 이상 반환한 행이 각각 1,001·10,001·50,001건이었다. 매번 실제 삭제는 한 건이다. 경로 인덱스로 후보 범위를 줄이고 저장 경로와 원본 경로의 대응에 필요한 필드만 읽는다. 다량 삭제는 크기를 제한한 묶음으로 처리하고 경로 구분자·형제 경로·중첩 등록의 정확성과 최대 메모리를 측정한다.

<a name="c17"></a>

## C17 · P2 · 측정 · 폴더 한 개의 범위 지정 갱신도 다른 모든 폴더의 날짜를 읽는다

[스캐너의 폴더 동기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L2203)는 [모든 폴더의 경로와 날짜를 읽고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartScanStore.cpp#L1152) 메모리에서 대상 범위를 판단한다. [기존 스캔 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_library_scanner_tests.cpp#L986)의 대상 하위 경로 처리 비용과 별도로, 다른 루트의 크기에 비례한 비용이 추가된다.

[cat_costs.cpp](probes/cat_costs.cpp)에서 대상 루트 한 개와 폴더 노드 한 개만 넘겼다. 다른 루트에 1천·1만·5만 폴더가 있을 때 SQLite가 해당 SELECT에서 각각 1천·1만·5만 행을 반환했다. 저장 형식으로 정규화한 루트 경로와 하위 경로 범위를 인덱스로 조회한다. 대상 외 폴더 수를 늘려도 읽는 행 수가 유지되는지, 범위 안에서 없어진 자식 폴더가 정상적으로 정리되는지 함께 검사한다.

<a name="c18"></a>

## C18 · P2 · 측정 · 즐겨찾기 한 곡의 개수를 세기 위해 전체 채보를 검사한다

[별표 전환 직후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4656)와 [폴더 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3547)에서 [즐겨찾기 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2611)를 구한다. 이 쿼리는 전체 채보에서 경로와 해시별 즐겨찾기 여부와 대표 여부를 검사한다. 같은 화면에서 쓰는 [즐겨찾기 램프 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L3682)는 즐겨찾기에서 출발한다.

[cat_costs.cpp](probes/cat_costs.cpp)에서 즐겨찾기 한 곡을 고정하고 다른 곡을 1천·1만·5만 곡 넣었다. 결과는 매번 1, SQLite VM 명령 수는 46,073·460,073·2,300,073이었다. 같은 조건에서 램프 조회는 매번 125개였다. 즐겨찾기 키로 후보 경로를 찾고 대표 경로를 중복 제거하는 쿼리를 공유한다. C01의 경로 재사용과 중복 설치를 포함해 두 집계가 같은 곡을 세는지 확인한다.

<a name="c19"></a>

## C19 · P2 · 측정 · DURATION 정렬의 호환성 검사가 페이지마다 전체 후보를 다시 읽는다

[정렬 비교의 정수 범위 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1912)는 [목록 구성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2002), [페이지 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2015), [행 위치 찾기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2237) 각각에서 최소·최대값을 계산한다. [스킨 폴더를 열면](../../../src/music_select/MusicSelectPhysicalDirectory.cpp#L196) 여러 페이지를 미리 읽으므로 변경 없는 목록에서도 반복한다.

[cat_costs.cpp](probes/cat_costs.cpp)에서 5만 곡과 빈 최고 기록 캐시로 같은 쿼리를 구성하고 128개씩 연속 두 페이지를 읽었다. 범위 SELECT가 각 단계에 1번씩 총 3번 실행됐다. 각 페이지의 전체 SQLite VM 명령은 10,656,322개와 10,656,194개였고, 범위 검사가 없는 SCORE 첫 페이지는 8,006,241개였다. 이 차이 전부를 범위 검사 시간으로 환산하지 않았다. 검사는 유지하되 같은 쿼리 조건·DB 스냅샷·기록 캐시에서만 결과를 재사용한다. 단독 페이지 요청과 스냅샷 변경 시에는 오버플로 호환 경로가 여전히 동작하는지 검사한다.

<a name="c20"></a>

## C20 · P2 · 재현 · 선택한 채보가 같은 경로의 새 버전으로 갱신돼도 상세 정보와 선택 동작은 옛 해시를 쓴다

[선곡 안내의 F2](../../features/library-and-chart-scanning.md#L99)로 [기본 선곡에서 폴더를 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuShortcuts.cpp#L69)하면 [범위 스캔 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L191) [목록을 다시 읽는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4497). 이때 [기존 선택 레코드는 유지](../../../src/scene/MainMenuLibrary.cpp#L126)하고 [미설치 채보만 다시 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4169)한다. 이미 설치된 일반 채보는 [경로로 찾은 위치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4239)를 [행 번호에만 반영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4259)한다. [상세 패널](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L5125)과 [선택 정보 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4671)는 이전 레코드를 우선한다.

[기존 테스트의 실제 메서드 추출 방식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/main_menu_tabs_tests.py#L1127)을 사용해 [임시 테스트의 main](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/main_menu_chart_reload_fixture.cpp#L392)에 다음 조건을 추가했다. 한 행을 0번으로 선택한 뒤 같은 경로의 제목·SHA-256을 old·a에서 new·b로 바꾸고 `requestLibraryReload(true)`와 `applyPendingUiUpdates()`를 차례로 실행했다. 결과는 행 번호 0, 목록 제목 new, 보관된 제목 old, 선택 해시 a였다. [테스트에서 별도로 호출하는 재선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/main_menu_chart_reload_fixture.cpp#L511) 뒤에야 new가 됐다. 실제 DB 변경은 C04의 범위 갱신에서도 확인했다. 복원한 행이 같은 경로라면 해당 행으로 선택 정보를 교체하고 [필터로 목록에서 빠진 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/main_menu_chart_reload_fixture.cpp#L536)는 유지한다. 미리듣기나 스크롤을 강제로 재시작하지 않는지도 검사한다.

<a name="c21"></a>

## C21 · P2 · 재현 · 폴더 해제 도중 채보 조회나 캐시 삭제에 실패해도 등록을 지우고 성공을 반환한다

[폴더 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1272)는 메타데이터 삭제 함수가 음수를 반환할 때만 해당 단계의 실패를 인식한다. [채보 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L2541)는 문장 준비 실패와 도중 읽기 실패를 빈 결과나 일부 결과로 돌려주고 [호출부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1538)는 상태를 확인할 수 없다. [아카이브 캐시 삭제 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1581)도 건수만 증가하지 않는다. [설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L697)은 성공 시 폴더 접근 권한 해제까지 진행한다.

[cat_removal.cpp](probes/cat_removal.cpp)의 모드 1에서 SQLite 권한 콜백으로 채보의 artist 열 읽기만 거부했다. 등록 0건·채보 1건·반환 성공이었다. 모드 3에서 캐시 DELETE만 거부해도 등록 0건·캐시 1건·반환 성공이었다. 오류 전파를 보기 위한 합성 실패이며 파일 시스템 장애 빈도는 측정하지 않았다. 조회 완료와 모든 삭제의 성공을 확인한 뒤에만 등록을 해제한다. 준비·행 읽기·삭제 각 단계의 실패 시 등록과 캐시가 모두 롤백되고 접근 권한도 유지되는지 검사한다.

<a name="c22"></a>

## C22 · P2 · 재현 · 캐시 초기화가 도중에 실패하면 이미 지운 채보를 복구하지 못하고 변경 번호도 유지된다

[재구축](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L326)이 호출하는 [ClearChartMeta](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1216)는 [테이블별 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1639)를 별도 트랜잭션으로 묶지 않는다. 첫 삭제를 커밋한 뒤 다음 문장에서 실패하면 [변경 번호 증가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1676)에도 이르지 않는다. C07의 스캔 시작 전 검증 실패와 달리 DB 초기화 자체가 실패하는 경로다.

[cat_removal.cpp](probes/cat_removal.cpp)의 모드 2에서 폴더 DELETE만 거부했다. 호출 결과는 실패였지만 다른 세션에서 채보가 1개에서 0개로 줄었고 변경 번호는 전후 6이었다. 관련 캐시와 체크포인트 초기화를 한 트랜잭션으로 묶고 커밋 뒤에 변경을 알린다. 각 DELETE에 오류를 주입하고 이전 데이터와 변경 번호가 함께 보존되는지 검사한다.

<a name="c23"></a>

## C23 · P2 · 재현 · 폴더 해제의 새 변경 번호로 다른 세션이 삭제 전 목록을 읽을 수 있다

[등록 해제의 트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1267)은 [채보 삭제 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1587)와 [등록 삭제 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L2116) 각각 [공유 변경 번호](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L3564)를 올린 뒤 [커밋](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1277)한다. [기본 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4403)와 [스킨 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3412)은 이 번호가 바뀌어야 갱신하는 경로가 있다.

[cat_removal.cpp](probes/cat_removal.cpp) 모드 5에서 쓰기 연결에 커밋 직전 훅을 넣고 별도 읽기 세션으로 확인했다. 삭제 전에는 변경 번호 16에 1곡, 커밋 직전에는 18에 1곡, 커밋 뒤에는 18에 0곡이었다. 번호만 추적하는 소비자는 중간 상태를 새 목록으로 기억할 수 있다. 실제 화면에서의 지속 시간은 측정하지 않았다. 최상위 트랜잭션의 성공 후 한 번만 발행하고 커밋 거부 시에는 발행하지 않는지 확인한다.

<a name="c24"></a>

## C24 · P3 · 재현 · 폴더 해제 결과의 삭제된 채보 수에 아카이브 캐시 행도 더한다

[삭제 건수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1564)는 채보뿐 아니라 [솔리드 아카이브와 검색 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1569) 삭제에도 증가한다. [결과 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L705)은 이 합계를 [캐시된 채보 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L2055)로 표시한다.

[cat_removal.cpp](probes/cat_removal.cpp) 모드 4에서 채보 한 곡과 수록 채보 0개인 아카이브의 캐시 한 행을 넣었다. DB에 있던 곡은 1개인데 반환한 삭제 건수는 2였다. 변경 유무와 채보 개수를 분리하고 아카이브 캐시만 삭제하는 경우와 혼합 폴더에서 표시 문구를 검증한다.

<a name="c25"></a>

## C25 · P2 · 측정 · 일반 스캔 때마다 변경 없는 로컬 난이도표를 통째로 다시 저장한다

[라이브러리 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L280)은 로컬 난이도표 디렉터리를 읽고 가져온 건수가 있으면 화면을 갱신한다. [디렉터리 가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1331)는 매번 JSON을 읽고 파싱한다. [한 파일로 된 표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1367)는 헤더와 데이터를 다시 직렬화·파싱한 뒤 내용 비교 없이 교체한다.

[cat_table_costs.cpp](probes/cat_table_costs.cpp)에서 1천 곡과 단일 스테이지 코스 100개를 가진 파일을 수정 없이 두 번 가져왔다. 첫 번째는 SQLite 누적 변경 행 수가 1,201개 늘었고 두 번째는 2,401개 늘었다. 두 번 모두 가져오기 1건, 라이브러리 변경 번호 증가 1회였다. 소스와 참조 파일의 변경 여부 및 파서 버전을 저장해 변경 없는 교체와 알림을 생략한다. 파일은 그대로 두고 DB에서만 삭제한 표, 헤더는 같고 데이터 파일만 변경된 표도 검사한다.

<a name="c26"></a>

## C26 · P3 · 측정 · 난이도표를 한 번 저장할 때도 같은 INSERT를 채보 수만큼 다시 준비한다

[난이도표 교체 반복문](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryDifficulty.cpp#L834)은 [삽입 함수에서 매번 문장을 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryDifficulty.cpp#L713)하고 행 하나를 쓴 뒤 해제한다. C25와 별개로 새 표의 최초 가져오기에도 발생한다.

[cat_table_costs.cpp](probes/cat_table_costs.cpp)에서 SQLite 권한 콜백으로 `difficulty_table_entries`의 INSERT 준비를 셌다. 1천 곡을 처음 넣을 때와 다시 넣을 때 각각 1천 번이었다. 트랜잭션당 한 번 준비하고 바인딩·실행 상태를 초기화해 재사용한다. 원본 MD5 목록이 있는 행과 없는 행을 교대로 넣어 이전 값이 남지 않는지 확인한다.

<a name="c27"></a>

## C27 · P2 · 측정 · 스킨에서 난이도표 하나를 열면 모든 표의 곡 수와 각 코스의 전 스테이지를 동기 조회한다

[선곡에서 표 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1722)는 [메타데이터 로더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1791)를 동기 호출한다. [로더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryMetadataLoader.cpp#L153)는 [전체 표와 각 표의 곡 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryDifficulty.cpp#L926)를 다시 구해 원하는 표를 고른 다음 그룹마다 코스 목록, [코스마다 스테이지 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryMetadataLoader.cpp#L169)을 읽는다. 특정 코스를 고르기 전의 비용이다.

[cat_table_costs.cpp](probes/cat_table_costs.cpp)에서 1천 곡과 그룹 한 개를 고정하고 한 스테이지 코스를 1·10·100개 추가했다. 표 한 개를 열기 위한 로더의 읽기 문장은 각각 5·14·104개였다. 이미 읽은 표 정보는 같은 변경 번호에서 재사용하고 코스·스테이지를 표 단위로 묶어 읽거나 필요 시 지연 조회한다. 빈 그룹과 여러 그룹, 미설치 곡이 있는 코스에서도 정렬과 중복 스테이지가 보존되는지 검사한다.

<a name="c28"></a>

## C28 · P2 · 재현 · 로컬 난이도표의 갱신 버튼과 단축키가 항상 실패한다

[문서 폴더의 tables 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L664)에서 [로컬 JSON을 읽을 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1366) 원본 경로를 sourceUrl에 넣는다. [설정의 갱신 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L1787), [기본 선곡 단축키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuShortcuts.cpp#L64), [스킨의 표 갱신](../../../src/music_select/MusicSelectExternalActions.cpp#L121)은 모두 로컬 경로에서도 활성화된다. [설정의 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L437)과 [공용 갱신 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L124)이 사용하는 함수는 [HTTP 또는 HTTPS 외의 원본을 거부한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1304).

[cat_source.cpp](probes/cat_source.cpp)에서 같은 디렉터리의 header.json과 data.json을 정상적으로 가져온 뒤 갱신했다. 원본은 실제 헤더 경로와 같았고 오류는 `Difficulty table does not have an updateable source URL`이었다. [기존 단축키 테스트](../../../tests/music_select_external_actions_tests.cpp#L171)는 웹 URL과 빈 원본만 확인한다. 로컬 표는 해당 파일과 연결된 데이터를 다시 읽도록 경로를 분리하거나, 실행 전 제어를 비활성화하고 라이브러리 새로고침 방법을 안내한다. 두 파일 형식과 통합 파일 형식을 모두 검사한다.

<a name="c29"></a>

## C29 · P3 · 재현 · 설정에서 삭제한 로컬 난이도표가 다음 스캔 때 다시 나타난다

[설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L484)은 [DB 삭제 성공](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryDifficulty.cpp#L906)으로 완료를 알린다. 원본이 남아 있는 한 [라이브러리 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L280)마다 [등록 여부와 무관하게 가져온다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L1422).

[cat_source.cpp](probes/cat_source.cpp)에서 삭제 직후 0개, 같은 폴더 재검색 뒤 1개가 됐다. [기본 제공 표의 삭제 유지 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/difficulty_table_importer_tests.cpp#L774)는 로컬 파일을 다루지 않는다. 원본을 자동으로 지우지 않는다. 자동 동기화를 유지한다면 제거 확인 시 재등록 조건과 원본 이동 방법을 명시한다. 목록에서 지속적으로 제외하는 동작을 원한다면 소스별 제외 상태를 보관하고 재시작과 재검색 모두 검증한다.

<a name="c30"></a>

## C30 · P3 · 재현 · 난이도표 목록의 상대 링크가 문자열로 오면 빠지고 객체로 오면 처리된다

[문자열 항목 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L329)는 스킴 또는 슬래시로 시작하는 링크만 받는다. [객체의 url 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L314)는 같은 디렉터리의 JSON 파일명도 허용한다. 둘 다 [같은 URL 결합 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L396)를 쓰지만 문자열은 그 전에 걸러진다.

[cat_source.cpp](probes/cat_source.cpp)의 동일한 모의 목록 URL에서 `["header.json"]`은 표 0개, 웹페이지의 bmstable 헤더를 찾을 수 없다는 오류였다. `[{"name":"Demo","url":"header.json"}]`과 `["/demo/header.json"]`은 각각 표 1개를 가져왔다. 기존 URL 검증 정책을 유지하면서 상대 링크의 형식을 통일하거나 지원하지 않는 항목을 명시적으로 보고한다. 절대·상대 주소가 섞인 목록에서 건너뛴 수와 중복 제거도 함께 검사한다.

<a name="c31"></a>

## C31 · P3 · 측정 · 등록 해제한 폴더 트리의 경로와 날짜가 다음 전체 스캔 후에도 남는다

[등록 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1272)는 채보와 아카이브 관련 행을 삭제하되 folder 테이블에는 손대지 않는다. [다음 스캔의 폴더 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartScanStore.cpp#L1322)는 현재 루트에서 출발해 [그 아래 사라진 자식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartScanStore.cpp#L1304)만 지운다. 다른 등록 루트와 겹치지 않는 옛 경로에는 도달하지 않는다. 이 행들은 C17의 스캔과 [스킨 메타데이터 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryMetadataLoader.cpp#L132)에 계속 포함된다.

[cat_folders.cpp](probes/cat_folders.cpp)에서 서로 떨어진 두 루트 중 1천·1만·5만 개의 합성 하위 폴더를 가진 루트를 해제하고 남은 루트의 전체 스캔을 완료했다. 모두 등록 1건·채보 0건이었지만 옛 루트의 폴더 레코드는 각각 1천·1만·5만 개 그대로였다. [루트 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L311)는 등록 목록을 쓰므로 삭제한 루트가 화면에 그대로 보인다는 뜻은 아니다. 다른 등록과 겹치지 않는 폴더 정보도 같은 트랜잭션에서 정리하고 추가와 해제를 반복해 크기가 계속 늘지 않는지 본다.

<a name="c32"></a>

## C32 · P2 · 측정 · 스킨 선곡은 점수만 바뀌어도 전체 폴더 정보를 두 경로로 다시 수집한다

[점수 변경도 라이브러리 전체 갱신으로 이어지고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3412) [루트 목록을 다시 만들기 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L704)에 [폴더 테이블 전체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1429)와 [모든 채보의 서로 다른 폴더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1477)를 읽는다. [경로를 정규화해 합치는 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryMetadataLoader.cpp#L134)도 반복한다. [루트 목록 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L304)은 등록 항목만으로 물리 루트를 정하고 세부 폴더 정보는 [폴더를 열 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L437) 필요하다.

[cat_folders.cpp](probes/cat_folders.cpp)에서 각 폴더에 합성 채보 하나를 넣고 DB 변경 없이 메타데이터 로드와 루트 구성을 두 번 호출했다. 1천·1만·5만 폴더에서 루트 항목은 5개로 같았지만 매회 두 SELECT가 합계 2천·2만·10만 행을 반환했다. 전체 로더의 SQLite VM 명령은 매회 14,078·140,078·700,078개였다. 점수만 바뀌면 라이브러리 변경 번호가 같은 메타데이터는 재사용한다. 채보에만 존재하는 경로의 보완은 유지하고, 등록·스캔·점수 중 무엇이 바뀌었는지에 따라 재조회 횟수를 검사한다.

<a name="c33"></a>

## C33 · P2 · 재현 · 해시가 누락된 코스 스테이지를 생략한 채 짧아진 코스를 플레이 가능으로 표시한다

[코스는 스테이지의 순서와 내용으로 식별한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/features/courses.md#L5). 가져오기에서 [두 해시가 모두 없는 행을 건너뛰고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L945) [남은 행으로 코스 키를 만든다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryDifficulty.cpp#L852). [기본 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L5225)와 [스킨 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L704)은 이미 줄어든 목록의 미설치 여부만 확인한다. [시작 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2668)에도 그 목록이 들어간다.

[cat_courses.cpp](probes/cat_courses.cpp)에서 첫 곡과 마지막 곡을 설치한 것으로 두고 세 스테이지 중 가운데 곡의 제목만 제공했다. 결과는 2단계, 유효한 코스 키, 플레이 가능 표시였다. 가운데 곡의 해시를 넣고 미설치 상태로 두면 3단계가 유지되고 플레이 불가였다. 잘못된 원본 데이터가 있어야 발생한다. 식별할 수 없는 행이 있으면 코스 전체에 오류를 표시하거나 해당 위치를 미설치로 유지한다. 실제 두 곡짜리 코스 및 의도적인 반복 스테이지와 구별해 검사한다.

<a name="c34"></a>

## C34 · P3 · 재현 · 기호가 빈 이벤트 표에서 레벨이 누락되면 이름 없는 폴더가 생긴다

[빈 기호는 지원 형식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/difficulty_table_importer_tests.cpp#L304)이고 [레벨이 없는 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L871)도 허용한다. [기본 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3337)과 [스킨 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L673) 모두 기호와 레벨을 단순히 이어 붙인다. [기본 화면의 라벨](../../../src/view/LibraryFolderItemView.cpp#L143)에는 빈 문자열이 그대로 전달된다.

[cat_courses.cpp](probes/cat_courses.cpp)에서 기호가 빈 표에 레벨 없는 두 곡을 넣었다. 실제 스킨 표시 데이터가 `level=[] title=[]`이었다. C10의 집계 키와 독립적으로, 글자가 전혀 없으면 [코스 그룹처럼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1706) 미분류라는 지역화된 이름을 표시한다. 필터와 저장 키에는 원래 빈 값이 유지되는지 확인한다.

<a name="c35"></a>

## C35 · P3 · 코드 · 그룹이 있는 코스를 스킨에서 시작하면 결과에 그룹 이름이 두 번 붙는다

[가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L923)는 전체 코스명과 그룹·레벨을 따로 저장한다. [기본 화면의 레벨 라벨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L3371)과 달리 [스킨용 코스 제목](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L693)은 이미 전체 이름이다. 그런데 [스킨에서 시작할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2663) 앞에 그룹을 다시 붙여 [세션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/CourseGameplaySessionBuilder.cpp#L11)과 [결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1189)에 넘긴다.

[cat_courses.cpp](probes/cat_courses.cpp)는 [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/difficulty_table_importer_tests.cpp#L361)와 같은 형태의 `Course *1`을 사용했다. 실제 가져오기와 스킨 데이터 생성 결과는 그룹 `Course`, 제목 `Course *1`이었다. 장면의 이름 결합식만 복사해 세션 빌더에 전달하자 `Course Course *1`이 됐다. 실제 장면과 결과 저장까지 실행하지 않아 코드 근거로 분류했다. 스킨에서는 원래 전체 제목을 사용하고 그룹 유무와 관계없이 두 선곡 경로가 만든 코스명을 비교한다.

## 확인 후 집계에서 제외한 후보

- [검색어를 LIKE에 바인딩](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepositoryQueries.cpp#L1157)하므로 [cat_identity.cpp](probes/cat_identity.cpp)에서 A_B 검색에 AxB까지 2곡이 걸렸다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_selector_query_tests.cpp#L954)도 %, _를 검색어에 포함해 두 조회의 동작을 대조한다. 이 문자들을 와일드카드로 허용할지에 대한 명시적인 기준을 확인하지 못했다.
- [서로 다른 형식의 스테이지 배열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/DifficultyTableImporter.cpp#L654)은 이어 붙인다. [cat_source.cpp](probes/cat_source.cpp)에서 같은 곡을 charts와 md5에 한 번씩 적으면 2단계였다. 서로 다른 배열 사이의 병합 규칙이 불분명하고 같은 곡의 의도적 반복도 가능하므로 중복 버그로 단정하지 않았다.
- [설정의 예비 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L578)는 변경 건수만으로 성공을 판단한다. 실제 초기화에서는 [공용 작업을 연결](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L780)하고 [예비 경로 전에 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L503)하므로 실제 호출 사례를 확인하지 못했다.
- [일부 루트의 전체 모드 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L3128)도 스캔 체크포인트를 지운다. 다만 [폴더 등록 때 이미 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1864)하며 [메타데이터 재구축 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_library_scanner_tests.cpp#L2140)와 [범위 스캔의 완료 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_library_scanner_tests.cpp#L3658)는 별도로 보호한다. 이 동작 자체로 다른 루트의 작업을 잃는 경우를 분리해 재현하지 못했다.
