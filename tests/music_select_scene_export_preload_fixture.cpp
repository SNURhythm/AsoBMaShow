namespace downloads {
inline bool browserFocused = false;
inline bool browserHasInputFocus() { return browserFocused; }
}
#include "REPOSITORY_ROOT/src/ChartLaneOptions.h"
#include "REPOSITORY_ROOT/src/replay/ReplayExportJob.h"
#include "REPOSITORY_ROOT/src/scene/ReplayRecordTask.h"
#include "REPOSITORY_ROOT/tests/support/AllocationFailure.h"
#include <atomic>
#include <algorithm>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using path_t = std::string;
std::string fspath_to_path_t(std::string_view path) { return std::string(path); }
std::string utf8_to_path_t(std::string_view path) { return std::string(path); }
std::string fspath_to_utf8(std::string_view path) { return std::string(path); }
void SDL_Log(const char *, ...) {}

struct Metadata {
  std::string BmsPath = "selected-bga.bms";
  std::string SHA256 = std::string(64, 'a');
  bool IsDP = false;
  int LnMode = 0;
  std::optional<unsigned int> RandomSeed;
  std::optional<std::string> RandomPrng;
  std::vector<int> RandomValues;
};
struct MetadataCopyCounter {
  static inline std::atomic<int> copies = 0;
  MetadataCopyCounter() = default;
  MetadataCopyCounter(const MetadataCopyCounter &) { ++copies; }
  MetadataCopyCounter &operator=(const MetadataCopyCounter &) { ++copies; return *this; }
  MetadataCopyCounter(MetadataCopyCounter &&) = default;
  MetadataCopyCounter &operator=(MetadataCopyCounter &&) = default;
};
struct ChartMetaRecord {
  Metadata meta;
  bool solidArchive = false;
  bool unzipAll = false;
  bool unavailable = false;
  MetadataCopyCounter counter;
};
namespace bms_parser {
using ChartMeta = Metadata;
struct Chart {
  Metadata Meta;
  std::shared_ptr<int> lifetime = std::make_shared<int>(0);
};
}

WORKER_DECLARATION
WORKER_METHODS

