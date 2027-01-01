#pragma once
#include "../goals/GoalPacemaker.h"
#include "../i18n/Localization.h"

#include "MusicSelectToolbarView.h"
#include "MusicSelectSoundRoots.h"
#include "MainMenuPlayOptionsModal.h"
#include "MainMenuProfileSelections.h"
#include "ReplayRecordsModal.h"
#include "ReplayRecordTask.h"
#include "CourseRecordActions.h"
#include "RecordFileActions.h"
#include "ArchiveUnzipModal.h"
#include "FindBmsModal.h"
#include "TasksModal.h"
#include "ChartReadmeModal.h"
#include "../ReplayVideoExportTypes.h"
#include "../replay/ReplayExportJob.h"
#include "Scene.h"
#include "../goals/FolderGoalStatusIndex.h"
#include "../goals/GoalRecommendationIndex.h"
#include "../audio/SkinSystemSoundService.h"
#include "../music_select/MusicSelectBarManager.h"
#include "../music_select/MusicSelectFolderStatusLoader.h"
#include "../music_select/MusicSelectDirectoryLoader.h"
#include "../music_select/MusicSelectDirectoryRequest.h"
#include "../music_select/MusicSelectEventController.h"
#include "../music_select/MusicSelectInputBindingAdapter.h"
#include "../music_select/MusicSelectInputProcessor.h"
#include "../music_select/MusicSelectExternalActions.h"
#include "../music_select/MusicSelectPreview.h"
#include "../audio/PreviewStreamPlayer.h"
#include "../audio/PagedPreviewSource.h"
#include "../audio/DecodedAssetCache.h"
#include "../music_select/MusicSelectRanking.h"
#include "../music_select/MusicSelectRepositoryProjection.h"
#include "../music_select/MusicSelectAssignmentFolders.h"
#include "../music_select/MusicSelectSearchHistory.h"
#include "../ir/IrRankingModels.h"
#include "../ir/IrExternalUrlService.h"
#include "../repositories/ScoreRepositoryModels.h"
#include "../skin/GameplaySkinActivationRequest.h"

// Frame and event value types are shared with the non-Lua selector code.
#include "../skin/beatoraja/MusicSelectSkinSession.h"

#include <chrono>
#include <array>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <vector>

namespace ir { class IrRankingModal; }

class BlockingOverlayView;
class ContextMenuView;
struct OverlayAnchor;
class OverlayPortal;
class DecideLoadingOverlay;
struct CoursePlaySession;
struct StartOptions;
class ChartPreloadWorker;
class ResultRecordListView;
class TextInputBox;
class TextView;
struct SkinGameplayChartGraphState;
class MusicSelectScene final : public Scene {
public:
  // Authored skins may animate independently of playback or input.
  bool needsContinuousPresentation() const override { return true; }
  MusicSelectScene(ApplicationContext &,
                   skin::GameplaySkinActivationRequest);
  ~MusicSelectScene() override;

