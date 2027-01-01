#include "../RAII.h"
#include "../audio/ChartPreviewHighlight.h"
#include "../audio/PagedPreviewSource.h"
#include "../audio/DecodedAssetCache.h"
#include "../audio/MusicSelectPreviewFilePlayer.h"
#include "../platform/SDLMainThread.h"
#include "../platform/SDLApplicationRuntime.h"
#include "../i18n/Localization.h"
#include "MusicSelectScene.h"
#include "SelectorChartSession.h"
#include "../downloads/DownloadService.h"
#include "KomboScene.h"
#include "ChartGoalsScene.h"
#include "FolderGoalsScene.h"
#include "../repositories/ChartStorageIdentity.h"
#include "../goals/GoalTargetPresentation.h"
#include "../goals/FolderGoalPresentation.h"
#include "../music_select/MusicSelectPhysicalDirectory.h"
#include "MusicSelectDirectoryRestore.h"
#include "MusicSelectRecords.h"

#include "../PlatformOpen.h"
#include "../targets.h"

#if defined(__ANDROID__)
#include "../AndroidNatives.h"
#endif

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "../iOSNatives.hpp"
#endif

#include "IrUploadsScene.h"
#include "ChartViewerScene.h"
#include "MusicPlayerScene.h"
#include "SceneManager.h"
#include "SettingsScene.h"
#include "CourseGameplaySessionBuilder.h"
#include "../ArchiveFile.h"
#include "../AssistOptionUtils.h"
#include "../CoursePlaySession.h"
#include "SelectorPlayOptions.h"
#include "../LongNoteModeUtils.h"
#include "../PlayOptionUtils.h"
#include "../audio/Jukebox.h"
#include "../ir/IrSkinProvider.h"
#include "../ir/IrRankingModal.h"
#include "play/Pacemaker.h"
#include "../music_select/MusicSelectRepositoryProjection.h"
#include "../music_select/MusicSelectKeyboard.h"
#include "../music_select/MusicSelectReplaySlots.h"
#include "../music_select/MusicSelectFavorites.h"
#include "../music_select/MusicSelectExternalActions.h"
#include "../music_select/MusicSelectLaunchPolicy.h"
#include "../music_select/MusicSelectPropertyProjection.h"
#include "../library/ChartLibraryTaskService.h"
#include "../input/SDLPointerEvent.h"
#include "../ResultRecordSummary.h"
#include "../rendering/common.h"
#include "../repositories/LegacyResultSummary.h"
#include "../view/Button.h"
#include "../view/BlockingOverlayView.h"
#include "../view/OverlayPortal.h"
#include "../view/ContextMenuView.h"
#include "ChartPreloadWorker.h"
#include "DecideLoadingOverlay.h"
#include "DecideSkin.h"
#include "../view/ResultRecordListView.h"
#include "../view/ScrollView.h"
#include "../view/TextInputBox.h"
#include "../view/TextView.h"
#include "../view/AppTheme.h"
#include "play/GamePlayStartOptions.h"
#include "MainMenuProfileSelections.h"

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
#include "../skin/beatoraja/BgfxSkinTextureDevice.h"
#include "../skin/beatoraja/LuaSkinApplicationAudioBackend.h"
#include "../skin/beatoraja/LuaSkinCurlHttpTransport.h"
#include "play/PlayfieldChartVisualModel.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <limits>
#include <memory>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>

namespace {
std::optional<CourseConstraintSettings> selectedCourseOptions(
    const MusicSelectBarManagerReadView &snapshot) {
  if (snapshot.selectedIndex >= snapshot.rowCount()) return std::nullopt;
  const auto &bar = snapshot.rowAt(snapshot.selectedIndex);
  if (bar.kind != skin::MusicSelectBarKind::Grade &&
      bar.kind != skin::MusicSelectBarKind::RandomCourse) return std::nullopt;
  return courseConstraintSettingsFromJson(bar.courseConstraintJson);
}

constexpr const char *kFontPath = app_theme::font;
constexpr const char *kSkinSoundAssetRoot = "assets";
// Coalesce quick wheel movement without adding seconds to every uncached song.
constexpr std::int64_t kRankingDurationMillis = 250;
constexpr std::int64_t kRankingReloadDurationMillis = 10 * 60 * 1'000;

// Default playback for the select system-SE service: lazily loads each sound
// through AudioWrapper::{loadSkinSound,playSkinSound} (the same skin-sound path
// the preview service uses) and caches the loaded handle per path.
class MusicSelectSkinSoundPlayer {
public:
  explicit MusicSelectSkinSoundPlayer(AudioWrapper *audio) : audio_(audio) {}

  ~MusicSelectSkinSoundPlayer() {
    if (!audio_) return;
    for (const auto &[path, handle] : handles_) {
      audio_->stopSkinSound(audio::SkinSoundHandle{handle});
      audio_->disposeSkinSound(audio::SkinSoundHandle{handle});
    }
  }

  bool operator()(const std::filesystem::path &path) {
    if (!audio_) return false;
    const auto key = fspath_to_path_t(path);
    if (const auto found = handles_.find(key); found != handles_.end()) {
      const audio::SkinSoundHandle handle{found->second};
      if (audio_->playSkinSound(handle, 1.0F, false, audio::Bus::MenuSfx)) return true;
      audio_->disposeSkinSound(handle);
      handles_.erase(found);
      return false;
    }
    std::atomic<bool> cancelled{false};
    const auto loaded = audio_->loadSkinSound(
        key, cancelled, std::numeric_limits<std::size_t>::max(),
        std::numeric_limits<std::size_t>::max());
    if (!loaded.handle) return false;
    if (!audio_->playSkinSound(*loaded.handle, 1.0F, false, audio::Bus::MenuSfx)) {
      audio_->disposeSkinSound(*loaded.handle);
      return false;
    }
    handles_.emplace(key, loaded.handle->value);
    return true;
  }

private:
  AudioWrapper *audio_;
  std::unordered_map<path_t, std::uint64_t> handles_;
};

// User-configured music-select sound-set directory, trimmed. Empty when unset
// or blank so the search-roots span never carries an empty entry; callers then
// keep the bundled `assets/` root as the fallback.
std::filesystem::path musicSelectSoundSetRoot(const std::string &configured) {
  const auto isSpace = [](unsigned char ch) { return std::isspace(ch) != 0; };
  const auto first =
      std::find_if_not(configured.begin(), configured.end(), isSpace);
  if (first == configured.end()) {
    return {};
  }
  const auto last =
      std::find_if_not(configured.rbegin(), configured.rend(), isSpace).base();
  return std::filesystem::path(std::string(first, last));
}

MusicSelectPreviewAudioService::AudioPort
musicSelectPreviewAudioPort(AudioWrapper &audio,
                            const std::filesystem::path &defaultPath,
                            MusicSelectPreviewAudioService::ChartPlayRequest playChart,
                            MusicSelectPreviewAudioService::StopRequest stopChart) {
  auto player =
      std::make_shared<MusicSelectPreviewFilePlayer>(&audio, defaultPath);
  return {.play =
              [player, stopChart](const std::filesystem::path &path, bool loop,
                       const std::shared_ptr<std::atomic_bool> &cancellation,
                       std::stop_token stop) {
                stopChart();
                return player->play(path, loop, *cancellation, std::move(stop));
              },
          .stop = [player, stopChart]() { player->stopCurrent(); stopChart(); },
          .playChart = std::move(playChart)};
}

std::int64_t unixMillis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

long long steadyMicros() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::optional<int>
numericSelector(const skin::SkinBuiltinPropertySelector &selector) {
  if (const auto *id = std::get_if<int>(&selector.value)) return *id;
  return std::nullopt;
}

std::string selectorName(
    const skin::SkinBuiltinPropertySelector &selector) {
  if (const auto *name = std::get_if<std::string>(&selector.value)) {
    return *name;
  }
  return {};
}

TextView *makeText(i18n::Text value, int size,
                   View::ThemeColorProvider color) {
  auto *result = new TextView(kFontPath, size);
  result->setLocalizedText(std::move(value));
  result->setThemedColor(std::move(color));
  result->setWrap(true);
  result->setVAlign(TextView::MIDDLE);
  return result;
}

Button *makeButton(i18n::Text label) {
  auto *result = new Button();
  result->setWidth(180)->setHeight(56)->setCornerRadius(
      app_theme::controlRadius());
  result->setThemedBackgroundColors(app_theme::control, app_theme::controlHover,
                                    app_theme::controlPressed);
  result->setThemedBorderColors(app_theme::hairlineStrong,
                                app_theme::accentBorder,
                                app_theme::accentBorderStrong);
  result->setStyledBorderWidth(1);
  auto *labelView = makeText(std::move(label), 21, app_theme::textPrimary);
  labelView->setAlign(TextView::CENTER);
  result->setContentView(labelView);
  return result;
}

const char *taskProgressStageText(ChartScanProgressStage stage) {
  switch (stage) {
  case ChartScanProgressStage::Preparing: return i18n::tr("music_select.preparing_library_scan.label");
  case ChartScanProgressStage::ScanningRoots: return i18n::tr("music_select.scanning_folders.label");
  case ChartScanProgressStage::IndexingArchives: return i18n::tr("music_select.indexing_archives.label");
  case ChartScanProgressStage::PreparingUpdates:
    return i18n::tr("music_select.preparing_chart_updates.label");
  case ChartScanProgressStage::RemovingDeleted: return i18n::tr("music_select.removing_deleted_charts.label");
  case ChartScanProgressStage::ParsingCharts: return i18n::tr("music_select.parsing_charts.label");
  case ChartScanProgressStage::ReadingArchive: return i18n::tr("music_select.reading_archive_entries.label");
  }
  return i18n::tr("music_select.refreshing_library.label");
}

std::filesystem::path resolveChartAsset(const ChartMetaRecord &record,
                                        const std::filesystem::path &asset) {
  if (asset.empty() || asset.is_absolute()) return asset;
  return record.meta.BmsPath.parent_path() / asset;
}

int sourceSortIndex(std::string_view id) {
  // BarSorter.defaultSorter in the pinned source.
  constexpr std::array<std::string_view, 8> values{
      "TITLE", "ARTIST", "BPM", "LENGTH",
      "LEVEL", "CLEAR", "SCORE", "MISSCOUNT"};
  const auto found = std::ranges::find(values, id);
  return found == values.end()
             ? 0
             : static_cast<int>(std::distance(values.begin(), found));
}

MusicSelectClockFields localClockFields(std::time_t value) {
  std::tm local{};
#if defined(_WIN32)
  localtime_s(&local, &value);
#else
  localtime_r(&value, &local);
#endif
  return {.year = local.tm_year + 1900,
          .month = local.tm_mon + 1,
          .day = local.tm_mday,
          .hour = local.tm_hour,
          .minute = local.tm_min,
          .second = local.tm_sec};
}

std::optional<MusicSelectPreviewSelection>
previewSelection(const MusicSelectBarManagerReadView &snapshot,
                 const AppSettings &settings) {
  if (snapshot.selectedIndex >= snapshot.rowCount()) return std::nullopt;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart) {
    return std::nullopt;
  }
  const auto &meta = selected.chart->meta;
  bool archiveVirtualPath = archive_file::isVirtualPath(meta.BmsPath);
#if TARGET_OS_ANDROID
  if (archiveVirtualPath && IsAndroidTreePath(meta.BmsPath)) {
    archiveVirtualPath = false;
  }
#endif
  const bool suppressArchivePreview =
      archiveVirtualPath && !settings.archiveChartPreviewEnabled;
  return MusicSelectPreviewSelection{
      .id = selected.id.value,
      .folder = meta.BmsPath.parent_path(),
      .previewPath = settings.chartPreviewMode != audio::ChartPreviewMode::PreviewFile ||
                             suppressArchivePreview
                         ? std::filesystem::path{}
                         : musicSelectPreviewFilePath(meta.BmsPath, meta.Preview),
      .chartPath = suppressArchivePreview || selected.chart->solidArchive || selected.chart->unavailable
                       ? std::filesystem::path{} : meta.BmsPath,
      .highlight = audio::ChartPreviewUsesHighlight(settings.chartPreviewMode,
                                                    settings.chartPreviewFallbackHighlight),
  };
}

} // namespace

skin::SkinSystemSoundService::Playback
musicSelectSkinSoundPlayback(AudioWrapper &audio) {
  auto player = std::make_shared<MusicSelectSkinSoundPlayer>(&audio);
  return [player](const std::filesystem::path &path) { return (*player)(path); };
}

MusicSelectScene::MusicSelectScene(
    ApplicationContext &context,
    skin::GameplaySkinActivationRequest activationRequest)
    : Scene(context), activationRequest_(std::move(activationRequest)),
      selectedSkinPath_(
          musicSelectSkinEntryPath(activationRequest_.activation.entry))
#if !TARGET_OS_IPHONE
      , recordsExportJob_(platform::postApplicationWork)
#endif
{}

MusicSelectScene::~MusicSelectScene() {
  // Join scene callbacks while their members are still alive. cleanup() also
  // guards the normal SceneManager cleanup followed by destruction.
  cleanup();
}

MusicSelectSoundRoots openMusicSelectSoundRoots(
    const std::string &configured, const std::string &bookmark) {
  MusicSelectSoundRoots roots;
  auto path = musicSelectSoundSetRoot(configured);
  // Reopen the user-picked folder after relaunch, including moved iOS
  // bookmarks and Android SAF trees, for both Select and Decide.
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (!path.empty() && !bookmark.empty()) {
    std::string resolved, error;
    if (auto *handle = StartIOSSecurityScopedResource(
            fspath_to_utf8(path), bookmark, resolved, error)) {
      roots.access.reset(handle, StopIOSSecurityScopedResource);
    }
    if (!error.empty()) {
      SDL_Log("Failed to re-open the sound-set folder for %s: %s",
              fspath_to_utf8(path).c_str(), error.c_str());
    }
    if (!resolved.empty()) path = std::filesystem::path(resolved);
  }
#elif TARGET_OS_ANDROID
  if (!path.empty() && !bookmark.empty() && IsAndroidTreePath(path)) {
    RegisterAndroidChartFolder(path, bookmark);
  }
#endif
  if (!path.empty()) roots.paths.push_back(std::move(path));
  roots.paths.emplace_back(kSkinSoundAssetRoot);
  return roots;
}

void MusicSelectScene::publishPreviewGains() {
  const auto &settings = context.settings.audioVideo.audio;
  previewGains_->store({.bgm = settings.masterVolume * settings.bgmVolume,
                        .keysound = settings.masterVolume * settings.keysoundVolume},
                       std::memory_order_relaxed);
}

void MusicSelectScene::configureSoundServices() {
  if (context.storageMaintenanceActive) return;
  publishPreviewGains();
  chartPreviewPlayer_.SetMonoAudio(context.settings.audioVideo.audio.monoAudio);
  if (previewAudio_ && systemSound_ &&
      soundSetPath_ == context.settings.skinSelectSoundSetPath &&
      soundSetBookmark_ == context.settings.skinSelectSoundSetBookmark) {
    systemSound_->refreshPaths();
    return;
  }
  previewController_.reset();
  previewAudio_.reset();
  systemSound_.reset();
  soundRoots_ = openMusicSelectSoundRoots(context.settings.skinSelectSoundSetPath,
                                         context.settings.skinSelectSoundSetBookmark);
  // The looping SELECT system sound doubles as the preview fallback
  // (MusicSelector.java:173-174 setDefault(getSound(SELECT))).
  const auto selectBgm =
      skin::musicSelectSystemSoundPath(
          soundRoots_.paths, skin::MusicSelectSystemSound::Select)
          .value_or(std::filesystem::path{kSkinSoundAssetRoot} / "select.wav");
  previewAudio_ = std::make_unique<MusicSelectPreviewAudioService>(
      musicSelectPreviewAudioPort(context.systemAudio(), selectBgm,
          [this](const auto &path, bool highlight, const auto &cancelled, std::stop_token stop) {
            return playChartPreview(path, highlight, cancelled, stop);
          }, [this] { chartPreviewPlayer_.Stop(); }),
      selectBgm);
  if (context.appInBackground.load(std::memory_order_acquire)) {
    onApplicationBackgroundChanged(true);
  }
  systemSound_ = std::make_unique<skin::SkinSystemSoundService>(
      soundRoots_.paths,
      musicSelectSkinSoundPlayback(context.systemAudio()));
  soundSetPath_ = context.settings.skinSelectSoundSetPath;
  soundSetBookmark_ = context.settings.skinSelectSoundSetBookmark;
}

void MusicSelectScene::init() {
  chartSession_ = openSelectorChartSession(*this, context);
  if (!chartSession_) return;
  sceneActive_ = true;
  started_ = std::chrono::steady_clock::now();
  configureSoundServices();
  sortIndex_ = sourceSortIndex(context.settings.skinSortId);
  inputProcessor_ = MusicSelectInputProcessor(
      {.layout = musicSelectKeyLayoutForConfig(
           context.settings.skinMusicSelectInput),
       .scrollDurationLowMillis =
           context.settings.skinMusicSelectScrollDurationLow,
       .scrollDurationHighMillis =
           context.settings.skinMusicSelectScrollDurationHigh,
       .analogTicksPerScroll =
           context.settings.skinMusicSelectAnalogTicksPerScroll});
  reloadLibrary();
  selectedBarMoved();

  if (context.irHttpClient) {
    auto *application = &context;
    irExternalUrlService_ = std::make_unique<ir::IrExternalUrlService>(
        [application](const ir::IrExternalUrlRequest &request,
                      std::stop_token stopToken) {
          return ir::resolveFirstEnabledIrExternalUrl(
              request, stopToken,
              [application](std::string_view profileId,
                            std::string_view providerId) {
                return application->lookupActiveIrCredential(profileId,
                                                             providerId);
              },
              [application](std::string_view providerId,
                            const ir::IrProviderRuntimeConfig &runtime,
                            std::stop_token requestStop) {
                return application->irDrivers.fetchAuthenticatedAccount(
                    providerId, runtime, *application->irHttpClient,
                    requestStop);
              },
              [application](std::string_view providerId,
                            const ir::IrChartExternalUrlRequest &chart,
                            const ir::IrProviderRuntimeConfig &runtime,
                            std::stop_token requestStop) {
                return application->irDrivers.chartExternalUrl(
                    providerId, chart, runtime, *application->irHttpClient,
                    requestStop);
              },
              [application](std::string_view providerId,
                            const ir::IrCourseExternalUrlRequest &course,
                            const ir::IrProviderRuntimeConfig &runtime,
                            std::stop_token requestStop) {
                return application->irDrivers.courseExternalUrl(
                    providerId, course, runtime, *application->irHttpClient,
                    requestStop);
              });
        });
  }

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (!activateSkin(std::move(activationRequest_))) return;
#endif

  syncToolbar();
  buildSearchPrompt();
  modalLayer_ = new View(0, 0, rendering::window_width,
                         rendering::window_height);
  modalLayer_->setPositionType(YGPositionTypeAbsolute);
  modalLayer_->setPosition(Edge::Left, 0);
  modalLayer_->setPosition(Edge::Top, 0);
  modalOverlayPortal_ = new OverlayPortal(
      0, 0, rendering::window_width, rendering::window_height);
  modalOverlayPortal_->setPositionType(YGPositionTypeAbsolute);
  modalOverlayPortal_->setPosition(Edge::Left, 0);
  modalOverlayPortal_->setPosition(Edge::Top, 0);
  modalOverlayPortal_->setZIndex(2000);
  modalLayer_->addView(modalOverlayPortal_);
  decideOverlay_ = new DecideLoadingOverlay(
      0, 0, rendering::window_width, rendering::window_height, {});
  decideOverlay_->setVisible(false);
  modalOverlayPortal_->present(decideOverlay_);
  preloadWorker_ = new ChartPreloadWorker();
  preloadWorker_->configure(
      [this](const ChartMetaRecord &request, std::atomic_bool &cancelled) {
        auto chart = play_options::parseChart(request.meta, cancelled,
                                              "music-select preload");
        if (!chart || cancelled.load(std::memory_order_relaxed) ||
            (request.meta.SHA256.size() == 64 && chart->Meta.SHA256 != request.meta.SHA256) ||
            preloadWorker_->superseded(
                fspath_to_utf8(request.meta.BmsPath))) {
          return;
        }
        // Chart staging owns only gameplay audio; select BGM/preview and SEs
        // continue on the independent system submix.
        auto previewCache = std::make_shared<audio::DecodedAssetCache>(
            audio::DecodedAssetCache::kUnlimitedRetainedBytes);
        context.jukebox.setDecodedAssetCache(previewCache);
        ScopeExit releasePreviewCache([this] { context.jukebox.setDecodedAssetCache(nullptr); });
        const auto loaded =
            context.jukebox.loadChart(*chart, true, cancelled);
        if (!loaded.success || cancelled.load(std::memory_order_relaxed) ||
            preloadWorker_->superseded(
                fspath_to_utf8(request.meta.BmsPath))) {
          return;
        }
        std::lock_guard<std::mutex> lock(preloadMutex_);
        if (cancelled.load(std::memory_order_acquire) ||
            preloadedRevision_ != context.chartRepository.GetLibraryRevision() ||
            preloadedHash_ != request.meta.SHA256 ||
            preloadedPath_ != request.meta.BmsPath ||
            chart->Meta.BmsPath != request.meta.BmsPath) {
          return;  // selection moved on
        }
        preloadedPreviewCache_ = std::move(previewCache);
        preloadedChart_ = std::move(chart);
      });
  startPreloadForSelection();
  tasksDialog_ = std::make_unique<TasksModal>(modalLayer_, [this] {
        if (context.chartLibraryTasks && context.chartLibraryTasks->snapshot().activeCount > 0)
          context.chartLibraryScanFlushRequested.fetch_add(1, std::memory_order_release);
        reloadLibrary(); selectedBarMoved();
      },
      [this](const std::filesystem::path &path) {
        if (!chartSession_ || !repositoryMetadata_ || !sceneActive_ || failed_ ||
            launching_ || context.storageMaintenanceActive) return false;
        applyFolderGoalSelection(
            {.kind = folder_goals::SourceKind::Directory,
             .identity = chart_storage_identity::StoredFolderPathText(path),
             .name = fspath_to_utf8(path.filename())},
            long_note_mode::valueFromId(context.settings.selectedLnMode));
        return true;
      });
  tasksModal_ = tasksDialog_->root();
  tasksModalText_ = tasksDialog_->libraryText();
  addView(modalLayer_);
  startInputListening();
}

bool MusicSelectScene::canPrepareForStorageMaintenance(std::string &error) {
  if (launching_ || (findBmsModal_ && findBmsModal_->inProgress()) ||
      (archiveUnzipModal_ && archiveUnzipModal_->inProgress())) {
    error = "A chart download, preparation, or extraction is active.";
    return false;
  }
  return true;
}

bool MusicSelectScene::prepareForStorageMaintenance(std::string &error) {
  if (!canPrepareForStorageMaintenance(error)) return false;
  stopPreloadWorker();
  previewController_.reset();
  // Destruction cancels and joins loading before it releases the audio port.
  previewAudio_.reset();
  systemSound_.reset();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinSession_) skinSession_->suspendAudio();
#endif
  return true;
}

void MusicSelectScene::onPause() {
  if (readmeModal_) readmeModal_->hide();
  closeRankings();
  if (revealContextMenu_) revealContextMenu_->dismiss();
  recordsTask_.cancelAndWait();
  finishRecordsLoading();
  if (findBmsModal_) findBmsModal_->cancelAndWait();
  if (archiveUnzipModal_) archiveUnzipModal_->cancelAndWait();
  cancelDirectoryLoad();
  if (folderStatusLoader_) folderStatusLoader_->cancel();
  folderStatusRowsRevision_.reset();
  folderStatusRetryAt_.reset();
  sceneActive_ = false;
  ++launchGeneration_;
  launchCancelled_.store(true, std::memory_order_release);
  if (launchThread_.joinable()) {
    launchThread_.request_stop();
    launchThread_.join();
  }
  stopPreloadWorker();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinTextInput_ != nullptr) skinTextInput_->endEditing();
  skinTouchGesture_.cancel();
  if (skinSession_) skinSession_->suspendAudio();
#endif
  stopInputListening();
  previewController_.reset();
  // Pausing stops preview audio entirely; Beatoraja does not resume the select
  // BGM while the scene is covered.
  if (previewAudio_) previewAudio_->silence();
  if (irExternalUrlGeneration_ != 0 && irExternalUrlService_) {
    irExternalUrlService_->close(irExternalUrlGeneration_);
  }
  irExternalUrlGeneration_ = 0;
}

void MusicSelectScene::onResume() {
  sceneActive_ = true;
  launching_ = false;
  hideDecideOverlay();
  const bool background =
      context.appInBackground.load(std::memory_order_acquire);
  if (background) onApplicationBackgroundChanged(true);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (reactivateSkinOnResume_) {
    if (context.gameplaySkinLifecycle &&
        !context.gameplaySkinLifecycle->presentationReady()) {
      presentationSkinRefreshPending = true;
      buildSkinLoadingView();
      return;
    }
    reactivateSkinOnResume_ = false;
    presentationSkinRefreshPending = false;
    if (!reactivateSkinAfterSettings()) return;
  }
#endif
  syncToolbar();
  const auto assignment = std::exchange(pendingKomboAssignment_, {});
  reloadLibrary(assignment.empty());
  if (!failed_) {
    if (!assignment.empty()) openKomboAssignment(assignment);
    resumeGoalNavigation();
    // Resume the looping select BGM after pause silenced it.
    if (!background) configureSoundServices();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    if (!background && !context.storageMaintenanceActive && skinSession_) skinSession_->resumeAudio();
#endif
    if (!background && previewAudio_) previewAudio_->resumeDefaultBgm();
    selectedBarMoved();
    startInputListening();
  }
}

void MusicSelectScene::onPresentationOrientationChanged() {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  cancelSkinPreparation();
  skinSession_.reset();
  presentationSkinRefreshPending = true;
#endif
}

void MusicSelectScene::onLanguageChanged() {
  Scene::onLanguageChanged();
  // Native retained controls update in place; skin content, playback, and
  // in-progress directory work belong to the active selector session.
  refreshTasksModal(true);
  if (findBmsModal_) findBmsModal_->refresh();
  if (modalLayer_ != nullptr) modalLayer_->applyYogaLayout();
}

