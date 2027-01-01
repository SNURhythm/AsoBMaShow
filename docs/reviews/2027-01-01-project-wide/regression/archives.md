# ZIP 색인·압축 해제·복구

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg14"></a>
## RG14 · 업데이트 전후에 ZIP 검색을 멈추면 이미 저장된 앞부분이 계속 누락된다

**P1 · 회귀 · 실행**

105곡 중 100곡을 저장한 시점의 중단 상태와 v18 스키마를 만들었다. 업데이트 뒤 첫 ZIP 읽기에서 다시 중단하자 행 수는 0인데 재개 위치는 100이었다. 다음 정상 완료와 새로고침 모두 5곡만 남았다. 파서 세대가 달라져 보호는 해제했지만 재개 위치는 남은 탓이다. 업데이트나 두 번째 중단을 뺀 세 대조군과 명시적 재구축은 105곡이었다.

**수정과 검사**  교체 성공 전까지 기존 행을 유지한다. 지워야 한다면 같은 트랜잭션에서 해당 ZIP의 재개 위치도 초기화한다. 파일을 그대로 두고 두 차례 중단한 뒤 재시작·정상 완료·새로고침에서 행 수와 캐시 수가 105인지 확인한다.

[ChartLibraryScanner.cpp L2357](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L2357) · [ChartLibraryScanner.cpp L2519](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L2519) · [ChartLibraryScanner.cpp L2571](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L2571) · [ChartLibraryScanner.cpp L2645](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L2645)