  void launchCourseStage(std::shared_ptr<CoursePlaySession> session,
                         const ChartMetaRecord &record, bool reminderSkipped);
  bool controlNavigationEnabled() const override { return !launching_; }
  bool requiresExplicitControlFocus() const override { return !failed_ && !selectorInputBlocked(); }
  void appendNavigationRoots(std::vector<View *> &roots) override {
    if (!requiresExplicitControlFocus()) Scene::appendNavigationRoots(roots);
    else if (toolbar_) roots.push_back(toolbar_);
  }
  void onInputQueueOverflow() override;
  void init() override;
  bool canPrepareForStorageMaintenance(std::string &error) override;
  bool prepareForStorageMaintenance(std::string &error) override;
  void onPause() override;
  void onResume() override;
  void onLanguageChanged() override;
  void onPresentationOrientationChanged() override;
  bool presentationSkinRefreshPending = false;
  void onApplicationBackgroundChanged(bool background) override;
  void onMemoryPressure() override;
  EventHandleResult handleEvents(SDL_Event &) override;
  void update(float) override;
  void renderScene() override;
  void cleanupScene() override;

protected:
  bool renderViewBeforeScene(const View *) const override { return false; }

private:
  void configureSoundServices();
  void publishPreviewGains();
  void reloadLibrary(bool preserveDirectory = true);
  void openKomboAssignment(const std::string &id);
  void openChartGoals(std::optional<ChartMetaRecord> initial = {}, bool recommendations = false);
  void openChartGoalForSelection();
  std::optional<folder_goals::Source> folderGoalSource(const MusicSelectBar &) const;
  void openFolderGoals(const folder_goals::Source &);
  void applyFolderGoalSelection(const folder_goals::Source &,int);
  std::optional<std::pair<folder_goals::Source,int>> pendingFolderGoalSelection_;
  std::string pendingFolderGoalProfile_;
  void resumeGoalNavigation();
  void queueGoalSelection(const ChartMetaRecord &, int mode, const std::string &profile);
  std::string goalPacemakerLabel() const;
  mutable chart_goals::PacemakerCache goalPacemakerCache_;
  void applyGoalSelection(const ChartMetaRecord &, int mode);
  bool restoreGoalDirectory(const MusicSelectBar &);
  std::optional<std::pair<ChartMetaRecord, int>> pendingGoalSelection_;
  std::string pendingGoalProfile_;
  std::string pendingGoalsOverviewProfile_;
  std::string pendingKomboAssignment_;
  void syncResolvedFilters();
  [[nodiscard]] std::int64_t elapsedMicros() const;
  void selectedBarMoved();
  void updateRanking();
  void setRanking(MusicSelectRankingSnapshot);
  void setPanelState(int);
  skin::MusicSelectSkinFrame makeFrame() const;
  void consumeActions();
  void consumeLogicalInput();
  void refreshRepositoryRevisions();
  [[nodiscard]] bool selectorInputBlocked() const;
  void resetLogicalInput();
  void applyInputAction(const MusicSelectInputAction &);
  void startInputListening();
  void stopInputListening();
  void executeEvent(const skin::MusicSelectSkinAction &,
                    MusicSelectEventSource source = MusicSelectEventSource::Skin);
  void launchSelected(bool autoplay = false, bool practice = false);
  void resetFailedLaunch(std::uint64_t generation);
  void startArchiveUnzip(const ChartMetaRecord &record);
  void tryCompletePendingPreloadLaunch();
  void launchCourse(const MusicSelectBar &, bool autoplay);
  void launchSelectedDirectoryAutoplay();
  void startPreloadForSelection();
  void cancelBrowsingPreload();
  [[nodiscard]] bool canReusePreloadLocked(const ChartMetaRecord &) const;
  void stopPreloadWorker();
  void suspendForDecide();
  void showDecideOverlay(const ChartMetaRecord &record, bool autoplay,
                         const std::shared_ptr<CoursePlaySession> &course = {});
  void startPreparedChart(std::unique_ptr<bms_parser::Chart> chart, StartOptions options);
  bool advanceDecideOverlay();
  void cancelDecideLaunch();
  void hideDecideOverlay();
  [[nodiscard]] std::unique_ptr<bms_parser::Chart> takePreloadedChart(
      const ChartMetaRecord &,
      play_options::PlayOptionReplayInfo &, int &lnMode);
  void launchSelectedReplay(int slot);
  void launchCourseReplay(const MusicSelectBar &, int slot,
                          const MusicSelectBarManagerReadView &);
  void changeSelectedFavorite(bool song, int direction);
  void openSelected();
  [[nodiscard]] bool openDirectory(const MusicSelectBar &);
  [[nodiscard]] bool loadDirectoryChildren(const MusicSelectBar &);
  void requestDirectoryLoad(const MusicSelectBar &, bool autoplay = false);
  void launchDirectoryAutoplay(const MusicSelectBar &);
  void applyDirectoryLoads();
  void cancelDirectoryLoad();
  void suspendDirectoryLoad();
  void continueDirectoryRestore();
  void showDirectoryStatus(i18n::Text);
  void requestFolderStatus(const MusicSelectBarManagerReadView &);
  bool openSameFolder(bool notifySelection = true);
  void copySelectedHash(bool sha256);
  void closeDirectory();
  void buildSearchPrompt();
  void showSearchPrompt();
  void hideSearchPrompt();
  void search(std::string text);
  void enterError(std::vector<skin::SkinDiagnostic>);
  void buildErrorView();
  void openChartViewer();
  void openChartRecords();
  void openRankings();
  void closeRankings();
  void updateRankingsModal();
  [[nodiscard]] std::optional<ir::IrRankingRequest> selectedRankingRequest() const;
  void revealChart();
  void ensureToolbarContextMenu();
  void openToolbarMenu(MusicSelectToolbarControl control);
  [[nodiscard]] OverlayAnchor toolbarControlAnchor(MusicSelectToolbarControl control) const;
  void revealSelectedChartInFileManager();
  void openSelectedReadme();
  [[nodiscard]] OverlayAnchor revealChartAnchor() const;
  void openMusicPlayer();
  void refreshTaskNotifications();
  void openTasks();
  void openDownload();
  bool canDownloadSelectedChart() const;
  bool toolbarControlAvailable(MusicSelectToolbarControl control) const;
  void refreshToolbarAvailability();
  void refreshToolbarGoal();
  std::string toolbarGoalKey_;
  folder_goals::StatusIndex toolbarFolderGoals_;
  chart_goals::RecommendationIndex toolbarGoalRecommendations_;
  void openPlayOptions();
  void openIrUploads();
  void openKombo();
  void openSettings();
  void syncToolbar();
  void persistToolbar(MusicSelectToolbarState);
  [[nodiscard]] PlayOptionsPanelState playOptionsState() const;
  void updatePlayOptions(
      const std::function<void(main_menu_profile::Selections &)> &);
  void refreshPlayOptionsModal();
  ReplayRecordsModalCallbacks makeRecordsModalCallbacks();
  std::vector<ResultRecordSummary>
  loadRecordsForSelector(const ChartMetaRecord &);
  void launchChartReplay(const ChartMetaRecord &,
                         const ModernChartResultRecord &, bool ghostBattle = false);
  void launchChartGhostBattle(const ChartMetaRecord &,
                              const ModernChartResultRecord &);
  void recallChartResult(const ChartMetaRecord &,
                         const ModernChartResultRecord &);
  void launchCourseReplay(const ChartMetaRecord &,
                          const ModernCourseResultRecord &);
  bms_parser::ChartMeta autoPlayMetaForSelection(const ChartMetaRecord &) const;
  void launchAutoPlay(const ChartMetaRecord &);
  bool beginRecordsExport(const std::string &title);
  void launchChartReplayExport(const ChartMetaRecord &,
                               const ModernChartResultRecord &,
                               ReplayVideoExportOptions);
  void launchCourseReplayExport(const ModernCourseResultRecord &,
                                ReplayVideoExportOptions);
  void launchAutoPlayExport(const ChartMetaRecord &,
                            ReplayVideoExportOptions);
  void applyRecordsExportProgress();
  void updateReplayExportProgress() override { applyRecordsExportProgress(); }
  void applyRecordsExportResult();
  void showTasksModal(bool downloads = false);
  void refreshTasksModal(bool force = false);
  [[nodiscard]] std::string tasksModalTextSnapshot() const;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  [[nodiscard]] bool
  activateSkin(skin::GameplaySkinActivationRequest);
  [[nodiscard]] bool reactivateSkinAfterSettings();
  void buildSkinLoadingView();
  void finalizeSkinPreparationIfReady();
  void cancelSkinPreparation();
  void updateSelectedChartAnalysis();
  void cancelSelectedChartAnalysis();
  [[nodiscard]] TextInputBox *skinTextInputForSize(int);
  void beginSkinTextEditing(
      const skin::MusicSelectSkinPointerResult::StringFocus &);
  void commitSkinTextEditing(const std::string &);
  void applySkinPointerResult(
      const skin::MusicSelectSkinPointerResult &, MusicSelectPointerOrigin);
  [[nodiscard]] bool queueSkinPointerEvent(SDL_Event &);
#endif