void MusicSelectScene::onApplicationBackgroundChanged(bool background) {
  if (decideOverlay_ && decideOverlay_->skin()) {
    decideOverlay_->skin()->backgroundChanged(background);
  }
  if (background) {
    if (archiveUnzipModal_) archiveUnzipModal_->cancelAndWait();
    suspendDirectoryLoad();
    if (!launching_) cancelBrowsingPreload();
    previewController_.reset();
    if (previewAudio_) previewAudio_->silence();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    if (skinSession_) skinSession_->suspendAudio();
#endif
    return;
  }
  if (!sceneActive_ || failed_ || launching_ || recordsExportJob_.inProgress() ||
      context.appInBackground.load(std::memory_order_acquire)) {
    return;
  }
  configureSoundServices();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinSession_ && !context.storageMaintenanceActive) skinSession_->resumeAudio();
#endif
  if (previewAudio_) previewAudio_->resumeDefaultBgm();
  continueDirectoryRestore();
  selectedBarMoved();
}

void MusicSelectScene::reloadLibrary(bool preserveDirectory) {
  if (!chartSession_) return;
  const MusicSelectBarManagerReadView previous =
      preserveDirectory ? bars_.readView() : MusicSelectBarManagerReadView{};
  auto previousSelection = previous.selectedIndex < previous.rowCount()
      ? std::optional<MusicSelectBarId>(previous.rowAt(previous.selectedIndex).id)
      : std::nullopt;
  auto previousDirectories = previous.directory;
  std::vector<MusicSelectBar> previousDirectoryBars(
      previous.directoryBars.begin(), previous.directoryBars.end());
  if (preserveDirectory && !restoreDirectories_.empty()) {
    previousDirectories.insert(previousDirectories.end(),
                                 restoreDirectories_.begin(),
                                 restoreDirectories_.end());
    previousDirectoryBars = restoreDirectoryBars_;
    previousSelection = restoreSelection_;
  } else if (preserveDirectory && directoryRequest_ &&
             !directoryRequest_->autoplay &&
             directoryRequest_->matches(directoryRequest_->generation, previous,
                                          libraryRevision_, scoreRevision_)) {
    previousDirectories.push_back(directoryRequest_->directory.id);
    previousDirectoryBars.push_back(directoryRequest_->directory);
    previousSelection.reset();
  }
  cancelDirectoryLoad();
  const std::uint64_t loadedRevision =
      context.chartRepository.GetLibraryRevision();
  const std::uint64_t loadedScoreRevision = context.scoreRepository.GetRevision();
  if (folderStatusLoader_) folderStatusLoader_->cancel();
  folderStatusRowsRevision_.reset();
  folderStatusRetryAt_.reset();
  scoreCache_ = std::make_shared<const ScoreBestCache>(
      context.scoreRepository.LoadBestScores());
  clearRankCache_ = std::make_shared<const ScoreClearRankCache>(
      context.scoreRepository.LoadBestClearRanks());
  playerHistory_ = context.scoreRepository.LoadPlayerScoreHistory();
  recentScoreImprovements_ = {};
  recentScoreImprovementsLoaded_ = false;
  libraryRevision_ = loadedRevision;
  scoreRevision_ = loadedScoreRevision;
  repositoryMetadata_ = MusicSelectRepositoryProjection::metadataForRevision(
      *chartSession_, long_note_mode::valueFromId(context.settings.selectedLnMode),
      loadedRevision, repositoryMetadata_);
  auto projection = MusicSelectRepositoryProjection{}.projectRoot(
      *repositoryMetadata_, searchHistory_.entries(), libraryRevision_);
  assignmentDayId_ = kombo::today();
  assignmentDay_ = {};
  assignmentCharts_.reset();
  std::string komboError;
  if (const auto state = context.scoreRepository.LoadKombo(komboError)) {
    const auto day = state->days.find(assignmentDayId_);
    if (day != state->days.end()) assignmentDay_ = day->second;
    auto assignments = musicSelectAssignmentsRoot(i18n::tr("kombo.ui.assignment_folder"));
    projection.root.push_back(assignments.id);
    projection.bars.push_back(std::move(assignments));
  } else {
    SDL_Log("Unable to load assignment folders: %s", komboError.c_str());
  }
  MusicSelectBar goals{.id={"container:goals"}, .kind=skin::MusicSelectBarKind::Container,
      .title=i18n::tr("goals.ui.folder"),
      .presentation={.kind=skin::MusicSelectBarKind::Container,
          .title=i18n::tr("goals.ui.folder"), .exists=true},
      .selectable=true, .sortable=true, .childrenLoaded=false};
  projection.root.push_back(goals.id);
  projection.bars.push_back(std::move(goals));
  bars_.refresh(std::move(projection));
  bars_.configure({.modeFilter = context.settings.skinModeFilterName,
                   .difficultyFilter =
                       context.settings.skinDifficultyFilterName,
                   .sortId = context.settings.skinSortId});
  if (preserveDirectory) {
    restoreDirectories_ = std::move(previousDirectories);
    restoreDirectoryBars_ = std::move(previousDirectoryBars);
    restoreSelection_ = previousSelection;
    continueDirectoryRestore();
  }
  syncResolvedFilters();
}

void MusicSelectScene::syncResolvedFilters() {
  const auto snapshot = bars_.readView();
  if (context.settings.skinModeFilterName == snapshot.resolvedModeFilter &&
      context.settings.skinDifficultyFilterName ==
          snapshot.resolvedDifficultyFilter) {
    return;
  }
  context.settings.skinModeFilterName = snapshot.resolvedModeFilter;
  context.settings.skinDifficultyFilterName =
      snapshot.resolvedDifficultyFilter;
  if (!context.saveSettings()) {
    SDL_Log("Unable to save music-select resolved filters");
  }
}

std::int64_t MusicSelectScene::elapsedMicros() const {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now() - started_)
      .count();
}

void MusicSelectScene::requestFolderStatus(
    const MusicSelectBarManagerReadView &snapshot) {
  const auto priority = snapshot.selectedIndex < snapshot.rows.size()
      ? snapshot.rows[snapshot.selectedIndex].id : MusicSelectBarId{};
  if (folderStatusLoader_) folderStatusLoader_->prioritize(priority);
  if (folderStatusRowsRevision_ == snapshot.rowsRevision) {
    if (!folderStatusRetryAt_ ||
        std::chrono::steady_clock::now() < *folderStatusRetryAt_) return;
  } else {
    folderStatusRetryAt_.reset();
  }
  folderStatusRowsRevision_ = snapshot.rowsRevision;
  std::vector<MusicSelectBar> directories;
  for (const auto &bar : snapshot.rows) {
    switch (bar.kind) {
    case skin::MusicSelectBarKind::Folder:
    case skin::MusicSelectBarKind::Hash:
    case skin::MusicSelectBarKind::Command:
    case skin::MusicSelectBarKind::SearchWord:
      directories.push_back(bar);
      break;
    default: break;
    }
  }
  for (const auto &bar : snapshot.directoryBars) {
    if (bar.kind == skin::MusicSelectBarKind::Folder &&
        std::ranges::find(directories, bar.id, &MusicSelectBar::id) == directories.end()) {
      directories.push_back(bar);
    }
  }
  if (directories.empty() && !folderStatusLoader_) return;
  if (!folderStatusLoader_) {
    folderStatusLoader_ = std::make_unique<MusicSelectFolderStatusLoader>();
  }
  const int longNoteMode = long_note_mode::valueFromId(context.settings.selectedLnMode);
  const bool requested = folderStatusLoader_->request(
      std::move(directories), snapshot.resolvedModeFilter, longNoteMode,
      [this, scores = scoreCache_, clears = clearRankCache_,
       mode = snapshot.resolvedModeFilter, longNoteMode,
       session = std::make_shared<std::optional<ChartRepository::Session>>(),
       improvements = std::optional<RecentScoreImprovements>{},
       now = unixMillis() / 1'000](const MusicSelectBar &bar,
                                  std::stop_token stop) mutable {
        if (!*session) *session = context.chartRepository.OpenSession();
        if (!*session) throw std::runtime_error("Unable to open chart database");
        if (bar.kind == skin::MusicSelectBarKind::Command && !improvements) {
          improvements = context.scoreRepository.LoadRecentScoreImprovements(
              now, longNoteMode);
        }
        return MusicSelectRepositoryProjection::loadFolderStatus(
            **session, bar,
            {.scoreFor = [scores](const bms_parser::ChartMeta &meta, int mode) {
               return scores->bestFor(meta, mode);
             },
             .clearFor = [clears](const bms_parser::ChartMeta &meta, int mode) {
               return clears->bestRankFor(meta, mode);
             },
             .recentScoreImprovements = improvements ? &*improvements : nullptr,
             .modeFilter = mode,
             .selectedLongNoteMode = longNoteMode}, stop);
      }, priority);
  if (folderStatusRetryAt_) {
    if (requested) {
      folderStatusRetryAt_.reset();
    } else {
      folderStatusRetryAt_ = std::chrono::steady_clock::now() +
                             std::chrono::seconds(1);
    }
  }
}

void MusicSelectScene::selectedBarMoved() {
  closeRankings();
  if (revealContextMenu_) revealContextMenu_->dismiss();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  cancelSelectedChartAnalysis();
  selectedChartInformation_.reset();
  selectedChartAnalysisStarted_ = false;
#endif
  const auto snapshot = bars_.readView();
  if (directoryRequest_ &&
      !directoryRequest_->matches(directoryRequest_->generation, snapshot,
                                   libraryRevision_, scoreRevision_)) {
    cancelDirectoryLoad();
  }
  requestFolderStatus(snapshot);
  // Preload the newly selected chart (parse + jukebox) in the background so a
  // heavy archive chart is ready by the time the user presses Start.
  startPreloadForSelection();
  // Pinned MusicSelector retains rankingOffset across bar changes; only its
  // ranking-position writer mutates that field.
  selectedReplay_ =
      snapshot.selectedIndex < snapshot.rowCount()
          ? musicSelectFirstExistingReplay(
                &snapshot.rowAt(snapshot.selectedIndex))
          : -1;
  songBarChangeMicros_ = elapsedMicros();

  const auto previewMove = previewController_.selectedBarMoved(
      previewSelection(snapshot, context.settings),
      songBarChangeMicros_);
  if (previewMove.stopAudio && previewAudio_) {
    // Leaving a song folder returns to the looping select BGM: pinned
    // Beatoraja drops the preview but the selector keeps the SELECT sound
    // running, so route through the default rather than going silent.
    previewAudio_->switchTo(std::nullopt);
  }

  if (rankingGeneration_ != 0 && context.irRankingService) {
    context.irRankingService->close(rankingGeneration_);
  }
  rankingGeneration_ = 0;
  rankingRevision_ = 0;
  rankingRequest_.reset();
  rankingCacheKey_.clear();
  rankingLoadAtMicros_ = -1;
  setRanking({});

  irAccountEvidenceRevision_ =
      context.irAccountEvidenceRevision.load(std::memory_order_acquire);
  if (!context.irRankingService || context.irAccountNameSnapshot().empty() ||
      snapshot.selectedIndex >= snapshot.rowCount()) {
    return;
  }
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->meta.BmsPath.empty()) {
    return;
  }

  const auto providerId = ir::firstEnabledRankingProvider(
      context.settings.irProviders, context.irDrivers);
  if (!providerId) return;
  const auto &provider = context.settings.irProviders.at(*providerId);

  const auto &meta = selected.chart->meta;
  rankingRequest_ = ir::IrRankingRequest{
      .profileId = context.profileManager.activeProfile().id,
      .providerId = *providerId,
      .serverOrigin = provider.serverOrigin,
      .chart = {.keyMode = meta.KeyMode,
                .chartMd5 = meta.MD5,
                .chartSha256 = meta.SHA256,
                .totalNotes = meta.TotalNotes},
  };
  rankingCacheKey_ = musicSelectRankingCacheKey(
      *rankingRequest_, irAccountEvidenceRevision_);

  std::int64_t delayMillis = kRankingDurationMillis;
  if (const auto cached = rankingCache_.find(rankingCacheKey_);
      cached != rankingCache_.end()) {
    setRanking(cached->second.snapshot);
    delayMillis += std::max<std::int64_t>(
        kRankingReloadDurationMillis -
            (unixMillis() - cached->second.updatedUnixMillis),
        0);
  }
  rankingLoadAtMicros_ =
      songBarChangeMicros_ + delayMillis * 1'000;
}

void MusicSelectScene::setRanking(MusicSelectRankingSnapshot next) {
  if (ranking_.state != next.state) {
    rankingTimerMicros_.fill(std::nullopt);
    int timer = -1;
    switch (next.state) {
    case MusicSelectRankingState::Access: timer = 0; break;
    case MusicSelectRankingState::Finish: timer = 1; break;
    case MusicSelectRankingState::Fail: timer = 2; break;
    case MusicSelectRankingState::None: break;
    }
    if (timer >= 0) {
      rankingTimerMicros_[static_cast<std::size_t>(timer)] = elapsedMicros();
    }
  }
  ranking_ = std::move(next);
}

void MusicSelectScene::updateRanking() {
  if (rankingsModal_ && rankingsModal_->isOpen()) return;
  if (!context.irRankingService || !rankingRequest_) return;
  const auto now = elapsedMicros();
  if (rankingLoadAtMicros_ != -1 && now > rankingLoadAtMicros_) {
    rankingLoadAtMicros_ = -1;
    rankingGeneration_ = context.irRankingService->open(*rankingRequest_);
    rankingRevision_ = 0;
  }
  if (rankingGeneration_ == 0) return;

  auto service = context.irRankingService->snapshot();
  if (service.generation != rankingGeneration_) {
    return;
  }
  // Page readiness can change without a visible revision when an older
  // request exits. Check it before skipping an unchanged projection.
  if (service.state == ir::IrRankingSnapshotState::Succeeded &&
      service.ranking && service.ranking->nextPageToken &&
      !service.loadingNextPage && !service.paginationBlocked) {
    if (context.irRankingService->loadNextPage(rankingGeneration_)) {
      service = context.irRankingService->snapshot();
    }
  }
  if (service.revision == rankingRevision_) return;
  rankingRevision_ = service.revision;

  auto projected = projectMusicSelectRanking(service, rankingOffset_);
  projected.pendingDurationMillis = -1;
  setRanking(std::move(projected));
  if ((ranking_.state == MusicSelectRankingState::Finish && ranking_.complete) ||
      ranking_.state == MusicSelectRankingState::Fail) {
    constexpr std::size_t maxRankingCacheEntries = 64;
    if (!rankingCache_.contains(rankingCacheKey_) &&
        rankingCache_.size() >= maxRankingCacheEntries) {
      const auto oldest = std::ranges::min_element(
          rankingCache_, {}, [](const auto &entry) {
            return entry.second.updatedUnixMillis;
          });
      rankingCache_.erase(oldest);
    }
    rankingCache_[rankingCacheKey_] = {
        .snapshot = ranking_, .updatedUnixMillis = unixMillis()};
  }
}

void MusicSelectScene::setPanelState(int next) {
  if (panelState_ == next) return;
  const auto now = elapsedMicros();
  if (panelState_ > 0 && panelState_ <= 6) {
    const auto index = static_cast<std::size_t>(panelState_ - 1);
    panelOffMicros_[index] = now;
    panelOnMicros_[index].reset();
  }
  if (next > 0 && next <= 6) {
    const auto index = static_cast<std::size_t>(next - 1);
    panelOnMicros_[index] = now;
    panelOffMicros_[index].reset();
  }
  panelState_ = next;
}

skin::MusicSelectSkinFrame MusicSelectScene::makeFrame() const {
  const auto snapshot = bars_.readView();
  skin::MusicSelectSkinFrame frame;
  frame.serial = std::max<std::uint64_t>(1, frameSerial_);
  frame.elapsedMillis = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now() - started_)
                            .count();
  frame.songList = bars_.songListFrame();
  frame.songList.elapsedMillis = frame.elapsedMillis;
  const auto wall = unixMillis();
  frame.songList.wallClockMillis = wall;
  frame.songList.wallClockSeconds = wall / 1000;
  // PlayerConfig.getLnmode(), consumed by SkinBar's LN label selection, is
  // zero-based: LN, CN, HCN. The gameplay model uses the distinct 1/2/3
  // representation internally.
  frame.songList.playerLnMode =
      long_note_mode::valueFromId(context.settings.selectedLnMode) -
      long_note_mode::kLnValue;
  frame.songList.movementDirection = snapshot.movementDirection;
  frame.songList.movementEndMillis = snapshot.movementEndMillis;

  const std::time_t wallSeconds = static_cast<std::time_t>(wall / 1000);
  MusicSelectPropertyRuntimeSnapshot propertyRuntime;
  propertyRuntime.wallClock = localClockFields(wallSeconds);
  propertyRuntime.applicationUptimeMillis =
      context.applicationUptimeMillis.load(std::memory_order_acquire);
  propertyRuntime.framesPerSecond =
      context.currentFramesPerSecond.load(std::memory_order_acquire);
  propertyRuntime.panelState = panelState_;
  propertyRuntime.selectedReplay = selectedReplay_;
  propertyRuntime.sortIndex = sortIndex_;
  propertyRuntime.playerName =
      context.profileManager.activeProfile().displayName;
  // Beatoraja property 30 is setter-only and always reads as an empty string.
  propertyRuntime.searchWord.clear();
  const auto tableContext = musicSelectTableContextForLaunch(snapshot);
  propertyRuntime.tableName = tableContext.name;
  propertyRuntime.tableLevel = tableContext.level;
  propertyRuntime.tableFullName = tableContext.fullName;
  propertyRuntime.irName = context.settings.irProviders.empty()
                               ? std::string{}
                               : context.settings.irProviders.begin()->first;
  propertyRuntime.irUserName = context.irAccountNameSnapshot();
  propertyRuntime.irOnline = !propertyRuntime.irUserName.empty();
  propertyRuntime.ranking = ranking_;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  propertyRuntime.selectedSongInformation = selectedChartInformation_.get();
  frame.gameplayGraph.chart = selectedChartInformation_;
#endif
  if (rankingLoadAtMicros_ != -1) {
    propertyRuntime.ranking.pendingDurationMillis =
        (rankingLoadAtMicros_ - elapsedMicros()) / 1'000;
  } else {
    propertyRuntime.ranking.pendingDurationMillis = -1;
  }
  propertyRuntime.playerHistory = playerHistory_;
  if (snapshot.selectedIndex < snapshot.rowCount()) {
    const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
    if (selected.chart) {
      const auto &record = *selected.chart;
      const auto &meta = record.meta;
      frame.stageFile = resolveChartAsset(record, meta.StageFile);
      frame.banner = resolveChartAsset(record, meta.Banner);
    }
  }
  frame.properties =
      projectMusicSelectProperties(context.settings, snapshot, propertyRuntime);
  if (startInputMicros_) frame.properties.timers[1] = *startInputMicros_;
  frame.properties.timers[11] = songBarChangeMicros_;
  for (std::size_t index = 0; index < panelOnMicros_.size(); ++index) {
    if (panelOnMicros_[index]) {
      frame.properties.timers[21 + static_cast<int>(index)] =
          *panelOnMicros_[index];
    }
    if (panelOffMicros_[index]) {
      frame.properties.timers[31 + static_cast<int>(index)] =
          *panelOffMicros_[index];
    }
  }
  for (std::size_t index = 0; index < rankingTimerMicros_.size(); ++index) {
    if (rankingTimerMicros_[index]) {
      frame.properties.timers[172 + static_cast<int>(index)] =
          *rankingTimerMicros_[index];
    }
  }
  return frame;
}

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
void MusicSelectScene::cancelSelectedChartAnalysis() {
  ++selectedChartAnalysisGeneration_;
  if (selectedChartAnalysis_ != nullptr) {
    selectedChartAnalysis_->cancelled.store(true, std::memory_order_release);
  }
  selectedChartAnalysis_.reset();
}

void MusicSelectScene::updateSelectedChartAnalysis() {
  if (selectedChartAnalysis_ != nullptr &&
      selectedChartAnalysis_->finished.load(std::memory_order_acquire)) {
    const auto analysis = std::exchange(selectedChartAnalysis_, {});
    if (!analysis->cancelled.load(std::memory_order_acquire) &&
        analysis->generation == selectedChartAnalysisGeneration_) {
      std::scoped_lock lock(analysis->mutex);
      selectedChartInformation_ = std::move(analysis->result);
    }
  }
  if (selectedChartAnalysisStarted_ || selectedChartAnalysis_ != nullptr ||
      launching_ ||
      elapsedMicros() <= songBarChangeMicros_ + 350'000) {
    return;
  }

  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song ||
      !selected.presentation.exists || !selected.chart) {
    return;
  }

  // MusicSelector starts this BMS model load after notesGraphDuration and
  // does not retry it until another selected-bar transition.
  const auto path = selected.chart->meta.BmsPath;
  const int longNoteMode =
      long_note_mode::valueFromId(context.settings.selectedLnMode);
  auto analysis = std::make_shared<SelectedChartAnalysis>();
  analysis->generation = selectedChartAnalysisGeneration_;
  // MusicSelector starts a detached model-load thread after its 350 ms
  // debounce. A later bar move must not wait for that previous model before
  // it can render the next selection; publication is gated by this mailbox's
  // current selection generation instead.
  std::thread([path, longNoteMode, analysis] {
    std::shared_ptr<const SkinGameplayChartGraphState> result;
    try {
      auto chart = play_options::parseChart(
          path, analysis->cancelled, "music-select chart information");
      if (chart && !analysis->cancelled.load(std::memory_order_acquire)) {
        applyEffectiveLongNoteModeToChart(*chart, longNoteMode);
        auto model = buildPlayfieldChartVisualModel(*chart, longNoteMode);
        if (!analysis->cancelled.load(std::memory_order_acquire)) {
          result = std::make_shared<const SkinGameplayChartGraphState>(
              std::move(model.skinGameplayGraph));
        }
      }
    } catch (...) {
    }
    if (!analysis->cancelled.load(std::memory_order_acquire)) {
      std::scoped_lock lock(analysis->mutex);
      analysis->result = std::move(result);
    }
    analysis->finished.store(true, std::memory_order_release);
  }).detach();
  selectedChartAnalysis_ = std::move(analysis);
  selectedChartAnalysisStarted_ = true;
}

TextInputBox *MusicSelectScene::skinTextInputForSize(int requestedSize) {
  const int size = std::max(1, requestedSize);
  const auto existing = skinTextInputs_.find(size);
  if (existing != skinTextInputs_.end()) return existing->second;
  auto *input = new TextInputBox(kFontPath, size);
  input->setPositionType(YGPositionTypeAbsolute);
  input->setZIndex(9000);
  input->setPadding(Edge::All, 0);
  input->setVAlign(TextView::MIDDLE);
  input->setVisible(false);
  input->onSubmit([input](const std::string &) { input->endEditing(); });
  input->onEditingFinished(
      [this](const std::string &value) { commitSkinTextEditing(value); });
  addView(input);
  skinTextInputs_.insert_or_assign(size, input);
  return input;
}

void MusicSelectScene::beginSkinTextEditing(
    const skin::MusicSelectSkinPointerResult::StringFocus &focus) {
  if (skinTextInput_ != nullptr && skinTextInput_->getSelected()) {
    skinTextInput_->endEditing();
  }
  skinTextInput_ = skinTextInputForSize(
      static_cast<int>(std::lround(focus.bounds.height)));
  skinTextInput_->setEditingText(focus.currentValue);
  activeSkinStringWriter_ = focus.writer;
  const auto colorChannel = [](float value) {
    return static_cast<Uint8>(
        std::lround(std::clamp(value, 0.0F, 1.0F) * 255.0F));
  };
  skinTextInput_->setColor(
      {colorChannel(focus.rgba[0]), colorChannel(focus.rgba[1]),
       colorChannel(focus.rgba[2]), colorChannel(focus.rgba[3])});
  skinTextInput_->setEditingText(focus.currentValue);
  skinTextInput_->setSize(static_cast<int>(std::lround(focus.bounds.width)),
                          static_cast<int>(std::lround(focus.bounds.height)));
  skinTextInput_->setPositionNoLayout(
      static_cast<int>(std::lround(focus.bounds.x)),
      static_cast<int>(std::lround(focus.bounds.y)),
      YGPositionTypeAbsolute);
  skinTextInput_->setVisible(true);
  skinTextInput_->beginEditing();
}

void MusicSelectScene::commitSkinTextEditing(const std::string &value) {
  const auto writer = std::exchange(activeSkinStringWriter_, std::nullopt);
  if (writer && skinSession_) {
    (void)skinSession_->queueStringWrite(*writer, value);
  }
  if (skinTextInput_ != nullptr) skinTextInput_->setVisible(false);
}

void MusicSelectScene::applySkinPointerResult(
    const skin::MusicSelectSkinPointerResult &pointer,
    MusicSelectPointerOrigin origin) {
  if (pointer.focusedStringWriter) {
    beginSkinTextEditing(*pointer.focusedStringWriter);
  }
  if (pointer.closeDirectory) closeDirectory();
  if (!pointer.selectIndex) return;
  const auto snapshot = bars_.readView();
  if (*pointer.selectIndex >= snapshot.rowCount()) return;
  const auto &clicked = snapshot.rowAt(*pointer.selectIndex);
  const bool activate = musicSelectPointerActivatesRow(origin);
  if (skin::musicSelectIsDirectoryBarKind(clicked.kind)) {
    (void)bars_.select(clicked.id);
    if (activate) {
      (void)openDirectory(clicked);
      syncResolvedFilters();
    }
    selectedBarMoved();
  } else if (musicSelectIsUnzipAllAction(clicked) ||
             (clicked.kind == skin::MusicSelectBarKind::Executable &&
              clicked.chart && clicked.chart->solidArchive)) {
    (void)bars_.select(clicked.id);
    selectedBarMoved();
    if (activate && (musicSelectIsUnzipAllAction(clicked) ||
                     musicSelectIsSolidArchiveAction(clicked))) launchSelected();
  } else if (musicSelectPointerKeepsCenteredBar(clicked.kind) && activate) {
    launchSelected();
  }
}

