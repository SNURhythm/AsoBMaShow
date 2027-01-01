#pragma once
#include "../goals/GoalPacemaker.h"
#include "../i18n/Localization.h"
#include "../BmsSearchService.h"
#include "../ChartLibraryScanner.h"
#include "../library/ChartLibraryPlatform.h"
#include "../library/ChartLibraryTaskService.h"
#include "../view/RecyclerView.h"
#include "ChartFilterSortPanelView.h"
#include "Scene.h"
#include "../repositories/ChartMetaPageCache.h"
#include "../repositories/ChartRepository.h"
#include "../repositories/ReplayRepository.h"
#include "../ReplayRecordFilters.h"
#include "../ResultRecordSummary.h"
#include "../ReplayVideoExportTypes.h"
#include "../replay/ReplayExportJob.h"
#include "../replay/BeatorajaReplayPath.h"
#include "../PlatformDocumentHandoff.h"
#include "../replay/ReplayFileActionSelection.h"
#include "../repositories/ScoreRepository.h"
#include "../goals/FolderGoalStatusIndex.h"
#include "../goals/GoalRecommendationIndex.h"
#include "../ir/IrRankingModal.h"
#include "../ThreadCompat.h"
#include "../path.h"
#include "../view/ImageView.h"
#include "../view/ContextMenuView.h"
#include "../view/ResultRecordListView.h"
#include "../view/TextInputBox.h"
#include "../view/TextView.h"
#include "../view/UiTheme.h"
#include <filesystem>
#include <deque>
#include <functional>
#include <future>
#include <thread>
#include <unordered_set>
#include <vector>
#include "../targets.h"
#include "../audio/Jukebox.h"
#include "../audio/PreviewStreamPlayer.h"
#include "../audio/DecodedAssetCache.h"
#include "../video/VideoPlayer.h"
#include "MainMenuLibrary.h"
#include "../music_select/MusicSelectAssignmentFolders.h"
#include "MainMenuPlayOptionsModal.h"
#include "MainMenuProfileSelections.h"
#include "ReplayRecordsModal.h"
#include "CourseRecordActions.h"
#include "RecordFileActions.h"
#include "ReplayRecordTask.h"
#include "FindBmsModal.h"
#include "TasksModal.h"
#include "ChartReadmeModal.h"
#include "ArchiveUnzipModal.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

class Button;
class ChartDetailsView;
class DropdownView;
class OverlayPortal;
class BlockingOverlayView;
class DecideLoadingOverlay;
class MainMenuPreviewController;
class MusicPlayerScene;
class IrUploadsScene;
class KomboScene;
class PlayOptionsPanelView;
class NewcomerTutorialView;
class ScrollView;
struct CoursePlaySession;
struct StartOptions;
class View;

struct MainMenuParseLogRow {
  std::uint64_t id = 0;
  std::string text;
};

class MainMenuScene : public Scene {
public:
  bool usesResponsiveMenuCanvas() const override { return true; }
  bool needsContinuousPresentation() const override;
  explicit MainMenuScene(ApplicationContext &context, bool showTutorial = false);
  ~MainMenuScene() override;
  void init() override;
  bool canPrepareForStorageMaintenance(std::string &error) override;
  bool prepareForStorageMaintenance(std::string &error) override;
  void onPause() override;
  void onInputQueueOverflow() override;
  void onResume() override;
  void onLanguageChanged() override;
  void onPresentationOrientationChanged() override;
  bool presentationSkinRefreshPending = false;
  void queueSelectedSkinHandoff();
  void onApplicationBackgroundChanged(bool background) override;
  EventHandleResult handleEvents(SDL_Event &event) override;
  bool controlNavigationEnabled() const override;
  void appendNavigationRoots(std::vector<View *> &roots) override;