  skin::GameplaySkinActivationRequest activationRequest_;
  std::string selectedSkinPath_;
  std::optional<ChartRepository::Session> chartSession_;
  std::shared_ptr<const ScoreBestCache> scoreCache_;
  std::unique_ptr<MusicSelectFolderStatusLoader> folderStatusLoader_;
  std::unique_ptr<MusicSelectDirectoryLoader> directoryLoader_;
  std::optional<MusicSelectDirectoryRequest> directoryRequest_;
  std::vector<MusicSelectBarId> restoreDirectories_;
  std::vector<MusicSelectBar> restoreDirectoryBars_;
  std::optional<MusicSelectBarId> restoreSelection_;
  TextView *directoryStatus_ = nullptr;
  i18n::Text directoryStatusMessage_;
  std::optional<std::uint64_t> folderStatusRowsRevision_;
  std::optional<std::chrono::steady_clock::time_point> folderStatusRetryAt_;
  std::shared_ptr<const ScoreClearRankCache> clearRankCache_;
  PlayerScoreHistorySnapshot playerHistory_;
  RecentScoreImprovements recentScoreImprovements_;
  bool recentScoreImprovementsLoaded_ = false;
  std::shared_ptr<const MusicSelectRepositoryMetadata> repositoryMetadata_;
  kombo::Day assignmentDay_;
  kombo::DayId assignmentDayId_ = 0;
  std::optional<std::vector<MusicSelectAssignmentChart>> assignmentCharts_;
  MusicSelectBarManager bars_{{}, {}, true};
  MusicSelectInputProcessor inputProcessor_{{}};
  replay::ReplayExportJob recordsExportJob_;
  MusicSelectPreviewController previewController_;
  audio::PreviewStreamPlayer chartPreviewPlayer_;
  const std::shared_ptr<audio::LivePreviewGains> previewGains_ =
      std::make_shared<audio::LivePreviewGains>(audio::PagedPreviewGains{});
  bool playChartPreview(const std::filesystem::path &path, bool highlight,
                        const std::shared_ptr<std::atomic_bool> &cancelled,
                        std::stop_token stop);
  MusicSelectSoundRoots soundRoots_;
  std::unique_ptr<MusicSelectPreviewAudioService> previewAudio_;
  std::unique_ptr<skin::SkinSystemSoundService> systemSound_;
  std::string soundSetPath_;
  std::string soundSetBookmark_;
  // The launch parse runs off the UI thread so a large archive chart does not
  // freeze the selector between Start and the gameplay scene. Completion is
  // published on the next deferred pass.
  std::atomic_bool launchCancelled_{false};
  std::uint64_t launchGeneration_ = 0;
  std::jthread launchThread_;
  // Background preload of the selected chart's parse + jukebox load so Start
  // is near-instant even for a heavy archive chart. A single worker thread
  // lives for the scene and processes the latest selection request (debounced
  // and latest-wins), so scrolling never joins a previous in-flight load on
  // the UI thread.
  ChartPreloadWorker *preloadWorker_ = nullptr;
  mutable std::mutex preloadMutex_;
  std::unique_ptr<bms_parser::Chart> preloadedChart_;
  std::shared_ptr<audio::DecodedAssetCache> preloadedPreviewCache_;
  std::filesystem::path preloadedPath_;
  std::string preloadedHash_;
  std::uint64_t preloadedRevision_ = 0;
  // When Start is pressed while the preload worker is still loading the same
  // chart, keep the worker running and launch from its result instead of
  // stopping it and re-doing parse + jukebox from scratch.
  struct PendingPreloadLaunch {
    ChartMetaRecord record;
    bool autoplay = false;
    bool practice = false;
    std::uint64_t revision = 0;
  };
  std::optional<PendingPreloadLaunch> pendingLaunch_;
  MusicSelectSearchHistory searchHistory_;
  std::unique_ptr<MusicSelectInputBindingAdapter> inputBindingAdapter_;
  std::uint64_t inputSubscription_ = 0;
  std::uint64_t inputDeviceSubscription_ = 0;
  std::uint64_t libraryRevision_ = 0;
  std::uint64_t scoreRevision_ = 0;
  std::uint64_t frameSerial_ = 0;
  int sortIndex_ = 0;
  int panelState_ = 0;
  int selectedReplay_ = -1;
  int currentRivalIndex_ = -1;
  std::int64_t songBarChangeMicros_ = 0;
  struct CachedRanking {
    MusicSelectRankingSnapshot snapshot;
    std::int64_t updatedUnixMillis = 0;
  };
  MusicSelectRankingSnapshot ranking_;
  std::optional<ir::IrRankingRequest> rankingRequest_;
  std::map<std::string, CachedRanking, std::less<>> rankingCache_;
  std::string rankingCacheKey_;
  std::uint64_t rankingGeneration_ = 0;
  std::unique_ptr<ir::IrExternalUrlService> irExternalUrlService_;
  std::uint64_t irExternalUrlGeneration_ = 0;
  std::uint64_t rankingRevision_ = 0;
  std::uint64_t irAccountEvidenceRevision_ = 0;
  std::uint64_t irRankingEvidenceRevision_ = 0;
  std::int64_t rankingLoadAtMicros_ = -1;
  int rankingOffset_ = 0;
  std::array<std::optional<std::int64_t>, 3> rankingTimerMicros_{};
  std::optional<std::int64_t> startInputMicros_;
  std::array<std::optional<std::int64_t>, 6> panelOnMicros_{};
  std::array<std::optional<std::int64_t>, 6> panelOffMicros_{};
  std::chrono::steady_clock::time_point started_;
  std::vector<skin::SkinDiagnostic> diagnostics_;
  MusicSelectToolbarView *toolbar_ = nullptr;
  std::unique_ptr<ContextMenuView> revealContextMenu_;
  BlockingOverlayView *searchOverlay_ = nullptr;
  TextInputBox *searchInput_ = nullptr;
  View *modalLayer_ = nullptr;
  OverlayPortal *modalOverlayPortal_ = nullptr;
  std::unique_ptr<MainMenuPlayOptionsModal> playOptionsModal_;
  std::unique_ptr<ReplayRecordsModal> recordsModal_;
  std::unique_ptr<ir::IrRankingModal> rankingsModal_;
  std::optional<MusicSelectBar> recordsCourse_;
  ReplayRecordTask recordsTask_;
  std::unique_ptr<RecordFileActions> recordFileActions_;
  std::string recordsDiagnostic_;
  std::unordered_map<std::string, std::uint64_t> recordsIrRevisions_;
  std::uint64_t recordsIrAccountRevision_ = 0;
  std::uint64_t recordsIrReconciliationRevision_ = 0;

