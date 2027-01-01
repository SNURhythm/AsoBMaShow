#include "REPOSITORY_ROOT/src/ChartLaneOptions.h"
#include "REPOSITORY_ROOT/src/replay/ReplayExportJob.h"
#include "REPOSITORY_ROOT/src/i18n/Localization.h"
#include "REPOSITORY_ROOT/src/scene/ReplayRecordTask.h"
#include "REPOSITORY_ROOT/tests/support/AllocationFailure.h"
#include <atomic>
#include <cassert>
#include <filesystem>
#include <functional>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <vector>

void SDL_Log(const char *, ...) {}
std::string fspath_to_utf8(const std::filesystem::path &path) { return path.string(); }
namespace ir { std::string sanitizeDiagnostic(const std::string &value) { return value; } }
namespace replay_records {
std::string diagnosticOr(const std::string &value, const char *fallback) {
  return value.empty() ? fallback : value;
}
}
struct View {
  bool visible = true;
  std::string text;
  void setVisible(bool value) { visible = value; }
  void setText(const std::string &value) { text = value; }
  void setLocalizedText(const i18n::Text &value) { text = value.resolve(); }
  void dismiss() {}
  void close() {}
};
struct ResultRecordSummary {};
struct ReplayRecordsModal {
  View root;
  std::optional<int> layout_ = 1;
  struct List {
    int count = 1, selected = 0;
    void clear() { count = 0; }
    void restoreSelection(int index) { selected = index; }
  } list;
  List *list_ = &list;
  std::vector<std::size_t> visibleIndices_{0};
  std::vector<ResultRecordSummary> records_{ResultRecordSummary{}};
  View *root_ = &root, *deleteConfirmationContent_ = nullptr;
  View *watchButtonText_ = nullptr, *gbattleButtonText_ = nullptr;
  View *resultButtonText_ = nullptr, *exportButtonText_ = nullptr;
  struct Confirmation { void cancel() {} } deleteConfirmation_;
  std::optional<int> exportSelection_;
  bool exportInProgress_ = false, resultRecallInProgress_ = false;
  bool irUploadInProgress_ = false, loadInProgress_ = false, documentHandoffActive_ = false;
  std::string status;
  void refreshActions() {}
  void clearSelection() {}
  void setStatus(i18n::Text value) { status = value.resolve(); }
  void reloadRecords(bool) {}
  void returnToList(const i18n::Text &value) { status = value.resolve(); }
  void showExportProgress(const i18n::Text &, const i18n::Text &) { root.visible = true; }
  auto selection() { return std::optional<ResultRecordSummary>(ResultRecordSummary{}); }
  void hide();
  void setLoadInProgress(bool);
  void setResultRecallInProgress(bool);
  void setExportInProgress(bool);
  bool operationInProgress() const noexcept;
  bool canHide() const noexcept;
  bool autoKeySound() const { return false; }
  bool renderTouchPoints() const { return false; }
  bool renderReplayGhosts() const { return true; }
};
MODAL_METHODS

