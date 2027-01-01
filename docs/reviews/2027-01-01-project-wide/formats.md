# 채보 형식·시간 계산·차트 뷰어

[검토 기준](README.md)에 맞춰 저장소의 BMS·PMS·bmson 파서와 이를 직접 사용하는 뷰어를 조사했다. [fmt_source.cpp](probes/fmt_source.cpp)는 합성 문자열을 실제 `Parser::Parse`와 소스 표시 함수에 넣는다. 파일 첫머리 명령으로 검토 시점의 [뷰어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L317)에서 분기 목록, 노트 순회, 시간 변환 메서드만 임시 파일 두 개로 추출해 같은 디렉터리에 둔다. 호스트 이름만 바꿨다. 차트 데이터와 메서드 출력을 비교했으며 UI, 기기, 실제 음원이나 영상은 실행하지 않았다. 파서 수정은 [생성 파일 규칙](../../../AGENTS.md#L20)에 따라 별도 bms-parser-cpp 저장소에서 진행해야 한다.

<a name="p01"></a>

## P01 · P2 · 재현 · UTF-8 BOM 직후 첫 줄의 지시문을 읽지 않아 채보가 열리지 않는다

[인코딩 감지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L3371)는 BOM이 있으면 UTF-8을 선택하지만 첫 바이트부터 디코딩한다. [행 분류](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4107)는 첫 문자가 `#`인 경우만 처리한다. [소스 색상 표시](../../../src/view/BmsSyntax.cpp#L88)에서는 같은 BOM을 건너뛰므로 화면에서는 첫 지시문도 정상처럼 보일 수 있다.

[실험](probes/fmt_source.cpp#L88)에서 첫 줄 `#BPM 120`, 다음 두 줄 `#TITLE Melody`, `#00011:0102`만 있으면 노트 2개였다. 맨 앞에 UTF-8 BOM 세 바이트를 추가하면 [초기 BPM 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4785)에서 파싱이 중단됐다. 제목을 첫 줄로 옮기면 채보는 열렸지만 제목이 비었다. 원본 바이트를 유지한 채 지시문을 읽을 때만 선두 BOM을 한 번 건너뛴다. 기존 호환 정책과 첫 줄이 제목·템포·주석인 경우를 구분해 검증한다.

<a name="p02"></a>

## P02 · P2 · 재현 · 첫 박에서 BPM을 정한 정속 채보가 0~120 BPM 변속으로 표시된다

[시작 템포 대체 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4298)는 0마디 첫 셀의 BPM을 허용한다. 하지만 [최솟값 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4348)는 여전히 헤더의 0을 사용한다. [실험](probes/fmt_source.cpp#L86)의 `#00003:78`과 `#BPM01 120` + `#00008:01`은 모두 노트 2개, 전 구간 120 BPM이었다. 메타데이터의 시작·최소·최대는 0/0/120이었다. [뷰어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3243)는 0~120으로 쓰고 [상세 정보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ChartDetailsView.cpp#L93)는 대시를 표시하며 [선곡 속성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectPropertyProjection.cpp#L585)은 변속으로 분류한다. [같은 첫 박을 배속 계산에 넣으면](probes/fmt_timing.cpp#L56) [START 기준값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BeatorajaHiSpeedChart.cpp#L47)이 0이라 [배속 재계산을 건너뛴다](../../../src/scene/play/BeatorajaHiSpeed.h#L210). 500ms 기준 START는 1배, MAIN은 4배였다. 원본 헤더 부재는 따로 보존하고 표시용 시작값과 범위를 확정된 첫 템포에서 계산한다. 이후 실제 BPM 변화가 있는 경우도 확인한다.

<a name="p03"></a>

## P03 · P2 · 재현 · 중첩 RANDOM 뒤에 오는 독립 분기에서 다른 선택값을 표시하고 바꾼다

[파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4117)는 건너뛴 바깥 IF 안의 RANDOM도 소비한다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_source_tests.cpp#L50)도 이 동작을 명시한다. [분기 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4927)은 그 안쪽 항목을 건너뛴 뒤 표시 항목 수를 파서 배열의 인덱스로 사용한다. [선택을 바꿀 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3198)도 표시 순서대로 값을 재구성한다.

[중첩 예시](probes/fmt_source.cpp#L85)의 파서 값은 `[2, 1, 3]`이다. 독립된 11행 `#RANDOM 3`에서 실제 노트와 소스 강조는 3번 분기 `03`이었다. 목록에는 1/3이 나타났다. 이 행을 바꾸면 두 번째 값이 교체되고 세 번째는 새로 뽑힌다. 각 지시문에 파서가 소비한 원래 인덱스를 기록해 표시 여부와 분리한다. 앞 분기를 바꾸거나 뒤 분기만 바꿔도 무관한 선택이 유지되는지 검증한다.

<a name="p04"></a>

## P04 · P2 · 재현 · UTF-16 또는 CR 줄바꿈 채보의 RANDOM 메뉴가 비어 있다

[파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4035)와 [소스 보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartSourceDocument.h#L9)는 문자셋을 감지하고 CR도 줄바꿈으로 읽는다. [분기 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4800)은 Shift-JIS로 고정하고 [LF에서만 행을 자른다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4869). [같은 두 갈래 예제](probes/fmt_source.cpp#L76)를 LF BMS, CR PMS, UTF-16LE BOM BMS로 읽었다. 세 경우 모두 선택값 2, 노트 한 개, 강조 `02`였다. 메뉴 항목 수는 1/0/0이었다. [지원하는 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_source_tests.cpp#L88)을 공통 디코더로 읽고 LF·CR·CRLF에서 행 번호와 선택 항목을 비교한다.

<a name="p05"></a>

## P05 · P3 · 재현 · 전각 숫자로 쓴 IF에서 선택하지 않은 분기까지 소스에 강조한다

[정수 파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L3042)는 전각 십진 숫자를 지원한다. [강조 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartSourceDocument.h#L71)의 `from_chars`는 같은 숫자를 읽지 못해 조건 자체를 건너뛴다. [UTF-8 예시](probes/fmt_source.cpp#L84)의 `#RANDOM ２`에서 2를 선택하자 파서는 `02`의 레인 하나만 생성했지만 전체 구간에서 `01`과 `02` 모두 강조됐고 목록도 비었다. [연습 범위 계약](../../features/practice-and-analysis.md#L23)에 맞게 파서의 분기 해석을 공유하고 전각 인수와 ASCII 인수를 섞어 검사한다.

<a name="p06"></a>

## P06 · P2 · 재현 · 한 줄짜리 bmson 원문에서 한국어·일본어가 깨진다

[bmson 파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L152)는 JSON 바이트를 직접 읽는다. [원문 보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L2838)는 형식 구분 없이 [BMS용 인코딩 추정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L3386)을 사용한다. 앞 64KiB에 `#`, CR, LF가 없으면 UTF-8 검사 결과가 맞아도 [MS932로 돌아간다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L3417).

[공백을 줄인 JSON](probes/fmt_source.cpp#L92)에서 메타데이터는 `한글`, 원문 표시는 `﨑懋ｸ�`였다. `風`도 `鬚ｨ`로 바뀌었다. 원문에서 복사할 때도 달라진 문자열이 전달된다. bmson은 로더와 같은 UTF-8 해석을 적용하고 한 줄·여러 줄·BOM 유무를 조합해 제목과 원문을 비교한다.

<a name="p07"></a>

## P07 · P2 · 재현 · BMS에서 보이는 지뢰가 bmson 차트 뷰어에서는 빠진다

[BMS 지뢰](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.hpp#L6462)는 일반 슬롯에 들어가고 [bmson 지뢰](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L657)는 전용 배열에 들어간다. [뷰어 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L1782)는 일반·숨김 배열만 읽어서 [지뢰 색상 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L1893)에 bmson 지뢰를 넘기지 못한다. [공통 노트 식별](../../../src/ChartPlayability.h#L68)은 두 저장 위치를 모두 읽는다.

[120 BPM, 단타 하나와 별도 레인의 1초 지뢰 하나](probes/fmt_source.cpp#L91)에서 양쪽 메타데이터 모두 지뢰 1개였다. 실제 뷰어 순회 콜백으로 받은 지뢰는 BMS 1개, bmson 0개였다. 전용 배열도 포인터 중복 없이 읽고, [일반 노트·홀드에 겹쳐 제외되는 지뢰](../../features/bmson.md#L51)는 다시 나타나지 않아야 한다.

<a name="p08"></a>

## P08 · P2 · 측정 · 뷰어가 고스트 한 개를 열 때 판정마다 첫 시각부터 다시 찾는다

[고스트 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L523)는 [각 표시 이벤트](../../../src/ReplayGhostUtils.h#L76)와 [미스](../../../src/ReplayGhostUtils.h#L152)에 대해 [시간을 박으로 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L1559)한다. 매번 첫 두 시각부터 시작한다. 서로 다른 타임라인 N곳에서 제때 한 번씩 입력한 경우 구간 검사 횟수는 N(N−1)/2이다.

[합성 120 BPM, 마디당 16개](probes/fmt_source.cpp#L98)에서 실제 변환 메서드만 전 시각에 한 번씩 적용했다. 5회 중앙값은 992/2,000/4,000/8,000개에서 1.38/5.30/81.11/489.80ms였다. 다른 검사가 병행된 개발 환경에서 두 번째 실행은 1.24/5.91/128.17/546.14ms였다. 두 차례 추가 실행에서는 같은 순서로 1.52/5.31/21.55/331.42ms와 1.76/7.54/79.35/231.73ms였다. 8천 개는 구간 31,996,000번이다. 정렬된 시각을 이진 탐색하거나 순차 입력이면 직전 위치를 재사용한다. STOP 시작·끝과 동일한 시각, 마디 경계, 마지막 노트 뒤 변환이 유지되는지 확인한다.

<a name="p09"></a>

## P09 · P2 · 재현 · 같은 단타와 지뢰 배치에서 BMS와 bmson의 MAIN 기준 배속이 다르다

[MAIN 계산 계약](../../../src/scene/play/BeatorajaHiSpeedChart.h#L10)은 연주할 노트 수를 사용한다. 하지만 [롱노트가 아닌 모든 일반 슬롯](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BeatorajaHiSpeedChart.cpp#L13)을 세므로 P07에서 확인한 저장 방식에 따라 BMS 지뢰만 합산된다. [시작 시 배속](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3629)이 이 값을 쓴다. [별도로 계산하는 플레이 속성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldChartVisualModel.cpp#L212)에도 같은 집계 조건이 있다.

[fmt_timing.cpp](probes/fmt_timing.cpp#L48)에서 120 BPM의 단타 하나, 180 BPM의 단타 두 개를 놓고 120 구간에 지뢰 둘을 추가했다. 두 형식 모두 단타 3개, 지뢰 2개다. MAIN은 지뢰가 없는 BMS와 지뢰가 있는 bmson에서 180, 지뢰가 있는 BMS에서만 120이었다. 표시 시간 500ms, 레인 커버 0%의 [초기 배속](../../../src/scene/play/BeatorajaHiSpeed.h#L148)이 2.67에서 4로 바뀌었다. 지뢰가 판정 노트 가중치에 들어가지 않도록 공통 규칙을 쓰고, 일반 LN·CN 꼬리와 [동률 해소 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/playfield_chart_visual_model_tests.cpp#L181)를 보존한다.

<a name="p10"></a>

## P10 · P3 · 측정 · BPM 값이 계속 바뀌는 채보의 MAIN 계산이 제곱으로 증가한다

[집계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BeatorajaHiSpeedChart.cpp#L84)가 타임라인마다 지금까지 본 BPM 배열을 처음부터 선형 탐색한다. [합성 bmson](probes/fmt_timing.cpp#L87)에서 24펄스마다 BPM을 하나씩 썼다. 512/1,024/2,048/4,096개 시각에 모두 120을 쓰면 계산 3회 중앙값이 0.008/0.017/0.033/0.064ms였다. 120부터 매번 0.01씩 올리면 0.086/0.229/0.842/3.832ms였다. 마지막 경우 서로 다른 BPM을 찾는 데만 8,386,560번 비교한다. 파싱은 측정에서 제외했다. [메타데이터 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldChartVisualModel.cpp#L235)은 BPM 비트값으로 위치를 바로 찾는다. [시작 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L3629)에서 두 방식으로 같은 채보를 각각 집계하므로 이 인덱스를 쓰는 계산을 공유하고 최초 등장 순서 및 동률 결과를 비교한다.

<a name="p11"></a>

## P11 · P2 · 재현 · 중괄호로 시작하는 설명 한 줄 때문에 BMS·PMS 전체가 열리지 않는다

[소스 문법](../../../src/view/BmsSyntax.cpp#L92)과 [BMS 행 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4107)는 지시문이 아닌 일반 설명 행을 허용한다. 하지만 [형식 판별](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L702)은 파일명에 `.bms`나 `.pms`가 명시돼도 첫 비공백 문자가 `{`이면 [bmson으로만 시도한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L3893).

[첫 행 비교](probes/fmt_timing.cpp#L58)에서 `(artist memo)`로 시작하면 두 형식 모두 3노트를 읽었다. 설명을 `{artist memo}`로 바꾸면 두 경우 모두 결과가 없었다. 알려진 텍스트 채보 확장자와 경로 없는 버퍼를 구분해 판별하고, 확장자가 없거나 대소문자가 다른 실제 JSON 입력을 함께 검사한다.

<a name="p12"></a>

## P12 · P3 · 재현 · 전각 숫자로 기록한 레벨 12를 상세 화면에서 3으로 표시한다

[파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L5052)는 PLAYLEVEL 원문을 저장하지만 실수 변환 실패 시 [기본값 3](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.hpp#L276)을 그대로 둔다. [상세 정보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ChartDetailsView.cpp#L570)는 이 숫자를 쓰고 [플레이 속성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/PlayfieldChartVisualModel.cpp#L660)은 원문에서 정수를 읽는다. [지원되는 전각 표기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/playfield_chart_visual_model_tests.cpp#L204)로 [`#PLAYLEVEL １２`](probes/fmt_timing.cpp#L57)를 입력하면 실제 두 값은 3과 12였다. 정수 표기는 같은 규칙으로 읽고 소수 레벨을 허용하는 쪽은 그대로 유지한다. 전각·아라비아 인도 숫자·일반 정수·소수·헤더 생략을 구분한다.

<a name="p13"></a>

## P13 · P2 · 재현 · 키보드 24키·48키 뷰어에서 어떤 수동 레인 순서도 적용할 수 없다

[뷰어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3927)는 수동 순서를 항상 활성화하며 [편집 상자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/PlayOptionSectionView.cpp#L182)에 [기본값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L107)을 채운다. 실제로는 [허용 기호](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L1964)가 건반 14개까지만 지원되고 휠도 전부 표현할 수 없다.

[네 가지 모드](probes/fmt_timing.cpp#L64)에서 14키 DP와 pop’n 5키는 기본값 검사를 통과했다. 24키는 `S123456789ABCDE`의 15자, 48키는 `L123456789ABCDER`의 16자를 제안한 뒤 각각 26자와 52자를 요구했다. 길이를 맞춰도 건반 수 제한에서 거부한다. [모드별 물리 레인](../../features/bmson.md#L26)을 모두 표현하는 방법을 마련하거나 지원 전에는 기존 비활성 안내를 표시한다. 지원되는 모든 모드에서 기본 순서가 원래 배치를 보존하는지 시험한다.

<a name="p14"></a>

## P14 · P2 · 코드 · DP FLIP 고스트를 연 뒤 뷰어에서 자동 연주하면 좌우가 바뀐다

[저장 고스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3663)는 [공통 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayConsumerRuntime.cpp#L37)에서 [FLIP 후 양쪽 옵션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L450)을 적용한 채보를 표시한다. 하지만 [뷰어에 보관하는 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3673)은 두 옵션과 시드뿐이다. [결과에서 재진입할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeLaunchRequest.cpp#L54)도 같다. [자동 연주](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4669)는 새로 파싱한 채보에 [양쪽 옵션만 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4060)한다. FLIP을 전해 줄 필드가 뷰어에 없다.

[14키 DP 합성 채보](probes/fmt_timing.cpp#L72)에 1P NORMAL, 2P MIRROR, FLIP을 두면 리플레이 준비 함수의 두 노트는 14·6번 레인이다. 뷰어가 보존하는 옵션만 같은 순서로 적용하면 0·8번이다. 실제 UI 전환은 실행하지 않았다. 원본을 열 때마다 FLIP을 한 번만 적용하도록 뷰어 상태에 보존하고 저장 고스트·결과 진입·자동 연주에서 같은 레인인지 확인한다.

<a name="p15"></a>

## P15 · P3 · 재현 · bmson 원문에서 전체 구간을 강조해도 일치하는 데이터가 없다고 안내한다

[소스 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L2838)는 bmson에서도 [선택 범위 강조 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartSourceOverlay.h#L35)을 제공한다. [강조 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartSourceDocument.h#L102)는 `#mmmcc:` 행만 처리해 실제 노트와 지뢰가 있는 [JSON 예시](probes/fmt_source.cpp#L92)에서 시작부터 끝까지 선택해도 강조 목록이 비었다. 결과는 [해당 데이터가 없다는 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L78)다. JSON 노트 위치를 지원하기 전이라도 형식 미지원과 빈 구간을 구분한다. 압축된 한 줄 및 여러 줄 JSON에서 노트가 있는 구간과 없는 구간을 비교한다.

<a name="p16"></a>

## P16 · P2 · 재현 · 3박자 bmson의 연습 기본 카운트인이 한 박 길다

[연습 기본값 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/practice_configuration_tests.cpp#L39)는 3/4 채보에서 3박을 기대한다. [BMS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L4968)는 마디 길이에서 박자를 구한다. [bmson](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L586)은 마디마다 길이를 계산하면서도 [BPM만 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L445)해 마디당 박자는 [기본값 4](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.hpp#L284)로 남는다. [처음 연습을 열 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4222)와 [준비 박자 계산](../../../src/PrepMetronome.cpp#L264)에 양쪽 모두 이 값을 쓴다.

[같은 120 BPM, 10노트 예제](probes/fmt_meter.cpp#L32)에서 네 마디의 길이는 두 형식 모두 0.75였다. BMS의 기본 카운트인은 3박, 준비 시간은 1.5초였다. bmson은 4박과 2초였다. 명시적인 마디선이 있으면 같은 박자 추정 규칙을 적용하고 마디선을 생략한 경우, 박자가 바뀌는 경우, 저장한 카운트인이 있는 경우도 확인한다.

<a name="p17"></a>

## P17 · P2 · 코드 · 수동 레인 배치 상태에서 키 수가 다른 RANDOM 분기를 고르면 기존 채보와 분기 메뉴가 사라진다

[분기별 채보](probes/fmt_meter.cpp#L40)에서 1번은 7키, 2번은 5키였다. 1번에서 [직접 입력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3974) 가능한 `ASSIGN:S1234567`은 2번에서도 그대로 [다시 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4042)된다. 실제 [옵션 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L418)는 1번에 성공하고 2번에서는 여섯 글자가 필요하다고 반환했다. [뷰어는 실패하면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3124) 직전 채보, 원문, 분기 선택지까지 지우고 [선택 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3204)를 끝낸다.

그 상태에서는 분기 메뉴로 이전 값을 다시 선택할 수 없다. [일반 옵션으로 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3968)해 다시 읽는 경로는 남는다. 새 배치를 검사해 성공한 뒤에만 기존 화면을 교체한다. 호환되지 않으면 기존 선택과 채보를 유지하고 레인 수 변경을 알린다. 7키에서 5키, DP에서 SP로 바꿀 때와 기존 키 수를 유지할 때를 비교한다.

<a name="p18"></a>

## P18 · P2 · 코드 · RANDOM을 바꾼 뒤 원래 분기의 롱노트 모드가 연습에 적용된다

[뷰어가 표시할 노트 수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3140)는 현재 분기의 LNMODE와 사용자 설정으로 정한다. [옵션 잠금](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3915), [변경 허용 여부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3873), [연습으로 넘기는 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4646)은 모두 처음 전달받은 레코드의 모드를 읽는다. [새로 읽은 채보에 넘기는 옵션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4737)은 [시작 시 노트 수 재계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayStartOptions.h#L504)에 쓰인다.

[실험](probes/fmt_meter.cpp#L56)에서 최초 레코드가 1번 분기 고정 LN, 사용자 설정이 HCN이고 현재 분기가 3번 모드 미지정인 상황을 비교했다. 수동 배치와 무관하게 원본에서 새로 계산한 두 값은 뷰어 3노트, 연습 준비 2노트였다. [모드 적용 후 메타데이터 자체가 변하므로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/CoursePlaySession.h#L267) 분기 파싱 직후 원본의 고정 여부와 실제 적용할 값을 구분해 보관한다. 고정·미지정 사이를 오가며 잠금, 노트 수와 연습 시작 옵션을 확인한다.

<a name="p19"></a>

## P19 · P2 · 코드 · 확대된 마디 뒤쪽을 스크롤하거나 직접 눌러 선택할 수 없다

[확대 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L2684)은 [최대 5배](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L66)를 허용한다. [열을 묶을 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L921) 첫 마디는 높이를 초과해도 받아들이고 화면 아래를 기준으로 위쪽에 배치한다. [스크롤 영역 높이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L983)는 초과한 길이를 반영하지 않는다.

높이 600인 캔버스에서 [위·아래 여백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L80)은 16·24이고 열의 아래쪽 좌표는 576이다. 4/4 한 마디를 5배로 확대하면 높이 1,360이고 [네 번째 박](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L1012)의 좌표는 576−1,360×0.75 = −444다. [스크롤 최솟값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L2258)이 0이어서 [터치 좌표 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L1980)으로는 [해당 박을 지정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L1326)할 수 없다. 열의 실제 높이에 따라 콘텐츠 원점과 범위를 함께 조정한다. 확대, 긴 마디, 세로 크기 변경 후 첫 박·마지막 박을 직접 선택하는 테스트가 필요하다.

<a name="p20"></a>

## P20 · P3 · 코드 · 확대할 때 열마다 첫 마디부터 길이를 다시 더한다

[확대 단계가 바뀔 때마다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L408) 모든 열을 다시 계산한다. 각 열마다 [첫 마디부터 직전 열 끝까지 합을 다시 구한다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L960). 높이 500에서 4/4 기본 높이 272인 마디는 한 열에 하나씩 들어간다. 1,000마디라면 앞부분을 합산하는 횟수만 499,500번이다. [현재 열을 처리하며 이미 더한 값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L975)을 다음 열로 넘기면 된다. 소수 배율의 마디를 섞고 열당 마디 수를 바꿔도 노트 위치와 선택 시각이 유지되는지 검증한다.

<a name="p21"></a>

## P21 · P3 · 코드 · 연습 마커를 한 칸 옮길 때마다 전체 시각 배열을 복사하고 정렬한다

[이전·다음 명령](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L2442) 한 번마다 [모든 타임라인의 시각을 새 벡터에 넣고 정렬](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L461)한 뒤 [이진 탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/practice/PracticeConfiguration.cpp#L951)한다. 이후 [채보 끝을 구할 때](../../../src/ChartPlaybackDuration.h#L65) 전체를 다시 읽는다. [직접 누를 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L1352)와 [구간 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L433)에서도 같은 끝 시각을 구한다. 8,000개 타임라인에서 100번 이동하면 시각 복사만 80만 번이다.

정렬한 시각과 [설정 로드 시 계산한 끝 시각](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4198)을 채보 교체 시 갱신하고 연속 이동에서는 재사용한다. 같은 시각이 여럿이거나 STOP이 있을 때의 이전·다음, 시작과 끝 교차, RANDOM 변경 후 길이를 확인한다.

<a name="p22"></a>

## P22 · P3 · 코드 · 독립 RANDOM 하나를 변경해도 채보를 두 번 읽고 파싱할 수 있다

[선택 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3198)가 바꾼 항목까지만 지정해 채보를 한 번 연 뒤, 뒤따르는 선택값을 복원할 때 달라진 값이 있으면 [두 번째로 연다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3229). 두 번 모두 [전체 파일 읽기와 파싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3088), [분기 검색과 연습 설정 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3152)를 한다.

[서로 독립인 두 분기](probes/fmt_meter.cpp#L62)에서 시드 1로 초기값 `[1, 2]`를 읽고 첫 항목만 2로 바꿨다. 실제 파서에 `[2]`를 주면 `[2, 1]`이어서 원래 두 번째 값을 유지하려면 `[2, 2]`로 다시 읽게 된다. 단순 분기는 선택값을 먼저 완성하고 복잡한 분기도 원문을 재사용해 최종 상태에만 UI와 설정 갱신을 적용한다. 중첩 분기와 독립 분기의 최종 노트, 파일 읽기 횟수, 연습 설정 갱신 횟수를 확인한다.

<a name="p23"></a>

## P23 · P2 · 코드 · DP에서 SP 분기를 거치면 원래 DP로 돌아와도 2P의 MIRROR가 풀린다

[뷰어에서 MIRROR를 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3953)하면 DP에서는 양쪽에 같은 옵션을 둔다. 하지만 [SP 분기 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4020) 시 2P 옵션과 시드가 지워진다. DP로 돌아와도 [저장된 2P 값이 있는 경우에만 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4076)하므로 한쪽만 뒤집힌다. [옵션 패널](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3926)의 선택값은 계속 MIRROR다.

[동일한 두 분기](probes/fmt_meter.cpp#L72)에서 양쪽 MIRROR를 적용한 14키 DP는 6·8번 레인이고 2P가 NORMAL이면 6·14번이다. 7키 SP는 두 경우 모두 6·0번이다. SP에서는 두 번째 옵션 적용만 생략하고 사용자가 정한 DP 옵션과 시드는 유지한다. DP→SP→DP 왕복 전후와 양쪽에 서로 다른 옵션을 지정한 고스트에서 레인 순서를 비교한다.

<a name="p24"></a>

## P24 · P2 · 코드 · 연습 고스트를 다시 열면 기록에 남은 HCN 모드를 잃어 노트 수가 줄어든다

[저장 리플레이용 준비 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L754)는 레인 배치에 이어 기록의 롱노트 모드를 적용한다. [연습 고스트를 다시 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3529)하면 [RANDOM 값만 복원해 파싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L659)하고 [레인 배치 직후 채보를 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3585)한다. 이후 [고스트 표시를 지울 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3692) 교체된 채보의 노트 수를 표시한다.

[모드 미지정 BMS에 단타 하나와 롱노트 하나](probes/fmt_meter.cpp#L84)를 넣었다. 기록의 HCN 모드까지 적용한 경우는 3노트, 레인 옵션까지만 적용하면 2노트였다. P18과 달리 분기가 없는 채보도 영향을 받는다. 연습 고스트를 다시 열 때도 준비 함수를 공유한다. LN·CN·HCN 각각에서 연습 직후, 고스트 다시 열기, 표시 해제 후의 노트 수를 비교한다.

<a name="p25"></a>

## P25 · P3 · 코드 · MIRROR 한 번에 타임라인 목록을 세 번 만들고 매 시각마다 임시 벡터 세 개를 복사한다

[전체 타임라인을 모으는 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L1827)는 호출마다 새 벡터에 모든 포인터를 복사한다. [레인 수 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L2561), [노트 재배치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L2572), [노트 수 재계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L2391)에서 각각 호출한다. 재배치할 때는 [일반·숨김·지뢰 슬롯](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L5555) 전체를 시각마다 별도 벡터로 복사한다. 타임라인 8,000개에 MIRROR 한 번이면 전체 목록용 포인터 복사 24,000개와 슬롯 벡터 복사 24,000회다. 양쪽 MIRROR는 두 차례 실행된다.

노트 수는 [옵션 적용 직후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L437)와 [뷰어에서 모드 결정 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3146)에도 [다시 집계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/CoursePlaySession.h#L274)한다. 타임라인을 직접 순회하거나 목록을 공유하고, 레인 버퍼는 반복문 밖에서 재사용한다. 독립 파서 호출은 기존 집계를 보존하면서 뷰어에서는 모드와 양쪽 배치가 확정된 뒤 중복 집계를 줄일 수 있다. 단일·양쪽 MIRROR와 수동 배치에서 숨김·지뢰·롱노트 양 끝의 위치와 집계값을 대조한다.

<a name="p26"></a>

## P26 · P3 · 재현 · 3초부터 선택한 구간에 정확히 3초인 쉼표가 빠진다

[구간 강조 규칙](../../features/practice-and-analysis.md#L23)은 빈 `00`도 대상으로 삼고 끝 시각만 제외한다. [뷰어의 마커](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L1620)는 앞뒤의 정수 마이크로초 시각 사이를 보간한다. [원문 강조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartSourceDocument.h#L40)는 직전 시각에 BPM에서 직접 환산한 길이를 더한다. 마디를 지나며 남은 소수 마이크로초에 따라 경계가 어긋난다.

[140 BPM의 두 번째 마디 네 번째 박](probes/fmt_source.cpp#L113)은 정확히 3초다. 뷰어도 3,000,000µs를 반환했다. 두 레인 모두 이때 쉬면 3,000,000~3,200,000µs를 선택했을 때 강조가 없었다. 시작을 1µs 앞당기면 `00` 두 개가 나왔다. 한쪽 레인에만 노트를 넣어 그 위치에 타임라인이 생기면 같은 3초 시작으로 `02`와 `00`이 둘 다 나왔다. 저장된 시각이 없는 셀도 마커와 같은 변환을 쓰고, [기존 STOP 및 끝 제외 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_source_tests.cpp#L30)에 이 예시를 추가한다.

<a name="p27"></a>

## P27 · P3 · 측정 · bmson을 열 때도 파일 전체에서 BMS의 RANDOM 지시문을 찾는다

[뷰어에서 채보를 읽은 직후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3153)와 [고스트 교체 직후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L3622) 형식과 무관하게 원문을 [Shift-JIS에서 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4800)하고 [행마다 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4866)한다. JSON 형식인 bmson에는 이 경로가 찾는 BMS 분기가 없다.

[한 줄짜리 합성 bmson](probes/fmt_source.cpp#L125)에서 노트 1,000/4,000/8,000/16,000개를 실제로 읽은 후 메뉴용 함수만 5회 측정했다. 크기는 각각 33,917/138,250/278,250/558,250바이트, 중앙값은 0.028/0.090/0.281/0.568ms였고 결과는 모두 비었다. 이 조건에서 비용은 1ms 미만이다. [파서가 기록한 형식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L696)으로 이 검사를 생략하고 구형·현재 bmson과 실제 RANDOM이 있는 BMS·PMS를 비교한다.

## 검증 범위와 제외한 후보

- [기존 중첩 조건 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/chart_source_tests.cpp#L50)에 명시된 가장 안쪽 IF 우선, 건너뛴 중첩 RANDOM 소비, ELSE 무시는 별도 결함으로 세지 않았다. P03은 이 결과를 뷰어 메뉴가 잘못 연결하는 경우다.
- [과거 PMS 버퍼 경로](../../../tests/fixtures/parser/README.md#L13)의 키 수 차이는 [현재 원본 경로 또는 내부 파일명을 넘기는 코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L568)와 [회귀 테스트 설명](../../../tests/fixtures/parser/README.md#L32)을 확인해 제외했다. [pop’n 5키의 내부 모드 9](../../features/bmson.md#L24)도 명시된 정책이다.
- 세 실험 파일은 저장소의 개발 빌드 오브젝트에 연결했고 합성 텍스트만 사용했다. 측정값은 동시 작업의 영향을 받으며 기기 성능을 추정하는 자료로 쓰지 않았다. 화면 전환, 입력 장치와 재생은 실제로 실행하지 않았다. P08은 시간 변환, P10은 BPM 요약, P27은 분기 검색에 걸린 시간만 측정했다.
