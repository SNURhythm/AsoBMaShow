add_subdirectory(audio)
add_subdirectory(bms_search)
add_subdirectory(downloads)
add_subdirectory(game)
add_subdirectory(input)
add_subdirectory(ir)
add_subdirectory(library)
add_subdirectory(math)
add_subdirectory(music_select)
add_subdirectory(practice)
add_subdirectory(rendering)
add_subdirectory(replay)
add_subdirectory(repositories)
add_subdirectory(scene)
add_subdirectory(skin)
add_subdirectory(storage)
add_subdirectory(utils)
add_subdirectory(video)
add_subdirectory(view)

target_sources(main PRIVATE
    ApplicationResultRecovery.cpp
    ApplicationStartup.cpp
    ApplicationUiState.cpp
    ApplicationUiStateStore.cpp
    AppSettings.cpp
    AppSettingsStore.cpp
    ArchiveFile.cpp
    AtomicFile.cpp
    BeatorajaScoreMetrics.cpp
    bgfx_helper.cpp
    bms_parser.cpp
    BmsSearchService.cpp
    ChartLibraryScanner.cpp
    ChartScanWorkScheduler.cpp
    CourseIdentity.cpp
    DifficultyTableImporter.cpp
    FileChecksum.cpp
    main.cpp
    MinizBridge.c
    ModernResult.cpp
    ModernResultRecallBuilder.cpp
    path.cpp
    PlatformDocumentHandoff.cpp
    PlatformOpen.cpp
    PlayerProfileManager.cpp
    PreparationPlan.cpp
    PrepMetronome.cpp
    ProfileArchive.cpp
    ProfileDatabaseTools.cpp
    ProfileExportStaging.cpp
    ProfileSessionCoordinator.cpp
    ProfileSettingsPersistenceCoordinator.cpp
    ReplayResultStateBuilder.cpp
    ReplayVideoExporter.cpp
    ResultImageExporter.cpp
    ResultImageExporterPresentation.cpp
    ResultPersistenceCoordinator.cpp
    ResultPersistenceModel.cpp
    ResultRecordSummary.cpp
    ScoreProvenance.cpp
    Utils.cpp
    Uuid.cpp
    VersionedJson.cpp
)

target_sources(main PRIVATE
    archive/IndexBuildCoordinator.cpp
    archive/TemporaryCache.cpp
    archive/UnzipOutput.cpp
    goals/ChartGoal.cpp
    goals/ChartGoalStore.cpp
    goals/FolderGoal.cpp
    goals/FolderGoalStore.cpp
    kombo/KomboModel.cpp
    kombo/KomboStore.cpp
    platform/NativeDocument.cpp
    platform/ReadmeTranslationPlatform.cpp
    settings/AudioVideoSettings.cpp
)

if (APPLE)
    target_sources(main PRIVATE platform/NativeDocumentApple.mm)
elseif (PLATFORM_ANDROID)
    target_sources(main PRIVATE platform/NativeDocumentAndroid.cpp)
elseif (WIN32)
    target_sources(main PRIVATE platform/NativeDocumentWindows.cpp)
    target_link_libraries(main PRIVATE comctl32 uuid)
endif ()

if (MSVC)
    target_sources(main PRIVATE MsvcCliDiagnostics.cpp)
endif ()

if (IOS)
    target_sources(main PRIVATE iOSNatives.mm notifications/LocalNotificationsIOS.mm platform/RetiredBmsDownloadsIOS.mm
        downloads/DownloadPlatformIOS.mm)
    target_link_libraries(main PRIVATE "-framework UserNotifications" "-framework BackgroundTasks")
elseif (PLATFORM_ANDROID)
    target_sources(main PRIVATE AndroidNatives.cpp notifications/LocalNotificationsAndroid.cpp)
elseif (PLATFORM_MACOS)
    target_sources(main PRIVATE MacNatives.mm)
endif ()

if (NOT IOS)
    target_sources(main PRIVATE platform/SDLApplicationRuntime.cpp platform/ApplicationEventQueue.cpp)
endif ()