  void update(float dt) override;
  void renderScene() override;
  void cleanupScene() override;

private:
  enum class Tab { Play, Course, Music, Ir, Kombo };
  Tab activeTab_ = Tab::Play;
  Tab selectorTab_ = Tab::Play;
  std::unique_ptr<MusicPlayerScene> musicTab_;
  std::unique_ptr<IrUploadsScene> irTab_;
  std::unique_ptr<KomboScene> komboTab_;
  bool restoringTabSelection_ = false;
  std::optional<Tab> pendingTab_;
  std::future<void> tabPreviewStop_;
  View *tabLoadingOverlay_ = nullptr;
  bool selectorTabActive() const;
  enum class LaunchMode { Play, Practice, Autoplay };
  bool selectorCommand(const MusicSelectInputAction &, View *focused);
  std::optional<replay::ReplayPathIdentity> selectedReplaySlot_;
  bool selectReplaySlot(const ChartMetaRecord &, bool advance);
  bool playSelectedReplay(const ChartMetaRecord &);
  void installNavigationExtensions();
  bool navigateLibrary(NavigationAction action, int count, View *focused);
  bool navigateSelector(const MusicSelectInputAction &, View *focused);
  int browseFolderIndex() const;
  void focusFolder(int index);
  void focusSongs(bool searchSubmitted = false);
  void clearSearch();
  void browseFolder(int index, bool back);
  void activateSelection(LaunchMode mode = LaunchMode::Play);
  std::string browseFolderKey_;
  Scene *activeUtilityTab() const;
  void selectTab(Tab tab);
  void openKomboAssignment(const std::string &id);
  void openChartGoals(std::optional<ChartMetaRecord> initial = {}, std::optional<int> mode = {}, bool recommendations = false);
  void openChartGoal(const ChartMetaRecord &record);
  void openFolderGoals(std::optional<folder_goals::Source> source = {});
  void applyFolderGoalSelection(const folder_goals::Source &,int);
  std::optional<std::pair<folder_goals::Source,int>> pendingFolderGoalSelection_;
  std::string pendingFolderGoalProfile_;
  chart_goals::Index chartGoalIndex;
  chart_goals::RecommendationIndex chartGoalRecommendations;
  std::vector<std::string> chartGoalHashes;
  void resumeGoalNavigation();
  void queueGoalSelection(const ChartMetaRecord &, int mode, const std::string &profile);
  std::string goalPacemakerLabel() const;
  mutable chart_goals::PacemakerCache goalPacemakerCache_;
  void applyGoalSelection(const ChartMetaRecord &, int mode);
  std::optional<std::pair<ChartMetaRecord, int>> pendingGoalSelection_;
  std::string pendingGoalProfile_;
  void completeTabSwitch(Tab tab);
  bool applyPendingTabSwitch();
  void cancelPendingTabSwitch();
  void refreshTabPresentation();
  bool renderViewBeforeScene(const View *view) const override;
  bool showTutorial_ = false;
  bool libraryDrawerOpen_ = false;
  bool moreActionsOpen_ = false;
  bool searchFocused_ = false;
  bool searchPointerDown_ = false;
  double searchScrollBeforeFocus_ = 0;
  double searchScrollAfterFocus_ = 0;
#if TARGET_OS_ANDROID
  Uint64 nextKeyboardCheck_ = 0;
#endif
  NewcomerTutorialView *tutorial_ = nullptr;
  Button *addFolderButton_ = nullptr;
  ScrollView *tutorialRightScroll_ = nullptr;
  View *detailsContent_ = nullptr;
  View *detailsControlsContent_ = nullptr;
  ScrollView *detailsControlsScroll_ = nullptr;
  void buildTutorial();
  std::optional<ChartRepository::Session> chartSession;
  std::atomic_bool willStart = false;
  std::shared_ptr<bms_parser::Chart> selectedChart;
  mutable std::mutex selectedChartMutex;
  std::atomic_bool selectedChartMediaReady = false;
  std::atomic_bool selectedChartReusableForStart = false;

  // Preview chart loading runs on the shared ChartPreloadWorker (single
  // scene-lifetime thread, debounced and latest-wins) so a selection change
  // never spawns or joins a per-selection thread on the UI thread.
  audio::PreviewStreamPlayer previewPlayer_;
  std::unique_ptr<class MusicSelectPreviewFilePlayer> previewFilePlayer_;
  std::shared_ptr<audio::DecodedAssetCache> previewDecodedAssets_;
  void updatePreviewVisuals();
  // Guarded by previewVisualsMutex; full gameplay owns visuals after stop.
  bool previewVisualsLoaded_ = false;
  std::optional<std::uint64_t> previewVisualPositionFrames_;
  // Mutations take the load lock before the visual lock. UI clock updates
  // take only the visual lock, including during background audio preparation.
  std::mutex previewJukeboxLoadMutex;
  std::mutex previewVisualsMutex;
  std::unique_ptr<MainMenuPreviewController> previewWorker_;
  ReplayRecordTask replayLoadTask_;
  bool prioritizeVisibleArtworkBindings = false;
  bool replayResultRecallInProgress = false;
  bool replayIrUploadInProgress = false;
  std::unordered_map<std::string, std::uint64_t> replayIrObservedRevisions;
  std::atomic_bool tasksModalOpenRequested = false;
  using LibraryTaskStatus = chart_library_tasks::TaskStatus;
  using LibraryTaskInfo = chart_library_tasks::TaskInfo;
  using LibraryTaskProgressSnapshot = chart_library_tasks::ProgressSnapshot;
  std::uint64_t displayedLibraryTasksRevision = 0;
  std::uint64_t displayedLibraryProgressRevision = 0;
  struct SelectedChartRandomInfo {
    std::optional<unsigned int> seed;
    std::optional<std::string> prng;
    std::optional<std::vector<int>> values;
  };
  struct LibraryFolderItem {
    enum class Type {
      AllSongs,
      Assignments,
      Favorites,
      Goals,
      SolidArchives,
      DifficultyTable,
      DifficultyLevel,
      DifficultyClearMark,
      CoursesRoot,
      CourseTable,
      CourseGroup,
      Course
    };

