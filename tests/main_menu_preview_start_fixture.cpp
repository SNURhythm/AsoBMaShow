#include "ChartLaneOptions.h"
#include "RAII.h"
#include "utils/Ascii.h"
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
#include <iostream>

// Execute the real menu start method; replace UI, parsing, and device boundaries.
namespace bms_parser {
struct Chart {
  struct {
    std::filesystem::path BmsPath = "chart.bms";
    std::string SHA256 = std::string(64, 'a');
  } Meta;
  int modifierApplications = 0;
};
}
struct ChartMetaRecord {
  struct {
    std::filesystem::path BmsPath = "chart.bms";
    int LnMode = 0;
    bool IsDP = false;
    std::string SHA256;
  } meta;
  bool solidArchive = false, unavailable = false;
};
struct CoursePlaySession {
  ChartMetaRecord first;
  int gaugeType = 0;
  std::string requestedPlayOption = "MIRROR", requestedPlayOption2 = "RANDOM";
  bool doublePlayFlip = true, autoPlay = false;
  const auto *currentMeta() const { return &first.meta; }
};
namespace audio { struct PlaybackRate { int percent, mode; }; }
namespace i18n { std::string message(const char *text) { return text; } }
namespace archive_file { void appendDebugLogLine(std::string) {} }
std::string fspath_to_utf8(const std::filesystem::path &path) { return path.string(); }
void SDL_Log(const char *, ...) {}
namespace long_note_mode { int valueFromId(int mode) { return mode; } }
namespace replay {
std::optional<std::string_view> beatorajaReplayOptionName(int index) {
  return index ? "MIRROR" : "NORMAL";
}
}
int normalizeChartLongNoteModeValue(int mode) { return mode; }
void applyEffectiveLongNoteModeToChart(bms_parser::Chart &, int) {}
namespace pacemaker { std::string normalizeTargetId(std::string id) { return id; } }
namespace play_options {
bool matchesSelectedChart(std::string_view expectedSha256,
                          const bms_parser::Chart &parsed) MATCH_SELECTED_CHART
int parses = 0;
bool failParse = false;
std::string normalizePlayOption(std::string option) { return option; }
bool isNormalPlayOption(const std::string &option) { return option == "NORMAL"; }
struct PlayOptionReplayInfo {
  std::optional<std::string> option;
  std::optional<long long> seed;
  std::optional<std::string> option2;
  std::optional<long long> seed2;
};
std::string requestedOption2;
bool requestedFlip = false;
PlayOptionReplayInfo applySelectedPlayOptions(bms_parser::Chart &chart, const std::string &option,
                                             const std::string &option2 = "NORMAL", bool flip = false) {
  requestedOption2 = option2;
  requestedFlip = flip;
  if (option == "NORMAL") return {};
  ++chart.modifierApplications;
  return {.option = option, .seed = option == "MIRROR" ? std::nullopt : std::optional<long long>(123),
          .option2 = "MIRROR"};
}
std::unique_ptr<bms_parser::Chart> parseChart(const auto &, const auto &, const auto &,
                                            const auto &, std::atomic_bool &) {
  ++parses;
  if (failParse) return nullptr;
  return std::make_unique<bms_parser::Chart>();
}
}
using GaugeType = int;
using GaugeAutoShiftMode = int;
using GameplayRuleset = int;
struct StartOptions {
  int startPosition = 0;
  bool autoKeySound = false, autoPlay = false;
  int gaugeType = 0, gaugeAutoShift = 0, gaugeAutoShiftLowerBound = 0;
  std::optional<std::string> playOption;
  std::optional<long long> playOptionSeed;
  std::optional<std::string> playOption2;
  std::optional<long long> playOption2Seed;
  bool doublePlayFlip = false;
  int longNoteMode = 0;
  std::string assistOption, pacemakerTarget, tableName, tableLevel;
  bool practiceMode = false;
  audio::PlaybackRate playback{};
  int ruleset = 0;
  std::shared_ptr<CoursePlaySession> courseSession;
};
struct LibraryFolderItem {
  enum class Type { Folder, DifficultyTable, DifficultyLevel, DifficultyClearMark };
  Type type = Type::Folder;
  int tableId = 0;
  std::string tableLevel;
};
struct DifficultyTableInfo { int id; std::string name, symbol; };
struct ImageView { static void dropAllCache() {} };
struct Label { void setLocalizedText(std::string) {} };
struct Overlay {
  bool selected = false, visible = false;
  int builtinBinds = 0;
  std::optional<StartOptions> initialDecide;
  std::filesystem::path builtinPath;
  bool skin() { return selected; }
  void setChart(const ChartMetaRecord &record) { ++builtinBinds; builtinPath = record.meta.BmsPath; }
  void setVisible(bool value) { visible = value; }
};
bool showSelectedDecide(auto &, Overlay *overlay, const auto &, const StartOptions &options) {
  if (overlay->selected) overlay->initialDecide = options;
  overlay->visible = overlay->selected;
  return overlay->selected;
}
struct Worker { void cancel() {} void stop() {} };
struct Scene {
  std::atomic_bool willStart = false, selectedChartMediaReady = true, selectedChartReusableForStart = true;
  Label *startButtonText = nullptr;
  Overlay *decideOverlay_ = nullptr;
  struct {
    int gaugeType = 0, gaugeAutoShift = 0, gaugeAutoShiftLowerBound = 0, ruleset = 0;
    std::string playOption = "NORMAL";
    int longNoteMode = 1;
    std::string assistOption, pacemakerTarget;
  } profileSelections;
  struct {
    std::atomic_bool storageMaintenanceActive = false;
    struct {
      bool inputKeysoundEnabled = true, independentPlayer2Option = false;
      int selectedPlaybackRatePercent = 100, selectedPlaybackMode = 0;
      int skinPlayer2RandomOption = 0, skinDoublePlayOption = 0;
    } settings;
    struct {
      int loads = 0;
      bool failLoad = false;
      void setDecodedAssetCache(std::shared_ptr<int>) {}
      struct Result { bool success; std::string diagnostic; };
      Result loadChart(bms_parser::Chart &, bool, std::atomic_bool &) { ++loads; return {!failLoad, "injected"}; }
      void stop() {}
    } jukebox;
    void refreshAudioTimingProfile(bool = false) {}
  } context;
  LibraryFolderItem activeFolder;
  struct { std::vector<DifficultyTableInfo> tables; } folderMetadataCache;
  struct SelectedChartRandomInfo { int seed = 42; std::string prng; std::vector<int> values{2}; };
  SelectedChartRandomInfo selectedChartRandomInfoForPath(const auto &) { return {}; }
  std::unique_ptr<Worker> previewWorker_ = std::make_unique<Worker>();
  std::shared_ptr<int> previewDecodedAssets_ = std::make_shared<int>(1);
  std::shared_ptr<bms_parser::Chart> selectedChart = std::make_shared<bms_parser::Chart>();
  bms_parser::Chart *launched = nullptr;
  StartOptions launchedOptions;
  std::shared_ptr<bms_parser::Chart> parsedSelectedChartForPath(const auto &path) {
    return selectedChartReusableForStart && selectedChart && selectedChart->Meta.BmsPath == path ? selectedChart : nullptr;
  }
  bms_parser::Chart *setSelectedChart(std::shared_ptr<bms_parser::Chart> chart, bool ready, bool reusable) {
    selectedChart = std::move(chart); selectedChartMediaReady = ready; selectedChartReusableForStart = reusable;
    return selectedChart.get();
  }
  void changeToGameplayScene(bms_parser::Chart *chart, StartOptions options) {
    launched = chart; launchedOptions = std::move(options); selectedChartReusableForStart = false;
  }
  void resetStartLoadingUi() { willStart = false; }
  int previewRestarts = 0;
  void reselectCurrentChart() { if (!willStart) ++previewRestarts; }
  std::function<void()> pendingLoad;
  void startReplayLoadWorker(auto work) {
    pendingLoad = [work = std::move(work)]() mutable { work(std::make_shared<std::atomic_bool>(false)); };
    if (!decideOverlay_) pendingLoad();
  }
  void queueReplayLoadCompletion(auto completion) { completion(); }
  enum class LaunchMode { Play, Practice, Autoplay };
  struct DoublePlayOptions { std::string player2 = "NORMAL"; bool flip = false; };
  DoublePlayOptions doublePlayOptions(bool isDP) const DP_METHOD
  void startChartDirect(const ChartMetaRecord &record, LaunchMode mode = LaunchMode::Play) START_METHOD
  void presentCourse(std::shared_ptr<CoursePlaySession> session) { COURSE_PRESENTATION }
};
void require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
int main() {
  try {
    for (const auto mode : {Scene::LaunchMode::Practice, Scene::LaunchMode::Autoplay}) {
      Scene scene;
      Overlay overlay{.selected = true};
      scene.decideOverlay_ = &overlay;
      scene.startChartDirect({}, mode);
      scene.pendingLoad();
      require(overlay.initialDecide && scene.launched &&
                  overlay.initialDecide->practiceMode == (mode == Scene::LaunchMode::Practice) &&
                  scene.launchedOptions.practiceMode == overlay.initialDecide->practiceMode &&
                  overlay.initialDecide->autoPlay == (mode == Scene::LaunchMode::Autoplay) &&
                  scene.launchedOptions.autoPlay == overlay.initialDecide->autoPlay,
              "shortcut launch modes must agree between Decide and the prepared chart");
    }
    for (const std::string option : {"NORMAL", "MIRROR", "RANDOM", "S-RANDOM"}) {
      Scene scene;
      scene.profileSelections.playOption = option;
      auto *previewChart = scene.selectedChart.get();
      play_options::parses = 0;
      scene.startChartDirect({});
      require(scene.launched == previewChart && play_options::parses == 0,
              "Play must reuse the preview chart for lane modifiers without reparsing");
      require(scene.previewRestarts == 0, "gameplay must keep ownership of the prepared audio");
      require(scene.context.jukebox.loads == 0,
              "completed preview must not reload resources for lane modifiers");
      require(scene.launched->modifierApplications == (option == "NORMAL" ? 0 : 1),
              "Play must apply the currently selected modifier exactly once");
      require(!scene.selectedChartReusableForStart, "a modified chart cannot be reused for another attempt");
      if (option != "NORMAL") {
        require(scene.launchedOptions.playOption == option && scene.launchedOptions.playOption2 == "MIRROR",
                "both applied play options must reach gameplay/replay capture");
        require(scene.launchedOptions.playOptionSeed == (option == "MIRROR" ? std::nullopt : std::optional<long long>(123)),
                "the applied random seed must reach gameplay/replay capture");
      }
    }
    for (const int second : {0, 1}) {
      Scene scene;
      Overlay overlay{.selected = true};
      scene.decideOverlay_ = &overlay;
      scene.profileSelections.playOption = "RANDOM";
      scene.context.settings.independentPlayer2Option = true;
      scene.context.settings.skinPlayer2RandomOption = second;
      scene.context.settings.skinDoublePlayOption = 1;
      ChartMetaRecord record;
      record.meta.IsDP = true;
      scene.startChartDirect(record);
      scene.pendingLoad();
      const auto expected = second ? "MIRROR" : "NORMAL";
      require(overlay.initialDecide && overlay.initialDecide->playOption2 == expected &&
              overlay.initialDecide->doublePlayFlip,
              "Decide shows an explicit second-side choice including NORMAL");
      require(play_options::requestedOption2 == expected && play_options::requestedFlip &&
              scene.launchedOptions.doublePlayFlip, "prepared launch applies both DP options");
    }
    for (const bool custom : {false, true}) {
      Scene scene;
      Overlay overlay{.selected = custom};
      scene.decideOverlay_ = &overlay;
      scene.selectedChartMediaReady = false;
      scene.profileSelections.playOption = "RANDOM";
      ChartMetaRecord record;
      record.meta.IsDP = true;
      scene.startChartDirect(record);
      require(!custom || (overlay.initialDecide && overlay.initialDecide->playOption2 == "RANDOM"),
              "native DP Decide must start with the option applied to both sides");
      require(overlay.visible && overlay.builtinBinds == (custom ? 0 : 1),
              "only the selected Decide presentation should be bound before loading");
      require(!scene.launched && scene.context.jukebox.loads == 0 && scene.pendingLoad,
              "Play must leave the UI available to animate Decide before loading");
      scene.pendingLoad();
      require(scene.context.jukebox.loads == 1 && scene.launched && scene.willStart == custom,
              "only a custom Decide should hold the prepared launch for its fade");
    }

    for (const bool custom : {false, true}) {
      Scene scene;
      Overlay overlay{.selected = custom};
      scene.decideOverlay_ = &overlay;
      auto session = std::make_shared<CoursePlaySession>();
      session->first.meta.BmsPath = "first-stage.bms";
      session->first.meta.IsDP = true;
      scene.presentCourse(session);
      require(overlay.visible, "course loading must block selector input before starting its worker");
      require(custom ? overlay.builtinBinds == 0 && overlay.initialDecide &&
                           overlay.initialDecide->courseSession == session &&
                           overlay.initialDecide->playOption2 == "RANDOM"
                     : overlay.builtinBinds == 1 && overlay.builtinPath == session->first.meta.BmsPath,
              "course startup must present the first stage exactly once");
    }

    for (const bool retained : {false, true}) {
      ChartMetaRecord record;
      record.meta.SHA256 = std::string(64, 'b');
      Scene replaced;
      replaced.selectedChartReusableForStart = retained;
      replaced.selectedChartMediaReady = false;
      replaced.startChartDirect(record);
      require(!replaced.launched && replaced.context.jukebox.loads == 0 &&
                  replaced.previewRestarts == 1,
              "a changed chart must restore the selection before preparing preview or fresh media");
      record.meta.SHA256 = std::string(64, 'A');
      Scene matching;
      matching.selectedChartReusableForStart = retained;
      matching.startChartDirect(record);
      require(matching.launched && matching.previewRestarts == 0,
              "matching chart identities are case insensitive for both launch paths");
    }

    Scene partial;
    partial.profileSelections.playOption = "RANDOM";
    partial.selectedChartMediaReady = false;
    auto *partialChart = partial.selectedChart.get();
    play_options::parses = 0;
    partial.startChartDirect({});
    require(partial.launched == partialChart && partial.context.jukebox.loads == 1 && play_options::parses == 0,
            "early Play must finish preparation on the same parsed chart");

    Scene failed;
    failed.context.jukebox.failLoad = true;
    failed.selectedChartMediaReady = false;
    failed.profileSelections.playOption = "RANDOM";
    failed.startChartDirect({});
    require(!failed.launched && failed.selectedChart->modifierApplications == 0,
            "failed resource preparation must not mutate the reusable chart");
    require(failed.previewRestarts == 1, "audio failure must restore the stopped preview");

    Scene unreadable;
    unreadable.selectedChart.reset();
    play_options::failParse = true;
    unreadable.startChartDirect({});
    play_options::failParse = false;
    require(!unreadable.launched && unreadable.previewRestarts == 1,
            "parse failure must restore the selection after dismissing Decide");

    Scene consumed;
    consumed.profileSelections.playOption = "RANDOM";
    consumed.selectedChartReusableForStart = false;
    play_options::parses = 0;
    consumed.startChartDirect({});
    require(consumed.launched && play_options::parses == 1 && consumed.launched->modifierApplications == 1,
            "an already consumed chart must be freshly parsed before modifiers are applied again");
  } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