bool MusicSelectScene::queueSkinPointerEvent(SDL_Event &event) {
  if (!skinSession_) return false;
  UiLogicalPoint point;
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    if (event.button.which == SDL_TOUCH_MOUSEID) return false;
    rendering::screenToUi(event.button.x * rendering::widthScale,
                          event.button.y * rendering::heightScale,
                          point.x, point.y);
    const auto pointer = skinSession_->queuePointerDown(
        point, static_cast<int>(event.button.button) - 1, steadyMicros());
    applySkinPointerResult(pointer, MusicSelectPointerOrigin::Mouse);
    return pointer.consumed;
  }
  case SDL_EVENT_MOUSE_MOTION:
    if (event.motion.which == SDL_TOUCH_MOUSEID || event.motion.state == 0) {
      return false;
    }
    rendering::screenToUi(event.motion.x * rendering::widthScale,
                          event.motion.y * rendering::heightScale,
                          point.x, point.y);
    return skinSession_->queuePointerDrag(point, steadyMicros());
  case SDL_EVENT_FINGER_DOWN: {
    if (sdl_pointer_event::isMouseSynthesizedTouch(event)) return false;
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x,
                              point.y);
    const auto target = skinSession_->pointerTargetAt(point);
    if (target.kind == skin::MusicSelectSkinPointerTargetKind::Bar) {
      return skinTouchGesture_.begin(event.tfinger.fingerID, event.tfinger.x,
                                     event.tfinger.y,
                                     MusicSelectTouchTarget::Bar);
    }
    if (target.kind == skin::MusicSelectSkinPointerTargetKind::None &&
        skinTouchGesture_.begin(event.tfinger.fingerID, event.tfinger.x,
                                event.tfinger.y,
                                MusicSelectTouchTarget::Navigation)) {
      return true;
    }
    const auto pointer =
        skinSession_->queuePointerDown(point, 0, steadyMicros());
    applySkinPointerResult(pointer, MusicSelectPointerOrigin::Touch);
    // The authored text target has just created and focused the native input.
    // Forward its initiating touch too, so platform text controls retain the
    // same touch lifecycle as a directly touched TextInputBox.
    if (pointer.focusedStringWriter && skinTextInput_ != nullptr) {
      (void)skinTextInput_->handleEvents(event);
    }
    if (target.kind == skin::MusicSelectSkinPointerTargetKind::Slider &&
        pointer.consumed) {
      (void)skinTouchGesture_.begin(event.tfinger.fingerID, event.tfinger.x,
                                    event.tfinger.y,
                                    MusicSelectTouchTarget::Slider);
    }
    return pointer.consumed;
  }
  case SDL_EVENT_FINGER_MOTION: {
    if (sdl_pointer_event::isMouseSynthesizedTouch(event)) return false;
    const auto motion =
        skinTouchGesture_.move(event.tfinger.fingerID, event.tfinger.x,
                               event.tfinger.y);
    if (!motion.accepted) return false;
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x,
                              point.y);
    if (motion.sliderDrag) {
      (void)skinSession_->queuePointerDrag(point, steadyMicros());
    }
    if (motion.rowDelta != 0) {
      const int duration = context.settings.skinMusicSelectScrollDurationLow;
      const bool increase = motion.rowDelta > 0;
      const int direction = increase ? duration : -duration;
      const auto deadline = unixMillis() + duration;
      for (int count = std::abs(motion.rowDelta); count > 0; --count) {
        bars_.move(increase, direction, deadline);
      }
      if (systemSound_) systemSound_->playScratch();
      selectedBarMoved();
    }
    return true;
  }
  case SDL_EVENT_FINGER_CANCELED:
    if (sdl_pointer_event::isMouseSynthesizedTouch(event)) return false;
    // Retire only this finger's capture without applying its tap/back result.
    return skinTouchGesture_.end(event.tfinger.fingerID).accepted;
  case SDL_EVENT_FINGER_UP: {
    if (sdl_pointer_event::isMouseSynthesizedTouch(event)) return false;
    const auto release = skinTouchGesture_.end(event.tfinger.fingerID);
    if (!release.accepted) return false;
    if (release.goBack) {
      closeDirectory();
      return true;
    }
    if (release.tap) {
      rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x,
                                point.y);
      const auto pointer =
          skinSession_->queuePointerDown(point, 0, steadyMicros());
      applySkinPointerResult(pointer, MusicSelectPointerOrigin::Touch);
    }
    return true;
  }
  default:
    return false;
  }
}
#endif

EventHandleResult MusicSelectScene::handleEvents(SDL_Event &event) {

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  std::optional<UiLogicalPoint> observedPointer;
  UiLogicalPoint point;
  if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which != SDL_TOUCH_MOUSEID) {
    rendering::screenToUi(event.motion.x * rendering::widthScale,
                          event.motion.y * rendering::heightScale, point.x, point.y);
    observedPointer = point;
  } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
             event.button.which != SDL_TOUCH_MOUSEID) {
    rendering::screenToUi(event.button.x * rendering::widthScale,
                          event.button.y * rendering::heightScale, point.x, point.y);
    observedPointer = point;
  } else if ((event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION) &&
             event.tfinger.touchID != SDL_MOUSE_TOUCHID) {
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x, point.y);
    observedPointer = point;
  }
  if (observedPointer) {
    skinPointerUiPosition_ = observedPointer;
    if (skinSession_) skinSession_->setPointerPosition(*observedPointer);
  }
#endif

  if (failed_) {
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat == 0) {
      switch (event.key.key) {
      case SDLK_RETURN:
      case SDLK_KP_ENTER:
      case SDLK_6:
        openSettings();
        return {};
      case SDLK_ESCAPE:
        context.sceneManager->changeScene("Intro");
        return {};
      default:
        break;
      }
    }
    if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
      switch (event.gbutton.button) {
      case SDL_GAMEPAD_BUTTON_SOUTH:
      case SDL_GAMEPAD_BUTTON_START:
        openSettings();
        return {};
      case SDL_GAMEPAD_BUTTON_EAST:
      case SDL_GAMEPAD_BUTTON_BACK:
        context.sceneManager->changeScene("Intro");
        return {};
      default:
        break;
      }
    }
    if (errorView_ != nullptr) (void)errorView_->handleEvents(event);
    return {};
  }
  refreshToolbarAvailability();
  if (tasksDialog_ && !tasksDialog_->handleEvents(event)) return {};
  if (readmeModal_ && !readmeModal_->handleEvents(event)) return {};
  if (selectorInputBlocked()) resetLogicalInput();
  if (rankingsModal_ && rankingsModal_->isOpen()) {
    if (modalOverlayPortal_) (void)modalOverlayPortal_->handleEvents(event);
    return {};
  }
  if (findBmsModal_ && findBmsModal_->isVisible()) {
    (void)findBmsModal_->handleEvents(event);
    return {};
  }
  if (archiveUnzipModal_ && archiveUnzipModal_->isVisible()) {
    (void)archiveUnzipModal_->handleEvents(event);
    return {};
  }
  // While a chart is launching, the decide overlay blocks all input so the
  // user cannot scroll or change selection mid-launch.
  if (launching_ && decideOverlay_ != nullptr &&
      decideOverlay_->getVisible()) {
    (void)decideOverlay_->handleEvents(event);
    return {};
  }
  if (recordsModal_ != nullptr && recordsModal_->isVisible()) {
    (void)recordsModal_->handleEvents(event);
    return {};
  }
  if (tasksModal_ != nullptr && tasksModal_->getVisible()) {
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat == 0 &&
        event.key.key == SDLK_ESCAPE) {
      tasksModal_->setVisible(false);
      return {};
    }
    (void)tasksModal_->handleEvents(event);
    return {};
  }
  if (playOptionsModal_ != nullptr && playOptionsModal_->root() != nullptr &&
      playOptionsModal_->root()->getVisible()) {
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat == 0 &&
        event.key.key == SDLK_ESCAPE) {
      playOptionsModal_->hide();
      return {};
    }
    (void)playOptionsModal_->root()->handleEvents(event);
    return {};
  }
  if (searchOverlay_ != nullptr && searchOverlay_->getVisible()) {
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.repeat == 0 &&
        event.key.key == SDLK_ESCAPE) {
      hideSearchPrompt();
      return {};
    }
    (void)searchOverlay_->handleEvents(event);
    return {};
  }
  if (revealContextMenu_ && revealContextMenu_->isOpen()) {
    (void)revealContextMenu_->handleEvents(event);
    return {};
  }
  if (toolbar_ != nullptr && !toolbar_->handleEvents(event)) return {};
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinTextInput_ != nullptr && skinTextInput_->getSelected() &&
      event.type == SDL_EVENT_KEY_DOWN && event.key.repeat == 0 &&
      event.key.key == SDLK_ESCAPE) {
    skinTextInput_->endEditing();
  }
  if (skinTextInput_ != nullptr && skinTextInput_->getSelected() &&
      !skinTextInput_->handleEvents(event)) {
    return {};
  }
  if (queueSkinPointerEvent(event)) return {};
#endif

  if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
      event.key.repeat == 0) {
    const bool down = event.type == SDL_EVENT_KEY_DOWN;
    if (inputBindingAdapter_) {
      auto &logicalInput = inputBindingAdapter_->state();
      if (const auto key = musicSelectControlKey(event.key.key)) {
        if (down) {
          logicalInput.controlPressed.insert(*key);
          logicalInput.controlHeld.insert(*key);
        } else {
          logicalInput.controlHeld.erase(*key);
        }
      }
      if (down) {
        if (const auto command = musicSelectCommandKey(event.key)) {
          logicalInput.commands.insert(*command);
        }
      }
    }
    return {};
  }
  if (event.type == SDL_EVENT_MOUSE_WHEEL) {
    if (inputBindingAdapter_) {
      inputBindingAdapter_->state().wheel += event.wheel.y;
    }
    return {};
  }
  return {};
}

void MusicSelectScene::openSelected() {
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (skin::musicSelectIsDirectoryBarKind(selected.kind)) {
    (void)openDirectory(selected);
    syncResolvedFilters();
    selectedBarMoved();
  } else {
    launchSelected();
  }
}

void MusicSelectScene::showDirectoryStatus(i18n::Text message) {
  if (directoryStatusMessage_ == message) return;
  directoryStatusMessage_ = std::move(message);
  if (!directoryStatus_ && !directoryStatusMessage_.empty()) {
    directoryStatus_ = makeText({}, 20, app_theme::textPrimary);
    directoryStatus_->setPositionType(YGPositionTypeAbsolute);
    directoryStatus_->setPosition(Edge::Left, 20);
    directoryStatus_->setPosition(Edge::Top, 20);
    directoryStatus_->setWidth(480);
    directoryStatus_->setHeight(104);
    directoryStatus_->setZIndex(3000);
    addView(directoryStatus_);
  }
  if (directoryStatus_) {
    directoryStatus_->setLocalizedText(directoryStatusMessage_);
    directoryStatus_->setVisible(!directoryStatusMessage_.empty());
  }
}

void MusicSelectScene::suspendDirectoryLoad() {
  // Backgrounding invalidates the worker generation, not the user's location.
  // A normal open can also resume as a restore. Never autoplay on foreground.
  if (restoreDirectories_.empty() && directoryRequest_ &&
      !directoryRequest_->autoplay && !directoryRequest_->reload) {
    const auto view = bars_.readView();
    if (directoryRequest_->matches(directoryRequest_->generation, view,
                                   libraryRevision_, scoreRevision_)) {
      restoreDirectories_.push_back(directoryRequest_->directory.id);
      restoreDirectoryBars_.assign(view.directoryBars.begin(), view.directoryBars.end());
      restoreDirectoryBars_.push_back(directoryRequest_->directory);
      restoreSelection_.reset();
    }
  }
  if (directoryLoader_) directoryLoader_->cancel();
  directoryRequest_.reset();
  showDirectoryStatus({});
}

void MusicSelectScene::cancelDirectoryLoad() {
  if (directoryLoader_) directoryLoader_->cancel();
  directoryRequest_.reset();
  restoreDirectories_.clear();
  restoreDirectoryBars_.clear();
  restoreSelection_.reset();
  showDirectoryStatus({});
}

void MusicSelectScene::requestDirectoryLoad(const MusicSelectBar &directory,
                                           bool autoplay) {
  if (!repositoryMetadata_ ||
      context.appInBackground.load(std::memory_order_acquire)) return;
  const auto snapshot = bars_.readView();
  if (directoryRequest_ && directoryRequest_->directory.id == directory.id &&
      directoryRequest_->autoplay == autoplay &&
      directoryRequest_->matches(directoryRequest_->generation, snapshot,
                                   libraryRevision_, scoreRevision_)) return;
  if (!directoryLoader_) {
    directoryLoader_ = std::make_unique<MusicSelectDirectoryLoader>();
  }
  const MusicSelectBarManagerConfig config{
      .modeFilter = context.settings.skinModeFilterName,
      .difficultyFilter = context.settings.skinDifficultyFilterName,
      .sortId = context.settings.skinSortId};
  const auto generation = directoryLoader_->request(
      directory.id,
      [repository = &context.chartRepository, metadata = repositoryMetadata_,
       directory, autoplay, scores = scoreCache_, clears = clearRankCache_, config,
       replayRoot = context.replayRepository.GetResolvedProfileRoot(),
       longNoteMode = long_note_mode::valueFromId(context.settings.selectedLnMode)]
      (std::stop_token stop) {
        if (autoplay) {
          return loadMusicSelectPhysicalDirectoryAutoplay(
              *repository, directory, longNoteMode, stop);
        }
        return loadMusicSelectPhysicalDirectory(
            *repository, *metadata, directory, scores, clears, replayRoot,
            config, longNoteMode, stop);
      });
  directoryRequest_ = MusicSelectDirectoryRequest{
      .directory = directory,
      .generation = generation,
      .rowsRevision = snapshot.rowsRevision,
      .libraryRevision = libraryRevision_,
      .scoreRevision = scoreRevision_,
      .autoplay = autoplay,
      .reload = !snapshot.directory.empty() &&
                snapshot.directory.back() == directory.id};
  showDirectoryStatus(i18n::message("music_select.directory.loading",
                                    {{"folder", directory.title}}));
}

void MusicSelectScene::continueDirectoryRestore() {
  while (!restoreDirectories_.empty()) {
    const auto id = restoreDirectories_.front();
    if (!bars_.select(id)) {
      const auto transient = std::ranges::find(restoreDirectoryBars_, id,
                                               &MusicSelectBar::id);
      constexpr std::string_view prefix = "same-folder:";
      if (transient != restoreDirectoryBars_.end() && restoreGoalDirectory(*transient)) {
        restoreDirectories_.erase(restoreDirectories_.begin());
        continue;
      }
      if (transient != restoreDirectoryBars_.end() &&
          transient->kind == skin::MusicSelectBarKind::SameFolder &&
          id.value.starts_with(prefix) &&
          bars_.select({id.value.substr(prefix.size())}) &&
          openSameFolder(false)) {
        restoreDirectories_.erase(restoreDirectories_.begin());
        continue;
      }
      cancelDirectoryLoad();
      return;
    }
    const auto view = bars_.readView();
    const auto directory = view.rowAt(view.selectedIndex);
    if (!directory.childrenLoaded) {
      if (directory.kind == skin::MusicSelectBarKind::Folder ||
          directory.kind == skin::MusicSelectBarKind::SearchWord ||
          musicSelectIsSolidArchiveDirectory(directory)) {
        requestDirectoryLoad(directory);
        return;
      }
      if (!loadDirectoryChildren(directory)) {
        cancelDirectoryLoad();
        return;
      }
    }
    if (!bars_.open(id)) {
      cancelDirectoryLoad();
      return;
    }
    restoreDirectories_.erase(restoreDirectories_.begin());
  }
  if (restoreSelection_) (void)bars_.select(*restoreSelection_);
  restoreSelection_.reset();
  restoreDirectoryBars_.clear();
}

void MusicSelectScene::applyDirectoryLoads() {
  if (failed_) {
    cancelDirectoryLoad();
    return;
  }
  const auto view = bars_.readView();
  // A failed explicit reload can leave the previous page provider installed.
  // Keep the newer retry message instead of rebuilding the same prompt every frame.
  if (!directoryRequest_ && view.rowProvider && !view.rowProvider->diagnostic().empty() &&
      directoryStatusMessage_ == i18n::Text{}) {
    showDirectoryStatus(i18n::message("music_select.directory.page_error",
                                      {{"detail", view.rowProvider->diagnostic()}}));
  }
  if (!directoryLoader_) return;
  if (directoryRequest_ &&
      !directoryRequest_->matches(directoryRequest_->generation, view,
                                   libraryRevision_, scoreRevision_)) {
    cancelDirectoryLoad();
  }
  for (auto &result : directoryLoader_->takeResults()) {
    if (!directoryRequest_ || result.id != directoryRequest_->directory.id ||
        !directoryRequest_->matches(result.generation, bars_.readView(),
                                     libraryRevision_, scoreRevision_)) continue;
    const auto request = *directoryRequest_;
    directoryRequest_.reset();
    if (!result.error.empty()) {
      restoreDirectories_.clear();
      restoreDirectoryBars_.clear();
      restoreSelection_.reset();
      SDL_Log("Music-select folder %s: %s", result.id.value.c_str(),
                result.error.c_str());
      showDirectoryStatus(i18n::message("music_select.directory.folder_error"));
      continue;
    }
    if (request.autoplay && result.content.children.empty()) {
      cancelDirectoryLoad();
      continue;
    }
    const bool installed = result.content.provider
        ? bars_.installRowProvider(result.id, std::move(result.content.provider))
        : bars_.installChildren(result.id, std::move(result.content.children));
    showDirectoryStatus({});
    if (!installed) {
      cancelDirectoryLoad();
      continue;
    }
    if (request.autoplay) {
      launchDirectoryAutoplay(request.directory);
      continue;
    }
    if (!request.reload && !bars_.open(result.id)) {
      cancelDirectoryLoad();
      continue;
    }
    if (!request.reload && systemSound_) systemSound_->playFolderOpen();
    if (!restoreDirectories_.empty() && restoreDirectories_.front() == result.id) {
      restoreDirectories_.erase(restoreDirectories_.begin());
      continueDirectoryRestore();
    }
    syncResolvedFilters();
    selectedBarMoved();
  }
}

bool MusicSelectScene::openDirectory(const MusicSelectBar &directory) {
  if (directory.id.value == "action:add-recommended-goals") {
    const auto profile = context.profileManager.activeProfile().id;
    defer([this, profile] {
      if (profile == context.profileManager.activeProfile().id) openChartGoals({}, true);
      return true;
    }, 0, true);
    return false;
  }
  if (!skin::musicSelectIsDirectoryBarKind(directory.kind)) return false;
  if ((directory.kind == skin::MusicSelectBarKind::Folder ||
       directory.kind == skin::MusicSelectBarKind::SearchWord ||
       musicSelectIsSolidArchiveDirectory(directory)) &&
      !directory.childrenLoaded) {
    requestDirectoryLoad(directory);
    return false;
  }
  if (!directory.childrenLoaded && !loadDirectoryChildren(directory)) {
    return false;
  }
  const bool opened = bars_.open(directory.id);
  if (opened && systemSound_) systemSound_->playFolderOpen();
  return opened;
}

bool MusicSelectScene::loadDirectoryChildren(
    const MusicSelectBar &directory) {
  if (!chartSession_) return false;
  if (musicSelectIsSolidArchiveDirectory(directory)) {
    requestDirectoryLoad(directory);
    return false;
  }
  const int selectedLongNoteMode =
      long_note_mode::valueFromId(context.settings.selectedLnMode);
  const auto inputFor = [this, selectedLongNoteMode](
                            std::span<const ChartMetaRecord> records,
                            const MusicSelectRepositoryMetadata *metadata = nullptr,
                            std::span<const MusicSelectSearchSource> searches = {},
                            const RecentScoreImprovements *improvements = nullptr) {
    return MusicSelectRepositoryProjectionInput{
        .records = records,
        .scoreFor = [this](const bms_parser::ChartMeta &meta, int mode) {
          return scoreCache_->bestFor(meta, mode);
        },
        .clearFor = [this](const bms_parser::ChartMeta &meta, int mode) {
          return clearRankCache_->bestRankFor(meta, mode);
        },
        .replayExistsFor = [this](const ChartMetaRecord &record, int mode) {
          return musicSelectExistingChartReplaySlots(
              record, mode, context.replayRepository.GetResolvedProfileRoot());
        },
        .courseScoresFor = [this](std::string_view courseKey, int courseId,
                                  int mode, bool doublePlay) {
          return context.scoreRepository.LoadCourseSelectorOptionScores(
              courseKey, courseId, mode, doublePlay);
        },
        .courseReplayExistsFor = [this](const MusicSelectBar &bar, int mode) {
          return musicSelectExistingCourseReplaySlots(
              bar, mode, context.replayRepository.GetResolvedProfileRoot());
        },
        .metadata = metadata,
        .searches = searches,
        .recentScoreImprovements = improvements,
        .modeFilter = context.settings.skinModeFilterName,
        .selectedLongNoteMode = selectedLongNoteMode,
        .repositoryRevision = libraryRevision_};
  };

  std::vector<MusicSelectBar> children;
  switch (directory.kind) {
  case skin::MusicSelectBarKind::Folder: {
    auto content = loadMusicSelectPhysicalDirectory(
        context.chartRepository, *repositoryMetadata_, directory,
        scoreCache_, clearRankCache_,
        context.replayRepository.GetResolvedProfileRoot(),
        MusicSelectBarManagerConfig{
            .modeFilter = context.settings.skinModeFilterName,
            .difficultyFilter = context.settings.skinDifficultyFilterName,
            .sortId = context.settings.skinSortId},
        selectedLongNoteMode);
    return content.provider
        ? bars_.installRowProvider(directory.id, std::move(content.provider))
        : bars_.installChildren(directory.id, std::move(content.children));
  }
  case skin::MusicSelectBarKind::Table: {
    if (directory.tableId == 0) break;
    auto table = MusicSelectRepositoryProjection::loadTableMetadata(
        *chartSession_, directory.tableId, selectedLongNoteMode,
        libraryRevision_ == context.chartRepository.GetLibraryRevision()
            ? repositoryMetadata_.get()
            : nullptr);
    if (!table) return false;
    MusicSelectRepositoryMetadata metadata;
    metadata.tables.push_back(std::move(*table));
    const auto projection = MusicSelectRepositoryProjection{}.project(
        inputFor({}, &metadata));
    children = musicSelectProjectionChildren(projection, directory.id);
    for (auto &child : children) {
      if (child.kind == skin::MusicSelectBarKind::Hash) {
        child.childrenLoaded = false;
      }
    }
    break;
  }
  case skin::MusicSelectBarKind::Hash: {
    MusicSelectDifficultyTableSource table{
        .info = {.id = directory.tableId}};
    table.levels.push_back(
        {.info = {.tableId = directory.tableId,
                  .level = directory.tableLevel}});
    ChartMetaQuery query;
    query.tableId = directory.tableId;
    query.tableLevel = directory.tableLevel;
    query.exactTableLevel = true;
    query.selectedLongNoteMode = selectedLongNoteMode;
    table.levels.front().records.clear();
    chartSession_->QueryChartMeta(query, table.levels.front().records);
    MusicSelectRepositoryMetadata metadata;
    metadata.tables.push_back(std::move(table));
    const auto projection = MusicSelectRepositoryProjection{}.project(
        inputFor({}, &metadata));
    children = musicSelectProjectionChildren(projection, directory.id);
    break;
  }
  case skin::MusicSelectBarKind::Container: {
    if (directory.id.value == "container:goals") {
      std::string error;
      const auto goals = context.scoreRepository.LoadChartGoalIndex(error);
      if (!goals) { SDL_Log("Unable to load goal folder: %s", error.c_str()); return false; }
      ChartMetaQuery query;
      query.allowedSha256 = goals->activeHashes();
      query.selectedLongNoteMode = selectedLongNoteMode;
      std::vector<ChartMetaRecord> records;
      chartSession_->QueryChartMeta(query, records);
      for (const auto &record : records)
        children.push_back(MusicSelectRepositoryProjection::projectSong(
            record, directory.id.value, inputFor({})));
      const auto title = i18n::tr("goals.ui.add_recommended");
      children.push_back({.id={"action:add-recommended-goals"},
          .kind=skin::MusicSelectBarKind::Container, .title=title,
          .presentation={.kind=skin::MusicSelectBarKind::Container, .title=title, .exists=true},
          .selectable=true, .childrenLoaded=true});
      break;
    }
    if (musicSelectIsAssignmentDirectory(directory)) {
      if (!assignmentCharts_)
        assignmentCharts_ = loadMusicSelectAssignmentCharts(
            *chartSession_, *repositoryMetadata_, assignmentDay_, selectedLongNoteMode);
      children = musicSelectAssignmentChildren(
          assignmentDay_, directory, *assignmentCharts_, inputFor({}));
      break;
    }
    const bool lamp = directory.id.value == "container:lamp-update";
    for (int day = 0; day < 30; ++day) {
      const std::string title =
          day == 0 ? "TODAY" : std::to_string(day) + "DAYS AGO";
      children.push_back({
          .id = {"command:" +
                 std::string(lamp ? "lamp-update" : "score-update") +
                 ":" + std::to_string(day)},
          .kind = skin::MusicSelectBarKind::Command,
          .title = title,
          .presentation = {.kind = skin::MusicSelectBarKind::Command,
                           .title = title,
                           .exists = true},
          .selectable = true,
          .sortable = true,
          .childrenLoaded = false,
      });
    }
    break;
  }
  case skin::MusicSelectBarKind::Command: {
    if (!recentScoreImprovementsLoaded_) {
      recentScoreImprovements_ = context.scoreRepository.LoadRecentScoreImprovements(
          unixMillis() / 1'000, selectedLongNoteMode);
      recentScoreImprovementsLoaded_ = true;
    }
    const auto records = MusicSelectRepositoryProjection::loadDirectoryRecords(
        *chartSession_, directory, selectedLongNoteMode,
        &recentScoreImprovements_);
    const auto projection = MusicSelectRepositoryProjection{}.project(
        inputFor(records, nullptr, {}, &recentScoreImprovements_));
    children = musicSelectProjectionChildren(projection, directory.id);
    break;
  }
  case skin::MusicSelectBarKind::SearchWord: {
    requestDirectoryLoad(directory);
    return false;
  }
  case skin::MusicSelectBarKind::SameFolder:
  case skin::MusicSelectBarKind::Song:
  case skin::MusicSelectBarKind::Executable:
  case skin::MusicSelectBarKind::Grade:
  case skin::MusicSelectBarKind::RandomCourse: return false;
  }
  return bars_.installChildren(directory.id, std::move(children));
}

bool MusicSelectScene::openSameFolder(bool notifySelection) {
  if (!chartSession_) return false;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return false;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->unavailable || selected.chart->meta.BmsPath.empty()) {
    return false;
  }

  const auto folder = selected.chart->meta.Folder.empty()
                          ? selected.chart->meta.BmsPath.parent_path()
                          : selected.chart->meta.Folder;
  std::vector<ChartMetaRecord> records;
  ChartMetaQuery query;
  query.exactFolder = folder;
  query.rawSongData = true;
  query.selectedLongNoteMode =
      long_note_mode::valueFromId(context.settings.selectedLnMode);
  chartSession_->QueryChartMeta(query, records);
  auto projection = MusicSelectRepositoryProjection{}.project(
      {.records = records,
       .scoreFor = [this](const bms_parser::ChartMeta &meta, int mode) {
         return scoreCache_->bestFor(meta, mode);
       },
       .clearFor = [this](const bms_parser::ChartMeta &meta, int mode) {
         return clearRankCache_->bestRankFor(meta, mode);
       },
       .replayExistsFor = [this](const ChartMetaRecord &record, int mode) {
         return musicSelectExistingChartReplaySlots(
             record, mode,
             context.replayRepository.GetResolvedProfileRoot());
       },
       .selectedLongNoteMode = query.selectedLongNoteMode,
       .repositoryRevision = libraryRevision_});
  std::vector<MusicSelectBar> children;
  std::vector<MusicSelectBarId> childIds;
  for (auto &bar : projection.bars) {
    if (bar.kind == skin::MusicSelectBarKind::Song) {
      childIds.push_back(bar.id);
      children.push_back(std::move(bar));
    }
  }
  MusicSelectBar directory{
      .id = {"same-folder:" + selected.id.value},
      .kind = skin::MusicSelectBarKind::SameFolder,
      .title = selected.title,
      .children = std::move(childIds),
      .presentation = {.kind = skin::MusicSelectBarKind::SameFolder,
                       .title = selected.title,
                       .exists = true},
  };
  if (bars_.openTransient(std::move(directory), std::move(children))) {
    if (notifySelection) {
      syncResolvedFilters();
      selectedBarMoved();
    }
    return true;
  }
  return false;
}

