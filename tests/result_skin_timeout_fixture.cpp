// Embed complete production Scene/SceneManager and ResultScene::renderScene.
// Only graphics, application services, and the destination actions are faked.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#define ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS 1

void require(bool condition, const char *message) {
  if (!condition) {
    std::fprintf(stderr, "%s\n", message);
    std::abort();
  }
}

namespace i18n {
std::uint64_t revision() { return 0; }
}
using Uint64 = std::uint64_t;
static long long clockMicros = 1'000'000;
Uint64 SDL_GetTicks() { return static_cast<Uint64>(clockMicros / 1000); }
long long nowMicros() { return clockMicros; }
enum { SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP, SDL_EVENT_FINGER_DOWN,
       SDL_EVENT_FINGER_UP, SDL_EVENT_KEY_DOWN, SDLK_ESCAPE };
struct SDL_Event { int type = 0; struct { int key = 0; } key; };
struct UiLogicalPoint { float x = 0, y = 0; };
namespace rendering {
constexpr int window_width = 1280, window_height = 720;
constexpr float widthScale = 1, heightScale = 1;
void normalizedToUi(float x, float y, float &outX, float &outY) {
  outX = x * window_width;
  outY = y * window_height;
}
void screenToUi(float x, float y, float &outX, float &outY) {
  outX = x;
  outY = y;
}
}
struct FakeRenderer { int scopes = 0; };
struct RenderContext {
  explicit RenderContext(FakeRenderer &renderer) : renderer(renderer) {}
  FakeRenderer &renderer;
  struct UiBatchScope {
    explicit UiBatchScope(RenderContext &context) : context(context) {
      ++context.renderer.scopes;
    }
    ~UiBatchScope() { --context.renderer.scopes; }
    RenderContext &context;
  };
};
struct View {
  std::vector<std::unique_ptr<View>> children;
  void addView(View *child) { children.emplace_back(child); }
  bool cancelled = false;
  void cancelPointerInput() { cancelled = true; }
  bool visible = false;
  int *renderCount = nullptr;
  virtual ~View() = default;
  int handled = 0;
  bool handleEvents(SDL_Event &) { ++handled; return true; }
  void propagateLanguageChange() {}
  void render(RenderContext &) { if (renderCount) ++*renderCount; }
  bool getVisible() const { return visible; }
  void setSize(int, int) {}
  void setMinHeight(int) {}
  View *findViewByName(const char *) { return nullptr; }
  static void dispatchTemporaryEventListeners(SDL_Event &) {}
  static void dispatchDeferredEventCallbacks() {}
};
struct ScrollView : View {
  View *setFlex(float) { return this; }
  void setContentView(View *view) { addView(view); }
};
class SceneManager;
namespace player_settings { enum class PresentationOrientation { Landscape, Portrait }; }
namespace skin {
std::optional<int> makeSkinProfileId(int id) { return id; }
struct Lifecycle {
  void profileChanged(int, player_settings::PresentationOrientation) {}
  bool presentationReady() const { return false; }
};
}
struct BackgroundTasks { void setGameplayPaused(bool) {} };
struct InputDeviceRegistry {
  struct Pointer { float x = 0, y = 0; bool normalized = false; };
  std::optional<Pointer> pointerPosition() const { return std::nullopt; }
};
struct ApplicationContext {
  struct {
    player_settings::PresentationOrientation orientation = player_settings::PresentationOrientation::Landscape;
    auto activePresentationOrientation() const { return orientation; }
    void setActivePresentationOrientation(player_settings::PresentationOrientation value) { orientation = value; }
  } settings;
  skin::Lifecycle *gameplaySkinLifecycle = nullptr;
  struct {
    struct Profile { int id = 1; };
    Profile activeProfile() const { return {}; }
  } profileManager;
  Uint64 currentFrame = 0;
  FakeRenderer uiBatchRenderer;
  SceneManager *sceneManager = nullptr;
  std::atomic_bool backgroundTasksPausedForForegroundScene = false;
  std::atomic_bool storageMaintenanceActive = false;
  BackgroundTasks *chartLibraryTasks = nullptr;
  std::function<void()> notifyBackgroundTaskPauseStateChanged;
  std::function<void(bool)> setGameplayOrientationLocked;
  std::function<void()> requestImprovedFramePacing;
  std::function<void(bool)> setResponsiveMenuCanvas;
  int gameplayBgaCompositeState = 0;
  InputDeviceRegistry inputDeviceRegistry;
};

