# 결과 화면·기록 창·결과 이미지

검토 기준과 분류는 [전체 색인](README.md)을 따른다. [기록 저장소와 최고 기록](records.md), [리플레이 보관·재시도와 영상](replay.md), [판정](judgement.md)은 별도로 정리했다.

<a name="u01"></a>

## U01 · P2 · 코드 · OpenGL ES에서 결과 사진과 공유 이미지의 상하가 뒤집힌다

- [기본·원격·스킨 결과 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3281)은 저장과 공유에 같은 렌더러를 쓴다. [위가 0인 직교 투영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L310)으로 그린 텍스처를 [읽은 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L757) 알파만 수정하고 [첫 행부터 PNG에 넣는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L221). [Android의 GL ES 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L410)처럼 `originBottomLeft`가 참이면 첫 행은 화면의 맨 아래다. 고정된 bgfx 하위 모듈의 `src/renderer_gl.cpp` 3559–3580행에서 GL 읽기와 색상 순서만 보정하는 처리를 확인했다.
- [요약 이미지 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L991)처럼 [행 순서 보정 함수](../../../src/rendering/ImageReadback.h#L8)를 호출한다. 위·아래에 서로 다른 색을 둔 결과에서 기본·스킨 PNG와 실제 화면의 순서를 GL ES와 Metal 양쪽에서 검증한다. GL 기기 캡처는 수행하지 않았다. BGA를 그리는 [F01](graphics.md)과 발생 위치가 다르다.

<a name="u02"></a>

## U02 · P2 · 재현 · 마지막 PNG 쓰기가 실패해도 결과 화면에 저장 성공을 표시한다

- [일반 결과 PNG 쓰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L254)는 최종 경로를 바로 열고 [IEND까지 버퍼에 쓴 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L286) 성공을 반환한다. 소멸자가 버퍼를 비우고 파일을 닫는 중에 난 오류는 반환값에 반영되지 않는다. [내보내기 성공 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L769)를 거쳐 데스크톱·Android에서는 [저장 완료 문구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3330)가 나온다. 원격 결과의 [추가 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporterPresentation.cpp#L65)도 파일 존재만 확인한다.
- [res_png.cpp](probes/res_png.cpp)는 실제 PNG 쓰기 함수를 임시 디렉터리에서 호출했다. 1,920×1,080 흰 화면은 보통 10,578바이트였다. 실험 프로세스의 파일 크기 상한을 10,577바이트로 하면 마지막 바이트가 빠졌는데도 성공하고 오류 문구가 비었다. 5,289바이트와 1바이트 상한에서는 실패를 반환했지만 잘린 파일이 남았다. OS 사진 보관함과 공유 시트는 호출하지 않았다.
- [기존 스트립 작성기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/PngStripWriter.h#L60)처럼 임시 파일에서 닫기까지 성공한 후에만 게시하고 실패 시 임시 파일을 제거한다. 쓰기 도중과 닫기 실패를 나눠 기존 파일 보존·오류 표시·공유 중단까지 검사한다.

<a name="u03"></a>

## U03 · P2 · 코드 · 같은 초에 만든 결과 사진이 기존 사진을 덮어쓴다

[초 단위 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L162)과 정리한 제목만으로 [일반 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L863), [스킨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L1032), [원격 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.h#L118)의 파일명을 정한다. 원격 결과의 한글 전용 제목은 모두 [같은 기본 이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.h#L107)이 된다. 대상이 이미 있어도 [출력 스트림](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L254)은 기존 내용을 잘라 낸다. [저장 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3318)은 한 번의 처리가 끝나면 즉시 재사용할 수 있다. 같은 제목으로 연속 저장하거나 같은 현지 시각이 다시 온 경우에 앞선 사진이 사라질 수 있다. 공유는 [요청별 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L902)를 사용한다. 저장 시 이름이 겹치면 원자적으로 별도 이름을 확보하고, 고정 시각에 두 가지 내용을 저장해 두 파일이 각각 유지되는지 확인한다.

<a name="u04"></a>

## U04 · P3 · 측정 · 한 장의 사진을 저장할 때 원본 크기에 가까운 메모리 세 벌을 동시에 잡는다

[GPU에서 읽은 BGRA](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L755)가 살아 있는 동안 [행 필터를 붙인 RGBA](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L218)와 [최대 압축 크기 버퍼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L242)를 추가 할당한다. [res_png.cpp](probes/res_png.cpp)에서 실제 `mz_compressBound`와 벡터 크기 식으로 합산한 값은 1,920×1,080에서 25,715,036바이트, 3,840×2,160에서 102,855,224바이트다. GPU 메모리·압축기 내부 공간을 제외한 계산이며 앱 RSS 측정은 아니다. [화면 스레드에서 동기 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3318)하는 동안 최고 압축 단계까지 실행한다. 기존 [행 단위 압축](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/PngStripWriter.h#L37)을 재사용해 원본 이외 두 버퍼를 줄이고 같은 화소의 복원 결과와 최대 할당량·저장 시간을 비교한다.

<a name="u05"></a>

## U05 · P2 · 재현 · 실패한 코스 곡의 상세 BP에서 남은 노트를 빼고 표시한다

[코스 상세 모델](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultPresentationModel.cpp#L585)은 BAD + POOR + KPOOR만 합산하고 [종합 화면의 곡별 상세](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2980)에 BP로 표시한다. [저장값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ModernResult.cpp#L334)과 [랭킹 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L140)는 여기에 전체 노트 수에서 통과한 노트 수를 뺀 값도 포함한다. [기존 코스 복원 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/course_record_actions_tests.cpp#L441)와 같이 5개 중 PGREAT 1개, BAD 1개 직후 게이지가 0이 된 상태를 [res_records.cpp](probes/res_records.cpp)에서 만들었다. 상세 BP는 1이었고 미통과 3개를 더한 BP는 4다. 최종 화면에 들어간 뒤 상세를 열면 발생하며 미시작한 다음 곡은 별도다. 저장·복원·상세에서 같은 산식을 공유하고, 미통과 수를 복원할 수 없는 구형 기록과 완주도 나눠 검증한다.

<a name="u06"></a>

## U06 · P2 · 재현 · 원격 14키의 양쪽 랜덤 옵션이 모두 NORMAL 필터로 들어간다

[Tachi 파서](../../../src/ir/tachi/TachiUserScoreParser.cpp#L204)는 DP 옵션을 `RANDOM / MIRROR`처럼 합친다. [기록 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordSummary.cpp#L528)은 전체 문자열을 1P에 넣고 2P를 비운다. [필터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayRecordFilters.h#L178)가 이 합성 문자열을 [알 수 없는 단일 옵션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L139)으로 처리한다. [res_records.cpp](probes/res_records.cpp)의 유효한 원격 14키 기록에 RANDOM, MIRROR, NORMAL 조건을 각각 적용하면 거짓, 거짓, 참이었다. [결과 스킨 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L924)와 같이 두 옵션을 분리하고 NONRAN은 명시적으로 NORMAL에 대응시킨다. 7키, 양쪽 동일·상이한 14키, 한쪽만 NONRAN인 경우에 표시와 필터를 대조한다.

<a name="u07"></a>

## U07 · P3 · 재현 · 기록 목록에서 AAA로 보이는 점수가 AAA 필터로 사라진다

[등급 유틸리티](../../../src/ScoreRankUtils.h#L27)는 26/27 이상, 만점 미만을 내부적으로 `MAX -`로 분류하고 [목록 문구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordFormatting.h#L129)에는 AAA로 합친다. [필터 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L445)과 [필터 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayRecordFilters.h#L210)은 두 등급을 따로 취급한다. [res_records.cpp](probes/res_records.cpp)에서 195/200점이 AAA로 보이지만 AAA 조건에서 제외되고 MAX -에서만 조회됐다. 점수 산정에는 문제가 없다. 세부 등급을 유지해야 한다면 행에도 구분을 표시한다. 두 등급의 경계와 만점에서 표시 등급으로 조회한 기록이 남는지 확인한다.

<a name="u08"></a>

## U08 · P3 · 재현 · 시각 정보 없는 구형 로컬 기록에 IR 기록이라고 표시한다

[구형 단곡](../../../src/repositories/ReplayRepositoryLegacySummaries.cpp#L135)과 [코스](../../../src/repositories/ReplayRepositoryLegacySummaries.cpp#L177)는 생성 시각이 없을 수 있다. [기록 행 제목](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ResultRecordListView.h#L151)은 시각이 비면 출처와 관계없이 [IR 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L1367)을 사용한다. [res_records.cpp](probes/res_records.cpp)의 로컬 구형 단곡과 코스는 모두 `isLocal() == true`, IR 배지 숨김이었지만 제목은 `IR Record`였다. 로컬인 경우에는 시각 미상 또는 구형 기록으로 표시하고 같은 뷰에 원격·구형·자동 연주 행을 순차로 연결해 확인한다.

<a name="u09"></a>

## U09 · P2 · 측정 · 기록 창을 닫은 뒤에도 전체 목록과 게이지 이력이 세 벌씩 남는다

- [최초 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L1249)에서 보존한 원본을 [필터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayRecordFilters.h#L238)가 통째로 복사하고 [화면 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L1449)이 [다시 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L291)한다. [모달을 닫아도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L1137) 선택만 비운다. 각 행에 [현행 결과 전체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordSummary.cpp#L439)가 포함된다. 리플레이 파일 자체를 읽는 비용과는 별개다.
- [res_records.cpp](probes/res_records.cpp)로 bgfx Noop에서 [상한인 1,024건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ReplayRepository.h#L487), 행마다 게이지 값 1천 개로 실제 모달을 열고 닫았다. 원본과 RecyclerView 모두 1,024행을 유지했고 모든 행의 게이지 메모리 주소가 서로 달랐다. 이 빌드에서 행 객체 4,192바이트와 게이지 4,000바이트씩, 중간 필터 결과까지 세 벌을 합하면 24MiB다. 문자열·용량 여분·버튼 콜백을 제외한 계산이다.
- 원본 하나와 정렬한 인덱스로 [기존 항목 공급자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/RecyclerView.h#L304)를 사용하고 다음 열기에서 다시 조회하는 자료는 닫을 때 해제한다. 필터를 바꿀 때 같은 행의 선택·스크롤·업로드 대상 보존과 숨김 후 해제를 확인한다.

<a name="u10"></a>

## U10 · P3 · 측정 · 스킨 선곡에서 기록 창을 한 번 열면 닫은 뒤에도 매 갱신마다 옵션 페이지 배치를 다시 계산한다

[처음 열 때 생성한 모달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L36)은 [선곡 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3511)에서 숨김과 화면 크기 변경 여부를 확인하지 않고 `resize`를 호출한다. [시청·내보내기·삭제 확인·필터 페이지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L1178)에서 매번 [Yoga 레이아웃](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ScrollView.cpp#L107)을 요청한다. [res_records.cpp](probes/res_records.cpp)에서 창을 닫은 뒤 크기를 고정하고 1천 번 호출하는 데 3회 각각 221.2/237.5/156.9ms가 들었다. bgfx Noop과 저장소 폰트를 사용했고 다른 작업도 돌아간 개발 장비의 수치다. [기본 메뉴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L9339)와 같이 숨긴 동안 생략하고, 보일 때는 화면 크기·안전 영역·버튼 표시가 바뀐 경우에만 배치한다. 다시 열기·회전·행 선택 때 동작 버튼이 노출되는지도 검증한다.

<a name="u11"></a>

## U11 · P2 · 코드 · 리플레이가 없는 MIRROR 기록을 열면 결과와 사진에 NORMAL이 표시된다

[현행 단곡 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultRecordFormatting.h#L69)은 저장한 양쪽 레인 옵션과 시드를 읽는다. [기록 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartRecordActions.cpp#L28)는 리플레이를 준비할 수 없어도 점수와 채보를 복원한다. 이때 [선곡 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectSceneRecords.cpp#L256)은 옵션이 들어 있는 `provenance`와 빈 재시도 자료를 함께 넘긴다. [결과 생성자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L639)에서 [표시용 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L245)가 연습·리플레이·재시도 자료만 보고 [NORMAL](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L371)을 선택한다. [기본 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultPresentationModel.cpp#L461)과 [사진](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3311)이 모두 영향을 받는다. 재시도 허용 여부와 독립적으로 저장된 1P·2P 옵션을 표시하고, 같은 MIRROR 단곡과 양쪽이 다른 DP 기록을 리플레이 유무에 따라 열어 목록·화면·사진이 일치하는지 확인한다.

<a name="u12"></a>

## U12 · P2 · 코드 · 코스 중단 확인창 위에서 다음 곡 버튼을 누를 수 있다

플레이 중인 코스의 곡별 결과에 외부 스킨을 사용하면 [뒤로와 다음 곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2232)이 함께 제공된다. [뒤로를 눌러](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2322) 여는 [중단 확인창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3145)은 같은 부모 아래 [터치 버튼 패널](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2294)보다 아래다. z값이 각각 100과 1,900이고 [정렬한 자식을](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L1036) [역순으로 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/View.h#L554)한다. [코스 상세창만 전용 입력 처리를 거치므로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4632) 취소나 중단을 선택하기 전에도 [다음 곡 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2387)이 [전환을 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3367)할 수 있다. 확인창을 최상단으로 올리고 입력을 이 창에서만 처리한다. 마우스와 터치로 확인창이 열린 동안 다음 곡·저장·숨기기가 실행되지 않고 취소하면 다시 작동하는지 검증한다.

<a name="u13"></a>

## U13 · P2 · 코드 · 랭킹이나 코스 중단 확인창을 보는 도중 스킨 시간이 끝나면 자동으로 나간다

[스킨 종료 타이머](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4693)는 코스 상세·저장 결정 등에서는 멈추지만 [랭킹 창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2893)과 [코스 중단 확인창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3215)은 검사하지 않는다. 그 상태로 전환 효과가 시작되면 [창 입력까지 차단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4628)되고 단곡은 종료, 코스는 다음 곡으로 진행한다. U12의 버튼을 누르지 않아도 발생하는 경로다. 코스 리플레이에서는 [별도 휴식 타이머](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4267)가 같은 확인창을 건너뛴다. 전환을 예약할 때와 실행할 때 모두 열린 창을 검사하고 닫힌 뒤 남은 시간을 이어 간다. [기존 시간 제한 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/result_skin_timeout_fixture.cpp#L283)에 두 창을 연 채 제한을 넘기고 닫은 뒤 딱 한 번 전환하는 경우를 추가한다.

<a name="u14"></a>

## U14 · P2 · 코드 · 시작에 성공한 결과 스킨이 도중에 실패하면 기본 점수표가 나오지 않는다

[결과 화면 구성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4305)에서 스킨 시작에 실패하면 기본 레이아웃을 만들지만 성공하면 비어 있는 루트를 그대로 붙인다. 이후 [문자열 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4683) 또는 [프레임 렌더링](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4722)에 실패하면 [오류 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2473)는 스킨을 제거하고 앱 버튼을 복구한 뒤 안내창만 붙인다. 다음 프레임부터 스킨도 기본 점수표도 없어 점수와 판정 세부 정보를 확인할 수 없다. 프레임 종료 후 기존 결과 모델로 기본 화면을 만들되 저장이나 제출은 반복하지 않는다. 시작 실패와 첫 프레임 이후 실패를 따로 주입하고 [버튼 복구 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/result_presentation_model_tests.cpp#L1533)에 실제 점수표와 그래프 표시도 추가한다.

<a name="u15"></a>

## U15 · P3 · 재현 · 빈 구간 뒤의 마지막 게이지 값이 원격 결과와 사진에서 사라진다

[Tachi 기록](../../../src/ir/tachi/TachiUserScoreParser.cpp#L142)은 표본 사이의 빈 값을 유지하고 [그래프 모델에 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultPresentationModel.cpp#L562)한다. [선분은 빈 값에서 끊고 점은 일정 간격으로 생략](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultGaugeHistory.cpp#L185)하는데 [결과 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L177)과 [PNG](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L350)는 이 선분과 점만 그린다. [res_graph.cpp](probes/res_graph.cpp)에서 20이 78번 나온 뒤 빈 값과 95가 오면 마지막 점이 남았다. 20을 한 번 더 넣어 유효한 값이 80개가 되면 마지막 값의 인덱스는 80이지만 선분과 표시점은 모두 78에서 끝났다. 연속 구간마다 양 끝점과 단독점을 보존하고 79·80개 경계 및 중간 단독점을 검증한다.

<a name="u16"></a>

## U16 · P2 · 재현 · 연습에서 한 회차를 골라도 사진에는 첫 그룹 합산 통계가 들어간다

[여러 회차가 있는 연습](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L7425)에서 [회차 또는 그룹을 선택](../../../src/scene/PracticeAnalyticsView.cpp#L592)하면 화면의 분석 모델만 바뀐다. 기본 결과를 [저장·공유할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3309)는 [분석 모델을 새로 만든 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1364) [세 사진 영역](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L680)에 전달한다. [기본 선택은 그룹 0의 합산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeResultModel.cpp#L112)이다. [res_analysis.cpp](probes/res_analysis.cpp)에서 −5ms와 +7ms 두 회차로 화면과 사진에 쓰는 실제 뷰를 만들었다. 화면은 두 번째 회차의 1건 평균 +7ms, 사진은 2건 평균 +1ms를 표시했다. bgfx Noop에서 텍스트를 확인했고 최종 화소는 비교하지 않았다. 화면의 선택과 이미 계산한 분석 자료를 함께 전달하고, 서로 다른 배속 그룹·개별 회차에서 요약·히스토그램·레인·구간의 표본이 모두 일치하는지 검사한다.

<a name="u17"></a>

## U17 · P2 · 재현 · 긴 게이지 그래프의 그리기 요청이 누락돼도 사진 저장을 계속한다

- [결과 검증](../../../src/ResultContracts.h#L160)은 [100만 표본까지](../../../src/DurablePayloadLimits.h#L9) 허용한다. [사진 그래프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L350)는 모든 인접 표본마다 [정점 네 개](../../../src/rendering/SimpleBatchRenderer.cpp#L104)를 만든다. 30만 개일 때 선분만으로 19,199,936바이트여서 [프레임의 16MiB 한도](../../../src/rendering/BgfxInitLimits.h#L7)를 넘는다. [배치 렌더러](../../../src/rendering/SimpleBatchRenderer.cpp#L279)는 실패한 요청을 버리고 실패를 기록한다.
- [res_render.cpp](probes/res_render.cpp)에서 임시 디렉터리에 저장소의 `shaders/`를 연결하고 앱의 버퍼 한도로 bgfx Noop에서 실제 사진용 그리기 함수를 호출했다. 1,024×288에 일정한 값 50을 그릴 때 10만 개는 전부 접수됐고 30만 개는 네 번 거부됐다. 두 이력 모두 결과 검증을 통과했다. [일반 화면의 제출 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1935)와 달리 [내보내기는 곧바로 읽기와 파일 쓰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L749)로 넘어간다. 거부까지 재현했고 최종 PNG 처리 경로는 코드로 확인했다.
- 그릴 폭에 맞춰 열마다 최솟값·최댓값과 끊긴 지점을 남기고, 프레임을 넘기기 전에 제출과 UI 배치의 성공 여부를 모두 확인한다. 작은 버퍼를 주입해 빠진 그래프가 있는 사진의 저장과 공유를 막는지 확인한다.

<a name="u18"></a>

## U18 · P3 · 측정 · 게이지 이력을 선분과 연속 구간 배열에 중복 보관한다

[그래프 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultGaugeHistory.cpp#L163) 중 유효한 점을 별도 배열에 모으고, [각 점을 구간 배열과 양옆의 선분에도 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultGaugeHistory.cpp#L182)한다. [화면에 보관되는 모델](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L235)의 구간 배열은 [그릴 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L177) 쓰이지 않는다. [res_graph.cpp](probes/res_graph.cpp)에서 [원격 상한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ir/IrRemoteScoreModels.h#L14)인 연속 10만 개를 넣었을 때 구간의 점 배열은 3MiB, 선분은 6MiB, 표시점은 1,536바이트를 확보했다. 생성 중 임시 배열 240만 바이트와 원본은 별도다. U17에서 다룬 GPU 전송과 독립된 CPU 메모리다. 점과 구간 경계만 보관해 이웃을 순회하고 기존 색·빈 구간·표시점 위치와 할당량을 비교한다.

## 검증 대기

- [기본 화면에서 게이지 종류를 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L4407)한 뒤 [사진은 첫 종류](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ResultImageExporter.cpp#L805)를 쓴다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/result_presentation_model_tests.cpp#L548)는 최초 표시만 비교한다. 사진이 플레이 종료 시점의 게이지로 고정되는 것이 의도인지 확인이 필요하다.

## 제외한 후보

- [자동 연주에서도 기본 모바일 공유 버튼을 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L2204)하지만 [생성 함수에서 비활성화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L3258)한다. 공유문 생성을 포함한 호출 경로에서 실제 외부 공유는 실행하지 않았다.
- [원격 BREAK에 BP를 사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultPresentationModel.cpp#L523)하는 것은 [테스트가 명시한 동작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/result_presentation_model_tests.cpp#L792)이다. 로컬의 콤보 끊김과 개념 차이가 있지만 임의로 같은 계산식을 요구하지 않았다.

- Clang이 지적한 [시청 옵션 포인터 역참조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L988)는 직전 조건이 널을 허용하지만, [생성 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L495)는 항상 새 스크롤 뷰를 반환한다. [옵션 페이지를 감싼 뷰](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L618)를 [모달 반환 전 할당](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ReplayRecordsModal.cpp#L1060)한 뒤 다시 비우는 코드가 없다. 정상적으로 반환된 모달에서 해당 포인터만 널이 되는 경로를 찾지 못했다.