void MusicSelectScene::copySelectedHash(bool sha256) {
  const auto snapshot = bars_.readView();
  const MusicSelectBar *selected =
      snapshot.selectedIndex < snapshot.rowCount()
          ? &snapshot.rowAt(snapshot.selectedIndex)
          : nullptr;
  const std::string hash = musicSelectSelectedHash(selected, sha256);
  if (!hash.empty() && !platform::sdlMain<SDL_SetClipboardText>(hash.c_str())) {
    SDL_Log("Unable to copy selected chart hash: %s", SDL_GetError());
  }
}

void MusicSelectScene::buildSearchPrompt() {
  searchOverlay_ = new BlockingOverlayView(
      0, 0, rendering::window_width, rendering::window_height);
  searchOverlay_->setPositionType(YGPositionTypeAbsolute);
  searchOverlay_->setPosition(Edge::Left, 0);
  searchOverlay_->setPosition(Edge::Top, 0);
  searchOverlay_->setZIndex(3000);
  searchOverlay_->setVisible(false);
  searchOverlay_->setFlexDirection(FlexDirection::Column);
  searchOverlay_->setAlignItems(YGAlignCenter);
  searchOverlay_->setJustifyContent(YGJustifyCenter);
  searchOverlay_->setThemedBackgroundColor(app_theme::scrim);

  auto *panel = new View();
  panel->setWidth(600)
      ->setHeight(250)
      ->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setGap(16)
      ->setPadding(Edge::All, 24)
      ->setThemedBackgroundColor(app_theme::panelStrong)
      ->setCornerRadius(app_theme::panelRadius())
      ->setThemedShadow(app_theme::shadow, app_theme::kModalShadow)
      ->setThemedBorderColor(app_theme::hairlineStrong)
      ->setBorderWidth(1);

  auto *title = makeText(i18n::message("music_select.search.label"), 28, app_theme::textPrimary);
  title->setHeight(40);
  panel->addView(title);

  searchInput_ = new TextInputBox(kFontPath, 22);
  searchInput_->setEditingHint(i18n::message("music_select.search.label"));
  searchInput_->setHeight(58);
  searchInput_->setClearable(true);
  searchInput_->setThemedBackgroundColor(app_theme::insetSurface);
  searchInput_->setThemedBorderColor(app_theme::hairlineStrong);
  searchInput_->setBorderWidth(1);
  searchInput_->setCornerRadius(app_theme::controlRadius());
  searchInput_->setThemedColor(app_theme::textPrimary);
  searchInput_->setVAlign(TextView::MIDDLE);
  searchInput_->onSubmit([this](const std::string &text) {
    hideSearchPrompt();
    search(text);
  });
  panel->addView(searchInput_);

  auto *actions = new View();
  actions->setHeight(58)
      ->setFlexDirection(FlexDirection::Row)
      ->setJustifyContent(YGJustifyFlexEnd)
      ->setGap(12);
  auto *cancel = makeButton(i18n::message("music_select.cancel.label"));
  cancel->setOnClickListener([this] { hideSearchPrompt(); });
  actions->addView(cancel);
  auto *submit = makeButton(i18n::message("music_select.search.label"));
  submit->setOnClickListener([this] {
    const std::string text = searchInput_ ? searchInput_->getText() : "";
    hideSearchPrompt();
    search(text);
  });
  actions->addView(submit);
  panel->addView(actions);

  searchOverlay_->setFocusScope();
  searchOverlay_->setOnNavigationBack([this] { hideSearchPrompt(); });
  searchOverlay_->addView(panel);
  addView(searchOverlay_);
}

void MusicSelectScene::showSearchPrompt() {
  if (searchOverlay_ == nullptr || searchInput_ == nullptr) return;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinTextInput_ != nullptr) skinTextInput_->endEditing();
  skinTouchGesture_.cancel();
#endif
  stopInputListening();
  searchInput_->setEditingText("");
  searchOverlay_->setSize(rendering::window_width, rendering::window_height);
  searchOverlay_->setVisible(true);
  searchOverlay_->applyYogaLayout();
  searchInput_->beginEditing();
}

void MusicSelectScene::hideSearchPrompt() {
  if (searchOverlay_ == nullptr || !searchOverlay_->getVisible()) return;
  if (searchInput_ != nullptr) searchInput_->endEditing();
  searchOverlay_->setVisible(false);
  if (!failed_) startInputListening();
}

void MusicSelectScene::search(std::string text) {
  if (!chartSession_ || !MusicSelectSearchHistory::acceptsText(text)) return;
  bool hasResults;
  try {
    hasResults = chartSession_->HasChartMetaMatchingKeyword(text);
  } catch (const std::exception &error) {
    SDL_Log("Music-select search: %s", error.what());
    showDirectoryStatus(i18n::message("music_select.directory.search_error"));
    return;
  }
  if (!searchHistory_.remember(
          std::move(text), hasResults,
          static_cast<std::size_t>(
              context.settings.skinMusicSelectMaxSearchBarCount))) {
    return;
  }
  const auto &selectedText = searchHistory_.entries().back();
  reloadLibrary(false);
  (void)bars_.select({"search:" + selectedText});
  selectedBarMoved();
}

void MusicSelectScene::closeDirectory() {
  if (directoryRequest_) {
    cancelDirectoryLoad();
    return;
  }
  if (bars_.close()) {
    showDirectoryStatus({});
    if (systemSound_) systemSound_->playFolderClose();
    syncResolvedFilters();
    selectedBarMoved();
  } else {
    executeEvent({.kind = skin::MusicSelectSkinActionKind::Event,
                  .selector = {.value = 12},
                  .arguments = {0, 0}});
  }
}

bool MusicSelectScene::playChartPreview(
    const std::filesystem::path &path, bool highlight,
    const std::shared_ptr<std::atomic_bool> &cancelled, std::stop_token stop) {
  // Runs on the preview service worker. Reuse the selector's completed preload
  // and its native PCM, rather than parsing/decoding a second copy of the chart.
  try {
    while (!cancelled->load(std::memory_order_acquire) && !stop.stop_requested()) {
      // The worker retires a request only after publishing its result. Read
      // status first so completion between the two checks is never missed.
      const bool loading = preloadWorker_ && preloadWorker_->isRequesting(fspath_to_utf8(path));
      std::shared_ptr<audio::PagedPreviewSource> source;
      {
        std::lock_guard lock(preloadMutex_);
        if (preloadedChart_ && preloadedChart_->Meta.BmsPath == path &&
            preloadedRevision_ == context.chartRepository.GetLibraryRevision()) {
          const auto micros = highlight ? audio::FindChartPreviewHighlightMicros(*preloadedChart_) : 0;
          const auto frame = static_cast<std::uint64_t>(micros / 1'000'000) * audio::kPreviewSampleRate +
              static_cast<std::uint64_t>(micros % 1'000'000) * audio::kPreviewSampleRate / 1'000'000;
          source = audio::PagedPreviewSource::Create(*preloadedChart_, preloadedPreviewCache_, frame);
          source->SetLiveGains(previewGains_);
          chartPreviewPlayer_.SetRequest(context.applicationAudio.runtimeState().request);
        }
      }
      if (source) {
        if (cancelled->load(std::memory_order_acquire) || stop.stop_requested()) return false;
        std::string error;
        if (!chartPreviewPlayer_.Start(source, error, highlight)) {
          SDL_Log("Chart preview failed: %s", error.c_str());
          return false;
        }
        // Retain the service request and its cancellation token through the
        // actual backend start so a late failure uses the same serial check.
        if (chartPreviewPlayer_.WaitForStart(*cancelled, stop)) return true;
        chartPreviewPlayer_.Stop();
        return false;
      }
      if (!loading) return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
  } catch (const std::exception &error) {
    SDL_Log("Chart preview failed: %s", error.what());
  }
  return false;
}

void MusicSelectScene::onMemoryPressure() {
  if (launching_) return;
  cancelBrowsingPreload();
  previewController_.reset();
  if (previewAudio_) previewAudio_->switchTo(std::nullopt);
}

void MusicSelectScene::cancelBrowsingPreload() {
  if (preloadWorker_) preloadWorker_->cancel();
  std::lock_guard lock(preloadMutex_);
  preloadedChart_.reset();
  preloadedPreviewCache_.reset();
  preloadedPath_.clear();
}

bool MusicSelectScene::canReusePreloadLocked(const ChartMetaRecord &record) const {
  // The parser computes the hash from the actual bytes. Older rows without
  // a known SHA-256 must take the normal fresh-parse path on launch.
  return preloadedChart_ && record.meta.SHA256.size() == 64 &&
         preloadedChart_->Meta.SHA256 == record.meta.SHA256 &&
         preloadedPath_ == record.meta.BmsPath &&
         preloadedChart_->Meta.BmsPath == record.meta.BmsPath &&
         preloadedRevision_ == libraryRevision_ &&
         preloadedRevision_ == context.chartRepository.GetLibraryRevision();
}

void MusicSelectScene::startPreloadForSelection() {
  if (context.storageMaintenanceActive) return;
  if (!sceneActive_ || context.appInBackground.load(std::memory_order_acquire) ||
      launching_ || recordsExportJob_.inProgress()) {
    return;
  }
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) {
    cancelBrowsingPreload();
    return;
  }
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->solidArchive || selected.chart->unavailable ||
      selected.chart->meta.BmsPath.empty()) {
    cancelBrowsingPreload();
    return;
  }
  const auto &record = *selected.chart;
  bool replaced = false;
  {
    std::lock_guard lock(preloadMutex_);
    if (canReusePreloadLocked(record)) return;
    replaced = preloadedPath_ == record.meta.BmsPath &&
               (preloadedHash_ != record.meta.SHA256 || preloadedRevision_ != libraryRevision_);
    // Cancel before changing the publication key. An old worker must never
    // publish under a new revision even when only the audio files changed.
    if (replaced && preloadWorker_) preloadWorker_->cancel();
    preloadedChart_.reset();
    preloadedPreviewCache_.reset();
    preloadedPath_ = record.meta.BmsPath;
    preloadedHash_ = record.meta.SHA256;
    preloadedRevision_ = libraryRevision_;
  }
  if (replaced) {
    previewController_.reset();
    if (previewAudio_) previewAudio_->switchTo(std::nullopt);
  }
  if (preloadWorker_) preloadWorker_->request(record, false, libraryRevision_);
}

void MusicSelectScene::stopPreloadWorker() {
  if (previewAudio_) previewAudio_->silenceAndWait();
  if (preloadWorker_ != nullptr) {
    preloadWorker_->stop();
  }
  std::lock_guard<std::mutex> lock(preloadMutex_);
  preloadedChart_.reset();
  preloadedPreviewCache_.reset();
  preloadedPath_.clear();
}

void MusicSelectScene::suspendForDecide() {
  resetLogicalInput();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  skinTouchGesture_.cancel();
  if (skinSession_) {
    skinSession_->discardPendingInput();
    skinSession_->suspendAudio();
  }
#endif
  previewController_.reset();
  if (previewAudio_) previewAudio_->silence();
}

void MusicSelectScene::showDecideOverlay(
    const ChartMetaRecord &record, bool autoplay,
    const std::shared_ptr<CoursePlaySession> &course) {
  if (!decideOverlay_) return;
  const auto selections = main_menu_profile::Selections::fromSettings(context.settings);
  const auto table = musicSelectTableContextForLaunch(bars_.readView());
  const auto &player1 = course ? course->requestedPlayOption : selections.playOption;
  StartOptions options{
      .autoPlay = autoplay,
      .gaugeType = course ? course->gaugeType : selections.gaugeType,
      .playOption = player1,
      .doublePlayFlip = record.meta.IsDP &&
          (course ? course->doublePlayFlip : context.settings.skinDoublePlayOption == 1),
      .tableName = table.name,
      .tableLevel = table.level,
      .courseSession = course};
  if (play_options::usesSeparatePlayer2Option(record.meta.IsDP, player1)) {
    options.playOption2 = course ? course->requestedPlayOption2 : std::string(
        replay::beatorajaReplayOptionName(context.settings.skinPlayer2RandomOption)
            .value_or("NORMAL"));
  }
  if (showSelectedDecide(context, decideOverlay_, record.meta, options,
                         [this] { suspendForDecide(); })) return;
  decideOverlay_->setChart(record);
  decideOverlay_->setVisible(true);
}

void MusicSelectScene::hideDecideOverlay() {
  if (decideOverlay_) decideOverlay_->dismiss();
}

void MusicSelectScene::startPreparedChart(std::unique_ptr<bms_parser::Chart> chart,
                                           StartOptions options) {
  launching_ = decideOverlay_ && decideOverlay_->skin();
  startPreparedGameplay(context, decideOverlay_, std::move(chart), std::move(options));
}

bool MusicSelectScene::advanceDecideOverlay() {
  if (!decideOverlay_ || !decideOverlay_->skin()) return false;
  if (modalLayer_) modalLayer_->setSize(rendering::window_width, rendering::window_height);
  if (modalOverlayPortal_) modalOverlayPortal_->setSize(rendering::window_width, rendering::window_height);
  decideOverlay_->setSize(rendering::window_width, rendering::window_height);
  const auto action = decideOverlay_->updateSkin();
  if (action == DecideTimeline::Action::Cancel) cancelDecideLaunch();
  return action != DecideTimeline::Action::Wait;
}

void MusicSelectScene::cancelDecideLaunch() {
  ++launchGeneration_;
  launchCancelled_.store(true, std::memory_order_release);
  pendingLaunch_.reset();
  if (launchThread_.joinable()) {
    launchThread_.request_stop();
    launchThread_.join();
  }
  recordsTask_.cancelAndWait();
  stopPreloadWorker();
  context.jukebox.stop();
  finishRecordsLoading();
  resetLogicalInput();
  onApplicationBackgroundChanged(false);
}

void MusicSelectScene::tryCompletePendingPreloadLaunch() {
  if (!launching_ || !pendingLaunch_.has_value()) {
    return;
  }
  const auto &record = pendingLaunch_->record;
  if (pendingLaunch_->revision != context.chartRepository.GetLibraryRevision()) {
    pendingLaunch_.reset();
    cancelBrowsingPreload();
    resetFailedLaunch(launchGeneration_);
    return;
  }
  const bool loading = preloadWorker_ &&
      preloadWorker_->promoteIfRequested(record, pendingLaunch_->revision);
  play_options::PlayOptionReplayInfo preloadedPlayInfo;
  int preloadedLnMode = 0;
  auto preparedChart =
      takePreloadedChart(record, preloadedPlayInfo, preloadedLnMode);
  if (!preparedChart && loading) return;
  const auto pending = std::move(*pendingLaunch_);
  pendingLaunch_.reset();
  if (!preparedChart) {
    // An asynchronous folder restore may have replaced the selected row.
    // Retry only the original song, otherwise unwind Decide and its audio.
    launching_ = false;
    const auto view = bars_.readView();
    if (view.selectedIndex < view.rowCount() && !selectorInputBlocked() &&
        !context.storageMaintenanceActive && !context.appInBackground.load()) {
      const auto &row = view.rowAt(view.selectedIndex);
      if (row.kind == skin::MusicSelectBarKind::Song && row.chart &&
          !row.chart->unavailable && !row.chart->solidArchive &&
          row.chart->meta.BmsPath == pending.record.meta.BmsPath &&
          row.chart->meta.SHA256 == pending.record.meta.SHA256 &&
          pending.revision == libraryRevision_) {
        launchSelected(pending.autoplay, pending.practice);
        return;
      }
    }
    resetFailedLaunch(launchGeneration_);
    return;
  }
  // Stop the preload worker before gameplay starts so it cannot keep touching
  // the jukebox while GamePlayScene uses it.
  stopPreloadWorker();
  const auto selections =
      main_menu_profile::Selections::fromSettings(context.settings);
  const auto snapshot = bars_.readView();
  const auto tableContext = musicSelectTableContextForLaunch(snapshot);
  context.refreshAudioTimingProfile(true);
  const bool autoKeySound = !context.settings.inputKeysoundEnabled;
  const bool doublePlayFlip = context.settings.skinDoublePlayOption == 1;
  const audio::PlaybackRate playback{
      .percent = context.settings.selectedPlaybackRatePercent,
      .mode = context.settings.selectedPlaybackMode};
  const bool clubMode = context.settings.gameplayClubModeEnabled;
  StartOptions options{
      .startPosition = 0,
      .autoKeySound = autoKeySound,
      .autoPlay = pending.autoplay,
      .gaugeType = selections.gaugeType,
      .gaugeAutoShift = selections.gaugeAutoShift,
      .gaugeAutoShiftLowerBound = selections.gaugeAutoShiftLowerBound,
      .playOption = preloadedPlayInfo.option,
      .playOptionSeed = preloadedPlayInfo.seed,
      .playOption2 = preloadedPlayInfo.option2,
      .playOption2Seed = preloadedPlayInfo.seed2,
      .doublePlayFlip = preparedChart->Meta.IsDP && doublePlayFlip,
      .longNoteMode = preloadedLnMode,
      .assistOption = selections.assistOption,
      .pacemakerTarget = selections.pacemakerTarget,
      .tableName = tableContext.name,
      .tableLevel = tableContext.level,
      .practiceMode = pending.practice,
      .playback = playback,
      .clubMode = clubMode,
      .returnScene = this,
      .ruleset = selections.ruleset};
  startPreparedChart(std::move(preparedChart), std::move(options));
}

std::unique_ptr<bms_parser::Chart> MusicSelectScene::takePreloadedChart(
    const ChartMetaRecord &record,
    play_options::PlayOptionReplayInfo &playInfo, int &lnMode) {
  std::unique_ptr<bms_parser::Chart> cached;
  {
    std::lock_guard<std::mutex> lock(preloadMutex_);
    if (!canReusePreloadLocked(record)) return nullptr;
    cached = std::move(preloadedChart_);
    preloadedPath_.clear();
  }
  const auto selections =
      main_menu_profile::Selections::fromSettings(context.settings);
  if (cached->Meta.IsDP && context.settings.skinDoublePlayOption == 1) {
    applyDoublePlayFlipToChart(*cached);
  }
  if (!play_options::applyPlayOptionModifier(
          *cached, selections.playOption, std::nullopt, 0, playInfo.option,
          playInfo.seed, "music-select")) {
    return nullptr;
  }
  if (play_options::usesSeparatePlayer2Option(cached->Meta.IsDP, selections.playOption)) {
    const auto player2 = replay::beatorajaReplayOptionName(
        context.settings.skinPlayer2RandomOption);
    if (!player2 || !play_options::applyPlayOptionModifier(
                        *cached, std::string(*player2), std::nullopt, 1,
                        playInfo.option2, playInfo.seed2, "music-select")) {
      return nullptr;
    }
  }
  lnMode = normalizeChartLongNoteModeValue(record.meta.LnMode);
  if (lnMode == 0) {
    lnMode = long_note_mode::valueFromId(selections.longNoteMode);
  }
  applyEffectiveLongNoteModeToChart(*cached, lnMode);
  return cached;
}

void MusicSelectScene::startArchiveUnzip(const ChartMetaRecord &record) {
  if (context.storageMaintenanceActive) return;
  if (modalLayer_ == nullptr || selectorInputBlocked()) return;
  if (!archiveUnzipModal_) {
    archiveUnzipModal_ = ArchiveUnzipModal::Create(
        modalLayer_, context.chartRepository,
        {.libraryChanged = [this]() {
           if (sceneActive_ && !failed_) {
             reloadLibrary();
             selectedBarMoved();
           }
         }});
  }
  if (!archiveUnzipModal_) return;
  const bool started = record.unzipAll ? archiveUnzipModal_->startAll()
                                      : archiveUnzipModal_->start(record);
  if (!started) return;
  resetLogicalInput();
  cancelDirectoryLoad();
  stopPreloadWorker();
  previewController_.reset();
  if (previewAudio_) previewAudio_->silence();
}

void MusicSelectScene::resetFailedLaunch(std::uint64_t generation) {
  if (!sceneActive_ || failed_ || generation != launchGeneration_) return;
  launching_ = false;
  hideDecideOverlay();
  // Both rejected worker starts and deferred failures recover on the UI thread.
  if (context.appInBackground.load(std::memory_order_acquire)) return;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinSession_ && !context.storageMaintenanceActive) skinSession_->resumeAudio();
#endif
  if (previewAudio_) previewAudio_->resumeDefaultBgm();
}

void MusicSelectScene::launchSelected(bool autoplay, bool practice) {
  if (context.storageMaintenanceActive) return;
  if (!sceneActive_ || failed_ || selectorInputBlocked() ||
      context.appInBackground.load(std::memory_order_acquire)) return;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  auto selected = snapshot.rowAt(snapshot.selectedIndex);
  const bool randomSelect = musicSelectIsRandomSelectBar(selected);
  if (randomSelect) {
    const auto song = bars_.resolveRandomSelection();
    if (!song) {
      if (snapshot.rowProvider && !snapshot.rowProvider->diagnostic().empty() &&
          !snapshot.directoryBars.empty()) {
        requestDirectoryLoad(snapshot.directoryBars.back());
      }
      return;
    }
    selected = *song;
  }
  if (snapshot.rowProvider && !snapshot.rowProvider->diagnostic().empty() &&
      !selected.chart && !snapshot.directoryBars.empty()) {
    requestDirectoryLoad(snapshot.directoryBars.back());
    return;
  }
  if (selected.kind == skin::MusicSelectBarKind::Grade ||
      selected.kind == skin::MusicSelectBarKind::RandomCourse) {
    launchCourse(selected, autoplay);
    return;
  }
  if (musicSelectIsUnzipAllAction(selected)) {
    if (!autoplay && !practice) startArchiveUnzip({.unzipAll = true});
    return;
  }
  if (!selected.chart) return;
  if (musicSelectIsSolidArchiveAction(selected)) {
    if (!autoplay && !practice) startArchiveUnzip(*selected.chart);
    return;
  }
  const auto record = *selected.chart;
  if (record.unavailable) {
    openDownload();
    return;
  }
  if (record.solidArchive ||
      record.meta.BmsPath.empty()) {
    return;
  }
  // With a Decide skin the sound starts alongside its first frame. Keep the
  // immediate feedback for built-in loading, once even if a preload fails
  // and launchSelected falls back to the launch worker.
  if (!decideOverlay_ || !decideOverlay_->getVisible()) {
    if (systemSound_ &&
        !context.settings.presentation().skin.selectedSkinEntries.contains(6)) {
      systemSound_->playDecide();
    }
  }
  showDecideOverlay(record, autoplay);
  // Stop the select BGM the moment Start is pressed so it does not play over
  // the decide overlay or bleed into gameplay. The preview worker stays
  // silenced until the scene is resumed back to the selector.
  previewController_.reset();
  if (previewAudio_) previewAudio_->silence();
  const auto selections =
      main_menu_profile::Selections::fromSettings(context.settings);
  const auto tableContext = musicSelectTableContextForLaunch(snapshot);
  context.refreshAudioTimingProfile(true);
  const bool autoKeySound = !context.settings.inputKeysoundEnabled;
  const bool doublePlayFlip = context.settings.skinDoublePlayOption == 1;
  const audio::PlaybackRate playback{
      .percent = context.settings.selectedPlaybackRatePercent,
      .mode = context.settings.selectedPlaybackMode};
  const bool clubMode = context.settings.gameplayClubModeEnabled;

  const bool loading = !randomSelect && !launching_ && preloadWorker_ &&
      record.meta.SHA256.size() == 64 &&
      libraryRevision_ == context.chartRepository.GetLibraryRevision() &&
      preloadWorker_->promoteIfRequested(record, libraryRevision_);
  // Reuse the background-preloaded chart (parse + jukebox already done) so
  // Start is near-instant for a chart the user had selected while browsing.
  play_options::PlayOptionReplayInfo preloadedPlayInfo;
  int preloadedLnMode = 0;
  if (auto preparedChart =
          takePreloadedChart(record, preloadedPlayInfo, preloadedLnMode)) {
    // Stop the preload worker before gameplay starts so it cannot keep
    // touching the jukebox while GamePlayScene uses it.
    stopPreloadWorker();
    if (!launching_) {
      launching_ = true;
      StartOptions options{
          .startPosition = 0,
          .autoKeySound = autoKeySound,
          .autoPlay = autoplay,
          .gaugeType = selections.gaugeType,
          .gaugeAutoShift = selections.gaugeAutoShift,
          .gaugeAutoShiftLowerBound = selections.gaugeAutoShiftLowerBound,
          .playOption = preloadedPlayInfo.option,
          .playOptionSeed = preloadedPlayInfo.seed,
          .playOption2 = preloadedPlayInfo.option2,
          .playOption2Seed = preloadedPlayInfo.seed2,
          .doublePlayFlip = preparedChart->Meta.IsDP && doublePlayFlip,
          .longNoteMode = preloadedLnMode,
          .assistOption = selections.assistOption,
          .pacemakerTarget = selections.pacemakerTarget,
          .tableName = tableContext.name,
          .tableLevel = tableContext.level,
          .practiceMode = practice,
          .playback = playback,
          .clubMode = clubMode,
          .returnScene = this,
          .ruleset = selections.ruleset};
      startPreparedChart(std::move(preparedChart), std::move(options));
    }
    return;
  }

  // Start was pressed before the preload finished but the worker is still
  // loading this exact chart: keep it running (don't re-do the parse + jukebox
  // load) and launch from its result when it lands. The decide overlay stays
  // up while the load completes.
  if (loading) {
    launching_ = true;
    pendingLaunch_ = PendingPreloadLaunch{record, autoplay, practice, libraryRevision_};
    return;
  }

  launching_ = true;
  stopPreloadWorker();
  if (launchThread_.joinable()) {
    launchThread_.join();
  }
  launchCancelled_.store(false, std::memory_order_release);
  const auto generation = ++launchGeneration_;
  const auto player2PlayOption = replay::beatorajaReplayOptionName(
      context.settings.skinPlayer2RandomOption);
  try {
    launchThread_ = std::jthread(
      [this, record, selections, autoKeySound, doublePlayFlip, playback,
       clubMode, practice, autoplay, tableContext, generation,
       player2PlayOption]() mutable {
        auto resetLaunching = [this, generation]() {
          postDeferred([this, generation]() {
            resetFailedLaunch(generation);
            return true;
          });
        };
        try {
          auto &cancelled = launchCancelled_;
          auto chart = play_options::parseChart(record.meta, cancelled,
                                                "music-select start");
          if (!chart || cancelled) {
            resetLaunching();
            return;
          }
          play_options::PlayOptionReplayInfo playInfo;
          if (doublePlayFlip) {
            applyDoublePlayFlipToChart(*chart);
          }
          if (!play_options::applyPlayOptionModifier(
                  *chart, selections.playOption, std::nullopt, 0,
                  playInfo.option, playInfo.seed, "music-select")) {
            resetLaunching();
            return;
          }
          if (play_options::usesSeparatePlayer2Option(chart->Meta.IsDP, selections.playOption)) {
            if (!player2PlayOption ||
                !play_options::applyPlayOptionModifier(
                    *chart, std::string(*player2PlayOption), std::nullopt, 1,
                    playInfo.option2, playInfo.seed2, "music-select")) {
              resetLaunching();
              return;
            }
          }
          int lnMode = normalizeChartLongNoteModeValue(record.meta.LnMode);
          if (lnMode == 0) {
            lnMode = long_note_mode::valueFromId(selections.longNoteMode);
          }
          applyEffectiveLongNoteModeToChart(*chart, lnMode);
          // The jukebox load (archive extraction + audio/BGA decode) is the
          // chart-dependent cost and can take seconds for a heavy chart. Run it
          // off the UI thread like the parse; the selector's only jukebox use
          // during launching_ is this load (preview uses its own audio
          // service), so it cannot race the UI thread.
          context.jukebox.stop();
          const auto loaded = context.jukebox.loadChart(*chart, true, cancelled);
          if (!loaded.success || cancelled) {
            resetLaunching();
            return;
          }
          postDeferred(
              [this,
               preparedChart =
                   std::make_shared<std::unique_ptr<bms_parser::Chart>>(
                       std::move(chart)),
               playInfo = std::move(playInfo), lnMode, selections, autoKeySound,
               doublePlayFlip, playback, clubMode, practice, autoplay,
               tableContext, generation]() mutable {
                if (!launching_ || !sceneActive_ || failed_ ||
                    generation != launchGeneration_ ||
                    launchCancelled_.load(std::memory_order_acquire)) {
                  return true;
                }
                StartOptions options{
                    .startPosition = 0,
                    .autoKeySound = autoKeySound,
                    .autoPlay = autoplay,
                    .gaugeType = selections.gaugeType,
                    .gaugeAutoShift = selections.gaugeAutoShift,
                    .gaugeAutoShiftLowerBound =
                        selections.gaugeAutoShiftLowerBound,
                    .playOption = playInfo.option,
                    .playOptionSeed = playInfo.seed,
                    .playOption2 = playInfo.option2,
                    .playOption2Seed = playInfo.seed2,
                    .doublePlayFlip = (*preparedChart)->Meta.IsDP && doublePlayFlip,
                    .longNoteMode = lnMode,
                    .assistOption = selections.assistOption,
                    .pacemakerTarget = selections.pacemakerTarget,
                    .tableName = tableContext.name,
                    .tableLevel = tableContext.level,
                    .practiceMode = practice,
                    .playback = playback,
                    .clubMode = clubMode,
                    .returnScene = this,
                    .ruleset = selections.ruleset};
                startPreparedChart(std::move(*preparedChart), std::move(options));
                return true;
              });
        } catch (const std::exception &error) {
          SDL_Log("Chart preparation failed: %s", error.what());
          resetLaunching();
        } catch (...) {
          resetLaunching();
        }
      });
  } catch (...) {
    SDL_Log("Could not start chart preparation worker.");
    resetFailedLaunch(generation);
  }
}