struct Settings {
  struct { std::map<int, int> selectedSkinEntries; } skin;
  const Settings &presentation() const { return *this; }
  struct { struct { float masterVolume = 1, keysoundVolume = 1, bgmVolume = 1; } audio; } audioVideo;
  int skinPlayer2RandomOption = 0;
  int selectedPlaybackRatePercent = 100;
  int selectedPlaybackMode = 0;
  bool gameplayClubModeEnabled = false;
  bool inputKeysoundEnabled = true;
  int skinDoublePlayOption = 0;
  bool archiveChartPreviewEnabled = false;
};
namespace main_menu_profile {
struct Selections {
  std::string playOption = "OFF";
  std::string longNoteMode = "LN";
  int gaugeType = 0;
  int gaugeAutoShift = 0;
  int gaugeAutoShiftLowerBound = 0;
  int assistOption = 0;
  int ruleset = 0;
  std::string pacemakerTarget = "A";
  inline static int callsUntilFailure = 0;
  static Selections fromSettings(const Settings &) {
    if (callsUntilFailure > 0 && --callsUntilFailure == 0) throw std::bad_alloc{};
    return {};
  }
};
}
auto musicSelectAutoPlayLayout(const ChartMetaRecord &, const main_menu_profile::Selections &,
                               const Settings &) {
  struct Layout { std::string player2 = "NORMAL"; bool flip = false; };
  return Layout{};
}
bool preparationAvailable = true;
namespace play_options {
struct PlayOptionReplayInfo {
  std::string option;
  int seed = 0;
  std::string option2;
  int seed2 = 0;
};
std::unique_ptr<bms_parser::Chart> parseChart(
    const Metadata &meta, std::atomic_bool &, const char *) {
  if (!preparationAvailable) return nullptr;
  return std::make_unique<bms_parser::Chart>(bms_parser::Chart{meta});
}
PlayOptionReplayInfo applySelectedPlayOptions(bms_parser::Chart &, const std::string &,
                                               const std::string &, bool) {
  return {};
}
bool applyPlayOptionModifier(bms_parser::Chart &, const std::string &,
                             std::nullopt_t, int, std::string &, int &, const char *) {
  return true;
}
}
namespace long_note_mode {
int valueFromId(const std::string &) { return 0; }
}
int normalizeChartLongNoteModeValue(int value) { return value; }
void applyEffectiveLongNoteModeToChart(bms_parser::Chart &, int) {}
void applyDoublePlayFlipToChart(bms_parser::Chart &) {
  assert(false && "single-play charts do not flip");
}
struct ModernChartResultRecord {};
struct ReplayData {};
namespace replay {
std::optional<std::string> beatorajaReplayOptionName(int) { return "OFF"; }
struct Loaded {
  std::unique_ptr<bms_parser::Chart> chart;
  std::unique_ptr<ReplayData> replayData = std::make_unique<ReplayData>();
  bool ready() const { return chart != nullptr; }
  std::string diagnostic;
};
struct Consumer {
  Loaded load(const ModernChartResultRecord &, const std::string &path,
              std::atomic_bool &cancelled) {
    return {play_options::parseChart(Metadata{path}, cancelled, "replay")};
  }
};
Consumer makeRuntimeChartReplayConsumer(int) { return {}; }
}
namespace audio {
PREVIEW_GAIN_TYPES
struct PlaybackRate { int percent; int mode; };
}
namespace replay_autoplay {
using Playback = audio::PlaybackRate;
ReplayData BuildReplayData(bms_parser::Chart &, int, int, Playback,
                           const std::string &, int, const std::string &, int,
                           int, bool, int, int, bool) { return {}; }
}
namespace replay_records {
std::string diagnosticOr(const std::string &message, const char *fallback) { return message.empty() ? fallback : message; }
}
struct Modal {
  bool exporting = false;
  bool visible = false;
  bool progressVisible = false;
  std::string status;
  void hide() { visible = false; }
  void resize(int, int) {}
  void update() {}
  void cancelAndWait() {}
  bool isVisible() const { return visible; }
  bool inProgress() const { return false; }
  void setExportInProgress(bool value) { exporting = value; }
  void showExportProgress(const std::string &, const std::string &) { progressVisible = true; }
  void returnToList(const std::string &message) {
    progressVisible = false;
    status = message;
  }
};
struct Repository {
  std::uint64_t revision = 0;
  std::uint64_t GetRevision() const { return revision; }
  std::uint64_t GetLibraryRevision() const { return revision; }
};
struct Context {
  void refreshAudioTimingProfile(bool = false) {}
  std::string pendingKomboNotificationProfile;
  struct {
    struct Profile { std::string id; } profile;
    const Profile &activeProfile() const { return profile; }
  } profileManager;
  std::atomic<std::uint64_t> irRankingEvidenceRevision{0};
  struct {
    std::atomic_int stops = 0, loads = 0;
    void stop() { ++stops; }
    struct Result { bool success = true; };
    Result loadChart(bms_parser::Chart &, bool, std::atomic_bool &) { ++loads; return {}; }
  } jukebox;
  using AudioSettings = decltype(Settings{}.audioVideo.audio);
  std::vector<std::string> audioEvents;
  struct {
    std::vector<AudioSettings> applied;
    std::vector<std::string> *events;
    void applyMixer(const AudioSettings &settings) {
      applied.push_back(settings);
      events->push_back("apply");
    }
  } audioDeviceManager{{}, &audioEvents};
  std::vector<AudioSettings> savedAudio;
  bool saveSettings() {
    savedAudio.push_back(settings.audioVideo.audio);
    audioEvents.push_back("save");
    return true;
  }
  Settings settings;
  int replayRepository = 0;
  Repository chartRepository;
  Repository scoreRepository;
  std::atomic_bool appInBackground = false;
  std::atomic_bool storageMaintenanceActive = false;
  std::atomic_uint64_t irAccountEvidenceRevision = 0;
  struct SceneManager *sceneManager = nullptr;
  std::atomic_bool visualsLoaded = false;
  std::atomic_bool exportEntered = false;
  std::atomic_bool releaseExport = false;
  ReplayVideoExportResult exportResult{true, {}, "Exported"};
  Metadata exportedMeta;
  std::function<void()> checkHandoff;
};
struct ReplayVideoExporter {
  static ReplayVideoExportResult Export(Context &context, bms_parser::Chart *chart,
                                        const ReplayData &, ReplayVideoExportOptions) {
    context.checkHandoff();
    context.exportedMeta = chart->Meta;
    context.visualsLoaded = false;
    context.exportEntered = true;
    while (!context.releaseExport.load()) std::this_thread::yield();
    return context.exportResult;
  }
};
namespace skin {
enum class MusicSelectBarKind { Song, Hash, Folder, SameFolder, SearchWord, Grade, RandomCourse };
enum class MusicSelectSkinActionKind { Event, FloatWriter, StringWriter };
struct Action {
  MusicSelectSkinActionKind kind = MusicSelectSkinActionKind::Event;
  int selector = 15;
  double floatValue = 0;
  std::string stringValue;
};
}
std::optional<int> numericSelector(int value) { return value; }
std::string selectorName(int) { return {}; }
struct PublishedActions {
  std::vector<skin::Action> actions;
  auto takePublishedActions() { return std::exchange(actions, {}); }
};
struct MusicSelectBarId {
  std::string value;
  bool operator==(const MusicSelectBarId &) const = default;
};
struct Bar {
  skin::MusicSelectBarKind kind = skin::MusicSelectBarKind::Song;
  std::optional<ChartMetaRecord> chart = ChartMetaRecord{};
  MusicSelectBarId id{"song"};
  bool childrenLoaded = false;
};
using MusicSelectBar = Bar;
bool musicSelectIsSolidArchiveDirectory(const Bar &) { return false; }
bool musicSelectIsSolidArchiveAction(const Bar &) { return false; }
bool musicSelectIsUnzipAllAction(const Bar &) { return false; }
bool musicSelectIsRandomSelectBar(const Bar &bar) {
  return bar.id.value == "action:random-select" ||
         bar.id.value == "action:random-select-no-play" ||
         bar.id.value == "action:random-select-failed";
}
struct Bars {
  struct Rows {
    std::string error;
    const std::string &diagnostic() const { return error; }
  };
  std::shared_ptr<Rows> rowProvider;
  std::vector<Bar> directoryBars;
  void setSelectedPosition(float) {}
  std::vector<Bar> rows{Bar{}};
  std::size_t selectedIndex = 0;
  std::optional<Bar> randomSong;
  int randomResolutions = 0;
  std::optional<Bar> resolveRandomSelection() {
    ++randomResolutions;
    return randomSong;
  }
  const Bars &readView() const { return *this; }
  std::size_t rowCount() const { return rows.size(); }
  const Bar &rowAt(std::size_t index) const { return rows.at(index); }
  bool select(const MusicSelectBarId &id) {
    rows.front().kind = id.value == "hash" ? skin::MusicSelectBarKind::Hash
                                         : skin::MusicSelectBarKind::Song;
    rows.front().id = id;
    return true;
  }
  bool open(const MusicSelectBarId &) {
    rows.front().kind = skin::MusicSelectBarKind::Song;
    rows.front().id = {"song"};
    return true;
  }
  void installFolderStatus(const MusicSelectBarId &, int) {}
};

