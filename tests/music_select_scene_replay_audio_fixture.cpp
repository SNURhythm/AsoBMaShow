#include "REPOSITORY_ROOT/src/ChartLaneOptions.h"
#include "REPOSITORY_ROOT/src/audio/AudioMix.h"
#include "REPOSITORY_ROOT/src/audio/PlaybackRate.h"
#include "REPOSITORY_ROOT/src/scene/ReplayRecordTask.h"
#include "REPOSITORY_ROOT/tests/support/AllocationFailure.h"
#include <atomic>
#include <chrono>
#include <thread>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

void SDL_Log(const char *, ...) {}
struct FixtureMeta {
  std::filesystem::path BmsPath = "chart.bms";
  std::string SHA256 = std::string(64, 'a');
  bool IsDP = true;
  std::optional<unsigned> RandomSeed;
  std::optional<std::string> RandomPrng;
  std::vector<int> RandomValues;
};
auto fspath_to_path_t(const std::filesystem::path &path) { return path; }
namespace bms_parser {
using ChartMeta = FixtureMeta;
struct Chart {
  FixtureMeta Meta;
  inline static int alive = 0;
  Chart() { ++alive; }
  ~Chart() { --alive; }
  int longNoteMode = 0;
};
}
struct ChartMetaRecord {
  FixtureMeta meta;
  bool unavailable = false, solidArchive = false;
  bool courseStart = false;
};
struct ScoreProvenance {
  int gaugeType = 8;
  struct Player { std::string option; } player1{"MIRROR"}, player2{"S-RANDOM"};
  bool doublePlayFlip = true;
};
struct ModernChartResultRecord {
  struct { struct { ScoreProvenance provenance; } score; int attemptId = 7; } result;
};
struct ModernCourseResultRecord {
  struct {
    std::vector<int> stages{1, 2};
    std::string courseName = "Course", requestedPlayOption = "MIRROR";
    int initialGaugeType = 8;
    ScoreProvenance provenance;
  } result;
};
namespace skin { enum class MusicSelectBarKind { Song, Grade }; }
struct MusicSelectBar {
  skin::MusicSelectBarKind kind = skin::MusicSelectBarKind::Song;
  std::optional<ChartMetaRecord> chart = ChartMetaRecord{};
  std::vector<ChartMetaRecord> courseCharts{ChartMetaRecord{}, ChartMetaRecord{}};
};
struct MusicSelectBarManagerReadView {
  std::vector<MusicSelectBar> rows{MusicSelectBar{}};
  unsigned selectedIndex = 0;
  unsigned rowCount() const { return rows.size(); }
  const MusicSelectBar &rowAt(unsigned index) const { return rows.at(index); }
};
struct Bars {
  MusicSelectBarManagerReadView snapshot;
  auto readView() const { return snapshot; }
};
namespace long_note_mode { int valueFromId(int mode) { return mode; } }
struct Slot { std::filesystem::path relativePath = "slot.json"; };
auto musicSelectCourseReplaySlotPaths(const MusicSelectBar &, int) {
  return std::optional<std::vector<Slot>>(std::vector<Slot>(4));
}
auto musicSelectChartReplaySlotPaths(const ChartMetaRecord &, int) {
  return std::optional<std::vector<Slot>>(std::vector<Slot>(4));
}
auto musicSelectCourseReplayResultId(const auto &, const Slot &) { return std::optional<int>(7); }
auto musicSelectChartReplayResultId(const auto &, const Slot &) { return std::optional<int>(7); }
enum class ModernReplayFileInventoryStatus { Loaded };
enum class ModernCourseResultReadStatus { Loaded };
enum class ModernChartResultReadStatus { Loaded };
struct ReplayRepository {
  auto GetResolvedProfileRoot() { return std::filesystem::path("."); }
  auto FindModernReplayFileReference(const Slot &) {
    struct Inventory {
      ModernReplayFileInventoryStatus status = ModernReplayFileInventoryStatus::Loaded;
      std::vector<int> entries;
      std::string diagnostic;
    };
    return Inventory{};
  }
  auto LoadModernCourseResult(int) {
    struct Stored {
      ModernCourseResultReadStatus status = ModernCourseResultReadStatus::Loaded;
      std::optional<ModernCourseResultRecord> record = ModernCourseResultRecord{};
      std::string diagnostic;
    };
    return Stored{};
  }
  auto LoadModernChartResult(int) {
    struct Stored {
      ModernChartResultReadStatus status = ModernChartResultReadStatus::Loaded;
      std::optional<ModernChartResultRecord> record = ModernChartResultRecord{};
      std::string diagnostic;
    };
    return Stored{};
  }
};
struct ReplayData { int initialGaugeType = 8, gaugeAutoShift = 9; };
struct CourseSession {
  std::string courseName;
  std::vector<ChartMetaRecord> entries;
  int currentIndex = 0;
  bool applied = false;
  bool autoKeySound = false;
  std::shared_ptr<ReplayData> data = std::make_shared<ReplayData>();
  bool hasCourseReplayStage(int index) { return index == 0; }
  auto currentCourseReplayStageReplay() { return data; }
  void applyReplayStagePlayOptions(const ReplayData &) { applied = true; }
  auto takePreparedCourseChart(int) { return std::make_unique<bms_parser::Chart>(); }
};
using CoursePlaySession = CourseSession;
namespace replay {
struct Loaded {
  std::unique_ptr<bms_parser::Chart> chart = std::make_unique<bms_parser::Chart>();
  std::shared_ptr<ReplayData> replayData = std::make_shared<ReplayData>();
  std::string diagnostic;
  bool ready() const { return true; }
};
struct Consumer {
  Loaded load(const auto &, const auto &, std::atomic_bool &) { return {}; }
};
Consumer makeRuntimeChartReplayConsumer(ReplayRepository &) { return {}; }
Consumer makeRuntimeCourseReplayConsumer(ReplayRepository &) { return {}; }
enum class CourseReplayLaunchMode { Watch };
auto makeCourseReplayLaunchSession(Loaded, CourseReplayLaunchMode, bool, bool) {
  return std::make_shared<CourseSession>();
}
}
namespace main_menu_profile {
struct Selections {
  int pacemakerTarget = 43;
  std::string playOption = "RANDOM";
  int longNoteMode = 2;
  int gaugeType = 3, gaugeAutoShift = 4, gaugeAutoShiftLowerBound = 5;
  int assistOption = 6, ruleset = 7;
  static Selections fromSettings(const auto &) { return {}; }
};
}
auto musicSelectAutoPlayLayout(const ChartMetaRecord &record,
                               const main_menu_profile::Selections &, const auto &) {
  struct Layout { std::string player2; bool flip; };
  return Layout{record.meta.IsDP ? "MIRROR" : "NORMAL", record.meta.IsDP};
}
bool parseAvailable = true;
FixtureMeta parsedMeta;
namespace play_options {
struct PlayOptionReplayInfo {
  std::string option;
  int seed;
  std::string option2;
  int seed2;
};
auto parseChart(const auto &meta, std::atomic_bool &, const char *) {
  parsedMeta = meta;
  return parseAvailable ? std::make_unique<bms_parser::Chart>() : nullptr;
}
PlayOptionReplayInfo applySelectedPlayOptions(bms_parser::Chart &chart, const std::string &option,
                                               const std::string &player2, bool flip) {
  assert(flip == chart.Meta.IsDP);
  return {option, 12, player2, 34};
}
}
void applyEffectiveLongNoteModeToChart(bms_parser::Chart &chart, int mode) { chart.longNoteMode = mode; }
namespace pacemaker { constexpr int kTargetOff = -1; }
using Playback = audio::PlaybackRate;
struct StartOptions {
  int startPosition = 0;
  bool autoKeySound = false, autoPlay = false;
  int gaugeType = 0, gaugeAutoShift = 0;
  int gaugeAutoShiftLowerBound = 0;
  std::string playOption;
  int playOptionSeed = 0;
  std::string playOption2;
  int playOption2Seed = 0;
  bool doublePlayFlip = false;
  int longNoteMode = 0, assistOption = 0;
  std::shared_ptr<ReplayData> replayData;
  int pacemakerTarget = 0;
  std::string tableName, tableLevel;
  Playback playback;
  bool clubMode = false;
  void *returnScene = nullptr;
  bool touchVisualizationEnabled = true, replayGhostRenderingEnabled = true;
  int ruleset = 0;
  int provenance = 0;
  bool ghost = false;
  std::shared_ptr<CourseSession> courseSession;
};
StartOptions makeCourseReplayStageStartOptions(std::shared_ptr<CourseSession> session,
                                               std::shared_ptr<ReplayData> data) {
  return {.gaugeType = data->initialGaugeType, .gaugeAutoShift = data->gaugeAutoShift,
          .replayData = data, .provenance = 77, .courseSession = session};
}
void applyReplayProvenanceToStartOptions(StartOptions &options, const ReplayData &) {
  options.provenance = 77;
}
StartOptions musicSelectGhostBattleOptions(std::shared_ptr<ReplayData> data, const auto &,
    main_menu_profile::Selections, bool, Playback, void *scene) {
  return {.replayData = data, .returnScene = scene, .provenance = 78, .ghost = true};
}
struct TableContext { std::string name = "Table", level = "12"; };
TableContext musicSelectTableContextForLaunch(const MusicSelectBarManagerReadView &) { return {}; }
struct GamePlayScene {
  std::unique_ptr<bms_parser::Chart> chart;
  StartOptions options;
  GamePlayScene(auto &, std::unique_ptr<bms_parser::Chart> value, StartOptions start)
      : chart(std::move(value)), options(std::move(start)) {}
};
struct SceneManager {
  int transitions = 0;
  std::function<void()> pause;
  std::unique_ptr<GamePlayScene> gameplay;
  void changeScene(std::unique_ptr<GamePlayScene> scene, bool retained) {
    assert(retained);
    ++transitions;
    if (pause) pause();
    gameplay = std::move(scene);
  }
};
struct RecordsModal {
  bool loading = false, visible = true;
  std::string status;
  void setLoadInProgress(bool value) { loading = value; }
  void setResultRecallInProgress(bool) {}
  void setIrUploadInProgress(bool) {}
  void reloadRecords(bool) {}
  void setStatus(const std::string &value) { status = value; }
  void showIrFeedback(const std::string &value) { status = value; }
  bool autoKeySound() { return true; }
  bool renderTouchPoints() { return true; }
  bool renderReplayGhosts() { return false; }
  void hide() { visible = false; }
};
struct Jukebox {
  bool success = false, cancel = false;
  int loads = 0;
  std::thread::id loadThread;
  void stop() {}
  audio::playback::BackendOperationResult loadChart(
      bms_parser::Chart &, bool, std::atomic_bool &cancelled) {
    ++loads;
    loadThread = std::this_thread::get_id();
    cancelled = cancel;
    return {.success = success, .diagnostic = "Audio unavailable"};
  }
};
namespace replay_records {
std::string diagnosticOr(const std::string &message, const std::string &fallback) { return message.empty() ? fallback : message; }
bool uploadThrows = false;
std::optional<std::string> irUploadUnavailable(const auto &) { return std::nullopt; }
std::string uploadSavedResult(auto &, int) {
  if (uploadThrows) throw std::runtime_error("upload failed");
  return "queued";
}
}
enum class MusicSelectToolbarControl { Kombo };
struct MusicSelectScene {
  struct Overlay {
    Overlay *skin() { return nullptr; }
    void backgroundChanged(bool) {}
  } *decideOverlay_ = nullptr;
  bool advanceDecideOverlay() { return false; }
  StartOptions replayDecideOptions(const ScoreProvenance &recorded) REPLAY_DECIDE
  int suspensions = 0;
  void suspendForDecide() { ++suspensions; }
  std::optional<StartOptions> initialDecide;
  void showSelectedDecide(auto &, auto *, const auto &, const StartOptions &options, auto beforeShow) {
    beforeShow();
    initialDecide = options;
  }
  void showCourseReplayDecide(auto &context, auto *overlay, const auto &charts, const auto &result,
                              const auto *table, auto beforeShow) COURSE_DECIDE
  void hideDecideOverlay() {}
  void startPreparedChart(std::unique_ptr<bms_parser::Chart> chart, StartOptions options) {
    context.sceneManager->changeScene(
        std::make_unique<GamePlayScene>(context, std::move(chart), std::move(options)), true);
    launching_ = false;
  }
  // Replay cases have no pending kombo notification.
  bool toolbarControlAvailable(MusicSelectToolbarControl) const { assert(false); return false; }
  void openKombo() { assert(false); }