    std::string key;
    std::string label;
    Type type = Type::AllSongs;
    int depth = 0;
    int count = -1;
    int tableId = 0;
    std::string tableLevel;
    bool exactTableLevel = false;
    int courseId = 0;
    std::string courseKey;
    int courseTableId = 0;
    std::string courseGroupName;
    std::string courseConstraintJson;
    int clearRank = kNoClearTypeRank;
    int clearMarkRank = kNoClearTypeRank;
    bool clearMarkFolder = false;
    bool expandable = false;
    bool expanded = false;
    bool sectionHeader = false;
  };

  struct SelectorTabState {
    LibraryFolderItem folder;
    std::optional<ChartMetaRecord> selected;
    std::optional<std::filesystem::path> temporaryFolder;
    bool temporaryFolderRecursive = false;
    std::string search;
    float songScroll = 0;
    float folderScroll = 0;
  };
  std::array<SelectorTabState, 2> selectorStates_;

  RecyclerView<ChartMetaRecord> *recyclerView = nullptr;
  ChartMetaRecord recommendedGoalsRow_;
  RecyclerView<LibraryFolderItem> *folderRecyclerView = nullptr;
  struct LibraryFolderMetadataCache {
    bool valid = false;
    std::uint64_t libraryRevision = 0;
    int allSongCount = 0;
    int favoriteCount = 0;
    int solidArchiveCount = 0;
    std::vector<DifficultyTableInfo> tables;
    std::unordered_map<int, std::vector<DifficultyLevelInfo>> levelsByTable;
    std::vector<DifficultyCourseTableInfo> courseTables;
    std::unordered_map<int, std::vector<DifficultyCourseGroupInfo>>
        courseGroupsByTable;
    std::unordered_map<std::string, std::vector<DifficultyCourseInfo>>
        coursesByGroup;
  };
  struct ChartListPageCache {
    int totalCount = 0;
    BoundedPageCache<ChartMetaRecord> pageCache;
    std::optional<ChartMetaRecord> leadingRecord;
    std::vector<ChartMetaRecord> randomRecords;
    [[nodiscard]] int leadingCount() const {
      return static_cast<int>(randomRecords.size()) + (leadingRecord ? 1 : 0);
    }
    [[nodiscard]] int randomRecordIndex(const ChartMetaRecord &record) const {
      for (std::size_t i = 0; i < randomRecords.size(); ++i) {
        if (record.randomSelect == randomRecords[i].randomSelect) return static_cast<int>(i);
      }
      return -1;
    }
    void reset(ChartRepository::Session &chartSession,
               const ChartMetaQuery &chartQuery, int count,
               std::optional<ChartMetaRecord> leading = std::nullopt,
               std::vector<ChartMetaRecord> random = {});
    void releasePages();
    void clear();
    [[nodiscard]] const ChartMetaRecord &get(int index) const;
  };
  ChartListPageCache chartListCache;
  View *rootLayout = nullptr;
  OverlayPortal *overlayPortal = nullptr;
  DecideLoadingOverlay *decideOverlay_ = nullptr;
  std::unique_ptr<ContextMenuView> revealContextMenu;
  std::unique_ptr<ContextMenuView> selectorContextMenu_;
  std::unique_ptr<ReplayRecordsModal> recordsModal_;
  ImageView *jacketView = nullptr;
  ChartDetailsView *chartDetailsView_ = nullptr;
  TextInputBox *searchBox = nullptr;
  ChartFilterPanelView *chartFilterPanel = nullptr;
  ChartSortPanelView *chartSortPanel = nullptr;
  Button *chartFilterButton = nullptr;
  TextView *chartFilterButtonText = nullptr;
  Button *chartSortButton = nullptr;
  TextView *chartSortButtonText = nullptr;
  Button *startButton = nullptr;
  View *primaryActionSlot_ = nullptr;
  bool unzipButtonAvailable_ = false;
  bool findBmsButtonAvailable_ = false;
  Button *rankingsButton = nullptr;
  TextView *rankingsButtonText = nullptr;
  std::unique_ptr<ir::IrRankingModal> rankingsModal;
  View *chartActionsRow = nullptr;
  Button *revealButton = nullptr;
  View *replayButtonSlot = nullptr;
  Button *replayButton = nullptr;
  View *findBmsButtonSlot = nullptr;
  Button *findBmsButton = nullptr;
  TextView *findBmsButtonText = nullptr;
  View *unzipButtonSlot = nullptr;
  Button *unzipButton = nullptr;
  TextView *unzipButtonText = nullptr;
  Button *parseLogButton = nullptr;
  Button *tasksButton = nullptr;
  TextView *tasksCountBadge = nullptr;
  TextView *replayButtonText = nullptr;
  TextView *startButtonText = nullptr;
  View *playOptionsModalRoot = nullptr;
  std::unique_ptr<MainMenuPlayOptionsModal> playOptionsModal;
  View *parseLogModalRoot = nullptr;
  View *musicModalRoot = nullptr;
  View *tasksModalRoot = nullptr;
#if TARGET_OS_ANDROID
  View *fileActionsModalRoot_ = nullptr;
  View *fileActionsPanel_ = nullptr;
  View *folderImportPanel_ = nullptr;
  View *computerImportPanel_ = nullptr;
#endif
  std::unique_ptr<ArchiveUnzipModal> archiveUnzipModal_;
  RecyclerView<MainMenuParseLogRow> *parseLogRecyclerView = nullptr;
  TextView *parseLogExportStatusText = nullptr;
  Button *parseLogExportButton = nullptr;
  TextView *parseLogExportButtonText = nullptr;
  Button *parseLogCloseButton = nullptr;
  TextView *parseLogCloseButtonText = nullptr;
  TextView *musicTrackText = nullptr;
  TextView *musicStatusText = nullptr;
  TextView *musicPlaylistText = nullptr;
  Button *musicSelectedButton = nullptr;
  Button *musicAddSelectedButton = nullptr;
  Button *musicRemoveSelectedButton = nullptr;
  Button *musicPlaylistButton = nullptr;
  Button *musicClearPlaylistButton = nullptr;
  Button *musicRandomButton = nullptr;
  Button *musicPreviousButton = nullptr;
  Button *musicSeekBackwardButton = nullptr;
  Button *musicPlayPauseButton = nullptr;
  Button *musicSeekForwardButton = nullptr;
  Button *musicNextButton = nullptr;
  Button *musicStopButton = nullptr;
  Button *musicCloseButton = nullptr;
  TextView *musicSelectedButtonText = nullptr;
  TextView *musicAddSelectedButtonText = nullptr;
  TextView *musicRemoveSelectedButtonText = nullptr;
  TextView *musicPlaylistButtonText = nullptr;
  TextView *musicClearPlaylistButtonText = nullptr;
  TextView *musicRandomButtonText = nullptr;
  TextView *musicPreviousButtonText = nullptr;
  TextView *musicSeekBackwardButtonText = nullptr;
  TextView *musicPlayPauseButtonText = nullptr;
  TextView *musicSeekForwardButtonText = nullptr;
  TextView *musicNextButtonText = nullptr;
  TextView *musicStopButtonText = nullptr;
  TextView *musicCloseButtonText = nullptr;
  ScrollView *tasksScrollView = nullptr;
  TextView *tasksText = nullptr;
  std::unique_ptr<FindBmsModal> findBmsModal_;
  std::unique_ptr<TasksModal> tasksDialog_;
  std::unique_ptr<ChartReadmeModal> readmeModal_;
  TextView *readyGaugeText = nullptr;
  TextView *readySpeedText = nullptr;
  TextView *readyPlayOptionText = nullptr;
  TextView *readyAssistOptionText = nullptr;
  TextView *readyPacemakerText = nullptr;
  Button *readyPlayOptionsButton = nullptr;
  replay::ReplayExportJob replayExportJob_;
  std::optional<std::filesystem::path> pendingSelectChartPath;
  struct PendingFindBmsSelectionHandoff {
    std::filesystem::path chartPath;
    main_menu_library::FindBmsChartIdentity targetIdentity;
    std::uint64_t selectionGeneration = 0;
  };
  std::mutex findBmsSelectionHandoffMutex;
  std::optional<PendingFindBmsSelectionHandoff>
      pendingFindBmsSelectionHandoff;
  std::optional<std::filesystem::path> suppressPreviewForChartPath;
  std::uint64_t chartSelectionGeneration = 0;
  std::uint64_t findBmsSelectionGenerationAtDownloadStart = 0;

