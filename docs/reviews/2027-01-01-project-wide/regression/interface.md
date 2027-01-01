# 스킨·설정·화면 조작

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg51"></a>
## RG51 · 이전 스킨 설정을 복원한 뒤 다시 저장한 선택이 재시작 때 사라진다

**P2 · 회귀 · 실행**

A에서 Night(921)를 고르고 Day(920)만 지원하는 B를 설치한 뒤 A로 돌아오면 Night가 복원된다. 여기서 직접 Day로 바꾸고 저장에 성공해도 재시작 시 Night가 됐다. 현재 선택이 예전 대체 설정과 같으면 이미 끝난 복원을 다시 적용한다.

**수정과 검사**  해당 설치의 복원 작업이 성공하면 복원 대기를 끝낸다. 커밋 직전 중단 복구는 유지한다. A→B→A에서 복원 후 직접 저장한 값과 다음 기동의 활성 값을 비교한다.

[SkinPackageStore.cpp L4164](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/package/SkinPackageStore.cpp#L4164) · [SkinPackageStore.cpp L2190](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/package/SkinPackageStore.cpp#L2190) · [GameplaySkinLifecycle.cpp L1127](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/GameplaySkinLifecycle.cpp#L1127)

재현 코드　[skin_preferences.py](probes/skin_preferences.py) · [관측값](probes/observations.md#skin-preferences)

<a id="rg52"></a>
## RG52 · 실제 폴더 이름이 Random이면 다른 스킨까지 다시 검색할 수 없다

**P2 · 신규 · 실행**

JSON 스킨의 `art/red` 옆에 `art/Random`과 별도 패키지를 추가했다. 직접 읽기는 성공하지만 선택지에 실제 폴더와 무작위 선택을 뜻하는 Random이 중복된다. 카탈로그가 새 목록을 거부해 다른 패키지도 보이지 않았다.

**수정과 검사**  실제 후보와 저장할 예약값을 구분하고 카탈로그에 같은 식별자를 두 번 넣지 않는다. 기존 Random 선택과 설정 해시를 보존한 채 재검색·재시작에서 두 패키지를 확인한다.

[GameplaySkinDocumentLoader.cpp L281](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L281) · [LuaSkinFileSystem.cpp L1028](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/beatoraja/LuaSkinFileSystem.cpp#L1028) · [SkinPackageCatalog.cpp L459](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/package/SkinPackageCatalog.cpp#L459) · [SkinPackageStore.cpp L4054](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/package/SkinPackageStore.cpp#L4054)

재현 코드　[skin_preferences.py](probes/skin_preferences.py) · [관측값](probes/observations.md#skin-preferences)

<a id="rg53"></a>
## RG53 · 한 프로필의 잘못된 선택으로 다른 프로필의 정상 스킨도 차단된다

**P2 · 회귀 · 실행**

같은 LR2 스킨의 기본 Day는 정상이고 Night에만 순환 참조가 있다. Day 단독으로는 활성화 준비에 성공했다. 두 프로필을 함께 스캔하면 Night의 오류를 항목 전체에 적용해 Day도 거절했다. 같은 파일로 다시 검사해도 같았다.

**수정과 검사**  기본 항목 자체에 오류가 있으면 계속 차단한다. 기본값이 유효하면 현 리비전에서 검증에 성공한 설정을 남기고 실패 진단은 해당 선택에 붙인다. 프로필 순서도 뒤집어 검사한다.

[SkinPackageStore.cpp L3935](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/package/SkinPackageStore.cpp#L3935) · [SkinPackageStore.cpp L3742](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/package/SkinPackageStore.cpp#L3742) · [SkinPackageStore.cpp L4123](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/package/SkinPackageStore.cpp#L4123)

재현 코드　[skin_preferences.py](probes/skin_preferences.py) · [관측값](probes/observations.md#skin-preferences)

<a id="rg54"></a>
## RG54 · 아래쪽 원점의 GL에서 전체 화면 BGA가 영상에 거꾸로 들어갈 수 있다

**P2 · 조건부 · 정적**

GL·GLES에서 화면의 V 좌표 보정을 거친 뒤 GPU에서 읽은 행을 그대로 인코더로 넘긴다. 위가 빨강, 아래가 파랑인 입력을 추적하면 화면은 정상이고 영상 버퍼는 파랑·빨강 순이다. 블러 없음과 두 패스 모두 같은 결과다. 실제 GL 드라이버와 인코더 조합은 확인하지 않았다.

**수정과 검사**  화면 보정은 유지한다. GPU 읽기가 끝난 버퍼의 원점을 확인해 인코딩 전 한 번만 행 순서를 맞춘다. 위쪽 원점 대조군, UI 표식, 단곡·코스 영상을 실제 기기에서 비교한다.

[BlurPass.cpp L107](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/rendering/BlurPass.cpp#L107) · [BlurPass.cpp L283](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/rendering/BlurPass.cpp#L283) · [ReplayVideoExporter.cpp L3036](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L3036) · [ReplayFrameQueue.h L122](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayFrameQueue.h#L122) · [ReplayVideoExporter.cpp L2904](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L2904)

<a id="rg55"></a>
## RG55 · 코스 사전 검사로 고정한 JSON 리소스가 다른 파일로 바뀔 수 있다

**P3 · 신규 · 실행**

실행 파일 `art/red`와 설정 해시를 고정한 뒤 같은 리비전에서 원본을 치우고 색이 다른 `art/red.bmp`만 뒀다. 로더가 확장자를 다시 추론해 해시는 같아도 다른 파일을 열었다. 무작위 선택 이외에는 고정값과 대조하지 않는다.

**수정과 검사**  사전 검사가 고정한 실제 파일명·위치·패턴과 최종 선택을 비교한다. 불일치하면 다시 준비한다. 일반 실행의 확장자 추론과 저장 문자열은 유지한다.

[GameplaySkinDocumentLoader.cpp L295](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/beatoraja/GameplaySkinDocumentLoader.cpp#L295) · [LuaSkinTableDecoder.cpp L5949](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/beatoraja/LuaSkinTableDecoder.cpp#L5949) · [ReplayVideoGameplayPreflight.cpp L587](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/play/ReplayVideoGameplayPreflight.cpp#L587) · [ReplayVideoExporter.cpp L3835](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L3835)

재현 코드　[skin_preferences.py](probes/skin_preferences.py) · [관측값](probes/observations.md#skin-preferences)

<a id="rg56"></a>
## RG56 · 외부 모니터를 뽑은 뒤 FPS만 바꿔도 저장된 화면 설정이 덮인다

**P2 · 회귀 · 모의**

1번 1920×1080을 저장한 채 분리하고 임시로 0번 1280×720에서 FPS 제한만 60으로 바꾼다. 이전에는 저장하지 않았다. 지금은 임시 위치를 초안에 복사해 화면 미리보기 없이 저장 1회가 발생하고 기존 화면과 크기도 바뀌었다.

**수정과 검사**  표시를 위한 임시 위치와 저장할 선택을 분리한다. 모니터·모드·해상도를 직접 바꾼 경우만 갱신한다. FPS나 VSync만 적용한 뒤 외부 화면을 다시 연결해 확인한다.

[SettingsSceneAudioVideo.cpp L917](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneAudioVideo.cpp#L917) · [SettingsSceneAudioVideo.cpp L932](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneAudioVideo.cpp#L932) · [DisplaySettingsManager.cpp L347](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/video/DisplaySettingsManager.cpp#L347) · [SettingsAudioVideoModel.cpp L480](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsAudioVideoModel.cpp#L480)

재현 코드　[ui_display.py](probes/ui_display.py) · [관측값](probes/observations.md#ui-display)

<a id="rg57"></a>
## RG57 · 재생 목록의 별 버튼에서 끌면 첫 이동이 안팎에 두 번 반영된다

**P3 · 회귀 · 모의**

안쪽 목록과 바깥 화면 모두 스크롤할 여유가 있을 때 즐겨찾기 별에서 25씩 두 번 끈다. 이전에는 바깥 화면만 25→50으로 이동했다. 현재 첫 이동은 안팎에 각각 25, 두 번째는 바깥쪽에만 적용됐다. 빈 행에서 시작하는 중복은 이전에도 있었다.

**수정과 검사**  드래그가 시작되면 한 스크롤 영역이 해당 접촉을 소비하게 한다. 끝에 닿을 때만 넘기는 조건과 별 탭 취소를 확인한다. 빈 행과 버튼 시작을 따로 검사한다.

[RecyclerView.h L139](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/view/RecyclerView.h#L139) · [RecyclerView.h L157](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/view/RecyclerView.h#L157) · [ScrollView.cpp L369](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/view/ScrollView.cpp#L369) · [MusicPlayerScene.cpp L1664](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MusicPlayerScene.cpp#L1664)

재현 코드　[ui_nested.py](probes/ui_nested.py) · [관측값](probes/observations.md#ui-nested)

<a id="rg58"></a>
## RG58 · IR 제출 상태가 바뀌면 포커스 밖의 미저장 주소와 키가 사라진다

**P2 · 회귀 · 모의**

주소와 교체할 키를 입력하고 키보드를 닫은 뒤 이전 제출의 상태가 바뀌면 탭 전체를 다시 만든다. 선택한 입력란만 복원하므로 둘 다 포커스가 없으면 주소가 저장값으로, 키가 빈 값으로 돌아갔다. 하나에 포커스가 있으면 나머지만 사라졌다. 값은 모두 모의 문자열이었다.

**수정과 검사**  상태 표시만 부분 갱신하거나 같은 프로필의 편집 동안 두 초안을 모두 메모리에 유지한다. 취소·저장 성공·프로필 변경에는 폐기한다. 제출 완료와 실패를 각각 검사한다.

[SettingsSceneIr.cpp L611](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneIr.cpp#L611) · [SettingsScene.cpp L225](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsScene.cpp#L225) · [SettingsSceneLayout.cpp L265](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneLayout.cpp#L265) · [SettingsSceneIr.cpp L332](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/SettingsSceneIr.cpp#L332)

재현 코드　[ui_ir.py](probes/ui_ir.py) · [관측값](probes/observations.md#ui-ir)

<a id="rg59"></a>
## RG59 · 한글·한자 설명 뒤의 붙여 쓴 주소가 링크와 번역 보호에서 빠진다

**P3 · 회귀 · 모의**

`제작자:https://example.invalid/song`과 `作者:www.example.invalid`는 이전에 링크와 번역 보호가 각각 한 건이었다. 이제 콜론 앞의 글자를 보지 않아 두 결과가 모두 0건이다. 공백을 넣으면 정상이다.

**수정과 검사**  앞 단어가 URI 스킴 문법에 맞을 때만 다른 스킴의 일부로 제외한다. 다국어 설명·공백 유무와 기존에 제외하던 다른 스킴을 클릭·번역 두 경로에서 검사한다.

[DocumentLinks.h L55](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/DocumentLinks.h#L55) · [DocumentTextReader.h L82](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/view/DocumentTextReader.h#L82) · [ReadmeTranslation.cpp L10](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ReadmeTranslation.cpp#L10)

재현 코드　[ui_links.py](probes/ui_links.py) · [관측값](probes/observations.md#ui-links)