void MusicSelectScene::launchCourse(const MusicSelectBar &bar,
                                    bool autoplay) {
  if (context.storageMaintenanceActive) return;
  if (!sceneActive_ || failed_ ||
      context.appInBackground.load(std::memory_order_acquire)) return;
  if (launching_ || bar.courseCharts.empty() || !bar.presentation.exists) {
    return;
  }
  context.refreshAudioTimingProfile(true);
  auto session = buildCourseGameplaySession(
      {.courseId = bar.courseId,
       .courseKey = bar.courseKey,
       .courseName = bar.title,
       .courseGroupName = bar.courseGroupName,
       .constraintJson = bar.courseConstraintJson,
       .records = bar.courseCharts,
       .selections =
           main_menu_profile::Selections::fromSettings(context.settings),
       .player2PlayOption = std::string(
           replay::beatorajaReplayOptionName(
               context.settings.skinPlayer2RandomOption)
               .value_or("NORMAL")),
       .doublePlayFlip = context.settings.skinDoublePlayOption == 1,
       .inputKeysoundEnabled = context.settings.inputKeysoundEnabled});
  session->autoPlay = autoplay;
  session->directoryAutoplay = bar.kind == skin::MusicSelectBarKind::Folder;
  launchCourseStage(std::move(session), bar.courseCharts.front(), false);
}

bool resumeDirectoryDecide(ApplicationContext &context, Scene *selector,
                           std::shared_ptr<CoursePlaySession> session, bool reminderSkipped) {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (!context.settings.presentation().skin.selectedSkinEntries.contains(6) ||
      !context.sceneManager->hasBackgroundScene(selector)) return false;
  auto *music = dynamic_cast<MusicSelectScene *>(selector);
  if (!music) return false;
  // Copy the next song before retiring the outgoing play/result scene.
  ChartMetaRecord record{.meta = *session->currentMeta()};
  context.sceneManager->changeScene(music);
  if (context.sceneManager->currentScene == music) {
    music->launchCourseStage(std::move(session), record, reminderSkipped);
  }
  return true;
#else
  return false;
#endif
}

void MusicSelectScene::launchCourseStage(std::shared_ptr<CoursePlaySession> session,
                                         const ChartMetaRecord &record, bool reminderSkipped) {
  if (!sceneActive_ || failed_ || launching_) return;
  const bool autoplay = session->autoPlay;
  const auto *firstMeta = session->currentMeta();
  if (firstMeta == nullptr || firstMeta->BmsPath.empty()) return;

  launching_ = true;
  showDecideOverlay(record, autoplay, session);
  previewController_.reset();
  if (previewAudio_) previewAudio_->silence();
  const auto tableContext = musicSelectTableContextForLaunch(bars_.readView());
  const bool clubMode = context.settings.gameplayClubModeEnabled;
  stopPreloadWorker();
  if (launchThread_.joinable()) {
    launchThread_.join();
  }
  launchCancelled_.store(false, std::memory_order_release);
  const auto generation = ++launchGeneration_;
  try {
    launchThread_ = std::jthread(
      [this, session = std::move(session), tableContext, clubMode, autoplay,
       reminderSkipped, generation]() mutable {
        auto resetLaunching = [this, generation]() {
          postDeferred([this, generation]() {
            resetFailedLaunch(generation);
            return true;
          });
        };
        try {
          auto &cancelled = launchCancelled_;
          auto chart = play_options::parseChart(session->currentMeta()->BmsPath,
                                                cancelled, "music-select course");
          if (!chart || cancelled ||
              !play_options::matchesSelectedChart(session->currentMeta()->SHA256, *chart)) {
            resetLaunching();
            return;
          }
          applyCourseConstraintsToChart(*chart, session->constraints);
          const auto playInfo = play_options::applySelectedPlayOptions(
              *chart, session->requestedPlayOption, session->requestedPlayOption2,
              session->doublePlayFlip);
          applyEffectiveLongNoteModeToChart(*chart, session->longNoteMode);
          session->playOption = playInfo.option;
          session->playOptionSeed = playInfo.seed;
          session->playOption2 = playInfo.option2;
          session->playOption2Seed = playInfo.seed2;

          context.jukebox.stop();
          const auto loaded = context.jukebox.loadChart(*chart, true, cancelled);
          if (!loaded.success || cancelled) {
            resetLaunching();
            return;
          }
          postDeferred(
              [this, session = std::move(session),
               preparedChart =
                   std::make_shared<std::unique_ptr<bms_parser::Chart>>(
                       std::move(chart)),
               playInfo, tableContext, clubMode, autoplay, reminderSkipped, generation]() mutable {
                if (!launching_ || !sceneActive_ || failed_ ||
                    generation != launchGeneration_ ||
                    launchCancelled_.load(std::memory_order_acquire)) {
                  return true;
                }
                StartOptions options{
                    .startPosition = 0,
                    .autoKeySound = session->autoKeySound,
                    .autoPlay = autoplay,
                    .gaugeType = session->gaugeType,
                    .gaugeProfile = session->gaugeProfile,
                    .gaugeAutoShift = session->gaugeAutoShift,
                    .gaugeAutoShiftLowerBound = session->gaugeAutoShiftLowerBound,
                    .playOption = playInfo.option,
                    .playOptionSeed = playInfo.seed,
                    .playOption2 = playInfo.option2,
                    .playOption2Seed = playInfo.seed2,
                    .doublePlayFlip = (*preparedChart)->Meta.IsDP && session->doublePlayFlip,
                    .longNoteMode = session->longNoteMode,
                    .assistOption = session->assistOption,
                    .tableName = tableContext.name,
                    .tableLevel = tableContext.level,
                    .courseSession = session,
                    .courseConstraints = session->constraints,
                    .ownsChart = true,
                    .playback = course_rules::kRequiredPlaybackRate,
                    .clubMode = clubMode,
                    .returnScene = this,
                    .ruleset = session->ruleset,
                    .requiredRulesetDescriptor = session->rulesetDescriptor,
                    .guidedAccessReminderSkipped = reminderSkipped,
                };
                startPreparedChart(std::move(*preparedChart), std::move(options));
                return true;
              });
        } catch (const std::exception &error) {
          SDL_Log("Chart preparation failed: %s", error.what());
          resetLaunching();
        } catch (...) {
          resetLaunching();
        }
      });
  } catch (...) {
    SDL_Log("Could not start course preparation worker.");
    resetFailedLaunch(generation);
  }
}

void MusicSelectScene::launchSelectedDirectoryAutoplay() {
  if (context.storageMaintenanceActive) return;
  if (!sceneActive_ || failed_ || launching_ ||
      context.appInBackground.load(std::memory_order_acquire)) return;
  auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto directory = snapshot.rowAt(snapshot.selectedIndex);
  if (musicSelectIsSolidArchiveDirectory(directory)) return;
  if ((directory.kind == skin::MusicSelectBarKind::Folder ||
       directory.kind == skin::MusicSelectBarKind::SearchWord) &&
      !directory.childrenLoaded) {
    requestDirectoryLoad(directory, true);
    return;
  }
  if (!directory.childrenLoaded && !loadDirectoryChildren(directory)) return;
  launchDirectoryAutoplay(directory);
}

void MusicSelectScene::launchDirectoryAutoplay(const MusicSelectBar &directory) {
  if (context.storageMaintenanceActive) return;
  MusicSelectBar playlist;
  playlist.kind = skin::MusicSelectBarKind::Folder;
  playlist.title = directory.title;
  for (const auto &child : bars_.childrenOf(directory.id)) {
    if (child.kind == skin::MusicSelectBarKind::Song && child.chart &&
        !child.chart->meta.BmsPath.empty()) {
      playlist.courseCharts.push_back(*child.chart);
    }
  }
  playlist.presentation.exists = !playlist.courseCharts.empty();
  launchCourse(playlist, true);
}

void MusicSelectScene::launchCourseReplay(
    const MusicSelectBar &course, int slot,
    const MusicSelectBarManagerReadView &snapshot) {
  if (context.storageMaintenanceActive) return;
  if (!sceneActive_ || failed_ || launching_ ||
      context.appInBackground.load(std::memory_order_acquire)) return;
  const int lnMode =
      long_note_mode::valueFromId(context.settings.selectedLnMode);
  const auto paths = musicSelectCourseReplaySlotPaths(course, lnMode);
  if (!paths) return;
  const auto &slotPath = (*paths)[static_cast<std::size_t>(slot)];
  std::error_code existsError;
  if (!std::filesystem::exists(
          context.replayRepository.GetResolvedProfileRoot() /
              slotPath.relativePath,
          existsError)) {
    return;
  }

  const auto inventory =
      context.replayRepository.FindModernReplayFileReference(slotPath);
  if (inventory.status != ModernReplayFileInventoryStatus::Loaded) {
    SDL_Log("Unable to read course replay slot inventory: %s",
            inventory.diagnostic.c_str());
    return;
  }
  const auto resultId =
      musicSelectCourseReplayResultId(inventory.entries, slotPath);
  if (!resultId) return;
  auto stored = context.replayRepository.LoadModernCourseResult(*resultId);
  if (stored.status != ModernCourseResultReadStatus::Loaded ||
      !stored.record) {
    SDL_Log("Unable to read course replay slot result: %s",
            stored.diagnostic.c_str());
    return;
  }

  recordsCourse_ = course;
  ChartMetaRecord record;
  record.courseStart = true;
  launchCourseReplay(record, *stored.record);
}

void MusicSelectScene::launchSelectedReplay(int slot) {
  if (context.storageMaintenanceActive) return;
  if (!sceneActive_ || failed_ || launching_ ||
      context.appInBackground.load(std::memory_order_acquire)) return;
  if (launching_ || slot < 0 || slot >= 4) return;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind == skin::MusicSelectBarKind::Grade) {
    launchCourseReplay(selected, slot, snapshot);
    return;
  }
  if (!selected.chart) return;
  const auto record = *selected.chart;
  const int lnMode =
      long_note_mode::valueFromId(context.settings.selectedLnMode);
  const auto paths = musicSelectChartReplaySlotPaths(record, lnMode);
  if (!paths) return;
  const auto &slotPath = (*paths)[static_cast<std::size_t>(slot)];
  std::error_code existsError;
  if (!std::filesystem::exists(
          context.replayRepository.GetResolvedProfileRoot() /
              slotPath.relativePath,
          existsError)) {
    return;
  }

  const auto inventory =
      context.replayRepository.FindModernReplayFileReference(slotPath);
  if (inventory.status != ModernReplayFileInventoryStatus::Loaded) {
    SDL_Log("Unable to read replay slot inventory: %s",
            inventory.diagnostic.c_str());
    return;
  }
  const auto resultId =
      musicSelectChartReplayResultId(inventory.entries, slotPath);
  if (!resultId) return;
  auto stored = context.replayRepository.LoadModernChartResult(*resultId);
  if (stored.status != ModernChartResultReadStatus::Loaded || !stored.record) {
    SDL_Log("Unable to read replay slot result: %s", stored.diagnostic.c_str());
    return;
  }

  launchChartReplay(record, *stored.record);
}

void MusicSelectScene::changeSelectedFavorite(bool song, int direction) {
  if (!chartSession_) return;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->solidArchive || selected.chart->meta.BmsPath.empty()) return;

  const MusicSelectFavoriteBits bits =
      song ? MusicSelectFavoriteBits{.favorite = 1, .invisible = 4}
           : MusicSelectFavoriteBits{.favorite = 2, .invisible = 8};
  const auto state = musicSelectNextFavoriteState(
      selected.chart->songReviewFavorite, bits, direction);
  if (!song) {
    const int flags = musicSelectApplyFavoriteState(
        selected.chart->songReviewFavorite, bits, state);
    const bool favorite = (flags & bits.favorite) != 0;
    if (!chartSession_->SetFavorite(selected.chart->meta, favorite) ||
        !chartSession_->SetSongReviewFavorite(selected.chart->meta.SHA256,
                                              flags)) {
      SDL_Log("Unable to update selected chart favorite state");
    }
    return;
  }

  for (const auto &[hash, current] :
       MusicSelectRepositoryProjection::loadSongReviewFlags(
           *chartSession_, selected.chart->meta)) {
    const int flags = musicSelectApplyFavoriteState(current, bits, state);
    if (!chartSession_->SetSongReviewFavorite(hash, flags)) {
      SDL_Log("Unable to update song favorite state");
    }
  }
}

void MusicSelectScene::consumeActions() {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (!skinSession_) return;
  bool audioSettingsChanged = false;
  const auto commitAudioSettings = [&] {
    if (!audioSettingsChanged) return;
    publishPreviewGains();
    (void)context.audioDeviceManager.applyMixer(context.settings.audioVideo.audio);
    if (!context.saveSettings()) {
      SDL_Log("Failed to save music-select skin audio settings");
    }
    audioSettingsChanged = false;
  };
  for (const auto &action : skinSession_->takePublishedActions()) {
    if (!sceneActive_ || failed_ ||
        context.appInBackground.load(std::memory_order_acquire)) return;
    if (launching_) break;
    if (readmeModal_ && readmeModal_->isVisible()) break;
    if (archiveUnzipModal_ && archiveUnzipModal_->isVisible()) break;
    if (recordsExportJob_.inProgress() || recordsTask_.active() ||
        (recordsModal_ && recordsModal_->isVisible())) break;
    switch (action.kind) {
    case skin::MusicSelectSkinActionKind::Event:
      commitAudioSettings();
      executeEvent(action);
      break;
    case skin::MusicSelectSkinActionKind::FloatWriter: {
      const auto id = numericSelector(action.selector);
      const auto name = selectorName(action.selector);
      if ((id && *id == 1) || name == "musicselect_position") {
        bars_.setSelectedPosition(static_cast<float>(action.floatValue));
        selectedBarMoved();
      } else if (((id && *id == 8) || name == "ranking_position") &&
                 action.floatValue >= 0.0 && action.floatValue < 1.0) {
        rankingOffset_ = static_cast<int>(
            std::max(1, ranking_.totalPlayers) * action.floatValue);
        ranking_.offset = rankingOffset_;
      } else if ((id && *id == 17) || name == "mastervolume") {
        audioSettingsChanged =
            audioSettingsChanged ||
            context.settings.audioVideo.audio.masterVolume !=
                action.floatValue;
        context.settings.audioVideo.audio.masterVolume = action.floatValue;
      } else if ((id && *id == 18) || name == "keyvolume") {
        audioSettingsChanged =
            audioSettingsChanged ||
            context.settings.audioVideo.audio.keysoundVolume !=
                action.floatValue;
        context.settings.audioVideo.audio.keysoundVolume = action.floatValue;
      } else if ((id && *id == 19) || name == "bgmvolume") {
        audioSettingsChanged =
            audioSettingsChanged ||
            context.settings.audioVideo.audio.bgmVolume != action.floatValue;
        context.settings.audioVideo.audio.bgmVolume = action.floatValue;
      }
      break;
    }
    case skin::MusicSelectSkinActionKind::StringWriter: {
      const auto id = numericSelector(action.selector);
      if ((id && *id == 30) || selectorName(action.selector) == "searchword") {
        search(action.stringValue);
      }
      break;
    }
    }
  }
  if (!sceneActive_ || failed_ ||
      context.appInBackground.load(std::memory_order_acquire)) return;
  commitAudioSettings();
#endif
}

bool MusicSelectScene::selectorInputBlocked() const {
  return launching_ || (revealContextMenu_ && revealContextMenu_->isOpen()) ||
         (archiveUnzipModal_ && archiveUnzipModal_->isVisible()) ||
         (findBmsModal_ && findBmsModal_->isVisible()) ||
         (tasksDialog_ && tasksDialog_->isVisible()) ||
         (readmeModal_ && readmeModal_->isVisible()) ||
         (recordsModal_ != nullptr && recordsModal_->isVisible()) ||
         (rankingsModal_ && rankingsModal_->isOpen()) ||
         (tasksModal_ != nullptr && tasksModal_->getVisible()) ||
         (playOptionsModal_ != nullptr && playOptionsModal_->root() != nullptr &&
          playOptionsModal_->root()->getVisible()) ||
         (searchOverlay_ != nullptr && searchOverlay_->getVisible())
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
         || (skinTextInput_ != nullptr && skinTextInput_->getSelected())
#endif
      ;
}

void MusicSelectScene::resetLogicalInput() {
  if (inputBindingAdapter_) inputBindingAdapter_->reset();
  inputProcessor_ = MusicSelectInputProcessor({
      .layout = musicSelectKeyLayoutForConfig(
          context.settings.skinMusicSelectInput),
      .scrollDurationLowMillis =
          context.settings.skinMusicSelectScrollDurationLow,
      .scrollDurationHighMillis =
          context.settings.skinMusicSelectScrollDurationHigh,
      .analogTicksPerScroll =
          context.settings.skinMusicSelectAnalogTicksPerScroll});
}

void MusicSelectScene::consumeLogicalInput() {
  if (!inputBindingAdapter_) return;
  if (selectorInputBlocked() || (toolbar_ && toolbar_->hasControlFocus())) {
    resetLogicalInput();
    return;
  }
  auto &logicalInput = inputBindingAdapter_->state();
  const auto snapshot = bars_.readView();
  logicalInput.currentBar = MusicSelectInputBarKind::Other;
  if (snapshot.selectedIndex < snapshot.rowCount()) {
    const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
    logicalInput.currentBar =
        skin::musicSelectIsDirectoryBarKind(selected.kind)
            ? MusicSelectInputBarKind::Directory
            : skin::musicSelectIsSelectableBarKind(selected.kind)
                  ? MusicSelectInputBarKind::Selectable
                  : MusicSelectInputBarKind::Other;
  }
  logicalInput.selectedReplay = selectedReplay_;
  for (const auto &action :
       inputProcessor_.process(logicalInput, unixMillis())) {
    applyInputAction(action);
    if (selectorInputBlocked() || !inputBindingAdapter_) {
      resetLogicalInput();
      break;
    }
  }
  if (inputBindingAdapter_) inputBindingAdapter_->clearFrameEdges();
}

void MusicSelectScene::startInputListening() {
  if (inputSubscription_ != 0 || inputDeviceSubscription_ != 0) return;
  const auto layout =
      musicSelectKeyLayoutForConfig(context.settings.skinMusicSelectInput);
  inputProcessor_.setLayout(layout);
  inputBindingAdapter_ = std::make_unique<MusicSelectInputBindingAdapter>(
      context.inputProfile, layout);
  inputSubscription_ = context.inputDeviceRegistry.subscribeInput(
      [this](const input::PhysicalInputEvent &event) {
        if (selectorInputBlocked() || (toolbar_ && toolbar_->hasControlFocus())) {
          resetLogicalInput();
          return;
        }
        if (inputBindingAdapter_) inputBindingAdapter_->consume(event);
      });
  inputDeviceSubscription_ = context.inputDeviceRegistry.subscribeDevices(
      [this](const input::InputDeviceSnapshot &device) {
        if (!device.connected && inputBindingAdapter_) {
          inputBindingAdapter_->disconnectDevice(device.stableId);
        }
      });
}

void MusicSelectScene::stopInputListening() {
  if (inputSubscription_ != 0) {
    context.inputDeviceRegistry.unsubscribe(inputSubscription_);
    inputSubscription_ = 0;
  }
  if (inputDeviceSubscription_ != 0) {
    context.inputDeviceRegistry.unsubscribe(inputDeviceSubscription_);
    inputDeviceSubscription_ = 0;
  }
  if (inputBindingAdapter_) inputBindingAdapter_->reset();
  inputBindingAdapter_.reset();
}

void MusicSelectScene::applyInputAction(
    const MusicSelectInputAction &action) {
  bool saveSettings = false;
  switch (action.kind) {
  case MusicSelectInputActionKind::Event:
    executeEvent({.kind = skin::MusicSelectSkinActionKind::Event,
                  .selector = {.value = action.value},
                  .arguments = {action.argument1, action.argument2}},
                 MusicSelectEventSource::Shortcut);
    break;
  case MusicSelectInputActionKind::SetPanel:
    setPanelState(action.value);
    break;
  case MusicSelectInputActionKind::MoveNext:
    bars_.move(true, action.value, action.deadlineMillis);
    selectedBarMoved();
    break;
  case MusicSelectInputActionKind::ScratchSound:
    if (systemSound_) systemSound_->playScratch();
    break;
  case MusicSelectInputActionKind::MovePrevious:
    bars_.move(false, action.value, action.deadlineMillis);
    selectedBarMoved();
    break;
  case MusicSelectInputActionKind::Play:
    launchSelected();
    break;
  case MusicSelectInputActionKind::Practice:
    launchSelected(false, true);
    break;
  case MusicSelectInputActionKind::Autoplay:
    launchSelected(true, false);
    break;
  case MusicSelectInputActionKind::AutoplayFolder:
    launchSelectedDirectoryAutoplay();
    break;
  case MusicSelectInputActionKind::Replay:
    launchSelectedReplay(action.value);
    break;
  case MusicSelectInputActionKind::OpenFolder:
    if (const auto snapshot = bars_.readView();
        snapshot.selectedIndex < snapshot.rowCount()) {
      (void)openDirectory(snapshot.rowAt(snapshot.selectedIndex));
    }
    syncResolvedFilters();
    selectedBarMoved();
    break;
  case MusicSelectInputActionKind::CloseFolder:
    closeDirectory();
    break;
  case MusicSelectInputActionKind::CommandNextReplay: {
    const auto snapshot = bars_.readView();
    if (snapshot.selectedIndex < snapshot.rowCount()) {
      selectedReplay_ = musicSelectNextExistingReplay(
          &snapshot.rowAt(snapshot.selectedIndex), selectedReplay_);
    }
    break;
  }
  case MusicSelectInputActionKind::CommandSameFolder:
    openSameFolder();
    break;
  case MusicSelectInputActionKind::CopyMd5:
    copySelectedHash(false);
    break;
  case MusicSelectInputActionKind::CopySha256:
    copySelectedHash(true);
    break;
  case MusicSelectInputActionKind::SearchPrompt:
    showSearchPrompt();
    break;
  case MusicSelectInputActionKind::SelectedBarMoved:
    selectedBarMoved();
    break;
  case MusicSelectInputActionKind::ExitApplication:
    context.quitFlag.store(true);
    break;
  case MusicSelectInputActionKind::OpenSettings:
    openSettings();
    break;
  default:
    if ((action.kind == MusicSelectInputActionKind::ToggleBpmGuide ||
         action.kind == MusicSelectInputActionKind::ToggleMarkProcessedNote) &&
        selectedCourseOptions(bars_.readView())) break;
    saveSettings = MusicSelectEventController::toggle(context.settings, action.kind);
    break;
  }
  if (saveSettings && !context.saveSettings()) {
    SDL_Log("Unable to save music-select input option change");
  }
}