struct StartOptions {
  int startPosition;
  bool autoKeySound, autoPlay;
  int gaugeType, gaugeAutoShift, gaugeAutoShiftLowerBound;
  std::string playOption;
  int playOptionSeed;
  std::string playOption2;
  int playOption2Seed;
  bool doublePlayFlip;
  int longNoteMode, assistOption;
  std::string pacemakerTarget;
  std::string tableName, tableLevel;
  bool practiceMode;
  audio::PlaybackRate playback;
  bool clubMode;
  void *returnScene;
  int ruleset;
};
struct GamePlayScene {
  std::unique_ptr<bms_parser::Chart> chart;
  bool doublePlayFlip;
  GamePlayScene(Context &, std::unique_ptr<bms_parser::Chart> value, StartOptions options)
      : chart(std::move(value)), doublePlayFlip(options.doublePlayFlip) {}
};
struct SceneManager {
  int launches = 0;
  std::function<void()> pause;
  std::unique_ptr<GamePlayScene> gameplay;
  void changeScene(std::unique_ptr<GamePlayScene> value, bool retained) {
    assert(retained);
    ++launches;
    pause();
    gameplay = std::move(value);
  }
};
auto musicSelectTableContextForLaunch(const Bars &) {
  struct Table { std::string name = "table", level = "12"; };
  return Table{};
}
namespace rendering { int window_width = 1280, window_height = 720; }
namespace platform_open { bool openExternalUrl(const std::string &, std::string &) { return true; } }
struct View {
  View *skin() { return nullptr; }
  void backgroundChanged(bool) {}
  void setViewportSize(int, int) {}
  void setSize(int, int) {}
  void resize(int, int) {}
  bool getVisible() { return false; }
};
struct ExternalUrl {
  struct Snapshot { int generation; bool finished; std::optional<std::string> url; };
  Snapshot snapshot() { return {}; }
  void close(int) {}
};
struct FolderStatus {
  struct Result { std::string error; MusicSelectBarId id; int frame; };
  std::vector<Result> takeResults() { return {}; }
  void cancel() {}
};
struct Preview {
  bool suppressed = false;
  int plays = 0;
  struct Request { std::optional<std::filesystem::path> path; std::filesystem::path chartPath; bool highlight = true; };
  void observeSelection(int, int) {}
  std::optional<Request> update(int, bool) { return std::nullopt; }
  void switchTo(std::optional<std::filesystem::path>, std::filesystem::path = {}, bool = true) {
    if (!suppressed) ++plays;
  }
  void reset() {}
  void silence() { suppressed = true; }
  void silenceAndWait() { silence(); }
  void resumeDefaultBgm() { suppressed = false; }
  int decideSounds = 0;
  void playDecide() { ++decideSounds; }
};
int previewSelection(const Bars &, const Settings &) { return 0; }
namespace kombo { inline int day=0; int today() { return day; } }