PRODUCTION_SCENE_HEADER
#include "support/StubSceneNavigation.h"
PRODUCTION_MANAGER_HEADER
PRODUCTION_MANAGER_METHODS

struct Observations {
  bool rendering = false;
  int cleanups = 0;
  int destructions = 0;
  int exits = 0;
  int continuations = 0;
  int destinationInitializations = 0;
  int skinRenders = 0;
  int overlayRenders = 0;
  int initializations = 0;
  int viewBuilds = 0;
  int skinStarts = 0;
  int nativeLayouts = 0;
  int notices = 0;
  bool activationFails = false;
  bool refreshFails = false;
  bool renderFails = false;
};
struct DestinationScene final : Scene {
  DestinationScene(ApplicationContext &context, Observations &observations)
      : Scene(context), observations(observations) {}
  Observations &observations;
  void init() override { ++observations.destinationInitializations; }
  void update(float) override {}
  void renderScene() override {}
  void cleanupScene() override {}
};
struct ResultSkinData {};
struct NativeSkin {
  Observations &observations;
  void buildLayout(const std::string &name, View *root, ResultSkinData *data) {
    require(name == "Result" && root && data, "native result layout receives result data");
    ++observations.nativeLayouts;
  }
};
struct FakeResultSkin {
  Observations &observations;
  int sceneMillis() const { return 100; }
  int fadeoutMillis() const { return 20; }
  void setPointerPosition(UiLogicalPoint) {}
  bool requiresRuntimeStringRefresh(const ResultSkinData &) const {
    return observations.refreshFails;
  }
  bool refreshRuntimeStrings(const ResultSkinData &) { return !observations.refreshFails; }
  bool render(RenderContext &, const ResultSkinData &, std::uint64_t, long long) {
    ++observations.skinRenders;
    return !observations.renderFails;
  }
};
struct CourseSession { bool courseReplayPlayback = false; };
struct LocalResult {
  struct { std::shared_ptr<CourseSession> session; } courseOptions;
};
struct ResultScene final : Scene {
  ResultScene(ApplicationContext &context, Observations &observations, bool course)
      : Scene(context), observations(observations), course(course),
        resultSkinSession(std::make_unique<FakeResultSkin>(observations)) {
    local.courseOptions.session = std::make_shared<CourseSession>();
  }
  ~ResultScene() override { ++observations.destructions; }
  Observations &observations;
  bool course;
  bool persistenceBlocked = false;
  bool continuationFails = false;
  View *retryFailureNotice = nullptr;
  kombo::ResultPresentation komboPresentation_;
  GoalResultPresentation goalPresentation_;
  long long komboSkinResumeMillis_ = 0;
  LocalResult local;
  std::unique_ptr<FakeResultSkin> resultSkinSession;
  std::optional<UiLogicalPoint> resultSkinPointerUiPosition;
  long long resultSkinStartedMicros = clockMicros;
  std::optional<long long> resultSkinFadeoutStartedMillis;
  std::uint64_t resultSkinFrameSerial = 0;
  View *persistenceDetailsModalRoot = nullptr;
  View *courseDetailsModalRoot = nullptr;
  View *rankingOverlayPortal = nullptr;
  View *courseExitConfirmation = nullptr;
  struct RankingModal {
    bool visible = false;
    bool isOpen() const { return visible; }
    void close() { visible = false; }
  };
  std::unique_ptr<RankingModal> rankingsModal = std::make_unique<RankingModal>();
  View *viewportLayout = nullptr;
  std::optional<int> resultSkinMouseCapture;
  std::vector<int> resultSkinTouchCaptures;
  bool resultSkinRuntimeFailed_ = false;
  bool resultSkinActivationFailed = false;
  bool presentationSkinRefreshPending = false;