  LibraryFolderItem activeFolder;
  LibraryFolderMetadataCache folderMetadataCache;
  folder_goals::StatusIndex folderGoalStatusIndex;
  ScoreClearRankCache scoreClearRanks;
  ScoreBestCache scoreBestScores;
  main_menu_library::RandomAvailabilityCache randomAvailabilityCache;
  std::uint64_t scoreClearRanksRevision = 0;
  std::uint64_t observedIrReconciliationRevision = 0;
  std::uint64_t observedIrAccountEvidenceRevision = 0;
  std::uint64_t libraryRevision = 0;
  chart_library::FolderClearDataByLongNoteMode folderClearData;
  struct CourseValidationCache {
    bool valid = false;
    std::uint64_t libraryRevision = 0;
    int courseId = 0;
    bool empty = true;
    int firstMissingIndex = -1;
    std::vector<ChartMetaRecord> records;
  };
  using CurrentCourseSelection = course_records::CurrentCourseSelection;
  CourseValidationCache courseValidationCache;
  std::unordered_set<std::string> expandedLibraryFolders;
  std::string searchText;
  kombo::Day assignmentDay;
  kombo::DayId assignmentDayId = 0;
  std::optional<std::vector<MusicSelectAssignmentChart>> assignmentCharts;
  std::map<std::string, std::vector<std::string>> assignmentChartHashes;
  std::optional<std::filesystem::path> temporaryChartFolder;
  bool temporaryChartFolderRecursive_ = false;
  std::optional<ChartMetaRecord> selectedChartRecord;
  ChartRecordFilters chartRecordFilters;
  bool chartFilterPanelVisible = false;
  bool chartSortPanelVisible = false;
  std::string chartBpmMinText;
  std::string chartBpmMaxText;
  bool chartKeyModeDropdownOpen = false;
  bool chartClearMarkDropdownOpen = false;
  bool chartScoreRankDropdownOpen = false;
  bool chartDifficultyMinDropdownOpen = false;
  bool chartDifficultyMaxDropdownOpen = false;
  std::optional<int> chartDifficultyRangeTableId;
  std::string publishedResultRecordDiagnostic;
  std::unique_ptr<RecordFileActions> recordFileActions_;
  platform_document_handoff::PlatformDocumentHandoffOperation
      parseLogDocumentHandoff;
  main_menu_profile::Selections profileSelections;
  bool profileSelectionsInitialized = false;
  struct EffectivePlayOptionSelection {
    std::string playOption = "NORMAL";
    std::string longNoteMode = AppSettings::kDefaultLnMode;
    std::string assistOption = assist_options::kOff;
    bool longNoteModeLocked = false;
    bool assistOptionLocked = false;
    std::optional<std::pair<double, double>> chartBpm;
    bool scrollSpeedLocked = false;
    bool doublePlayLocked = false;
  };
  int lastLayoutWidth = -1;
  int lastLayoutHeight = -1;
  int lastSafeTop = -1;
  int lastSafeLeft = -1;
  int lastSafeBottom = -1;
  int lastSafeRight = -1;
  std::uint64_t parseLogDisplayedRevision = 0;
  ui_theme::ThemeMode appliedUiThemeMode = ui_theme::ThemeMode::Dark;
  i18n::Text musicStatusMessage;