  bool beginRecordsOperation(bool resultRecall);
  void startRecordsWork(ReplayRecordTask::Work work, std::string fallback);
  void finishRecordsLoading();
  void finishRecordsFailure(const std::string &diagnostic);
  void publishRecordsDiagnostic(const std::string &diagnostic) const;
  std::optional<course_records::CurrentCourseSelection> currentRecordsCourseSelection(
      const result_persistence::ModernCourseResult &result) const;
  void recallCourseResult(const ModernCourseResultRecord &modern, bool retrySameAllowed);
  void recallRemoteResult(IrRemoteRecordId identity, std::string stableKey);
  void uploadRecord(const ModernChartResultRecord &modern);
  void shareRecord(const replay::ReplayFileActionRequest &request);
  void removeRecord(const replay::ReplayFileActionRequest &request);
  void updateRecordServices();

  std::unique_ptr<ArchiveUnzipModal> archiveUnzipModal_;
  std::unique_ptr<FindBmsModal> findBmsModal_;
  std::unique_ptr<TasksModal> tasksDialog_;
  std::unique_ptr<ChartReadmeModal> readmeModal_;
  BlockingOverlayView *tasksModal_ = nullptr;
  TextView *tasksModalText_ = nullptr;
  DecideLoadingOverlay *decideOverlay_ = nullptr;
  std::uint64_t displayedTasksRevision_ = 0;
  std::uint64_t displayedTaskProgressRevision_ = 0;
  View *errorView_ = nullptr;
  bool failed_ = false;
  bool launching_ = false;
  bool sceneActive_ = false;
  bool reactivateSkinOnResume_ = false;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  struct SkinActivationIdentity {
    skin::SkinProfileId profileId;
    skin::SkinEntryId entry;
    std::string revisionDigest;
    std::filesystem::path revisionRoot;
    skin::EntryProfileSettings configuration;
    std::string configurationDigest;
    skin::ViewportSettings viewport;
    skin::SkinSafetyLevel safetyLevel;
    player_settings::PresentationOrientation orientation;
    bool operator==(const SkinActivationIdentity &) const = default;
  };
  std::optional<SkinActivationIdentity> activeSkinIdentity_;
  std::unique_ptr<skin::MusicSelectSkinSession> skinSession_;
  std::optional<UiLogicalPoint> skinPointerUiPosition_;
  std::future<skin::MusicSelectSkinSessionPreparationResult>
      skinPreparation_;
  std::stop_source skinPreparationStop_;
  View *skinLoadingView_ = nullptr;
  struct SelectedChartAnalysis {
    std::uint64_t generation = 0;
    std::atomic_bool cancelled{false};
    std::atomic_bool finished{false};
    std::mutex mutex;
    std::shared_ptr<const SkinGameplayChartGraphState> result;
  };
  std::shared_ptr<SelectedChartAnalysis> selectedChartAnalysis_;
  std::uint64_t selectedChartAnalysisGeneration_ = 0;
  std::shared_ptr<const SkinGameplayChartGraphState>
      selectedChartInformation_;
  bool selectedChartAnalysisStarted_ = false;
  TextInputBox *skinTextInput_ = nullptr;
  std::map<int, TextInputBox *> skinTextInputs_;
  std::optional<skin::SkinStringWriterId> activeSkinStringWriter_;
  MusicSelectTouchGesture skinTouchGesture_;
#endif
};