enum class MusicSelectToolbarControl { Kombo };
struct MusicSelectScene {
  void startPreparedChart(std::unique_ptr<bms_parser::Chart> chart, StartOptions options) {
    context.sceneManager->changeScene(
        std::make_unique<GamePlayScene>(context, std::move(chart), std::move(options)), true);
    launching_ = false;
  }
  // Export/preload cases have no pending kombo assignment or notification.
  std::string pendingKomboAssignment_;
  void openKomboAssignment(const std::string &) { assert(false); }
  bool toolbarControlAvailable(MusicSelectToolbarControl) const { assert(false); return false; }
  void openKombo() { assert(false); }
  void defer(std::function<bool()>, int, bool) { assert(false); }

  void updateRankingsModal() {}

  void closeRankings() {}

  struct RevealMenu {
    void dismiss() {}
    void setViewportSize(int, int) {}
    bool isOpen() const { return false; }
  };
  std::unique_ptr<RevealMenu> revealContextMenu_;

  void resetFailedLaunch(std::uint64_t generation);
  Modal *archiveUnzipModal_ = nullptr, *findBmsModal_ = nullptr, *readmeModal_ = nullptr;
  bool selectorInputBlocked() const { return launching_; }
  void startArchiveUnzip(const ChartMetaRecord &) {}
  PublishedActions *skinSession_ = nullptr;
  Preview *systemSound_ = nullptr;
  int rankingOffset_ = 0;
  struct { int totalPlayers = 0, offset = 0; } ranking_;
  int eventsDispatched = 0;
  void executeEvent(const skin::Action &) { ++eventsDispatched; launchSelected(false, false); }
  void search(const std::string &) {}
  void launchCourse(const Bar &, bool) {}
  void showDecideOverlay(const ChartMetaRecord &, bool) {}
  int overlayDismissals = 0;
  void hideDecideOverlay() { ++overlayDismissals; }
  void syncToolbar() {}
  void refreshToolbarAvailability() {}
  void configureSoundServices() {}
  void startInputListening() {}
  void onApplicationBackgroundChanged(bool);
  std::mutex postedMutex_;
  std::vector<std::function<bool()>> posted_;
  void postDeferred(std::function<bool()> callback) {
    std::lock_guard lock(postedMutex_);
    posted_.push_back(std::move(callback));
  }
  void resumeGoalNavigation() {}
  void onResume();
  Context context;
  Bars bars_;
  bool launching_ = false;
  bool sceneActive_ = true, failed_ = false;
  std::uint64_t launchGeneration_ = 0;
  std::atomic_bool launchCancelled_ = false;
  std::jthread launchThread_;
  std::optional<int> folderStatusRowsRevision_;
  struct PendingPreloadLaunch { ChartMetaRecord record; bool autoplay, practice; std::uint64_t revision = 0; };
  std::optional<PendingPreloadLaunch> pendingLaunch_;
  std::vector<MusicSelectBarId> restoreDirectories_;
  std::vector<MusicSelectBar> restoreDirectoryBars_;
  std::optional<MusicSelectBarId> restoreSelection_;
  int directoryPublications = 0, inputConsumptions = 0;
  bool hashDirectoryOpen = false;
  std::function<void()> logicalHandoff, actionHandoff;
  int irExternalUrlGeneration_ = 0;
  ExternalUrl *irExternalUrlService_ = nullptr;
  View *toolbar_ = nullptr, *searchOverlay_ = nullptr, *modalLayer_ = nullptr;
  View *modalOverlayPortal_ = nullptr, *playOptionsModal_ = nullptr, *tasksModal_ = nullptr;
  View *decideOverlay_ = nullptr;
  bool advanceDecideOverlay() { return false; }
  std::uint64_t irAccountEvidenceRevision_ = 0;
  std::optional<std::int64_t> startInputMicros_;
  FolderStatus *folderStatusLoader_ = nullptr;
  std::optional<std::chrono::steady_clock::time_point> folderStatusRetryAt_;
  Preview previewController_;
  Preview *previewAudio_ = nullptr;
  const std::shared_ptr<audio::LivePreviewGains> previewGains_ =
      std::make_shared<audio::LivePreviewGains>();
  void publishPreviewGains() PUBLISH_PREVIEW_GAINS
  int songBarChangeMicros_ = 0;
  int elapsedMicros() { return 1000; }
  void refreshTasksModal() {}
  void refreshTaskNotifications() {}
  void applyRecordsExportProgress() {}
  void consumeLogicalInput() { ++inputConsumptions; if (logicalHandoff) logicalHandoff(); }
  void consumeActions() { ++inputConsumptions; if (actionHandoff) actionHandoff(); }
  void stopInputListening() {}
  void applyDirectoryLoads() { ++directoryPublications; }
  void requestFolderStatus(const Bars &) {}
  void updateRanking() {}
  void openDownload() {}
  void launchSelected(bool, bool) {}
  void suspendDirectoryLoad() {}
  void cancelDirectoryLoad() { restoreDirectories_.clear(); }
  bool openSameFolder(bool) { return false; }
  bool restoreGoalDirectory(const Bar &) { return false; }
  void requestDirectoryLoad(const Bar &) { assert(false); }
  bool loadDirectoryChildren(const Bar &bar) {
    assert(bar.kind == skin::MusicSelectBarKind::Hash);
    ++directoryPublications;
    return true;
  }
  void continueDirectoryRestore();
  void tryCompletePendingPreloadLaunch();
  void update(float);
  void onPause();
  ChartPreloadWorker *preloadWorker_ = nullptr;
  mutable std::mutex preloadMutex_;
  std::unique_ptr<bms_parser::Chart> preloadedChart_;
  std::shared_ptr<int> preloadedPreviewCache_;
  std::string preloadedPath_, preloadedHash_;
  std::uint64_t preloadedRevision_ = 0;
  bool canReusePreloadLocked(const ChartMetaRecord &) const;
  Modal *recordsModal_ = nullptr;
  replay::ReplayExportJob recordsExportJob_;
  ReplayRecordTask recordsTask_;
  struct FileActions { bool active() const { return false; } };
  std::unique_ptr<FileActions> recordFileActions_;
  void finishRecordsLoading() { launching_ = false; }
  void publishRecordsDiagnostic(const std::string &) const {}
  void updateRecordServices() {}
  bool beginRecordsExport(const std::string &);
  std::uint64_t libraryRevision_ = 0;
  std::uint64_t scoreRevision_ = 0;
  int assignmentDayId_ = kombo::today();
  std::uint64_t irRankingEvidenceRevision_ = 0;
  std::optional<int> rankingRequest_;
  std::int64_t rankingLoadAtMicros_ = -1;
  std::map<int, int> rankingCache_;
  void reloadLibrary(bool restoreSelection = true) {
    assert(restoreSelection);
    libraryRevision_ = context.chartRepository.GetLibraryRevision();
    scoreRevision_ = context.scoreRepository.GetRevision();
    assignmentDayId_ = kombo::today();
    if (hashDirectoryOpen) {
      restoreDirectories_ = {MusicSelectBarId{"hash"}};
      restoreSelection_ = MusicSelectBarId{"song"};
    }
    if (!restoreDirectories_.empty()) continueDirectoryRestore();
  }
  void selectedBarMoved() { startPreloadForSelection(); }
  void refreshRepositoryRevisions();
  void startPreloadForSelection();
  void cancelBrowsingPreload();
  void onMemoryPressure();
  void stopPreloadWorker();
  std::unique_ptr<bms_parser::Chart> takePreloadedChart(
      const ChartMetaRecord &, play_options::PlayOptionReplayInfo &, int &);
  void launchChartReplayExport(const ChartMetaRecord &, const ModernChartResultRecord &,
                               ReplayVideoExportOptions);
  bms_parser::ChartMeta autoPlayMetaForSelection(const ChartMetaRecord &) const;
  void launchAutoPlayExport(const ChartMetaRecord &, ReplayVideoExportOptions);
  void applyRecordsExportResult();
};