void MusicSelectScene::executeEvent(
    const skin::MusicSelectSkinAction &action, MusicSelectEventSource source) {
  const auto id = numericSelector(action.selector);
  const auto name = selectorName(action.selector);
  const auto snapshot = bars_.readView();
  const MusicSelectBar *selected =
      snapshot.selectedIndex < snapshot.rowCount()
          ? &snapshot.rowAt(snapshot.selectedIndex)
          : nullptr;
  const auto course = selectedCourseOptions(snapshot);
  MusicSelectEventContext eventContext{
      .settings = context.settings,
      .source = source,
      .sortIndex = sortIndex_,
      .hasSelectedPlayConfig = selected != nullptr,
      .selectedSongHasPath =
          selected != nullptr &&
          selected->kind == skin::MusicSelectBarKind::Song &&
          selected->chart.has_value() && !selected->chart->solidArchive &&
          !selected->chart->meta.BmsPath.empty(),
      .rivalCount = 0,
      .currentRivalIndex = currentRivalIndex_,
      .course = course ? &*course : nullptr,
  };
  const int argument1 = action.arguments.empty() ? 0 : action.arguments[0];
  const int argument2 =
      action.arguments.size() < 2 ? 0 : action.arguments[1];
  auto outcome = MusicSelectEventController::execute(
      eventContext, id.value_or(-1), name, argument1, argument2);
  sortIndex_ = eventContext.sortIndex;
  currentRivalIndex_ = eventContext.currentRivalIndex;
  if (!outcome.failure.empty()) {
    enterError({skin::SkinDiagnostic{
        .code = "skin.music_select.event_failed",
        .message = std::move(outcome.failure)}});
    return;
  }
  if (outcome.settingsChanged && !context.saveSettings()) {
    enterError({skin::SkinDiagnostic{
        .code = "skin.music_select.settings_save_failed",
        .message = "The music-select event changed configuration, but the "
                   "profile settings could not be saved."}});
    return;
  }
  for (const auto &effect : outcome.effects) {
    switch (effect.kind) {
    case MusicSelectEventEffectKind::RefreshBars:
      reloadLibrary();
      selectedBarMoved();
      break;
    case MusicSelectEventEffectKind::OptionChangeSound:
      if (systemSound_) systemSound_->playOptionChange();
      break;
    case MusicSelectEventEffectKind::OpenSettings:
      openSettings();
      return;
    case MusicSelectEventEffectKind::Play:
      launchSelected();
      return;
    case MusicSelectEventEffectKind::Autoplay:
      launchSelected(true, false);
      return;
    case MusicSelectEventEffectKind::Practice:
      launchSelected(false, true);
      return;
    case MusicSelectEventEffectKind::Replay:
      selectedReplay_ = effect.value;
      launchSelectedReplay(effect.value);
      return;
    case MusicSelectEventEffectKind::OpenDocument:
      openSelectedReadme();
      break;
    case MusicSelectEventEffectKind::OpenExplorer:
      if (selected != nullptr && platform_open::desktopOpenSupported()) {
        MusicSelectExplorerLookups lookups;
        lookups.originalMd5Paths = [this](
                                            std::span<const std::string> md5s) {
          std::vector<std::filesystem::path> paths;
          if (!chartSession_) return paths;
          for (auto hash = md5s.rbegin(); hash != md5s.rend(); ++hash) {
            for (const auto &meta :
                 chartSession_->SelectChartMetaByHash({}, *hash)) {
              paths.push_back(meta.BmsPath);
            }
          }
          return paths;
        };
        lookups.textPaths = [this](std::string_view text) {
          std::vector<std::filesystem::path> paths;
          if (!chartSession_) return paths;
          ChartMetaQuery query;
          query.keyword = std::string(text);
          std::vector<ChartMetaRecord> records;
          chartSession_->QueryChartMeta(query, records);
          paths.reserve(records.size());
          for (const auto &record : records) {
            paths.push_back(record.meta.BmsPath);
          }
          return paths;
        };
        const auto isArchiveFile = [](const std::filesystem::path &path) {
          std::error_code error;
          return archive_file::hasSupportedArchiveExtension(path) &&
                 std::filesystem::is_regular_file(path, error) && !error;
        };
        if (const auto path = musicSelectExplorerPath(
                *selected, lookups, archive_file::splitVirtualPath,
                isArchiveFile)) {
          std::string error;
          if (!platform_open::openPath(*path, error)) {
            SDL_Log("Failed to open selector path %s: %s",
                    path->string().c_str(), error.c_str());
          }
        }
      }
      break;
    case MusicSelectEventEffectKind::OpenDownloadSite:
      // Retained skin event IDs must not reopen unreviewed external sources.
      break;
    case MusicSelectEventEffectKind::OpenIr:
      if (selected != nullptr && irExternalUrlService_) {
        ir::IrExternalUrlRequest request;
        request.profile.profileId = context.profileManager.activeProfile().id;
        request.profile.providers.insert(context.settings.irProviders.begin(),
                                         context.settings.irProviders.end());
        if (selected->kind == skin::MusicSelectBarKind::Song &&
            selected->chart) {
          const auto &meta = selected->chart->meta;
          request.target = ir::IrExternalUrlTarget::Chart;
          request.chart = {.keyMode = meta.KeyMode,
                           .isDoublePlay = meta.IsDP,
                           .chartSha256 = meta.SHA256};
        } else if (selected->kind == skin::MusicSelectBarKind::Grade) {
          request.target = ir::IrExternalUrlTarget::Course;
        }
        irExternalUrlGeneration_ =
            irExternalUrlService_->open(std::move(request));
      }
      break;
    case MusicSelectEventEffectKind::UpdateFolder: {
      const auto tableId = selected != nullptr
                               ? musicSelectDifficultyTableUpdateId(*selected)
                               : std::nullopt;
      if (tableId && context.chartLibraryTasks) {
        context.chartLibraryTasks->enqueue({
            .kind = chart_library_tasks::TaskKind::UpdateDifficultyTable,
            .title = i18n::message("music_select.update_difficulty_table.label"),
            .tableId = *tableId,
        });
        break;
      }
      const auto path = selected != nullptr
                            ? musicSelectRefreshPath(
                                  *selected, archive_file::splitVirtualPath)
                            : std::nullopt;
      if (path && context.chartLibraryTasks) {
        context.chartLibraryTasks->enqueue({
            .kind = chart_library_tasks::TaskKind::RefreshPath,
            .title = i18n::message("music_select.update_folder.label"),
            .refreshPath = *path,
        });
      }
      break;
    }
    case MusicSelectEventEffectKind::ChangeFavoriteSong:
      changeSelectedFavorite(true, effect.value);
      break;
    case MusicSelectEventEffectKind::ChangeFavoriteChart:
      changeSelectedFavorite(false, effect.value);
      break;
    case MusicSelectEventEffectKind::ApplyBgaEnabled:
      context.jukebox.setVisualsEnabled(effect.value != 0);
      break;
    default:
      break;
    }
  }
}

void MusicSelectScene::refreshRepositoryRevisions() {
  if (archiveUnzipModal_ && archiveUnzipModal_->inProgress()) return;
  const auto rankingRevision =
      context.irRankingEvidenceRevision.load(std::memory_order_acquire);
  const bool rankingChanged = rankingRevision != irRankingEvidenceRevision_;
  if (rankingChanged) {
    irRankingEvidenceRevision_ = rankingRevision;
    rankingCache_.clear();
  }
  if (context.chartRepository.GetLibraryRevision() != libraryRevision_ ||
      context.scoreRepository.GetRevision() != scoreRevision_ ||
      kombo::today() != assignmentDayId_) {
    reloadLibrary();
    selectedBarMoved();
  } else if (rankingChanged && rankingRequest_) {
    // Reopen only ranking data. The service reuses unaffected chart caches;
    // updateRanking defers this while the native modal owns the request.
    rankingLoadAtMicros_ = elapsedMicros() - 1;
  }
}

void MusicSelectScene::update(float) {
  if (!sceneActive_) return;
  refreshTaskNotifications();
  context.refreshAudioTimingProfile();
  if (!context.pendingKomboNotificationProfile.empty() &&
      toolbarControlAvailable(MusicSelectToolbarControl::Kombo)) {
    const auto profile = std::exchange(context.pendingKomboNotificationProfile, {});
    if (profile == context.profileManager.activeProfile().id) {
      defer([this, profile] {
        if (profile == context.profileManager.activeProfile().id) openKombo();
        // Kombo retains this selector. Remove the tap before it resumes.
        return true;
      }, 0, true);
      return;
    }
  }
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  // Rebuilding the selector can start Lua audio or switch scenes. Defer it
  // until the active launch has handed off or returned to selection.
  if (!launching_ && presentationSkinRefreshPending &&
      (!context.gameplaySkinLifecycle || context.gameplaySkinLifecycle->presentationReady())) {
    presentationSkinRefreshPending = false;
    if (reactivateSkinOnResume_) {
      onResume();
      return;
    }
    if (!reactivateSkinAfterSettings()) return;
  }
#endif
  if (failed_ || !sceneActive_ || context.appInBackground.load()) return;
  if (advanceDecideOverlay()) return;
  if (auto completion = recordsTask_.takeCompletion()) {
    finishRecordsLoading();
    completion();
    if (!sceneActive_ || launching_) return;
    // A cancelled Records worker may complete without publishing a chart.
    hideDecideOverlay();
    // Records preparation drains and suppresses previews even when no scene
    // transition follows. Restore them only after the completion has decided
    // whether this selector still owns the foreground.
    onApplicationBackgroundChanged(false);
  }
  tryCompletePendingPreloadLaunch();
  if (!sceneActive_ || (decideOverlay_ && decideOverlay_->skin())) return;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  updateSelectedChartAnalysis();
#endif
  if (irExternalUrlGeneration_ != 0 && irExternalUrlService_) {
    const auto snapshot = irExternalUrlService_->snapshot();
    if (snapshot.generation == irExternalUrlGeneration_ &&
        snapshot.finished) {
      irExternalUrlService_->close(irExternalUrlGeneration_);
      irExternalUrlGeneration_ = 0;
      if (snapshot.url) {
        std::string error;
        if (!platform_open::openExternalUrl(*snapshot.url, error)) {
          SDL_Log("Failed to open selector IR URL %s: %s",
                  snapshot.url->c_str(), error.c_str());
        }
      }
    }
  }
  if (toolbar_) {
    toolbar_->setViewportSize(rendering::window_width,
                              rendering::window_height);
  }
  if (searchOverlay_ != nullptr && searchOverlay_->getVisible()) {
    searchOverlay_->setSize(rendering::window_width,
                            rendering::window_height);
  }
  if (modalLayer_ != nullptr) {
    modalLayer_->setSize(rendering::window_width, rendering::window_height);
  }
  if (modalOverlayPortal_ != nullptr) {
    modalOverlayPortal_->setSize(rendering::window_width,
                                 rendering::window_height);
  }
  if (decideOverlay_ != nullptr) {
    decideOverlay_->setSize(rendering::window_width, rendering::window_height);
  }
  if (revealContextMenu_) {
    revealContextMenu_->setViewportSize(rendering::window_width,
                                        rendering::window_height);
  }
  if (playOptionsModal_ != nullptr) {
    playOptionsModal_->resize(rendering::window_width,
                              rendering::window_height);
  }
  if (readmeModal_) {
    readmeModal_->resize(rendering::window_width, rendering::window_height);
    readmeModal_->update();
  }
  if (recordsModal_ != nullptr) {
    recordsModal_->resize(rendering::window_width,
                          rendering::window_height);
    recordsModal_->update();
  }
  updateRankingsModal();
  applyRecordsExportProgress();
  applyRecordsExportResult();
  updateRecordServices();
  if (findBmsModal_) {
    findBmsModal_->resize(rendering::window_width, rendering::window_height);
    findBmsModal_->update();
  }
  if (archiveUnzipModal_) {
    archiveUnzipModal_->resize(rendering::window_width,
                               rendering::window_height);
    archiveUnzipModal_->update();
  }
  if (tasksModal_ != nullptr) {
    tasksModal_->setSize(rendering::window_width, rendering::window_height);
    if (tasksModal_->getVisible()) refreshTasksModal();
  }
  refreshRepositoryRevisions();
  const auto irEvidenceRevision =
      context.irAccountEvidenceRevision.load(std::memory_order_acquire);
  if (irEvidenceRevision != irAccountEvidenceRevision_) {
    selectedBarMoved();
  }
  if (!startInputMicros_) {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    const int inputMillis = skinSession_ ? skinSession_->inputDelayMillis() : 0;
#else
    const int inputMillis = 0;
#endif
    const auto now = elapsedMicros();
    if (now > static_cast<std::int64_t>(inputMillis) * 1'000) {
      startInputMicros_ = now;
    }
  }
  // Pinned Beatoraja exposes the authored selector delay through timer 1 but
  // MainController still calls MusicSelector.input() before that timer turns
  // on. Keep controller and keyboard input live across the same interval.
  consumeLogicalInput();
  if (!sceneActive_) return;
  consumeActions();
  if (!sceneActive_ || launching_) return;
  applyDirectoryLoads();
  if (folderStatusLoader_) {
    for (const auto &result : folderStatusLoader_->takeResults()) {
      if (result.error.empty()) {
        bars_.installFolderStatus(result.id, result.frame);
      } else {
        SDL_Log("Music-select folder status %s: %s", result.id.value.c_str(),
                result.error.c_str());
        folderStatusRetryAt_ = std::chrono::steady_clock::now() +
                               std::chrono::seconds(1);
      }
    }
  }
  if (folderStatusRetryAt_ &&
      std::chrono::steady_clock::now() >= *folderStatusRetryAt_) {
    requestFolderStatus(bars_.readView());
  }
  previewController_.observeSelection(
      previewSelection(bars_.readView(), context.settings),
      songBarChangeMicros_);
  if (auto preview = previewController_.update(
          elapsedMicros(), launching_ ||
              (archiveUnzipModal_ && archiveUnzipModal_->isVisible()));
      preview && previewAudio_) {
    previewAudio_->switchTo(std::move(preview->path), std::move(preview->chartPath),
                            preview->highlight);
  }
  updateRanking();
  refreshToolbarAvailability();
}

void MusicSelectScene::renderScene() {
  if (decideOverlay_ && decideOverlay_->skin()) return;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  finalizeSkinPreparationIfReady();
  if (failed_ || !skinSession_) return;
  if (const auto pointer = context.inputDeviceRegistry.pointerPosition()) {
    UiLogicalPoint point;
    if (pointer->normalized) {
      rendering::normalizedToUi(pointer->x, pointer->y, point.x, point.y);
    } else {
      rendering::screenToUi(pointer->x * rendering::widthScale,
                            pointer->y * rendering::heightScale, point.x, point.y);
    }
    skinPointerUiPosition_ = point;
  }
  if (skinPointerUiPosition_) skinSession_->setPointerPosition(*skinPointerUiPosition_);
  ++frameSerial_;
  auto frame = makeFrame();
  RenderContext renderContext(context.uiBatchRenderer);
  RenderContext::UiBatchScope batch(renderContext);
  if (!skinSession_->render(renderContext, frame)) {
    enterError(skinSession_->takeLastDiagnostics());
  }
#endif
}

void MusicSelectScene::enterError(
    std::vector<skin::SkinDiagnostic> diagnostics) {
  if (failed_) return;
  failed_ = true;
  closeRankings();
  if (findBmsModal_) findBmsModal_->cancelAndWait();
  if (archiveUnzipModal_) archiveUnzipModal_->cancelAndWait();
  cancelDirectoryLoad();
  stopInputListening();
  previewController_.reset();
  // Error/teardown silences preview audio entirely rather than resuming the
  // select BGM.
  if (previewAudio_) previewAudio_->silence();
  if (searchInput_ != nullptr) searchInput_->endEditing();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinTextInput_ != nullptr) skinTextInput_->endEditing();
  skinTouchGesture_.cancel();
#endif
  if (searchOverlay_ != nullptr) searchOverlay_->setVisible(false);
  if (revealContextMenu_) revealContextMenu_->dismiss();
  diagnostics_ = std::move(diagnostics);
  if (diagnostics_.empty()) {
    diagnostics_.push_back(skin::SkinDiagnostic{
        .code = "skin.music_select.failure_without_diagnostic",
        .message =
            "The music-select skin failed without reporting a diagnostic."});
  }
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  skinSession_.reset();
  if (skinLoadingView_ != nullptr) skinLoadingView_->setVisible(false);
#endif
  if (toolbar_) toolbar_->setVisible(false);
  buildErrorView();
}

void MusicSelectScene::buildErrorView() {
  auto *root = new View(0, 0, rendering::window_width,
                        rendering::window_height);
  root->setPositionType(YGPositionTypeAbsolute);
  root->setZIndex(20000);
  root->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setJustifyContent(YGJustifyCenter)
      ->setGap(12)
      ->setPadding(Edge::All, 32)
      ->setThemedBackgroundColor(app_theme::mainMenuBackdrop);
  auto *title = makeText(i18n::message("music_select.music_select_skin_failed.label"), 38, app_theme::coral);
  title->setHeight(58);
  root->addView(title);
  if (!selectedSkinPath_.empty()) {
    auto *path = makeText(i18n::message("music_select.selected_skin.message",
                                        {{"path", selectedSkinPath_}}), 20,
                          app_theme::textSecondary);
    path->setHeight(44);
    root->addView(path);
  }
  if (diagnostics_.empty()) {
    auto *reason = makeText(i18n::message("music_select.no_diagnostic_reported.message"), 20,
                            app_theme::textSecondary);
    reason->setHeight(44);
    root->addView(reason);
  } else {
    for (std::size_t index = 0; index < diagnostics_.size(); ++index) {
      const auto &diagnostic = diagnostics_[index];
      auto *reasonView = makeText(
          musicSelectSkinFailureReason(index, diagnostic), 19,
                                  app_theme::textPrimary);
      reasonView->setMinHeight(42);
      root->addView(reasonView);
    }
  }
  auto *settings = makeButton(i18n::message("music_select.settings.label"));
  settings->setHeight(64);
  settings->setOnClickListener([this] { openSettings(); });
  settings->setDefaultFocus();
  root->setOnNavigationBack([this] { context.sceneManager->changeScene("Intro"); });
  root->addView(settings);
  root->applyYogaLayout();
  addView(root);
  errorView_ = root;
}

void MusicSelectScene::openMusicPlayer() {
  context.sceneManager->changeScene(std::make_unique<MusicPlayerScene>(
      context, SceneReturnTarget::Retained(this)), true);
}

void MusicSelectScene::resumeGoalNavigation() {
  if (auto goal=std::exchange(pendingFolderGoalSelection_,{})) {
    if (pendingFolderGoalProfile_==context.profileManager.activeProfile().id) applyFolderGoalSelection(goal->first,goal->second);
    pendingFolderGoalProfile_.clear();
  }
  if (auto goal = std::exchange(pendingGoalSelection_, {})) {
    if (pendingGoalProfile_ == context.profileManager.activeProfile().id)
      applyGoalSelection(goal->first, goal->second);
    pendingGoalProfile_.clear();
  }
  if (auto profile = std::exchange(pendingGoalsOverviewProfile_, {}); !profile.empty()) {
    defer([this, profile] {
      if (profile != context.profileManager.activeProfile().id) return true;
      openChartGoals(); return true;
    }, 0, true);
  }
}

void MusicSelectScene::openChartGoalForSelection() {
  const auto snapshot=bars_.readView();
  if (snapshot.selectedIndex>=snapshot.rowCount()) return;
  const auto &row=snapshot.rowAt(snapshot.selectedIndex);
  const auto profile=context.profileManager.activeProfile().id;
  if (auto source=folderGoalSource(row)) {
    defer([this,source,profile]{if(profile==context.profileManager.activeProfile().id) openFolderGoals(*source); return true;},0,true);
    return;
  }
  const auto record=row.chart;
  if (!record) return;
  defer([this,record,profile]{if(profile==context.profileManager.activeProfile().id) openChartGoals(record); return true;},0,true);
}

void MusicSelectScene::openChartGoals(std::optional<ChartMetaRecord> initial, bool recommendations) {
  if (context.storageMaintenanceActive || launching_ || failed_) return;
  if (initial && (initial->unavailable || initial->solidArchive || initial->meta.BmsPath.empty())) return;
  std::optional<int> goalMode;
  if (initial) {
    std::string error;
    bool achieved = false;
    if (auto index = context.scoreRepository.LoadChartGoalIndex(error)) {
      goalMode = index->modeFor(initial->meta.SHA256, scoreLongNoteModeForClearLamp(
          initial->meta, long_note_mode::valueFromId(context.settings.selectedLnMode)));
      achieved = index->allAchieved(initial->meta.SHA256);
    }
    if (error.empty() && (!goalMode || achieved))
      recommendations = recommendations || toolbarGoalRecommendations_.contains(initial->meta.SHA256);
  }
  const auto profile = context.profileManager.activeProfile().id;
  context.sceneManager->changeScene(std::make_unique<ChartGoalsScene>(context,
      SceneReturnTarget::Retained(this), std::move(initial),
      [this, profile](const ChartMetaRecord &record, int mode) {
        queueGoalSelection(record, mode, profile);
      }, goalMode, recommendations,[this,profile](const folder_goals::Source &source,int mode) {
        pendingFolderGoalSelection_=std::pair{source,mode}; pendingFolderGoalProfile_=profile;
      }), true);
}

std::string MusicSelectScene::goalPacemakerLabel() const {
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return "BEST";
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex).chart;
  if (!selected) return "BEST";
  return goalPacemakerCache_.label(context.scoreRepository, selected->meta,
      long_note_mode::valueFromId(context.settings.selectedLnMode),
      context.settings.selectedPacemakerGoalId, context.profileManager.activeProfile().id);
}

void MusicSelectScene::queueGoalSelection(const ChartMetaRecord &record, int mode, const std::string &profile) {
  if (profile != context.profileManager.activeProfile().id) return;
  // Check before resume reloads the selector, which may restore folders asynchronously.
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex < snapshot.rowCount()) {
    const auto &selected = snapshot.rowAt(snapshot.selectedIndex).chart;
    if (selected && !record.meta.SHA256.empty() &&
        selected->meta.SHA256 == record.meta.SHA256) {
      // Resume refreshes mode-dependent scores and lamps while retaining the folder.
      if (mode > 0 && context.settings.selectedLnMode != long_note_mode::idFromValue(mode)) {
        context.settings.selectedLnMode = long_note_mode::idFromValue(mode);
        (void)context.saveSettings();
      }
      return;
    }
  }
  pendingGoalSelection_ = std::pair{record, mode};
  pendingGoalProfile_ = profile;
}

void MusicSelectScene::applyGoalSelection(const ChartMetaRecord &record, int mode) {
  if (mode > 0) {
    context.settings.selectedLnMode = long_note_mode::idFromValue(mode);
    (void)context.saveSettings();
  }
  bars_.configure({.modeFilter="ALL", .difficultyFilter="ALL", .sortId=context.settings.skinSortId});
  const std::array records{record};
  auto projection = MusicSelectRepositoryProjection{}.project({
      .records=records,
      .scoreFor=[this](const bms_parser::ChartMeta &meta, int ln) { return scoreCache_->bestFor(meta, ln); },
      .clearFor=[this](const bms_parser::ChartMeta &meta, int ln) { return clearRankCache_->bestRankFor(meta, ln); },
      .replayExistsFor=[this](const ChartMetaRecord &chart, int ln) {
        return musicSelectExistingChartReplaySlots(chart, ln, context.replayRepository.GetResolvedProfileRoot());
      },
      .selectedLongNoteMode=long_note_mode::valueFromId(context.settings.selectedLnMode),
      .repositoryRevision=libraryRevision_});
  std::vector<MusicSelectBar> children;
  std::vector<MusicSelectBarId> ids;
  for (auto &bar : projection.bars) if (bar.kind == skin::MusicSelectBarKind::Song) {
    ids.push_back(bar.id); children.push_back(std::move(bar));
  }
  MusicSelectBar directory{.id={"personal-goal:" + record.meta.SHA256},
      .kind=skin::MusicSelectBarKind::SameFolder, .title=i18n::tr("goals.ui.title"),
      .children=std::move(ids), .presentation={.kind=skin::MusicSelectBarKind::SameFolder,
          .title=i18n::tr("goals.ui.title"), .exists=true}};
  if (bars_.openTransient(std::move(directory), std::move(children))) syncResolvedFilters();
}

bool MusicSelectScene::restoreGoalDirectory(const MusicSelectBar &directory) {
  if (!chartSession_) return false;
  if (directory.kind == skin::MusicSelectBarKind::Folder &&
      directory.id.value.starts_with("folder-goal:") && repositoryMetadata_) {
    try {
      auto content = loadMusicSelectPhysicalDirectory(
          context.chartRepository, *repositoryMetadata_, directory,
          scoreCache_, clearRankCache_, context.replayRepository.GetResolvedProfileRoot(),
          {.modeFilter=context.settings.skinModeFilterName,
           .difficultyFilter=context.settings.skinDifficultyFilterName,
           .sortId=context.settings.skinSortId},
          long_note_mode::valueFromId(context.settings.selectedLnMode));
      auto restored = directory;
      restored.children.clear();
      for (const auto &child : content.children) restored.children.push_back(child.id);
      restored.childrenLoaded = true;
      const bool opened = bars_.openTransient(std::move(restored),
          std::move(content.children), std::move(content.provider));
      if (opened) syncResolvedFilters();
      return opened;
    } catch (const std::exception &failure) {
      SDL_Log("Cannot restore folder goal: %s", failure.what());
      return false;
    }
  }
  constexpr std::string_view prefix = "personal-goal:";
  if (directory.kind != skin::MusicSelectBarKind::SameFolder ||
      !directory.id.value.starts_with(prefix)) return false;
  ChartMetaQuery query;
  query.allowedSha256 = std::vector{directory.id.value.substr(prefix.size())};
  query.rawSongData = true; query.limit = 1;
  std::vector<ChartMetaRecord> records;
  chartSession_->QueryChartMeta(query, records);
  if (records.empty() || records.front().unavailable || records.front().solidArchive ||
      records.front().meta.BmsPath.empty()) return false;
  applyGoalSelection(records.front(), 0);
  const auto snapshot = bars_.readView();
  return !snapshot.directory.empty() && snapshot.directory.back() == directory.id;
}

