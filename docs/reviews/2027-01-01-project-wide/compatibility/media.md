# 음악·영상, 재생목록, 출력 장치의 하위 호환성

기존 점수와 리플레이를 다시 쓸 필요가 있는 수정은 이 영역에서 찾지 못했다. 주의할 데이터는 **곡을 넣은 순서와 큐의 출처**, **선호 출력 장치와 보정 설정**, **기존 미리듣기 파일**이다. 출력 경로와 BGA가 바뀌면 같은 리플레이를 보거나 영상으로 내보낼 때도 소리와 화면이 달라질 수 있다. 그 차이를 저장된 입력이나 점수가 잘못됐다는 증거로 쓸 수 없다.

## 리플레이의 입력 시각과 출력 시각

**현재 동작.** [O14](../audio-devices.md#o14)와 [O17](../audio-devices.md#o17)은 어느 보정 설정을 쓸지 바꾼다. 새 연주에서는 [실시간 입력 변환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L1253)과 [입력 기록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L6255)이 원음 시각에 오디오 보정을 더한 연주 시각을 사용한다. [화면 시각](../../../../src/scene/play/GamePlayTiming.h#L43)은 여기서 화면 보정만큼 뺀다. BGA에는 연주 시각을 쓴다.

[리플레이 재판정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L99)은 저장된 `songTimeMicros`마다 입력 묶음을 적용하고 `completionSongTimeMicros`까지 진행한 뒤 [저장 결과와 대조](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L143)한다. [ReplaySetup](../../../../src/replay/ReplaySetup.h#L35)에 채보 분기·규칙·배속·Club Beat는 있지만 당시의 장치 ID나 두 보정값은 없다. [리플레이 키음 예약](../../../../src/scene/play/ReplayKeysoundSchedule.cpp#L299)은 출력할 때 현재 오디오 보정을 뺀다. 예컨대 [기존 검사](../../../../tests/replay_keysound_schedule_tests.cpp#L44)에서 입력 1,120ms와 보정 +120ms의 키음은 원음 1,000ms에 난다. 보정 0ms로 다시 들으면 키음은 1,120ms에 나지만 재판정할 입력은 두 경우 모두 1,120ms다. [영상 내보내기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L3413)에서도 보정값에 따라 같은 판정이 나타나는 프레임이 달라진다.

**제안.** 새 경로의 보정을 과거 입력·터치·커버·중단 시각에 다시 더하거나 빼지 않는다. [Aso 확장](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L1010)의 `schemaVersion` 3과 중단 여부가 명시된 4는 [기존 검증](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/BeatorajaReplayCodec.cpp#L1151)을 유지한다. [혼합 버전 코스](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/beatoraja_replay_codec_tests.cpp#L1036)와 단곡을 각각 다른 장치로 재생해 입력 순서·종료 시각·판정 수·점수·게이지·결과 일치 여부가 변경 전과 같은지 비교한다. 당시 장치의 물리적 지연이나 이미 사라진 음원을 리플레이에서 복원할 수는 없다.

[O10](../audio-devices.md#o10)의 무음 출력은 프레임 소비만으로 소리가 들렸는지 알 수 없다는 사례다. 과거 시도에서 소리가 나지 않았다고 추정해 점수를 제외하지 않는다. [기록·채보 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayConsumer.cpp#L47)과 [판정 가능 여부 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ReplayPlaybackMaterializer.cpp#L168)를 통과하고 미디어만 빠졌다면 누락된 소리나 화면을 알리고 가능한 범위에서 감상하게 한다. 이 처리를 채보 불일치·손상·미지원 규칙에 적용하지 않는다. 단곡에서 재판정만 불일치하면 [현재의 `staleResult` 표시](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/replay/ChartReplayConsumer.cpp#L107)를 유지한다. 감상이나 내보내기 결과로 원기록을 갱신하거나 공식 기록과 IR에 새로 등록하지 않는다.

### 음악 감상에서 선택한 분기는 리플레이에 옮기지 않는다

[D26](../audiovisual.md#d26)의 [음악 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPreparation.cpp#L68)는 경로만, [영상 준비](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L4433)는 채보 메타데이터를 넘긴다. [기존 합성 실험](../probes/av_music.cpp#L18)은 메타데이터에 2번 분기를 직접 넣었다. [목록에서 읽는 채보 정보](../../../../src/repositories/ChartMetaSql.h#L26)는 이력을 복원하지 않으므로 예전 큐마다 분기가 저장돼 있었다고 볼 수 없다.

음악 감상 요청에서 한 번 선택한 실제 분기를 영상 재진입과 [Club Beat 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L1572)에 재사용한다. 이력이 없으면 그 요청에서만 한 번 뽑는다. 과거 리플레이는 [기록에 든 분기 정보](../../../../src/replay/ReplaySetupAdapter.cpp#L22)와 [전용 파싱 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/PlayOptionUtils.h#L659)를 유지한다. 곡 감상에서 1번 분기를 뽑은 뒤 2번 분기가 기록된 리플레이를 열어도 재판정에는 2번을 사용해야 한다.

## 재생목록을 옮길 때 보존할 정보

[현재 저장소](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L25)는 `music_playlist.db`의 `PRAGMA user_version` 2를 사용한다. [일반 목록](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1057)은 한 목록 안의 `music_key_type`과 `music_key` 조합이 고유하다. [현재 큐](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1078)는 같은 곡도 위치별로 저장한다. 둘 다 채보가 이동했을 때 다시 찾을 수 있도록 경로와 해시를 보관한다.

### 출처 없는 큐와 반복 곡

- [D28](../audiovisual.md#d28)에서 `selected_playlist_id`는 탐색 중 선택한 목록이다. [목록을 새로 저장하기만 해도](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L496) 바뀐다. [저장 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1525)의 `queue_display_name` 역시 표시명만 담고 있어 현재는 [이름만 맞으면](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/MusicPlayerScene.cpp#L3476) 동명의 다른 큐에 곡을 추가한다.
- [D31](../audiovisual.md#d31)에서는 현재 큐 A·B·A를 일반 목록으로 저장하면 A·B만 남는다. 고유 제약만 풀어도 [삽입 전 조회·갱신과 중복 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1264)가 남는다. 반대로 [D32](../audiovisual.md#d32)는 일반 목록 A·B에 A를 다시 넣을 때 기존 행 갱신을 삽입으로 간주해 큐만 A·B·A가 된다.

**제안하는 이관 방식**

1. 새로 재생을 시작할 때 독립 큐와 저장 목록에서 시작한 큐를 구분한다. 후자만 원본 목록 ID를 갖는다. 출처가 없는 구버전 큐는 이름·표시 순서가 같아도 독립 큐로 읽고, 해당 목록에서 다시 재생할 때 연결한다. 개명하면 같은 ID를 따르고 삭제하면 연결만 푼다. 같은 이름의 새 목록과 자동으로 재연결하지 않는다.
2. 일반 목록은 고유 곡 정책을 유지한다. 큐의 반복 위치까지 보관할 때는 새 목록에만 순서 보존 방식을 지정하고, 별도 항목 테이블에 행 ID·목록 ID·위치·기존 곡 식별 필드를 저장한다. 곡 수·조회·이동·삭제도 방식에 따라 분기한다. 반복 곡은 [행 ID로 한 건만 삭제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1317)하고, 일반 목록은 갱신과 삽입을 구별해 연결된 큐에 반영한다.
3. 두 정보를 영구 저장한다면 다음 DB 버전 후보는 3이다. [기존 0·1 이관](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L499)은 2 미만에만 적용되도록 분리한다. 버전 상수만 올리면 iOS의 경로 정규화가 2에도 다시 실행될 수 있다. 버전 2의 목록·행 ID·순서·해시·커서·반복 모드를 보존하고 출처 없는 상태와 일반 목록을 기본으로 삼는다. 스키마 추가와 버전 변경은 [기존 트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1127)에서 완료하고 실패하면 전부 되돌린다. 버전 2 사본의 목록을 이관 직후와 두 번째 시작 때 대조한다.
4. 버전 2를 그대로 써야 할 때는 큐 출처를 세션에서만 추적하고, 일반 목록으로 저장하기 전에 합쳐질 항목 수를 보여 주고 취소할 수 있게 한다. 이 방식으로는 재시작 뒤의 자동 연결이나 일반 목록 안의 반복 위치까지 보장할 수 없다.

[버전 0 예제](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/music_playlist_repository_tests.cpp#L342)에 구 iOS 절대 경로가 있는 1, 동명 목록과 중복 큐가 있는 2를 더해 이관 중단·재개와 두 번째 열기를 비교한다. 현재 조회는 [채보 DB와 결합한 행](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L776)만 돌려주므로, 이관할 때 조회 결과만으로 목록을 재작성하면 잠시 분리된 자료가 사라진다. 원시 행을 보존하고 자료 재연결 후 원래 순서와 반복 위치가 드러나는지도 본다.

### 기존 형식으로 고칠 수 있는 쓰기 오류

[D02](../audiovisual.md#d02)·[D03](../audiovisual.md#d03)은 [큐와 커서를 함께 저장하는 트랜잭션](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1974)을 유지하면서 일반 추가에 한해 마지막 위치 뒤에 새 행만 쓴다. 실패를 알리고 메모리와 시스템 목록에 미저장 변경을 확정하지 않는다. [D17](../audiovisual.md#d17)의 뒤쪽 A는 기존 인덱스로 추적할 수 있다. [큐 전부 교체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/repositories/MusicPlaylistRepository.cpp#L1629) 시 행 ID가 다시 생기므로 이 ID를 저장 전후에 그대로 쓸 수 있다고 가정하지 않는다.

[D18](../audiovisual.md#d18)은 준비에 성공한 위치만 저장하고 [D27](../audiovisual.md#d27)은 일시 셔플 중 직접 선택해도 [기존 커서 보존 방식](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicPlayerService.cpp#L385)을 따른다. 과거에 이미 덮인 순서, 실패한 선택 이전의 커서, 저장할 때 합쳐진 반복 위치는 현재 행만으로 알 수 없다. 기존 큐나 백업에 별도 증거가 있을 때만 복사본으로 복원한다.

## 출력 장치가 바뀌어도 설정을 유지하는 방법

### 장치 ID와 플랫폼 간 설정

[O03](../audio-devices.md#o03)의 [기존 ID](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L478)는 `portaudio:<호스트 API 이름과 장치 이름의 해시>:<1부터 시작하는 순번>`이다. [설정 스키마 8](../../../../src/AppSettingsStore.h#L20)의 [audio 객체](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L949)는 `outputDeviceId`, `requestedSampleRate`, `requestedBufferFrames`를 저장한다. 이 정보로는 같은 이름의 두 장치가 순서를 바꾸기 전의 물리적 연결을 확정할 수 없다.

| 기존 상태 | 제안하는 처리 | 검증 기준 |
| --- | --- | --- |
| ID가 빈 문자열 | 시스템 기본값을 계속 뜻한다. 현재 기본 장치의 고정 ID로 치환하지 않는다. | [O02](../audio-devices.md#o02)에서 시스템 기본값이 A에서 B로 바뀌면 다음 기본 열기는 B를 사용한다. |
| 기존 PortAudio ID만 있음 | 이름과 순번은 후보 표시용으로만 쓰고, 사용자가 확인한 장치에 한해 플랫폼별 영속 ID를 별도 저장한다. 기존 필드도 보존한다. | [동명 장치 실험](../probes/route_catalog.cpp)에서 연결 순서를 뒤집거나 한 대만 남긴다. 옛 순번으로 다른 장치를 자동 확정하지 않고 확인 뒤에는 새 ID로 복원한다. |
| 선호 장치가 분리됐거나 플랫폼에서 지원되지 않음 | 선호 장치를 선택 불가 상태로 보여 주고 임시로 쓰는 출력을 따로 표시한다. 임시 출력으로 저장한 ID를 덮지 않는다. | 분리·재연결과 설정 가져오기 뒤 원래 ID를 비교한다. 영속 ID를 제공하지 않는 장치는 자동 복원을 보장하지 않는다. |

[O07](../audio-devices.md#o07)에서 iOS는 [버퍼 크기만 선택 가능](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioBackend.cpp#L413)하다. 적용 시에만 장치 ID를 비우고 주파수를 0으로 하며 선택한 버퍼를 넣는다. 성공하면 [현재 세 필드를 모두 저장하는 경로](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsAudioVideoModel.cpp#L416)에서 버퍼만 병합한다. [시작](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/context.h#L938)과 [프로필 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/SettingsSceneProfiles.cpp#L543)에도 이 플랫폼별 요청 구성을 적용해야 재시작 뒤 버퍼가 유지된다. PC ID와 48kHz를 가진 설정, ID 없이 48kHz만 지정한 설정을 각각 가져와 128프레임 적용 후 iOS에서 다시 열고 PC 설정도 대조한다.

[O04](../audio-devices.md#o04)·[O05](../audio-devices.md#o05)는 이미 열린 정상 출력으로 미리듣기를 요청하거나 음량만 적용하면 된다. [기존 음량 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/settings_audio_video_model_tests.cpp#L467)처럼 선호 장치와 실제 출력을 분리한다. [O01](../audio-devices.md#o01)의 [마지막 상태](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/SharedAudioOutput.cpp#L247)는 출력이 없는 경우에도 반환되므로 실제 장치의 가용성도 확인한다.

### 블루투스 보정 프로필

[현재 로더](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettingsStore.cpp#L1212)는 예전 단일 보정값과 입력 키음 설정으로 두 프로필을 초기화하고, `audioTimingProfiles.nonBluetooth`와 `audioTimingProfiles.bluetooth`에 저장된 항목만 덮는다. 필드가 없거나 일부만 있는 자료도 [기존 대조군](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/app_settings_store_tests.cpp#L3232)처럼 유지할 수 있다.

[O14](../audio-devices.md#o14)는 식별되지 않은 출력에서 모니터로만 연결된 경우와 실제 블루투스 출력까지 연결된 경우를 [가상 출력 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/audio_route_graph_tests.cpp#L16)에서 나눠 본다. [O17](../audio-devices.md#o17)은 Windows·Linux의 대체 출력에서도 실제 앱의 재생 경로를 확인한다. 미확정·혼합·무음 출력이면 기존 프로필을 유지한다. 경로가 확정되면 [두 프로필을 보존하는 전환](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/AppSettings.cpp#L406)을 메뉴나 새 시도 시작 시점에 적용한다. [연주·보정 중 전환 보류](../../../features/settings-and-user-interface.md#audio-timing-profiles)와 [리플레이·연습의 별도 키음 설정](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/scene/play/GamePlayScene.cpp#L4189)을 유지한다. 기존 감사에서 실제 Windows·Linux 대체 출력의 기기별 동작은 검증되지 않았다.

## 저장된 미디어를 다시 변환하지 않아도 되는 경우

**긴 미리듣기 파일.** [D36](../audiovisual.md#d36)의 [전용 파일 플레이어](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/MusicSelectPreviewFilePlayer.h#L40)는 인코딩 입력과 디코딩 총량에 최댓값을 준다. 원본 PCM에는 [256MiB 제한](../../../../src/audio/DecodedAssetCache.h#L70)이 있지만, 표본 수로 계산하면 8kHz 단일 채널 PCM16 한 시간은 약 55MiB에서 48kHz 변환 후 약 330MiB로 늘어난다. [출력 잔여량 계산](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L1341)은 다른 스킨 소리도 빼므로 단일 파일의 변환 후 한도와 동시 보유 총량을 구분해야 한다.

정상 대용량 파일은 원본·출력 표본 수를 확인한 뒤 버퍼를 제한해 분할 재생하고, 장치 주파수가 [준비 중 바뀔 때](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/AudioWrapper.cpp#L1430)도 같은 기준을 적용한다. 분할 재생할 수 없으면 [설정된 대체 미리듣기](../../../../src/music_select/MusicSelectPreviewAudioService.cpp#L162)를 시도한다. 기존 파일 지정과 기본 배경음 경로를 지우지 않는다. [출력 한도 검사](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_sound_bundle_decode_tests.cpp#L267)에 큰 파일과 정상 SELECT 배경음이 동시에 있는 경우를 더한다. [D37](../audiovisual.md#d37)은 [공용 디코더의 0프레임 대조군](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_sound_bundle_decode_tests.cpp#L287)을 유지하면서 전용 미리듣기 시작 단계에서만 빈 결과를 실패로 돌릴 수 있다. 표본이 모두 0이어도 프레임이 있으면 정상 무음 파일이다.

**보관 파일과 Android 문서.** [D38](../audiovisual.md#d38)의 재시도 최적화 뒤에도 [보관 파일 안에 다른 확장자로 저장된 음원](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/skin_sound_bundle_decode_tests.cpp#L629)을 찾아야 한다. [O11](../audio-devices.md#o11)·[O13](../audio-devices.md#o13)은 같은 키음을 전달하는 방법의 차이다. 탐색 가능한 일반 문서는 [직접 디코딩](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/decoder.cpp#L401)하되 [읽기 전후의 식별자 확인](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/audio/DecodedAssetCache.cpp#L221)을 유지한다. 보관 항목은 기존 내부 경로로 읽는다. 파이프는 원본 식별이 불확실하므로 [크기가 제한된 순차 읽기](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ArchiveFile.cpp#L1174)를 쓰고 다른 요청에 PCM을 재사용하지 않는다. 기존 감사의 [제공자 실험](../probes/route_cache.cpp)은 가짜 제공자와 합성 WAV를 사용했다. 실제 제공자별 탐색 지원과 취소 지연은 별도 확인이 필요하다.

**BGA와 출력 영상.** [D10](../audiovisual.md#d10)·[D34](../audiovisual.md#d34)는 [이미 보존하고 확인하는 회전·픽셀 종횡비·색 정보](../../../../src/storage/BgaTranscoder.cpp#L1090)를 재생기와 화면 배치에서 적용할 수 있다. 160×120에 픽셀비 4/3을 적용하면 가로세로비는 16/9이고 90도 돌리면 9/16이다. 메타데이터가 없는 자료에 일괄 회전을 기록하지 않는다. 기존 내보내기 파일을 유지하고 다시 출력할 때만 수정된 표시를 적용한다.

[D07](../audiovisual.md#d07)·[D33](../audiovisual.md#d33)은 [미스 판정으로 표시를 정하는 흐름](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/src/ReplayVideoExporter.cpp#L3437)을 유지하고 영상 시작과 경과 시간만 고친다. [D08](../audiovisual.md#d08)의 직접 탐색은 동일 클립 안의 명시적 점프에 적용하고 [여러 이벤트의 처리 순서](https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/tests/visual_catch_up_tests.cpp#L148)는 보존한다. 채널 06 전용 영상과 기본 채널이 같은 ID를 공유하는 경우를 나눠 실시간 재생과 내보내기의 미스 구간을 비교한다. 이때 동일해야 하는 기준은 원기록의 판정 시각과 결과이며 고친 영상의 픽셀까지 일치시킬 필요는 없다.