SCENE_METHODS

int failures = 0;
std::string caseName;
void expect(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::cerr << caseName << ": " << message << '\n';
  }
}

void runCase(bool autoplay, bool active, int outcome, bool withModal) {
  caseName = std::string(autoplay ? "autoplay" : "replay") +
             (active ? "/active/" : "/idle/") + std::to_string(outcome) +
             (withModal ? "/modal" : "/no-modal");
  MusicSelectScene scene;
  Preview preview;
  scene.previewAudio_ = &preview;
  Modal modal;
  if (withModal) scene.recordsModal_ = &modal;
  ChartPreloadWorker worker(std::chrono::milliseconds(0));
  scene.preloadWorker_ = &worker;
  ChartMetaRecord record;
  record.meta.RandomSeed = 1;
  record.meta.RandomPrng = "library";
  record.meta.RandomValues = {1};
  std::atomic_bool preloadEntered = false;
  std::atomic_bool preloadFinished = false;
  std::atomic_bool holdPreload = active;
  worker.configure([&](const ChartMetaRecord &requested, std::atomic_bool &cancelled) {
    preloadEntered = true;
    while (holdPreload.load() && !cancelled.load()) std::this_thread::yield();
    {
      std::lock_guard lock(scene.preloadMutex_);
      scene.context.visualsLoaded = true;
      scene.preloadedChart_ = std::make_unique<bms_parser::Chart>(
          bms_parser::Chart{requested.meta});
      auto &meta = scene.preloadedChart_->Meta;
      meta.RandomSeed = 77;
      meta.RandomPrng = "prepared";
      meta.RandomValues = {2, 3};
      if (autoplay && !scene.context.releaseExport.load()) {
        if (outcome == 1) scene.preloadedPath_ = "stale.bms";
        if (outcome == 2) meta.BmsPath = "stale.bms";
      }
    }
    preloadFinished = true;
  });
  scene.startPreloadForSelection();
  while (!preloadEntered.load()) std::this_thread::yield();
  if (!active) {
    while (!preloadFinished.load()) std::this_thread::yield();
    while (worker.isRequesting(record.meta.BmsPath)) std::this_thread::yield();
  }
  scene.context.checkHandoff = [&] {
    expect(preloadFinished.load(), "export must join the active preload before taking visuals");
    std::lock_guard lock(scene.preloadMutex_);
    expect(!scene.preloadedChart_ && scene.preloadedPath_.empty(),
           "export must invalidate reusable publication after joining");
  };
  preparationAvailable = outcome != 3;
  if (outcome == 1) scene.context.exportResult = {false, {}, "Encoding unavailable"};
  if (outcome == 2) scene.context.exportResult = {false, {}, "No Chart"};
  if (autoplay) scene.launchAutoPlayExport(record, {});
  else scene.launchChartReplayExport(record, {}, {});
  preview.switchTo("during-export.ogg");
  expect(preview.plays == 0, "export must suppress preview requests");
  if (outcome != 3) {
    while (!scene.context.exportEntered.load()) std::this_thread::yield();
    if (autoplay) {
      const auto &meta = scene.context.exportedMeta;
      if (!active && outcome == 0) {
        expect(meta.RandomSeed == 77 && meta.RandomPrng == "prepared" &&
                   meta.RandomValues == std::vector<int>{2, 3},
               "autoplay export must reuse the completed matching preview branch");
      } else {
        expect(!meta.RandomSeed && !meta.RandomPrng && meta.RandomValues.empty(),
               "absent, unfinished or stale previews must allow a new branch");
      }
    }
  } else {
    scene.recordsExportJob_.cancelAndWait();
  }
  expect(scene.recordsExportJob_.inProgress(), "export lock must last until result delivery");
  if (withModal) expect(modal.exporting && modal.progressVisible, "export must show progress");
  ++scene.context.scoreRepository.revision;
  scene.refreshRepositoryRevisions();
  ++scene.context.chartRepository.revision;
  scene.refreshRepositoryRevisions();
  scene.startPreloadForSelection();
  {
    std::lock_guard lock(scene.preloadMutex_);
    expect(scene.preloadedPath_.empty(), "revision refresh must not queue preload during export");
  }
  scene.context.releaseExport = true;
  while (scene.recordsExportJob_.inProgress()) {
    scene.applyRecordsExportResult();
    std::this_thread::yield();
  }
  expect(!scene.recordsExportJob_.inProgress(), "all outcomes must release the export lock");
  preview.switchTo("next-song.ogg");
  expect(preview.plays == 1, "finished export must admit subsequent previews");
  if (withModal) {
    expect(!modal.exporting && !modal.progressVisible && !modal.status.empty(),
           "all outcomes must restore records UI with a result");
  }
  play_options::PlayOptionReplayInfo playInfo;
  int lnMode = 0;
  auto cached = scene.takePreloadedChart(record, playInfo, lnMode);
  expect(!cached || scene.context.visualsLoaded.load(),
         "post-export cached chart must have freshly restored BGA");
  cached.reset();
  worker.stop();
  scene.stopPreloadWorker();
  holdPreload = false;
  preloadFinished = false;
  preparationAvailable = true;
  scene.context.visualsLoaded = false;
  scene.startPreloadForSelection();
  while (!preloadFinished.load()) std::this_thread::yield();
  expect(scene.context.visualsLoaded.load(), "preloading must recover and restore BGA after export");
  cached = scene.takePreloadedChart(record, playInfo, lnMode);
  expect(cached != nullptr,
         "fresh post-export load must become reusable");
  cached.reset();
  scene.stopPreloadWorker();
}