  void init() override {
    ++observations.initializations;
    buildResultView();
  }
  void buildResultView() {
    ++observations.viewBuilds;
    viewportLayout = new View;
    addView(viewportLayout);
    auto pendingRoot = std::make_unique<View>();
    auto *rootLayout = pendingRoot.get();
    ScrollView *resultScroll = nullptr;
    NativeSkin native{observations};
    auto *skin = &native;
    auto data = makeResultSkinData();
PRODUCTION_RESULT_LAYOUT
    courseDetailsModalRoot = new View;
    courseDetailsModalRoot->renderCount = &observations.overlayRenders;
    addView(courseDetailsModalRoot);
    courseExitConfirmation = new View;
    addView(courseExitConfirmation);
    rankingOverlayPortal = new View;
    addView(rankingOverlayPortal);
  }
  bool startSelectedResultSkin() {
    ++observations.skinStarts;
    resultSkinActivationFailed = observations.activationFails;
    if (resultSkinActivationFailed) resultSkinSession.reset();
    return resultSkinSession != nullptr;
  }
  void handleResultSkinRenderFailure() {
    require(!observations.rendering && observations.nativeLayouts == 1,
            "failure notice is shown after restoring the native layout");
    ++observations.notices;
  }
  void update(float) override { refreshResultViewIfNeeded(); }
  void refreshResultViewIfNeeded();
  void queueResultSkinFallback();
  void showCourseExitConfirmation() {
    courseExitConfirmation->visible = true;
    beginResultModal();
  }
  void openRankings() {
    rankingsModal->visible = true;
    beginResultModal();
  }
  void renderScene() override;
  std::optional<long long> resultModalOpenedMicros_;
  long long resultPausedMicros_ = 0;
  std::optional<long long> courseReplayContinueMicros_;
  bool resultTransitionQueued_ = false;
  bool resultModalOpen() const;
  void beginResultModal();
  bool routeResultModalEvent(SDL_Event &event);
  long long resultTimerMicros();
  void updateCourseReplayTransition();
  void hideCourseExitConfirmation() {
    courseExitConfirmation->visible = false;
    resultTimerMicros();
  }
  bool renderViewBeforeScene(const View *) const override { return false; }
  void cleanupScene() override {
    require(!observations.rendering,
            "result timeout must not clean up its scene inside manager.render()");
    require(context.uiBatchRenderer.scopes == 0,
            "result timeout must wait for every render batch scope to unwind");
    ++observations.cleanups;
    resultSkinSession.reset();
    rankingsModal->close();
  }
  LocalResult *localSource() { return &local; }
  bool isCourseStageResult() const { return course; }
  bool persistenceDecisionRequired() const { return persistenceBlocked; }
  ResultSkinData makeResultSkinData() { return {}; }
  void appendResultSkinRenderDiagnostics() {}
  void consumeResultSkinBuiltinEvents() {}
  void exitResult() {
    ++observations.exits;
    context.sceneManager->changeScene("destination");
  }
  void continueCourse() {
    ++observations.continuations;
    if (continuationFails) {
      retryFailureNotice = viewportLayout;
      return;
    }
    context.sceneManager->changeScene("destination");
  }
};

PRODUCTION_RESULT_RENDER

struct Fixture {
  Observations observations;
  ApplicationContext context;
  SceneManager manager{context};
  ResultScene *result;
  long long started = clockMicros;

  explicit Fixture(bool course = false, bool activationFails = false) {
    observations.activationFails = activationFails;
    manager.registerScene("destination",
        std::make_unique<DestinationScene>(context, observations));
    auto scene = std::make_unique<ResultScene>(context, observations, course);
    result = scene.get();
    manager.changeScene(std::move(scene));
  }
  void renderAt(long long elapsedMillis) {
    clockMicros = started + elapsedMillis * 1000;
    observations.rendering = true;
    manager.render();
    observations.rendering = false;
    require(context.uiBatchRenderer.scopes == 0, "render batches must balance");
  }
  void nextFrame() {
    ++context.currentFrame;
    manager.handleDeferred();
  }
  void requireStillResult() {
    require(manager.currentScene == result && observations.cleanups == 0,
            "result must stay alive until deferred transition is due");
  }
  void requireTransition(bool course) {
    require(manager.currentScene != result, "deferred timeout must navigate");
    require(observations.cleanups == 1 && observations.destructions == 1,
            "timeout must release its dynamic result exactly once");
    require(observations.exits == (course ? 0 : 1) &&
                observations.continuations == (course ? 1 : 0),
            "ordinary timeout exits; course timeout continues its course");
    require(observations.destinationInitializations == 1,
            "timeout must initialize its destination exactly once");
  }
};

void testTimeout(bool course) {
  Fixture fixture(course);
  fixture.renderAt(99);
  fixture.renderAt(100);
  require(!fixture.result->resultSkinFadeoutStartedMillis,
          "scene duration equality must not begin fadeout");
  fixture.nextFrame();
  fixture.requireStillResult();
  fixture.renderAt(101);
  require(fixture.result->resultSkinFadeoutStartedMillis == 101,
          "first frame beyond scene duration must begin fadeout");
  fixture.renderAt(120);
  fixture.renderAt(121);
  fixture.nextFrame();
  fixture.requireStillResult();
  const int previousOverlays = fixture.observations.overlayRenders;
  fixture.renderAt(122);
  fixture.requireStillResult();
  require(fixture.observations.overlayRenders == previousOverlays + 1,
          "result overlays must remain alive for the post-scene render pass");
  fixture.manager.handleDeferred();
  fixture.requireStillResult();
  // More than one render before deferred dispatch must not duplicate navigation.
  fixture.renderAt(123);
  fixture.nextFrame();
  fixture.requireTransition(course);
  fixture.nextFrame();
  fixture.renderAt(200);
  fixture.requireTransition(course);
}

