# 앱 시작·종료, 화면 전환과 작업 예약

<a name="e01"></a>

## E01 · P2 · 재현 · 알림으로 연 Kombo를 닫으면 스킨 선곡에서 계속 다시 열린다

모바일에서 활성 사용자와 같은 [알림 탭](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/notifications/ReminderCoordinator.h#L21)이 들어오면 [스킨 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3427)은 프로필 이름을 비우고 다음 프레임에 `openKombo(); return false;`를 실행한다. [지연 실행기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/Scene.h#L118)는 반환값이 거짓이면 항목을 지우기 전에 종료한다. [일반 진입과 같은 화면 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4620)은 선곡을 보존하고, [뒤로 가기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/KomboScene.cpp#L973)는 [초기화 없이 복귀](../../../src/scene/SceneManager.cpp#L141)한다. 따라서 [다시 입력 가능한 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4103)이 되면 아직 남은 요청이 다시 Kombo를 연다. 새 알림이 없어도 반복되며 같은 큐의 후속 요청도 막힌다.

[life_scenes.cpp](probes/life_scenes.cpp)에서 기존 가상 UI 테스트에 실제 장면 관리 코드를 연결하고 같은 반환값의 전환 콜백을 한 번 넣었다. 복귀 후 열기 횟수는 거짓일 때 2, 참일 때 1이었다. 실기기 알림 전송은 하지 않았다. 보존되는 선곡의 일회성 작업은 [목표 화면처럼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3712) 실행 후 소비한다. 알림 한 건으로 열고 뒤로 가기·과제 플레이·목표 보기를 각각 선택한 뒤 두 프레임 이상 지나도 추가로 열리지 않는지 검사한다. 도구 모음에서 직접 여는 경우와 다른 사용자의 알림은 구분한다.

<a name="e02"></a>

## E02 · P2 · 측정 · 데스크톱에서 화면 설정을 열지 않아도 매 프레임 SDL 메인 스레드를 기다린다

[장면 업데이트 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1246) 매번 호출하는 [표시 설정 타이머](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/DisplaySettingsManager.cpp#L392)가 미리보기 유무를 보기 전에 [일반 창의 위치·크기를 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L301)한다. [SDL 어댑터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L101)가 [동기 호출](../../../src/platform/IOSApplicationRuntime.h#L80)을 걸어 [다음 SDL 이벤트 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/SDLApplicationRuntime.cpp#L145)를 기다린다. [N28](native.md#n28)의 메인 스레드 자체 조회와 별개로, 렌더링 스레드도 기다린다. 연주 중이나 그리기를 건너뛴 프레임에도 발생한다.

[life_events.cpp](probes/life_events.cpp)에서 SDL dummy 드라이버로 숨긴 800×600 창을 만들고 실제 앱 스레드에서 미리보기 없이 `tick` 100회를 연속 호출했다. 세 차례에 273.2/276.8/208.6ms, 그동안 창 스냅샷 세대는 100/102/101회 늘었다. 같은 창에서 모바일 고정 모드로 호출하자 모두 약 0.002ms, 세대 변화 0회였다. 대기 직후 다시 호출한 값이며 실제 게임 프레임마다 이만큼 더 걸린다는 뜻은 아니다. 창 이동·크기·최대화 이벤트 시 일반 창 상태를 발행하고 마지막 유효한 복원 좌표를 캐시한다. 미리보기 취소가 최대화 전 위치까지 복원되는지, 창이 그대로일 때 동기 호출이 사라지는지 검사한다.

<a name="e03"></a>

## E03 · P3 · 측정 · 백그라운드 이벤트 대기 시간을 1초로 설정해도 상한이 16ms로 잘린다

[앱의 기본 대기 시간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1064)은 1,000ms이고 [연주가 계속될 때만](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1531) 16ms로 줄인다. 하지만 [SDL](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/SDLApplicationRuntime.cpp#L235)과 [iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/IOSApplicationRuntime.mm#L205) 모두 대기 상한을 16ms로 다시 자른다. 입력 누락 시의 지연을 줄이기 위한 조치지만, 대기 후에는 이벤트 확인뿐 아니라 [작업 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1123)와 [입력 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1731)도 반복한다.

[life_events.cpp](probes/life_events.cpp)의 SDL 가상 창에서 `waitApplicationEvent(1000)` 10회가 모두 이벤트 없이 반환됐고 총 223.5/193.4/200.6ms였다. 운영체제의 앱 정지나 실제 배터리 사용량은 측정하지 않았다. 큐 세대와 대기 조건을 연동해 깨우기를 놓치지 않게 하고, 실제로 예약된 작업의 기한까지 기다린다. 연주 중 16ms 진행, 종료·복귀 즉시 깨우기와 무입력 메뉴의 작업 횟수를 함께 확인한다.

<a name="e04"></a>

## E04 · P2 · 재현 · 이벤트 큐를 복구해도 포커스 회복이 빠지면 메뉴 탐색이 계속 꺼져 있다

[큐의 복구 슬롯](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/ApplicationEventQueue.cpp#L149)은 창 포커스와 앱 활성화 상태를 하나로 합친다. [life_events.cpp](probes/life_events.cpp)에서 창 포커스 상실을 먼저 전달한 다음 키 해제 256개, 포커스 회복, 앱 활성화 완료를 순서대로 넣자 `overflow=1 gained=0 foreground=1`이었다. 앱은 복귀하지만 [장면 탐색기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SceneNavigation.cpp#L64)는 창의 포커스 이벤트만으로 `windowFocused_`를 변경한다. [복구 시 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1621)는 [누른 상태만 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SceneNavigation.cpp#L60)한다. 다음 포커스 회복 이벤트가 올 때까지 [키·컨트롤러 메뉴 탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SceneNavigation.cpp#L23)이 막히며 화면을 바꿔도 같은 탐색기를 쓴다.

창 포커스와 앱 상태를 독립적으로 보존하거나 복구 때 최신 창 상태를 발행한다. 위 순서와 포커스가 실제로 돌아오지 않은 대조군에서 Tab 탐색이 올바르게 허용·차단되는지 확인한다. 큐까지만 실행했고 장면 탐색의 영향은 코드로 추적했다.

<a name="e05"></a>

## E05 · P2 · 재현 · SDL 창 표시 이벤트가 앱 중단이나 종료 뒤에도 화면 제출을 다시 허용한다

[SDL 이벤트 감시기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/SDLApplicationRuntime.cpp#L77)는 중단·종료 여부를 별도로 보관하면서도 [창의 포커스 회복·표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputLifecycle.h#L18)가 오면 즉시 `active=true`로 바꾼다. [화면 제출 가능 여부](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/SDLApplicationRuntime.cpp#L250)는 중단·종료 플래그를 확인하지 않는다. [시작 시 복구 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2170)이 이 판정을 이용하고 [일반 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1466)도 창 이벤트만으로 앱 복귀를 알린다.

[life_events.cpp](probes/life_events.cpp)에서 실제 SDL 감시기로 백그라운드 진입 완료 → 포커스 회복, 종료 → 창 표시를 각각 넣었다. 두 번 모두 `active=1 canPresent=1`이지만 [같은 상태를 읽은 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/SDLApplicationRuntime.cpp#L213)의 취소 요청은 참이었다. 앱 활성화 완료를 거친 대조군만 취소 요청이 거짓이었다. 표면이 사용 가능하다는 조건의 합성 이벤트 순서이며 기기에서 제출 실패까지 관측하지 않았다. 중단과 종료를 독립된 차단 조건으로 적용하고 창 표시만으로 풀리지 않는지 확인한다.

<a name="e06"></a>

## E06 · P3 · 재현 · 데스크톱·Android에서 한 프레임에 처리할 이벤트 수에 상한이 없다

[앱의 입력 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1552)는 iOS에서만 프레임 시작 시 대기 중이던 수를 [고정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/ApplicationEventQueue.cpp#L245)한다. [공통 SDL 소비자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/SDLApplicationRuntime.cpp#L227)는 배치 제한 없이 읽는다. [데스크톱의 프레임 간 입력 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2067)도 내부 반복을 빠져나와야 마감 시각을 검사한다.

[life_events.cpp](probes/life_events.cpp)에서 실제 큐에 첫 이벤트를 넣고 하나를 꺼낼 때마다 하나를 보충하는 순서를 1만 개까지 구성했다. 큐 크기는 항상 1 이하여서 과부하 복구가 개입하지 않았다. 배치가 없는 한 번의 처리에서 1만 개, 배치를 고정하면 1개가 나왔다. 연속 유입 시 장면 갱신과 화면 출력이 늦어질 수 있다. 각 처리 구간에 독립적인 배치 제한을 적용하고 새로 온 입력의 순서, 종료·복구 이벤트 전달과 프레임 갱신 횟수를 확인한다.

<a name="e07"></a>

## E07 · P2 · 재현 · 최대화 상태에서 VSync나 안티앨리어싱만 바꿔도 창이 작아지고 이동한다

[일반 창 크기를 기억하는 캡처](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L385)는 1280×720 창을 최대화한 경우에도 1280×720을 설정값으로 돌려준다. 그런데 [실제 변경 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L611)은 이 크기를 현재 최대화된 창과 비교한다. 그 결과 [최대화를 풀고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L441) [창 크기와 위치를 다시 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L452)한다. [설정 UI](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L185)와 일반 창의 크기가 같아도 발생한다.

[life_display.cpp](probes/life_display.cpp)에서 [기존 가상 SDL 어댑터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/sdl_display_backend_tests.cpp#L30)로 1920×1080 최대화 상태를 만들고 VSync 켜기, MSAA 4배를 각각 따로 미리 보고 확정했다. 두 번 모두 성공했지만 최대화가 풀리고 1280×720이 됐으며 크기·위치 변경이 각 1회였다. 렌더러만 바꾸는 요청은 저장된 일반 창 크기로 비교하고 최대화 상태에 맞게 검증한다. 확정과 취소 뒤의 최대화 상태 및 나중에 최대화를 풀었을 때 원래 좌표를 확인한다.

<a name="e08"></a>

## E08 · P2 · 재현 · 실행 중 연결한 모니터가 선택기에 없고 분리한 모니터는 계속 남는다

[시작 시 한 번 만든 표시 관리자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1034)는 [생성 때의 모니터 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/DisplaySettingsManager.cpp#L43)을 저장해 [설정 UI](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneAudioVideo.cpp#L549)와 [선택 유효성 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/DisplaySettingsManager.cpp#L179)에 계속 쓴다. [SDL의 실제 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L310)은 달라져도 `tick`은 창 위치만 관찰한다.

[life_display.cpp](probes/life_display.cpp)에서 실행 중 두 번째 모니터를 추가하면 백엔드 2개, 관리자 1개였고 2560×1440 선택은 지원 불가였다. 반대로 제거하면 백엔드 1개, 관리자 2개였고 해당 선택은 적용 시도 후 복원됐다. 장치 추가·제거·순서 변경 시 목록과 현재 선택을 함께 갱신한다. 미리보기 중 대상 장치가 사라져도 바뀐 인덱스를 다른 장치로 오인하지 않는지 검사한다.

<a name="e09"></a>

## E09 · P2 · 코드 · 창의 픽셀 크기가 유지되면 디스플레이 배율 변경이 메뉴와 마우스에 반영되지 않는다

[SDL이 보내는 배율 변경 이벤트](../../../SDL/src/video/SDL_video.c#L1910)는 [크기 갱신 대상](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1493)에 없다. 논리 크기 변경까지 오더라도 [출력 픽셀이 같으면 조기 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1303)해 [입력 배율과 UI 크기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1320)를 그대로 둔다. 예를 들어 1280×720 픽셀 창에서 표시 배율만 1→2로 바뀌면 짧은 쪽은 720→360포인트이므로 [작은 메뉴 기준](../../../src/rendering/ResponsiveUi.h#L14)을 통과하지만 캔버스가 바뀌지 않는다. 논리 창 너비도 1280→640이 되면 [마우스 좌표 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1358)은 중앙 320을 출력 640 대신 320으로 계산한다.

렌더 타깃을 다시 만들 필요와 논리 크기·입력 비율·표시 배율을 갱신할 필요를 분리한다. 같은 출력 픽셀에서 배율만 바뀌는 경우와 논리 크기도 바뀌는 경우를 나누어 캔버스 폭과 중앙 클릭 위치를 확인한다.

<a name="e10"></a>

## E10 · P2 · 재현 · 스킨 선곡에서 같은 경로의 채보를 교체해도 이전에 준비한 채보와 음원을 쓸 수 있다

[라이브러리 변경 감지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3412) 후 [선택을 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L735)할 때 [사전 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2158)가 경로만 비교한다. 기존 작업이 아직 끝나지 않았어도 [대기·실행 중 요청 중복 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartPreloadWorker.cpp#L16)와 [로드 결과 게시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L496)가 같은 기준을 쓴다. 화면이 이미 새 해시를 읽었어도 [시작 시 캐시 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2338)를 통과한 이전 채보가 [플레이에 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2520)된다. 기본 선곡의 선택 레코드가 낡는 [C20](catalog.md#c20)과 다른 경로다.

[life_preload.cpp](probes/life_preload.cpp)에서 해시 a → b 순서로 실제 작업자에 요청했다. 처음 요청이 대기 중일 때와 처리 중일 때를 각각 고정했다. 두 경우 모두 파일명이 같으면 a만, 다르면 b만 처리 완료됐다. 작업자에는 합성 콜백을 연결했고 실제 파일 교체 후 연주까지 실행하지 않았다. 요청·게시·사용 세 지점에서 유효한 해시와 라이브러리 변경 번호를 확인하고 사용 중인 음원도 함께 무효화한다. 해시를 모르는 구형 채보와 같은 경로에서 음원만 바뀐 경우도 검사한다.

<a name="e11"></a>

## E11 · P3 · 측정 · 스킨에서 곡을 고르자마자 시작해도 스크롤 중복 방지 대기 시간이 그대로 남는다

[선택 이동](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L853) 때 [기본 지연 100ms](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartPreloadWorker.h#L37)로 요청을 넣는다. 그 직후 [시작 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2529)을 누르면 대기 중인 요청도 이미 시작한 로드와 똑같이 취급해 [프레임마다 완료만 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2281)한다. 작업자에 이미 있는 [대기 해제 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartPreloadWorker.cpp#L19)는 호출하지 않는다.

[life_preload.cpp](probes/life_preload.cpp)에서 최초 요청 직후 `isRequesting`만 확인하면 첫 콜백까지 104.9ms, 같은 항목에 `request(record, true)`를 호출하면 4.2ms였다. 파싱과 파일 읽기를 제외한 한 차례 관측이다. 시작이 확인된 경우에만 대기 기한을 앞당기고, 처리 중인 작업은 한 번만 실행되는지와 스크롤만 할 때의 지연이 유지되는지 확인한다.

<a name="e12"></a>

## E12 · P3 · 코드 · 곡에서 폴더로 이동해도 떠난 곡의 사전 로드와 캐시 보관이 계속된다

[스킨 선곡의 이동 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L836)는 새 항목이 폴더·코스·빈 행·미설치 곡이면 [이전 사전 로드를 취소하거나 지우기 전에 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2150)한다. [음악만 기본 BGM으로 바꾸면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L866) 직전 곡의 작업자는 아직 [파싱·오디오·영상 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L475)를 마치고 기존 경로가 맞아 [디코딩 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L501)까지 게시할 수 있다. 첫 곡을 지나 100ms 이내에 폴더로 이동한 경우에도 비싼 작업이 뒤늦게 시작된다. 다른 유효한 곡이나 장면으로 전환하면 정리되므로 무제한 누적은 아니다.

재생 가능한 단일 곡을 벗어나면 이전 요청을 비동기로 취소하고 게시 키를 지운다. 마지막 곡의 재방문을 위한 캐시가 필요하면 완료된 리소스만 예산 안에서 유지한다. 폴더에서 대기했을 때 파싱·음원 로드 호출 수와 살아 있는 캐시 용량을 확인한다.

<a name="e13"></a>

## E13 · P2 · 재현 · iOS에서 앱이 활성화되기 전에 선곡과 연주 장면에 복귀를 알린다

백그라운드 진입 후 `WILL_ENTER_FOREGROUND`와 `DID_ENTER_FOREGROUND`를 서로 다른 이벤트 묶음에서 받는다. [iOS 상태기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/IOSApplicationLifecycle.h#L56)는 후자에서 활성화되지만 [공통 분류기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputLifecycle.h#L17)는 전자와 포커스 회복도 복귀로 분류한다. [앱 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1466)가 이때 [장면에 복귀를 알리고 영상 위치를 재설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1103)한다. [선곡은 다시 곡을 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1119)하고 [진행 중인 연주는 입력 허용 조건을 다시 평가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4592)한다. 이후 [활성 상태 대조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1619)에서 다시 정지하고, 실제 복귀 때 같은 동작을 반복한다.

[life_events.cpp](probes/life_events.cpp)에서 두 판정 함수를 실행했다. `WILL_ENTER_FOREGROUND`와 이어지는 `WINDOW_FOCUS_GAINED`의 (복귀 이벤트, 활성) 값은 각각 (1, 0), 마지막 `DID_ENTER_FOREGROUND`는 (1, 1)이었다. iOS 기기에서 실제 입력 수신은 확인하지 않았다. iOS 복귀 통지는 활성 상태를 확인한 뒤 한 번만 전달하고, 각각 분리한 이벤트와 한 프레임에 모은 이벤트 모두에서 미리듣기 요청 및 취소 횟수를 검사한다.

<a name="e14"></a>

## E14 · P2 · 코드 · iOS에서 시작 복구 중 화면을 돌리면 이전 방향과 출력 크기로 첫 장면이 시작될 수 있다

iOS에서 [출력 크기 결정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L682) 후 저장소를 복구하는 동안 기기를 회전한다. [복구 중 이벤트 처리와 종료 직전의 마지막 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2256)가 창 크기 변경까지 꺼내 버린다. [네이티브 진행 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2286)은 게임 해상도를 갱신하지 않는다. [초기 방향](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L841)과 [첫 장면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L883)은 이전 크기에서 시작한다. [시작 시 표시 설정 적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1022)도 [렌더러 플래그가 같으면 동기화를 건너뛴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L627). [미처리 크기 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L959)은 없는 상태라 새 크기·복귀 이벤트가 생기기 전까지 잘못된 캔버스와 방향이 유지된다. E09와 달리 출력 픽셀 크기 자체가 이미 바뀐 경우다.

복구가 끝날 때 마지막 창 상태로 한 번 재조정하거나 크기 변경 요청을 첫 활성 프레임으로 넘긴다. 진행 화면에서 한 번만 세로에서 가로로 바꾼 다음 별도 이벤트 없이 첫 장면의 방향·출력·입력 비율이 일치하는지 확인한다. 종료 직전 마지막 이벤트 처리에서만 회전이 잡히는 경우도 포함한다.

<a name="e15"></a>

## E15 · P3 · 재현 · 저장 작업이 중단됐는지 검사하기도 전에 복구 화면을 요청한다

[정상 시작 경로](../../../src/ApplicationStartup.cpp#L67)도 항상 [복구 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2330)을 호출한다. 데스크톱·Android의 [진행 표시 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageRecoveryPresentation.h#L23)는 복구 작업자를 만들기 전에 첫 화면을 동기 호출한다. 창이 표시 가능하면 [글꼴과 제목·상세·스피너를 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2205)하고 아직 폴더만 확인하는 중에도 “Recovering interrupted storage operation”을 띄운다. 복구할 것이 없는 실행에서도 이전 종료가 비정상이었던 것처럼 보일 수 있고 첫 화면 비용이 실제 검사 시작을 늦춘다.

[life_events.cpp](probes/life_events.cpp)에서 알림을 전혀 보내지 않고 바로 성공하는 복구 함수를 연결했다. 한 번의 실행에서 초기 확인 화면 콜백이 두 번, 모두 작업 함수 진입 전에 불렸다. 스케줄에 따라 횟수는 달라지지만 첫 호출은 항상 작업자 생성 전이다. 실제 진행 화면까지 렌더링하지 않았다. 검사를 먼저 시작하고 일정 시간 이상 걸리면 중립적인 확인 문구를 표시한다. 중단된 작업이 확인된 경우만 복구로 표시하고, 짧은 정상 시작·긴 검사·실제 복구의 첫 제목과 작업 시작 순서를 검사한다.

<a name="e16"></a>

## E16 · P2 · 코드 · iPad의 확대 모드에서 안티앨리어싱을 바꾸면 패널 해상도 보정이 풀린다

[기존 iPad 확대 모드 테스트](../../../tests/ios_drawable_size_tests.cpp#L19)의 논리 크기 970×1,408에서 SDL은 1,940×2,816, 패널은 1,668×2,420이다. [초기 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L682)과 [창 크기 변경](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1292)은 [패널에 맞춘 출력](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L290)을 쓴다. 같은 창에서 MSAA를 바꿔 [렌더러 재설정이 필요](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L627)해지면 [표시 설정 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L991)은 [SDL 픽셀 크기만 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L240)한다. 따라서 같은 모드에서 [UI 비율·bgfx·후처리 타깃](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L998)에 더 큰 해상도가 들어간다. 설정 취소로 다시 재설정해도 경로는 같다. 실제 기기에서의 프레임 비용은 측정하지 않았다.

표시 설정에도 창 크기 변경과 같은 iOS 출력 선택 함수를 쓴다. 위 치수로 MSAA 변경·취소 직후 모두 1,668×2,420을 유지하는지 확인하고, 분할 화면에서는 패널 크기를 강제하지 않는지도 검사한다.

<a name="e17"></a>

## E17 · P2 · 재현 · 연습을 빠르게 두 번 시작하면 닫을 수 없는 연주 장면이 남아 저장 공간 관리를 막는다

차트 뷰어에서 첫 전환 전에 [연습·자동 연주](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L2748)를 연달아 누른다. [시작 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4615)는 대기 중임을 표시하거나 중복 요청을 거르지 않고, [다음 프레임 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4660)을 두 개 등록한다. 첫 작업은 [뷰어를 보존한 채 새 연주 장면을 열고 참을 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4766)한다. [현재 큐](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/Scene.h#L118)는 보존된 장면에서 계속 실행되므로 두 번째 작업은 [첫 연주를 배경에 보존](../../../src/scene/SceneManager.cpp#L106)한다. 둘 다 [복귀 대상으로 뷰어를 지정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4752)했으므로 [연습 종료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6578) 후 첫 연주는 접근할 수 없게 된다. [유지 중인 모든 장면을 검사](../../../src/scene/SceneManager.cpp#L232)할 때 [연주 장면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.h#L97)은 [정비를 거절](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/Scene.h#L32)하므로 [저장 공간 관리 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageApplicationIntegration.cpp#L275)도 실행되지 않는다.

[life_scenes.cpp](probes/life_scenes.cpp)는 기존 [가상 UI 생성기](../../../tests/scene_language_lifecycle_extract.py#L23)로 실제 장면 관리 구현을 포함하고, 뷰어의 전환 콜백과 연주 장면의 작업 중지 조건을 모사했다. 한 번 시작하고 복귀하면 남은 장면 0개·정비 허용, 두 번이면 1개·정비 거절이었다. 두 번째 작업을 듣기로 바꾸면 뷰어가 이미 배경일 때 호출됐다. 실제 [듣기 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4534)은 이때도 [공유 주크박스를 멈추고 다시 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4546)할 수 있다. 음향과 실제 플레이는 실행하지 않았다.

시작을 예약할 때 경합하는 버튼을 잠그고, 전환을 마치면 이전 장면의 같은 묶음에 남은 재생·전환 요청을 폐기한다. 오류 때는 잠금을 해제한다. 같은 방식으로 [Kombo의 요약 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/KomboScene.cpp#L957)와 [설정의 저장 공간 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneStorage.cpp#L17)도 연속 입력 후 보존 장면이 원래 개수로 돌아오는지 확인한다.

<a name="e18"></a>

## E18 · P2 · 코드 · PC에서 프레임 대기 중 창을 닫아도 예약한 연습 로드와 장면 전환을 실행한다

연습 시작을 예약하고 그 작업이 실행될 프레임의 [마지막 대기 구간](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2064)에 창을 닫거나 포커스를 잃는다. 프레임 앞에서는 [종료·백그라운드 상태를 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1721)하지만 대기 중 [종료 플래그](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1452) 또는 [배경 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1462)가 바뀌면 루프만 빠져나와 곧바로 [지연 작업을 실행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2088)한다. [연습 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4664)은 저장소 정비만 검사하고 동기 파싱과 [음원 로드·새 장면 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartViewerScene.cpp#L4699)를 수행한다. 종료가 늦어지거나, 포커스 상실을 이미 이전 장면에만 알린 상태에서 새 장면이 시작된다.

대기 이후에도 종료·배경 조건을 다시 확인한다. 종료할 때는 시작 작업을 폐기하고 일반 백그라운드 상태에서는 앞쪽 검사와 같은 정책을 적용한다. 낮은 프레임 상한에서 대기 중 종료와 포커스 상실을 각각 넣어 파싱 시작 횟수, 새 장면 생성 여부와 복귀 후 실행 횟수를 확인한다.

<a name="e19"></a>

## E19 · P2 · 재현 · 사전 로드가 두 검사 사이에 끝나면 준비된 곡을 놓친다

미리듣기가 [캐시를 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2112)한 직후 작업자가 [결과를 게시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L496)하고 [진행 중인 경로를 지운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartPreloadWorker.cpp#L159). [두 번째 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2134)가 작업이 끝났다는 이유로 실패를 반환해 [기본 음악으로 돌아간다](../../../src/music_select/MusicSelectPreviewAudioService.cpp#L170). 같은 요청은 [중복으로 처리](../../../src/music_select/MusicSelectPreviewAudioService.cpp#L48)된다. 시작 버튼도 [캐시 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2491)와 [작업 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2529)가 분리돼 있어 같은 순서이면 준비된 결과를 [정리한 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2179) 다시 [파싱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2558)하고 [음원을 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2594)한다.

[life_preload.cpp](probes/life_preload.cpp)에서 실제 작업자의 콜백을 두 검사 사이에 완료시켰다. 합성 캐시의 첫 확인은 0, `isRequesting`은 0, 직후 캐시 확인은 1이었다. 재생 장치와 파일은 사용하지 않았다. 진행 상태와 캐시를 같은 요청 번호로 함께 읽거나 로드가 끝났다고 판단한 경우 한 번 더 결과를 확인한다. 같은 순서에서 대체 음악 재생 0회, 파싱 1회인지 확인한다.

<a name="e20"></a>

## E20 · P3 · 재현 · 시작 대기 중 매 프레임 선택한 곡의 메타데이터를 다시 복사한다

[스킨 선곡 업데이트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3461)마다 [대기 레코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.h#L317)를 [상수 지역 변수로 이동한 뒤 원본을 비운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2270). 아직 작업 중이면 [대기 슬롯에 복사해 되돌린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2283). 해시와 경로 외에 [난이도 표·URL·원본 해시 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.h#L119)도 복사 대상이다. 대용량 곡이 준비될 때까지 같은 문자열을 계속 할당하고 해제한다.

[life_preload.cpp](probes/life_preload.cpp)에서 실제 `ChartMetaRecord`에 64자 해시를 넣고 이 이동·복사 순서를 120회 반복했다. 이 빌드의 객체 크기는 752바이트였고 120회 모두 이동한 레코드와 새 슬롯이 해시 저장소를 따로 가졌다. 이 크기는 동적 할당량이나 시간 측정값은 아니다. 대기 중에는 원본을 참조하고 성공·실패가 정해졌을 때 한 번만 꺼낸다. 대기 프레임 수가 늘어도 메타데이터 복사 횟수가 고정되는지 확인한다.

<a name="e21"></a>

## E21 · P2 · 코드 · 시작 대기 중 라이브러리가 갱신되면 로드 실패 후 곡 대신 폴더를 다시 시작하려 한다

스킨 선곡에서 일반 폴더 안의 곡을 선택하고 [기본 로딩 화면과 음악 억제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2470)가 켜진 뒤 사전 로드를 기다린다. 이때 다른 폴더 스캔이 완료되거나 날짜가 바뀌면 [기본 로딩 화면에서는 통과하는 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3462) 뒤 [라이브러리 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3533)이 실행된다. [새 루트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L730)에는 [아직 자식이 없는 폴더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L326)가 있어 [열린 경로가 잘린다](../../../src/music_select/MusicSelectBarManager.cpp#L744). [폴더 선택 후 비동기 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1596)을 요청하지만 [시작 중에는 결과 적용을 건너뛴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3556).

이후 [사전 파싱이나 로드가 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L476)하면 [대기 중이던 곡을 버리고 현재 행으로 다시 진입](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2286)한다. 선택된 폴더에는 [채보가 없어 즉시 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2447)한다. 시작 플래그만 꺼지고 [실패 시 로딩 화면 닫기와 배경음 복구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2402)가 생략된다.

재시도는 최초 요청의 곡과 설정을 사용하거나, 선택이 바뀌었다면 공통 취소 경로로 정리한다. 일반 폴더를 비동기로 복구하는 동안 로드 실패를 주입해 다른 행의 실행이 없고 로딩 화면이 닫히며 배경음이 재개되는지 확인한다.

<a name="e22"></a>

## E22 · P2 · 코드 · 예외로 앱 루프를 빠져나가면 bgfx 종료 뒤 정적 소멸자가 그래픽 자원을 해제한다

[전역 후처리 파이프라인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L136)이 [블러 패스를 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L903)하고 [직접 소유하는 유니폼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/BlurPass.cpp#L32)을 만든 뒤 예외가 앱 루프 밖으로 전파되는 경우다. 예를 들어 [표시 상태 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1023)가 [SDL 메인 스레드 호출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L101)에 [실패하면 예외가 발생](../../../src/platform/IOSApplicationRuntime.h#L80)한다. 이때 [정상 종료 시 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2107)는 실행되지 않고 [바깥 범위의 정리 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L448)은 bgfx를 종료한다. [앱 실행기](../../../src/platform/ApplicationThreadHost.h#L28)는 예외를 기록하고 반환한다.

이후 [정적 소멸자](../../../src/rendering/PostProcessPipeline.cpp#L6)가 [남은 패스](../../../src/rendering/PostProcessPipeline.cpp#L30)의 [유니폼 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/BlurPass.cpp#L129)를 호출한다. 저장소의 bgfx는 [종료 중 컨텍스트를 비우고](../../../bgfx/bgfx/src/bgfx.cpp#L2582) [해제 시 그 포인터를 바로 사용](../../../bgfx/bgfx/src/bgfx.cpp#L6082)한다. 원래 오류에 이어 종료 시 잘못된 메모리 접근이 생길 수 있다. 실제 비정상 종료를 유발하지는 않았다.

후처리를 초기화할 때 범위 종료 정리를 등록하고 블러 패스 포인터도 함께 비운다. 패스 추가 직후 및 렌더링 중 예외를 주입해 자원 해제가 모두 bgfx 종료 전에 한 번씩만 일어나는지 확인한다.

<a name="e23"></a>

## E23 · P1 · 재현 · Android에서 Vulkan 창을 만들 수 없으면 OpenGL ES 대체 경로까지 가지 못한다

[Android 매니페스트](../../../android/app/src/main/AndroidManifest.xml#L4)는 Vulkan을 선택 사항으로 두고 [실행 지침](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/README.md#L53)은 OpenGL ES 대체를 명시한다. [실제 렌더러 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L411)은 API 33 이상 에뮬레이터에서 Vulkan을 건너뛰기도 한다. 그러나 그보다 먼저 [SDL 창에 Vulkan을 무조건 요구하고 생성 실패 시 종료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L611)한다. [SDL 창 생성](../../../SDL/src/video/SDL_video.c#L2514)은 지원 여부와 로더를 검사한다. Android에서는 [라이브러리 로드 실패](../../../SDL/src/video/android/SDL_androidvulkan.c#L55) 또는 [필수 표면 확장 누락](../../../SDL/src/video/android/SDL_androidvulkan.c#L90)도 거절한다. Vulkan **렌더러** 초기화만 실패하는 경우에는 기존 대체 처리가 여전히 가능하다.

[life_events.cpp](probes/life_events.cpp)에서 Vulkan을 지원하지 않는 SDL dummy 드라이버와 Android와 동일한 창 플래그를 사용했다. `SDL_WINDOW_VULKAN`이 있으면 생성 실패, 이 플래그만 빼면 성공했다. SDL의 진입 조건을 재현했으며 Android 기기의 로더·OpenGL ES 출력은 실행하지 않았다. Vulkan을 건너뛰면 창 요구 조건도 함께 바꾸고, Vulkan 창 생성 실패 시에는 bgfx가 직접 사용할 수 있는 네이티브 창으로 대체한다. Vulkan 없는 환경과 Vulkan·OpenGL ES 모두 가능한 환경에서 첫 프레임 및 화면 복귀까지 확인한다.

<a name="e24"></a>

## E24 · P2 · 코드 · Windows에서 설치 경로를 시스템 코드 페이지로 표현할 수 없으면 셰이더를 못 찾을 수 있다

실행 파일을 시스템의 좁은 문자 인코딩으로 표현할 수 없는 이름의 폴더에 설치하고 다른 작업 폴더에서 실행한다. [시작 코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L473)는 `GetModuleFileNameA`와 고정 길이 버퍼를 쓰고, 양수 길이로 들어온 손실된 경로도 사용한다. [실행 폴더가 없으면 작업 위치를 바꾸지 않고 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L192)한다. 길이 초과 시 대체 경로도 [SDL이 UTF-8로 만든 인수](../../../SDL/src/core/windows/SDL_windows.c#L685)를 좁은 문자열 경로로 직접 만든다. 이후 [상대 경로로 읽는 셰이더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/rendering/ShaderManager.h#L72)는 이 위치에 없으면 예외를 던진다. Windows에서는 실행하지 않았다.

[같은 프로젝트의 DLL 위치 탐색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L1507)처럼 넓은 문자열 경로를 쓰고 잘렸을 때 버퍼를 늘린다. 대체 인수의 인코딩도 명시한다. 비 UTF-8 코드 페이지에서 설치 폴더와 작업 폴더를 다르게 두고, 다른 문자권의 폴더와 긴 경로에서 첫 화면까지 확인한다.

<a name="e25"></a>

## E25 · P2 · 재현 · Android에서 1 FPS를 선택하면 화면을 닫는 요청도 약 1초까지 미뤄질 수 있다

[모바일에서도 허용되는](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/video/SDLDisplayBackend.cpp#L320) [1·5 FPS 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L320)을 적용한다. Android는 [프레임 제출 후 기한을 정하고](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2024) [남은 시간 전체를 한 번에 잔다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2061). 이때 [표면 파괴 콜백](../../../android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowSurface.java#L53)은 [깨우기 이벤트를 넣고 최대 2초간 정지 응답을 기다린다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L2519). SDL이 이벤트를 받아도 `sleep_for`는 깨지 않으므로 [요청 확인과 응답](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1407)이 늦어진다. [외부 화면을 열 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L2445)도 같은 제약이 있다.

[life_events.cpp](probes/life_events.cpp)에서 실제 [프레임 타이머](../../../src/video/FramePacer.cpp#L76)에 제출 1ms 뒤의 시각을 넣었다. 남은 시간은 1 FPS에서 999ms, 5 FPS에서 199ms, 60 FPS에서 15.667ms였다. 타이머의 계산값이며 실기기에서 시간 초과를 관측한 것은 아니다. 창 종료·렌더링 정지 요청이 기한 대기를 깨도록 한다. 1 FPS에서도 화면 닫기와 복귀가 그리기 주기와 독립적으로 진행되고, 대기 해제 뒤 과도한 프레임을 제출하지 않는지 검사한다.

<a name="e26"></a>

## E26 · P2 · 재현 · 스킨 선곡에서 시작한 코스의 재시작이 실패하면 기본 선곡으로 이동하고 원래 장면이 남는다

[스킨 선곡에서 코스를 열면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2787) 복귀 장면을 명시하고 [선곡을 배경에 보존](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/DecideSkin.cpp#L336)한다. 코스 진행 중 첫 파일을 더 이상 읽을 수 없는 상태에서 [처음부터 재시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5457)하고, 준비된 복사본도 없어 [파싱이 실패](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6094)한다. 그러면 [재시작 실패 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L5481)가 원래 복귀 장면을 무시하고 등록된 `MainMenu`로 이동한다. [복귀 처리는 대상만 배경 목록에서 꺼내므로](../../../src/scene/SceneManager.cpp#L141) 기존 스킨 선곡은 계속 남는다. 해당 선곡에 [결정 화면 스킨이 있어 시작 상태가 유지됐다면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2236) [복귀 시 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L583)도 거치지 않아 [저장 공간 정비를 계속 거절](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L525)할 수 있다.

[life_scenes.cpp](probes/life_scenes.cpp)에서 실제 장면 관리자에 가상 선곡·연주 장면을 넣고 실패 시의 복귀 호출을 실행했다. 기본 메뉴를 지정하면 원래 장면은 비활성으로 1개 남고 원래 대상을 지정하면 활성으로 돌아와 0개 남았다. 코스 파일 삭제나 실제 스킨 로드는 하지 않았다. [연주 시작 실패 화면의 복귀 방식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4972)처럼 보존된 원래 장면을 우선한다. 기본 선곡과 스킨 선곡 각각 재시작 실패 후 선택 위치와 정비 가능 여부를 검사한다.

<a name="e27"></a>

## E27 · P1 · 코드 · 첫 선곡 진입 때 채보 DB가 잠시 잠기면 잠금이 풀려도 빈 화면에서 진행할 수 없다

[앱의 DB 초기화](../../../src/AppDatabaseInitializer.h#L64)를 마친 뒤 [인트로에서 기본 선곡으로 진입](../../../src/scene/IntroScene.cpp#L181)할 때 채보 DB에 일시적인 배타 잠금이 생긴다. [새 연결의 버전 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1346)이 실패하면 [선곡 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1018)는 로그만 남기고 [화면·튜토리얼 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1057) 전에 반환한다. [장면 관리자는 이미 인트로를 정리](../../../src/scene/SceneManager.cpp#L132)하고 [새 장면을 활성화](../../../src/scene/SceneManager.cpp#L164)했다. 이후 [업데이트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L9211)는 연결이 없으면, [그리기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L9327)는 루트가 없으면 반환한다. 화면 안에서 재시도하거나 돌아갈 조작도 만들어지지 않는다.

[스킨 선곡도 최초 한 번만 연결](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L409)한다. 연결 실패 시 [목록 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L665)은 [날짜 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L710) 전에 반환한다. [초기 날짜 0](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.h#L283)이 남아 [매번 갱신을 시도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L3412)해도 다시 연결하지 않는다.

[life_session.cpp](probes/life_session.cpp)에서 임시 DB 초기화·첫 연결 성공 후 다른 SQLite 연결로 배타 잠금을 걸었다. 실제 `OpenSession`은 `database is locked`로 실패했고 잠금을 해제한 직후 다시 열면 성공했다. 화면이 멈추는 부분은 코드로 확인했다. 장면 교체 전 연결을 검증하거나, 일시 오류일 때 재시도·뒤로 가기가 있는 화면을 만든다. 두 선곡과 신규 튜토리얼에서 잠금을 풀면 앱 재시작 없이 목록을 열 수 있는지 검사한다.

<a name="e28"></a>

## E28 · P2 · 재현 · 선곡 폴더 위치를 복원하던 중 앱이 배경으로 가면 복귀해도 상위 폴더에 남는다

스킨 선곡에서 [라이브러리 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L730)이나 [연주 후 복귀](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L605) 때 직전 곡과 폴더를 기억하고 [폴더 내용을 비동기로 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1620)한다. 완료 전에 앱이 백그라운드로 가면 [작업 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L643)가 [복구할 경로와 선택까지 지운다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1544). 다시 활성화될 때 [복원 재개](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L660)를 호출해도 경로가 비어 있으므로 [원래 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1638)에 도달하지 못한다. 뒤늦은 결과도 [현재 요청이 없으면 폐기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L1661)한다.

[life_restore.cpp](probes/life_restore.cpp)에서 실제 폴더 목록과 작업자를 사용해 한 폴더 안의 한 곡을 선택하고 루트를 갱신한 뒤 작업 중 취소했다. 장면의 복원 상태를 그대로 비우면 깊이 0에서 폴더가 선택됐다. 복원하려는 위치를 남기고 자식 목록을 다시 넣으면 깊이 1에서 원래 곡이 선택됐다. 새로 고친 폴더에 채보가 없다는 E21의 중간 조건도 확인했다. 실제 기기 전환은 실행하지 않았다.

앱 중단과 사용자의 뒤로 가기를 구분하고, 중단 때는 작업 번호만 무효화해 복귀 시 마지막 유효한 요청을 재발행한다. 폴더 자체가 사라지면 가장 가까운 남은 상위 경로를 선택하고 사용자가 취소한 경우에는 자동으로 들어가지 않는지 검사한다.

<a name="e29"></a>

## E29 · P3 · 코드 · 선곡 직후 앱이 배경으로 가도 대기하던 채보와 음원 로드를 취소하지 않는다

[포커스 상실 시 현재 장면에 전달하는 통지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1103)를 받은 [스킨 선곡](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L641)은 폴더 작업과 미리듣기를 중단한다. 하지만 [장면 자체를 떠날 때의 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L566)와 달리 이미 넣은 사전 로드 요청은 취소하지 않는다. [백그라운드 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L2145)는 새 요청을 막을 뿐이다. 선택 직후 최소화해도 작업자가 계속 도는 환경에서는 [대기 기한이 지난 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/ChartPreloadWorker.cpp#L134) 비활성 상태에서 [파싱과 음원 로드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L475)를 시작해 [보관 한도가 없는 캐시](../../../src/audio/DecodedAssetCache.h#L66)에 결과를 유지한다. [메모리 부족 통지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1456)도 [주크박스의 영상 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L2025)까지 전달되고 선곡의 사전 로드에는 전달되지 않는다. 실제 메모리 사용량이나 운영체제가 앱 전체를 중단한 경우의 영향은 측정하지 않았다.

명시적으로 시작한 연주와 탐색용 작업을 나눈다. 배경 전환·메모리 압박 시 탐색용 작업은 취소하고 결과 게시를 막으며, 필요한 곡만 [복귀 시 재요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L661)한다. 작업 대기 중·디코딩 중·완료 후에 각각 최소화한 경우와 이미 시작을 누른 경우를 구분해 실행 횟수와 캐시 보관량을 확인한다.

## 확인했지만 집계에서 제외한 항목

- 시작 복구 화면이 [일반 렌더링 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L900)보다 먼저 그려져도 [UI 배치 백엔드 생성자](../../../src/rendering/UiBatchRenderer.cpp#L58)가 필요한 두 정점 형식을 초기화한다. 미초기화로 분류하지 않았다.
- [종료 시 현재 장면과 등록 장면을 차례로 정리](../../../src/scene/SceneManager.cpp#L249)해도 [장면의 중복 정리 방지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/Scene.h#L158)가 있다. 같은 장면의 자원이 두 번 해제되는 경로는 확인하지 못했다.
- Apple 환경에서 [Metal 뷰를 만들고 레이어 조회에 실패](../../../src/bgfx_helper.cpp#L28)하면 지역 소유자가 먼저 뷰를 해제한다. 이후 [창 파괴](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L668) 순서만으로는 누수를 주장할 수 없다.
- [저장소 복구 중 배경 상태를 먼저 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2264)하면 [후속 통지 중복 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1092)에 걸려 Android 오디오 일시 정지 적용을 건너뛸 수 있다. 다만 [재생이 없을 때 무음 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L519)가 별도로 있고 첫 장면에서 그 조건을 벗어난 실제 발음 경로는 확인하지 못했다.
- [선곡 초기화가 최초 선택 알림](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L411) 뒤에 [사전 로드 작업자를 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L473)한다. 일반 [루트 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/music_select/MusicSelectRepositoryProjection.cpp#L304)에서 바로 실행 가능한 단일 곡이 첫 행으로 나오는 경로를 확인하지 못해 첫 곡 로드 실패로 집계하지 않았다.
- [장면 포인터로 전환](../../../src/scene/SceneManager.cpp#L129)할 때 배경 집합에 삽입하기 전 조회한 반복자를 나중에 다시 비교한다. 이미 보존한 대상을 새로 불러오면서 현재 장면도 추가로 보존해 재해시 뒤 기존 원소를 지우는 호출은 확인하지 못했다. [정상 복귀](../../../src/scene/SceneReturnTarget.cpp#L14)는 현재 장면을 보존하지 않는다.