void MusicSelectScene::openChartViewer() {
  if (context.storageMaintenanceActive) return;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->solidArchive || selected.chart->unavailable ||
      selected.chart->meta.BmsPath.empty()) {
    return;
  }
  stopPreloadWorker();
  context.jukebox.stop();
  context.sceneManager->changeScene(std::make_unique<ChartViewerScene>(
      context, *selected.chart, std::nullopt, std::nullopt, std::nullopt,
      std::nullopt, SceneReturnTarget::Retained(this)), true);
}

OverlayAnchor MusicSelectScene::toolbarControlAnchor(MusicSelectToolbarControl control) const {
  OverlayAnchor sourceAnchor{};
  if (toolbar_ != nullptr) {
    const View *anchor = toolbar_;
    for (const auto &rendered : toolbar_->controls()) {
      if (rendered.control == control && rendered.button) {
        anchor = rendered.button;
        break;
      }
    }
    sourceAnchor = {.x = anchor->getX(), .y = anchor->getY(),
                    .width = anchor->getWidth(), .height = anchor->getHeight()};
  }
  return sourceAnchor;
}

OverlayAnchor MusicSelectScene::revealChartAnchor() const {
  return toolbarControlAnchor(MusicSelectToolbarControl::ChartMenu);
}

void MusicSelectScene::ensureToolbarContextMenu() {
  if (revealContextMenu_) return;
  revealContextMenu_ = std::make_unique<ContextMenuView>(
      modalOverlayPortal_, ContextMenuView::Callbacks{
          .onOpenChanged = [this](bool) { resetLogicalInput(); },
          .onActionSelected = [this](const std::string &actionId) {
            // Dismiss before dispatch: selector commands are gated while the
            // menu is open, and some commands retain or replace this scene.
            revealContextMenu_->dismiss();
            if (!sceneActive_ || failed_ || selectorInputBlocked()) return;
            using Control = MusicSelectToolbarControl;
            if (actionId == "show-same-folder") {
              if (toolbarControlAvailable(Control::RevealChart) && chartSession_)
                (void)openSameFolder(true);
            } else if (actionId == "readme") {
              openSelectedReadme();
            } else if (actionId == "reveal-file") {
              if (toolbarControlAvailable(Control::RevealChart)) revealSelectedChartInFileManager();
            } else if (actionId == "chart-viewer") {
              if (toolbarControlAvailable(Control::ChartViewer)) openChartViewer();
            } else if (actionId == "chart-records") {
              if (toolbarControlAvailable(Control::ChartRecords)) openChartRecords();
            } else if (actionId == "music-player") {
              if (toolbarControlAvailable(Control::MusicPlayer)) openMusicPlayer();
            } else if (actionId == "tasks") {
              if (toolbarControlAvailable(Control::Tasks)) openTasks();
            } else if (actionId == "ir-uploads") {
              if (toolbarControlAvailable(Control::IrUploads)) openIrUploads();

            } else if (actionId == "settings") {
              if (toolbarControlAvailable(Control::Settings)) openSettings();
            }
          }});
}

void MusicSelectScene::openToolbarMenu(MusicSelectToolbarControl control) {
  if (revealContextMenu_ && revealContextMenu_->isOpen()) {
    revealContextMenu_->dismiss();
    return;
  }
  using Control = MusicSelectToolbarControl;
  if ((control != Control::ChartMenu && control != Control::MoreMenu) ||
      !toolbar_ || !modalOverlayPortal_ || !toolbarControlAvailable(control)) return;
  std::vector<ContextMenuView::Action> actions;
  if (control == Control::ChartMenu) {
    const auto snapshot = bars_.readView();
    const auto *selected = snapshot.selectedIndex < snapshot.rowCount()
        ? &snapshot.rowAt(snapshot.selectedIndex) : nullptr;
    const auto *chart = selected && selected->chart ? &*selected->chart : nullptr;
    actions = {
        {.id = "chart-viewer", .label = i18n::message("music_select.toolbar.view_chart.label"),
         .enabled = toolbarControlAvailable(Control::ChartViewer)},
        {.id = "chart-records", .label = i18n::message("menu.records.label"),
         .enabled = toolbarControlAvailable(Control::ChartRecords)},
        {.id = "show-same-folder", .label = i18n::message("music_select.show_same_folder.label"),
         .enabled = toolbarControlAvailable(Control::RevealChart) && chartSession_ &&
                    chart && !chart->solidArchive &&
                    (!chart->meta.Folder.empty() || !chart->meta.BmsPath.parent_path().empty())},
        {.id = "reveal-file", .label = i18n::message("music_select.reveal_file.label"),
         .enabled = toolbarControlAvailable(Control::RevealChart)},
        {.id = "readme", .label = i18n::message("readme.reader.label"),
         .enabled = toolbarControlAvailable(Control::RevealChart) && chart && !chart->solidArchive},
    };
  } else {
    actions = {
        {.id = "music-player", .label = i18n::message("menu.music_player.label"),
         .enabled = toolbarControlAvailable(Control::MusicPlayer)},
        {.id = "tasks", .label = tasksDialog_ && tasksDialog_->notificationCount() > 0
             ? i18n::message("menu.tasks.count.label", {{"count", std::to_string(tasksDialog_->notificationCount())}})
             : i18n::message("menu.tasks.label"),
         .enabled = toolbarControlAvailable(Control::Tasks)},
        {.id = "ir-uploads", .label = i18n::message("menu.ir_uploads.label"),
         .enabled = toolbarControlAvailable(Control::IrUploads)},
        {.id = "settings", .label = i18n::message("menu.settings.label"),
         .enabled = toolbarControlAvailable(Control::Settings)},
    };
  }
  ensureToolbarContextMenu();
  revealContextMenu_->setViewportSize(rendering::window_width, rendering::window_height);
  revealContextMenu_->propagateThemeChange();
  revealContextMenu_->show(toolbarControlAnchor(control), std::move(actions), 260);
}

void MusicSelectScene::revealChart() {
  if (revealContextMenu_ && revealContextMenu_->isOpen()) {
    revealContextMenu_->dismiss();
    return;
  }
  if (!sceneActive_ || failed_ || selectorInputBlocked() ||
      toolbar_ == nullptr || modalOverlayPortal_ == nullptr) return;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->unavailable || selected.chart->meta.BmsPath.empty()) return;

  ensureToolbarContextMenu();
  const auto folder = selected.chart->meta.Folder.empty()
                          ? selected.chart->meta.BmsPath.parent_path()
                          : selected.chart->meta.Folder;
  revealContextMenu_->setViewportSize(rendering::window_width,
                                      rendering::window_height);
  revealContextMenu_->propagateThemeChange();
  revealContextMenu_->show(
      revealChartAnchor(),
      {{.id = "show-same-folder", .label = i18n::message("music_select.show_same_folder.label"),
        .enabled = chartSession_.has_value() && !selected.chart->solidArchive &&
                   !folder.empty()},
       {.id = "reveal-file", .label = i18n::message("music_select.reveal_file.label")},
       {.id = "readme", .label = i18n::message("readme.reader.label")}}, 220);
}

void MusicSelectScene::openSelectedReadme() {
  if (!sceneActive_ || failed_ || selectorInputBlocked()) return;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->solidArchive || selected.chart->unavailable ||
      selected.chart->meta.BmsPath.empty()) return;
  if (!readmeModal_) readmeModal_ = ChartReadmeModal::Create(modalLayer_);
  if (!readmeModal_) return;
  resetLogicalInput();
  readmeModal_->show(selected.chart->meta.BmsPath, selected.chart->meta.Title);
}

void MusicSelectScene::revealSelectedChartInFileManager() {
  if (!sceneActive_ || failed_ || selectorInputBlocked()) return;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->unavailable || selected.chart->meta.BmsPath.empty()) {
    return;
  }

  const auto sourceAnchor = revealChartAnchor();
  const auto normalized = normalizeOverlayAnchor(
      sourceAnchor, rendering::window_width, rendering::window_height);
  std::string error;
  // Use the native reveal action, including iOS Files and archive resolution.
  // Skin event 212 intentionally retains its separate desktop Explorer behavior.
  if (!platform_open::revealPathInFileManager(
          selected.chart->meta.BmsPath,
          {.x = normalized.x, .y = normalized.y,
           .width = normalized.width, .height = normalized.height}, error)) {
    SDL_Log("Failed to reveal chart file %s: %s",
            fspath_to_utf8(selected.chart->meta.BmsPath).c_str(), error.c_str());
  }
}

std::optional<ir::IrRankingRequest> MusicSelectScene::selectedRankingRequest() const {
  if (!context.irRankingService) return std::nullopt;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return std::nullopt;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (selected.kind != skin::MusicSelectBarKind::Song || !selected.chart ||
      selected.chart->courseStart) return std::nullopt;
  const auto query = ir::makeBokutachiRankingQuery(selected.chart->meta);
  const auto provider = ir::firstEnabledRankingProvider(
      context.settings.irProviders, context.irDrivers);
  if (!query.value || !provider) return std::nullopt;
  return ir::IrRankingRequest{
      .profileId = context.profileManager.activeProfile().id,
      .providerId = *provider,
      .serverOrigin = context.settings.irProviders.at(*provider).serverOrigin,
      .chart = *query.value};
}

void MusicSelectScene::openRankings() {
  if (!toolbarControlAvailable(MusicSelectToolbarControl::Rankings)) return;
  auto request = selectedRankingRequest();
  if (!request) return;
  const auto snapshot = bars_.readView();
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (!selected.chart) return;
  const auto local = context.scoreRepository.LoadBestScoreForRuleset(
      selected.chart->meta, RulesetDescriptor::For(GameplayRuleset::LR2),
      long_note_mode::valueFromId(context.settings.selectedLnMode));
  if (local && local->source == ScoreBestSource::Local) {
    const auto &best = *local;
    request->localComparison = ir::IrLocalComparison{
        .label = i18n::message("menu.local_pb.label"),
        .score = best.score,
        .maxScore = best.maxScore > 0 ? best.maxScore : request->chart.totalNotes * 2,
        .clearType = best.clearType,
        .badPoints = best.badPoints,
        .maxCombo = best.maxCombo};
  }
  if (!rankingsModal_) {
    rankingsModal_ = std::make_unique<ir::IrRankingModal>(
        *modalOverlayPortal_, *context.irRankingService);
  }
  resetLogicalInput();
  rankingsModal_->open(std::move(*request), selected.title.empty()
      ? i18n::tr("menu.selected_chart.label") : selected.title);
}

void MusicSelectScene::closeRankings() {
  if (rankingsModal_) rankingsModal_->close();
}

void MusicSelectScene::updateRankingsModal() {
  if (!rankingsModal_ || !rankingsModal_->isOpen()) return;
  rankingsModal_->update();
  if (!rankingsModal_->isOpen() && rankingRequest_) {
    // Closing the modal closes its service generation. Resume the skin's
    // request from the shared cache, including any pages fetched by the modal.
    rankingLoadAtMicros_ = elapsedMicros() - 1;
    rankingGeneration_ = 0;
    rankingRevision_ = 0;
  }
}

bool MusicSelectScene::toolbarControlAvailable(MusicSelectToolbarControl control) const {
  if (!sceneActive_ || failed_ || selectorInputBlocked() ||
      context.appInBackground.load(std::memory_order_acquire)) return false;
  const auto snapshot = bars_.readView();
  const auto *selected = snapshot.selectedIndex < snapshot.rowCount()
      ? &snapshot.rowAt(snapshot.selectedIndex) : nullptr;
  const auto *chart = selected && selected->kind == skin::MusicSelectBarKind::Song && selected->chart
      ? &*selected->chart : nullptr;
  const bool present = chart && !chart->unavailable && !chart->meta.BmsPath.empty();
  switch (control) {
  case MusicSelectToolbarControl::ChartMenu:
    return modalOverlayPortal_ &&
           (toolbarControlAvailable(MusicSelectToolbarControl::ChartViewer) ||
            toolbarControlAvailable(MusicSelectToolbarControl::ChartRecords) ||
            toolbarControlAvailable(MusicSelectToolbarControl::RevealChart));
  case MusicSelectToolbarControl::MoreMenu:
    return modalOverlayPortal_ && (context.sceneManager || context.chartLibraryTasks);
  case MusicSelectToolbarControl::ChartViewer:
    return present && !chart->solidArchive;
  case MusicSelectToolbarControl::Goal:
    return context.sceneManager && ((present && !chart->solidArchive) || (selected && folderGoalSource(*selected)));
  case MusicSelectToolbarControl::ChartRecords:
    return modalLayer_ && selected && musicSelectRecordsTarget(*selected).has_value();
  case MusicSelectToolbarControl::Rankings:
    return modalOverlayPortal_ && selectedRankingRequest().has_value();
  case MusicSelectToolbarControl::RevealChart:
    return present && modalOverlayPortal_;
  case MusicSelectToolbarControl::Tasks:
    return modalLayer_ && context.chartLibraryTasks;
  case MusicSelectToolbarControl::PlayOptions:
    return modalLayer_ != nullptr;
  case MusicSelectToolbarControl::MusicPlayer:
  case MusicSelectToolbarControl::Kombo:
  case MusicSelectToolbarControl::IrUploads:
  case MusicSelectToolbarControl::Settings:
    return context.sceneManager != nullptr;
  default:
    return true;
  }
}

void MusicSelectScene::refreshToolbarAvailability() {
  if (!toolbar_) return;
  toolbar_->setQuickRetryEnabled(context.settings.quickRetryEnabled);
  using Control = MusicSelectToolbarControl;
  for (const auto control : {Control::ChartMenu, Control::MoreMenu,
       Control::ChartViewer, Control::ChartRecords, Control::Rankings, Control::RevealChart,
       Control::MusicPlayer, Control::Tasks, Control::PlayOptions,
       Control::IrUploads, Control::Kombo, Control::Goal, Control::Settings}) {
    toolbar_->setControlEnabled(control, toolbarControlAvailable(control));
  }
  refreshToolbarGoal();
}

void MusicSelectScene::refreshToolbarGoal() {
  if (!toolbar_) return;
  if (toolbar_->state().mode != MusicSelectToolbarMode::Expanded) { toolbarGoalKey_.clear(); return; }
  const auto snapshot = bars_.readView();
  const auto *row = snapshot.selectedIndex < snapshot.rowCount() ? &snapshot.rowAt(snapshot.selectedIndex) : nullptr;
  const auto *chart = row && row->kind == skin::MusicSelectBarKind::Song && row->chart ? &*row->chart : nullptr;
  if (row) if (auto source=folderGoalSource(*row)) {
    const auto key=context.profileManager.activeProfile().id+folder_goals::sourceKey(*source)+context.settings.selectedLnMode+
        std::to_string(context.scoreRepository.GetRevision())+":"+std::to_string(libraryRevision_);
    if (toolbarGoalKey_==key) return;
    toolbarGoalKey_=key;
    std::string error;
    toolbarFolderGoals_.refresh(context.profileManager.activeProfile().id,context.scoreRepository.GetRevision(),libraryRevision_,
        [this,&error]{return context.scoreRepository.LoadFolderGoals(error);});
    const auto status=toolbarFolderGoals_.status(*source,long_note_mode::valueFromId(context.settings.selectedLnMode));
    const auto labels=folder_goals::bubbleLabels(status);
    toolbar_->setGoalState(status.present,status.achieved,labels.lampRank,labels.lamp,labels.score,false,labels.coverage);
    return;
  }

  if (!chart || chart->unavailable || chart->solidArchive || chart->meta.BmsPath.empty() || chart->meta.SHA256.empty()) {
    toolbarGoalKey_.clear();
    toolbar_->setGoalState(false, false, -1, {}, {});
    return;
  }
  const int mode = scoreLongNoteModeForClearLamp(chart->meta, long_note_mode::valueFromId(context.settings.selectedLnMode));
  const auto key = context.profileManager.activeProfile().id + ":" + chart->meta.SHA256 + ":" +
      std::to_string(mode) + ":" + std::to_string(context.scoreRepository.GetRevision()) + ":" + std::to_string(libraryRevision_);
  if (toolbarGoalKey_ == key) return;
  toolbarGoalKey_ = key;
  std::string error;
  auto goals = context.scoreRepository.LoadChartGoalsForChart(chart->meta, error);
  if (!error.empty()) SDL_Log("Cannot load toolbar goal: %s", error.c_str());
  const bool present = goals && !goals->empty();
  const bool achieved = present && std::ranges::all_of(*goals, [](const auto &goal) { return goal.progress.achieved; });
  if (!present || achieved) {
    bool recommended = false;
    if (error.empty() && chartSession_) try {
      toolbarGoalRecommendations_.refresh(context.profileManager.activeProfile().id,
          context.scoreRepository.GetRevision(), libraryRevision_,
          [this] { return chartSession_->GoalRecommendationHashes(); });
      recommended = toolbarGoalRecommendations_.contains(chart->meta.SHA256);
    } catch (const std::exception &failure) {
      SDL_Log("Cannot load toolbar recommendations: %s", failure.what());
    }
    toolbar_->setGoalState(present, achieved, -1, {}, {}, recommended);
    return;
  }
  std::erase_if(*goals, [](const auto &goal) { return goal.progress.achieved; });
  if (goals->size() > 1) {
    toolbar_->setGoalState(true, achieved, -1, {},
        i18n::format("goals.ui.count", {{"count", std::to_string(goals->size())}}));
  } else {
    const auto labels = chart_goals::targetLabels(goals->front().goal.target);
    toolbar_->setGoalState(true, achieved, labels.lampRank, labels.lamp, labels.score, false, {},
        goals->front().progress.lampMet, goals->front().progress.scoreMet);
  }
}

bool MusicSelectScene::canDownloadSelectedChart() const {
  if (!sceneActive_ || failed_ || selectorInputBlocked() ||
      context.appInBackground.load(std::memory_order_acquire) ||
      !modalLayer_ || !context.chartLibraryTasks) return false;
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return false;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  const auto *chart = selected.kind == skin::MusicSelectBarKind::Song && selected.chart
      ? &*selected.chart : nullptr;
  return chart && chart->unavailable && !chart->solidArchive &&
         BmsSearchService::canDownload(chart->meta.MD5);
}

void MusicSelectScene::openDownload() {
  if (!canDownloadSelectedChart()) return;
  const auto snapshot = bars_.readView();
  const auto record = *snapshot.rowAt(snapshot.selectedIndex).chart;
  if (!findBmsModal_) {
    findBmsModal_ = FindBmsModal::Create(modalLayer_, {
        .admit = [this] { return !context.storageMaintenanceActive.load(); },
      .downloadRoot = [this] {
          return findBmsDownloadRoot(chartSession_ ? &*chartSession_ : nullptr);
        },
        .downloadOptions = [this] {
          return BmsSearchDownloadOptions{.skipUnarchivingForNonSolidArchives =
              context.settings.findBmsSkipUnarchivingForNonSolidArchives,
            .storagePolicy = storage_management::EffectiveDownloadPolicy(context.settings.storagePreferences),
            .storagePauseRequested = [app = &context] {
              return app->backgroundTasksPausedForForegroundScene.load() || app->appInBackground.load();
            }
#if TARGET_OS_IPHONE || TARGET_OS_ANDROID
            , .enqueueDownload = [](const downloads::Request &request) {
              return downloads::service()->submit(request).id;
            }
#endif
          };
        },
        .filesReady = [this](const ChartMetaRecord &record, const BmsSearchResult &result,
                             bool matched) {
          if (!context.chartLibraryTasks) return;
          context.chartLibraryTasks->enqueue({
              .kind = chart_library_tasks::TaskKind::IndexDownloadedPath,
              .title = i18n::message("menu.index_downloaded_bms.label"),
              .downloadedPath = result.outputPath,
              .downloadedRemovedPaths = result.removedPaths,
              .downloadedTargetIdentity = matched
                  ? main_menu_library::findBmsChartIdentity(record.meta)
                  : main_menu_library::FindBmsChartIdentity{},
          });
        },
        .refreshLibrary = [this] {
          if (context.chartLibraryTasks) {
            context.chartLibraryTasks->enqueue({
                .kind = chart_library_tasks::TaskKind::RefreshLibrary,
                .title = i18n::message("menu.refresh_list.label"),
            });
          }
        },
        .openDownloads = [](const std::string &id) {
#if TARGET_OS_IPHONE || TARGET_OS_ANDROID
          downloads::requestDownloadsPresentation(id);
#endif
        },
    });
  }
  if (!findBmsModal_) return;
  findBmsModal_->show(record, true);
  resetLogicalInput();
  refreshToolbarAvailability();
}

void MusicSelectScene::refreshTaskNotifications() {
  if (tasksDialog_) {
#if TARGET_OS_IPHONE || TARGET_OS_ANDROID
    // Taking the notification consumes it. Leave it pending while Decide
    // owns the screen and continue refreshing the toolbar count below.
    if (sceneActive_ && !failed_ && !launching_ && !context.appInBackground.load() &&
        (!decideOverlay_ || !decideOverlay_->getVisible()) && downloads::takeDownloadsPresentation())
      showTasksModal(true);
#endif
    tasksDialog_->setLibraryCount(context.chartLibraryTasks ? context.chartLibraryTasks->snapshot().activeCount : 0);
    tasksDialog_->resize(rendering::window_width, rendering::window_height);
    tasksDialog_->update();
    if (toolbar_) toolbar_->setTaskCount(tasksDialog_->notificationCount());
  }
}

void MusicSelectScene::openTasks() {
  showTasksModal();
}

std::string MusicSelectScene::tasksModalTextSnapshot() const {
  const auto snapshot = context.chartLibraryTasks
                            ? context.chartLibraryTasks->snapshot()
                            : chart_library_tasks::Snapshot{};
  const auto &progress = snapshot.progress;
  std::vector<chart_library_tasks::TaskInfo> active;
  std::vector<chart_library_tasks::TaskInfo> recent;
  active.reserve(snapshot.tasks.size());
  recent.reserve(snapshot.tasks.size());
  for (const auto &task : snapshot.tasks) {
    if (task.status == chart_library_tasks::TaskStatus::Queued ||
        task.status == chart_library_tasks::TaskStatus::Running ||
        task.status == chart_library_tasks::TaskStatus::Paused) {
      active.push_back(task);
    } else {
      recent.push_back(task);
    }
  }
  if (active.empty() && recent.empty()) return i18n::tr("music_select.no_parsing_tasks.message");

  std::ostringstream text;
  if (active.empty()) {
    text << i18n::tr("music_select.no_active_tasks_recent_tasks.label");
  } else {
    text << i18n::format(active.size() == 1 ? "music_select.tasks.active_count.one"
                                          : "music_select.tasks.active_count.other",
                            {{"count", std::to_string(active.size())}})
         << "\n\n";
  }
  const auto appendTask = [&text, &progress](
                              const chart_library_tasks::TaskInfo &task) {
    std::string status;
    switch (task.status) {
    case chart_library_tasks::TaskStatus::Queued: status = i18n::tr("music_select.queued.label"); break;
    case chart_library_tasks::TaskStatus::Running: status = i18n::tr("music_select.running.label"); break;
    case chart_library_tasks::TaskStatus::Complete: status = i18n::tr("music_select.complete.label"); break;
    case chart_library_tasks::TaskStatus::Failed: status = i18n::tr("music_select.failed.label"); break;
    case chart_library_tasks::TaskStatus::Paused: status = i18n::tr("music_select.paused.label"); break;
    }
    text << task.title.resolve() << "\n" << status;
    if (task.status == chart_library_tasks::TaskStatus::Running) {
      if (progress.valid && progress.taskId == task.id) {
        text << " - " << (progress.basisPoints / 100) << "%";
        if (progress.total > 0) {
          text << " (" << progress.current << " / " << progress.total << ")";
        }
        text << "\n" << taskProgressStageText(progress.stage);
      } else {
        text << " - " << static_cast<int>(std::round(task.fraction * 100.0))
             << "%";
        if (task.total > 0) {
          text << " (" << task.current << " / " << task.total << ")";
        }
        if (!task.detail.empty()) text << "\n" << task.detail.resolve();
      }
    } else if (!task.detail.empty() && task.detail.resolve() != status) {
      text << "\n" << task.detail.resolve();
    }
    text << "\n\n";
  };
  for (const auto &task : active) appendTask(task);
  if (!active.empty() && !recent.empty()) text << i18n::tr("music_select.recent_tasks.label");
  constexpr std::size_t kMaxRecentTasksShown = 8;
  for (std::size_t index = 0;
       index < recent.size() && index < kMaxRecentTasksShown; ++index) {
    appendTask(recent[recent.size() - index - 1]);
  }
  return text.str();
}

void MusicSelectScene::showTasksModal(bool downloads) {
  if (!tasksDialog_) return;
  if (playOptionsModal_) playOptionsModal_->hide();
  if (recordsModal_) recordsModal_->hide();
  tasksDialog_->resize(rendering::window_width, rendering::window_height);
  tasksDialog_->show(downloads ? TasksModal::Tab::Downloads : TasksModal::Tab::Library);
  displayedTasksRevision_ = 0;
  displayedTaskProgressRevision_ = 0;
  refreshTasksModal(true);
  tasksModal_->applyYogaLayout();
}

void MusicSelectScene::refreshTasksModal(bool force) {
  if (tasksModal_ == nullptr || tasksModalText_ == nullptr) return;
  const auto snapshot = context.chartLibraryTasks
                            ? context.chartLibraryTasks->snapshot()
                            : chart_library_tasks::Snapshot{};
  if (!force && snapshot.revision == displayedTasksRevision_ &&
      snapshot.progress.revision == displayedTaskProgressRevision_) {
    return;
  }
  displayedTasksRevision_ = snapshot.revision;
  displayedTaskProgressRevision_ = snapshot.progress.revision;
  tasksModalText_->setText(tasksModalTextSnapshot());
}