재현 코드　[scan_resume.py](probes/scan_resume.py) · [관측값](probes/observations.md#scan-resume)

<a id="rg15"></a>
## RG15 · 파서 갱신 중 ZIP 뒤쪽의 읽기 오류가 이전에 성공한 색인까지 지운다

**P1 · 회귀 · 실행**

16곡씩 든 ZIP 두 개를 완전히 색인하고 v18 상태를 복원했다. 첫 ZIP의 12곡을 처리한 뒤 남은 읽기에 오류를 넣자 실패 정리가 기존 경로까지 삭제했다. 스캔은 완료·커밋으로 반환했지만 32곡 중 16곡만 남았다. 실험용 ZIP을 원래 바이트와 시각으로 돌려놓고 다시 스캔하면 32곡으로 복구됐다.

**수정과 검사**  새로 넣은 행과 이미 있던 행을 구분한다. ZIP별로 교체를 확정하기 전에는 이전 색인을 보존한다. 앞 묶음 쓰기 이후의 읽기 오류와 정상 재검색을 모두 검사한다. 원본 채보·점수 삭제와 구분한다.

[ChartLibraryScanner.cpp L842](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L842) · [ChartLibraryScanner.cpp L1725](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L1725) · [ChartLibraryScanner.cpp L1775](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L1775) · [ChartLibraryScanner.cpp L3240](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L3240)

재현 코드　[scan_resume.py](probes/scan_resume.py) · [관측값](probes/observations.md#scan-resume)

<a id="rg16"></a>
## RG16 · 압축 해제 완료 표시의 이름을 바꾸기 직전에 멈추면 복구가 막힌다

**P2 · 회귀 · 실행**

정상 압축 해제에서 만든 식별 정보로 미완료 표시와 `.asobmashow_unzip_complete.tmp`가 함께 있는 순간을 복원했다. 복구기가 임시 표시를 일반 색인에 없는 파일로 처리해 두 번 모두 폴더와 대기 행을 남겼다. 임시 표시가 없는 대조군은 정상 정리됐다. 두 경우 모두 원본 ZIP은 남았다.

**수정과 검사**  저널·원본과 일치하는 작업의 루트에 한해 임시 완료 표시의 종류와 내용을 확인한다. 일치하지 않는 파일은 보존한다. 이름 변경 전후 각각 두 번 복구해 재실행도 안전한지 검사한다.

[ArchiveUnzipRecovery.cpp L63](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ArchiveUnzipRecovery.cpp#L63) · [ArchiveUnzipRecovery.cpp L225](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ArchiveUnzipRecovery.cpp#L225) · [ArchiveFile.cpp L8643](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ArchiveFile.cpp#L8643)

재현 코드　[unzip_recovery.py](probes/unzip_recovery.py) · [관측값](probes/observations.md#unzip-recovery)

<a id="rg17"></a>
## RG17 · 같은 크기·수정 시각으로 교체한 ZIP의 사라진 곡이 재구축 뒤에도 남는다

**P2 · 회귀 · 실행**

`old.bms` 하나를 담은 ZIP을 같은 길이의 `new.bms`만 담은 ZIP으로 바꾸고 수정 시각을 복원했다. 재구축이 기존 상태에 경로를 추가하는 처리를 탔다. 새로고침과 추가 재구축 뒤에도 색인에는 두 곡, 캐시에는 한 곡이 남았다.

**수정과 검사**  명시적 재구축이 성공한 ZIP은 기존 경로와 새 경로를 대조해 사라진 항목을 정리한다. 기존 곡의 추가일, 사용 중단 시 이전 목록, 교체한 파일의 단일 경로를 검사한다.

[ChartLibraryScanner.cpp L1721](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L1721) · [ChartLibraryScanner.cpp L1775](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L1775) · [ChartLibraryScanner.cpp L2079](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L2079)

재현 코드　[scan_resume.py](probes/scan_resume.py) · [관측값](probes/observations.md#scan-resume)

<a id="rg18"></a>
## RG18 · 곡이 없을 때 수동 재구축도 0곡 캐시를 재사용한다

**P2 · 회귀 · 실행**

비솔리드 ZIP 안의 `old.txt`를 같은 길이의 `new.bms`로 교체하고 크기와 수정 시각을 유지했다. 곡과 솔리드 보관 파일이 모두 0개면 설정의 재구축이 첫 등록으로 분류된다. 같은 선택 조건을 적용한 일반 스캔은 계속 0곡, 직접 재구축한 스캐너는 1곡이었다. 이전 파서가 놓친 BOM 채보만 있어도 재현됐다.

**수정과 검사**  스캔 캐시·재개 상태까지 없을 때만 첫 등록 경로를 사용한다. 명시적 재구축은 0곡 캐시를 무시한다. 캐시가 있는 빈 목록과 완전히 새 목록의 재시작을 따로 검사한다.

[ChartLibraryOperations.cpp L320](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryOperations.cpp#L320) · [ChartLibraryOperations.cpp L358](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryOperations.cpp#L358) · [ChartLibraryScanner.cpp L1721](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ChartLibraryScanner.cpp#L1721)

재현 코드　[scan_resume.py](probes/scan_resume.py) · [관측값](probes/observations.md#scan-resume)

<a id="rg19"></a>
## RG19 · 긴 ZIP 이름은 출력 폴더가 비어 있어도 원본 유지 해제에 실패한다

**P2 · 회귀 · 실행**

파일명 한도가 255바이트인 환경에서 확장자 앞의 ASCII 238자는 성공했다. 239자는 완료 폴더를 재사용하는 모드에서만 실패했다. 사용 가능한 첫 후보를 찾은 뒤 확인한 선택적 후보에 공백과 해시 16자가 더해져 이름 제한을 넘었다.

**수정과 검사**  적절한 후보가 있을 때 다른 후보의 이름 길이 오류만 건너뛴다. 다른 입출력 오류를 무시하지 않는다. 경계 양쪽과 뒤쪽의 이미 완료한 폴더 재사용을 검사한다.

[ArchiveFile.cpp L11001](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ArchiveFile.cpp#L11001) · [ArchiveUnzipOperation.cpp L40](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ArchiveUnzipOperation.cpp#L40) · [StableHash.h L20](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/StableHash.h#L20)

재현 코드　[unzip_recovery.py](probes/unzip_recovery.py) · [관측값](probes/observations.md#unzip-recovery)

<a id="rg20"></a>
## RG20 · 저장 공간 정리 시작을 거절한 이유가 검사 중 표시에 가린다

**P3 · 회귀 · 정적**

라이브러리 스캔 도중 한 곡 검토를 열고 나머지 용량을 측정하는 동안 적용한다. 측정 취소 뒤 정리 예약이 거절되어도 진행 중 플래그가 남아 오류보다 폴더 검사 안내가 우선한다.

**수정과 검사**  취소 시 플래그를 동기화하고 적용 시작에 실패하면 검토와 남은 측정을 복원한다. 작업 중복으로 시작을 거부할 때 원인이 표시되는지 검사한다.

[StorageManagementScene.cpp L419](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/StorageManagementScene.cpp#L419) · [StorageManagementScene.cpp L645](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/StorageManagementScene.cpp#L645) · [ChartLibraryTaskService.cpp L110](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/library/ChartLibraryTaskService.cpp#L110) · [StorageApplicationIntegration.cpp L209](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/storage/StorageApplicationIntegration.cpp#L209)