  SceneManager manager;
  struct {
    std::string pendingKomboNotificationProfile;
    struct {
      struct Profile { std::string id; } profile;
      const Profile &activeProfile() const { return profile; }
    } profileManager;
    struct {
      int selectedLnMode = 1, selectedPlaybackRatePercent = 100;
      audio::PlaybackMode selectedPlaybackMode = audio::PlaybackMode::PitchShift;
      bool inputKeysoundEnabled = true, gameplayClubModeEnabled = false;
      int selectedPacemakerTarget = 43;
      struct { std::set<int> selectedSkinEntries{6}; } skin;
      const auto &presentation() const { return *this; }
    } settings;
    struct { unsigned GetLibraryRevision() const { return 0; } } chartRepository;
    ReplayRepository replayRepository;
    Jukebox jukebox;
    SceneManager *sceneManager;
    std::atomic_bool appInBackground = false;
    std::atomic_bool storageMaintenanceActive = false;
    void refreshAudioTimingProfile(bool = false) {}
  } context;
  bool launching_ = false;
  bool sceneActive_ = true, failed_ = false;
  int preloadStops = 0;
  mutable std::mutex preloadMutex_;
  std::filesystem::path preloadedPath_;
  unsigned preloadedRevision_ = 0, libraryRevision_ = 0;
  bool canReusePreloadLocked(const ChartMetaRecord &) const;
  std::unique_ptr<bms_parser::Chart> preloadedChart_;
  Bars bars_;
  RecordsModal modal;
  RecordsModal *recordsModal_ = &modal;
  ReplayRecordTask recordsTask_;
  struct { bool inProgress() const { return false; } } recordsExportJob_;
  struct FileActions { bool active() const { return false; } };
  std::unique_ptr<FileActions> recordFileActions_;
  struct Preload { void cancel() {} };
  Preload *preloadWorker_ = nullptr;
  std::optional<MusicSelectBar> recordsCourse_;
  struct Selection { std::vector<std::filesystem::path> completedChartPaths{"a", "b"}; };
  std::optional<Selection> currentRecordsCourseSelection(const auto &) const { return Selection{}; }
  bool beginRecordsOperation(bool);
  void startRecordsWork(ReplayRecordTask::Work, std::string);
  void finishRecordsLoading();
  void uploadRecord(const ModernChartResultRecord &);
  std::function<bool()> deferred;
  void defer(std::function<bool()> work, int, bool) { deferred = std::move(work); }
  void finishRecordsFailure(const std::string &message) {
    finishRecordsLoading(); modal.status = message;
  }
  void publishRecordsDiagnostic(const std::string &) const {}
  void refreshTaskNotifications() {}
  void update(float);
  void drainRecords() {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (recordsTask_.active() && std::chrono::steady_clock::now() < deadline) {
      update(0);
      std::this_thread::yield();
    }
    assert(!recordsTask_.active() && "record preparation must terminate");
  }
  int soundResumes = 0;
  struct Unzip { void cancelAndWait() {} };
  Unzip *archiveUnzipModal_ = nullptr;
  struct Preview { void reset() {} void silence() {} void resumeDefaultBgm() {} } previewController_;
  Preview *previewAudio_ = nullptr;
  void cancelBrowsingPreload() {}
  void suspendDirectoryLoad() {}
  void cancelDirectoryLoad() {}
  void configureSoundServices() { ++soundResumes; }
  void continueDirectoryRestore() {}
  void selectedBarMoved() {}
  void onApplicationBackgroundChanged(bool);
  MusicSelectScene() {
    context.sceneManager = &manager;
    manager.pause = [this] { sceneActive_ = false; };
  }
  void stopPreloadWorker() { ++preloadStops; preloadedChart_.reset(); preloadedPath_.clear(); }
  void launchCourseReplay(const MusicSelectBar &, int, const MusicSelectBarManagerReadView &);
  void launchSelectedReplay(int);
  void launchChartReplay(const ChartMetaRecord &, const ModernChartResultRecord &, bool = false);
  void launchCourseReplay(const ChartMetaRecord &, const ModernCourseResultRecord &);
  bms_parser::ChartMeta autoPlayMetaForSelection(const ChartMetaRecord &) const;
  void launchAutoPlay(const ChartMetaRecord &);
  auto watchAutoPlay() {
    return [this](const ChartMetaRecord &record) AUTOPLAY_CALLBACK;
  }
};