PlayOptionsPanelState MusicSelectScene::playOptionsState() const {
  const main_menu_profile::Selections selections =
      main_menu_profile::Selections::fromSettings(context.settings);
  PlayOptionsPanelState state{
      .ruleset = selections.ruleset,
      .gaugeType = selections.gaugeType,
      .gaugeAutoShift = selections.gaugeAutoShift,
      .gaugeAutoShiftLowerBound = selections.gaugeAutoShiftLowerBound,
      .playOption = selections.playOption,
      .longNoteMode = selections.longNoteMode,
      .assistOption = selections.assistOption,
      .playbackRatePercent = context.settings.selectedPlaybackRatePercent,
      .playbackMode = context.settings.selectedPlaybackMode,
      .visibleTimeDurationMilliseconds = context.settings.visibleTimeDurationMilliseconds,
      .visibleTimeUseMilliseconds = context.settings.visibleTimeUseMilliseconds,
      .fixedHiSpeed = context.settings.hispeedFixMode != AppSettings::HiSpeedFixMode::Off,
      .clubMode = context.settings.gameplayClubModeEnabled,
      .quickRetryEnabled = context.settings.quickRetryEnabled,
      .quickRetryAllConditionsFail = context.settings.quickRetryAllConditionsFail,
      .quickRetryGauge = context.settings.quickRetryGauge,
      .quickRetryPacemaker = context.settings.quickRetryPacemaker,
      .quickRetryGoals = context.settings.quickRetryGoals,
      .quickRetryNewPattern = context.settings.quickRetryNewPattern,
      .pacemakerTarget = selections.pacemakerTarget,
      .pacemakerDisplayMode = context.settings.pacemakerDisplayMode,
      .pacemakerGoalLabel = goalPacemakerLabel(),
      .profileId = context.profileManager.activeProfile().id,
      .laneCovers = context.settings.presentation().laneCoverState()};
  const auto snapshot = bars_.readView();
  if (snapshot.selectedIndex >= snapshot.rowCount()) return state;
  const auto &selected = snapshot.rowAt(snapshot.selectedIndex);
  if (const auto course = selectedCourseOptions(snapshot)) {
    selector_play_options::applyCourse(state, *course);
    state.playbackLocked = true;
    state.playbackRatePercent = course_rules::kRequiredPlaybackRate.percent;
    state.playbackMode = course_rules::kRequiredPlaybackRate.mode;
  } else if (selected.chart) {
    selector_play_options::applyChart(state, selected.chart->meta);
  }
  return state;
}

void MusicSelectScene::updatePlayOptions(
    const std::function<void(main_menu_profile::Selections &)> &update) {
  const auto previousLongNoteMode = context.settings.selectedLnMode;
  auto selections = main_menu_profile::Selections::fromSettings(context.settings);
  update(selections);
  selections.applyTo(context.settings);
  context.settings.sanitize();
  if (!context.saveSettings()) {
    SDL_Log("Failed to save music-select play options");
  }
  if (previousLongNoteMode != context.settings.selectedLnMode) {
    reloadLibrary();
    selectedBarMoved();
  }
  refreshPlayOptionsModal();
}

void MusicSelectScene::refreshPlayOptionsModal() {
  if (toolbar_) toolbar_->setQuickRetryEnabled(context.settings.quickRetryEnabled);
  if (playOptionsModal_ != nullptr) {
    playOptionsModal_->refresh(playOptionsState());
  }
}

void MusicSelectScene::openPlayOptions() {
  if (modalLayer_ == nullptr) return;
  if (recordsModal_ != nullptr) recordsModal_->hide();
  if (tasksModal_ != nullptr) tasksModal_->setVisible(false);
  if (!playOptionsModal_) {
    playOptionsModal_ = MainMenuPlayOptionsModal::Create(
        modalLayer_,
        {.onRulesetSelected = [this](GameplayRuleset ruleset) {
           updatePlayOptions([ruleset](auto &selections) {
             selections.ruleset = ruleset;
           });
         },
         .onGaugeSelected = [this](GaugeType gauge,
                                   GaugeAutoShiftMode autoShift) {
           updatePlayOptions([gauge, autoShift](auto &selections) {
             selections.gaugeType = gauge;
             selections.gaugeAutoShift = autoShift;
           });
         },
         .onGaugeLowerBoundSelected = [this](GaugeType gauge) {
           updatePlayOptions([gauge](auto &selections) {
             selections.gaugeAutoShiftLowerBound = gauge;
           });
         },
         .onPlayOptionSelected = [this](const std::string &option) {
           if (const auto course = selectedCourseOptions(bars_.readView())) {
             if (!selector_play_options::allowed(option, *course) ||
                 playOptionsState().playOption == play_options::normalizePlayOption(option)) return;
           }
           updatePlayOptions([&option](auto &selections) {
             selections.playOption = play_options::normalizePlayOption(option);
           });
         },
         .isPlayOptionAllowed = [this](const std::string &option) {
           const auto course = selectedCourseOptions(bars_.readView());
           return !course || selector_play_options::allowed(option, *course);
         },
         .onLongNoteModeSelected = [this](const std::string &mode) {
           if (playOptionsState().longNoteModeLocked) return;
           updatePlayOptions([&mode](auto &selections) {
             selections.longNoteMode = long_note_mode::parseId(
                 mode, AppSettings::kDefaultLnMode);
           });
         },
         .onAssistOptionSelected = [this](const std::string &option) {
           if (playOptionsState().assistOptionLocked) return;
           updatePlayOptions([&option](auto &selections) {
             selections.assistOption = assist_options::normalize(option);
           });
         },
         .onPlaybackRateSelected = [this](int percent) {
           if (selectedCourseOptions(bars_.readView())) return;
           context.settings.selectedPlaybackRatePercent = percent;
           context.settings.sanitize();
           if (!context.saveSettings()) {
             SDL_Log("Failed to save music-select playback rate");
           }
           refreshPlayOptionsModal();
         },
         .onPlaybackModeSelected = [this](audio::PlaybackMode mode) {
           if (selectedCourseOptions(bars_.readView())) return;
           context.settings.selectedPlaybackMode = mode;
           context.settings.sanitize();
           if (!context.saveSettings()) {
             SDL_Log("Failed to save music-select playback mode");
           }
           refreshPlayOptionsModal();
         },
         .onVisibleTimeChanged = [this](int milliseconds) {
           if (const auto course = selectedCourseOptions(bars_.readView());
               course && course->rules.noSpeed) return;
           context.settings.visibleTimeDurationMilliseconds = milliseconds;
           if (!context.saveSettings()) SDL_Log("Failed to save music-select visible time");
           refreshPlayOptionsModal();
         },
         .onClubModeToggled = [this] {
           context.settings.gameplayClubModeEnabled =
               !context.settings.gameplayClubModeEnabled;
           if (!context.saveSettings()) {
             SDL_Log("Failed to save music-select Club mode");
           }
           refreshPlayOptionsModal();
         },
         .onQuickRetrySelected = [this](bool enabled) {
           context.settings.quickRetryEnabled = enabled;
           if (!context.saveSettings()) SDL_Log("Failed to save Quick Retry selection");
           refreshPlayOptionsModal();
         },
         .onQuickRetryFailurePolicySelected = [this](bool all) {
           context.settings.quickRetryAllConditionsFail = all;
           if (!context.saveSettings()) SDL_Log("Failed to save Quick Retry failure policy");
           refreshPlayOptionsModal();
         },
         .onQuickRetryGaugeSelected = [this](bool enabled) {
           context.settings.quickRetryGauge = enabled;
           if (!context.saveSettings()) SDL_Log("Failed to save Quick Retry gauge selection");
           refreshPlayOptionsModal();
         },
         .onQuickRetryPacemakerSelected = [this](bool enabled) {
           context.settings.quickRetryPacemaker = enabled;
           if (!context.saveSettings()) SDL_Log("Failed to save Quick Retry pacemaker selection");
           refreshPlayOptionsModal();
         },
         .onQuickRetryGoalsSelected = [this](bool enabled) {
           context.settings.quickRetryGoals = enabled;
           if (!context.saveSettings()) SDL_Log("Failed to save Quick Retry goals selection");
           refreshPlayOptionsModal();
         },
         .onRetryPatternSelected = [this](bool newPattern) {
           context.settings.quickRetryNewPattern = newPattern;
           if (!context.saveSettings()) SDL_Log("Failed to save retry pattern selection");
           refreshPlayOptionsModal();
         },
         .onPacemakerSelected = [this](const std::string &target) {
           context.settings.selectedPacemakerGoalId = 0;
           updatePlayOptions([&target](auto &selections) {
             selections.pacemakerTarget = pacemaker::normalizeTargetId(target);
           });
         },
         .onPacemakerDisplayModeSelected = [this](const std::string &mode) {
           context.settings.pacemakerDisplayMode = mode;
           if (!context.saveSettings()) SDL_Log("Failed to save pacemaker display mode");
           refreshPlayOptionsModal();
         },
         .onLaneCoversChanged = [this](const lane_cover::State &covers) {
           context.settings.presentation().setLaneCoverState(covers);
           context.settings.sanitize();
           (void)context.saveSettings();
           refreshPlayOptionsModal();
         }},
        modalOverlayPortal_);
  }
  if (playOptionsModal_ == nullptr) return;
  playOptionsModal_->bindSelectorSettings(context.settings, [this](const MusicSelectInputAction &action) {
    if (action.kind == MusicSelectInputActionKind::Event && action.value == 72)
      context.jukebox.setVisualsEnabled(context.settings.bgaEnabled);
    if (!context.saveSettings()) SDL_Log("Failed to save play option shortcut");
    refreshPlayOptionsModal();
  });
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinTextInput_ != nullptr) skinTextInput_->endEditing();
#endif
  refreshPlayOptionsModal();
  playOptionsModal_->show();
}

void MusicSelectScene::openKomboAssignment(const std::string &id) {
  bars_.configure({.modeFilter="ALL", .difficultyFilter="ALL", .sortId=context.settings.skinSortId});
  const auto root = musicSelectAssignmentsRoot(i18n::tr("kombo.ui.assignment_folder"));
  if (bars_.select(root.id) && openDirectory(root)) {
    const auto children = bars_.childrenOf(root.id);
    const auto found = std::find_if(children.begin(), children.end(), [&](const auto &bar) {
      return bar.id.value == "container:assignment:" + id;
    });
    if (found != children.end() && bars_.select(found->id)) (void)openDirectory(*found);
  }
  syncResolvedFilters();
}

void MusicSelectScene::openKombo() {
  if (!toolbarControlAvailable(MusicSelectToolbarControl::Kombo)) return;
  context.sceneManager->changeScene(std::make_unique<KomboScene>(
      context, SceneReturnTarget::Retained(
          this, [this] { reactivateSkinOnResume_ = true; }),
      [this](const std::string &id) {
        pendingKomboAssignment_ = id;
        (void)returnToScene(*context.sceneManager, SceneReturnTarget::Retained(this));
      }, [this] {
        pendingGoalsOverviewProfile_ = context.profileManager.activeProfile().id;
        (void)returnToScene(*context.sceneManager, SceneReturnTarget::Retained(this));
      }), true);
}

void MusicSelectScene::openIrUploads() {
  context.sceneManager->changeScene(std::make_unique<IrUploadsScene>(
      context,
      SceneReturnTarget::Retained(
          this, [this] { reactivateSkinOnResume_ = true; })),
      true);
}

void MusicSelectScene::openSettings() {
  if (failed_) {
    context.sceneManager->changeScene(std::make_unique<SettingsScene>(
        context, SettingsDestination::Profile,
        SceneReturnTarget::Registered("Intro")));
    return;
  }
  reactivateSkinOnResume_ = true;
  context.sceneManager->changeScene(std::make_unique<SettingsScene>(
      context, SettingsDestination::Profile,
      SceneReturnTarget::Retained(this)), true);
}

void MusicSelectScene::syncToolbar() {
  MusicSelectToolbarState state;
  {
    std::lock_guard lock(context.applicationUiStateMutex);
    state = context.applicationUiState.musicSelectToolbar;
  }
  if (toolbar_ != nullptr) {
    toolbar_->applyState(state);
    refreshToolbarAvailability();
    return;
  }
  auto toolbar = MusicSelectToolbarView::Create(
      state,
      {.openChartMenu = [this] { openToolbarMenu(MusicSelectToolbarControl::ChartMenu); },
       .openMoreMenu = [this] { openToolbarMenu(MusicSelectToolbarControl::MoreMenu); },
       .openChartViewer = [this] { openChartViewer(); },
       .openChartRecords = [this] { openChartRecords(); },
       .openRankings = [this] { openRankings(); },
       .revealChart = [this] { revealChart(); },
       .openMusicPlayer = [this] { openMusicPlayer(); },
       .openTasks = [this] { openTasks(); },
       .openPlayOptions = [this] { openPlayOptions(); },
       .openIrUploads = [this] { openIrUploads(); },
       .openKombo = [this] { openKombo(); },
       .openGoal = [this] {
         if (toolbarControlAvailable(MusicSelectToolbarControl::Goal)) openChartGoalForSelection();
       },
       .openSettings = [this] { openSettings(); },
       .persist = [this](MusicSelectToolbarState updated) {
         persistToolbar(updated);
       }},
      rendering::window_width, rendering::window_height);
  if (toolbar) {
    toolbar_ = toolbar.get();
    toolbar_->addNavigationExtension([this](NavigationAction action, int, View *) {
      if (action != NavigationAction::Options) return false;
      openPlayOptions();
      return true;
    });
    toolbarGoalKey_.clear();
    addView(toolbar.release());
    refreshToolbarAvailability();
  }
}

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
void MusicSelectScene::buildSkinLoadingView() {
  if (skinLoadingView_ != nullptr) {
    skinLoadingView_->setVisible(true);
    return;
  }
  auto *root = new View(0, 0, rendering::window_width,
                        rendering::window_height);
  root->setPositionType(YGPositionTypeAbsolute);
  root->setZIndex(10000);
  root->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignCenter)
      ->setJustifyContent(YGJustifyCenter)
      ->setPadding(Edge::All, 32)
      ->setThemedBackgroundColor(app_theme::mainMenuBackdrop);
  auto *label = makeText(i18n::message("music_select.loading_music_select_skin.progress"), 28,
                         app_theme::textPrimary);
  label->setHeight(56);
  label->setAlign(TextView::CENTER);
  root->addView(label);
  root->applyYogaLayout();
  addView(root);
  skinLoadingView_ = root;
}

void MusicSelectScene::cancelSkinPreparation() {
  skinPreparationStop_.request_stop();
  if (!skinPreparation_.valid()) return;
  try {
    (void)skinPreparation_.get();
  } catch (...) {
  }
}

void MusicSelectScene::finalizeSkinPreparationIfReady() {
  if (!skinPreparation_.valid() ||
      skinPreparation_.wait_for(std::chrono::milliseconds::zero()) !=
          std::future_status::ready) {
    return;
  }
  auto prepared = skinPreparation_.get();
  if (prepared.cancelled || skinPreparationStop_.stop_requested()) return;
  auto diagnostics = std::move(prepared.diagnostics);
  if (!prepared.prepared) {
    enterError(std::move(diagnostics));
    return;
  }
  auto finalized = skin::MusicSelectSkinSession::finalize(
      std::move(*prepared.prepared),
      {.resourcePreparation = *context.skinResourcePreparationService,
       .textureDevice = std::make_shared<skin::BgfxSkinTextureDevice>(),
       .liveResourceCounters = context.skinLiveResourceCounters,
       .quadBackend = nullptr,
       .captureLegacyInputGeneration = [this] {
         return context.inputDeviceRegistry.legacyInputGeneration(
             rendering::render_width, rendering::render_height);
       }});
  diagnostics.insert(
      diagnostics.end(),
      std::make_move_iterator(finalized.diagnostics.begin()),
      std::make_move_iterator(finalized.diagnostics.end()));
  if (!finalized.session) {
    enterError(std::move(diagnostics));
    return;
  }
  skinSession_ = std::move(finalized.session);
  if (!sceneActive_ ||
      context.appInBackground.load(std::memory_order_acquire)) {
    skinSession_->suspendAudio();
  }
  if (skinLoadingView_ != nullptr) skinLoadingView_->setVisible(false);
}

bool MusicSelectScene::activateSkin(
    skin::GameplaySkinActivationRequest request) {
  const SkinActivationIdentity identity{
      .profileId = request.profileId,
      .entry = request.activation.entry,
      .revisionDigest = request.activation.revision.revision().lowercaseSha256,
      .revisionRoot = request.activation.revision.root(),
      .configuration = request.activation.reconciledSettings,
      .configurationDigest = request.activation.configurationDigest,
      .viewport = request.viewport,
      .safetyLevel = request.safetyLevel,
      .orientation = request.orientation};
  if (!failed_ && skinSession_ && activeSkinIdentity_ == identity) {
    if (skinLoadingView_ != nullptr) skinLoadingView_->setVisible(false);
    return true;
  }
  cancelSkinPreparation();
  skinSession_.reset();
  failed_ = false;
  if (errorView_ != nullptr) errorView_->setVisible(false);
  selectedSkinPath_ = musicSelectSkinEntryPath(request.activation.entry);
  if (!context.skinStorageRoots || !context.skinResourcePreparationService ||
      !context.skinLiveResourceCounters) {
    enterError({skin::SkinDiagnostic{
        .code = "skin.music_select.session_services_unavailable",
        .message = i18n::tr("music_select.music_select_skin_session_services_unavailable.message")}});
    return false;
  }
  activeSkinIdentity_ = identity;
  skinPreparationStop_ = std::stop_source{};
  const auto initialGeneration =
      context.inputDeviceRegistry.legacyInputGeneration(
          rendering::render_width, rendering::render_height);
  auto preparationContext = skin::MusicSelectSkinSessionPreparationContext{
      .storageRoots = *context.skinStorageRoots,
      .resourcePreparation = *context.skinResourcePreparationService,
      .initialFrame = makeFrame(),
      .builtinImageReader = archive_file::readFileBounded,
      .audioBackend = skin::createLuaSkinApplicationAudioBackend(
          context.systemAudio(),
          [this] { return context.settings.audioVideo.audio.masterVolume; },
          {.maximumIdentities = std::numeric_limits<std::size_t>::max(),
           .maximumEncodedBytes = std::numeric_limits<std::size_t>::max(),
           .maximumDecodedBytes = std::numeric_limits<std::size_t>::max()},
          context.skinLiveResourceCounters),
      .initialLegacyInputGeneration = initialGeneration,
      .stop = skinPreparationStop_.get_token(),
      .httpTransport = skin::createLuaSkinProductionHttpTransport(
          skinPreparationStop_.get_token()),
      .openBrowser = [this](std::string_view url) {
        if (context.replayVideoExportActive.load(std::memory_order_acquire) ||
            context.rendererAccess.exportRequested() ||
            !context.inputDeviceRegistry.hasCurrentLegacyPressEdge()) return false;
        std::string error;
        return platform_open::openExternalUrl(url, error);
      }};
  skinPreparation_ = std::async(
      std::launch::async,
      [request = std::move(request),
       preparationContext = std::move(preparationContext)]() mutable {
        return skin::MusicSelectSkinSession::prepare(
            std::move(request), std::move(preparationContext));
      });
  buildSkinLoadingView();
  return true;
}

bool MusicSelectScene::reactivateSkinAfterSettings() {
  skin::GameplaySkinAcquisition acquisition;
  if (context.gameplaySkinLifecycle) {
    acquisition =
        context.gameplaySkinLifecycle->acquireForSkinType(5, false);
  } else if (context.settings.presentation().skin.selectedSkinEntries.contains(5)) {
    acquisition.disposition =
        skin::GameplaySkinAcquisitionDisposition::Failed;
    acquisition.failure = skin::GameplaySkinAcquisitionFailure{
        .diagnostic = skin::SkinDiagnostic{
            .code = "skin.music_select.lifecycle_unavailable",
            .message =
                i18n::tr("music_select.selected_music_select_skin_service_unavailable.message")}};
  }
  auto decision = decideMusicSelectLaunch(std::move(acquisition));
  if (decision.kind == MusicSelectLaunchKind::BuiltIn) {
    context.sceneManager->changeScene("MainMenu");
    return false;
  }
  if (decision.kind == MusicSelectLaunchKind::Error) {
    selectedSkinPath_ = std::move(decision.selectedSkinPath);
    enterError(std::move(decision.diagnostics));
    return false;
  }
  return decision.request && activateSkin(std::move(*decision.request));
}
#endif

void MusicSelectScene::persistToolbar(MusicSelectToolbarState state) {
  {
    std::lock_guard lock(context.applicationUiStateMutex);
    context.applicationUiState.musicSelectToolbar = state;
  }
  std::string diagnostic;
  if (!context.saveApplicationUiState(&diagnostic)) {
    SDL_Log("Unable to save music-select toolbar state: %s",
            diagnostic.c_str());
  }
}

void MusicSelectScene::cleanupScene() {
  revealContextMenu_.reset();
  recordsTask_.cancelAndWait();
  if (recordFileActions_) recordFileActions_->close();
  sceneActive_ = false;
  readmeModal_.reset();
  findBmsModal_.reset();
  archiveUnzipModal_.reset();
  ++launchGeneration_;
  cancelDirectoryLoad();
  directoryLoader_.reset();
  folderStatusLoader_.reset();
  launchCancelled_.store(true, std::memory_order_release);
  if (launchThread_.joinable()) {
    launchThread_.request_stop();
    launchThread_.join();
  }
  stopPreloadWorker();
  {
    std::lock_guard<std::mutex> lock(preloadMutex_);
    preloadedChart_.reset();
    preloadedPreviewCache_.reset();
    preloadedPath_.clear();
  }
  if (preloadWorker_ != nullptr) {
    delete preloadWorker_;
    preloadWorker_ = nullptr;
  }
  if (searchInput_ != nullptr) searchInput_->endEditing();
  if (decideOverlay_ != nullptr) {
    modalOverlayPortal_->dismiss(decideOverlay_);
    delete decideOverlay_;
    decideOverlay_ = nullptr;
  }
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinTextInput_ != nullptr) skinTextInput_->endEditing();
  skinTouchGesture_.cancel();
  cancelSelectedChartAnalysis();
  cancelSkinPreparation();
#endif
  stopInputListening();
  if (rankingGeneration_ != 0 && context.irRankingService) {
    context.irRankingService->close(rankingGeneration_);
  }
  rankingGeneration_ = 0;
  if (irExternalUrlService_) {
    irExternalUrlService_->stop();
  }
  irExternalUrlService_.reset();
  irExternalUrlGeneration_ = 0;
  previewController_.reset();
  previewAudio_.reset();
  systemSound_.reset();
  soundRoots_ = {};
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  skinSession_.reset();
  skinLoadingView_ = nullptr;
  selectedChartInformation_.reset();
  activeSkinStringWriter_.reset();
  skinTextInput_ = nullptr;
  skinTextInputs_.clear();
#endif
  chartSession_.reset();
  playOptionsModal_.reset();
  toolbar_ = nullptr;
  searchOverlay_ = nullptr;
  searchInput_ = nullptr;
  rankingsModal_.reset();
  modalOverlayPortal_ = nullptr;
  modalLayer_ = nullptr;
  if (recordsExportJob_.hasWorker()) {
    SDL_Log("Joining recordsExportThread");
    recordsExportJob_.cancelAndWait();
  }
  recordsModal_.reset();
  tasksDialog_.reset();
  tasksModal_ = nullptr;
  tasksModalText_ = nullptr;
  errorView_ = nullptr;
  directoryStatus_ = nullptr;
  directoryStatusMessage_ = {};
  diagnostics_.clear();
}

void MusicSelectScene::onInputQueueOverflow() {
  Scene::onInputQueueOverflow();
  if (decideOverlay_ && decideOverlay_->skin()) decideOverlay_->skin()->resetInput();
  resetLogicalInput();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  skinTouchGesture_.cancel();
#endif
}

std::optional<folder_goals::Source> MusicSelectScene::folderGoalSource(const MusicSelectBar &bar) const {
  if (bar.kind==skin::MusicSelectBarKind::Folder && !bar.directoryPath.empty())
    return folder_goals::Source{.kind=folder_goals::SourceKind::Directory,
        .identity=chart_storage_identity::StoredFolderPathText(bar.directoryPath),.name=bar.title};
  if ((bar.kind!=skin::MusicSelectBarKind::Table && bar.kind!=skin::MusicSelectBarKind::Hash) || bar.tableId<=0) return {};
  std::string url=bar.tableUrl;
  if (url.empty() && repositoryMetadata_) for(const auto &table:repositoryMetadata_->tables)
    if (table.info.id==bar.tableId) {url=table.info.sourceUrl;break;}
  if (url.empty()) return {};
  return folder_goals::Source{.kind=bar.kind==skin::MusicSelectBarKind::Table ? folder_goals::SourceKind::Table : folder_goals::SourceKind::Level,
      .identity=url,.level=bar.tableLevel,.name=bar.title};
}
void MusicSelectScene::openFolderGoals(const folder_goals::Source &source) {
  if (context.storageMaintenanceActive || launching_ || failed_) return;
  const auto profile=context.profileManager.activeProfile().id;
  context.sceneManager->changeScene(std::make_unique<FolderGoalsScene>(context,SceneReturnTarget::Retained(this),source,
      [this,profile](const folder_goals::Source &target,int mode){pendingFolderGoalSelection_=std::pair{target,mode};pendingFolderGoalProfile_=profile;},
      [this,profile](const ChartMetaRecord &record,int mode){queueGoalSelection(record,mode,profile);}),true);
}
void MusicSelectScene::applyFolderGoalSelection(const folder_goals::Source &source,int mode) {
  if (!chartSession_ || !repositoryMetadata_) return;
  const auto previousLongNoteMode = context.settings.selectedLnMode;
  context.settings.selectedLnMode=long_note_mode::idFromValue(mode);
  context.settings.skinModeFilterName="ALL"; context.settings.skinDifficultyFilterName="ALL";
  (void)context.saveSettings();
  cancelDirectoryLoad();
  if (previousLongNoteMode != context.settings.selectedLnMode) {
    // Discard already loaded table/level rows projected for the previous mode.
    reloadLibrary(false);
  } else {
    bars_.configure({.modeFilter="ALL",.difficultyFilter="ALL",.sortId=context.settings.skinSortId});
  }
  if (source.kind==folder_goals::SourceKind::Directory) {
    // Open folder is a fresh navigation target, not another copy of an existing
    // transient directory whose provider is keyed by the same stable ID.
    while(bars_.close()) {}
    auto path=std::filesystem::path(utf8_to_path_t(source.identity)); chart_storage_identity::ToAbsolutePath(path);
    MusicSelectBar directory{.id={"folder-goal:"+source.identity},.kind=skin::MusicSelectBarKind::Folder,
        .title=source.name,.directoryPath=path,.presentation={.kind=skin::MusicSelectBarKind::Folder,.title=source.name,.exists=true},
        .selectable=true,.sortable=true};
    (void)restoreGoalDirectory(directory);
  } else {
    int tableId=0;
    for(const auto &table:repositoryMetadata_->tables) if(table.info.sourceUrl==source.identity) {tableId=table.info.id;break;}
    if (!tableId) return;
    while(bars_.close()) {}
    if (!bars_.select({"table:"+std::to_string(tableId)})) return;
    auto view=bars_.readView(); auto directory=view.rowAt(view.selectedIndex);
    if (!openDirectory(directory)) return;
    if (source.kind==folder_goals::SourceKind::Level && bars_.select({"hash:table:"+std::to_string(tableId)+":"+source.level})) {
      view=bars_.readView(); directory=view.rowAt(view.selectedIndex); (void)openDirectory(directory);
    }
    syncResolvedFilters();
  }
  selectedBarMoved();
}
