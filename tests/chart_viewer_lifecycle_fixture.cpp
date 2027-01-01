// Complete production cleanup methods with controlled audio and view lifetimes.
#include <algorithm>
#include <atomic>
#include <cassert>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using Uint64 = unsigned long long;
struct Chart;
namespace i18n { std::string tr(const char *key) { return key; } }
namespace chart_timing { long long add(long long a, long long b) { return a + b; } }
namespace chart_viewer_listen {
long long resolveStartMicros(int, long long cursor, bool) { return cursor; }
}
namespace chart_playback_duration {
long long ChartTimelineEndMicros(const Chart &) { return 1'500'000; }
}
struct Jukebox {
  std::vector<std::string> events;
  bool playing = true;
  bool loadSuccess = true, playSuccess = true, visuals = true;
  int loads = 0, reloads = 0, starts = 0, seeks = 0;
  long long start = -1;
  struct Result { bool success; };
  bool getVisualsEnabled() const { return visuals; }
  void setVisualsEnabled(bool enabled) { visuals = enabled; }
  Result loadChart(Chart &, bool, std::atomic_bool &) {
    ++loads;
    return {loadSuccess};
  }
  Result reloadChartResources(Chart &, bool, std::atomic_bool &) {
    ++reloads;
    return {loadSuccess};
  }
  long long getScheduledAudioEndMicros() const { return 3'000'000; }
  Result play(long long position = 0) {
    ++starts;
    start = position;
    playing = playSuccess;
    return {playSuccess};
  }
  Result seek(long long) { ++seeks; return {true}; }
  void stop() { events.push_back("stop"); playing = false; }
};
struct ApplicationContext {
  Jukebox jukebox;
  struct { void Stop(std::string &) {} } musicPlayer;
  struct { int audioOffsetMs = 1; } settings;
  bool storageMaintenanceActive = false;
};
struct View {
  explicit View(Jukebox &audio) : audio(audio) {}
  virtual ~View() { audio.events.push_back("view"); }
  void hide() { visible = false; }
  std::optional<long long> playback;
  long long cursor = 0;
  std::string status;
  struct Range { bool active = false; };
  Range getPracticeRange() const { return {}; }
  bool hasSelectedTime() const { return true; }
  long long getSelectedTimeMicros() const { return cursor; }
  void clearPlaybackTime() { playback.reset(); }
  void setPlaybackTime(long long time, bool) { playback = time; }
  void setText(const std::string &text) { status = text; }
  bool visible = true;
  Jukebox &audio;
};
class Scene {
public:
  explicit Scene(ApplicationContext &context) : context(context) {}
  BASE_METHODS
  std::vector<View *> views;
  std::map<Uint64, std::pair<Uint64, std::vector<std::function<bool()>>>> deferred;
protected:
  virtual void cleanupScene() = 0;
  ApplicationContext &context;
private:
  std::mutex postedDeferredMutex_;
  std::vector<std::function<bool()>> postedDeferred_;
  bool isDead = false, isCleaned = false;
};
struct Chart {
  Chart(Jukebox &audio, bool requiresStop) : audio(audio), requiresStop(requiresStop) {}
  ~Chart() {
    assert(!requiresStop || !audio.playing);
    audio.events.push_back("chart");
  }
  Jukebox &audio;
  bool requiresStop;
  struct { int TotalNotes = 2; } Meta;
};
class ChartViewerScene final : public Scene {
public:
  explicit ChartViewerScene(ApplicationContext &context) : Scene(context) {}
  ~ChartViewerScene() override;
  void cleanupScene() override;
  void onPause();
  int practiceConfiguration = 0;
  void startListeningFromSelection();
  bool needsContinuousPresentation() const;
  bool preparePracticeAudio(bool canReuseJukeboxResources, bool autoPlay) {
    std::atomic_bool parseCancelled = false;
    auto *practiceChart = chart.get();
    return ![&] {
      PRACTICE_AUDIO
      return false;
    }();
  }
  void updateListenControls() {}
  void updateSelectionText() {}
  bool exclusiveActionPending_ = false;
  std::function<bool()> queued;
  void defer(const std::function<bool()> &call, int, bool) { assert(!queued); queued = call; }
  EXCLUSIVE_ACTION
  void runQueued() {
    auto action = std::move(queued);
    queued = {};
    assert(action && action());
  }
  std::unique_ptr<Chart> chart;
  bool listenActive = false, listenAudioLoaded = false, retainedListenResourcesForReload = false;
  long long listenEndMicros = 0;
  std::vector<int> randomOptions, ghostReplaySummaries, practiceNamedPresets;
  std::optional<int> practiceGhostReplay, selectedPracticePresetId;
  std::unique_ptr<int> practicePresetStore;
  int loadedGhostReplayId = -1, selectedGhostReplayIndex = -1;
  long long practiceChartEndMicros = 0;
  View *sourceOverlay = nullptr, *rootLayout = nullptr, *canvasView = nullptr, *titleText = nullptr,
       *subtitleText = nullptr, *statusText = nullptr, *randomSummaryText = nullptr,
       *zoomText = nullptr, *selectionText = nullptr, *listenPauseText = nullptr,
       *listenPauseButton = nullptr, *listenStopButton = nullptr, *ghostLoadButton = nullptr,
       *ghostLoadButtonText = nullptr, *ghostClearButton = nullptr,
       *ghostClearButtonText = nullptr, *ghostModalRoot = nullptr,
       *ghostModalEmptyText = nullptr, *practiceGhostReplayButton = nullptr,
       *practiceGhostReplayItem = nullptr, *ghostReplayListView = nullptr,
       *optionsDrawerRoot = nullptr, *viewerOptionText = nullptr,
       *viewerPlayOptionsPanel = nullptr, *randomDrawerRoot = nullptr,
       *randomDrawerScroll = nullptr, *overlayPortal = nullptr, *practicePanel = nullptr;
};
constexpr int kNoGhostReplayId = -1;
VIEWER_METHODS