namespace bms_parser {
struct ChartMeta { std::filesystem::path BmsPath = "chart.bms"; bool IsDP = true; int TotalNotes = 2; };
struct Chart {
  inline static int alive = 0;
  ChartMeta Meta;
  Chart() { ++alive; }
  ~Chart() { --alive; }
};
}
struct ChartMetaRecord {
  bms_parser::ChartMeta meta;
  bool courseStart = false, unavailable = false;
};
struct ScoreProvenance {
  int gaugeType = 8;
  struct Player { std::string option; } player1{"MIRROR"}, player2{"S-RANDOM"};
  bool doublePlayFlip = true;
};
struct ModernChartResultRecord {
  struct { struct { ScoreProvenance provenance; } score; } result;
};
struct ModernCourseResultRecord { int result = 0; };
struct IrRemoteRecordId {
  std::string providerId = "tachi", serverOrigin = "https://example.test", remoteScoreId = "123";
};
namespace play_options {
struct PlayOptionReplayInfo {
  std::string option;
  int seed = 12;
  std::string option2;
  int seed2 = 34;
};
}
namespace audio { struct PlaybackRate { int percent = 100, mode = 0; }; }
namespace pacemaker {
constexpr int kTargetOff = -1;
std::string normalizeTargetId(int) { return "BEST"; }
}
namespace long_note_mode { int valueFromId(int mode) { return mode; } }
using GameplayRuleset = int;
using GaugeType = int;
using GaugeAutoShiftMode = int;
struct StartOptions {
  int startPosition;
  bool autoKeySound, autoPlay;
  int gaugeType, gaugeAutoShift, gaugeAutoShiftLowerBound;
  std::string playOption;
  int playOptionSeed;
  std::string playOption2;
  int playOption2Seed;
  bool doublePlayFlip = false;
  int longNoteMode, assistOption, pacemakerTarget;
  audio::PlaybackRate playback;
  bool touchVisualizationEnabled, replayGhostRenderingEnabled;
  GameplayRuleset ruleset;
};
struct ProfileSelections {
  std::string playOption = "RANDOM";
  int gaugeType = 1, gaugeAutoShift = 2, gaugeAutoShiftLowerBound = 3;
  int longNoteMode = 1, assistOption = 4, pacemakerTarget = 5;
  GameplayRuleset ruleset = 6;
};
struct ReplayData {};
struct SkinGameplayGraphState { bool populated = false; };
namespace replay_result {
SkinGameplayGraphState BuildSkinGameplayGraphState(const auto &, const auto &, const auto &) { return {true}; }
SkinGameplayGraphState BuildSkinGameplayChartGraphState(const auto &, const auto &) { return {true}; }
}
namespace result_persistence {
struct ChartScoreWrite { ScoreProvenance provenance; int maxScore = 4; };
}
namespace result_recall {
DISPLAY_META
}
struct ChartCompletion {
  struct Result {
    std::unique_ptr<bms_parser::Chart> chart = std::make_unique<bms_parser::Chart>();
    int state = 0;
    struct {
      std::string attemptId = "attempt";
      result_persistence::ChartScoreWrite score;
      int playedAtUnixMillis = 123;
    } result;
  } view;
  std::shared_ptr<ReplayData> retryData = std::make_shared<ReplayData>();
  SkinGameplayGraphState gameplayGraph() const GAMEPLAY_GRAPH
};
struct CoursePlaySession {
  struct Result { bms_parser::ChartMeta meta; int state; SkinGameplayGraphState gameplayGraph; };
  std::vector<Result> completedResults{Result{}};
  std::vector<std::optional<ScoreProvenance>> stageProvenance{ScoreProvenance{}};
  int modernCoursePlayedAtUnixMillis = 123;
  const ReplayData *resultBrowseStageReplay(int) { return nullptr; }
  bms_parser::Chart *resultBrowseReplayChart(int) { return nullptr; }
  void applyReplayStagePlayOptions(const ReplayData &) {}
};
struct ResultPersistenceOptions {};
struct ResultPracticeOptions {};
enum class ResultCourseMode { Stage };
struct ResultCourseOptions {
  ResultCourseMode mode;
  std::shared_ptr<CoursePlaySession> session;
  bool savedResultBrowsing;
};
struct ResultTableContext {};
struct ResultRemoteOptions { void *returnScene = nullptr; };
struct ResultScene {
  int displayedNotes = -1, parsedNotes = -1;
  std::optional<bool> graphPopulated;
  void capture(const bms_parser::ChartMeta &meta) { displayedNotes = meta.TotalNotes; }
  void capture(const std::unique_ptr<bms_parser::Chart> &chart) {
    if (chart) parsedNotes = chart->Meta.TotalNotes;
  }
  void capture(const SkinGameplayGraphState &graph) { graphPopulated = graph.populated; }
  void capture(const auto &) {}
  template<class... Arguments> ResultScene(Arguments &&...args) { (capture(args), ...); }
};
struct SceneManager {
  int transitions = 0;
  std::function<void()> pause, resume;
  std::unique_ptr<ResultScene> result;
  void changeScene(std::unique_ptr<ResultScene> next, bool retained) {
    assert(retained);
    result = std::move(next);
    pause();
    ++transitions;
  }
  void returnToRetainedOwner() { resume(); }
};
struct RemoteResultRecallRequest { IrRemoteRecordId identity; std::string selectedStableKey; };
struct RemoteResultRecallCallbacks {
  std::function<bool(const RemoteResultRecallRequest &)> selectionStillMatches;
  std::function<bool(const IrRemoteRecordId &)> loadExact;
  std::function<bool(ResultRemoteOptions, bool)> transition;
  std::function<void(std::string)> failAndReload;
};
bool remoteSelectionMatches = true;
bool remoteResultRecallSelectionMatches(const std::optional<ResultRecordSummary> &,
                                       const RemoteResultRecallRequest &) { return remoteSelectionMatches; }
