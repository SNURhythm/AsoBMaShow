target_sources(main PRIVATE
    ApplicationAudio.cpp
    AudioBackend.cpp
    AudioDeviceManager.cpp
    AudioMix.cpp
    AudioWrapper.cpp
    ChartAudioRenderer.cpp
    ChartVisualAssetResolver.cpp
    ClubBeat.cpp
    DecodedAssetCache.cpp
    decoder.cpp
    DesktopAudioRoute.cpp
    GameplayBgaMissStateTracker.cpp
    Jukebox.cpp
    LinuxAudioRoute.cpp
    MusicPlayerService.cpp
    MusicPlaylist.cpp
    MusicPreparation.cpp
    NativeMusicPlayer.cpp
    PagedPreviewSource.cpp
    PrepMetronomeSound.cpp
    PreviewStreamPlayer.cpp
    ProgressiveMusicSource.cpp
    SharedAudioOutput.cpp
    SkinSystemSoundService.cpp
)

if(IOS)
    target_sources(main PRIVATE IOSMusicStream.mm IOSGameplayAudioRecovery.mm)
endif()