void testBlockedFadeout(bool courseDetails) {
  Fixture fixture;
  fixture.renderAt(101);
  if (courseDetails) fixture.result->courseDetailsModalRoot->visible = true;
  else fixture.result->persistenceBlocked = true;
  fixture.renderAt(500);
  fixture.nextFrame();
  fixture.requireStillResult();
  require(!fixture.result->resultSkinFadeoutStartedMillis,
          "persistence and course details must cancel an in-progress fadeout");
  fixture.result->courseDetailsModalRoot->visible = false;
  fixture.result->persistenceBlocked = false;
  fixture.renderAt(501);
  fixture.renderAt(521);
  fixture.nextFrame();
  fixture.requireStillResult();
  fixture.renderAt(522);
  fixture.requireStillResult();
  fixture.nextFrame();
  fixture.requireTransition(false);
}

void testPauseWhileModalOpen(bool course) {
  Fixture fixture(course);
  fixture.renderAt(40);
  auto &visible = course ? fixture.result->courseExitConfirmation->visible
                         : fixture.result->rankingsModal->visible;
  fixture.result->resultSkinMouseCapture = 1;
  fixture.result->resultSkinTouchCaptures = {2};
  visible = true;
  fixture.result->beginResultModal();
  require(!fixture.result->resultSkinMouseCapture &&
              fixture.result->resultSkinTouchCaptures.empty() &&
              fixture.result->viewportLayout->cancelled,
          "a modal cancels all outstanding application and skin captures");
  fixture.renderAt(40);
  fixture.renderAt(10'000);
  fixture.nextFrame();
  fixture.requireStillResult();
  require(!fixture.result->resultSkinFadeoutStartedMillis,
          "a modal must pause the skin clock before fade starts");
  visible = false;
  fixture.renderAt(10'000);
  fixture.renderAt(10'060);
  require(!fixture.result->resultSkinFadeoutStartedMillis,
          "closing a modal preserves the remaining viewing time");
  fixture.renderAt(10'061);
  fixture.renderAt(10'082);
  visible = true;
  fixture.nextFrame();
  fixture.requireStillResult();
  fixture.renderAt(10'500);
  visible = false;
  fixture.renderAt(10'500);
  fixture.nextFrame();
  fixture.requireTransition(course);
}

void testModalPointerOwnershipAndReplayRest() {
  Fixture fixture(true);
  auto *scene = fixture.result;
  scene->local.courseOptions.session->courseReplayPlayback = true;
  scene->courseReplayContinueMicros_ = scene->resultTimerMicros() + 100'000;
  fixture.renderAt(60);
  scene->courseExitConfirmation->visible = true;
  scene->updateCourseReplayTransition();
  for (const auto type : {SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_BUTTON_UP,
                          SDL_EVENT_FINGER_DOWN, SDL_EVENT_FINGER_UP}) {
    SDL_Event event{.type = type};
    require(scene->routeResultModalEvent(event),
            "the course dialog takes mouse and touch before underlying actions");
  }
  require(scene->courseExitConfirmation->handled == 4,
          "the dialog receives every pointer event");
  fixture.renderAt(500);
  scene->updateCourseReplayTransition();
  fixture.nextFrame();
  fixture.requireStillResult();
  SDL_Event escape{.type = SDL_EVENT_KEY_DOWN, .key = {.key = SDLK_ESCAPE}};
  require(scene->routeResultModalEvent(escape) && !scene->resultModalOpen(),
          "back cancels course exit without continuing");
  SDL_Event tap{.type = SDL_EVENT_FINGER_DOWN};
  require(!scene->routeResultModalEvent(tap), "cancellation re-enables underlying actions");
  fixture.renderAt(539);
  scene->updateCourseReplayTransition();
  fixture.nextFrame();
  fixture.requireStillResult();
  fixture.renderAt(540);
  scene->updateCourseReplayTransition();
  scene->courseExitConfirmation->visible = true;
  fixture.nextFrame();
  fixture.requireStillResult();
  scene->hideCourseExitConfirmation();
  scene->updateCourseReplayTransition();
  fixture.nextFrame();
  fixture.requireTransition(true);
}

void testFailedContinuationDoesNotLoop() {
  Fixture fixture(true);
  fixture.result->continuationFails = true;
  fixture.renderAt(101);
  fixture.renderAt(122);
  fixture.nextFrame();
  fixture.nextFrame();
  fixture.renderAt(500);
  fixture.renderAt(800);
  fixture.nextFrame();
  fixture.requireStillResult();
  require(fixture.observations.continuations == 1 &&
              !fixture.result->resultSkinFadeoutStartedMillis,
          "a failed stage load restores input without queuing another automatic attempt");
}

void testCourseReplayOwnsTransition() {
  Fixture fixture(true);
  fixture.result->local.courseOptions.session->courseReplayPlayback = true;
  fixture.renderAt(101);
  fixture.renderAt(10'000);
  fixture.nextFrame();
  fixture.requireStillResult();
  require(!fixture.result->resultSkinFadeoutStartedMillis,
          "course replay rest scheduling owns transitions instead of skin timeout");
  require(fixture.observations.skinRenders == 2,
          "course replay guard must keep rendering the result skin");
}

void testSkinFailsAfterFirstFrame(bool refresh) {
  Fixture fixture(true);
  skin::Lifecycle unavailable;
  fixture.context.gameplaySkinLifecycle = &unavailable;
  auto *scene = fixture.result;
  fixture.renderAt(20);
  if (refresh) scene->showCourseExitConfirmation();
  else scene->openRankings();
  fixture.observations.refreshFails = refresh;
  fixture.observations.renderFails = !refresh;
  fixture.renderAt(30);
  fixture.renderAt(31);
  fixture.requireStillResult();
  require(scene->resultSkinSession && scene->resultSkinRuntimeFailed_ &&
              fixture.observations.skinRenders == (refresh ? 1 : 2),
          "failed skins stop drawing but keep their resources until the frame ends");
  fixture.manager.update(0);
  fixture.manager.update(0);
  fixture.renderAt(500);
  fixture.nextFrame();
  require(!scene->resultSkinSession && scene->resultModalOpen() &&
              fixture.manager.currentScene == scene && fixture.observations.cleanups == 1 &&
              fixture.observations.nativeLayouts == 1 && fixture.observations.skinStarts == 1 &&
              fixture.observations.notices == 1 &&
              fixture.observations.viewBuilds == 2 && fixture.observations.initializations == 1,
          "one fallback rebuild preserves the modal and never repeats scene initialization");
}

int main() {
  {
    Fixture fixture(false, true);
    fixture.renderAt(10);
    fixture.manager.update(0);
    require(fixture.observations.skinStarts == 1 && fixture.observations.notices == 1 &&
                fixture.observations.nativeLayouts == 1 && !fixture.observations.cleanups,
            "activation failure uses the native layout immediately");
  }
  testSkinFailsAfterFirstFrame(true);
  testSkinFailsAfterFirstFrame(false);
  {
    Fixture fixture;
    fixture.result->goalPresentation_.arm(true);
    fixture.renderAt(100000);
    require(!fixture.result->resultSkinFadeoutStartedMillis, "pending goal celebration suppresses skin auto exit");
    fixture.result->goalPresentation_.start(SDL_GetTicks(), false);
    fixture.renderAt(101000);
    require(!fixture.result->resultSkinFadeoutStartedMillis, "visible goal celebration suppresses skin auto exit");
  }

  {
    Fixture fixture;
    fixture.result->komboPresentation_.arm(
        {.saved=true, .manual=true, .currentDay=true, .activeRoutine=true}, SDL_GetTicks());
    fixture.renderAt(100000);
    require(!fixture.result->resultSkinFadeoutStartedMillis, "pending progress suppresses skin auto exit");
    fixture.result->komboPresentation_.open(SDL_GetTicks());
    fixture.renderAt(101000);
    require(!fixture.result->resultSkinFadeoutStartedMillis, "open progress suppresses skin auto exit");
    fixture.result->komboPresentation_.dismiss();
    fixture.result->komboSkinResumeMillis_ = 101000;
    fixture.renderAt(101001);
    require(!fixture.result->resultSkinFadeoutStartedMillis, "dismissal gets a fresh result viewing interval");
  }

  testTimeout(false);
  testTimeout(true);
  testBlockedFadeout(false);
  testBlockedFadeout(true);
  testModalPointerOwnershipAndReplayRest();
  testFailedContinuationDoesNotLoop();
  testPauseWhileModalOpen(false);
  testPauseWhileModalOpen(true);
  testCourseReplayOwnsTransition();
}