void executeRemoteResultRecall(const RemoteResultRecallRequest &request, RemoteResultRecallCallbacks &callbacks) {
  if (!callbacks.selectionStillMatches(request) || !callbacks.loadExact(request.identity)) {
    callbacks.failAndReload("remote unavailable");
    return;
  }
  callbacks.transition({}, true);
}
struct PreviewWorker {
  std::function<void()> onStop;
  int deferredReleases = 0;
  void cancel() {}
  void cancelAndReleaseWhenIdle() { ++deferredReleases; }
  void stop() { if (onStop) onStop(); }
};

struct Recycler {
  int selectedIndex = -1;
  int itemCount = 0;
  int size() { return itemCount; }
  ChartMetaRecord get(int) { return {}; }
  std::function<void(const ChartMetaRecord &, int)> onSelected;
};
struct Callbacks {
  std::function<void(const ChartMetaRecord &)> watchAutoPlay;
  std::function<void(const ChartMetaRecord &, const ModernChartResultRecord &)> recallModernChart;
  std::function<void(const ModernCourseResultRecord &, bool)> recallModernCourse;
  std::function<void(const IrRemoteRecordId &, const std::string &)> recallRemote;
};
struct MainMenuScene {
  enum class Tab { Play, Course, Music, Ir };
  Tab activeTab_ = Tab::Play;
  struct Utility {
    int pauses = 0, resumes = 0, profileChanges = 0;
    void onPause() { ++pauses; }
    void resumeGoalNavigation() {}
  void onResume() { ++resumes; }
    void onProfileWillChange() { ++profileChanges; }
  };
  Utility *utility = nullptr, *irTab_ = nullptr;
  Utility *activeUtilityTab() { return utility; }
  bool selectorTabActive() const { return activeTab_ == Tab::Play || activeTab_ == Tab::Course; }
  int reselections = 0;
  std::optional<ChartMetaRecord> selectedChartRecord;
  std::optional<ChartMetaRecord> selectedRecordSnapshot() const;