SCENE_METHODS

void testRecordsStartupFailure() {
  MusicSelectScene scene;
  assert(scene.beginRecordsOperation(false));
  ReplayRecordTask::Work work = [](auto) { assert(false); };
  std::string fallback = "Preparation failed";
  {
    const test_support::FailNextAllocation failure;
    scene.startRecordsWork(std::move(work), std::move(fallback));
  }
  assert(!scene.launching_ && !scene.modal.loading && !scene.recordsTask_.active());
  assert(scene.soundResumes == 1 && !scene.modal.status.empty());
  assert(scene.beginRecordsOperation(false));
  scene.startRecordsWork([](auto) {}, "unused");
  scene.drainRecords();
  assert(!scene.launching_ && !scene.modal.loading);
}

void testReplayAudio(int path) {
  std::ofstream("slot.json") << "fixture";
  for (int outcome = 0; outcome < 3; ++outcome) {
    MusicSelectScene scene;
    if (path == 1) scene.bars_.snapshot.rows.front().kind = skin::MusicSelectBarKind::Grade;
    const auto launch = [&] {
      if (path >= 2) scene.launchChartReplay({}, {}, path == 3);
      else scene.launchSelectedReplay(0);
    };
    for (int blocked = 0; blocked < 3; ++blocked) {
      scene.sceneActive_ = blocked != 0;
      scene.failed_ = blocked == 1;
      scene.context.appInBackground = blocked == 2;
      launch();
      assert(scene.context.jukebox.loads == 0 && scene.preloadStops == 0 && scene.manager.transitions == 0);
    }
    scene.sceneActive_ = true;
    scene.failed_ = false;
    scene.context.appInBackground = false;
    scene.context.settings.gameplayClubModeEnabled = outcome == 0;
    scene.context.jukebox.success = outcome == 0;
    scene.context.jukebox.cancel = outcome == 2;
    launch();
    assert(scene.launching_ && scene.modal.loading && scene.manager.transitions == 0);
    const auto &initial = scene.initialDecide;
    assert(initial && scene.suspensions == 1);
    assert(initial->gaugeType == (path == 3 ? 3 : 8) && !initial->autoPlay);
    assert(initial->playOption == "MIRROR" && initial->playOption2 == "S-RANDOM" &&
           initial->doublePlayFlip);
    if (path == 1) assert(initial->courseSession && initial->courseSession->entries.size() == 2);
    assert(initial->tableName == "Table" && initial->tableLevel == "12");
    // Background preparation must never perform the transition itself.
    scene.context.appInBackground = true;
    scene.onApplicationBackgroundChanged(true);
    scene.update(0);
    assert(scene.manager.transitions == 0 && scene.recordsTask_.active());
    scene.context.appInBackground = false;
    scene.onApplicationBackgroundChanged(false);
    scene.drainRecords();
    assert(!scene.launching_ && !scene.modal.loading);
    assert(scene.context.jukebox.loadThread != std::this_thread::get_id());
    if (outcome == 2) {
      assert(scene.manager.transitions == 0 && scene.modal.visible);
      assert(scene.soundResumes == 1);
      assert(bms_parser::Chart::alive == 0 && "cancelled preparation releases the chart");
      continue;
    }
    assert(scene.manager.transitions == 1 && "audio failure without cancellation must still launch");
    assert(scene.soundResumes == 0 && "gameplay handoff must not revive selector audio");
    const auto &options = scene.manager.gameplay->options;
    assert(options.returnScene == &scene && options.replayData);
    assert(options.provenance == (path == 3 ? 78 : 77));
    assert(options.ghost == (path == 3));
    if (path == 3) assert(options.clubMode == (outcome == 0));
    assert(options.tableName == "Table" && options.tableLevel == "12");
    if (path != 3) {
      assert(options.gaugeType == 8 && options.gaugeAutoShift == 9);
      assert(options.pacemakerTarget == 43);
    }
    if (path == 1) assert(options.courseSession && options.courseSession->applied);
    if (path == 2) assert(options.autoKeySound);
    if (path == 2) assert(options.touchVisualizationEnabled && !options.replayGhostRenderingEnabled);
    assert(!scene.modal.visible);
  }
}