void testExportStartupFailureRestoresRecords() {
  for (bool withModal : {false, true}) {
    caseName = withModal ? "startup-failure/modal" : "startup-failure/no-modal";
    std::atomic_bool ran = false;
    Modal modal;
    MusicSelectScene scene;
    if (withModal) scene.recordsModal_ = &modal;
    expect(scene.beginRecordsExport("Export"), "startup failure reserves the export");
    replay::ReplayExportJob::Work work = [&](const auto &, auto &) {
      ran = true;
      return ReplayVideoExportResult{};
    };
    ReplayVideoExportOptions options;
    bool threw = false;
    try {
      const test_support::FailNextAllocation failure;
      scene.recordsExportJob_.start(std::move(options), std::move(work));
    } catch (const std::bad_alloc &) {
      threw = true;
    }
    expect(!threw, "startup failure must reach the selector result consumer");
    if (threw) continue;
    expect(!ran && !scene.recordsExportJob_.hasWorker() &&
               scene.recordsExportJob_.inProgress(),
           "failed startup keeps export ownership until result consumption");
    scene.applyRecordsExportResult();
    expect(!scene.recordsExportJob_.inProgress(), "startup failure releases selector admission");
    if (withModal) {
      expect(!modal.exporting && !modal.progressVisible && !modal.status.empty(),
             "startup failure restores Records with its diagnostic");
    }
    scene.applyRecordsExportResult();
    expect(!scene.recordsExportJob_.takeResult(), "startup failure is consumed once");
  }
}

