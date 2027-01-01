# 렌더링·폰트·스킨

<a name="f01"></a>

## F01 · P2 · 코드 · OpenGL ES에서 전체 화면 BGA의 위아래가 바뀐다

- [Android 렌더러 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L410)은 API 33 이상 에뮬레이터에서 OpenGL ES를 쓰고 Vulkan 초기화 실패 시에도 이를 시도한다. [직접 출력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1615)은 Metal에서만 가능하다. GL 계열에서 `originBottomLeft`가 참인 경우에 한정한 문제다. 고정된 bgfx 하위 모듈의 `src/config.h` 185–187행과 `src/renderer_gl.cpp` 2870–2874행에서 GL 좌표계 정규화 기본값이 0이고 이때 해당 플래그가 참임을 확인했다.
- [같은 위쪽 원점 투영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2351)을 쓰는 BGA 입력과 최종 출력 사이에 렌더 타깃이 있다. [상단이 v=0인 원본 이미지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4279)를 그리면 GL 렌더 타깃의 상단은 v=1이다. 그런데 [최종 출력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/BlurPass.cpp#L109)은 화면 상단에서 항상 v=0을 읽는다. 블러를 켜도 [수평·수직 두 패스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/BlurPass.cpp#L94)가 [같은 UV](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/common.h#L255)를 사용해 두 번 더 뒤집힌다. 저장된 ESSL 셰이더에서도 추가 보정이 없다. 실제 GL 화면 캡처는 하지 않았다.
- 렌더 타깃을 샘플링하는 경계에서만 원점에 맞춰 V축을 보정한다. 상단 빨강·하단 파랑인 합성 이미지를 블러 0과 양수로 각각 출력하고 GL ES와 Metal의 위·아래 색을 비교한다.

<a name="f02"></a>

## F02 · P2 · 재현 · 비트맵 폰트 여러 페이지를 읽다가 취소하면 이전 페이지의 픽셀이 남는다

- [다음 페이지를 읽은 직후의 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1027)는 [앞서 요청한 페이지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1045)를 취소하지 않고 반환한다. 대기 중 취소될 때만 [남은 요청을 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1069)한다. [디코더](../../../src/view/ImageDecodeCoordinator.cpp#L364)는 소비자가 남아 있으므로 완료한 픽셀을 계속 보유한다. 일반 이미지에는 [범위 종료 시 정리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3323)가 있다.
- [gfx_fonts.cpp](probes/gfx_fonts.cpp)에서 첫 페이지 디코더가 중지를 요청하고 두 번째 페이지를 읽는 동안 취소되게 했다. 계획은 취소됐지만 40×20 RGBA 버퍼의 약한 참조는 50ms 뒤에도 유효했다. 서비스 종료 후에야 사라졌다. 다른 페이지를 반복 취소하면 이미지 캐시의 용량과 별개로 누적된다.
- 모든 종료 경로에서 미회수 요청을 정리하고 큐 등록 직후부터 보호한다. [일반 이미지 취소 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_resource_catalog_tests.cpp#L3830)에 폰트의 다음 페이지 읽기 도중 취소와 예외를 추가하고 서비스 종료 전에 버퍼 해제를 검증한다.

<a name="f03"></a>

## F03 · P2 · 재현 · 스킨 폰트를 같은 경로에서 교체해도 다음 로딩이 이전 글자를 쓴다

[앱의 실시간 패키지 경로](../../../src/skin/SkinStoragePaths.cpp#L70)를 같은 리비전으로 다시 사용할 때 생긴다. [리비전 변경 시 캐시를 비우는 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L1401)는 제외된다. [일반 이미지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3532)는 현재 파일 내용까지 비교한다. 반면 [비트맵 폰트 페이지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1005)는 리비전과 경로만, [확대 가능한 폰트의 아틀라스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1182)와 [개별 글자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1204)는 리비전·스타일·문자 정보만 사용한다.

[gfx_fonts.cpp](probes/gfx_fonts.cpp)로 테스트 패키지의 페이지 PNG와 TTF를 각각 읽은 뒤 그 임시 파일 내용을 무효한 바이트로 교체했다. 같은 리비전의 두 번째 계획에서는 둘 다 아틀라스 한 개를 만들었다. 캐시를 비우고 다시 계획하자 각각 `image_decode_failed`, `glyph_missing`으로 실패했다. 변경 가능한 소스에서는 페이지와 각 폰트의 내용 식별자를 캐시 키에 포함한다. [일반 이미지 교체 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_resource_catalog_tests.cpp#L2475)를 폰트에도 적용해 유효한 파일 교체, 손상, 일부 글자만 바뀐 문자열을 비교한다.

<a name="f04"></a>

## F04 · P2 · 재현 · 스킨 폰트의 세션 한도 초과 여부가 재시도 횟수에 따라 달라진다

[TTF 원본 바이트 합산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L825) 전에 [캐시 적중 시 바로 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1185)한다. [개별 아틀라스는 전체 계획 성공 전에 캐시된다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1233). [비트맵 페이지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1009)처럼 이전에 합산한 원본 크기를 복원하지 않는다.

[gfx_fonts.cpp](probes/gfx_fonts.cpp)에서 기본 정책, 번들 Noto 폰트 한 파일, 16~24pt 아홉 스타일을 사용했다. 현행 스타일별 계산은 총 148,209,408바이트다. 필수 객체로 지정하면 첫 계획은 [128MiB 한도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.h#L47)로 실패하고, 변경 없는 두 번째 계획은 아홉 스타일 모두 성공했다. 캐시를 비우면 같은 한도 오류가 재발했다. [JSON의 일반 텍스트처럼 선택 객체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L3131)로 지정하면 첫 계획은 여덟 스타일만 준비했고 재시도 때 아홉 개를 모두 준비했다. 원본 한 개를 한 번만 셀지 스타일별로 셀지 정한 뒤 검증·첫 계획·재시도에서 같은 기준으로 합산하고 한도 경계에서 세 결과의 일치를 검사한다.

<a name="f05"></a>

## F05 · P2 · 재현 · 같은 이미지에 장식과 필수 노트가 함께 연결되면 선언 순서에 따라 디코딩 실패를 무시한다

[JSON 로더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L3131)는 노트를 필수로 표시한다. 서로 다른 리소스 ID가 같은 경로를 쓰고 먼저 선언한 장식 이미지가 디코딩 대기 중이면, [노트 쪽 용도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3497)는 별칭 목록에만 저장된다. [디코딩 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3340)는 첫 용도의 필수 여부만 보고 나머지 처리를 건너뛴다.

[gfx_fonts.cpp](probes/gfx_fonts.cpp)의 손상된 PNG 한 개, 장식과 노트 각 하나에서 별도 사전 검증은 어느 쪽을 먼저 선언해도 실패했다. [계획 단계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinSession.cpp#L777)에서는 장식이 앞이면 이미지 0개인 계획을 정상 반환하고 노트가 앞이면 계획이 실패했다. 사전 검증을 통과한 뒤 파일이 바뀐 경우처럼 계획 단계까지 온 입력에 해당한다. 실제 플레이가 시작된다고 단정하지 않는다. 공통 파일 오류에는 모든 용도의 필수 여부를 합산하고 잘라낼 영역 오류는 각 용도별로 보고한다. 양쪽 순서, 작업자 수 1과 6, 이미 캐시된 경우를 비교한다.

<a name="f06"></a>

## F06 · P3 · 재현 · 확장자가 대문자인 와일드카드에서 같은 대문자 파일도 찾지 못한다

[이미지·폰트 후보 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L190)와 [동영상 후보 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinMovieCatalog.cpp#L92)가 후보만 소문자로 바꾼다. 설정에서 이미 골라 둔 파일이 없는 경우다. [gfx_fonts.cpp](probes/gfx_fonts.cpp)로 폴더에 `A.PNG` 하나만 두었다. `Images/*.png`와 `Images/A.PNG`는 각각 이미지 1개를 만들었고 `Images/*.PNG`는 `missing_optional`과 이미지 0개를 반환했다. 동영상은 소스만 확인했다. 양쪽 문자열을 같은 방식으로 비교하고 대소문자가 섞인 패턴과 실제 경로를 함께 검증한다.

<a name="f07"></a>

## F07 · P2 · 재현 · 너비와 높이가 모두 정해진 TextView는 줄바꿈 설정을 무시한다

[결과 저장 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ResultScene.cpp#L1459)처럼 폭 100%와 높이 58을 지정하면 Yoga가 양쪽 길이를 이미 알아 측정 콜백을 생략한다. 고정된 Yoga의 `yoga/algorithm/CalculateLayout.cpp` 302행에서 확인했다. [줄바꿈 폭을 전달하는 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextView.cpp#L1335)는 이 콜백뿐이다. [텍스처 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextView.cpp#L1297)에서도 기존 폭 0을 쓴다.

[gfx_layout.cpp](probes/gfx_layout.cpp)에서 번들 Roboto Condensed 20pt, 가운데 정렬, 영문 1문장으로 확인했다. 부모 폭 360에서 300으로 바꾸자 442×24 한 줄의 시작점이 −41에서 −71로 이동했다. 같은 문장의 높이를 자동으로 두거나 최종 콘텐츠 폭 300으로 다시 측정하면 294×47 두 줄이 된다. 최종 배치 후 줄바꿈 폭을 반영하고 기존 텍스처도 다시 만든다. 고정 높이·자동 높이에서 화면 회전과 문구 변경을 비교한다.

<a name="f08"></a>

## F08 · P3 · 재현 · 줄바꿈한 목표 문구에 취소선을 그리면 글자가 세로로 늘어난다

[차트 목표의 부분 달성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L211)은 [자동 줄바꿈 라벨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartGoalsScene.cpp#L41)에 취소선을 켠다. 왼쪽 정렬이고 기본 폰트로 표시할 수 있는 문구면 [크기 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextView.cpp#L1246)은 SDL의 줄바꿈을 쓰고 [취소선이 있는 이미지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextView.cpp#L1302)는 자체 줄바꿈을 쓴다. [실제 합성한 크기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextView.cpp#L1323)는 버린다.

[gfx_layout.cpp](probes/gfx_layout.cpp)에서 [영문 목표 형식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/i18n/Messages.inc#L407)인 `88.00% EX or above`를 28pt, 폭 117로 측정했다. 그리기 사각형은 117×99, 실제 합성 이미지는 2배 래스터 배율을 환산하면 117×66이었다. 3줄 높이에 2줄을 그린다. 측정과 합성에서 같은 줄바꿈을 사용하고 [취소선 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/TextView.cpp#L488) 앞뒤에 줄 수, 기준선, 비율을 비교한다. 최종 픽셀 캡처 대신 실제 계산 크기와 합성 표면을 대조했다.

<a name="f09"></a>

## F09 · P2 · 재현 · 스킨 동영상 임시 폴더 생성이 충돌하면 기존 폴더까지 지운다

[임시 경로를 먼저 멤버에 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinMovieCatalog.cpp#L313)한 다음 `create_directory`가 실패하면 반환한다. [소멸자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinMovieCatalog.cpp#L226)는 이 호출이 폴더를 만들었는지 확인하지 않고 해당 경로 전체를 삭제한다. [시계로 시작하는 일련번호](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinMovieCatalog.cpp#L46)라 자연 충돌 빈도는 알 수 없다.

[gfx_movies.cpp](probes/gfx_movies.cpp)에서 프로세스의 임시 경로를 별도의 빈 실험 폴더로 한정하고 다음 일련번호 폴더와 표시 파일을 미리 만들었다. 두 번째 카탈로그 생성은 실패했고 표시 파일이 사라졌다. 실제 사용자 파일은 쓰지 않았다. 임시 변수를 사용해 새 디렉터리를 확보한 뒤에만 정리 책임을 넘긴다. 이름 충돌 시 다른 이름으로 재시도하고 기존 표시 파일과 정상 생성 폴더의 정리 여부를 모두 검사한다.

<a name="f10"></a>

## F10 · P2 · 재현 · 이미지와 영상이 섞인 와일드카드는 한 소스에 파일을 두 번 뽑는다

[플레이 스킨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinSession.cpp#L777)이 이미지 계획을 만든 뒤 [영상 카탈로그](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinSession.cpp#L818)를 만든다. [이미지용 난수 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L203)에서 [영상이면 건너뛰고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3460), [영상용 별도 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinMovieCatalog.cpp#L105)에서는 [정지 이미지면 건너뛴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinMovieCatalog.cpp#L191). 선택 순서에 따라 둘 다 빠지거나 두 리소스가 한 ID로 동시에 준비된다.

[gfx_movies.cpp](probes/gfx_movies.cpp)에서 `art/*` 하나와 PNG 한 개, 가짜 영상 장치로 여는 MP4 자리 파일 한 개를 두고 난수 시드 42로 64회 실행했다. 정지 이미지만 18회, 영상만 12회, 둘 다 없음 22회, 둘 다 있음 12회였다. 비율은 이 실행에서의 관측치다. [렌더러는 영상부터 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L4799)한다. 세션별로 소스 ID마다 경로를 한 번만 선택해 두 준비 단계가 공유하고 모든 선택에서 출력이 정확히 하나인지 확인한다.

<a name="f11"></a>

## F11 · P3 · 측정 · 스킨 모델을 검증할 때 속성 ID를 여덟 집합과 두 맵으로 다시 복제한다

[문서 로더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L638)가 [바인딩 ID를 이미 검증한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinModelValidator.cpp#L96) 뒤 [여덟 집합을 통째로 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinModelValidator.cpp#L280)한다. 그중 여섯은 쓰이지 않는다. 정수·실수 ID로 다시 만드는 두 맵도 반환값에 포함되지 않고 함수 종료와 함께 파괴된다. 실수 속성의 레인 커버 인덱스만 반환된다. 각 바인딩당 복제 노드 한 개와 정수·실수당 추가 맵 노드 한 개가 생긴다. 기존 실수 ID 집합을 직접 넘기고 나머지 복사와 맵 생성을 제거한다. 중복 ID 거부·레인 커버 인덱스의 순서를 유지하면서 할당 횟수를 비교한다.

[gfx_costs.cpp](probes/gfx_costs.cpp)로 정수 바인딩만 바꿔서 검증 함수 안의 할당을 셌다. 0·100·1,000·4,000개에서 각각 0·300·3,000·12,000회였다. 4,000개일 때 누적 요청 크기 416,000바이트는 첫 검증용 집합을 포함한 전체 값이다.

<a name="f12"></a>

## F12 · P2 · 코드 · 비트맵 폰트는 세션 한도를 검사하기 전에 필요한 페이지 전체를 디코딩한다

[BMFont와 LR2 폰트의 페이지 한도](../../../src/skin/beatoraja/SkinBitmapFontParser.cpp#L18)는 512개다. [필요한 페이지를 고른](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L953) 뒤 [한 장당 128MiB까지 허용하는 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1045)을 전부 큐에 넣고 나서야 [첫 결과를 받는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1065). [모든 결과를 보관](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1085)한 뒤 [원본 크기 합계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1099)와 [아틀라스의 디코딩 크기 합계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3659)를 각각 검사한다. 작업자 수가 적어도 처리된 페이지를 계속 들고 있다.

예를 들어 서로 다른 4,096×4,096 RGBA 페이지 아홉 장에서 글자를 하나씩 쓰면 픽셀만 576MiB로 [기본 세션 한도 512MiB](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.h#L54)를 넘는다. 각 파일이 충분히 잘 압축되어 원본 한도를 지켜도 발생한다. 산술 예시이며 대용량 메모리를 실제 할당하지 않았다. [일반 이미지와 같이](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3441) 요청 전에 고유 경로별로 남은 한도를 예약하고 대기 개수를 제한한다. [작은 한도 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_resource_catalog_tests.cpp#L3682)에 디코더 호출 수와 동시에 살아 있는 픽셀 크기 측정을 추가해 거부할 페이지의 작업이 시작되지 않는지 검사한다.

<a name="f13"></a>

## F13 · P3 · 코드 · 스킨 원본 버퍼를 디코더에 넘길 때 파일 전체를 한 번 더 복사한다

[일반 이미지 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3509)와 [비트맵 페이지 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1023) 결과가 모두 `const auto`다. [전달 시점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3560)에 `std::move(read.bytes)`를 써도 [벡터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinFileSystem.h#L61)의 형식이 `const vector&&`이므로 복사 생성자가 호출된다. [페이지 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1043)도 같다. 캐시에 없는 16MiB 파일 하나에 16MiB의 추가 저장 공간과 복사 작업이 생긴다. [TTF](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L822)와 [폰트 설명 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L912)도 원본을 더 쓰지 않으면서 복사한다.

읽은 결과를 이동할 수 있게 두고 크기와 해시를 계산한 후 버퍼 소유권을 넘긴다. 합성 파일 크기를 단계별로 늘리면서 디코딩 전 파일 크기와 동일한 추가 할당이 사라지는지, 비동기 디코딩·취소 시 입력 수명이 유지되는지 확인한다.

<a name="f14"></a>

## F14 · P3 · 측정 · 스킨 애니메이션의 변하지 않는 키프레임을 매 화면 갱신마다 여러 번 검사한다

[렌더러의 표시 객체별 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L4902) 때마다 [좌표 유한성·시각 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDestinationEvaluator.cpp#L259)를 전부 확인한다. 타이머가 꺼졌어도 첫 검사는 수행한다. 표시 중이면 [현재 구간을 뒤에서부터 찾고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDestinationEvaluator.cpp#L301) [기본 가속도와 고정 색상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDestinationEvaluator.cpp#L42)을 판별할 때도 배열을 다시 훑는다.

[gfx_costs.cpp](probes/gfx_costs.cpp)에서 10ms 간격, 동일 색상, 기본 가속도, 첫 구간 5ms를 사용했다. 키프레임 1·16·64·256·1,024개에서 평가 함수 1,000회 호출의 중앙값은 약 12·58·203·815·3,173μs였다. 실제 한 화면의 시간으로 해석할 수는 없다. 모델 확정 시 검증과 고정 속성 계산을 끝내고 정렬된 시각에서 이진 탐색한다. [기존 타이머·구간 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_destination_evaluator_tests.cpp#L70)에 같은 시각의 마지막 키프레임 선택과 루프 경계도 함께 비교한다.

<a name="f15"></a>

## F15 · P3 · 측정 · 스킨 이미지 캐시에 적중해도 긴 문자열을 복사하고 순서 목록을 선형 탐색한다

[스킨 이미지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3546)와 [폰트 페이지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1005)가 [배타 잠금](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDecodeCache.cpp#L64)을 잡고 [최근 사용 목록을 처음부터 검색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDecodeCache.cpp#L8)한다. 가장 최근 항목은 맨 뒤에 있어 반복 접근마다 전부 검색한다. 찾은 뒤에도 리비전과 파일 키를 한 쌍씩 두 번 복사한다.

[gfx_costs.cpp](probes/gfx_costs.cpp)에서 64자리 리비전, 경로와 64자리 해시, 8바이트 픽셀을 썼다. 이미 있는 항목 64·128·256·512개를 저장 순서로 한 번씩 조회하면 각각 256·512·1,024·2,048번 할당했다. 512개 중 가장 최근 항목을 1,000번 연속 조회하면 문자열 쌍 비교는 512,000번이다. 시간은 동시 작업에 따른 편차가 커서 할당과 비교 횟수만 사용했다. [일반 이미지 캐시](../../../src/view/DecodedImageCache.cpp#L156)처럼 목록 위치를 인덱스에 저장해 노드만 옮긴다. [동시 조회·퇴출 순서 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_decode_cache_tests.cpp#L57)를 유지하고 연속 적중 시 할당 횟수도 확인한다.

<a name="f16"></a>

## F16 · P3 · 코드 · 조건이 있는 스킨 객체마다 매 프레임 임시 bool 배열을 할당한다

[조건 수가 1개 이상인 표시 대상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L4818)마다 배열을 힙에 할당한다. [첫 거짓 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L4838)에서 이미 평가를 중단하고 [모두 참일 때만](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L4900) 배열을 넘긴다. [받는 쪽](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDestinationEvaluator.cpp#L246)은 길이를 대조하고 거짓이 있는지만 다시 살핀다. 표시가 생략돼도 할당 비용은 이미 들었다.

렌더러가 조건을 검사한 경로에서는 배열을 전달하지 않고 기하 계산만 호출할 수 있게 분리한다. 직접 호출하는 평가 함수의 길이 검증과 기존 콜백 호출 순서·오류 처리는 유지한다. 첫 조건 거짓, 마지막 조건 거짓, 전부 참인 입력으로 콜백 횟수와 프레임당 할당을 비교한다.

<a name="f17"></a>

## F17 · P3 · 재현 · 스킨을 바꿀 때 캐시를 비워도 이전 이미지가 다른 캐시에 남는다

[리비전 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/GameplaySkinLifecycle.cpp#L1401) 때 [앱이 호출하는 정리 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L379)는 스킨 디코딩 캐시와 텍스트 캐시를 비운다. 그런데 [처음 디코딩한 이미지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3397)는 같은 픽셀을 가리키는 포인터가 두 캐시에 들어간다. [두 번째 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3557)는 정리 대상에서 빠져 있고 [별도 한도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.h#L79)가 128MiB다.

[gfx_fonts.cpp](probes/gfx_fonts.cpp)에서 합성 패키지의 PNG 한 개를 불러와 계획을 버린 뒤 위 두 함수를 호출했다. 디코딩 캐시는 0바이트를 보고했지만 약한 참조는 여전히 유효했고 같은 경로를 다시 요청하자 같은 버퍼가 돌아왔다. 서비스 파괴 후 참조가 만료됐다. 두 벌의 픽셀이 복사되는 것은 아니며 리비전 키가 달라지면 잘못된 이미지가 재사용된다는 증거도 없다. 스킨 소유 이미지는 한 캐시에서만 관리하거나 두 캐시의 해당 리비전을 함께 비운다. [전환 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_skin_lifecycle_tests.cpp#L1072)에서 콜백 횟수와 함께 계획을 버린 뒤 이전 버퍼가 사라지는지 검증한다.

<a name="f18"></a>

## F18 · P3 · 코드 · 폰트의 여러 페이지 ID가 같은 파일을 쓸 때 읽기와 해시 계산이 중복된다

[저장소의 BMFont 예제](../../../tests/fixtures/beatoraja_skin/resources/bitmap-font/fixture.fnt#L3)처럼 A와 V가 서로 다른 페이지 ID에 있고 두 ID가 `page.png`를 공유할 때 발생한다. 두 글자를 요청하면 [경로별 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1002)가 두 번 다 실패한다. [캐시 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1085)은 전체 요청을 보낸 뒤에만 한다. [조정기](../../../src/view/ImageDecodeCoordinator.cpp#L49)가 같은 키의 디코딩 요청은 합치지만 [파일 읽기와 해시 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1023)은 두 번 끝난 뒤다. 캐시에 이미 있는 경우도 [모든 페이지를 재등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1121)하면서 [기존 항목을 지우고 다시 할당](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinDecodeCache.cpp#L137)한다.

대기 중인 요청도 경로별로 묶어 결과 한 개를 여러 페이지 ID에 배분하고 새로 디코딩한 경로만 한 번 저장한다. 위 예제로 처음 요청할 때 원본 읽기·해시·캐시 저장이 각 한 번인지, 재시도에서 같은 항목을 재등록하지 않는지 검사한다.

<a name="f19"></a>

## F19 · P2 · 코드 · 전체 화면에 표시한 bmson 레이어에서 검은색이 사라진다

[형식 문서](../../features/bmson.md#L49)와 [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_bga_target_tests.cpp#L308)는 bmson 이미지 레이어의 검정 픽셀과 원본 알파를 보존한다. [차트별 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L2960)을 [스킨 안에 그릴 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1341)는 적용한다. 하지만 [전체 화면 레이어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1743)의 [정지 이미지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1835)는 [뷰 ID만 보고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4269) [레이어 셰이더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1080)를 선택한다. [이 셰이더](../../../shader_src/fs_bgalayer.sc#L11)는 RGB가 모두 0이면 불투명도도 0으로 만든다. 저장된 Metal·ESSL 바이너리 안에도 이 분기가 있다.

예를 들어 빨간 배경 위를 완전히 불투명한 검정 PNG로 덮으면 전체 화면에서 빨강이 그대로 보인다. [직접 출력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1617)도 레이어가 있으면 이 경로를 우회하지 않는다. 전체 화면에서 검정 투명 처리가 필요한 형식에만 레이어 셰이더를 쓰고 그 외에는 [원본 알파를 유지하는 셰이더](../../../shader_src/fs_text.sc#L8)를 쓴다. BMS와 bmson 각각에서 불투명·반투명 검정, 검정에 가까운 회색을 전체 화면과 스킨 내부에 표시해 색을 비교한다. 실제 GPU로 읽어온 결과는 아니다.

<a name="f20"></a>

## F20 · P2 · 코드 · 데스크톱에서 OpenGL이 선택되면 필요한 셰이더 파일이 없다

[자동 렌더러 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L423)을 쓰는 데스크톱에서 발생할 수 있다. 예를 들어 [Linux X11 창](../../../src/bgfx_helper.cpp#L47)에서 Vulkan 초기화가 실패하고 OpenGL이 성공하는 경우다. 고정된 bgfx의 `src/config.h` 81~86행은 Linux와 Windows에서 OpenGL을 활성화한다. `src/bgfx.cpp` 3285~3291행, 3327~3337행, 4064행에서 Linux의 우선순위가 Vulkan 다음 OpenGL이고 기본 대체 선택이 켜져 있음을 확인했다.

이때 [프로그램 로더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/ShaderManager.h#L59)가 `shaders/glsl/`을 연다. 기준 커밋에 있는 `shaders/` 아래 파일은 dx11·essl·metal·spirv 각 24개뿐이다. [셰이더 컴파일 스크립트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/shader_src/make.py#L79)와 [빌드 결과 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L701)에도 데스크톱 GLSL이 없다. 빌드 폴더에서 바로 실행해도 [시작 시 블러 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/BlurPass.cpp#L21)에서 [파일 열기 예외](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/ShaderManager.h#L75)가 난다. 일반 설치에서 빠지는 파일과 별개다. OpenGL용 파일을 생성·배포하거나 실제 준비한 렌더러로 초기화 후보를 제한한다. 자동 선택이 반환한 각 백엔드에서 기본 셰이더를 여는 테스트를 둔다. Linux·Windows 실기기 실행은 하지 않았다.

<a name="f21"></a>

## F21 · P3 · 코드 · 블러를 초기화하면서 같은 셰이더 파일을 반복해서 읽고 쓰지 않는 프로그램도 만든다

[블러 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/BlurPass.cpp#L21)는 네 프로그램 조합을 요청한다. [캐시 키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/ShaderManager.h#L107)는 정점·프래그먼트 쌍이므로 네 조합이 모두 새로우면 서로 다른 파일 다섯 개를 총 여덟 번 읽는다. `blur/vs_blur.bin` 세 번, `fs_rect_tint.bin` 두 번이 포함된다. 매번 [파일 열기·할당·복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/ShaderManager.h#L72)를 끝낸 뒤에야 bgfx가 중복 셰이더를 감지한다. GPU에 동일한 셰이더가 세 개 남는다는 뜻은 아니다.

특히 [세 번째 조합을 쓰는 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/BlurPass.cpp#L329)는 [일반 실행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L908)과 [리플레이 출력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L2987) 양쪽에서 초기화 직후 꺼진다. 이 조합은 실제로 사용할 때만 만들고, 여러 조합이 공용으로 쓰는 셰이더는 로딩 중 한 번만 읽는다. 첫 초기화에서 파일별 읽기 횟수와 프로그램 수를 세고 블러 강도 전환·리플레이 출력 후의 핸들 해제를 검사한다.

<a name="f22"></a>

## F22 · P2 · 재현 · 흰 외곽선의 불투명도를 한 단계 낮추면 글자 둘레에 검은 점이 생긴다

[스킨 글자의 외곽선](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L273)을 TTF 아틀라스에 [겹쳐 그릴 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinTextAtlas.cpp#L715) [알파 합성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinTextAtlas.cpp#L106)이 출력 알파를 먼저 정수로 버린다. 색상 계산의 분모가 작아져 흰색 채널이 256이 되면 8비트로 저장하면서 0으로 돌아간다. 예를 들어 알파가 모두 128인 흰 픽셀 두 개는 채널마다 48,896을 191로 나눠 정확히 256이 된다.

[합성 글꼴 실험](probes/atlas_resources.cpp#L20)에서 [빨강·초록만 있는 글자](../../../tests/fixtures/color-font/generate.py#L54)를 32pt로 래스터화하고 두께 2의 흰 외곽선을 넣었다. 외곽선 알파 255와 254 양쪽에서 알파가 0보다 큰 픽셀은 528개였다. 그중 검정은 각각 0개와 54개였다. [알파 128인 한 점](probes/atlas_resources.cpp#L58)도 외곽선이 없으면 RGBA가 (255,255,255,128), 흰 외곽선을 겹치면 (0,0,0,191)이었다. 합성 도중에는 분자와 분모의 정밀도를 유지하고 저장할 때 반올림한다. [기존 색상 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_resource_catalog_tests.cpp#L461)에 반투명 외곽선끼리 겹치는 픽셀과 같은 색의 본문이 만나는 경우를 추가한다. F22~F25는 기존 네 실험과 별도로 `atlas_resources.cpp`를 같은 방식으로 연결해 새 임시 폴더 세 곳에서 실행했고 출력이 모두 같았다.

<a name="f23"></a>

## F23 · P3 · 재현 · 스킨 글꼴이 이모지의 다른 모양을 제공해도 기본 글자만 표시한다

[합성 글꼴](../../../tests/fixtures/color-font/generate.py#L59)은 U+1F642 뒤에 변형 선택자 U+FE0F가 오면 두 배 너비의 글자를 제공한다. 스킨은 [선택자를 빈 글자로 만들고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinTextAtlas.cpp#L359) [앞 글자만 따로 그린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinTextAtlas.cpp#L442). [배치할 때도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/Skin2DRenderer.cpp#L1776) 한 글자씩 조회한다. 따라서 곡명이나 아티스트 이름에서 글꼴이 제공하는 변형을 쓸 수 없다.

[같은 글꼴을 32pt로 읽은 실험](probes/atlas_resources.cpp#L28)에서 SDL의 문자열 너비는 기본형 22px, 변형 45px였다. 스킨 아틀라스는 두 코드 포인트의 전진 폭이 22와 0, 둘 사이의 자간 보정이 0이었다. 화면 배율을 적용하기 전의 값이다. 기본 문자와 선택자 조합을 글꼴에서 함께 찾고 캐시 키와 배치에도 같은 조합을 쓴다. 두 모양을 한 줄에 섞은 경우와 지정한 변형이 없는 글꼴의 기본형 대체도 검증한다.

<a name="f24"></a>

## F24 · P3 · 측정 · 부호가 있는 숫자 애니메이션을 나누면서 원본 프레임 배열을 두 번 복사한 직후 버린다

[Lua](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/LuaSkinTableDecoder.cpp#L2736)와 [JSON](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L1956)이 쓰는 함수는 [정수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/NumericGlyphAtlas.cpp#L256)와 [실수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/NumericGlyphAtlas.cpp#L358)의 양수·음수용 배열을 각각 완성한다. 그 뒤 [반환 객체를 만들 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/NumericGlyphAtlas.cpp#L67) 부호별로 원본 전체를 복사하고 바로 다음 줄에서 방금 복사한 배열을 버린다.

[할당 추적 실험](probes/atlas_resources.cpp#L81)에서 24열 정수와 26열 실수에 애니메이션 1·32·128프레임을 넣었다. 입력을 준비한 뒤 분할 함수 안에서만 각각 4회, 결과 배열 크기의 3배를 할당했다. 128프레임일 때 정수는 누적 294,912바이트 중 98,304바이트, 실수는 319,488바이트 중 106,496바이트만 결과 배열에 남았다. 동시 최대 메모리와는 구분한 값이다. 리소스 ID와 주기·타이머·슬롯만 복사해 완성된 배열을 이동하고, 부호별 첫·마지막 셀과 할당 횟수를 검사한다.

<a name="f25"></a>

## F25 · P3 · 측정 · Pomyu에서 선택 그림 한 장만 표시해도 다른 색상과 동작용 그림까지 텍스처로 만든다

[캐릭터 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/JsonGameplaySkinDecoder.cpp#L2766)이 1P 색상과 선택 그림만 지정해도 [모든 이미지 선언](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PomyuCharaResource.cpp#L1057)을 먼저 디코딩한 뒤 [유형 5에서 한 장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PomyuCharaResource.cpp#L1096)을 고른다. [디코딩한 그림 전부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PomyuCharaResource.cpp#L1157)가 [업로드 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3081)에 들어가 [각각 텍스처가 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L2032)된다.

[512×512 합성 BMP](probes/atlas_resources.cpp#L116)를 쓰고 [표시 객체 한 개](probes/atlas_resources.cpp#L156)와 선택 그림은 그대로 두었다. 본체와 선택 그림만 선언하면 2MiB와 텍스처 2개, 두 색상의 본체·동작·얼굴·선택 그림을 모두 선언하면 8MiB와 텍스처 8개였다. 후자의 7개는 참조 영역이 하나도 없었다. 바이트는 준비한 RGBA 크기이고 생성 횟수는 [모의 장치](probes/atlas_resources.cpp#L109)에서 셌다. 유형별로 필요한 그림을 먼저 정해 읽고 사용한 영역이 있는 그림만 업로드한다. 2P 그림 부재 시 1P 대체와 여러 객체가 같은 그림을 쓰는 경우도 함께 확인한다.

## 제외한 후보와 검증 범위

- Clang 정적 분석기가 [BMSRenderer 생성자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BMSRenderer.cpp#L554)의 널 역참조를 경고했다. [플레이 생성 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BuiltInPlayfieldPresentation.cpp#L11)는 [널이 될 수 없는 참조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/BuiltInPlayfieldPresentation.h#L45)의 주소를 넘기고 [미리보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScenePreview.cpp#L205)는 생성 전에 포인터를 검사한다. 현재 제품 호출 경로에서 널을 전달하는 사례를 찾지 못해 제외했다.
- macOS에서 기존 데스크톱 빌드의 객체 파일을 사용해 네 실험을 각각 별도 실행 파일로 링크했다. 실험의 진입점과 구별하기 위해 앱의 `main` 이름만 임시 컴파일 시 변경했다. 연결할 때 기존 Swift 객체의 macOS 대상 버전 차이 경고가 있었고 실행 파일 네 개 모두 정상 종료했다. 새 임시 폴더에서 한 번씩 더 실행해 기능 재현 결과와 할당 횟수가 같음을 확인했다. 실험별로 빈 임시 작업 폴더에서 실행하고 `GFX_ROOT`에 저장소 절대 경로를 지정했다. [비용 실험](probes/gfx_costs.cpp)은 저장소의 테스트 할당 추적기를 직접 포함한다. 시간은 한 번 예열한 뒤 7회 중앙값이다.
- 사용자 데이터와 실제 영상 장치를 사용하지 않았다. 텍스트는 bgfx Noop과 실제 SDL 글꼴 표면으로 확인했다. GPU 백엔드별 화면, 모바일 기기의 메모리 최고치, 전체 게임의 프레임 시간은 측정하지 않았다.