void testAutoPlayAudio() {
  for (int outcome = 0; outcome < 4; ++outcome) {
    MusicSelectScene scene;
    scene.sceneActive_ = false;
    scene.launchAutoPlay({});
    assert(scene.context.jukebox.loads == 0 && scene.preloadStops == 0);
    scene.sceneActive_ = true;
    parseAvailable = outcome != 2;
    scene.context.settings.gameplayClubModeEnabled = outcome == 0;
    if (outcome == 0) {
      scene.context.settings.selectedPlaybackRatePercent = 80;
      scene.context.settings.selectedPlaybackMode = audio::PlaybackMode::TimeStretch;
    }
    scene.context.jukebox.success = outcome == 0;
    scene.context.jukebox.cancel = outcome == 3;
    ChartMetaRecord record;
    record.meta.RandomSeed = 1;
    record.meta.RandomPrng = "stored";
    record.meta.RandomValues = {1};
    scene.preloadedPath_ = record.meta.BmsPath;
    scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
    scene.preloadedChart_->Meta.RandomSeed = 77;
    scene.preloadedChart_->Meta.RandomPrng = "prepared";
    scene.preloadedChart_->Meta.RandomValues = {2, 3};
    if (outcome == 1) scene.preloadedChart_->Meta.BmsPath = "other.bms";
    scene.watchAutoPlay()(record);
    assert(scene.manager.transitions == 0 && scene.modal.loading);
    const auto &initial = scene.initialDecide;
    assert(initial && initial->autoPlay && initial->gaugeType == 3 && scene.suspensions == 1);
    assert(initial->playOption == "RANDOM" && initial->playOption2 == "MIRROR" &&
           initial->doublePlayFlip);
    // A failed foreground operation must restore audio without relying on an
    // unrelated background/foreground notification to request recovery.
    if (outcome != 2) {
      scene.context.appInBackground = true;
      scene.onApplicationBackgroundChanged(true);
      scene.update(0);
      scene.context.appInBackground = false;
      scene.onApplicationBackgroundChanged(false);
    }
    scene.drainRecords();
    assert(!scene.launching_ && !scene.modal.loading);
    if (outcome >= 2) {
      assert(scene.manager.transitions == 0 && scene.modal.visible);
      assert(scene.soundResumes == 1);
      assert(bms_parser::Chart::alive == 0);
      continue;
    }
    assert(scene.manager.transitions == 1 && !scene.modal.visible);
    const auto &options = scene.manager.gameplay->options;
    assert(options.autoPlay && options.autoKeySound && options.returnScene == &scene);
    assert(options.tableName == initial->tableName && options.tableLevel == initial->tableLevel);
    assert(options.clubMode == (outcome == 0));
    assert(!options.touchVisualizationEnabled && !options.replayGhostRenderingEnabled);
    if (outcome == 0) {
      assert(parsedMeta.RandomSeed == 77 && parsedMeta.RandomPrng == "prepared");
      assert((parsedMeta.RandomValues == std::vector<int>{2, 3}));
    } else {
      assert(!parsedMeta.RandomSeed && !parsedMeta.RandomPrng && parsedMeta.RandomValues.empty());
    }
    assert(options.playOption == "RANDOM" && options.playOptionSeed == 12);
    assert(options.playOption2 == initial->playOption2 && options.playOption2Seed == 34 &&
           options.doublePlayFlip == initial->doublePlayFlip);
    assert(options.gaugeType == 3 && options.gaugeAutoShift == 4 && options.gaugeAutoShiftLowerBound == 5);
    assert(options.longNoteMode == 2 && options.assistOption == 6 && options.ruleset == 7);
    assert(options.pacemakerTarget == pacemaker::kTargetOff);
    assert(options.playback.percent == (outcome == 0 ? 80 : 100));
    assert(options.playback.mode == (outcome == 0 ? audio::PlaybackMode::TimeStretch
                                                  : audio::PlaybackMode::PitchShift));
    assert(scene.manager.gameplay->chart->longNoteMode == 2 && bms_parser::Chart::alive == 1);
    assert(scene.context.jukebox.loadThread != std::this_thread::get_id());
  }
}

void testUploadAudio() {
  for (bool fail : {false, true}) {
    MusicSelectScene scene;
    replay_records::uploadThrows = fail;
    scene.uploadRecord({});
    assert(scene.launching_ && scene.deferred);
    scene.deferred();
    assert(!scene.launching_ && scene.preloadStops == 1);
    assert(scene.soundResumes == 1 && "IR upload completion restores selector audio");
  }
}

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const std::string test = argv[1];
  if (test == "0") {
    testRecordsStartupFailure();
    testReplayAudio(0);
  }
  else if (test == "1") testReplayAudio(1);
  else if (test == "2") testReplayAudio(2);
  else if (test == "3") testReplayAudio(3);
  else if (test == "4") testAutoPlayAudio();
  else if (test == "5") testUploadAudio();
  else return 2;
}
