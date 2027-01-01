# 음악 플레이어·오디오·내보내기

[검토 요약과 분류 기준](README.md) · [전체 목록](index.md) · [재현 방법](probes/README.md)

코드 링크는 검토한 앱 버전 `62287429`에 고정했다. 각 항목의 마지막 문단은 후속 수정안과 확인할 동작이다.

<a id="rg60"></a>
## RG60 · 반복을 끄고 마지막 곡이 끝나면 재생 버튼으로 다시 들을 수 없다

**P2 · 회귀 · 모의**

네이티브 정지는 열린 곡을 처음으로 되감지만 자연 종료 처리는 서비스의 현재 곡만 비운다. UI는 열린 스트림이 있어 재개를 요청하고 서비스는 곡 정보가 없어 거절한다. 같은 정지 모형에서 이전 재개는 성공했고 현재는 실패했다. 행을 다시 선택하면 재생할 수 있다.

**수정과 검사**  자연 종료와 일반 정지에서 열린 스트림과 현재 곡을 함께 유지하거나 함께 닫는다. 단일 곡 종료 뒤 재생 버튼과 빈 큐 재개 차단을 검사한다.

[MusicPlayerService.cpp L1116](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1116) · [MusicPlayerService.cpp L1356](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1356) · [MusicPlayerScene.cpp L3996](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MusicPlayerScene.cpp#L3996) · [iOSNatives.mm L5319](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/iOSNatives.mm#L5319)

재현 코드　[media_transport.py](probes/media_transport.py) · [관측값](probes/observations.md#media-transport)

<a id="rg61"></a>
## RG61 · 새 스트림을 연 다음 재생에 실패하면 A의 제목으로 B가 들린다

**P2 · 회귀 · 모의**

A를 멈춘 뒤 B를 여는 데는 성공하고 배속 적용이나 포커스 획득만 실패한다. 네이티브 쪽에 아무 스트림이나 열려 있으면 A를 유지한다. 모의 재개 결과 실제 스트림은 B, 보유 곡은 A였다. 커서와 영상은 A에 남을 수 있다. 교체 전 실패와 다르다.

**수정과 검사**  스트림을 실제 교체했는지 추적한다. 교체했다면 B로 상태를 통일하거나 닫고 A를 다시 준비한다. 동기·비동기 양쪽에서 재개 후 소리·제목·커서·다음 곡을 검사한다.

[MusicPlayerService.cpp L1650](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1650) · [MusicPlayerService.cpp L1668](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1668) · [MusicPlayerService.cpp L1497](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1497) · [AsoBMaShowActivity.java L1687](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1687) · [AsoBMaShowActivity.java L1911](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1911)

재현 코드　[media_transport.py](probes/media_transport.py) · [관측값](probes/observations.md#media-transport)

<a id="rg62"></a>
## RG62 · 원본 목록과 지금 재생 중 목록을 연달아 편집하면 다음 곡을 건너뛴다

**P2 · 회귀 · 모의**

A·B·C·D에서 A를 재생하고 원본에서 D를 한 칸 올린 뒤 지금 재생 중에서 C를 한 칸 올려 순서를 되돌린다. 큐 항목 ID를 새로 만들어 A가 분리된 것으로 처리된다. 같은 최종 순서인데 이전에는 B, 지금은 C가 다음 곡이다.

**수정과 검사**  원본 행이 같은 항목의 큐 ID를 유지한다. 재생 중·준비 중인 곡의 다음 위치를 두 화면에서 확인한다. 같은 곡을 여러 번 넣은 경우도 개별 항목을 구분한다.

[MusicPlaylist.cpp L133](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlaylist.cpp#L133) · [MusicPlaylist.cpp L190](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlaylist.cpp#L190) · [MusicPlayerScene.cpp L3686](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MusicPlayerScene.cpp#L3686) · [MusicPlayerService.cpp L882](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L882)

재현 코드　[media_queue.py](probes/media_queue.py) · [관측값](probes/observations.md#media-queue)

<a id="rg63"></a>
## RG63 · 큐 저장에 한 번 실패하면 이후 추가에 성공해도 삭제한 곡이 복구된다

**P2 · 회귀 · 모의**

A·B에서 B를 뺄 때의 DB 쓰기만 거절하고 다음 C 추가를 허용했다. 메모리에서 먼저 제거한 뒤 다음 저장은 한 행만 추가한다. 성공 표시와 화면은 A·C인데 저장된 큐는 A·B·C였다. 이전에는 두 목록이 A·C로 일치했다.

**수정과 검사**  교체 저장이 성공해야 메모리를 확정하거나 미저장 상태를 표시하고 한 행 추가 전에 재동기화한다. 실패 직후의 안내와 다음 추가·재개방 뒤 순서를 확인한다.

[MusicPlayerService.cpp L331](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L331) · [MusicPlayerService.cpp L875](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L875) · [MusicPlayerService.cpp L899](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L899) · [MusicPlaylistRepository.cpp L2098](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/repositories/MusicPlaylistRepository.cpp#L2098)

재현 코드　[media_queue.py](probes/media_queue.py) · [관측값](probes/observations.md#media-queue)

<a id="rg64"></a>
## RG64 · MP4 복사에 실패해도 최종 파일명으로 불완전한 영상이 남는다

**P2 · 회귀 · 모의**

하드 링크를 거절하도록 설정하고 테스트 프로세스의 파일 크기 한도만 낮췄다. 4,096바이트 중 1,024바이트에서 복사 실패를 반환했다. 작업 폴더 정리 후에도 출력 폴더에 최종 이름의 MP4가 남았다. 같은 공개 함수를 단곡·코스 모두 사용한다.

**수정과 검사**  대상 볼륨의 전용 임시 위치에 쓰고 닫기·취소를 확인한 뒤 기존 이름을 교체하지 않는 방식으로 이동한다. 쓰기 실패와 이름 충돌 시 기존 파일과 원본 BRD를 보존하고 실패한 새 파일만 정리한다.

[ReplayExportWorkspace.h L95](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayExportWorkspace.h#L95) · [ReplayExportWorkspace.h L182](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayExportWorkspace.h#L182) · [ReplayVideoExporter.cpp L4469](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L4469) · [ReplayVideoExporter.cpp L4776](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L4776)

재현 코드　[media_publish.py](probes/media_publish.py) · [관측값](probes/observations.md#media-publish)

<a id="rg65"></a>
## RG65 · 공용 임시 폴더를 쓰는 Linux에서 두 번째 사용자의 영상 내보내기가 막힌다

**P2 · 회귀 · 모의**

첫 작업 뒤 소유자 전용 상위 폴더가 고정된 이름으로 남는다. 같은 임시 경로에서 소유자 비교값만 바꿔 다음 작업을 시작하자 캐시 접근 단계에서 거절됐다. 두 사용자가 동시에 실행할 필요가 없다. 실제 OS 계정을 전환하지 않았다.

**수정과 검사**  사용자 전용 캐시나 UID별 상위 디렉터리를 쓴다. 소유권·권한과 작업 잠금 검사는 유지한다. 서로 다른 사용자 두 명의 순차 작업과 동시 작업을 검사한다.

[ReplayVideoExporter.cpp L485](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L485) · [ReplayVideoExporter.cpp L4363](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L4363) · [ReplayExportWorkspace.h L41](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayExportWorkspace.h#L41) · [ReplayExportWorkspace.h L118](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayExportWorkspace.h#L118) · [Utils.cpp L174](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/Utils.cpp#L174)

재현 코드　[media_publish.py](probes/media_publish.py) · [관측값](probes/observations.md#media-publish)

<a id="rg66"></a>
## RG66 · 하드 링크를 허용하지 않는 Windows·Linux 저장소에서 결과 PNG를 저장할 수 없다

**P2 · 회귀 · 모의**

일반 파일 쓰기가 가능한 출력 폴더에서 새 이름으로 임시 PNG를 만들고 Windows·Linux 분기의 하드 링크 생성만 거절했다. 최종 저장에 실패했다. 일반·연습 결과 사진과 영수증이 이 경로를 공유한다. 실제 외장 볼륨에서의 실행은 하지 않았다.

**수정과 검사**  이미 같은 볼륨에 있는 임시 파일을 대상이 없을 때만 이동하는 OS 기능으로 공개한다. 하드 링크 미지원과 이름 충돌을 구분하고 기존 파일이 교체되지 않는지 검사한다.

[ImageExportPath.h L68](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/rendering/ImageExportPath.h#L68) · [PngStripWriter.h L62](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/rendering/PngStripWriter.h#L62) · [ResultImageExporter.cpp L614](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ResultImageExporter.cpp#L614) · [ResultScene.cpp L3298](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/ResultScene.cpp#L3298)

재현 코드　[media_publish.py](probes/media_publish.py) · [관측값](probes/observations.md#media-publish)

<a id="rg67"></a>
## RG67 · OS 기본 출력을 바꾸면 미리듣기와 연주가 다른 장치로 나간다

**P2 · 회귀 · 모의**

장치 A와 B가 연결된 상태에서 공용 출력을 기본 장치 A로 연다. 앱을 유지한 채 기본값을 B로 바꾸고 선곡한다. 미리듣기가 기본 장치를 다시 해석해 B로 갔고 공용 연주는 A에 남았다. 이전에는 둘 다 A였다.

**수정과 검사**  공용 스트림이 유효하면 실제 장치 ID를 공유하거나 두 출력을 함께 전환한다. 실행 중 기본값 변경과 명시적 사용자 선택을 구분해 검사한다.

[AudioBackend.cpp L894](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/AudioBackend.cpp#L894) · [AudioBackend.cpp L697](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/AudioBackend.cpp#L697) · [PreviewStreamPlayer.cpp L301](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/PreviewStreamPlayer.cpp#L301) · [AudioDeviceManager.cpp L118](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/AudioDeviceManager.cpp#L118)

재현 코드　[media_route.py](probes/media_route.py) · [관측값](probes/observations.md#media-route)

<a id="rg68"></a>
## RG68 · Android에서 자동 넘김이 실패하면 소리가 멈춰도 포커스와 알림이 남는다

**P2 · 회귀 · 모의**

A가 끝나고 B 준비가 네이티브 교체 전에 실패한다. 열린 A가 있다는 이유로 정지 처리를 생략해 모의 재생은 0인데 전환 중 표시가 1로 남았다. Java 쪽은 이 표시가 있는 동안 포커스 반환과 서비스 갱신을 보류한다. 실제 Android 알림은 검사하지 않았다.

**수정과 검사**  곡 정보 보존과 전환 종료를 분리한다. 재생이 끝났다면 포커스와 포그라운드 상태를 정리한다. 이전 곡이 아직 재생 중인 경우와 자연 종료한 경우를 비교한다.

[MusicPlayerService.cpp L1638](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1638) · [MusicPlayerService.cpp L1667](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1667) · [NativePcmMusicPlayer.java L141](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/NativePcmMusicPlayer.java#L141) · [AsoBMaShowActivity.java L1716](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/android/app/src/main/java/com/snurhythm/asobmashow/AsoBMaShowActivity.java#L1716)

재현 코드　[media_transport.py](probes/media_transport.py) · [관측값](probes/observations.md#media-transport)

<a id="rg69"></a>
## RG69 · 90도 회전한 스킨 영상이 원래 비율을 유지하지 못한다

**P3 · 회귀 · 정적**

Beatoraja 스킨 동영상은 회전 전의 부호화 크기로 배치 영역의 종횡비를 정한 뒤 UV만 회전한다. 90도·270도 회전에서는 폭과 높이가 바뀌어 영상과 표시 영역이 어긋난다. 연주 BGA는 표시 크기를 전달해 이 조건이 다르다.

**수정과 검사**  디코드 용량은 부호화 크기로, 배치와 비율은 회전을 반영한 표시 크기로 계산한다. 가로·세로 회전과 0도 대조군을 같은 목적 영역에 맞춰 검사한다.

[VideoPlayer.cpp L45](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/video/VideoPlayer.cpp#L45) · [VideoPresentation.h L17](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/video/VideoPresentation.h#L17) · [SkinMovieCatalog.cpp L438](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/beatoraja/SkinMovieCatalog.cpp#L438) · [SkinDestinationEvaluator.cpp L144](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/skin/beatoraja/SkinDestinationEvaluator.cpp#L144)

<a id="rg70"></a>
## RG70 · 준비 중인 곡을 삭제하면 준비 후 커서가 이전 곡으로 돌아간다

**P2 · 회귀 · 모의**

A·B·C·D에서 A를 듣다 C를 누르고 준비 중에 C를 지운다. C가 재생되지만 새 커서는 A에 있고 다음 곡이 B가 됐다. 이전에는 C가 빠진 위치에서 D로 진행했다. 준비 중 갱신한 큐와 완료 시점의 커서가 다르다.

**수정과 검사**  삭제된 곡의 후속 위치를 준비 요청과 함께 보존하거나 준비를 취소하고 A를 계속 재생한다. 완료 전후 삭제와 실패 모두에서 소리와 커서·다음 곡이 일치하는지 검사한다.

[MusicPlayerScene.cpp L3928](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MusicPlayerScene.cpp#L3928) · [MusicPlayerService.cpp L1535](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1535) · [MusicPlayerService.cpp L1452](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/MusicPlayerService.cpp#L1452) · [MusicPlayerScene.cpp L3584](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/scene/MusicPlayerScene.cpp#L3584)

재현 코드　[media_queue.py](probes/media_queue.py) · [관측값](probes/observations.md#media-queue)

<a id="rg71"></a>
## RG71 · 기본 출력 전환 실패 뒤 원래 장치 대신 실패한 장치를 다시 연다

**P2 · 회귀 · 모의**

자동 선택·48kHz로 A 사용 중 기본값을 B로 바꾸고 B만 열기를 거절한다. 같은 설정을 재적용하면 A를 닫고 B를 연다. 복원도 실제 ID 대신 빈 요청 ID를 전달해 B를 다시 열고 출력이 멈췄다. 이전에는 A를 유지했다. RG67은 미리듣기만 달라지는 별도 경로다.

**수정과 검사**  복원 시 유효한 이전 실제 장치 ID를 먼저 사용한다. 영속 설정의 자동 선택은 유지한다. B→A 순으로 한 번씩 열고 원래 오디오가 복귀하는지 검사한다.

[AudioDeviceManager.cpp L118](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/AudioDeviceManager.cpp#L118) · [SharedAudioOutput.cpp L273](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/SharedAudioOutput.cpp#L273) · [ApplicationAudio.cpp L43](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/ApplicationAudio.cpp#L43) · [AudioBackend.cpp L892](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/audio/AudioBackend.cpp#L892)

재현 코드　[media_route.py](probes/media_route.py) · [관측값](probes/observations.md#media-route)

<a id="rg72"></a>
## RG72 · 영상의 마지막 복사에 MP4 한 벌의 추가 공간이 필요하고 중간에 취소할 수 없다

**P2 · 회귀 · 정적**

캐시와 출력이 공간을 공유하면서 하드 링크는 불가능하면 인코딩 후 MP4 두 벌이 동시에 필요하다. 예를 들어 WAV 24MiB·MP4 200MiB이면 전에는 224MiB로 가능했지만 마지막 복사 시 400MiB가 필요하다. 추산값이다. 단일 복사 호출 중에는 취소를 관찰하지 않아 최종 파일이 만들어진 뒤 취소로 표시될 수 있다.

**수정과 검사**  출력과 같은 볼륨의 앱 전용 영역에서 영상만 준비해 이동한다. 불가피한 복사는 남은 공간을 확인한 뒤 작은 단위로 취소 가능하게 한다. Android의 공개 Documents 아래에는 준비 파일을 두지 않는다. RG64의 실패 정리도 함께 검사한다.

[ReplayVideoExporter.cpp L4403](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L4403) · [ReplayVideoExporter.cpp L4469](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L4469) · [ReplayVideoExporter.cpp L4776](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/ReplayVideoExporter.cpp#L4776) · [ReplayExportWorkspace.h L95](https://github.com/SNURhythm/AsoBMaShow/blob/62287429096c8ff44cc6a0787df553ab597342eb/src/replay/ReplayExportWorkspace.h#L95)