  void onApplicationBackgroundChanged(bool) {}
  SceneManager manager;
  struct {
    struct {
      int selectedPlaybackRatePercent = 125, selectedPlaybackMode = 1;
      bool inputKeysoundEnabled = true;
    } settings;
    void refreshAudioTimingProfile(bool) {}
    struct { void *scene = nullptr, *background = nullptr; } profileSwitchBlockers;
    struct { bool available = true; bool LoadIrRemoteScore(const auto &...) { return available; } } replayRepository;
    struct {
      bool cancelled = false;
      void stop() {}
      void loadChart(bms_parser::Chart &, bool, std::atomic_bool &cancel) { cancel = cancelled; }
    } jukebox;
    SceneManager *sceneManager;
    std::atomic_bool appInBackground = false;
    std::atomic_bool storageMaintenanceActive = false;
  } context;
  ProfileSelections profileSelections;
  ReplayRecordsModal modal;
  ReplayRecordsModal *recordsModal_ = &modal;
  ReplayRecordsModal *readmeModal_ = nullptr;
  PreviewWorker *previewWorker_ = nullptr;
  struct FindBmsModal {
    bool stopped = false;
    void cancelAndWait() { stopped = true; }
  };
  FindBmsModal *findBmsModal_ = nullptr;
  std::atomic_bool willStart = false;
  replay::ReplayExportJob replayExportJob_;
  ReplayRecordTask replayLoadTask_;
  bool replayResultRecallInProgress = false, replayIrUploadInProgress = false;
  std::atomic_bool selectedChartMediaReady = true, selectedChartReusableForStart = true;
  Recycler *recyclerView = nullptr;
  View *revealContextMenu = nullptr, *rankingsModal = nullptr;
  View *selectorContextMenu_ = nullptr;
  struct Cache { void releasePages() {} } chartListCache;
  std::vector<int> replayIrObservedRevisions;
  int scoreClearRanks = 0, scoreBestScores = 0, folderClearData = 0, scoreClearRanksRevision = 0;
  // Reset-only stand-in; cache matching is covered by the chart-reload fixture.
  int randomAvailabilityCache = 0;
  std::atomic_bool preparationEntered = false, releasePreparation = false;
  bool preparationFails = false, selectFails = false;
  bool historicalChart = false;
  std::unique_ptr<bms_parser::Chart> selectedChart;
  std::optional<StartOptions> startOptions;
  std::vector<std::function<bool()>> deferred;
  MainMenuScene() {
    context.sceneManager = &manager;
    manager.pause = [this] { onPause(); };
    manager.resume = [this] { onResume(); };
  }
  ~MainMenuScene();
  void defer(std::function<bool()> callback, int, bool) { deferred.push_back(std::move(callback)); }
  void drain() {
    auto callbacks = std::move(deferred);
    deferred.clear();
    for (auto &callback : callbacks) callback();
  }
  struct DoublePlayOptions {
    std::string player2 = "NORMAL";
    bool flip = false;
  };
  DoublePlayOptions dp{"RANDOM", false};
  DoublePlayOptions doublePlayOptions(bool isDP) const { return isDP ? dp : DoublePlayOptions{}; }
  bool prepareAutoPlayChartForRecord(const ChartMetaRecord &record, std::unique_ptr<bms_parser::Chart> &chart,
                                    play_options::PlayOptionReplayInfo &info, std::atomic_bool &,
                                    const ProfileSelections &selections, int, const DoublePlayOptions &lanes) {
    if (preparationFails) return false;
    chart = std::make_unique<bms_parser::Chart>();
    info.option = selections.playOption;
    info.option2 = lanes.player2;
    return true;
  }
  bms_parser::Chart *setSelectedChart(std::unique_ptr<bms_parser::Chart> chart, bool, bool) {
    if (selectFails) return nullptr;
    selectedChart = std::move(chart);
    return selectedChart.get();
  }
  void changeToGameplayScene(bms_parser::Chart *, StartOptions options) {
    startOptions = std::move(options);
    manager.pause();
    ++manager.transitions;
  }
  auto currentCourseSelectionFor(int) { return std::optional<int>(1); }
  void applyThemeChange() {}
  auto prepareScoreQueryDatabase() { return std::optional<int>{}; }
  void reloadProfileSelectionsFromSettings() {}
  auto refreshScoreClearRankViews() { return std::optional<int>{}; }
  void refreshLongNoteModeClearRankViews() {}
  void refreshLibraryIfNeeded() {}
  void reselectCurrentChart() { ++reselections; }
  Callbacks callbacks() { Callbacks callbacks; OWNER_CALLBACKS return callbacks; }
  int selectedChartRandomInfoForPath(const std::filesystem::path &) const { return 0; }
  bool finishReplayLoadFailure(const char *, std::string message, const char *fallback) {
    resetReplayWatchLoadingUi();
    modal.setStatus(message.empty() ? fallback : message);
    return true;
  }
  void startModernReplayPlayback(const ChartMetaRecord &, ModernChartResultRecord);
  void startModernGBattlePlayback(const ChartMetaRecord &, ModernChartResultRecord);
  View *decideOverlay_ = nullptr;
  std::optional<StartOptions> initialDecide;
  void showSelectedDecide(auto &, View *, const auto &, const StartOptions &options) {
    initialDecide = options;
  }
  bool deciding = false;
  void resetStartLoadingUi() { deciding = false; willStart = false; }
  void startAutoPlayPlayback(const ChartMetaRecord &);
  void resetReplayWatchLoadingUi();
  void startModernReplayResultRecall(const ChartMetaRecord &, ModernChartResultRecord);
  void startModernCourseReplayResultRecall(ModernCourseResultRecord, bool);
  void startRemoteResultRecall(IrRemoteRecordId, std::string);
  void finishReplayResultRecallFailure(std::string);
  void finishRemoteResultRecallFailure(std::string);
  void startReplayLoadWorker(std::function<void(std::shared_ptr<std::atomic_bool>)>);
  void queueReplayLoadCompletion(std::function<void()>);
  void applyReplayLoadCompletion();
  void stopReplayLoadWorker();
  void stopReplayAndPreviewWork();
  bool pendingTab_ = false;
  void cancelPendingTabSwitch() { pendingTab_ = false; }
  bool beginReplayExport(const i18n::Text &, const i18n::Text &, const i18n::Text &);
  void applyReplayExportResult();
  void onPause();
  void resumeGoalNavigation() {}
  void onResume();
  void queueSelectedSkinHandoff();
};
OWNER_METHODS

