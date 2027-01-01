# 네이티브 플랫폼과 문서 연동

총 34건 중 데이터 유실을 재현한 두 건은 Android 폴더 이동(N04)과 문서 내보내기(N23)다. 모두 임시 폴더와 합성 입력을 사용했다. 코드 판정은 플랫폼에서 관찰한 지연이나 발생 빈도를 뜻하지 않는다.

<a name="n01"></a>

## N01 · P2 · 코드 · Android에서 네이티브 라이브러리 로드 실패 후에도 JNI를 호출한다

[로드 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L598)에서 `main`이 로드되지 않으면 SDL은 [오류 대화상자를 표시하고 onCreate에서 반환](../../../SDL/android-project/app/src/main/java/org/libsdl/app/SDLActivity.java#L377)한다. [SDL 내부 재개 처리](../../../SDL/android-project/app/src/main/java/org/libsdl/app/SDLActivity.java#L514)는 `mBrokenLibraries`를 확인하지만 [앱의 onResume·onPause](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L470)와 [onDestroy](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L523)는 무조건 [main에 있는 센서 JNI 함수](../../../src/input/AndroidGyroscopeInputBackend.cpp#L514)를 호출한다. 이때 `UnsatisfiedLinkError`가 다시 발생해 로드 오류를 안내하던 Activity까지 종료된다. 로드에 실패한 경우 앱 측 초기화와 JNI 호출을 건너뛰고 SDL의 수명 주기 처리는 유지한다. `main` 로드 실패를 주입해 재개·일시정지·종료 모두 JNI 호출 없이 안내가 끝나는지 검사한다.

<a name="n02"></a>

## N02 · P3 · 코드 · Android에서 알림을 꺼도 앱 복귀마다 슬롯 56개를 모두 취소한다

[onResume](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L470)은 SDL 재개 전에 [returned](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/KomboNotifications.java#L81)를 실행한다. 저장된 계획이 없어도 [취소 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/KomboNotifications.java#L68)가 PendingIntent 조회·생성 56회와 알람·알림 취소 각 56회를 실행하고 동기식으로 설정을 저장한다. 별도로 [백그라운드 상태 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1095) 때 [빈 계획도 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/notifications/ReminderCoordinator.h#L61)하므로 [UI 스레드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L396)에서 같은 56개를 다시 취소한다. 알림을 켠 적이 없는 경우에도 드는 비용이다. 계획·표시된 알림이 없는 경우를 구별하고 기존 세대의 사용 슬롯만 정리한다. 빈 계획·부분 계획·이미 표시된 알림·구버전에서 넘어온 계획에 대해 호출 수와 이전 알림 제거를 함께 검사한다.

<a name="n03"></a>

## N03 · P3 · 코드 · Android에서 게임 중 매초 같은 알림 채널을 다시 등록한다

[포그라운드 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1135)에서 [1초마다 권한을 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/notifications/ReminderCoordinator.h#L17)한다. 프로필이 없거나 알림을 꺼도 [동기 JNI 요청](../../../src/notifications/LocalNotificationsAndroid.cpp#L32)이 [permission](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/KomboNotifications.java#L43)에 도달한다. Android 8 이상에서 매번 새 NotificationChannel 객체를 만들고 시스템에 `createNotificationChannel`을 요청한다. 이미 만들어진 채널에도 같은 호출을 반복한다. 채널 생성은 초기화 또는 첫 사용 시점으로 옮긴다. 설정 복귀 시 권한 변경 감지는 유지하고, 한 번 생성한 상태로 60회 조회할 때 생성 요청 횟수와 차단 상태 반영을 확인한다.

<a name="n04"></a>

## N04 · P1 · 재현 · Android 폴더 이동 중 마지막 목록에 없던 원본도 사라질 수 있다

- [Move 실행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3792)은 대상 경로를 예약한다. [최종 목록 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/ChartFolderImport.java#L253)와 [원본 폴더 통째 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/SafChartFolderSource.java#L71) 사이에 앱의 Documents 잠금을 기다린 뒤 사본 경로를 다시 검사한다. 이 잠금은 **외부 원본**에 들어오는 새 파일을 막지 않는다. 다른 쪽에서 큰 디렉터리를 [재귀 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowDocumentsProvider.java#L283)하면 이 대기는 길어질 수 있다.
- [실제 이동 엔진과 재귀 삭제 방식의 합성 공급자](probes/native_storage.java#L22)를 사용했다. `song.bms` 하나를 옮기면서 두 번째 목록 조회가 끝나고 작업 스레드가 대상 잠금에서 대기한 시점에 원본에 `late.bms`를 생성했다. 잠금을 풀자 `complete=true lists=2 oldCopied=true lateSource=false lateCopied=false`였다. [기존 일시정지 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/java/ChartFolderImportTests.java#L626)는 일시정지 세대가 바뀌어 재조회하는 경우를 검사한다. 이번에는 일시정지가 없었다.
- 사본이 검증된 원본 항목만 개별 삭제하고, 공급자가 빈 폴더만 원자적으로 지우는 기능을 제공하지 않으면 폴더 자체는 남긴다. 잠금 대기 후 재조회만 해도 대기 중 변경은 감지하지만 다시 조회한 직후에도 변경될 수 있다. 잠금 대기 도중과 삭제 요청 직전에 각각 파일을 추가하고 둘 다 보존되는지 검사한다.

<a name="n05"></a>

## N05 · P2 · 코드 · Windows에서 처음 선택한 비ASCII 폴더 경로만 깨질 수 있다

[첫 실행 시 새로고침](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L873)에서 라이브러리가 비면 [데스크톱의 초기 폴더 선택기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L296)를 부른다. tinyfiledialogs는 [UTF-8 기본 설정](../../../src/tinyfiledialogs.c#L115)으로 [UTF-16 선택 결과를 UTF-8로 반환](../../../src/tinyfiledialogs.c#L2233)한다. [초기 선택 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L743)는 이 바이트를 곧바로 `std::filesystem::path(std::string)`에 넘긴다. Windows의 파일 경로용 좁은 문자 코드 페이지가 UTF-8이 아니면 한글·일본어 경로를 잘못 해석하거나 변환에 실패한다. [이후 폴더 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L323)처럼 `utf8_to_path_t`를 거쳐서 저장한다. 시스템 코드 페이지 1252와 949에서 한글·일본어가 섞인 같은 폴더를 초기 선택과 메뉴 추가로 각각 열어 실제 경로와 DB에 등록된 문자열을 비교한다.

<a name="n06"></a>

## N06 · P2 · 코드 · Windows에서 문서의 유니코드 링크를 잘못된 주소로 전달한다

[문서 링크 추출기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/DocumentLinks.h#L49)는 URL 내의 UTF-8을 유지한다. [테스트에도 일본어 경로가 허용](../../../tests/music_select_external_actions_tests.cpp#L25)된다. 링크를 누르면 [문서 뷰](../../../src/scene/ChartReadmeModal.cpp#L377)가 호출하는 [Windows 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformOpen.cpp#L192)가 이 바이트를 `ShellExecuteA`에 넘긴다. ANSI 코드 페이지가 UTF-8이 아니면 이미 퍼센트 인코딩된 ASCII 주소와 달리 일본어·한글 경로와 검색어는 의도한 문자열이 아니다. [기존 UTF-8 변환 함수](../../../src/path.cpp#L34)와 `ShellExecuteW`를 사용하고 브라우저를 띄우지 않는 인수 캡처 테스트로 일본어 경로·한글 쿼리·기존 퍼센트 인코딩을 확인한다.

<a name="n07"></a>

## N07 · P2 · 코드 · 데스크톱 첫 폴더 선택을 취소하면 터미널 입력 대기로 앱 종료까지 막힌다

[Windows·macOS·Linux의 빈 라이브러리](../../../src/scene/MainMenuLibrary.h#L70)에서 [초기 선택기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L706)가 취소로 널 포인터를 반환해도 실패로 보고 `std::cin >> folder`를 실행한다. 표준 입력이 열려 있는 터미널에서 실행하고 아무것도 입력하지 않으면 라이브러리 작업 스레드는 여기서 대기한다. [종료 코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L1611)가 호출하는 [shutdown](../../../src/library/ChartLibraryTaskService.cpp#L45)은 중지를 요청한 뒤 스레드를 합류시키지만 이 입력 대기는 중지 토큰을 읽지 않는다. 입력이 이미 EOF인 환경에는 해당하지 않는다. 취소를 빈 선택으로 처리하고 콘솔 입력은 명시적으로 선택한 모드에서만 수행한다. 표준 입력 파이프의 쓰기 쪽을 열어 둔 채 선택 취소와 창 종료를 요청하고 작업 스레드가 종료되는지 검사한다.

<a name="n08"></a>

## N08 · P3 · 코드 · 폴더를 한 번 추가해도 등록 트랜잭션과 스캔 체크포인트 삭제가 두 번 실행된다

[폴더 선택 후 enqueueFolder](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L133)가 직접 `InsertEntry`를 실행한 뒤 같은 경로와 북마크로 작업을 등록한다. [등록 완료 표시의 기본값](../../../src/library/ChartLibraryTaskTypes.h#L60)이 거짓이므로 [작업 실행 코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L216)가 다시 [트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1220)을 연다. 같은 경로여도 [UPSERT 후 체크포인트 삭제와 라이브러리 리비전 증가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L1846)가 다시 실행된다. 행이 두 개 생기지는 않는다. 기존 [일시정지 후 재시도 테스트](../../../tests/chart_library_task_service_tests.cpp#L430)는 선택기에서 먼저 저장한 경우를 다루지 않는다. 등록을 작업에 일원화하거나 첫 저장이 성공했을 때만 완료 표시와 목록 갱신을 함께 넘긴다. 최초 성공·첫 저장 실패 후 재시도·일시정지 후 재개에서 성공한 쓰기와 리비전 증가가 한 번씩인지 확인한다.

<a name="n09"></a>

## N09 · P2 · 측정 · Android 저장 공간 정리에서 폴더 수에 비례해 경로 비교 대상도 늘어난다

- [정리 실행 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L492)에서 [작업 스레드를 시작하기 전](../../../src/storage/StorageTask.cpp#L13)에 [최소 루트 목록을 동기 예약](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageApplicationIntegration.cpp#L270)한다. [Java 예약 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/DocumentsMutationGuard.java#L122)는 각 경로를 추가하기 전 [이전 예약을 전부 훑어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/DocumentsMutationGuard.java#L158) 양방향으로 비교한다. 같은 부모 아래에서 서로 겹치지 않는 폴더 2천 개라면 1,999,000쌍이다. 전체 과정에서 Files와 공유하는 단일 잠금을 쥔다.
- [합성 형제 폴더 예약·해제](probes/native_storage.java#L80) 100/500/1,000/2,000개의 중앙값은 99.64/670.64/2,591.60/16,309.79ms였다. macOS OpenJDK 27에서 한 번 예열 후 5회씩 측정했다. 동시 작업이 있었고 Android 실기 시간은 아니다.
- 경로 구성 요소를 대소문자 무시 정책으로 정규화해 정렬하거나 트리로 색인하고 기존 예약과의 중복·조상·자손 검사를 유지한다. [현재 충돌 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/java/DocumentsMutationGuardTests.java#L216)에 대량 형제 경로를 더해 비교 횟수, 중간 실패 시 전량 해제, UI 스레드 대기를 검사한다.

<a name="n10"></a>

## N10 · P2 · 측정 · Android Files에서 같은 폴더의 각 파일마다 모든 상위 경로를 반복 확인한다

- [하위 목록 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowDocumentsProvider.java#L116)는 자식마다 `documentId`로 확인한 경로를 [addDocument에서 다시 resolve하고 isReadOnly까지 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowDocumentsProvider.java#L132)한다. [resolve](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/DocumentsPathPolicy.java#L22)가 경로를 한 단계씩 나아갈 때마다 부모와 자식에 대해 [루트부터 심볼릭 링크 검사와 정규 경로 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/DocumentsPathPolicy.java#L65)을 반복한다. 따라서 파일 하나의 상위 경로 검사 횟수도 깊이의 제곱에 비례한다.
- [세 메서드만 순서대로 호출](probes/native_storage.java#L93)해 합성 파일 100개를 검사했다. 폴더 깊이 1/4/12/24에서 중앙값 22.42/134.92/748.28/2,711.05ms였다. N09와 같은 환경이며 Binder와 MatrixCursor, 파일 크기·수정 시각 조회 비용은 제외했다.
- 목록 한 건을 만들 때 검증한 경로와 루트 상대 경로를 함께 이용한다. 공통 부모 검사를 재사용하되 부모 교체와 링크에 대한 차단은 유지한다. [경로 경계 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/java/DocumentsProviderTests.java#L24)에 깊은 디렉터리의 형제 파일과 검사 도중 바뀐 경로를 포함한다.

<a name="n11"></a>

## N11 · P2 · 코드 · Android에서 직접 경로로 등록하는 폴더에도 영구 접근 권한이 남는다

[피커 결과 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L823)는 영구 읽기 권한을 먼저 취득하고 나중에 [직접 경로가 가능한지 판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3181)한다. 전체 파일 접근이 허용된 로컬 폴더는 [네이티브 브리지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1417)가 경로만 돌려주므로 `treeUri`는 비어 있다. [등록 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L54)에서는 보관 파일 권한만 정리한다. 그래서 직접 경로로 등록하고 삭제해도 앱이 불필요한 폴더 권한을 보유한다. [최소 권한 원칙](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/features/mobile-and-platform-integration.md#L23)에 맞춰 직접 경로를 먼저 결정하고, SAF일 때만 필요한 권한을 취득한다. 기존 다른 참조가 가진 권한은 유지하고 직접 경로·취소·중복 참조의 권한 획득 및 반환 횟수를 검사한다.

<a name="n12"></a>

## N12 · P2 · 재현 · Android SAF의 로딩 중 목록을 확정해 나중에 도착한 파일을 찾지 못한다

- [일괄 스캔의 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3157)는 `EXTRA_LOADING`과 `EXTRA_ERROR`를 미완료로 처리한다. 그런데 [파일 존재 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1896)에 쓰이는 [개별 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3282)와 [준비 단계의 목록 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3258)는 두 상태를 확인하지 않고 빈 목록이나 일부 결과를 [캐시에 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3298)한다. 이 경로는 [기존 SAF 폴더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/README.md#L41)에서 쓰인다.
- [합성 공급자](probes/native_saf.py#L38)에서 로딩 중 빈 응답을 한 번 돌려주고, 완료 후 `song.bms`를 추가했다. 존재 확인은 두 번 모두 0이고 실제 목록 요청은 한 번이었다. 캐시를 지우자 1이 됐다. 준비 단계에서도 로딩 중 한 행만 반환하면 완료 후 추가된 `hit.wav`를 찾지 못했다.
- 커서 순회 전후에 완료 여부를 검사하고 완료된 경우에만 전체 목록과 별칭을 함께 반영한다. 로딩·오류·중간 실패 후 재시도에서 캐시 수동 초기화 없이 파일이 보이며 일시적 실패가 파일 없음으로 변환되지 않는지 확인한다.

<a name="n13"></a>

## N13 · P2 · 측정 · Android SAF의 디렉터리 캐시 상한을 넘은 항목도 별도 맵에 모두 남는다

[곡 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L513)는 채보 폴더와 참조 폴더를 모아 [한 번 초기화한 뒤 차례로 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L535)한다. [디렉터리 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/ResourceDirectoryCache.java#L10)는 64개 디렉터리·65,536개 이름·약 210만 문자 한도를 두지만, [준비 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L950)이 넘긴 별도 ID 맵에는 [항목마다 전체 경로 키를 추가](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3267)한다. [합성 파일 10만 개](probes/native_saf.py#L56)를 준비하면 디렉터리 캐시는 해당 폴더를 버렸지만 ID 맵에는 10만 개가 남았다. 곡이 쓰는 리소스가 적어도 전체 형제 파일 수에 따라 메모리가 증가한다. 두 캐시에 공통 상한을 두고 준비할 이름만 전달한다. 큰 폴더 하나와 작은 폴더 다수에서 두 맵의 총 보관 항목과 키 길이 합계를 확인한다.

<a name="n14"></a>

## N14 · P2 · 측정 · Android SAF 대형 폴더에서 영문 대소문자만 다른 리소스마다 목록 전체를 다시 읽는다

N13의 ID 맵은 [경로 철자가 일치할 때만 적중](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3218)한다. [대형 목록을 보관하지 않으므로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/ResourceDirectoryCache.java#L76) 철자가 다른 새 이름마다 [같은 잠금 안에서 다시 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3292)하며 [마지막 행까지 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3286)한다. [소문자 10만 행을 준비한 뒤 대문자로 서로 다른 이름 열 개를 조회](probes/native_saf.py#L60)했다. 모두 찾았지만 목록 요청이 10회 더 발생해 총 100만 행을 다시 방문했다. 디렉터리별로 조회할 이름들을 묶어 한 번의 순회로 일치 여부와 중복을 판별한다. [현재의 정확한 철자 우선·모호한 경우 실패 정책](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/ResourceDirectoryCache.java#L59)을 유지하면서 요청 수를 검사한다.

<a name="n15"></a>

## N15 · P2 · 코드 · 실행 중 Android 외부 저장소가 사라지면 앱과 Files의 Documents 경로가 달라진다

[앱 경로 선택](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1254)은 SDL에서 받은 외부 경로가 유효한 문자열이면 그대로 쓰며 정규화 실패 시에도 그 문자열을 반환한다. [SDL 구현](../../../SDL/src/core/android/SDL_android.c#L3015)은 [처음 성공한 경로를 정적으로 보관](../../../SDL/src/core/android/SDL_android.c#L3050)한다. 반면 [DocumentsProvider](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowDocumentsProvider.java#L49)는 요청 시점에 `getExternalFilesDir(null)`을 다시 조회한다. 따라서 한 번 성공한 다음 같은 프로세스에서 이 함수가 null을 반환하면 Files는 내부 Documents에 쓰고 앱은 이전 외부 경로를 계속 본다. [두 경로가 같아야 한다는 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/docs/features/mobile-and-platform-integration.md#L31)을 지키도록 경로 선택과 변경 감지를 통합하고, 열려 있는 DB 또는 작업과 새 루트가 섞이지 않게 한다. [기존 경로 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/android_native_storage_paths_tests.py#L51)에 SDL의 첫 성공 캐시를 모사해 외부 사용 가능→불가→복구 시 양쪽 경로를 비교한다.

<a name="n16"></a>

## N16 · P3 · 코드 · 데스크톱에서 BRD 리플레이 공유를 선택하면 프로필 저장 창이 열린다

[리플레이 공유](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/RecordFileActions.cpp#L37)는 [원래 리플레이 파일명](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayFileActionService.cpp#L201)과 `application/gzip`을 보낸다. [데스크톱 저장 창](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1485)은 텍스트가 아닌 모든 파일에 제목 `Export player profile`과 `*.asobprofile`, `*.zip` 필터를 사용한다. [이름 보정 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1588)는 기존 `.brd`를 유지하므로 문제는 내용 변환이 아니라 잘못된 안내와 파일 필터다. 리플레이 전용 제목·필터를 선택하고 [내보내기 요청 테스트](../../../tests/record_file_actions_tests.cpp#L105)를 실제 저장 창 인수까지 확장해 BRD·프로필·로그 세 종류를 비교한다.

<a name="n17"></a>

## N17 · P2 · 코드 · Android에서 서로 다른 스킨 압축 파일이 모두 같은 패키지 이름으로 충돌한다

- [스킨 압축 파일 추가 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L1276)은 [문서 가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L195)를 사용한다. Java는 [고정된 임시 파일명](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2834)을 사용하고 [임시 경로만 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1246)한다. [폴더 가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1737)와 달리 [파일 브리지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1336)는 `originalSourceName`을 채우지 않는다.
- 따라서 정상 파일인 `Alpha.zip`과 `Beta.zip`도 모두 [대체 이름 Imported Skin](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L56)을 사용한다. 첫 설치가 끝나면 두 번째 파일은 [기존 패키지 교체 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L514)으로 들어간다. 자동 덮어쓰기는 없다. [기존 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_skin_settings_tests.cpp#L787)는 정상 이름을 직접 주입한다.
- 임시 파일명은 유지하고 공급자의 표시 이름을 별도로 넘겨 공통 검증을 적용한다. 서로 다른 ZIP 두 개를 독립 설치한 뒤 같은 이름의 파일에서만 교체를 제안하는지, [유효하지 않은 이름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/gameplay_skin_settings_tests.cpp#L610)은 여전히 대체 이름을 쓰는지 검사한다.

<a name="n18"></a>

## N18 · P3 · 코드 · iOS와 데스크톱 스킨 폴더 가져오기는 초기 복사 진행량을 전달하지 않는다

[설정 컨트롤러](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L863)가 만든 공유 객체의 `started`가 참이어야 [복사한 바이트와 파일 수를 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/GameplaySkinSettingsController.cpp#L475)한다. [Android](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1697)와 달리 [iOS 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1412)는 [네이티브 복사 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L3713)에 이 객체를 넘기지 않는다. [데스크톱](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1431)도 [별도 콜백의 기본값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.h#L296)을 써서 [복사 중 알림](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1833)이 실행되지 않는다. 큰 폴더에서도 임시 저장소로 복사가 끝날 때까지 이 단계의 진행량을 알 수 없다. 두 구현에서 같은 객체에 진행량을 게시하고 느린 다중 파일 복사 중 완료 전에 값이 증가하는지와 취소 후 추가 갱신이 없는지 검사한다.

<a name="n19"></a>

## N19 · P2 · 코드 · 모바일에서 폴더 선택 서비스의 중지 요청이 열린 선택기를 깨우지 못한다

- [서비스 소멸자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L203)와 [사운드 세트 선택기 소멸자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L393)는 중지 요청 후 작업 스레드를 기다린다. iOS의 [라이브러리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L227)와 [사운드 세트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L360)는 모두 [무기한 세마포어 대기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L2639)가 끝난 다음에야 중지를 확인한다. [선택·취소 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L1358)이 없으면 요청 자체로 대기를 풀 수 없다.
- Android의 [복사·이동용 작업 스레드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L163)도 중지 토큰을 무시하고 [보관 파일](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1019) 또는 [폴더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1083) 선택 결과를 기다린다. [Activity 종료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3665) 시에는 풀지만, 네이티브 소유자만 먼저 해제하면 외부 응답까지 소멸이 지연된다.
- 선택기별 취소 핸들을 중지 토큰에 연결해 대기를 풀고 뒤늦은 응답을 폐기한다. [기존 Activity 종료 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/android_folder_picker_lifecycle_tests.py#L70)와 별도로 Activity 또는 iOS 화면을 유지한 채 서비스만 해제하고 반납 시간과 뒤늦은 응답의 무시 여부를 확인한다.

<a name="n20"></a>

## N20 · P2 · 코드 · Android 공유·열기 요청이 문서 공급자 응답을 UI 스레드에서 기다린다

[앱 시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L429)과 [재사용된 Activity](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L505)에서 [가져오기 요청 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3387)가 `content:` URI에 [표시 이름 동기 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3702)를 하고 확장자로 판별할 수 없으면 [MIME 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3376)까지 한다. [파일 선택 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L859)에도 같은 호출이 있다. [작업 스레드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3427)는 그 뒤에야 생긴다. 느린 공급자가 응답할 때까지 시작·화면 복귀와 입력 처리가 함께 늦어진다. UI에서는 URI와 권한 정보만 넘기고 작업 스레드에서 취소 가능한 메타데이터 조회를 한다. 합성 공급자가 조회를 보류하는 동안 시작·선택 콜백이 반환되며 취소 시 복사를 시작하지 않는지 검사한다.

<a name="n21"></a>

## N21 · P2 · 코드 · Android에서 이번 실행에만 허용된 폴더를 재시작 후에도 열 수 있는 것처럼 저장한다

[영구 권한 취득 실패 또는 필요한 플래그 누락](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L823) 시 Java는 현재 실행용으로 URI를 사용하지만 결과에 영구 권한 여부를 담지 않는다. 직접 경로가 없는 경우 [네이티브 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1426)이 같은 URI를 반환하고 [라이브러리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L259)는 [DB에 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L136)한다. [사운드 세트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L234)도 설정에 저장한다. 일시 권한이 만료되면 [다음 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L111)은 URI 문자열만 복원해 같은 파일을 읽을 수 없다. 기존 영구 권한을 확인하고 새 권한도 확보할 수 없으면 실행 중 사용과 영구 등록을 분리하거나 복사를 제안한다. 플래그 누락·취득 예외·기존 권한 재사용 각각에서 재시작 직후 접근성을 검사한다.

<a name="n22"></a>

## N22 · P2 · 코드 · iOS Files 메뉴 표시 실패 로그에서 이미 수명이 끝난 경로를 참조할 수 있다

[차트 위치 보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4035)는 [렌더 스레드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/IOSApplicationRuntime.mm#L129)에서 [지역 문자열 `targetText`](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformOpen.cpp#L96)를 [상수 참조로 전달](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L4592)한다. [메인 큐에 보낸 블록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L4660)은 메뉴 표시가 실패하면 그 참조의 `c_str()`을 읽는다. 호출자가 먼저 반환한 뒤 [활성 화면이 없거나](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L4620) 메뉴가 열리지 않으면 지역 문자열은 이미 소멸했다. 이때 로그 작성 자체가 정의되지 않은 동작이다.

[Apple Clang 합성 블록](probes/native_blocks.mm#L7)은 문자열이 살아 있을 때 내용을 바꿔 관찰했다. `reference=second value=first`로 참조 캡처와 값 복사의 차이를 확인했다. 소멸 후 역참조나 기기 충돌은 실행하지 않았다. 이미 소유한 `NSString *path` 또는 복사한 문자열을 블록에 담고, 호출자 반환 후 표시 실패를 전달해 원래 경로가 정상적으로 기록되는지 검사한다.

<a name="n23"></a>

## N23 · P1 · 재현 · Android 내보내기가 빈 파일 확인 뒤 다른 앱이 쓴 내용을 지운다

- [프로필 내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L377)와 [리플레이 공유](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/RecordFileActions.cpp#L37)는 [같은 브리지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1477)를 사용한다. [대상 크기 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1318) 당시 0바이트면 나중에 [기존 내용을 비우는 `rwt` 모드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1331)로 연다. [URI별 쓰기 등록부](../../../android/app/src/main/java/com/snurhythm/asobmashow/DocumentHandoffRestoreRegistry.java#L20)는 이 앱 안의 작업만 조정한다.
- [합성 공급자](probes/native_document.py#L87)로 Activity의 실제 내보내기 메서드와 정책을 실행했다. 처음부터 내용이 있는 대조군은 오류를 반환하고 `old`가 보존됐다. 조회 시 비어 있던 대상에 열기 직전 다른 쓰기 작업을 모사해 `another writer`를 넣으면 `lateWrite result=__OK__ commits=1 bytes=new`가 됐다. [크기별 정책 테스트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/test/java/com/snurhythm/asobmashow/DocumentHandoffExportPolicyTest.java#L11)는 이 사이의 변경을 다루지 않는다.
- 내용을 지우지 않는 방식으로 먼저 열고 열린 대상의 식별자·크기와 독점 쓰기 보장을 확인한다. 보장이 어려운 공급자에서는 다른 이름의 새 대상 생성 등으로 경합을 피한다. 취소 후 [빈 파일 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3025)도 다른 쓰기가 생긴 대상을 지우지 않는지 함께 검사한다.

<a name="n24"></a>

## N24 · P2 · 재현 · Android 문서 공급자의 닫기 오류에도 내보내기 성공을 확정한다

[스트림 쓰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1338)가 예외 없이 끝난 뒤 [파일 디스크립터를 닫는 중의 예외](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1362)는 모두 무시한다. 그 뒤 [성공 확정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1370)까지 진행한다. [합성 디스크립터](probes/native_document.py#L66)의 마지막 닫기에서 `IOException`을 발생시켰다. `closeError result=__OK__ commits=1`이어서 [리플레이 공유 결과](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/RecordFileActions.cpp#L73)는 완료로 표시된다. 실제 공급자가 파일을 잃었다는 뜻은 아니다. 닫기 실패까지 내보내기 결과에 반영하고, 성공 확정 전에 넣은 닫기 오류가 한 번의 실패로 끝나며 쓰기 등록이 해제되는지 검사한다.

<a name="n25"></a>

## N25 · P3 · 재현 · Android 내보내기 대상 열기 실패를 사용자가 취소한 것으로 처리한다

[대상 디스크립터가 null인 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1334)를 취소가 요청되어 입출력 등록이 거부된 경우와 함께 처리한다. [합성 공급자](probes/native_document.py#L92)가 취소 요청 없이 null을 반환하면 `nullDescriptor result=__CANCELLED__ commits=0`이 된다. [결과 파서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformDocumentHandoff.cpp#L1975)와 [공유 안내](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/RecordFileActions.cpp#L76)를 거치면 재시도에 필요한 오류 정보가 사라진다. [가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2848)와 같이 열기 실패를 구별한다. 취소 없는 null, 취소가 먼저 도착한 null, 정상 디스크립터 취득 후 취소의 결과를 각각 확인한다.

<a name="n26"></a>

## N26 · P2 · 재현 · 모바일 문서 가져오기가 알려진 크기보다 짧은 복사본도 성공으로 넘긴다

[프로필](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L285)과 [스킨](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneSkins.cpp#L197)이 사용하는 Android 문서 복사는 [신고된 크기를 상한과만 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2840)하고 [입력이 끝나면 복사량 확인 없이 반환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2999)한다. [크기 100바이트·실제 3바이트인 응답](probes/native_document.py#L111)을 넣으면 예외 없이 3바이트짜리 임시 경로가 반환됐다. iOS도 [파일 크기 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L2914) 뒤 [EOF에서 바로 성공 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/iOSNatives.mm#L2962)를 하는 같은 조건을 코드로 확인했다. 후속 압축 파일 검증이 실패할 수 있으며 잘린 프로필이 설치된 결과를 관찰한 것은 아니다. 크기를 신뢰할 수 있는 경우 실제 복사량과 비교하고 공급자의 읽기 오류를 확인한다. 크기 미상, 정상적인 빈 파일, 조기 EOF, 도중 크기가 바뀐 파일을 구분해 검사한다.

<a name="n27"></a>

## N27 · P2 · 코드 · Android 번역 완료·취소 후에도 Activity가 원문과 문장 목록을 보관한다

[Activity](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L158)가 계속 보유하는 `ReadmeTranslator`는 [전체 JSON을 labels에 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/ReadmeTranslator.java#L74)한다. 여기에는 버튼 이름 외에 원문 `text`와 표준 번역의 `parts`도 있다. [완료 뒤 호출하는 cancel](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/ReadmeTranslator.java#L41)이 별도 필드 `input`과 `parts`는 비우지만 `labels`가 두 값을 여전히 참조한다. 화면을 닫아도 직전 문서와 배열 전체가 다음 요청 또는 Activity 해제까지 남는다. `labels`에는 UI에 필요한 값만 두고 종료 때 모든 요청별 참조를 해제한다. 완료·실패·취소 후 같은 Activity에서 직전 JSON과 분할 배열이 더 이상 도달 가능하지 않은지 확인한다.

<a name="n28"></a>

## N28 · P3 · 코드 · 창 크기가 그대로여도 이벤트 루프마다 크기와 디스플레이를 다시 조회한다

- [SDL 이벤트 루프](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/SDLApplicationRuntime.cpp#L129)는 창·디스플레이 이벤트를 큐에 넣기 전에 [스냅샷](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/SDLApplicationRuntime.cpp#L55)을 갱신하고, 이벤트가 없을 때도 `SDL_Delay(1)` 앞에서 같은 질의를 수행한다. macOS 창 모드에서는 [SDL의 디스플레이 판정](../../../SDL/src/video/SDL_video.c#L1779)이 [AppKit 화면 정보](../../../SDL/src/video/cocoa/SDL_cocoawindow.m#L3185)까지 읽는다.
- [iOS](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/IOSApplicationRuntime.mm#L147)는 [창 복원·표시·포커스 획득](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/input/InputLifecycle.h#L21) 하나가 두 조건을 모두 만족한다. 큐에 올리기 전에 [안전 영역까지 포함한 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/IOSApplicationRuntime.mm#L59)을 연속 두 번 하고 배치 끝에서 안전 영역을 제외한 갱신을 한 번 더 한다.
- 이벤트 전 갱신은 한 번으로 합치고 변화가 없는 시점의 보정 조회 빈도를 낮춘다. 화면 회전·모니터 전환·포커스 복귀 시 소비자가 최신 크기와 [주사율](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L2029)을 읽는지 확인하고 유휴 상태의 조회 횟수를 비교한다.

<a name="n29"></a>

## N29 · P2 · 측정 · 표준 번역이 원문을 두 번 넣고 링크 조각마다 JSON 객체를 만든다

- [번역 버튼](../../../src/scene/ChartReadmeModal.cpp#L313)에서 호출한 [표준 번역 요청 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/ReadmeTranslationPlatform.cpp#L66)이 전체 `text`와 같은 내용을 분할한 `parts`를 동시에 직렬화한다. [링크가 없을 때도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ReadmeTranslation.cpp#L9) 원문이 두 번 들어간다. [Android](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L160)와 [Apple](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/platform/ReadmeTranslationApple.swift#L190)은 이 JSON을 각각 UI 스레드에서 파싱한다.
- [실제 요청 생성 함수](probes/native_readme.cpp#L39)를 425,984바이트 입력으로 실행했다. 링크가 없으면 1개 조각·852,274바이트·3.382ms, 짧은 문장과 링크를 16,384회 반복하면 32,768개 조각·1,818,901바이트·67.826ms였다. 조각을 생략하는 고품질 모드에서는 같은 두 입력이 모두 426,250바이트였다. 문구는 키로 대신했고 변환 결과를 받는 함수만 연결해 파싱·번역 시간은 포함하지 않았다.
- 원문 한 벌과 필요한 범위만 보내고 링크가 없으면 분할 정보를 생략한다. 플랫폼별 UTF-8·UTF-16 색인 차이에 유의한다. [기존 원문 복원 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/readme_translation_tests.cpp#L6)에 일반 문서와 다수 링크 문서의 직렬화 바이트·객체 수를 추가한다.

<a name="n30"></a>

## N30 · P2 · 측정 · URL 뒤의 닫는 괄호를 하나 뺄 때마다 앞부분 전체를 다시 센다

[문서 표시](../../../src/view/DocumentTextReader.h#L82)와 [표준 번역 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ReadmeTranslation.cpp#L8)가 공유하는 [링크 추출기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/DocumentLinks.h#L38)는 끝의 닫는 괄호 하나마다 남은 문자열 전체에서 여는 괄호와 닫는 괄호의 개수를 다시 센다. [20바이트 URL 뒤에 닫는 소괄호를 붙인 합성 문서](probes/native_readme.cpp#L51)에서 4,096/8,192/16,384/32,768개일 때 각각 8.321/36.796/205.881/983.975ms였다. [입력 제한 1MiB](../../../src/library/ChartReadme.h#L13)보다 작아도 문서와 번역 창의 동기 처리 시간이 크게 늘어난다. 처음 한 번 괄호별 개수를 구하고 뒤에서 제거하며 갱신한다. 균형이 맞는 경로·IPv6 주소·여러 종류의 괄호가 섞인 경우와 긴 꼬리에서 추출 결과와 검사 횟수를 비교한다.

<a name="n31"></a>

## N31 · P3 · 재현 · 도메인이 없는 `www.`와 다른 프로토콜 안의 문자열도 웹 링크가 된다

[표준 링크 추출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/DocumentLinks.h#L30)에서 `www.`로 시작하는지 먼저 판단한 후 문장부호를 제거하고 [웹 주소를 조립](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/DocumentLinks.h#L49)한다. [검증기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformOpen.h#L27)는 호스트 `www`를 받아들인다. 콜론 뒤의 `www.`도 다른 프로토콜인지 확인하지 않는다. [실제 추출 결과](probes/native_readme.cpp#L35)는 `www.`와 `www...` 모두 `https://www`, `mailto:www.example.org`의 일부는 `https://www.example.org`였다. [문서에서 클릭](../../../src/scene/ChartReadmeModal.cpp#L377)하면 잘못된 주소가 시스템 브라우저로 전달된다. 문장부호를 제거한 뒤 접두어 다음의 실제 호스트를 검사하고 다른 스킴에 포함된 문자열을 제외한다. 세 입력과 정상적인 대문자 `WWW.` 주소, 한글 앞뒤 문장부호를 함께 확인한다.

<a name="n32"></a>

## N32 · P2 · 코드 · Android SAF 폴더를 제거해도 채보 색인과 읽기 권한이 남는다

[폴더 제거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneTables.cpp#L695)는 DB에서 채보를 지운 뒤 [접근 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryPlatform.cpp#L54)를 요청하지만 Android 분기는 보관 파일 참조만 처리한다. SAF 폴더는 [권한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L828)과 [네이티브 URI 등록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1871)이 남는다. Java도 [폴더별 맵에 채보·디렉터리 ID를 누적](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3133)하고 [임시 캐시 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L902)는 이 맵을 비우지 않는다. 서로 다른 대형 폴더를 추가하고 삭제하면 제거된 폴더의 색인까지 Activity 수명 동안 쌓인다. N11과 달리 처음에 권한이 필요한 경로다. [사운드 세트](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L352) 등 공용 참조를 고려해 마지막 사용자 제거 시 색인·등록·권한을 정리한다. 스캔 중 삭제, 공용 참조 하나 제거, 마지막 참조 제거 후 맵 크기와 영구 권한 수를 확인한다.

<a name="n33"></a>

## N33 · P2 · 코드 · Android에서 파일 선택이 끝나도 가져오기·내보내기 전체가 끝날 때까지 렌더링을 멈춘다

[파일 가져오기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1534)와 [내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1754)는 외부 Activity를 열기 전 렌더링 중지를 요청한다. 해제는 JNI 호출이 반환될 때인데 Java가 [파일 복사와 저장 동기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2854) 또는 [공급자 쓰기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1338)까지 끝내야 한다. 화면에 복귀하더라도 [렌더링 중지 조건](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1415)이 계속 참이라 [프레임 처리를 건너뛴다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/main.cpp#L1697). [최대 2GiB 스킨](../../../src/skin/package/SkinPackageTypes.h#L15)이나 [4GiB를 넘는 프로필](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ProfileArchive.h#L49)에서 화면이 오래 갱신되지 않을 수 있다. [폴더 선택 직후의 콜백](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1134)처럼 [외부 Activity에 대한 중지만 먼저 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AndroidNatives.cpp#L1691)하되 시스템·표면 중지는 별도로 유지한다. 공급자가 파일 읽기·쓰기를 보류한 상태에서 선택기 복귀 후 프레임 갱신과 취소가 가능한지 검사한다.

<a name="n34"></a>

## N34 · P3 · 코드 · macOS에서 Finder·기본 앱·브라우저를 열 때 만든 문자열의 소유권이 남는다

[Finder](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformOpen.cpp#L120), [파일 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformOpen.cpp#L160), [외부 URL 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlatformOpen.cpp#L190)는 각각 [파일 경로](../../../src/MacNatives.mm#L30), [기본 앱 경로](../../../src/MacNatives.mm#L55), [URL 문자열](../../../src/MacNatives.mm#L76)을 `alloc/initWithBytes`로 만들어 사용한다. macOS 데스크톱의 실제 명령에서는 ARC가 꺼져 있고 명시적 해제도 없다. 직접 소유한 문자열은 자동 해제 풀만 끝낸다고 해제되지 않는다. 호출마다 별도 저장 공간을 쓰는 긴 문자열에서 소유권이 누적될 수 있다.

[tool_arc.py](probes/tool_arc.py)에서 앱 컴파일 옵션에 대한 전처리 확인은 ARC 꺼짐, Clang의 객체 수명 경고 3건이었다. 같은 파일에 `-fobjc-arc`를 추가한 대조 분석은 ARC 켜짐, 경고 0건이었다. [Foundation 테스트 대상](tooling.md)의 별도 옵션 설정과 독립적인 앱 경로다. 외부 앱을 실제로 실행하거나 누적 메모리를 계측하지 않았다. [기존 Apple 파일별 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/CMakeLists.txt#L51)처럼 이 파일에도 ARC를 적용하거나 생성 시점에 자동 해제 소유권으로 넘기고 조기 반환까지 확인한다.

## 검증 범위와 재실행

- 저장소 루트에서 macOS의 Apple Clang과 OpenJDK로 실행했다. 결과는 이 체크아웃과 합성 데이터에 한한다. 기기, 실제 클라우드 공급자, 번역 서비스, 실제 사용자 데이터는 사용하지 않았다. Windows·iOS의 앱 실행과 UI 조작은 하지 않았다.
- N04·N09·N10은 Java 저장소 구현을 직접 호출했다. N12–N14와 N23–N26은 기존 테스트의 메서드 추출기로 Activity 구현을 읽어 합성 공급자와 함께 임시 폴더에서 컴파일했다. JNI의 성공 확정은 허용하고 사용자 취소는 발생하지 않도록 모사했다. N22의 블록은 캡처 방식만 확인했다. N29–N31은 실제 C++ 요청 생성·링크 추출에 번역 함수 대역을 연결했다. 시간 측정은 1회 예열 후 5회의 중앙값이고 다른 작업도 동시에 실행됐다.
- 아래 여섯 기존 Android 테스트 스크립트의 Python 테스트 29개가 모두 통과했다. 새 실험은 관찰값을 출력한다. 표준 저장소 테스트에 등록하지 않았다.

```bash
(
  set -e
  export PYTHONDONTWRITEBYTECODE=1
  review=docs/reviews/2027-01-01-project-wide
  d=android/app/src/main/java/com/snurhythm/asobmashow
  tmp=$(mktemp -d)
  trap 'rm -rf "$tmp"' EXIT
  javac -d "$tmp" "$d"/{DocumentsPathPolicy,DocumentsMutationGuard,ChartImportCopyControl,ChartFolderImport,ImportCopyWorkers}.java "$review/probes/native_storage.java"
  java -Xms64m -Xmx256m -cp "$tmp" com.snurhythm.asobmashow.NativeStorageReview
  python3 "$review/probes/native_saf.py"
  python3 "$review/probes/native_document.py"
  clang++ -std=c++20 -fblocks -fobjc-arc "$review/probes/native_blocks.mm" -o "$tmp/blocks"
  "$tmp/blocks"
  clang++ -O2 -std=c++20 -Isrc -Iyoga/lib "$review/probes/native_readme.cpp" src/library/ReadmeTranslation.cpp src/platform/ReadmeTranslationPlatform.cpp -o "$tmp/readme"
  "$tmp/readme"
  for f in tests/android_{resource_path,folder_import,documents_mutation_guard,documents_provider,folder_picker_lifecycle,skin_directory_import}_tests.py
  do
    python3 "$f"
  done
)
```