void testSamePathPreloadIdentity() {
  for (int version : {0, 1, 2, 3}) {
    MusicSelectScene scene;
    Preview preview;
    scene.previewAudio_ = &preview;
    scene.startPreloadForSelection();
    auto &record = *scene.bars_.rows.front().chart;
    scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
    scene.preloadedChart_->Meta.RandomSeed = 77;
    scene.preloadedPreviewCache_ = std::make_shared<int>();
    if (version == 1) record.meta.SHA256.assign(64, 'b');
    if (version == 2) ++scene.context.chartRepository.revision;
    if (version == 3) {
      record.meta.SHA256.clear();
      scene.preloadedChart_->Meta.SHA256.clear();
    }
    const auto exported = scene.autoPlayMetaForSelection(record);
    expect(exported.RandomSeed.has_value() == (version == 0),
           "autoplay exports must not reuse stale RANDOM branches");
    play_options::PlayOptionReplayInfo playInfo;
    int lnMode = 0;
    const auto chart = scene.takePreloadedChart(record, playInfo, lnMode);
    expect(bool(chart) == (version == 0),
           "a changed hash, media revision, or legacy unknown hash requires fresh preparation");
    if (version == 0) continue;
    scene.libraryRevision_ = scene.context.chartRepository.GetLibraryRevision();
    scene.startPreloadForSelection();
    expect(!scene.preloadedPreviewCache_ && !scene.preloadedChart_ && preview.plays == 1,
           "a replaced song retires both the cached chart and the active preview");
  }
}