int failures = 0;
void expect(bool condition, const char *message) {
  if (!condition) { ++failures; std::cerr << message << '\n'; }
}
void testLaunchStartupFailure() {
  MainMenuScene scene;
  scene.deciding = true;
  scene.willStart = true;
  scene.modal.setLoadInProgress(true);
  ReplayRecordTask::Work work = [](auto) { assert(false); };
  {
    const test_support::FailNextAllocation failure;
    scene.startReplayLoadWorker(std::move(work));
  }
  expect(!scene.replayLoadTask_.active() && !scene.willStart && !scene.deciding &&
             !scene.modal.operationInProgress() && scene.manager.transitions == 0,
         "worker startup failure must release Decide and Records before retry");
  scene.startReplayLoadWorker([](auto) {});
  while (scene.replayLoadTask_.active()) { scene.applyReplayLoadCompletion(); std::this_thread::yield(); }
}

void testReplayDecide() {
  for (const bool battle : {false, true}) {
    MainMenuScene scene;
    if (battle) scene.startModernGBattlePlayback({}, {});
    else scene.startModernReplayPlayback({}, {});
    const auto &options = scene.initialDecide;
    expect(options && options->gaugeType == (battle ? scene.profileSelections.gaugeType : 8) &&
               options->playOption == "MIRROR" && options->playOption2 == "S-RANDOM" &&
               options->doublePlayFlip && !options->autoPlay,
           battle ? "G-Battle Decide must use the live gauge and recorded lanes"
                  : "Watch Decide must use the recorded gauge and lanes before loading");
  }
}
void testAutoPlay() {
  {
    MainMenuScene scene;
    scene.dp = {"MIRROR", true};
    ChartMetaRecord record;
    record.meta.IsDP = true;
    scene.callbacks().watchAutoPlay(record);
    scene.dp = {"NORMAL", false};
    while (scene.replayLoadTask_.active()) { scene.applyReplayLoadCompletion(); std::this_thread::yield(); }
    expect(scene.initialDecide && scene.startOptions && scene.initialDecide->playOption2 == "MIRROR" &&
           scene.startOptions->playOption2 == "MIRROR" && scene.initialDecide->doublePlayFlip &&
           scene.startOptions->doublePlayFlip, "Records AutoPlay keeps the same DP snapshot as Decide");
  }
  for (int outcome = 0; outcome < 4; ++outcome) {
    MainMenuScene scene;
    scene.preparationFails = outcome == 1;
    scene.context.jukebox.cancelled = outcome == 2;
    scene.selectFails = outcome == 3;
    ChartMetaRecord record;
    record.meta.IsDP = outcome == 0;
    scene.callbacks().watchAutoPlay(record);
    expect(scene.initialDecide && scene.initialDecide->autoPlay &&
               scene.initialDecide->gaugeType == scene.profileSelections.gaugeType &&
               scene.initialDecide->playOption == scene.profileSelections.playOption &&
               scene.initialDecide->playOption2 == (record.meta.IsDP ? "RANDOM" : "NORMAL"),
           "AutoPlay Decide must keep the current player's preferences");
    expect(scene.willStart && scene.modal.operationInProgress(), "AutoPlay entry must lock owner/modal");
    scene.modal.hide();
    expect(scene.modal.root.visible, "busy AutoPlay must block dismissal");
    while (scene.replayLoadTask_.active()) { scene.applyReplayLoadCompletion(); std::this_thread::yield(); }
    expect(!scene.willStart && !scene.modal.operationInProgress(), "AutoPlay completion must release owner/modal");
    expect(scene.manager.transitions == (outcome == 0), "AutoPlay must transition only on success");
    if (outcome == 0) {
      expect(!scene.modal.root.visible, "AutoPlay success must clear loading before hiding");
      scene.manager.returnToRetainedOwner();
      expect(!scene.modal.root.visible && scene.modal.canHide(), "AutoPlay return must not reopen a stuck modal");
      expect(scene.initialDecide && scene.startOptions && scene.startOptions->autoPlay &&
             scene.startOptions->playOptionSeed == 12 &&
             scene.startOptions->playOption == scene.initialDecide->playOption &&
             scene.startOptions->playOption2 == scene.initialDecide->playOption2 &&
             scene.startOptions->playback.percent == 125, "AutoPlay options must survive");
    } else {
      expect(scene.modal.root.visible && scene.modal.canHide(), "AutoPlay rejection must keep recoverable Records");
      expect(bms_parser::Chart::alive == 0, "AutoPlay rejection must release prepared chart");
    }
  }
}
void testRecall() {
  for (int path = 0; path < 3; ++path) {
    for (int outcome = 0; outcome < 3; ++outcome) {
      PreviewWorker preview;
      MainMenuScene scene;
      scene.previewWorker_ = &preview;
      scene.preparationFails = outcome == 1;
      scene.context.replayRepository.available = outcome != 1;
      remoteSelectionMatches = outcome != 2;
      const auto callbacks = scene.callbacks();
      if (path == 0) callbacks.recallModernChart({}, {});
      if (path == 1) callbacks.recallModernCourse({}, true);
      if (path == 2) callbacks.recallRemote({}, "remote");
      expect(preview.deferredReleases == (path < 2 ? 1 : 0),
             "local result recall must defer preview release through its owner");
      expect(scene.replayResultRecallInProgress && scene.modal.operationInProgress(), "recall entry must lock owner/modal");
      scene.modal.hide();
      expect(scene.modal.root.visible, "recall must block dismissal until completion");
      expect(scene.modal.layout_ && scene.modal.list.count == 1 && scene.modal.list.selected == 0 &&
                 scene.modal.records_.size() == 1 && scene.modal.visibleIndices_.size() == 1,
             "blocked dismissal must preserve the records and selection");
      if (path < 2) {
        while (!scene.preparationEntered) std::this_thread::yield();
        if (outcome == 2) scene.stopReplayLoadWorker();
        else {
          scene.releasePreparation = true;
          while (scene.replayLoadTask_.active()) {
            scene.applyReplayLoadCompletion();
            std::this_thread::yield();
          }
        }
      } else {
        while (scene.replayLoadTask_.active()) { scene.applyReplayLoadCompletion(); std::this_thread::yield(); }
      }
      expect(!scene.replayResultRecallInProgress && !scene.modal.operationInProgress(), "recall success/failure/cancel must release both flags");
      expect(scene.manager.transitions == (outcome == 0), "recall must transition only on success");
      if (path == 0 && outcome == 0) {
        const auto &result = scene.manager.result;
        expect(result && result->displayedNotes == 2 && result->parsedNotes == 2 &&
                   result->graphPopulated == true, "matching chart must retain the gameplay graph");
      }
      if (outcome == 0) scene.manager.returnToRetainedOwner();
      expect(scene.modal.root.visible && scene.modal.canHide(), "result return or rejection must leave dismissible Records");
      scene.modal.hide();
      expect(!scene.modal.root.visible, "Records must dismiss after result return or rejection");
      expect(!scene.modal.layout_ && scene.modal.list.count == 0 && scene.modal.list.selected == -1 &&
                 scene.modal.records_.capacity() == 0 && scene.modal.visibleIndices_.capacity() == 0,
             "dismissal must release record storage, selection and cached layout");
    }
  }
}
void testHistoricalRecall() {
  MainMenuScene scene;
  scene.historicalChart = true;
  scene.releasePreparation = true;
  scene.callbacks().recallModernChart({}, {});
  while (scene.replayLoadTask_.active()) { scene.applyReplayLoadCompletion(); std::this_thread::yield(); }
  const auto &result = scene.manager.result;
  expect(result && result->displayedNotes == 1 && result->parsedNotes == 2 &&
             result->graphPopulated == false,
         "historical recall must display the saved denominator without a mismatched graph");
}
void testExport() {
  for (const auto &result : {ReplayVideoExportResult{true, "output", "Exported"},
                             ReplayVideoExportResult{false, {}, "No Chart"},
                             ReplayVideoExportResult{false, {}, "Cancelled"}}) {
    MainMenuScene scene;
    expect(scene.beginReplayExport("Export", "Preparing", "Exporting"), "export entry must succeed");
    expect(scene.replayExportJob_.inProgress() && scene.modal.operationInProgress(), "export must lock both owner/modal");
    scene.modal.hide();
    expect(scene.modal.root.visible, "export in progress must block dismissal");
    scene.replayExportJob_.start({}, [result](const auto &, auto &) { return result; });
    while (scene.replayExportJob_.inProgress()) {
      scene.applyReplayExportResult();
      std::this_thread::yield();
    }
    expect(!scene.replayExportJob_.inProgress() && !scene.willStart && scene.modal.canHide(), "export completion must release owner/modal");
    expect(!scene.modal.status.empty(), "export completion must publish status");
  }
}
void testExportStartupFailureRestoresRecordsAndPreview() {
  std::atomic_bool ran = false;
  int previewRestarts = 0;
  Recycler recycler;
  recycler.selectedIndex = 0;
  recycler.itemCount = 1;
  recycler.onSelected = [&](const auto &, int) { ++previewRestarts; };
  MainMenuScene scene;
  scene.recyclerView = &recycler;
  expect(scene.beginReplayExport("Export", "Preparing", "Exporting"),
         "startup failure fixture reserves the export and UI");
  replay::ReplayExportJob::Work work = [&](const auto &, auto &) {
    ran = true;
    return ReplayVideoExportResult{};
  };
  ReplayVideoExportOptions options;
  bool threw = false;
  try {
    const test_support::FailNextAllocation failure;
    scene.replayExportJob_.start(std::move(options), std::move(work));
  } catch (const std::bad_alloc &) {
    threw = true;
  }
  expect(!threw, "startup failure must reach the Main Menu result consumer");
  if (threw) return;
  expect(!ran && !scene.replayExportJob_.hasWorker() && scene.willStart &&
             scene.modal.operationInProgress(),
         "failed startup retains UI ownership until result consumption");
  scene.applyReplayExportResult();
  expect(!scene.replayExportJob_.inProgress() && !scene.willStart &&
             scene.modal.canHide() && !scene.modal.status.empty(),
         "startup failure clears Main Menu busy state and publishes its diagnostic");
  expect(previewRestarts == 1, "startup failure restores preview for the selected chart");
  scene.applyReplayExportResult();
  expect(previewRestarts == 1, "startup failure restores preview only once");
}
void testDestructionStopsPreparationBeforePreviewDependencies() {
  std::atomic_bool loadStopped = false, exportStopped = false;
  std::atomic_bool loadStarted = false, exportStarted = false;
  bool previewStopped = false;
  MainMenuScene::FindBmsModal finder;
  PreviewWorker preview;
  preview.onStop = [&] {
    expect(loadStopped && exportStopped, "preview stop must follow both preparation owners");
    previewStopped = true;
  };
  {
    MainMenuScene scene;
    scene.findBmsModal_ = &finder;
    scene.previewWorker_ = &preview;
    scene.replayLoadTask_.start([&](std::shared_ptr<std::atomic_bool> cancelled) {
      loadStarted = true;
      while (!cancelled->load()) std::this_thread::yield();
      loadStopped = true;
    });
    expect(scene.replayExportJob_.tryBegin(), "export worker reservation must succeed");
    scene.replayExportJob_.start({}, [&](const auto &, std::atomic_bool &cancelled) {
      exportStarted = true;
      while (!cancelled.load()) std::this_thread::yield();
      exportStopped = true;
      return ReplayVideoExportResult{false, {}, "Cancelled"};
    });
    // Exercise teardown of in-flight work. A task cancelled before dispatch
    // legitimately never enters its callback.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while ((!loadStarted || !exportStarted) && std::chrono::steady_clock::now() < deadline)
      std::this_thread::yield();
    expect(loadStarted && exportStarted, "both preparation workers must reach the teardown barrier");
  }
  expect(finder.stopped, "destruction must stop modal callbacks before releasing their dependencies");
  expect(previewStopped && loadStopped && exportStopped,
         "destruction must join playback work while its scene dependencies are alive");
}
int main() {
  {
    MainMenuScene menu;
    MainMenuScene::Utility utility;
    menu.activeTab_ = MainMenuScene::Tab::Music;
    menu.utility = menu.irTab_ = &utility;
    menu.onPause();
    menu.onResume();
    assert(utility.pauses == 1 && utility.resumes == 1 && utility.profileChanges == 0);
    assert(menu.reselections == 0);
  }

  testExportStartupFailureRestoresRecordsAndPreview();
  testLaunchStartupFailure();
  testReplayDecide();
  testAutoPlay();
  testRecall();
  testHistoricalRecall();
  testExport();
  testDestructionStopsPreparationBeforePreviewDependencies();
  return failures == 0 ? 0 : 1;
}