  void resetViewBindings();
  void resetSelectionState();
  void initView(ApplicationContext &context);
  void updatePanelLayout();
  void updateSelectorVisibility();
  void trackSearchPointer(const SDL_Event &event);
  void updateSearchFocus();
  void setLibraryDrawerOpen(bool open);
  void buildEmptyLibraryView(View *parent);
  void refreshChartListActions(int count);
  bool hasChartFilters() const;
  void updatePhonePanelLayout();
  float portraitDetailsHeight(float availableHeight) const;
  void updateMenuPresentation(bool portrait);
  void applyThemeChange();
  void reloadProfileSelectionsFromSettings();
  void reloadFolderItems(bool preserveViewState = false);
  void refreshFavoriteFolderCount();
  ChartMetaQuery chartQueryForActiveFolder() const;
  bool chartDifficultyRangeEnabled() const;
  std::vector<DifficultyLevelInfo> chartFilterDifficultyLevels() const;
  void setChartFilterPanelVisible(bool visible);
  void setChartSortPanelVisible(bool visible);
  void refreshChartFilterPanel();
  void refreshChartFilterButtons();
  void setChartKeyModeFilter(std::optional<int> mode);
  void setChartKeyModeDropdownOpen(bool open);
  void setChartClearFilter(std::optional<int> rank);
  void setChartScoreRankFilter(std::optional<std::string> rank);
  void setChartBpmMinFilter(const std::string &text);
  void setChartBpmMaxFilter(const std::string &text);
  void setChartDifficultyMinFilter(std::optional<std::string> level);
  void setChartDifficultyMaxFilter(std::optional<std::string> level);
  void setChartClearMarkDropdownOpen(bool open);
  void setChartScoreRankDropdownOpen(bool open);
  void setChartClearMarkRange(bool orAbove, bool orBelow);
  void setChartScoreRankRange(bool orAbove, bool orBelow);
  void setChartDifficultyDropdownOpen(bool minLevel, bool open);
  void setChartSortCriterion(ChartRecordSortCriterion criterion);
  void prepareAssignmentChartQuery();
  void reloadChartList(bool preserveViewState = false);
  int restoreMissingChartSelection(const ChartMetaQuery &query,
                                   ChartMetaRecord &selection);
  void reloadChartListForFolderSelection();
  std::optional<std::string> reloadScoreClearRanks();
  std::optional<std::string> prepareScoreQueryDatabase();
  std::optional<std::string> refreshScoreClearRankViews();
  void refreshLongNoteModeClearRankViews();
  void refreshScoreClearRanksIfNeeded();
  void refreshIrRecordListIfNeeded();
  void refreshLibraryIfNeeded();
  void startLibraryRefresh();
  void startLibraryRebuild();
  void enqueueLibraryRefreshTask(
      const i18n::Text &title,
      const std::filesystem::path &folderToAdd = std::filesystem::path(),
      const std::string &iosBookmark = "",
      bool rebuildLibraryMetadata = false);
  void enqueueDownloadedPathIndexTask(
      const std::filesystem::path &path,
      const main_menu_library::FindBmsChartIdentity &targetIdentity = {},
      std::uint64_t selectionGeneration = 0,
      std::vector<std::filesystem::path> removedPaths = {});
  LibraryTaskProgressSnapshot readLibraryTaskProgress() const;
  int activeLibraryTaskCount();
  void requestLibraryScanFlush();
  void refreshTasksButton();
  int clearRankForChart(const ChartMetaRecord &record) const;
  int clearRankForFolder(const std::string &key) const;
  int clearMarkCountForFolder(const std::string &key, int clearMarkRank) const;
  void requestLibraryReload(bool includeFolders);
  void applyPendingUiUpdates();
  void selectFolder(LibraryFolderItem item, bool toggleExpansion = true);
  bool toggleChartFavorite(const ChartMetaRecord &record, bool favorite);
  void setGameplayRulesetSelection(GameplayRuleset ruleset);
  void setGaugeSelection(GaugeType gaugeType, GaugeAutoShiftMode autoShift);
  void setGaugeAutoShiftLowerBound(GaugeType gaugeType);
  void refreshGaugeSelectionButtons();
  void setPlayOptionSelection(const std::string &option);
  void refreshPlayOptionButtons();
  void setLongNoteModeSelection(const std::string &mode);
  void refreshLongNoteModeButtons();
  void setAssistOptionSelection(const std::string &option);
  void refreshAssistOptionButtons();
  void setPacemakerTargetSelection(const std::string &target);
  void refreshPacemakerTargetButtons();
  void setPlaybackRateSelection(int percent);
  void setPlaybackModeSelection(audio::PlaybackMode mode);
  void toggleGameplayClubMode();
  void refreshPlaybackSelectionControls();
  void refreshPlayOptionsPanel();
  [[nodiscard]] bool playbackSelectionLockedForCourse() const;
  bool currentAssistOptionSelectionAllowed(const std::string &option) const;
  std::optional<ChartMetaRecord> selectedRecordSnapshot() const;
  void refreshSelectedChartActionState();
  bool loadChartArtworkIfAllowed(const bms_parser::ChartMeta &meta);
  void requestChartPreview(const bms_parser::ChartMeta &meta, bool bypassDebounce);
  void refreshRankingsButton();
  void openRankingsForSelection();
  EffectivePlayOptionSelection currentEffectivePlayOptionSelection() const;
  bool currentPlayOptionSelectionAllowed(const std::string &option) const;
  bool currentLongNoteModeSelectionAllowed(const std::string &mode) const;
  void refreshReadySettingsSummary();
  void refreshSelectedChartDetails();
  bms_parser::Chart *setSelectedChart(std::shared_ptr<bms_parser::Chart> chart,
                                      bool mediaReady,
                                      bool reusableForStart = true);
  void clearSelectedChart();
  void stopAndClearSelectedChart();
  SelectedChartRandomInfo
  selectedChartRandomInfoForPath(const std::filesystem::path &path) const;
  std::shared_ptr<bms_parser::Chart>
  parsedSelectedChartForPath(const std::filesystem::path &path) const;
  void resetStartLoadingUi();
  void resetReplayWatchLoadingUi();
  void publishReplayLoadDiagnostic(const char *action,
                                   const std::string &diagnostic) const;
  bool finishReplayLoadFailure(const char *action, std::string diagnostic,
                               const char *fallback);
  void changeToGameplayScene(bms_parser::Chart *chart, StartOptions options);
  void startSelectedChart(LaunchMode mode = LaunchMode::Play);
  void startRandomChart(const ChartMetaRecord &record, LaunchMode mode);
  struct DoublePlayOptions {
    std::string player2 = "NORMAL";
    bool flip = false;
  };
  DoublePlayOptions doublePlayOptions(bool isDP) const;
  void startChartDirect(const ChartMetaRecord &record, LaunchMode mode);
  const CourseValidationCache &courseValidationForActiveFolder();
  [[nodiscard]] std::optional<CurrentCourseSelection>
  currentCourseSelectionFor(
      const result_persistence::ModernCourseResult &result);
  void refreshStartButtonForActiveFolder();
  void refreshQuickRetryStartButton();
  std::optional<std::tuple<std::string, std::string, std::uint64_t>> quickRetryGoalsKey_;
  std::vector<chart_goals::GoalProgress> quickRetryGoals_;
  bool quickRetryGoalsLoaded_ = false;
  void startSelectedCourse(bool autoplay);
  void startCourseDirect(std::shared_ptr<CoursePlaySession> session);
  void openChartViewerForSelection();
  void openChartViewerDirect(const ChartMetaRecord &record);
  void toggleRevealContextMenu(View *anchor = nullptr);
  void showSelectedChartFolder();
  bool clearSameFolderScope();
  void revealSelectedChartInFileManager();
  void openSelectedReadme();
  void startUnzipSelectedArchiveFolder();
  void startUnzipArchiveFolder(const ChartMetaRecord &record);
  void setPlayableChartActionsVisible(bool visible);
  void setPlayableChartActionsVisible(bool visible, bool chartActionsVisible);
  void setUnzipButtonVisible(bool visible);
  void refreshPrimaryActionVisibility();
  void refreshUnzipButtonForSelection(const ChartMetaRecord *record);
  void buildUnzipProgressModal();
  bool archiveUnzipInProgress() const;
  enum class AutoSelectionPreview { Load, Suppress };
  void selectChartByPathAfterReload(const std::filesystem::path &path,
                                    AutoSelectionPreview preview);
  void setFindBmsButtonVisible(bool visible);
  void openFindBmsForSelection();
  void buildParseLogModal();
  void showParseLogModal();
  void hideParseLogModal();
  void refreshParseLogModal(bool forceScrollToBottom = false);
  void startParseLogExport();
  void applyParseLogDocumentHandoff();
  void refreshParseLogExportControls();
  [[nodiscard]] bool isParseLogScrolledNearBottom() const;
  void scrollParseLogModalToBottom();
  void buildMusicModal();
  void showMusicModal();
  void hideMusicModal();
  void refreshMusicModal();
  void playSelectedChartAsMusic();
  void addSelectedChartToMusicPlaylist();
  void removeSelectedChartFromMusicPlaylist();
  void playSavedMusicPlaylist();
  void clearSavedMusicPlaylist();
  void playRandomMusicLibrary();
  void toggleMusicPlayback();
  void seekMusicRelative(long long deltaMicros);
  void playNextMusicTrack();
  void playPreviousMusicTrack();
  void stopMusicPlayback();
#if TARGET_OS_ANDROID
  void buildFileActionsModal();
  void resizeFileActionsModal();
  void showFileActionsModal(bool folder = false);
#endif
  void resizeTasksModal();
  void resizeParseLogModal();
  void toggleAddBmsMenu();
  void browseDifficultyTables(Button *anchor);
  void openDifficultyTable(const std::string &key);
  void showSelectorMenu(View *anchor, std::vector<ContextMenuView::Action> actions, int width);
  void handleSelectorAction(const std::string &action);
  void buildTasksModal();
  void showTasksModal(bool downloads = false);
  void hideTasksModal();
  void refreshTasksModal(bool force = false);
  std::string tasksModalTextSnapshot();
  void buildFindBmsModal();
  void showFindBmsModal(const ChartMetaRecord &record);
  void hideFindBmsModal();
  void refreshFindBmsModal();
  void applyFindBmsUpdates();
  std::filesystem::path preferredBmsDownloadRoot();
  void reselectCurrentChart();
  void refreshReplayAvailability(const ChartMetaRecord *record);
  void setReplayButtonVisible(bool visible);
  void buildPlayOptionsModal();
  void showPlayOptionsModal(PlayOptionsSection section = PlayOptionsSection::Default);
  void hidePlayOptionsModal();
  void openReplayRecordsForSelection();
  void shareReplayFile(const replay::ReplayFileActionRequest &request);
  void removeReplayFile(const replay::ReplayFileActionRequest &request);
  void applyReplayFileDocumentHandoff();
  ReplayRecordsModalCallbacks makeRecordsModalCallbacks();
  std::vector<ResultRecordSummary>
  loadRecordsForModal(const ChartMetaRecord &record);
  bool beginReplayExport(const i18n::Text &progressTitle,
                         const i18n::Text &progressMessage,
                         const i18n::Text &statusMessage);
  void preparePreviewForReplayExport();
  bms_parser::ChartMeta
  replayLoadMetaForRecord(const ChartMetaRecord &record) const;
  ReplaySummary autoPlayReplaySummary(const ChartMetaRecord &record) const;
  bool prepareAutoPlayChartForRecord(
      const ChartMetaRecord &record,
      std::unique_ptr<bms_parser::Chart> &preparedChart,
      play_options::PlayOptionReplayInfo &playInfo,
      std::atomic_bool &parseCancelled,
      const main_menu_profile::Selections &selections,
      const SelectedChartRandomInfo &chartRandomInfo,
      const DoublePlayOptions &dp) const;
  void startAutoPlayPlayback(const ChartMetaRecord &record);
  void startModernReplayPlayback(const ChartMetaRecord &record,
                                 ModernChartResultRecord modern);
  void startModernCourseReplayPlayback(const ChartMetaRecord &record,
                                       ModernCourseResultRecord modern);
  void startModernGBattlePlayback(const ChartMetaRecord &record,
                                  ModernChartResultRecord modern);
  void startAutoPlayVideoExport(const ChartMetaRecord &record,
                                ReplayVideoExportOptions options);
  void startModernReplayVideoExport(const ChartMetaRecord &record,
                                    ModernChartResultRecord modern,
                                    ReplayVideoExportOptions options);
  void startModernCourseReplayVideoExport(
      ModernCourseResultRecord modern, ReplayVideoExportOptions options);
  void startModernReplayResultRecall(const ChartMetaRecord &record,
                                     ModernChartResultRecord modern);
  void startModernCourseReplayResultRecall(ModernCourseResultRecord modern,
                                           bool retrySameAllowed);
  void startRemoteResultRecall(IrRemoteRecordId identity,
                               std::string selectedStableKey);
  void startModernReplayIrUpload(ModernChartResultRecord modern);
  void finishReplayIrUpload(std::string attemptId, std::string message);
  void publishReplayIrStatusFeedback(ir::IrRecordState state);
  void observeReplayIrServiceRevisions();
  [[nodiscard]] std::optional<std::string>
  activeReplayIrServerOrigin() const;
  void finishReplayResultRecallFailure(std::string diagnostic = {});
  void finishRemoteResultRecallFailure(std::string diagnostic = {});
  void startReplayLoadWorker(
      std::function<void(std::shared_ptr<std::atomic_bool>)> work);
  void queueReplayLoadCompletion(std::function<void()> completion);
  void applyReplayLoadCompletion();
  void stopReplayLoadWorker();
  void stopReplayAndPreviewWork();
  void applyReplayExportProgress();
  void updateReplayExportProgress() override { applyReplayExportProgress(); }
  void applyReplayExportResult();
  enum DiffType { Deleted, Added };
  struct Diff {
    std::filesystem::path path;
    DiffType type;
  };
#ifdef _WIN32
  static void FindFilesWin(const std::filesystem::path &path,
                           std::vector<Diff> &diffs,
                           const std::unordered_set<path_t> &oldFilesWs,
                           std::vector<path_t> &directoriesToVisit,
                           const std::stop_token &stop_token);
#elif TARGET_OS_OSX || TARGET_OS_LINUX || TARGET_OS_ANDROID
  static void
  FindFilesUnix(const std::filesystem::path &path, std::vector<Diff> &diffs,
                const std::unordered_set<path_t> &oldFilesWs,
                std::vector<std::filesystem::path> &directoriesToVisit,
                const std::stop_token &stop_token);
#elif TARGET_OS_IPHONE
  static void
  FindFilesIOS(const std::filesystem::path &path, std::vector<Diff> &diffs,
               const std::unordered_set<path_t> &oldFilesWs,
               std::vector<std::filesystem::path> &directoriesToVisit,
               const std::stop_token &stop_token);
#endif
  static void FindNewBmsFiles(std::vector<Diff> &diffs,
                              const std::unordered_set<path_t> &oldFilesWs,
                              const std::filesystem::path &path,
                              const std::stop_token &stop_token);
  static void resolveDType(const std::filesystem::path &directoryPath,
                           struct dirent *entry);
};
