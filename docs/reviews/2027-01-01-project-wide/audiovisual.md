# 오디오·영상 재생과 변환

<a name="d01"></a>

## D01 · P2 · 재현 · 재생 중인 마지막 곡을 지우면 두 번째 ‘다음’에서 반복 해제를 무시한다

[현재 곡 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3555)는 현재 곡을 계속 들려주면서 다음 곡의 위치만 남긴다. 반복 해제 상태에서 [다음 곡 탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L296)이 끝에 닿으면 위치를 지우고 실패한다. [다음 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L312)은 위치가 없어서 첫 곡을 선택한다. [이전 곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L330)도 앞쪽 경계에서 위치를 지운다.

[av_queue.cpp](probes/av_queue.cpp)에서 1·2·3 중 3을 삭제한 상태로 확인했다. ‘이전’ 후보는 처음에 2였고 ‘다음’ 실패 직후 1로 바뀌었다. 다시 ‘다음’을 실행하면 1이 선택됐다. 이동에 실패했을 때 위치를 보존하고 양쪽 경계에서 같은 방향 두 번, 반대 방향 한 번을 각각 검증한다.

<a name="d02"></a>

## D02 · P2 · 재현 · ‘지금 재생 중’ 저장에 실패해도 추가 성공으로 표시한다

[목록 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L338)은 DB 연결 실패를 무시하고 [트랜잭션 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1988)도 호출자에 알리지 않는다. [AppendToQueue](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L911)는 메모리와 운영체제 목록을 바꾸고 항상 성공을 반환한다. [추가 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3521)은 오류를 지우므로 재시작 전까지 사용자가 실패를 알기 어렵다.

[av_queue.cpp](probes/av_queue.cpp)에서 두 곡을 저장한 뒤 임시 SQLite DB에 삽입 거부 트리거를 설치했다. 세 번째 곡 추가 결과는 성공, 오류 문자열은 비었고 메모리는 3곡, DB는 2곡이었다. 저장 결과를 전달하고 실패 시 기존 목록을 유지하거나 미저장 표시와 재시도를 제공한다. DB 열기 실패와 쓰기 실패 각각에서 재시작 후 목록까지 대조한다.

<a name="d03"></a>

## D03 · P2 · 측정 · 곡을 하나씩 추가할 때마다 기존 곡 전체를 지우고 다시 쓴다

[추가 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L879)가 큐를 여러 번 복사하고 [저장소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1629)는 전부 지운 뒤 모든 곡을 다시 삽입한다. [라이브러리에서 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3515)하는 동안 이 작업을 동기로 수행하며 서비스 잠금도 유지한다.

[av_queue.cpp](probes/av_queue.cpp)에서 빈 목록부터 10/100/300곡을 한 곡씩 추가했다. SQLite 추적으로 집계한 INSERT는 55/5,050/45,150회, 첫 실행 누적 시간은 2.27/84.37/694.47ms였다. macOS arm64의 임시 DB에서 UI와 모바일 전송을 제외하고 측정했다. 일반 추가는 새 행과 커서만 같은 트랜잭션에서 쓰고, 세션 한정 셔플 중에는 원본 순서의 끝에 쓴다. 중복 곡과 실패 복구를 포함해 N곡 추가 시 삽입 횟수가 N에 비례하는지 확인한다.

<a name="d04"></a>

## D04 · P2 · 코드 · 재생 중인 곡을 삭제한 뒤 새 곡을 추가하면 중간 곡을 건너뛴다

A·B·C 중 B를 재생하며 삭제하면 [다음 위치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3577)는 1로 남고 [선택 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2516)은 -1이 된다. 여기서 D를 추가하면 [화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3517)이 기존 크기 2를 전달하고 [서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L893)는 저장해 둔 다음 위치 1 대신 2를 사용한다. B가 끝나면 [다음 곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L296)은 D로 바뀐다. 끝에 추가할 때 기존 다음 위치를 유지한다. 중간·끝 삭제 후 한 곡씩 추가하고 자동 넘김과 수동 넘김이 같은 순서인지 확인한다.

<a name="d05"></a>

## D05 · P2 · 코드 · ‘지금 재생 중’을 비워도 재생 버튼으로 지운 곡이 다시 나온다