void testRetireBrowsingPreload() {
  using namespace std::chrono_literals;
  for (int action : {0, 1, 2, 3, 4}) {
    MusicSelectScene scene;
    ChartPreloadWorker worker(5s);
    scene.preloadWorker_ = &worker;
    std::atomic_int parses = 0;
    worker.configure([&](const auto &, auto &) { ++parses; });
    scene.startPreloadForSelection();
    const auto path = scene.preloadedPath_;
    expect(!path.empty() && worker.isRequesting(path), "queued browsing load");
    scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
    scene.preloadedPreviewCache_ = std::make_shared<int>();
    const std::weak_ptr<int> cache = scene.preloadedPreviewCache_;
    if (action == 0) scene.onApplicationBackgroundChanged(true);
    if (action == 1) scene.onMemoryPressure();
    if (action == 2) scene.bars_.rows.clear();
    if (action == 3) scene.bars_.rows.front().kind = skin::MusicSelectBarKind::Folder;
    if (action == 4) scene.bars_.rows.front().chart->unavailable = true;
    if (action >= 2) scene.startPreloadForSelection();
    expect(!worker.isRequesting(path) && scene.preloadedPath_.empty() &&
               !scene.preloadedChart_ && cache.expired() && parses == 0,
           "leaving a playable song retires browsing and releases its cache");
    if (action == 0) {
      scene.onApplicationBackgroundChanged(false);
      expect(worker.isRequesting(path), "resume requeues the selected song");
      scene.launching_ = true;
      scene.onApplicationBackgroundChanged(true);
      scene.onMemoryPressure();
      expect(worker.isRequesting(path), "explicit launch survives pressure and suspension");
    }
    worker.stop();
  }
}

int main() {
  testRetireBrowsingPreload();
  testSamePathPreloadIdentity();
  testExportStartupFailureRestoresRecords();
  for (bool autoplay : {false, true}) {
    for (bool active : {false, true}) {
      for (int outcome = 0; outcome < 4; ++outcome) {
        for (bool withModal : {false, true}) runCase(autoplay, active, outcome, withModal);
      }
    }
  }
  return failures == 0 ? 0 : 1;
}
