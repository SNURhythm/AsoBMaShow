# 저장 위치가 달라져도 과거 점수와 리플레이를 여는 방법

저장소를 고칠 때는 **열어 둔 프로필과 지금 찾은 파일이 같은 저장소에 속하는지** 먼저 확인한다. 예전 폴더가 안 보이는 상태에서 다른 루트의 동명 파일을 연결하거나 새 프로필로 덮으면 자료가 실제로 남아 있어도 접근하기 어렵다. 채보가 단순히 옮겨졌을 때는 새 위치에서 같은 채보임을 확인할 수 있다. 이 경우 기록 원본의 경로를 바꿀 필요가 없다.

이 문서의 현행 동작은 코드와 앞선 감사의 합성 사례를 근거로 한다. 아래의 수정안과 회귀 조건은 구현 전에 확인할 설계 기준이다.

## Android에서 기존 프로필과 곡 경로를 유지하는 순서

### Documents 루트 전환

[N15](../native.md#n15)에서 [앱의 경로 결정](../../../../src/AndroidNatives.cpp#L1253)은 SDL이 처음 얻은 외부 경로를 계속 사용할 수 있다. [Files 공급자](../../../../android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowDocumentsProvider.java#L49)는 요청마다 외부 경로를 조회한다. [애플리케이션 초기화](../../../../src/context.h#L592)는 시작 시점의 루트를 보관한다. 이후 개별 함수만 새 경로를 반환하게 하면 열려 있던 데이터베이스와 새로 여는 파일의 루트가 달라질 수 있다.

1. [공통 경로 규칙](../../../../src/Utils.cpp#L174)에 맞춰 앱과 공급자가 같은 결정을 사용한다. 기본은 `getExternalFilesDir(null)/Documents`이고 외부를 사용할 수 없을 때만 `getFilesDir()/Documents`를 쓴다. 이전 평면 배치에서 가져오거나 두 루트를 자동으로 합치지 않는다. [문서 ID](../../../../android/app/src/main/java/com/snurhythm/asobmashow/DocumentsPathPolicy.java#L35)는 루트 상대 경로라서 같은 ID만으로 물리 파일이 동일하다고 판단할 수 없다.
2. 실행 중 저장소가 바뀌면 이전 루트의 새 쓰기·스캔을 보류한다. 작업을 마치거나 안전한 복구 지점에 멈추고, 열린 DB와 파일 핸들을 닫은 뒤 같은 세션에서 루트를 일괄 전환한다. 닫거나 다시 여는 데 실패하면 해당 프로필을 일시적으로 사용할 수 없다고 알린다. 기존 요청의 상대 경로를 새 루트에 그대로 적용하지 않는다.
3. [활성 프로필](../../../../src/PlayerProfileManager.cpp#L642)과 [프로필 디렉터리](../../../../src/PlayerProfileManager.cpp#L521)를 같은 루트에서 다시 확인한다. [점수·리플레이 구성](../../../../src/PlayerProfileManager.cpp#L403)은 `profiles/<id>/scores.db`, `replays.db`, `replay/`를 한 묶음으로 다룬다. 내부에 같은 프로필 ID가 있어도 외부의 누락 파일을 내부 사본으로 채우지 않는다. 외부가 복귀할 때도 내부에 새로 생긴 자료를 지우지 않는다.
4. [저장 공간 복구용 디렉터리](../../../../src/storage/StorageApplicationIntegration.cpp#L110)는 Android 내부 비공개 위치에 둔다. 외부 매체에 속한 미완료 작업은 원래 대상의 접근과 식별을 확인할 때까지 보존한다. [공급자 정책](../../../../android/README.md#L27)에 따라 공개 Documents 안의 `db`와 `profiles`는 계속 읽기 전용으로 보인다.

[기존 경로 시험](../../../../tests/android_native_storage_paths_tests.py#L51)에 최초 성공 경로를 기억하는 SDL 대역을 추가한다. 내부·외부에 같은 이름과 서로 다른 점수·BRD를 둔 뒤 외부 연결, 분리, 재연결과 각 단계의 앱 재시작을 비교한다. 각 루트의 시도 ID, 파일 바이트, 활성 프로필, 복구 대상이 교차하지 않아야 한다. 실기기에서 프로필이 섞였는지는 확인되지 않았다.

### SAF 등록과 권한의 수명

[N21](../native.md#n21)의 [선택 결과](../../../../android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L823)에는 URI·표시 이름·직접 경로가 들어가고 영구 권한 취득 결과는 없다. [가상 폴더](../../../../src/AndroidNatives.cpp#L266)는 `@androidtree@/<URI에서 만든 ID>/<표시 이름>`이다. [채보 등록을 다시 읽을 때](../../../../src/repositories/ChartRepository.cpp#L1895)는 저장한 경로와 `ios_bookmark` 열의 URI를 네이티브 맵에 등록한다. 이 동작으로 운영체제의 읽기 권한까지 복원되지는 않는다. [기존 SAF 등록](../../../../android/README.md#L39)은 제한된 접근을 기본으로 쓰는 환경에서도 읽기 대상으로 남는다.

- **기존 등록**은 권한 지속 여부가 미확인인 상태에서 시작한다. 저장한 URI를 실제로 보유한 영구 읽기 권한과 대조하고 현재 접근 가능 여부를 따로 확인한다. 공급자 로딩·일시 중단은 재시도하고, 권한이 없으면 등록과 경로를 남겨 다시 연결할 수 있게 한다. 같은 트리를 다시 허용하면 기존 가상 루트로 연결한다. 표시 이름이 바뀌어도 키를 다시 만들지 않는다. 다른 트리를 고르면 명시적인 별도 등록으로 처리한다.
- **신규 선택**은 현재 실행 중 읽기와 재시작 후 접근을 구분해 전달한다. [N11](../native.md#n11)의 [직접 경로 분기](../../../../src/AndroidNatives.cpp#L1417)는 새 SAF 권한을 취득하지 않아도 된다. SAF가 필요한 경우에는 이미 부여된 권한을 먼저 확인한다. 일시 권한만 있으면 세션 사용이나 별도 복사를 제공하고 영구 등록과 [사운드 세트 설정](../../../../src/scene/SettingsSceneSkins.cpp#L234)을 자동 변경하지 않는다. 선택 결과 형식을 확장할 때는 줄바꿈이 가능한 마지막 경로 문자열과 새 권한 필드를 구별한다.
- **등록 제거**는 [N32](../native.md#n32)의 [DB 삭제가 성공한 뒤](../../../../src/scene/SettingsSceneTables.cpp#L695)에 처리한다. [현재 해제](../../../../src/library/ChartLibraryPlatform.cpp#L54)는 별도 보관 파일 참조만 다룬다. 이 경로를 유지하고 SAF는 다른 등록과 모든 프로필의 [저장된 사운드 세트 경로·북마크](../../../../src/AppSettingsStore.cpp#L933), 진행 중 스캔·재생을 함께 확인한다. 옛 등록은 저장된 참조로 사용처 목록을 재구성한다. 참조 확인을 끝낼 수 없으면 회수를 보류한다. 마지막 사용이 끝난 트리만 Java 색인·임시 별칭과 네이티브 등록에서 해제하고 해당 영구 권한을 반환한다. 늦게 끝난 스캔이 해제한 등록을 다시 게시하지 않게 한다.

[기존 폴더 선택 시험](../../../../tests/android_folder_picker_lifecycle_tests.py#L101)에 영구 권한 취득 실패, 기존 권한 재사용, 같은 URI를 쓰는 비활성 프로필을 추가한다. 폴더 하나를 제거한 후 재시작해 다른 프로필의 [선곡 사운드 세트](../../../../src/scene/MusicSelectScene.cpp#L352)가 열려야 한다. [N12](../native.md#n12)~[N14](../native.md#n14)의 캐시 수정은 기존 URI를 바꾸지 않고 완료된 목록만 게시하면 된다. [기존 일괄 스캔의 완료 검사](../../../../android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L3157)와 [정확한 철자 우선 및 모호한 일치 거부](../../../../android/app/src/main/java/com/snurhythm/asobmashow/ResourceDirectoryCache.java#L59)를 유지한다.

## 같은 원본을 다시 풀거나 옮긴 채보를 찾을 때

[Z04](../unzip.md#z04)의 합성 사례에서는 첫 시도가 남긴 `retry`가 정리된 뒤 완료본 `retry 2`가 있어도 첫 빈 이름에 새로 풀려 채보 색인이 16행에서 32행이 됐다. 늘어난 것은 경로별 색인 행이다. 시도 횟수나 점수가 복제됐다는 증거는 없다.

**재사용 결정.** [후보 이름 순회](../../../../src/ArchiveFile.cpp#L10999)에서 첫 빈 위치를 기억하되 기존 기본 이름, 2~100번, 해시 접미사가 붙은 후보까지 정해진 범위에서 검사한다. 원본을 보존하는 요청에서만 [키와 정규화한 원본 경로가 일치](../../../../src/ArchiveFile.cpp#L8605)하고 미완료 표시가 없는 완료본을 우선한다. 여러 완료본이 남았으면 기존 순서상 첫 일치본을 사용한다. 이미 생긴 사본에는 사용자 편집이 있을 수 있으므로 일괄 이동·삭제·병합하지 않는다. [원본 삭제를 요청한 일괄 작업](../../../../src/scene/ArchiveUnzipOperation.cpp#L350)은 계속 새로 푼다. [재사용 후 원본 삭제 금지 시험](../../../../tests/archive_unzip_operation_tests.cpp#L828)은 완료 표시가 모든 미디어의 현재 상태를 보증하지 않는 이유를 보여 준다.

**실제 채보 확인.** [Z05](../unzip.md#z05)와 [Z08](../unzip.md#z08)에서 [단일 작업의 추가 전용 스캔](../../../../src/scene/ArchiveUnzipOperation.cpp#L562)은 사라진 경로를 정리하지 않는다. 이후 [첫 DB 행을 자동 선택](../../../../src/scene/ArchiveUnzipOperation.cpp#L586)하면 이미 옮긴 채보가 선택될 수 있다. 재사용할 때는 그 출력 폴더에 한정해 읽기 성공을 확인한 뒤 실제 채보와 [기존 색인 행](../../../../src/ChartLibraryScanner.cpp#L534)을 대조한다. [접근 실패를 누락으로 보지 않는 처리](../../../../src/ChartLibraryScanner.cpp#L1432)를 유지하고, 사라진 것이 확실한 경로의 [채보 색인](../../../../src/repositories/ChartScanStore.cpp#L842)만 정리한다. 남은 곡이 없으면 자동 선택 경로를 비운다. 변경이 없을 때는 같은 행을 다시 쓰지 않는다.

**저장된 점수 연결.** [단곡 재생](../../../../src/replay/ChartReplayConsumer.cpp#L47)은 저장된 시도와 리플레이를 검증한 뒤 현재 선택 경로에서 채보를 준비한다. [채보 일치 검사](../../../../src/replay/ChartReplayConsumer.cpp#L73)는 저장된 SHA-256, MD5, 키 모드와 롱노트 모드를 대조한다. [식별 시험](../../../../tests/replay_setup_tests.cpp#L345)에는 MD5가 없는 형식에서 SHA-256과 키 모드를 사용하는 경우도 있다. 이 판정을 그대로 통과하는 새 위치만 재생 후보로 삼는다. 옛 기록의 경로, 원래 판정과 입력, BRD 및 IR 자료는 바꾸지 않는다. 동일한 제목이나 파일명만 일치하는 다른 채보는 자동으로 연결하지 않는다. [이동한 채보의 결과 열기 시험](../../../../tests/modern_result_recall_tests.cpp#L342)을 바탕으로 동일 바이트의 이동본과 내용이 다른 동명 파일을 대조한다. 파일을 못 찾으면 기록은 남기고 해당 재생의 불가 사유만 보여 준다. 재연결 과정에서 새 공식 기록이나 IR 제출을 만들지 않는다.

## 중단된 작업의 종류별 복구 기준

압축 해제, 일반 파일 정리, ZIP·TAR 내부 정리는 각각 다른 복구 기록을 사용한다. 같은 숫자 버전이라도 서로 대체할 수 없다.

### 압축 해제의 중단과 재시도

[Z09](../unzip.md#z09)의 [현재 정리 함수](../../../../src/library/ArchiveUnzipRecovery.cpp#L21)는 한 출력 폴더 전체를 지운 뒤에야 다음 정지 검사로 넘어간다. 중간에 정지할 수 있게 하면 일부 파일이 이미 사라진 채 다시 시작하는 경우가 생긴다. [복구 표](../../../../src/repositories/ChartRepository.cpp#L1831)는 `output_folder`를 기본 키로 쓰고 `archive_path`, `archive_key`, `delete_original`을 저장한다. 행별 형식 버전이나 삭제 진행 위치는 없다. [미완료 표시](../../../../src/ArchiveFile.cpp#L11055)와 [완료 표시](../../../../src/ArchiveFile.cpp#L11187)는 각각 첫 두 줄에 원본 키와 경로를 둔다.

| 다시 열었을 때의 근거 | 보존하면서 처리하는 방법 |
| --- | --- |
| 완료 표시가 복구 행과 일치 | 완료 표시가 우선한다. 남은 미완료 표시만 정리하고 출력 폴더를 색인한다. 이미 삭제한 원본의 색인 정리는 `delete_original`과 실제 부재가 함께 확인될 때만 한다. |
| 원본과 출력의 소속이 확인되고 미완료 표시가 일치 | 제한된 수의 항목마다 정지를 확인한다. 정지하면 표시와 행을 남긴다. 재시작할 때 남은 항목을 다시 열거하고 원본과 출력의 일치 여부를 다시 확인한다. 미완료 표시를 먼저 지우거나 열거 순번을 영구 커서로 쓰지 않는다. |
| 이전의 한 줄짜리 `1` 표시, 키만 남은 표시, 경로 불일치 | [기존 시험](../../../../tests/archive_unzip_operation_tests.cpp#L627)처럼 원본이 있을 때 출력과 행을 보존하고 자동 정리를 보류한다. 부족한 정보를 현재 폴더 이름으로 채우지 않는다. |
| 원본의 상위 저장소에 접근할 수 없음 | 누락 판단을 보류하고 접근이 회복된 뒤 다시 검사한다. |
| 접근 가능한 저장소에서 원본 부재가 확정됐고 출력이 미완료이거나 소속을 확인할 수 없음 | [기존 부재 처리](../../../../tests/archive_unzip_operation_tests.cpp#L718)를 유지한다. 출력은 남겨 일반 스캔에서 찾을 수 있게 하고 해당 복구 행만 정리한다. |

[현재 복구 흐름](../../../../src/library/ArchiveUnzipRecovery.cpp#L123)은 행과 표시를 비교한다. 이 둘의 일치만으로 현재 같은 경로의 원본이 교체되지 않았다고 단정할 수 없다. 정리 재개 시에는 [원본 식별자](../../../../src/ArchiveFile.cpp#L10905)도 다시 대조한다. 일치 여부가 불분명하거나 다른 파일이 섞였다는 근거가 있으면 자동 삭제를 보류한다. iOS에서 컨테이너가 이동했으면 [기존 경로 복원](../../../../src/repositories/ChartStorageIdentity.cpp#L136)과 [가장 최근 행의 키·삭제 플래그 보존](../../../../src/repositories/ChartRepository.cpp#L1804)을 따른다.

[Z01](../unzip.md#z01)은 복구 행의 반복 읽기만 줄이는 항목이다. 작업 잠금 아래에서 목록을 한 번 읽고 [경로 별칭과 미완료 표시 확인](../../../../src/ChartLibraryScanner.cpp#L109)을 유지한다. 다음 작업으로 목록을 넘기지 않는다. [색인 커밋 뒤 복구 행 정리](../../../../src/library/ArchiveUnzipRecovery.cpp#L168)가 끝나기 전에 다시 중단하는 경우와 [기존 복구 후 재시도](../../../../tests/archive_unzip_operation_tests.cpp#L505)보다 먼저 재시도하는 경우를 나눠 검증한다. 두 번째 복구에서 앞서 처리한 행을 다시 적용하거나 보존한 원본을 지우면 실패다.

### 일반 파일 정리의 JSON

[A01](../archive.md#a01)·[A03](../archive.md#a03)·[A13](../archive.md#a13)은 원본을 검사하는 횟수와 시점에 관한 수정이다. [현재 저널](../../../../src/storage/StorageFileTransaction.cpp#L113)은 일반 처리를 v1로, 이미 존재하는 검증된 대상을 재사용하는 처리를 v2로 쓴다. [읽기](../../../../src/storage/StorageFileTransaction.cpp#L180)는 v1에서 `reuse`가 없으면 거짓으로 보고 v2에서는 참이어야 한다. 두 형식 모두 파일 식별 정보, 해시, 작업 경로와 단계가 필요하다. [복구 대상](../../../../src/storage/StorageFileTransaction.cpp#L541)은 게시된 JSON이다.

수정안에서는 [검토용 변경 시각](../../../../src/storage/StorageDirectoryInventory.cpp#L210)을 채보 외에 후보 미디어와 재사용 대상에도 수집한다. 이 값은 새 검토와 적용 사이에서만 사용한다. 이전 JSON에 없는 필드를 필수로 만들지 않는다. [커밋 전 중단](../../../../src/storage/StorageFileTransaction.cpp#L258)은 소유한 백업으로 원본을 되돌리고, v2에서 원래 존재하던 대상은 제거하지 않는다. [커밋 후](../../../../src/storage/StorageFileTransaction.cpp#L246)에는 확정 결과를 유지하고 검증된 잔여물만 정리한다. [컨테이너 이동 시험](../../../../tests/storage_file_transaction_tests.cpp#L230)에 두 버전과 원본 이동 직전·직후 중단을 조합해 같은 경로의 다른 파일이 보존되는지 확인한다.

### ZIP·TAR 정리의 SQLite

[A22](../archive.md#a22)의 13회 커밋은 새 `manifest.sqlite`를 준비하는 단계에서 측정됐다. [초기 테이블과 열 생성](../../../../src/storage/StorageArchiveTransaction.cpp#L210)만 명시적 트랜잭션으로 묶으면 최종 v3 구조가 같으므로 이 항목 자체에는 이관이 필요 없다. [준비 완료 동기화](../../../../src/storage/StorageArchiveTransaction.cpp#L239)와 [DB를 닫은 뒤 준비 폴더를 게시하는 순서](../../../../src/storage/StorageArchiveTransaction.cpp#L1088)는 유지한다. [A14](../archive.md#a14)의 USTAR 처리에서도 불필요한 데이터 CRC 순회만 줄인다. ZIP의 데이터 CRC, TAR의 [헤더 체크섬](../../../../src/storage/StorageArchive.cpp#L546), [교체 조각별 검증](../../../../src/storage/StorageArchiveTransaction.cpp#L1034)은 각각 유지한다.

[기존 복구 진입점](../../../../src/storage/StorageArchiveTransaction.cpp#L1116)은 준비 중·정리 전용 디렉터리를 따로 처리하고, 게시된 저널은 `control.version`과 `ready`, `started`를 읽는다. 준비와 시작이 모두 확인되면 다음 분기를 보존한다.

| 형식 | 기존 코드가 사용하는 근거 |
| --- | --- |
| v1 | [이전 범위별 해시와 redo의 before·after](../../../../src/storage/StorageArchiveTransaction.cpp#L307)를 한 번 검증한 뒤 [기존 전환 절차](../../../../src/storage/StorageArchiveTransaction.cpp#L341)로 v2 메타데이터를 기록한다. |
| v2 | 원본 장치와 파일 번호, 원래 길이 또는 해당 단계의 최종 길이, `source_stamp`를 확인한다. [redo.bin](../../../../src/storage/StorageArchiveTransaction.cpp#L363)의 한정된 구간을 저장된 조각과 대조한다. |
| v3 | [실제 길이 source_size](../../../../src/storage/StorageArchiveTransaction.cpp#L352)와 변경 표식을 확인하고 [작업 크기 working_size](../../../../src/storage/StorageArchiveTransaction.cpp#L398)와 [재배치 단계](../../../../src/storage/StorageArchiveTransaction.cpp#L606)를 사용한다. |

초기화 비용을 낮출 때 기존 작업 DB를 새 빈 DB로 다시 만들지 않는다. [재개 호출](../../../../src/storage/StorageArchiveTransaction.cpp#L1153)은 새 정리 정책을 넘기지 않으므로 승인한 변경만 마무리한다. [저장소 설명](../../../storage-management.md#L304)의 v1 예외를 새 작업으로 확대하지 않는다. 새 작업은 변경 없는 앞부분과 삭제한 페이로드를 건너뛰고, 완료 시 전체 아카이브를 재검사하지 않는다. 버전이 없거나 지원 범위를 벗어났거나 마지막 동기화 이후 원본 상태가 모호하면 추측해 계속 쓰지 않고 원본과 저널을 보존한다.

[현행 중단 시험](../../../../tests/storage_archive_tests.cpp#L1166)은 재개 가능한 지점과 쓰기·길이 변경 직후의 모호한 상태를 구별한다. 여기에 이전 작성기가 남긴 것과 같은 **버전별 열과 실제 단계**를 갖춘 작은 합성 저널을 추가한다. v3에서 버전 숫자만 낮춘 사례는 대조군으로 충분하지 않다. 준비 중단 시 원본 불변, 게시 후 재개 시 미디어 재인코딩 없음, 채보 바이트 보존, 재차 복구 시 변경 없음까지 확인한다. 모든 구버전 작성기의 실물 저널이 현재 코드에서 끝까지 복구되는지는 이번 코드 대조로 확인하지 못했다.

## 오래된 음원과 스킨 참조

[A06](../archive.md#a06)에서 [크기 제한을 두고 읽는 함수](../../../../src/ArchiveFile.cpp#L10083)는 확장자가 붙은 모든 요청에 음원 확장자 대체를 시도한다. 표지가 없을 때 동명 WAV가 반환되는 문제를 고치면서 여기서 대체를 통째로 제거하면 [개별 음원 디코더](../../../../src/audio/decoder.cpp#L388)가 같은 동작에 의존하는 경우까지 영향을 받는다. [기존 미리듣기 시험](../../../../tests/archive_file_concurrency_tests.cpp#L1270)은 `#PREVIEW`가 `music.wav`를 가리켜도 실제 ZIP의 `music.ogg`를 찾아야 한다고 명시한다.

이미지와 문서는 음원 확장자로 대체하지 않는다. 음원 읽기는 [일괄 키음 조회](../../../../src/audio/Jukebox.cpp#L2800)처럼 요청한 이름을 먼저 찾고 기존 오디오 확장자 순서를 적용한다. 미리듣기·개별 디코딩·일괄 재생을 함께 대조한다. [변환 후에도 채보의 WAV 참조를 남기는 사례](../../../../tests/storage_archive_tests.cpp#L1177)처럼 FLAC만 존재하는 경우도 읽혀야 한다. BMS 본문을 수정하면 채보 식별값도 달라지므로 리소스를 찾는 단계에서 해결한다.

[N17](../native.md#n17)의 [Android 파일 브리지](../../../../src/PlatformDocumentHandoff.cpp#L1336)는 원래 표시 이름을 전달하지 않아 [기본 패키지 이름](../../../../src/scene/GameplaySkinSettingsController.cpp#L56)이 `Imported Skin`으로 고정된다. [저장된 스킨 설정](../../../../src/AppSettingsStore.cpp#L202)은 패키지 디렉터리와 상대 경로를 선택·옵션 키로 쓴다. 과거 설치의 원래 파일명을 일괄 추정할 수 없다.

새로 가져오는 파일에서만 표시 이름을 임시 경로와 분리해 전달한다. [기존 정규화](../../../../src/scene/GameplaySkinSettingsController.cpp#L78)와 [충돌 시 교체 확인](../../../../src/scene/GameplaySkinSettingsController.cpp#L514)을 유지한다. 과거 `Imported Skin` 폴더에 연결된 모든 프로필의 선택과 옵션은 그대로 둔다. 유효한 이름이 없으면 [기존 대체 이름](../../../../tests/gameplay_skin_settings_tests.cpp#L610)을 계속 사용한다. [서로 다른 이름의 설치 시험](../../../../tests/gameplay_skin_settings_tests.cpp#L781)에 기존 패키지가 선택된 상태를 더해 두 신규 패키지와 구형 선택이 재시작 후에도 공존하는지 확인한다.

## 현재의 유실 위험과 수정 후 호환성 구분

다음 항목의 호환성 위험이 낮다는 평가는 과거 자료를 별도 변환하지 않고 고칠 수 있다는 뜻이다. **현재 자료가 사라질 수 있는 오류의 수정 우선순위는 높다.**

- [A02](../archive.md#a02)·[A03](../archive.md#a03)·[N04](../native.md#n04)는 다음 삭제와 이동의 범위를 좁힌다. [내부 파일의 부모 경로를 기준으로 한 측정](../../../../src/storage/StorageArchiveMeasurement.cpp#L78)과 검토·적용 범위를 일치시키고, [폴더 이동](../../../../android/app/src/main/java/com/snurhythm/asobmashow/ChartFolderImport.java#L253)은 검증해 복사한 항목만 제거한다. 마지막 목록 뒤 추가된 파일은 남겨야 한다. 삭제가 이미 끝난 미디어의 원래 바이트는 색인과 점수만으로 복원할 수 없다.
- [N16](../native.md#n16)·[N23](../native.md#n23)~[N25](../native.md#n25)는 BRD와 프로필 내보내기의 표시·대상 보호·결과 처리에 관한 항목이다. [검증한 리플레이 사본](../../../../src/replay/ReplayFileActionService.cpp#L193)의 이름·내용·수명을 그대로 넘긴다. [대상 열기](../../../../android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1318)에서 독점 쓰기를 보장할 수 없으면 별도 새 대상을 쓰고, 다른 쓰기가 확인된 대상은 취소 시에도 비우지 않는다. [닫기 오류](../../../../android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1364)와 열기 실패는 취소·성공과 구분한다. [기존 공유 시험](../../../../tests/record_file_actions_tests.cpp#L105)에 실패 후 원본 재공유와 결과 바이트 비교를 더한다.
- [N26](../native.md#n26)은 [Android 복사](../../../../android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L2840)와 [iOS 복사](../../../../src/iOSNatives.mm#L2914)의 전송 길이 문제다. 제공된 길이를 신뢰할 수 있을 때 실제 복사량을 대조한다. 크기를 모르는 정상 문서는 기존 상한 내에서 복사하고 [프로필 형식 검사](../../../../src/ProfileArchive.cpp#L935)로 넘긴다. [v1·v2에는 BRD 본문이 포함되지 않는 규칙](../../../../src/ProfileArchive.cpp#L1394)을 유지한다. 이 두 형식에서 BRD가 없다는 사실만으로 전송이 잘렸다고 판정하지 않는다. 합성 사례가 확인한 것은 짧은 임시 사본의 전달까지다. 잘린 프로필이 설치됐거나 과거 기록이 무효화됐다는 결론은 낼 수 없다.
- [L02](../library.md#l02)·[L03](../library.md#l03)·[A18](../archive.md#a18)은 [화면의 측정값](../../../../src/scene/StorageManagementScene.cpp#L617)과 [용량 차이 반영](../../../../src/storage/StorageMeasurementState.cpp#L70) 오류다. 미측정 항목과 검토 실패를 구분하고 불확실하면 다시 측정한다. 프로필과 복구 저널을 이관할 이유가 없다.