[목록 비우기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3683)는 [서비스 정지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1115) 후 큐를 비운다. [iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L5191)와 [Android](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2050)는 정지 시 처음으로 되감고 스트림을 보관한다. [iOS 상태](../../../src/audio/IOSMusicStream.mm#L315)와 [Android 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2141)는 여전히 로드됨으로 보고한다. [재생 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3946)이 빈 큐보다 이 값을 먼저 보고 [기존 스트림](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1098)을 재개한다. 이때 서비스는 이미 현재 곡 정보와 백그라운드 이벤트 처리 스레드를 지웠다.

명시적으로 비울 때에는 네이티브 미디어도 해제하고 실패 시 목록을 보존한다. 일반 정지 후 재개를 허용한다면 현재 곡 정보와 이벤트 처리를 함께 복원한다. 비우기 직후 앱과 잠금 화면 양쪽의 재생 버튼, 일반 정지·재개 후 앱을 가린 채 곡이 끝나는 경우를 구분해 확인한다.

<a name="d06"></a>

## D06 · P2 · 코드 · 이전 곡의 종료 알림이 새로 선택한 곡을 넘길 수 있다

[iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L4987)와 [Android](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1805)는 알림을 보낼 때 스트림과 세대를 검사한다. 이후 [공용 큐](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/NativeMusicPlayer.cpp#L414)에 담는 것은 이벤트 종류뿐이다. A의 종료를 큐에 넣은 직후 사용자가 [B를 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3900)하면 늦게 처리된 [종료 이벤트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1279)가 B의 후속 곡으로 이동하고 [진행 중인 B 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1458)를 취소한다. 반복 해제 상태에서 B가 마지막이면 정지 경로로 들어간다. 종료 이벤트에 재생 세대를 보존하고 새 선택과 같은 잠금 안에서 비교한다. A 종료 등록 → B 선택 → A 종료 소비 순서로 B가 유지되는지 검증한다.

<a name="d07"></a>

## D07 · P2 · 재현 · 채널 06에만 연결된 영상은 디코딩돼도 한 프레임도 표시되지 않는다

[Jukebox](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3445)는 미스 시퀀스를 따로 보관하고 기본·레이어 이벤트만 재생 목록에 넣는다. [미스 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1210)에서는 영상에 [update만 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1782)한다. 기본·레이어용 [재생 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3918)을 거치지 않은 영상은 [update 첫 줄](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L417)에서 반환한다. 미스 시 [기본·레이어를 숨기는 규칙](../../../src/audio/GameplayBgaFrame.h#L42)까지 적용돼 정상 파일을 읽어도 그 구간은 비게 된다.

[av_video.cpp](probes/av_video.cpp)에서 [기존 합성 영상](../../../tests/skin_movie_clock_tests.py#L8)을 채널 06에만 배치했다. FFmpeg가 3프레임을 디코딩했지만 미스 중 100회 확인한 결과 업로드 0회, 전체 화면 준비 대기 100회였다. 같은 영상은 기본 채널에 두면 표시됐다. 미스 시작과 시퀀스 변경에 맞춰 영상 시계를 활성화하고, 기본 채널과 같은 ID를 공유하거나 짧은 시간에 두 번 미스가 날 때의 재시작 정책을 검증한다.

<a name="d08"></a>

## D08 · P2 · 재현 · 긴 영상을 앞으로 탐색하면 이동한 구간을 처음부터 순서대로 디코딩한다

Music Player의 [진행 막대](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4236)는 소리를 바로 이동한다. [전체 화면 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4524)이 호출하는 [영상 이동](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4021)은 같은 영상 안에서 앞으로 점프하면 시계만 바꾼다. 새 BGA 이벤트가 없으면 디코더 위치는 그대로다. [갱신 한 번](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L437)에 버릴 수 있는 이전 프레임도 [큐 용량 3장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.h#L137)이 상한이다.

[av_video.cpp](probes/av_video.cpp)에서 20fps의 0초 프레임을 띄우고 즉시 900ms로 이동했다. 초기 탐색 한 번 이후 추가 탐색 없이 150·300·450·600·750·900ms 프레임이 차례로 올라갔다. 30fps 영상을 60초 건너뛰면 중간 1,800프레임을 거쳐야 한다. 진행 막대·원격 탐색 등 불연속 이동 때 현재 클립의 상대 시각으로 직접 탐색하고, 정상 진행과 [여러 이벤트를 따라잡는 기존 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/visual_catch_up_tests.cpp#L188)는 유지한다. VFR 영상의 정지 상태 탐색도 함께 확인한다.

<a name="d09"></a>

## D09 · P2 · 재현 · 미리듣기 도중 BGA를 껐다 켜면 다음 이벤트까지 빈 화면이 남는다

[선곡 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L7758)에서 BGA를 끄면 [현재 ID와 플레이어를 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1973)하지만 이미 지난 이벤트를 가리키는 커서와 마지막 시각은 유지한다. 다시 켜고 [미리듣기 위치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L9173)를 앞으로 진행하면 [커서 재설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4023) 조건에 걸리지 않는다. 영상이 한 번만 지정된 채보는 다음 이벤트가 없다.

[av_video.cpp](probes/av_video.cpp)에서 900ms에 영상 활성, 끄기·켜기 후 950ms에 비활성, 50ms로 되감자 다시 활성으로 확인했다. 다시 켤 때 다음 갱신에서 현재 시점까지 복원하도록 표시하고, 별도의 앱 일시 중단 중에는 디코딩을 재개하지 않는지도 확인한다.

D07–D09는 기존 `visual_catch_up_tests`의 진입점만 바꾸고 [FFmpeg·bgfx 관측 코드](../../../tests/visual_catch_up_video_fixture.cpp#L300)를 그대로 링크했다. 임시 폴더에서 16×16 무음 영상을 생성하고 bgfx Noop로 텍스처 업로드와 재생 상태를 관측했다. 모바일 화면의 픽셀이나 기기별 지연 시간은 측정하지 않았다.

<a name="d10"></a>

## D10 · P2 · 코드 · 소프트웨어 디코딩에서 제한 범위 영상의 검정과 흰색이 흐려진다

[소프트웨어 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L928)는 YUV420P 원본을 그대로 참조할 수 있고, [텍스처 업로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L494)와 [전체 화면 셰이더](../../../shader_src/fs_yuvrgb.sc#L11)·[내장 셰이더](../../../shader_src/fs_skin_yuvrgb.sc#L11)는 밝기 범위와 색 행렬을 전달하거나 구분하지 않는다. 제한 범위 영상의 Y=16과 235는 0과 1로 늘어나지 않고 각각 약 0.063과 0.922로 남는다. BT.709 영상에도 고정된 BT.601 계수를 쓴다. [Apple 하드웨어 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/HardwareVideoFrameApple.mm#L109)는 두 정보를 반영하므로 재생 중 소프트웨어로 전환해도 차이가 날 수 있다.

각 소프트웨어 프레임의 실제 출력 범위·행렬을 보존하고 하드웨어 경로와 같은 기준으로 변환한다. 제한·전체 범위의 검정, 흰색, 채도 높은 색을 합성하고 전체 화면·내장·하드웨어 전환 전후 픽셀을 비교한다.

<a name="d11"></a>

## D11 · P2 · 코드 · 음악 영상의 파일이 전부 누락돼도 로딩 성공으로 처리한다

[영상 유무 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L281)은 기본·레이어 번호가 하나라도 있으면 통과한다. [실제 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3462)는 파일 탐색·[열기 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3215)를 호출자에게 알리지 않는다. [Music Player](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4452)는 취소되지 않았다면 표지 이미지를 숨긴 채 영상 준비 완료로 처리하고 오류 문구도 지운다. BGA 파일이 빠진 곡은 표지로 대체되지 않고 빈 화면이 되며 [일시 정지 상태에서도 계속 화면을 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L672)한다. 로드된 기본·레이어 자원이 하나라도 있는지 반환하고 전부 실패했다면 기존 표지 경로로 돌린다. 최초 이벤트가 늦은 정상 곡과 일부만 빠진 곡을 구별한다.

<a name="d12"></a>

## D12 · P2 · 코드 · 전체 화면을 열거나 다음 곡으로 넘어갈 때 채보와 영상을 화면 스레드에서 모두 읽는다

[전체 화면 진입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4422)과 [곡 변경 감지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4518)에서 곧바로 [재파싱·자원 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4432)를 한다. 이 함수의 취소 플래그는 지역 변수다. [일반 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3211)은 순서대로, [보관 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3290)은 추출과 소비가 끝날 때까지 기다린다. 각 영상의 [스트림 분석](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L272)도 이 경로에 포함된다. 큰 파일에서 소리가 계속 나더라도 뒤로 가기·탐색 입력이 준비 완료까지 밀릴 수 있다. 파일 탐색·추출·분석을 취소 가능한 작업으로 옮기고, 곡과 전체 화면 세대가 일치할 때만 렌더링 자원을 교체한다. 느린 합성 입력에서 진입 직후 닫기와 연속 곡 변경을 검증한다.

<a name="d13"></a>

## D13 · P2 · 코드 · 스킨 선곡에서 재생 중인 채보 미리듣기는 음량 슬라이더를 따라가지 않는다

[미리듣기 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2117) 때 마스터와 BGM·키음 음량의 곱을 한 번 계산한다. [별도 스트림](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PagedPreviewSource.cpp#L788)이 이 값을 복사해 [매 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PagedPreviewSource.cpp#L940)에 사용한다. 스킨이 [17·18·19번 슬라이더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3006)를 움직이면 [설정 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2974)은 [게임·시스템 믹서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/ApplicationAudio.cpp#L43)에만 전달된다. 이미 시작한 스트림은 마스터를 0으로 내려도 기존 크기로 계속 나온다. 별도 스트림에도 채널별 최신 음량을 전달하고, 곡 이동 없이 마스터·키음·BGM을 각각 0에서 1까지 바꿔 출력과 재생 위치를 확인한다.

<a name="d14"></a>

## D14 · P2 · 코드 · 미리듣기 시작과 스킨 음량 변경이 같은 설정 객체를 동기화 없이 읽고 쓴다

[미리듣기 서비스 작업 스레드](../../../src/music_select/MusicSelectPreviewAudioService.cpp#L153)가 [선로딩 잠금 안에서 설정을 읽는 동안](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2112) 화면 스레드는 [같은 필드를 잠금 없이 쓴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3011). 대상은 [일반 float](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/settings/AudioVideoSettings.h#L17)다. 플레이어 쪽 음량을 원자적으로 바꾸더라도 이 경합은 남는다. 선곡 직후 슬라이더를 움직이면 C++ 데이터 경합이 성립한다. 미리듣기 요청에 설정 사본을 넣거나 두 경로가 같은 동기화 방식을 쓰게 한다. 선로딩 완료 직전부터 슬라이더를 연속 조작하는 테스트를 ThreadSanitizer에서 돌린다.

<a name="d15"></a>

## D15 · P2 · 코드 · 채보 미리듣기 장치가 열렸지만 시작에 실패하면 대체 음악으로 돌아가지 않는다

[서비스의 대체 재생](../../../src/music_select/MusicSelectPreviewAudioService.cpp#L170)은 재생 요청이 즉시 실패한 경우만 다룬다. [선곡 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2130)이 받는 성공은 [제어 스레드 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PreviewStreamPlayer.cpp#L317)까지다. 실제 [장치 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PreviewStreamPlayer.cpp#L229)은 준비 완료 뒤 실행하며 실패는 상태에만 남는다. 기존 [실패 주입 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/preview_stream_player_tests.cpp#L437)도 해당 상태까지 확인한다. 화면은 이 상태를 읽지 않아 먼저 정지한 SELECT BGM과 미리듣기 모두 없는 채로 남는다. 오류를 요청 번호와 함께 서비스에 알리고 아직 선택된 요청만 기본 음악으로 전환한다. 시작 실패와 동시에 다른 곡 선택·화면 이탈이 발생한 경우도 확인한다.

<a name="d16"></a>

## D16 · P2 · 재현 · 마스터가 0이어도 스킨 선곡의 전용 미리듣기 파일은 소리가 난다

[기본 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1887)은 파일 재생 때 마스터 음량을 넘긴다. [스킨 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L172)은 생략해서 [기본값 1](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicSelectPreviewFilePlayer.h#L31)을 쓴다. [기본 출력 버스](../../../src/audio/AudioWrapper.h#L235)는 [호출자가 전체 음량을 제공하는 규약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioMix.cpp#L1207)이라 마스터를 다시 곱하지 않는다. D13과 달리 곡을 바꾸기 전부터 이미 음소거여도 발생한다.

[av_preview.cpp](probes/av_preview.cpp)는 [기존 테스트 장치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/audio_wrapper_lifecycle_tests.cpp#L3521)를 사용해 값 16,000인 단일 채널 PCM 64프레임을 넣었다. 마스터 0에서 두 화면과 같은 인자로 동일 파일 플레이어를 호출했다. 첫 출력 샘플은 스킨 선곡 14,399·14,399, 기본 선곡 0·0이었다. 두 호출의 차이를 검증했으며 실제 스킨은 구동하지 않았다. 전용 파일에 두 화면 모두 마스터 음량을 한 번 적용하고 SELECT 배경음의 개별 정책과 구분한다. 0·50·100% 및 재생 중 변경을 비교한다.

<a name="d17"></a>

## D17 · P2 · 코드 · 같은 곡을 두 번 넣고 뒤쪽 곡을 들을 때 목록에 추가하면 앞쪽 곡으로 커서가 옮겨간다

[지금 재생 중에 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3515)는 중복을 허용한다. A·B·A 중 마지막 A를 재생하면서 C를 넣으면 [서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L890)는 현재 인덱스보다 [같은 곡·채보 ID의 첫 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L139)을 우선한다. 커서와 저장 위치는 0이 되고 다음 곡은 C에서 B로 바뀐다. [셔플의 현재 곡 고정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L938)도 첫 행을 사용한다. 순서가 유지되는 추가에서는 현재 위치를 보존하고 재정렬할 때는 목록 항목끼리 구분할 수 있는 ID로 추적한다. 두 번째 A에서 추가·셔플·현재 곡 삭제를 각각 검사한다.

<a name="d18"></a>

## D18 · P2 · 코드 · 다음 곡 준비에 실패하면 소리는 이전 곡에, 목록과 저장 위치는 실패한 곡에 남는다

A 재생 중 B로 이동하면 [다음 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1430)이 준비 전에 커서를 움직이고 [DB·네이티브 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L396)을 갱신한다. B가 누락되어 [준비가 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1513)해도 [A가 재생 중이면 유지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1546)하며 커서는 복구하지 않는다. [현재 곡 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1329)는 A를, [시스템 목록의 현재 위치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L116)는 B를 반환한다. 재시작 시에도 B가 선택된다. 준비 중인 위치와 실제 재생 위치를 구분해서 성공 시 저장하고, 실패 시 이전 곡이 살아 있으면 같은 위치로 복구한다. A가 계속 재생되는 실패와 준비 중 C로 다시 이동하는 경우를 검증한다.

<a name="d19"></a>

## D19 · P2 · 코드 · 첫 곡 준비 중 Club Beat를 누르면 재생 요청이 사라진다

[전환 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L1902)은 곡 준비 중에도 호출된다. [첫 곡이 아직 로드되지 않았다면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1160) 모드만 즉시 바꾸고, [공용 작업 중단](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1629)으로 진행 중인 준비를 취소한 뒤 [새 요청 없이 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1167)한다. 이미 A가 있고 B를 준비하고 있었다면 B를 취소하고 [A의 모드 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1179)을 요청한다. 준비 중인 곡과 원하는 모드를 함께 기억하고 최신 조합으로 재요청한다. 최초 재생 및 곡 전환 시 준비 단계에 대기 지점을 넣고 모드만 바꿔 선택한 곡이 시작되는지 확인한다.

<a name="d20"></a>

## D20 · P2 · 코드 · 수면 타이머가 정지한 직후 이미 수신한 원격 명령이 재생을 다시 시작할 수 있다

[타이머 만료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1708)는 [기존 준비 취소 → 네이티브 정지 → 이벤트 스레드 종료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1115) 순으로 실행된다. 이벤트 스레드가 이미 [큐에서 꺼낸 Next](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1266)는 [종료 시 큐 비우기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1747)의 대상이 아니다. 첫 취소 직후 이 명령이 [새 준비 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1460)을 시작하면 정지 완료 뒤에도 그 작업이 재생할 수 있다. [저장 공간 정비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L978)와 같이 먼저 요청 수락을 닫고, 실행 중인 이벤트 처리가 끝난 뒤 재생 작업과 장치를 정지한다. 명령을 꺼낸 시점에 이벤트 처리를 보류하고 타이머 만료와 일반 정지를 각각 끼워 넣어 이후 출력이 없는지 검증한다.

<a name="d21"></a>

## D21 · P2 · 코드 · 곡이 바뀌는 순간에 제목·가수·표지를 숨겨도 시스템에 이전 설정으로 보낼 수 있다

[표시 설정 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4172)은 [잠금 안에서 이전 곡과 표시할 값을 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/NativeMusicPlayer.cpp#L179)한 뒤 잠금을 풀고 플랫폼에 보낸다. 동시에 [재생 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1525)도 [표시 설정 복사 → 플랫폼에 새 곡 전달 → 원본 정보 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/NativeMusicPlayer.cpp#L278) 사이마다 잠금을 푼다. 새 곡이 ‘표시’ 설정을 복사한 직후 사용자가 ‘숨김’을 적용하고 나서 새 곡의 전송이 끝나면 새 곡 제목이 노출된다. [이후 동기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1538)는 목록만 바꾼다. 두 경로의 적용 순서를 직렬화하거나 설정·곡 버전을 확인해 최신 조합만 게시한다. 로드 전후에 표시 설정을 바꾸고 시스템의 현재 곡과 전체 목록을 각각 확인한다.

<a name="d22"></a>

## D22 · P3 · 코드 · 시스템 표지를 숨겼는데도 압축 파일에서 표지를 꺼낸다

[재생 준비 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1518) 때 [기본 인자 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L177)는 무조건 표지를 포함하므로 [보관 파일의 표지 추출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L48)이 서비스 상태 잠금 안에서 발생한다. [숨김 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/NativeMusicPlayer.cpp#L53)는 이 작업 이후다. 캐시가 없으면 사용자에게 전달할 필요가 없는 표지 때문에 첫 소리가 늦어진다. 원본 표지 경로만 기록해 두고 노출이 필요할 때 한 번 추출한다. 숨김으로 시작하는 압축 곡은 추출 0회, 재생 중 처음 노출할 때는 1회인지 검사한다.

<a name="d23"></a>

## D23 · P2 · 코드 · 곡 이동마다 전체 큐를 두 번 다시 만들고 모바일에 전송한다

[이동 요청 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1451)와 [재생 성공 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1538) 모두 [전체 스냅샷](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L403)을 복사하고 [곡별 메타데이터와 ID](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L126)를 생성한다. iOS는 [전 곡의 문자열을 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/NativeMusicPlayer.cpp#L131)한 뒤 [다시 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L5124)하지만 [소비하는 정보](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L616)는 개수와 현재 인덱스뿐이다. Android도 [전 곡을 직렬화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L2327)하고 [다시 줄과 열로 나눠 객체를 만든다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1924). 길이가 N인 큐를 순서대로 들으면 이 작업이 N²에 비례한다. 목록 변경과 현재 위치 변경을 별도로 통지하고, iOS에는 필요한 숫자만 전달한다. 긴 목록에서 다음·이전·반복 모드 변경 때 곡별 변환 횟수를 센다.

<a name="d24"></a>

## D24 · P3 · 코드 · Android에서 일시 정지·탐색 때도 목록 전체와 표지를 다시 게시한다

[일시 정지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2029)와 [탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2085)은 [세션 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2422)에서 곡 정보와 비트맵을 다시 넣고 목록을 통째로 복사해 setQueue를 호출한다. D23의 C++ 목록 전송을 생략해도 Java 안에서 발생한다. 재생 상태만 바뀌면 [이미 분리된 상태 게시 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2447)를 이용하고, 세션 재생성 때만 전체를 복원한다. 변경 없는 긴 큐에서 100회 탐색 시 목록·표지 재발행 횟수와 표시 위치를 검증한다.

<a name="d25"></a>

## D25 · P3 · 코드 · 모바일의 시스템 표지 갱신은 원본 크기로 반복 로드한다

[Android 표지 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2572)는 출력 크기 제한 없이 파일을 디코딩한다. [가수·제목만 바꿀 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1908)도 같은 파일을 다시 디코딩한다. [iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L584)는 재생 정보 갱신마다 파일로부터 이미지를 만들고 운영체제가 요청한 크기를 무시한다. 예를 들어 4,096×4,096을 4바이트 픽셀로 펼친 한 장은 64MiB다. 이는 산술 예시이며 기기에서 측정한 점유량은 아니다. 원본 변경 여부와 목표 크기를 키로 작게 디코딩한 결과를 재사용하고 잠금 안의 파일 작업을 줄인다. 큰 합성 표지로 재생·정지·제목 표시 전환 시 읽기 횟수와 최대 메모리를 비교한다.

<a name="d26"></a>

## D26 · P2 · 재현 · 무작위 분기가 있는 채보에서 음악과 영상이 다른 분기를 선택한다

[음악 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPreparation.cpp#L68)는 경로만 넘겨 [난수 이력 없이 파싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L642)한다. [전체 화면 영상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4433)은 메타데이터를 넘겨 [저장된 난수 이력을 사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L650)한다. 이력이 없더라도 [파서마다 다른 시드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L3802)를 만든다. [Club Beat 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1572) 때도 곡을 다시 읽는다.

[av_music.cpp](probes/av_music.cpp)에서 분기별로 다른 WAV 번호와 BMP 번호를 지정한 합성 채보에 2번 이력을 넣고 두 호출을 32쌍 비교했다. 영상은 32번 모두 2번, 음악과 영상은 그중 21번 서로 달랐다. 난수 때문에 불일치 수는 실행마다 다르다. 실제 음원은 사용하지 않고 분기 이력만 비교했다. 재생 요청 하나에서 선택한 분기 이력을 보관해 영상 열기·닫기와 Club Beat 전환에도 넘긴다. 이력 유무와 관계없이 동일한 재생 요청의 음원·BGA·시간선이 대응하는지 검증한다.

<a name="d27"></a>

## D27 · P2 · 재현 · 일시 셔플한 뒤 큐에서 곡을 직접 고르면 원래 저장 순서가 덮어써진다

[셔플](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L932)은 기존 순서를 보관하고 [다음·이전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L385)과 [곡 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L911)도 원래 순서를 유지한다. [큐에서 특정 행을 재생](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3900)할 때만 목록 전체를 다시 설정해 [세션 한정 플래그와 보관 순서를 지운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L332).

[av_music.cpp](probes/av_music.cpp)에서 원본 01234를 셔플하니 화면 순서는 04132, DB는 01234였다. 화면과 같은 방법으로 세 번째 행을 선택한 직후 재생 시작 전부터 DB가 04132로 바뀌었다. 곡 선택을 큐 교체와 구분하고 직접 선택과 다음·이전 모두 같은 저장 정책을 적용한다. 각 경로에서 재시작 후 순서를 비교한다.

<a name="d28"></a>

## D28 · P2 · 코드 · 저장한 ‘Now Playing’ 목록에 곡을 넣으면 관계없는 현재 큐도 바뀐다

[현재 큐를 목록으로 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3091)하면 이름의 기본값은 가상 목록과 같은 [Now Playing](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2932)이다. [이름 중복 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3022)는 저장된 목록만 살핀다. [av_music.cpp](probes/av_music.cpp)에서도 이 이름으로 일반 목록이 생성됐다. 이후 다른 곡들로 현재 큐를 교체하고 이전에 저장한 일반 목록에 곡을 추가하면 [이름만 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3476)한 결과가 참이어서 [현재 큐에도 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3490)한다. 재생을 시작한 원본 목록 ID를 추적하고 가상 목록과 구분한다. 일반 목록 이름을 바꾸거나 과거와 같은 이름으로 다시 생성한 경우도 확인한다.

<a name="d29"></a>

## D29 · P2 · 코드 · 다음 곡을 준비하는 동안 누른 일시 정지가 준비 완료와 함께 풀린다

A를 들으며 B를 시작한 직후 [일시 정지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3944)를 누르면 [기존 스트림만 멈춘다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1105). B의 준비 요청은 유효한 상태다. [완료 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1525)가 최신 일시 정지 여부를 확인하지 않고 B를 재생한다. [iOS 원격 명령](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L754)과 [Android 원격 명령](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2319)도 장치만 직접 제어한다. 재생 의도를 장치 상태와 별도로 기록해 곡 전환이 끝나도 마지막 명령을 유지한다. 준비를 잠시 보류한 상태에서 일시 정지, 정지, 다시 재생을 각각 요청해 자동 재개 여부를 검사한다.

<a name="d30"></a>

## D30 · P2 · 코드 · Android에서 배속 변경에 실패한 값이 남아 다음 곡 로드에도 쓰인다

[Android 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2109)은 재생 속도와 방식을 필드에 먼저 쓰고 [장치에 적용](../../../android/app/src/main/java/com/snurhythm/asobmashow/NativePcmMusicPlayer.java#L83)한다. 적용이 예외를 던지면 오류만 반환한다. [C++ 서비스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1136)는 이전 설정을 유지하지만 [새 스트림 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1834)는 실패한 값을 먼저 적용한다. 장치가 계속 거부하면 이전 배속을 적용할 기회 없이 새 곡 로드도 실패한다. 적용이 성공했을 때만 필드를 바꾸거나 예외 시 직전 설정을 복원한다. 특정 배속을 거부하는 가상 출력 장치로 오류 직후 다른 곡이 직전 배속으로 시작되는지 확인한다.

<a name="d31"></a>

## D31 · P2 · 재현 · 같은 곡이 여러 번 들어간 현재 큐를 별도 목록으로 저장하면 반복 위치가 사라진다

[현재 큐의 전 곡을 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3099)해도 [저장소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1895)는 매번 [중복이면 기존 행을 갱신하고 성공](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1264)한다. [일반 목록의 고유 키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1069)와 달리 현재 큐는 같은 키를 여러 번 허용한다. 화면은 일부 위치를 저장하지 못했다는 정보를 받지 않는다.

[av_music.cpp](probes/av_music.cpp)에서 A·B·A로 저장 요청한 결과 정상 ID가 반환됐고 오류 문자열은 비어 있었지만 DB에는 2행만 남았다. 저장 목적이 재생 순서 보존이라면 중복 위치도 남기고, 고유 곡 정책을 유지한다면 저장 전에 제외되는 항목 수를 알려 준다. 서로 인접한 중복과 떨어진 중복을 모두 테스트한다.

<a name="d32"></a>

## D32 · P2 · 재현 · 재생 중인 일반 목록에 기존 곡을 다시 추가하면 현재 큐만 길어진다

[일반 목록에 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L568)하는 동작은 D31과 같이 기존 행의 정보만 갱신해도 성공한다. [화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3490)은 성공을 새 행 삽입으로 간주하고 [현재 큐에 별도로 한 행을 붙인다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L887). 이후 [목록 일치 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L2947)도 거짓이 돼 삭제·재정렬을 동기화하지 못한다.

[av_music.cpp](probes/av_music.cpp)에서 일반 목록 A·B를 현재 큐로 놓고 화면과 같은 순서로 A를 추가했다. DB의 일반 목록은 2행, 현재 큐는 3행이었다. 실제 삽입과 기존 항목 갱신을 구분해 큐에도 동일한 변화만 반영한다. 재추가 직후 삭제·재정렬까지 두 목록을 대조한다.

<a name="d33"></a>

## D33 · P2 · 코드 · 실시간 BGA 스케줄러가 늦게 시작한 영상은 지연만큼 계속 뒤처진다

[재생 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4107)으로 실행된 스케줄러가 이벤트 시각을 지나 깨어나면 [현재 오디오 시각을 읽고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4193) [기본](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4215)·[레이어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L4229) 영상에 경과 시간 0을 전달한다. [재생 시작 기준](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L702)은 이때의 시계다. 이벤트 커서도 이미 증가하므로 [렌더링 경로의 경과 시간 보정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3955)은 적용되지 않는다. 예를 들어 1초 이벤트를 스케줄러가 1.2초에 먼저 처리하면 영상의 시작점이 200ms 늦어진다. 두 경로의 경과 시간 계산을 통일하고, 같은 지연을 주고 어느 스레드가 먼저 이벤트를 소비하더라도 같은 영상 위치인지 확인한다.

<a name="d34"></a>

## D34 · P2 · 재현 · 영상 변환이 보존한 픽셀 종횡비와 회전 정보를 BGA 표시에서 무시한다

[영상 변환](../../../src/storage/BgaTranscoder.cpp#L891)은 픽셀 종횡비와 회전을 기록하고 [검증](../../../src/storage/BgaTranscoder.cpp#L1090)한다. [재생기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L370)는 디코더의 가로·세로 크기로 텍스처를 만들고 [BGA 표면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1787)은 이 크기만 전달한다. [화면 맞춤 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L2230)은 픽셀을 정사각형으로 간주하고 [표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L570) 시 영상의 회전도 적용하지 않는다.

[av_video.cpp](probes/av_video.cpp)의 [합성 H.264 영상](../../../tests/StorageVideoTestSupport.h#L38)을 FFmpeg로 다시 열어 160×120, 픽셀 종횡비 4/3, 회전 -90도를 확인했다. 표시 비율은 세로형 9/16이어야 하지만 실제 BGA 표면에 들어간 값은 가로형 160×120이었다. 픽셀 버퍼 크기와 별도로 표시 비율과 회전을 전달해 배치와 텍스처 좌표에 적용한다. 회전만 있는 영상, 비정사각 픽셀만 있는 영상, 두 정보가 함께 있는 영상에서 Fit·Fill 및 내장 BGA를 비교한다.

<a name="d35"></a>

## D35 · P3 · 측정 · WAV 한 개를 변환할 때마다 무관한 동영상 인코더까지 다시 검색한다

[작업 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L242)에 코덱 목록을 한 번 얻지만 [개별 음원 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/AudioTranscoder.cpp#L516)에서 [H.264·HEVC·AV1 및 컨테이너 검색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/AudioTranscoder.cpp#L349)을 반복한다. WAV에서 FLAC을 선택하는 [판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/AudioTranscoder.cpp#L378)에 필요한 것은 FLAC 가용 여부와 입력 형식이다.

[av_codecs.cpp](probes/av_codecs.cpp)에서 macOS arm64, 44.1kHz 16비트 스테레오 WAV 형식 20,000건으로 판정만 비교했다. 매번 검색하면 CPU 시간 320.117·321.897ms, 같은 작업의 결과를 재사용하면 0.278·0.277ms로 모두 20,000건을 선택했다. 파일 처리·실제 인코딩을 포함한 전체 변환 시간은 아니다. 작업의 코덱 정보를 각 음원 판정에 전달하고, 기기별 동영상 인코더 검사는 별도로 유지한다. 혼합 형식에서 기존과 선택 결과가 동일한지 확인한다.

<a name="d36"></a>

## D36 · P2 · 코드 · 전용 미리듣기 파일에는 출력 주파수 변환 뒤의 PCM 크기 제한이 없다

[파일 미리듣기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicSelectPreviewFilePlayer.h#L40)는 인코딩 입력과 디코딩 총량에 모두 최댓값을 전달한다. [원본 PCM](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L1385)은 [256MiB](../../../src/audio/DecodedAssetCache.h#L70)로 제한하지만 [출력 크기 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L1403)는 전달받은 총량과 비교한 뒤 [출력 전체를 한 번에 할당](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioMix.cpp#L259)한다. [준비 작업 예산](../../../src/audio/AudioPreparationBudget.h#L98)은 동시 실행만 조절한다. [채보 합성 미리듣기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PagedPreviewSource.cpp#L290)는 출력 크기도 제한한다.

예를 들어 긴 원본을 미리듣기로 잘못 지정하면 8kHz 단일 채널 1시간 PCM16은 원본 약 55MiB, 48kHz 변환 뒤 약 330MiB다. 두 버퍼가 동시에 필요한 순간에는 약 385MiB다. 실제 메모리를 할당하지 않고 프레임 수로 계산했다. 전용 파일에도 변환 후 한도를 적용하거나 스트리밍하고, 주파수 변경으로 재시도할 때도 최초와 같은 기준인지 검증한다.

<a name="d37"></a>

## D37 · P2 · 재현 · 0프레임 WAV가 재생 성공으로 처리되어 설정한 미리듣기로 넘어가지 않는다

[디코더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L203)는 0프레임이어도 성공을 반환한다. [버퍼 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L1449)에도 빈 출력 검사가 없으며 [재생 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L1504)는 믹서 명령이 큐에 들어가면 성공으로 처리한다. 이후 [믹서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioMix.cpp#L624)가 빈 소리를 버리지만 이미 [기본 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1887)과 [스킨 선곡](../../../src/music_select/MusicSelectPreviewAudioService.cpp#L162)의 대체 재생 조건은 지나갔다.

[av_decoder.cpp](probes/av_decoder.cpp)에서 libsndfile로 작성한 0프레임 WAV와 64프레임 WAV를 각각 재생했다. 둘 다 성공했으며 테스트 장치의 첫 샘플은 0과 14,398이었다. 전용 파일에 한 프레임도 없으면 재생 실패로 넘기고, 프레임은 있으나 모두 무음인 정상 파일은 별도로 취급한다. 두 화면에서 하이라이트·처음부터 재생 설정을 각각 확인한다.

<a name="d38"></a>

## D38 · P3 · 재현 · 읽기에는 성공한 손상 파일을 세 번 연속 디코딩한다

[SDL로 읽은 바이트의 디코딩 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L337)도 파일을 찾지 못한 경우와 같은 경로를 탄다. [다시 읽어 메모리에서 열고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L353) 또 실패하면 [파일 경로로 한 번 더 연다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L427). [av_decoder.cpp](probes/av_decoder.cpp)에서 임시 폴더의 잘못된 WAV 하나를 한 번 재생하자 [열기 실패 로그](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L81)가 3회 발생했다. 대체 탐색은 실제 탐색·읽기에 실패했거나 다른 후보를 찾았을 때로 제한한다. 동일 손상 파일의 시도 횟수와 앱 번들·사용자 폴더·보관 파일에만 있는 정상 파일의 성공을 함께 검증한다.

<a name="d39"></a>

## D39 · P2 · 코드 · 선곡을 바꿔 취소한 전용 미리듣기 파일까지 다시 끝까지 읽을 수 있다

[다음 곡 선택](../../../src/music_select/MusicSelectPreviewAudioService.cpp#L50)은 이전 요청의 취소 플래그를 세운다. [첫 파일 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L248)는 이 플래그를 받지 않고, 크기가 알려지면 한 번에 전체를 읽는다. 이후 디코딩에서 취소를 인지해도 [두 번째 파일 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L351)로 넘어가며 이때 전달하는 stop 토큰은 [서비스 종료용](../../../src/music_select/MusicSelectPreviewAudioService.cpp#L29)이다. 정상 파일에서도 발생하므로 D38의 손상 파일 처리만 고쳐서는 첫 읽기 지연이 남는다. [화면 전환 대기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2180)나 다음 곡 미리듣기가 밀린다. 요청별 취소를 읽기 루프에도 전파하고 대체 경로 진입 전 확인한다. 읽기 구간마다 대기할 수 있는 합성 파일로 취소 후 추가 읽기 양을 확인한다.

<a name="d40"></a>

## D40 · P3 · 코드 · 네이티브 음악을 연속 재생할 때 약 93ms마다 같은 임시 WAV를 다시 연다

[iOS 공급 스레드](../../../src/audio/IOSMusicStream.mm#L92)와 [Android 공급 스레드](../../../android/app/src/main/java/com/snurhythm/asobmashow/NativePcmMusicPlayer.java#L114)는 한 번에 최대 4,096프레임을 요청한다. 준비된 PCM을 돌려주는 [공통 코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/ProgressiveMusicSource.cpp#L942)는 매번 경로를 복사하고 새 파일 스트림을 열어 절대 위치로 이동한 후 닫는다. [44.1kHz](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/ProgressiveMusicSource.h#L15)에서 3분을 처음부터 들으면 읽기에 성공하는 호출만 최소 1,938회다. [Android JNI](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1141)는 매번 임시 벡터도 할당한다. 이는 파일 열기 횟수이며 물리 디스크 읽기 횟수를 뜻하지 않는다. 소스별 위치 지정 읽기 핸들과 공급 스레드별 버퍼를 재사용하고, 작성자가 아직 공개하지 않은 구간은 기존처럼 읽지 않도록 한다. 연속 재생·동시 탐색·취소·파일 정리에서 핸들 수와 결과 샘플을 비교한다.

<a name="d41"></a>

## D41 · P3 · 코드 · 정지 화면의 마지막 영상 프레임이 확정된 뒤에도 연속 렌더링을 요청한다

[기본 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L9181)은 소리가 끝나도 [현재 ID가 비디오 플레이어에 연결되어 있으면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L1851) 계속 그린다. [Music Player](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L672)는 정지 중인 전체 화면에 정적 이미지 하나만 있어도 계속 그린다. 비동기 탐색 직후 한 장이 늦게 나오는 경우를 위한 [기존 계약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/scene_presentation_activity_fixture.cpp#L148)이다. 현재는 새 프레임이 더 생기지 않을 때도 같은 비용을 치른다. 디코딩 완료 신호와 아직 표시하지 않은 프레임 여부를 추가해, 정지 시 마지막 장을 올린 뒤에만 유휴 상태로 돌아간다. 지연된 첫 장·마지막 장·되감기는 그대로 표시되면서 화면이 바뀌지 않는 10초 동안 추가 제출 횟수가 줄어드는지 확인한다.

## 재현 방법과 범위

저장소 루트에서 [공용 실행기](probes/run.py)를 쓰면 기존 macOS Ninja 빌드의 컴파일 옵션과 링크 대상을 사용해 임시 폴더에서 다음 관측을 반복할 수 있다. 조사 때는 같은 방식의 개별 실행 명령으로 검증했다. 관측 코드는 현재 동작을 출력한다. 문제를 수정하면 일부 출력은 달라지는 것이 정상이다.

```sh
python3 docs/reviews/2027-01-01-project-wide/probes/run.py av_queue av_music av_preview av_decoder av_video av_codecs
```

- [큐](probes/av_queue.cpp)·[목록과 무작위 분기](probes/av_music.cpp)·[디코더](probes/av_decoder.cpp)·[코덱 판정](probes/av_codecs.cpp)은 main의 진입점을 바꾼다. 각 실행마다 새 빈 폴더가 필요하다. 임시 DB에는 테스트가 생성한 경로만 쓴다.
- [음량](probes/av_preview.cpp)은 audio_wrapper_lifecycle_tests, [영상](probes/av_video.cpp)은 visual_catch_up_tests의 기존 테스트 드라이버를 포함해 진입점을 교체한다. 영상 입력은 `python3 tests/skin_movie_clock_tests.py --prepare-only "$tmp"`로 만든 `timestamp-coded.mkv`를 같은 폴더의 `marker.mp4`로 복사한 것이다. 작업 폴더의 shaders를 저장소의 shaders로 연결하고 해당 MP4의 절대 경로를 첫 번째 인자로 준다. 회전 사례는 별도 무음 파일을 실행 중 생성한다.
- 탐색 중 디코더가 다음 묶음을 준비할 때까지 새 업로드가 없는 갱신이 끼어들 수 있다. D08의 관측 대상은 이동 중간 프레임의 업로드와 탐색 횟수다. D26·D27은 난수에 따라 수치와 순서가 달라진다.
- 실제 프로필, 음원, 모바일 장치, 외부 서비스는 사용하지 않았다. 모바일 재생·비동기 경합은 소스 경로를 점검했다. 기기별 출력 지연·메모리·전력은 측정하지 않았다.

## 제외한 후보와 추가 확인이 필요한 항목

- 여러 BGA 이벤트를 따라잡을 때 마지막 ID만 남기는 방안은 [실패한 탐색의 순서 보존 규칙](../../superpowers/specs/2026-09-09-visual-catch-up-performance-design.md#L23)과 충돌한다. D08은 이벤트가 없는 동일 클립 안의 명시적 이동으로 범위를 한정했다. [다시 켜기 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/jukebox_restore_tests.cpp#L466)는 0으로 되감은 뒤 진행해 D09의 단조 증가 조건과 다르다.
- [BMSON 원본 해제 후 재디코딩](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/paged_preview_source_tests.cpp#L1621)은 현재의 메모리 절약 정책이다. 같은 경로의 원본과 슬라이스를 동시에 직접 재생하는 가정은 실제 파서의 [숨김·지뢰](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/bms_parser.cpp#L652)와 미리듣기의 [재생 대상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/PagedPreviewSource.cpp#L821)이 달라 일반 입력에서 확정하지 못했다.
- [무손실 FLAC이 WAV보다 커지는 경우](../../storage-management.md#L59)와 [이미 존재하는 같은 이름의 다른 인코딩을 원음 비교 없이 사용하는 경우](../../storage-management.md#L80)는 문서화한 동작이다. [하이라이트 탐색의 미확인 길이 제한](../../features/library-and-chart-scanning.md#L196)도 동일하다.
- [영상 재생기 자체의 pause](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/VideoPlayer.cpp#L727)와 이후 play의 시간 계산은 의심되지만 이 조합을 호출하는 제품 경로를 확인하지 못했다.
