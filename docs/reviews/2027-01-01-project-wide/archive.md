# 곡 보관 파일과 저장 공간 관리

실험은 일회용 합성 파일만 사용했다. macOS 디버그 빌드의 기존 오브젝트에 각 독립 실행 코드를 연결했다. [공통 실행기](probes/run.py)에 확장자를 뺀 파일명을 전달하면 개별 사례를 다시 실행할 수 있다. 다른 빌드가 병행돼 경과 시간의 편차가 크다. 비교할 때는 파일·호출·바이트 수를 우선하고 프로세스 CPU 시간은 별도로 표시했다.

<a name="a01"></a>

## A01 · P2 · 코드 · 일반 폴더에서 동영상을 지울 때 원본 바이트를 다섯 번 읽는다

- [저장 공간 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L436)은 삭제에도 원본 해시를 계산한다. [파일 트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageFileTransaction.cpp#L366)이 다시 계산한 뒤 [커밋 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageFileTransaction.cpp#L475), [백업으로 옮기기 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageFileTransaction.cpp#L488), [백업 제거 전](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageFileTransaction.cpp#L255)에 각각 [내용 일치](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageFileTransaction.cpp#L227)를 검사한다. [각 호출](../../../src/storage/StoragePlatform.cpp#L369)이 64 KiB씩 EOF까지 해시한다. 성공적으로 1 GiB를 삭제하면 논리적으로 5 GiB를 읽는다. 실제 매체에서 읽는 양은 캐시에 따라 달라진다. ZIP·TAR 내부 삭제는 별도 경로다.
- 특히 세 번째와 네 번째 사이의 출력 게시 분기는 삭제일 때 실행되지 않는다. 앞선 두 검사도 인코더가 원본을 사용하는 변환과 달리 삭제에는 같은 자료를 확인한다. 원본 변경 감지와 복구 시 검증은 유지하고, 중간에 변경 단계가 없는 연속 검사를 합친다. 크기가 다른 희소 동영상에서 읽기 바이트와 취소 지연을 측정하고 외부 수정·중단 시 원본 보존도 함께 검증한다.
- [arch_storage.cpp](probes/arch_storage.cpp)의 `localDelete`로 macOS 디버그 앱의 실제 최적화·커밋 경로를 실행했다. 코덱 탐색은 생략했다. 1/16/64 MiB 희소 파일 각 하나의 첫 삭제는 8.1/67.5/239.3 ms였다. 취소 확인 횟수는 109/1,069/4,141회로 MiB마다 64회씩 증가했다. 64 KiB마다 취소를 확인하는 네 번의 검사에 해당한다. 마지막 백업 검사는 취소 콜백 없이 실행한다. 다섯 번이라는 횟수는 호출 경로에서 확인했다.

<a name="a02"></a>

## A02 · P1 · 재현 · 폴더와 같은 이름의 별도 동영상까지 ZIP·TAR에서 삭제된다

- `song.mp4/chart.bms`가 들어 있는 가상 폴더와 그 바깥의 일반 파일 `song.mp4`가 동시에 있는 경우다. 아카이브에 명시적인 디렉터리 레코드가 없어도 [스캐너](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L743)는 채보의 부모를 곡 폴더로 저장한다. [저장 공간 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L315)은 그 경로를 선택 범위로 넘긴다.
- [용량 측정](../../../src/storage/StorageArchiveMeasurement.cpp#L78)은 일반 파일의 부모가 선택 폴더 안인지 검사한다. 반면 [검토](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchivePreflight.cpp#L125), [적용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L633), [인코딩 대기열](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L884)은 파일 경로 자체로 검사한다. [경로 인덱스](../../../src/storage/StoragePathIndex.cpp#L44)는 정확히 일치하는 키도 반환한다.
- [arch_storage.cpp](probes/arch_storage.cpp)의 `sameName`에서 ZIP과 USTAR 모두 폴더 측정은 채보 9바이트였으나 검토는 22바이트, 삭제 후보는 1개였다. 실제 적용 후 채보 2개만 남고 바깥의 13바이트 동영상이 사라졌다. 폴더가 이미 없어져도 해당 선택이 남아 있으면 측정에서는 누락으로 표시하나 검토와 삭제는 성공했다.
- 세 경로 모두 일반 파일의 부모를 기준으로 일치시키고, 파일과 암시적 디렉터리가 충돌하면 해당 범위의 쓰기를 거부한다. 누락 폴더, 별도 파일, 같은 이름의 디렉터리 레코드와 최상위 폴더를 구분한 회귀 사례에서 조회·검토·실제 적용 범위를 비교한다.

<a name="a03"></a>

## A03 · P1 · 재현 · 검토 후 수정한 동영상도 크기와 수정 시각이 같으면 바로 삭제된다

- [검토 시점의 파일 식별자](../../../src/storage/StorageTypes.h#L65)는 길이·수정 시각·장치·파일 번호를 쓴다. [POSIX](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageDirectoryInventory.cpp#L210)와 [Windows](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageDirectoryInventory.cpp#L149)에서 [폴더 지문](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageDirectoryWorkingSet.cpp#L31)에 추가할 변경 시각은 채보에만 수집한다. 일반 미디어의 [적용 전 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageDirectoryEvidence.cpp#L147)는 같은 식별자를 비교하고 [첫 해시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L438)는 이미 변경된 파일을 기준으로 삼는다.
- [arch_storage.cpp](probes/arch_storage.cpp)의 `localDelete`에서 실제 사전 검토 뒤 1 MiB MP4의 첫 바이트를 제자리에서 바꾸고 원래 수정 시각을 복원했다. macOS 파일 변경 시각은 달라졌고 식별자는 같았다. 적용 결과는 삭제 1건, 실패 0건이고 파일이 사라졌다. 수정 시각을 복원하지 않거나, 같은 방식으로 채보만 고치면 각각 건너뜀 1건으로 원본 동영상이 보존됐다.
- 삭제·교체 후보와 재사용 대상도 검토 시 변경 시각을 수집해 최초 해시 이전까지 비교한다. 검토는 메타데이터만 읽는다. [채보 수정 시각 복원 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/storage_optimizer_tests.cpp#L573)를 미디어에도 확장하고, 메모리·SQLite 양쪽 경로에서 바뀐 파일을 보존하는지 검증한다.

<a name="a04"></a>

## A04 · P2 · 코드 · 보관 파일 최상위의 곡은 저장 공간 화면에서 일반 폴더로 잘못 분류된다

- [스캐너](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L743)가 `pack.zip/chart.bms`의 폴더를 `pack.zip`으로 저장한다. [목록 헤더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L347)는 채보 경로까지 확인해 보관 파일로 묶지만 [용량·검토 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L315)은 폴더가 비어 있지 않으면 폴더만 검사한다. [가상 경로 판별](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L8792)은 내부 경로가 없는 파일 자체에 거짓을 반환한다. 따라서 절대 경로인 로컬 ZIP·TAR는 일반 디렉터리로 분류되고 [디렉터리 열기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageDirectoryInventory.cpp#L174)가 실패한다.
- 목록과 요청에서 동일한 보관 파일 판별을 공유하고 내부 경로가 비어 있으면 보관 파일 전체를 선택하도록 한다. 최상위 채보만 있는 ZIP·TAR, 하위 곡을 함께 선택한 경우, 실제 이름이 `.zip`으로 끝나는 일반 폴더를 각각 검증한다.
- [arch_storage.cpp](probes/arch_storage.cpp)의 `archiveRoot`에서 ZIP·TAR 모두 폴더의 가상 경로 판별값은 0, 채보는 1이었다. 화면이 보내는 분류로 검토하면 `Not a directory`와 함께 후보가 0개였다. 같은 경로에 `StorageSourceKind::Archive`를 지정하면 각각 후보가 1개였다. 화면 자체는 실행하지 않았다.

<a name="a05"></a>

## A05 · P2 · 측정 · 누락된 표지 한 장 때문에 전체 보관 파일의 이름을 다시 훑는다

- [메인 화면의 표지 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4707)이 가리키는 이미지가 ZIP에 없으면 [이미지 디코더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ImageView.cpp#L401)가 실패 사유를 받아 로그에 넘긴다. [파일 읽기 실패 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L10091)는 전체 인덱스의 각 경로를 정규화하고 대상 폴더 아래의 이름과 바이트열을 문자열에 붙인다. 최상위 채보라면 모든 하위 폴더가 포함된다. 이 반복문은 중단을 확인하지 않고, 오류 문자열을 요청하지 않은 경우도 [마지막에야](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L10114) 결과를 버린다.
- [arch_lookup.cpp](probes/arch_lookup.cpp)의 `lookup`은 인덱스와 이름 조회표를 미리 만든 뒤 존재하지 않는 `stage.png`를 조회했다. 1,000/4,000/16,000개 항목에서 최상위 오류 메시지는 79,750/337,750/1,405,751바이트였다. 100개 파일만 있는 하위 곡 폴더를 지정하면 약 7.8 KB였지만 전체 항목을 순회한다. 16,000개에서 9회 중앙값은 [인덱스로만 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L11247)할 때 0.012 ms, 최상위 읽기 실패 시 49.7 ms, 오류 문자열을 요청하지 않으면 63.4 ms였다. 다시 실행하면 각각 0.032/42.2/31.4 ms였다. 로그 출력은 제외했다. 다른 빌드가 진행되던 환경이라 시간 편차가 컸고, 두 번 모두 문자열 크기는 같았다.
- 평상시 오류는 대상 이름과 개수만 반환한다. 상세 진단은 명시적으로 요청했을 때만 개수와 총 바이트 상한을 두고 수행한다. 빠진 표지의 위치, 오류 출력 인자 유무에 따라 순회 횟수와 취소 지연이 늘지 않는지 검사한다.

<a name="a06"></a>

## A06 · P3 · 재현 · ZIP에 이미지가 없으면 같은 이름의 오디오를 이미지로 읽는다

- [가상 경로 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L10083)는 확장자가 있으면 요청한 형식에 관계없이 오디오 확장자로 대체 검색한다. 예를 들어 [메인 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L4708)이 없는 `cover.png`를 요청하고 `cover.wav`가 있으면 [ZIP 추출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L10144)이 성공한 뒤 [이미지 디코더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ImageView.cpp#L429)에 오디오가 전달된다. 누락을 즉시 알 수 없고 관련 없는 파일을 읽는다.
- [arch_lookup.cpp](probes/arch_lookup.cpp)에서 `song-0/cover.wav`에 넣은 식별용 4바이트 `RIFF`가 `song-0/cover.png`를 읽은 결과로 그대로 반환됐다. 파일 읽기 성공값은 1이었다. 이 실험은 실제 디코더의 처리 시간을 재지 않았다.
- 공용 파일 읽기의 기본값을 정확한 이름 일치로 두고, [오디오 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L2807)에서만 대체 확장자를 명시한다. 같은 어간의 이미지·음원·설명 파일 중 일부만 있는 ZIP을 추가해 파일 종류가 섞이지 않고 기존 음원 대체 검색은 유지되는지 검사한다.

<a name="a07"></a>

## A07 · P2 · 재현 · 디스크 인덱스를 복원하는 동안 스캔 일시 정지와 취소를 확인하지 않는다

- [라이브러리 초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartRepository.cpp#L2147)가 지정한 디스크 캐시를 앱 재기동 후 처음 읽는 경우다. [스캐너](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L257)가 일시 정지 콜백을 넘기지만 [디스크 복원 분기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L4097)와 [복원 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L4026)가 콜백을 전달하지 않는다. [256개마다 확인하는 코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L3992)가 있어도 복원 도중 들어온 요청은 인덱스를 모두 만들고 스캐너가 [다음 확인 지점](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L270)에 도달해야 처리할 수 있다.
- [arch_lookup.cpp](probes/arch_lookup.cpp)는 [측정용 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L8823)로 디스크 캐시만 남긴 후 즉시 취소하는 콜백으로 `indexedEntries`를 호출했다. 1,000/4,000/16,000개 모두 디스크 복원 로그 1건, 콜백 0회, 결과 반환 성공이었다. 디스크 캐시가 없었던 1,000개 ZIP은 콜백 1회 후 중단했다.
- 디스크 레코드 읽기에 콜백을 연결하고 취소와 캐시 미스를 구분해 취소 직후 재색인이 시작되지 않게 한다. 중간에 중단했을 때도 정상 캐시는 남고 다음 요청이 복원되는지 검사한다.

<a name="a08"></a>

## A08 · P3 · 재현 · 여러 작업이 같은 디스크 인덱스를 동시에 전부 복원한다

- [백그라운드 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L257)과 [미디어 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L769)처럼 같은 보관 파일을 처음 여는 작업이 겹치는 경우다. [중복 색인 방지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L4116)가 디스크 복원보다 늦다. 각 작업은 [디스크 레코드 전체를 역직렬화하고 메모리 사용량을 계산한 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L4097) 잠금을 얻어 먼저 완성된 인덱스가 있으면 자기 결과를 버린다.
- [arch_lookup.cpp](probes/arch_lookup.cpp)의 `concurrent`에서 16,000개 항목의 같은 ZIP에 네 스레드가 동시에 접근했다. 실제 복원 완료 로그는 4건, 최종 공유 벡터는 1개였다. 직후 동일 요청 네 건의 복원 로그는 0건이었다. 실제 화면에서 동시에 몇 작업이 겹치는지는 측정하지 않았다.
- 인덱스 생성과 복원을 같은 보관 파일별 작업 조정 범위에 넣는다. 동시 요청 N건에 복원은 한 번이고 대기자만 취소해도 다른 요청은 성공하는지 검사한다.

<a name="a09"></a>

## A09 · P2 · 측정 · BGA를 준비할 때마다 보관 파일 전체의 이름 조회표 두 개를 다시 만든다

- [메인 메뉴 미리보기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MainMenuScene.cpp#L1944), [음악 플레이어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4453), [채보 로딩](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L2921)에서 시각 자료를 준비할 때 [곡마다 새 조회표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L2835)를 만든다. 가상 경로가 하나라도 있으면 [전체 인덱스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L769)에서 모든 파일명을 다시 정규화하고 경로 사본을 원문과 소문자 맵에 각각 넣는다. 곡 하나의 같은 ZIP 안에서는 표를 공유하지만 다음 곡에서는 사라진다. [기존 공유 조회표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L4325)는 이미 같은 두 종류의 검색을 지원하며 [음원 일괄 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L2800)가 이를 쓴다.
- [arch_media.cpp](probes/arch_media.cpp)의 `visual`에서 한 채보에 같은 4×4 BMP 한 장을 지정하고 다른 폴더에만 텍스트 파일을 추가했다. 인덱스와 조회표를 준비한 뒤 [실제 loadVisuals](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3478) 7회 중앙값은 추가 파일 0/1,000/4,000/16,000개에서 0.13/0.57/7.39/54.38 ms였다. 같은 BMP의 공유 색인 조회만 재면 0.011~0.013 ms였다. 무음 백엔드와 bgfx Noop을 썼다. 전자는 추출·이미지 로딩도 포함하며 다른 빌드의 영향을 받을 수 있다.
- 동영상 우선순위와 대소문자 비교 규칙을 보존해 필요한 후보만 묶어 공유 인덱스에서 조회한다. 같은 ZIP에서 연속으로 다른 곡을 선택하고 파일명 조회표 생성 횟수, 선택한 확장자와 취소 응답을 확인한다.

<a name="a10"></a>

## A10 · P2 · 측정 · 재생 표지의 임시 파일이 남아 있어도 원본을 매번 다시 푼다

- [곡을 바꿀 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1518)와 [클럽 모드를 전환할 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1596) 만드는 [재생 메타데이터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L171)는 [표지의 실제 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlaylist.cpp#L54)를 요구한다. [materializeFile](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L11290)이 먼저 [ZIP 항목 전체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L9993)를 메모리에 읽고 나서야 [기존 파일을 재사용](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/archive/TemporaryCache.cpp#L107)한다. 두 작업 모두 이 구간에 [상태 잠금](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1509)을 보유해 [상태 조회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L442)가 기다릴 수 있다. [동영상 일괄 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3174)도 [추출한 바이트를 받은 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/Jukebox.cpp#L3260)에야 캐시를 확인한다.
- [arch_media.cpp](probes/arch_media.cpp)의 `artwork`는 격리한 임시 폴더에 표지를 먼저 만들고 동일한 `MakeNativeMetadata`를 7회 호출했다. 102바이트와 3,145,782바이트 BMP 모두 반환 경로와 파일 수정 시각은 그대로였고 호출 시간 중앙값은 0.45/97.42 ms였다. 재실행에서는 0.11/24.18 ms였다. 동시 빌드로 함수 실행 시간의 편차가 컸다. 화면 대기 시간과 동영상 추출량은 측정하지 않았다.
- [원본과 항목을 구분하는 캐시 키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L11314)와 인덱스의 원래 크기로 추출 전에 재사용 여부를 확인한다. 작업 중 교체·정리와의 동기화를 유지한다. 동일한 곡 재생, 모드 전환, 임시 파일 삭제와 원본 교체를 차례로 실행해 캐시가 유효할 때만 재추출이 0회인지 검사한다.

<a name="a11"></a>

## A11 · P2 · 측정 · 이미 취소한 검토에서도 곡마다 전체 등록 폴더 인덱스를 두 번씩 다시 만든다

- [모바일 등록 폴더 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L333)이 [검토 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L309)에 포함될 때다. [상위 검토 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StoragePreflight.cpp#L73)가 만든 경로 인덱스를 보관 파일 검토에 넘기지 않는다. [폴더 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchivePreflight.cpp#L73)과 [보관 파일 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchivePreflight.cpp#L77)이 선택된 곡마다 같은 전체 목록을 복사하고 [경로별 노드](../../../src/storage/StoragePathIndex.cpp#L18)를 다시 만든다. 사이에 [목록을 한 번 더 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchive.cpp#L116)한다.
- [취소가 확정된 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StoragePreflight.cpp#L190)에도 같은 작업을 시작하며 분류를 모두 마치고야 [취소를 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchivePreflight.cpp#L83)한다. [화면의 취소 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L275)가 [작업 스레드 종료를 기다려](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageInventoryTask.cpp#L19) 이 비용을 직접 부담한다.
- [arch_scale.cpp](probes/arch_scale.cpp)의 `review`는 같은 ZIP에 200곡, 곡마다 채보와 동영상 각 하나를 넣었다. macOS에서 모바일처럼 등록 폴더 1/20/100개를 넘기자 전체 검토의 프로세스 CPU 시간 3회 중앙값은 7.2/48.1/209.4 ms였다. 보관 파일 인덱스 순회는 모두 1회, 400개 항목이었다. 시작부터 취소를 반환한 별도 1회도 6.0/43.4/204.8 ms를 썼다. 실제 기기의 대기 시간은 측정하지 않았다.
- 검토 전체에서 등록 경로 인덱스를 공유하고 같은 보관 파일의 확인 결과를 한 검토 안에서 재사용한다. 시작 전 취소와 그룹별 중단 지점을 추가한다. 경로 판정 결과는 동일하면서 목록 생성 횟수가 선택 곡 수에 비례하지 않는지 검사한다.

<a name="a12"></a>

## A12 · P2 · 재현 · ZIP에서 사라진 곡 폴더가 검토에서는 0바이트 정상 폴더가 된다

- 다른 편집기에서 ZIP의 곡 폴더를 이동한 뒤 이전 곡 목록으로 검토하는 경우다. [용량 측정](../../../src/storage/StorageArchiveMeasurement.cpp#L94)은 디렉터리나 내부 파일을 한 번도 못 본 폴더를 `StaleInput`으로 표시한다. [검토](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchivePreflight.cpp#L110)는 0으로 시작하고 [모든 디렉터리를 건너뛴 뒤](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchivePreflight.cpp#L122) 일치 여부를 확인하지 않은 채 [정상 결과로 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchivePreflight.cpp#L145)한다. [확인 화면의 제외 사유](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L520)와 [실행 보고서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L216)에서 모두 빠진다. A02와 달리 동일한 이름의 별도 파일이 없어도 발생한다.
- [arch_scale.cpp](probes/arch_scale.cpp)의 `review`에서 실제 50곡과 200곡 ZIP에 없는 `gone` 폴더를 각각 선택했다. 측정의 용량 값은 없었고 검토에는 용량 값이 있으며 사유가 `None`이었다. [측정 결과와 검토 결과를 분리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageInventoryTask.cpp#L61)하므로 기존 목록의 용량 표시 자체가 바뀐다는 뜻은 아니다.
- 기존 순회에 폴더별 발견 여부를 기록한다. 최상위, 명시된 빈 폴더, 파일만 있는 암시적 폴더, 사라진 폴더를 함께 선택해 유효한 후보만 유지하고 누락 수와 이유를 함께 보고하는지 확인한다.

<a name="a13"></a>

## A13 · P2 · 측정 · 일반 폴더에서 100개 파일 삭제에 디렉터리 항목 15,350개를 확인한다

- [문서에 명시된 변환 비용](../../storage-management.md#L398)이 작은 동영상 일괄 삭제에서도 발생한다. 각 삭제의 [첫 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageFileTransaction.cpp#L472), [원본 이동 후](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageFileTransaction.cpp#L497), [작업 후 기준 목록 갱신](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageDirectoryEvidence.cpp#L215)에서 [폴더 전체를 다시 열거](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageDirectoryEvidence.cpp#L169)하고 파일명마다 작업 목록을 조회한다. A01의 원본 바이트 해시와 별개의 비용이다.
- [arch_scale.cpp](probes/arch_scale.cpp)의 `directory`에서 채보 한 장과 1바이트 MPG 10/50/100개를 같은 폴더에 넣고 실제 삭제했다. [구현의 계측값](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L344)은 폴더 열거 30/150/300회, 방문 항목 185/3,925/15,350개, 채보 확인 50/250/500회였다. 모든 삭제가 성공했다.
- 외부 변경·복구 감지는 그대로 유지하고, 플랫폼이 신뢰할 수 있는 변경 이력을 제공하는 경우에 한해 자기 작업으로 바뀐 항목만 확인하는 방법을 검토한다. [기존 열거 계측 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/storage_optimizer_tests.cpp#L522)을 확장해 폴더당 후보 수와 무관한 파일 수를 각각 늘렸을 때의 방문량과 외부 변경 감지를 함께 검증한다.

<a name="a14"></a>

## A14 · P3 · 코드 · USTAR 변환에서 사용하지 않는 CRC를 위해 인코딩 결과를 한 번 더 읽는다

- [TAR·ZIP 공통 변환 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L995)가 인코딩된 임시 파일의 처음부터 끝까지 CRC를 계산한 뒤 [교체본 생성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L1018)을 위해 전부 다시 읽는다. [TAR 헤더 작성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchive.cpp#L535)은 이름과 길이를 바꾼 뒤 헤더 자체의 체크섬을 사용한다. 데이터 CRC는 작업 DB에 저장되지만 [페이로드 비교](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchive.cpp#L508)와 [중앙 디렉터리 작성](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchive.cpp#L512)에 사용하는 형식은 ZIP뿐이다. [원본 추출](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchive.cpp#L486) 중에도 TAR에 쓰지 않는 CRC를 계산한다.
- 변환에 성공한 TAR 항목마다 출력 크기만큼 추가 논리 읽기가 발생한다. 형식별로 계산을 구분하거나 이미 데이터를 복사하는 시점에 필요한 값을 수집한다. 복구용 [교체본 조각 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L1036)은 별도 절차로 유지한다. 동일한 미디어를 ZIP과 USTAR로 변환해 원본뿐 아니라 임시 파일별 읽기 바이트, 결과 재생, 중단 후 재개를 검증한다.

<a name="a15"></a>

## A15 · P3 · 재현 · 용량 측정 완료 시 이미 화면에 전달한 모든 행을 다시 보낸다

- [보관 파일 단위](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageMeasurement.cpp#L134)와 [일반 폴더 단위](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageMeasurement.cpp#L154)로 측정이 끝난 행을 전달한다. 화면이 중간 결과를 [가져가면 대기열을 비우는데](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageInventoryTask.cpp#L101), [완료 시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageInventoryTask.cpp#L57) 이미 보낸 행까지 [잠금 안에서 다시 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageInventoryTask.cpp#L41)한다. [화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L617)도 같은 값을 다시 대입한다. 한 번도 중간 결과를 가져가지 않은 경우에는 대기열이 같은 키를 덮어쓴다.
- [arch_publish.cpp](probes/arch_publish.cpp)는 ZIP 한 개에 200곡을 넣고 실제 `StorageInventoryTask`를 실행했다. 첫 알림 직후 소비자가 대기열을 가져갈 수 있게 알림 콜백만 잠시 대기시켰다. 중간 200행과 완료 200행의 곡 ID·용량·세대·원본 식별자가 모두 같았다. 파일 내용을 두 번 읽은 것은 아니다.
- 중간에 보낸 ID를 추적하고, 완료 시에는 아직 전달하지 않았거나 값이 실제로 바뀐 행만 보낸다. [기존 제한 주기 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/storage_inventory_task_tests.cpp#L28)은 마지막에 별도 ID만 반환하므로, 실제 측정기처럼 전체 행을 반환하는 경우와 중간에 소비하지 않는 경우도 검사한다.

<a name="a16"></a>

## A16 · P3 · 코드 · 플레이 스킨의 보관 파일 일괄 읽기가 실행되지 않고 누락 파일은 두 번 찾는다

- [스테이지·배경·배너](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/PlaySkinSession.cpp#L770)를 쓰는 플레이 스킨에서는 [입력 크기 상한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L1421)이 `INT_MAX`다. 이 값으로 [일괄 읽기를 요청](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3225)하면 [실제 어댑터](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L202)가 `SIZE_MAX`와 다르다는 이유로 매 파일을 따로 읽고 즉시 반환한다. [보관 파일별 묶음 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L242)에 도달하지 않는다. 없는 배너 등 결과에 포함되지 않은 항목은 [개별 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3235)로 동일한 함수를 다시 호출한다. A05의 실패 진단 비용도 두 번 발생한다.
- [arch_skin.cpp](probes/arch_skin.cpp)에서 실제 자원 계획기와 ZIP 읽기 함수를 사용하고 게임 화면 어댑터의 유한 상한 분기를 계측용 콜백으로 연결했다. 스테이지와 배경을 같은 BMP에, 배너를 누락 경로에 연결한 결과 전달된 상한은 2,147,483,647, 읽기는 4회로 같은 그림 성공 2회, 누락 실패 2회였다. 실제 장면을 실행하지 않았으므로 분기 판정은 코드 근거로 분류했다.
- 개별 크기 제한을 지키는 일괄 읽기에서 같은 경로를 하나로 묶고, 이미 시도했으나 누락된 파일과 시도하지 않은 파일을 구분한다. [기존 일괄 읽기 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_resource_catalog_tests.cpp#L1594)에 실제 어댑터와 일부 누락, 같은 경로를 공유하는 참조를 추가한다.

<a name="a17"></a>

## A17 · P3 · 재현 · 이미 디코딩한 표지도 플레이 스킨 준비 중 원본을 다시 추출하고 해시한다

- [선곡·결정 화면과 공유하는 캐시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.h#L338)의 목적은 이미 준비한 이미지를 재사용하는 것이다. [화면이 제공하는 공유 키](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L284)를 [이미지 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ImageView.cpp#L641)에도 쓴다. 하지만 플레이 스킨은 [원본 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3223)와 [전체 바이트 해시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3247)를 마치고 나서 [공유 픽셀](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/skin/beatoraja/SkinResourceCatalog.cpp#L3263)을 확인한다. A16의 묶음 처리가 개선돼도 캐시 적중 시 읽기는 남는다.
- [arch_skin.cpp](probes/arch_skin.cpp)에서 동일한 계획을 두 번 만들었다. 두 번째는 호출 전 캐시 적중과 결과 픽셀 버퍼 공유를 모두 확인했는데도 원본 BMP를 두 참조에 대해 다시 읽었다. [결정 화면의 기존 방식](../../../src/skin/beatoraja/ResultSkinSession.cpp#L206)처럼 먼저 공유 키를 조회하고 필요한 크기와 형식을 확인한 다음 남은 항목만 읽는다. 원본이 바뀌면 새 키로 읽고 유효한 픽셀이 있을 때 파일 조회는 0회인지 검사한다.

<a name="a18"></a>

## A18 · P2 · 재현 · 일반 폴더와 그 안의 ZIP·TAR를 함께 정리하면 부모 폴더 용량이 크게 남는다

- 일반 폴더의 채보와 동영상 옆에 또 다른 곡이 든 ZIP이 있는 경우다. 부모와 ZIP 안 곡을 함께 선택하고 동영상 삭제를 적용한다. [일반 폴더의 총량](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageMeasurement.cpp#L106)에는 ZIP 자체의 파일 길이가 포함된다. [일반 폴더 변경량](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L584)에는 바깥 동영상 삭제만 들어가고 [보관 파일 처리 함수](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L307)은 내부 곡의 행만 받는다. [보관 파일 자체가 줄어든 양](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L764)은 전체 절약량에 반영되지만 부모 행의 변경량에는 빠진다.
- [화면이 보고서를 반영](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/StorageManagementScene.cpp#L414)하면 [부분 변경량이 유효한 것으로 적용](../../../src/storage/StorageMeasurementState.cpp#L70)돼 부모는 다시 측정할 집합에서 제외된다. 뒤따르는 [자동 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageApplicationIntegration.cpp#L221)도 [용량 갱신 통지](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartLibraryOperations.cpp#L188)를 생략한다.
- [arch_totals.cpp](probes/arch_totals.cpp)의 `measurements`에서 ZIP은 부모 298바이트가 삭제 후 293바이트로 계산됐으나 재측정하면 162바이트였다. TAR는 3,598 → 3,593바이트로 계산됐지만 실제 2,057바이트였다. 차이는 각각 보관 파일이 줄어든 131/1,536바이트이고 부모 자동 갱신은 모두 없었다. 내부 곡은 각각 9바이트로 일치했다. 같은 구성에서 외부 동영상만 빼면 부모는 예상대로 용량 미상으로 남았다.
- 바깥 폴더에는 보관 파일 자체의 전후 길이 차이를 정확히 한 번 더한다. 이를 확정할 수 없을 때는 부모를 미상 처리한다. 보관 파일 크기가 줄거나 늘거나 그대로인 경우에 대해 적용 직후 표시값과 직접 재측정 결과를 대조한다.

<a name="a19"></a>

## A19 · P3 · 측정 · 보관 파일 앞부분을 건드리지 않아도 모든 항목마다 진행 알림과 잠금이 발생한다

- [항목 처리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L663)가 선택·변경 여부와 무관하게 경로를 조립하고 커밋 진행 상황을 전달한다. [스케줄러](../../../src/storage/StorageWorkScheduler.cpp#L151)는 매번 공유 잠금 안에서 카운터와 현재 경로를 대입한다. [집계된 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L613)를 화면으로 보낼 때만 [100 ms 알림 제한](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageOptimizer.cpp#L142)이 적용된다.
- [arch_totals.cpp](probes/arch_totals.cpp)의 `progress`에서 ZIP 마지막 동영상 하나만 삭제했다. 앞에 다른 폴더의 텍스트 파일이 0/100/1,000개 있으면 보관 파일 콜백은 6/106/1,006회였고, 해당 폴더를 가리키는 콜백은 0/100/1,000회였다. 화면이 그 횟수만큼 다시 그려진다는 의미는 아니다. [무변경 구간의 데이터 복사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L568)는 생략된다.
- 일반 진행 상태는 [배치 완료](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L550)나 일정 간격에만 집계하고 단계 전환과 최종 결과는 즉시 전달한다. 항목별 취소 확인은 유지한다. 변경 대상 개수를 고정하고 무관한 앞부분만 늘려 알림 횟수와 동시 작업자의 잠금 대기를 비교한다.

<a name="a20"></a>

## A20 · P2 · 재현 · 첫 색인 작업만 취소해도 같은 ZIP을 기다리던 다른 요청까지 실패한다

- [백그라운드 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L257)과 [화면 이미지 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/view/ImageView.cpp#L401)처럼 취소 조건이 다른 두 요청이 아직 색인되지 않은 ZIP을 동시에 여는 경우다. [먼저 시작한 작업의 취소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L4174)가 일반 실패로 전달된다. [공유 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/archive/IndexBuildCoordinator.cpp#L80)는 성공과 실패만 구분한다. [대기자](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L4134)는 자기 콜백이 계속 진행을 허용해도 `Failed to index archive`와 함께 빈 결과를 받는다.
- [arch_cache.cpp](probes/arch_cache.cpp)의 `cancelFirst`에서 작은 정상 ZIP에 두 요청을 걸고 두 번째가 대기에 진입한 뒤 첫 번째만 취소했다. 첫 요청과 대기자가 모두 실패했고, 같은 파일을 바로 다시 요청하면 성공했다. 첫 작업을 취소하지 않은 대조군은 두 요청 모두 성공했다.
- 파일 자체의 실패와 개별 요청의 중단을 구분한다. 첫 요청만 중단되면 계속 진행할 대기자 한 명이 작업을 인계받는다. [기존 대기자 취소 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/archive_file_concurrency_tests.cpp#L2522)에 최초 작업 취소, 여러 대기자 중 일부의 동시 취소, 실제 읽기 실패가 전체에 전달되는 경우를 추가한다.

<a name="a21"></a>

## A21 · P3 · 측정 · 보관된 곡의 설명서를 처음 열 때 같은 디스크 인덱스를 연속으로 두 번 읽는다

- [선곡에서 설명서를 열면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicSelectScene.cpp#L4016) [한 작업자가 목록을 찾고 바로 첫 문서를 읽는다](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartReadme.cpp#L281). 앱 재시작 후 디스크 인덱스만 있으면 [목록 코드](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartReadme.cpp#L111)는 [모든 인덱스 레코드를 일회성 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L8857)해 문서 경로만 남긴다. 이어지는 [문서 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/library/ChartReadme.cpp#L196)가 [동일한 색인을 다시 복원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L4097)한다. A08과 달리 작업자가 하나여도 발생한다.
- [arch_cache.cpp](probes/arch_cache.cpp)의 `readme`에서 채보 한 장과 10바이트 설명서 한 개 외에 다른 폴더의 파일 1,000/4,000/16,000개를 넣었다. 디스크 인덱스만 남기고 처음 목록을 얻을 때 프로세스 CPU 시간은 2.3/9.9/46.0 ms, 이어 첫 문서를 읽을 때는 4.7/11.1/54.7 ms였다. 복원 완료 로그는 문서를 읽는 단계에서만 1회 발생했다. 메모리 인덱스가 생긴 뒤 목록 조회 7회 중앙값은 0.21/0.31/1.46 ms였다.
- 첫 문서를 곧바로 여는 흐름에서는 한 번 빌린 탐색용 인덱스를 두 단계가 공유하거나, 목록에서 찾은 항목으로 바로 읽을 수 있게 한다. 저장 공간 측정처럼 순회만 필요한 작업은 기존 방식으로 유지한다. 재시작·메모리 캐시 적중·설명서가 없는 경우의 레코드 방문량을 비교한다.

<a name="a22"></a>

## A22 · P2 · 측정 · 보관 파일을 정리할 때 복구용 DB 초기화만으로 13번 커밋한다

- [작업 DB](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveDb.h#L91)는 `synchronous=FULL`, `journal_mode=DELETE`로 시작한다. [초기화](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L210)가 테이블·인덱스 생성과 열 추가, 전체 행 갱신을 한 문자열로 넘기지만 [명시적 트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L227)은 이들이 끝난 다음에 시작한다. 이 단계는 [준비 상태로 게시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L1088)되기 전이며 아직 원본을 변경하지 않는다.
- [arch_journal.cpp](probes/arch_journal.cpp)는 독립 프로세스의 합성 `manifest.sqlite` 연결에서 SQLite의 문장 추적과 커밋 콜백을 집계했다. 채보 1개와 삭제 대상 1개인 ZIP·USTAR 모두 `CREATE TABLE control`부터 다음 `BEGIN IMMEDIATE` 전까지 커밋 13회, 준비 완료까지 누계 19회, 전체 29회였다. [제품의 배치 지표](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageArchiveTransaction.cpp#L547)는 각각 3회였다. 서로 다른 단위를 세는 지표이며 커밋 수를 실제 디스크 동기화 횟수로 환산하지 않았다.
- 초기 스키마에 필요한 열을 함께 정의하고 준비용 변경을 명시적 트랜잭션 하나로 묶는다. 준비 완료 시점과 이후 원본 변경에 필요한 동기화는 유지한다. [기존 배치 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/storage_archive_tests.cpp#L684)에 준비 단계 커밋 수와 도중 중단 시 원본 불변 검사를 추가한다.

<a name="a23"></a>

## A23 · P3 · 코드 · 캐시 정리가 시작돼도 결과를 버릴 이전 용량 측정을 계속한다

- [BMS 라이브러리 설정 화면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L1821)은 열릴 때 임시 미디어 용량을 측정한다. 측정 중 [정리 버튼](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneLayout.cpp#L2137)을 누르면 [정리 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsCacheMaintenance.cpp#L19)이 세대 번호를 올려 이전 [측정 결과를 폐기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsCacheMaintenance.cpp#L59)하지만 측정 스레드에 중단 요청을 보내지 않는다. [전체 캐시 순회](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/archive/TemporaryCache.cpp#L46)가 정리용 [크기 집계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/archive/TemporaryCache.cpp#L192)와 겹칠 수 있다.
- [기존 동시 실행 시험](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/settings_cache_maintenance_tests.cpp#L106)은 정리가 끝난 뒤에도 이전 측정이 남아 있으면 `running()`이 참임을 확인한다. 이 동안 설정의 [저장 공간 작업](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L154)과 [프로필 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsScene.cpp#L178)은 여전히 대기해야 한다.
- 정리를 시작할 때 더 이상 표시하지 않을 측정에만 중단을 요청한다. 정리 작업 자체가 [끝까지 실행되는 설계](../../../src/scene/SettingsCacheMaintenance.h#L12)는 유지한다. 측정이 중간에 멈추고 정리의 결과만 표시되며 다른 작업이 이전 측정을 기다리지 않는지 검사한다.

## 추가 확인과 제외

- [아카이브 스캔](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L2866)은 보관 파일별 선호도 값을 한 번 만들고 [각 채보 저장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ChartLibraryScanner.cpp#L2934)에 전달한다. 저장마다 [폴더 범위를 선형 검색](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L9822)한다는 가설은 [힌트가 없는 경우](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/ChartScanStore.cpp#L261)에만 해당해 일반 스캔의 문제로 세지 않았다.
- 디스크에서 복원한 인덱스가 최근 사용 시각 없이 즉시 퇴출된다는 가설은 [메타데이터 집계](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L563)에서 시각을 지정하므로 제외했다. [ZIP 중앙 디렉터리](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L995)도 재사용하므로 개별 이미지 요청마다 중앙 디렉터리를 통째로 읽는다고 가정하지 않았다.
- [곡 폴더 단독 해제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L10414)가 자료를 한꺼번에 모으는 동작은 현재 제품 호출처를 찾지 못했다. 실제 전체 해제의 [원본 인덱스 재검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L10916)는 [검증 요구](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/archive_file_concurrency_tests.cpp#L2463)가 있어 불필요한 작업으로 세지 않았다.
- [일반 폴더와 보관 파일을 혼합한 총합](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/storage/StorageMeasurement.cpp#L167)은 의도적으로 비워 둔다. [상위 폴더에 확정할 수 없는 용량을 표시하지 않는 동작](../../storage-management.md#L33)도 설계와 맞는다. A18은 실제로 틀린 용량 숫자가 남는 조건만 다룬다.