void checkLifetime(int resources, bool cleanupFirst, bool initializationFails) {
  ApplicationContext context;
  auto scene = std::make_unique<ChartViewerScene>(context);
  scene->chart = std::make_unique<Chart>(context.jukebox, resources != 0);
  scene->listenActive = resources & 1;
  scene->listenAudioLoaded = resources & 2;
  scene->retainedListenResourcesForReload = resources & 4;
  scene->listenEndMicros = 123;
  scene->rootLayout = new View(context.jukebox);
  scene->views.push_back(scene->rootLayout);
  auto callbackLifetime = std::make_shared<int>(1);
  std::weak_ptr<int> weakCallback = callbackLifetime;
  scene->deferred[0].second.push_back([callbackLifetime] { assert(false); return false; });
  callbackLifetime.reset();
  if (cleanupFirst) {
    scene->cleanup();
    const auto events = context.jukebox.events;
    assert(!scene->chart && !scene->rootLayout && scene->views.empty());
    assert(!scene->listenActive && !scene->listenAudioLoaded && !scene->retainedListenResourcesForReload);
    scene->cleanup();
    assert(context.jukebox.events == events);
  }
  if (initializationFails) {
    try {
      auto pending = std::move(scene);
      throw std::runtime_error("viewer initialization failed");
    } catch (const std::runtime_error &) {
    }
  }
  scene.reset();
  assert(weakCallback.expired());
  const std::vector<std::string> expected = resources == 0
      ? std::vector<std::string>{"chart", "view"}
      : std::vector<std::string>{"stop", "chart", "view"};
  assert(context.jukebox.events == expected);
  assert(context.jukebox.playing == (resources == 0));
}
void checkListening(bool retained, long long cursor) {
  ApplicationContext context;
  auto &audio = context.jukebox;
  ChartViewerScene scene(context);
  scene.chart = std::make_unique<Chart>(audio, false);
  scene.canvasView = scene.statusText = new View(audio);
  scene.views.push_back(scene.canvasView);
  scene.canvasView->cursor = cursor;
  scene.canvasView->playback = 123;
  scene.retainedListenResourcesForReload = retained;
  audio.loadSuccess = false;
  scene.startListeningFromSelection();
  scene.startListeningFromSelection();
  scene.runQueued();
  assert(!scene.listenAudioLoaded && !scene.needsContinuousPresentation() &&
         audio.starts == 0 && audio.visuals && !scene.canvasView->playback);
  assert(audio.reloads == retained && audio.loads == !retained);

  audio.loadSuccess = true;
  audio.playSuccess = false;
  scene.startListeningFromSelection();
  scene.startListeningFromSelection();
  scene.runQueued();
  assert(audio.loads + audio.reloads == 2 && audio.starts == 1 &&
         !scene.needsContinuousPresentation() && !scene.canvasView->playback);
  audio.playSuccess = true;
  scene.startListeningFromSelection();
  scene.startListeningFromSelection();
  scene.runQueued();
  assert(scene.needsContinuousPresentation() && scene.listenAudioLoaded &&
         scene.listenEndMicros == 3'000'000 && audio.starts == 2 &&
         audio.seeks == 0 && audio.start == cursor &&
         scene.canvasView->playback == cursor + 1000);
  audio.loadSuccess = false;
  assert(!scene.preparePracticeAudio(retained, false));
  assert(!scene.listenAudioLoaded && !scene.retainedListenResourcesForReload);
  audio.loadSuccess = true;
  assert(scene.preparePracticeAudio(false, true));
  assert(!scene.listenAudioLoaded && scene.retainedListenResourcesForReload);
}

int main() {
  checkListening(false, 0);
  checkListening(true, 1'234'567);
  for (int resources = 0; resources < 8; ++resources) {
    checkLifetime(resources, false, false);
    checkLifetime(resources, true, false);
    checkLifetime(resources, false, true);
  }
  ApplicationContext context;
  { ChartViewerScene neverInitialized(context); }
  assert(context.jukebox.playing && context.jukebox.events.empty());
  {
    ChartViewerScene scene(context);
    scene.sourceOverlay = new View(context.jukebox);
    scene.views.push_back(scene.sourceOverlay);
    scene.onApplicationBackgroundChanged(false);
    assert(scene.sourceOverlay->visible);
    scene.onApplicationBackgroundChanged(true);
    assert(scene.sourceOverlay->visible);
    scene.onApplicationBackgroundChanged(false);
    assert(scene.sourceOverlay->visible);
    scene.onPause();
    assert(!scene.sourceOverlay->visible);
  }
}
