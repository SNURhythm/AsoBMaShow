#include "scene/play/PracticeMenuTouchInput.h"
#include "scene/play/RealtimeTouchInputRouter.h"
#include "scene/play/RealtimeTouchPresentation.h"
#include "scene/play/PlayfieldPresentation.h"
#include "scene/play/PlayfieldProjection.h"
#include "scene/play/VirtualControllerLayout.h"
#include "support/AllocationFailure.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <numbers>
#include <type_traits>
#include <utility>
#include <vector>

namespace rendering {
int window_width = design_width;
int window_height = design_height;
int render_width = design_width;
int render_height = design_height;
float ui_scale_x = 1.0F;
float ui_scale_y = 1.0F;
int ui_offset_x = 0;
int ui_offset_y = 0;
} // namespace rendering

namespace {

void require(bool condition, const char *message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

void requireNear(float actual, float expected, const char *message) {
  require(std::abs(actual - expected) < 0.0001F, message);
}

class ConcreteTouchPresentation final : public PlayfieldPresentation {
public:
  void configure(const PlayfieldPresentationConfig &) override {}
  PresentationFrameOutcome
  prepareFrame(const PlayfieldVisualState &state,
               const PlayfieldProjectionResult &projection) override {
    preparedFrameSerial = state.clock.serial;
    if (state.clock.serial == 0 || projection.frameSerial != state.clock.serial) {
      failure = PresentationFailure{
          .diagnostic = skin::SkinDiagnostic{
              .code = "presentation.frame_mismatch",
              .message = "The captured state and projection do not match."},
          .frameSerial = state.clock.serial};
      return PresentationFrameOutcome::CriticalFailure;
    }
    failure.reset();
    return PresentationFrameOutcome::Ready;
  }
  PresentationFrameResult render(RenderContext &) override {
    return {.frameSerial = preparedFrameSerial,
            .outcome = failure.has_value()
                           ? PresentationFrameOutcome::CriticalFailure
                           : PresentationFrameOutcome::Ready,
            .submittedMode = PresentationMode::BuiltIn,
            .bgaCompositeMode = GameplayBgaCompositeMode::FullscreenBuiltIn,
            .failure = failure};
  }
  gameplay::RealtimeTouchLayout touchLayout() const override {
    gameplay::RealtimeTouchLayout layout;
    layout.revision = touchRevision;
    return layout;
  }
  std::uint64_t touchLayoutRevision() const noexcept override {
    return touchRevision;
  }
  std::uint64_t touchHitRegionsRevision() const noexcept override {
    return hitRevision;
  }
  std::vector<PresentationUiHitRegion> touchHitRegions() const override {
    return hitRegions;
  }
  PresentationUiHit hitTestUiControl(UiLogicalPoint) const override {
    return {};
  }
  PresentationTouchResult
  beginPresentationTouch(const PresentationTouchEvent &) override {
    return {};
  }
  PresentationTouchResult
  updatePresentationTouch(const PresentationTouchEvent &) override {
    return {};
  }
  PresentationTouchResult
  endPresentationTouch(const PresentationTouchEvent &, bool) override {
    return {};
  }
  void cancelPresentationTouches(long long) override {}
  void reset() override {}
  void refreshGeometry() override {}
  PresentationMode activeMode() const noexcept override {
    return PresentationMode::BuiltIn;
  }
  std::optional<PresentationFailure> lastFailure() const override {
    return failure;
  }
  void onLanePressed(int, JudgeResult, long long) override {}
  void onLaneReleased(int, long long) override {}
  void onJudge(JudgeResult, int, int, PlayfieldJudgeEventClock,
               bool) override {}

  std::uint64_t touchRevision = 1;
  std::uint64_t hitRevision = 1;
  std::uint64_t preparedFrameSerial = 0;
  std::optional<PresentationFailure> failure;
  std::vector<PresentationUiHitRegion> hitRegions;
};

static_assert(!std::is_abstract_v<ConcreteTouchPresentation>,
              "the complete presentation touch surface is concrete");

void testPresentationFrameContractCarriesExactSerialOnFailure() {
  const PresentationFailure failure{
      .entry = {.package = {.directoryName = "default",
                            .collisionKey = "default"},
                .packageRelativePath = "play/play7.luaskin",
                .collisionKey = "play/play7.luaskin"},
      .revisionDigest = "revision",
      .configurationDigest = "configuration",
      .diagnostic = {.code = "presentation.failure",
                     .message = "fixture failure"},
      .frameSerial = 41};
  const PresentationFrameResult result{
      .frameSerial = 41,
      .outcome = PresentationFrameOutcome::CriticalFailure,
      .submittedMode = PresentationMode::BuiltIn,
      .bgaCompositeMode = GameplayBgaCompositeMode::FullscreenBuiltIn,
      .failure = failure};

  require(result.frameSerial == 41 && result.failure.has_value() &&
              result.failure->frameSerial == result.frameSerial &&
              result.submittedMode == PresentationMode::BuiltIn &&
              result.bgaCompositeMode ==
                  GameplayBgaCompositeMode::FullscreenBuiltIn &&
              !result.preparedBga.has_value(),
          "presentation failure results preserve the exact frame serial and built-in fallback contract");
}

void testTouchPresentationUsesUiNormalizedCoordinates() {
  rendering::window_width = 1920;
  rendering::window_height = 1080;
  rendering::render_width = 2400;
  rendering::render_height = 1200;
  rendering::ui_scale_x = 1.0F;
  rendering::ui_scale_y = 1.0F;
  rendering::ui_offset_x = 240;
  rendering::ui_offset_y = 60;

  const auto topLeft =
      gameplay::realtimeTouchPresentationPoint(0.1F, 0.05F);
  const auto center = gameplay::realtimeTouchPresentationPoint(0.5F, 0.5F);
  const auto bottomRight =
      gameplay::realtimeTouchPresentationPoint(0.9F, 0.95F);
  const auto logicalCenter =
      gameplay::realtimeTouchUiLogicalPoint(0.5F, 0.5F);

  requireNear(topLeft.x, 0.0F,
              "presentation removes the horizontal UI viewport offset");
  requireNear(topLeft.y, 0.0F,
              "presentation removes the vertical UI viewport offset");
  requireNear(center.x, 0.5F,
              "presentation preserves the UI viewport center x");
  requireNear(center.y, 0.5F,
              "presentation preserves the UI viewport center y");
  requireNear(bottomRight.x, 1.0F,
              "presentation maps the UI viewport right edge to one");
  requireNear(bottomRight.y, 1.0F,
              "presentation maps the UI viewport bottom edge to one");
  requireNear(logicalCenter.x, 960.0F,
              "UI hit testing receives logical x after safe-area removal");
  requireNear(logicalCenter.y, 540.0F,
              "UI hit testing receives logical y after safe-area removal");
}

void testLegacyBuiltInTouchFallbackRequiresExplicitOwnership() {
  require(gameplay::realtimeTouchAllowsLegacyBuiltInControl({}),
          "ordinary unowned touches retain the legacy built-in path");
  require(gameplay::realtimeTouchAllowsLegacyBuiltInControl(
              {.kind = PresentationUiControlKind::LaneCover,
               .permitsLegacyBuiltInFallback = true}),
          "the built-in lane-cover adapter can explicitly retain its legacy path");
  require(!gameplay::realtimeTouchAllowsLegacyBuiltInControl(
              {.kind = PresentationUiControlKind::NativeOverlay}),
          "native overlays never leak into the legacy lane-cover handler");
  require(!gameplay::realtimeTouchAllowsLegacyBuiltInControl(
              {.kind = PresentationUiControlKind::Slider,
               .writer = skin::SkinFloatWriterId{4}}) &&
              !gameplay::realtimeTouchAllowsLegacyBuiltInControl(
                  {.kind = PresentationUiControlKind::LaneCover,
                   .writer = skin::SkinFloatWriterId{5}}),
          "skin-owned slider and lane-cover hits remain authoritative when their writer rejects");
  require(gameplay::realtimeTouchRouterTransitionCanReachWorker(false, true) &&
              !gameplay::realtimeTouchRouterTransitionCanReachWorker(true,
                                                                     false),
          "router cancellation reaches a live worker while raw ingress is detached");
  require(gameplay::realtimeTouchShouldScheduleCancelExpiry(
              gameplay::RealtimeTouchRoutingDisposition::Accepted, true,
              true) &&
              !gameplay::realtimeTouchShouldScheduleCancelExpiry(
                  gameplay::RealtimeTouchRoutingDisposition::Accepted, false,
                  false) &&
              !gameplay::realtimeTouchShouldScheduleCancelExpiry(
                  gameplay::RealtimeTouchRoutingDisposition::Accepted, true,
                  false) &&
              !gameplay::realtimeTouchShouldScheduleCancelExpiry(
                  gameplay::RealtimeTouchRoutingDisposition::RetryRequired,
                  true, true),
          "cancel expiry is scheduled only after auxiliary publication and router acknowledgment");
}

struct InputCapture {
  struct AnalogScratchTick {
    replay::LogicalControl control;
    int ticks = 0;
    std::int64_t timestampMicros = 0;
  };

  std::vector<gameplay::RealtimeGameplayInput> events;
  std::vector<gameplay::RealtimeGameplayInput> attempts;
  std::vector<gameplay::RealtimeTouchSample> cancelledTouches;
  std::vector<AnalogScratchTick> analogScratchTicks;
  bool scratchLongNoteHeld = false;
  int failedPressAttemptsRemaining = 0;
  int failedReleaseAttemptsRemaining = 0;
  int failedCancelAttemptsRemaining = 0;

  static bool emit(void *context,
                   const gameplay::RealtimeGameplayInput &event) {
    auto &capture = *static_cast<InputCapture *>(context);
    capture.attempts.push_back(event);
    if (event.type == gameplay::RealtimeGameplayInputType::Press &&
        capture.failedPressAttemptsRemaining > 0) {
      --capture.failedPressAttemptsRemaining;
      return false;
    }
    if (event.type == gameplay::RealtimeGameplayInputType::Release &&
        capture.failedReleaseAttemptsRemaining > 0) {
      --capture.failedReleaseAttemptsRemaining;
      return false;
    }
    capture.events.push_back(event);
    return true;
  }

  static bool longScratchNoteHeld(void *context, int) {
    return static_cast<InputCapture *>(context)->scratchLongNoteHeld;
  }

  static void emitAnalogScratchTicks(void *context,
                                     replay::LogicalControl control,
                                     int ticks,
                                     std::int64_t timestampMicros) {
    static_cast<InputCapture *>(context)->analogScratchTicks.push_back(
        {.control = control, .ticks = ticks, .timestampMicros = timestampMicros});
  }

  static bool cancelTouchLifecycle(
      void *context, const gameplay::RealtimeTouchSample &sample) {
    auto &capture = *static_cast<InputCapture *>(context);
    if (capture.failedCancelAttemptsRemaining > 0) {
      --capture.failedCancelAttemptsRemaining;
      return false;
    }
    capture.cancelledTouches.push_back(sample);
    return true;
  }
};

struct PresentationCapture {
  enum class Call { Begin, Update, End, CancelAll };
  struct Record {
    Call call = Call::Begin;
    PresentationTouchEvent event;
    bool cancelled = false;
  };

  std::vector<Record> records;
  bool consumeTouches = true;

  static PresentationTouchResult begin(
      void *context, const PresentationTouchEvent &event) {
    static_cast<PresentationCapture *>(context)->records.push_back(
        {.call = Call::Begin, .event = event});
    const bool consumed =
        static_cast<PresentationCapture *>(context)->consumeTouches;
    return {.consumed = consumed, .excludeFromGameplay = consumed};
  }

  static PresentationTouchResult update(
      void *context, const PresentationTouchEvent &event) {
    static_cast<PresentationCapture *>(context)->records.push_back(
        {.call = Call::Update, .event = event});
    const bool consumed =
        static_cast<PresentationCapture *>(context)->consumeTouches;
    return {.consumed = consumed, .excludeFromGameplay = consumed};
  }

  static PresentationTouchResult end(void *context,
                                     const PresentationTouchEvent &event,
                                     bool cancelled) {
    static_cast<PresentationCapture *>(context)->records.push_back(
        {.call = Call::End, .event = event, .cancelled = cancelled});
    const bool consumed =
        static_cast<PresentationCapture *>(context)->consumeTouches;
    return {.consumed = consumed, .excludeFromGameplay = consumed};
  }

  static void cancelAll(void *context, long long eventMicros) {
    static_cast<PresentationCapture *>(context)->records.push_back(
        {.call = Call::CancelAll,
         .event = {.eventMicros = eventMicros},
         .cancelled = true});
  }
};

gameplay::RealtimeTouchPresentationSink presentationSink(
    PresentationCapture &capture) {
  return {.context = &capture,
          .begin = &PresentationCapture::begin,
          .update = &PresentationCapture::update,
          .end = &PresentationCapture::end,
          .cancelAll = &PresentationCapture::cancelAll};
}

gameplay::RealtimeTouchLayout makeLayout(bool dragMode = false) {
  gameplay::RealtimeTouchLayout layout;
  layout.revision = 17;
  layout.bottomLeft = {0.1F, 0.9F};
  layout.bottomRight = {0.9F, 0.9F};
  layout.topLeft = {0.3F, 0.1F};
  layout.topRight = {0.7F, 0.1F};
  layout.laneCount = 4;
  layout.lanes = {0, 1, 2, 7};
  layout.scratch = {false, false, false, true};
  layout.dragMode = dragMode;
  return layout;
}

PresentationUiHitRegion rectangleHitRegion(PresentationUiHit hit, float left,
                                           float top, float right,
                                           float bottom) {
  return {.hit = std::move(hit),
          .boundary = {{{left, top},
                        {right, top},
                        {right, bottom},
                        {left, bottom}}}};
}

void testPracticeMenuTouchBeforePlayback() {
  InputCapture input;
  PresentationCapture presentation;
  gameplay::PracticeMenuTouchInput menu(
      {.context = &input, .emit = &InputCapture::emit},
      presentationSink(presentation));
  auto layout = makeLayout();
  gameplay::RealtimeTouchHitSnapshot snapshot{
      .layoutRevision = layout.revision,
      .uiTransform = {.renderWidth = 100, .renderHeight = 100,
                      .uiScaleX = 1, .uiScaleY = 1,
                      .uiWidth = 100, .uiHeight = 100},
      .regionsTopmostFirst = {
          rectangleHitRegion({.kind = PresentationUiControlKind::NativeOverlay},
                             40, 20, 60, 40),
          rectangleHitRegion({.kind = PresentationUiControlKind::Slider},
                             40, 40, 60, 60)}};
  menu.publish(layout, snapshot, 1);
  require(menu.router() != nullptr, "setup owns a controller router without a gameplay worker");
  menu.consume(1, gameplay::RealtimeTouchPhase::Down, 0.25F, 0.8F, 10);
  require(input.events.size() == 1 && input.events.back().lane == 0 &&
              input.events.back().type == gameplay::RealtimeGameplayInputType::Press,
          "setup first lane can start a hold before playback");
  menu.consume(1, gameplay::RealtimeTouchPhase::Cancel, 0.25F, 0.8F, 20);
  require(input.events.size() == 2 &&
              input.events.back().type == gameplay::RealtimeGameplayInputType::Release,
          "cancel immediately releases setup hold without native continuation grace");
  menu.consume(2, gameplay::RealtimeTouchPhase::Down, 0.5F, 0.3F, 30);
  menu.consume(2, gameplay::RealtimeTouchPhase::Up, 0.5F, 0.3F, 40);
  require(input.events.size() == 2 && presentation.records.empty(),
          "native menu buttons cannot press lanes or skin controls underneath");
  menu.consume(3, gameplay::RealtimeTouchPhase::Down, 0.5F, 0.5F, 50);
  menu.consume(3, gameplay::RealtimeTouchPhase::Move, 0.7F, 0.5F, 60);
  menu.consume(3, gameplay::RealtimeTouchPhase::Up, 0.7F, 0.5F, 70);
  require(input.events.size() == 2 && presentation.records.size() == 3 &&
              presentation.records[0].call == PresentationCapture::Call::Begin &&
              presentation.records[1].call == PresentationCapture::Call::Update &&
              presentation.records[2].call == PresentationCapture::Call::End,
          "skin sliders capture a complete drag while excluding note input");
  menu.consume(4, gameplay::RealtimeTouchPhase::Down, 0.25F, 0.8F, 80);
  menu.cancel(90);
  require(input.events.size() == 4 &&
              input.events.back().type == gameplay::RealtimeGameplayInputType::Release,
          "attempt start or pause releases all setup contacts");
  menu.consume(4, gameplay::RealtimeTouchPhase::Move, 0.25F, 0.8F, 100);
  require(input.events.size() == 4, "retired setup contact cannot reenter on a stale move");
}

void testThirdNativeOverlayIsHitTestedAndExcludedFromGameplay() {
  gameplay::RealtimeTouchLayoutRefreshKey refresh;
  refresh.nativeOverlays[2] = {
      .visible = true,
      .left = 40.0F,
      .top = 20.0F,
      .right = 60.0F,
      .bottom = 40.0F,
  };
  require(refresh.nativeOverlays.size() == 3 &&
              refresh.nativeOverlays[2].visible,
          "pause, existing system chrome, and Reset Layout each retain "
          "refresh geometry");

  gameplay::RealtimeTouchHitSnapshot snapshot{
      .layoutRevision = 33,
      .uiTransform = {.renderWidth = 100,
                      .renderHeight = 100,
                      .uiScaleX = 1.0F,
                      .uiScaleY = 1.0F,
                      .uiWidth = 100,
                      .uiHeight = 100},
      .regionsTopmostFirst = {rectangleHitRegion(
          {.kind = PresentationUiControlKind::NativeOverlay}, 40.0F, 20.0F,
          60.0F, 40.0F)}};
  gameplay::RealtimeTouchHitCaptureTracker captures;
  gameplay::RealtimeTouchSample sample{
      .fingerId = 333,
      .phase = gameplay::RealtimeTouchPhase::Down,
      .normalizedX = 0.5F,
      .normalizedY = 0.3F,
      .steadyTimestampMicros = 100};
  gameplay::populateRealtimeTouchPresentationMetadata(sample, snapshot,
                                                       captures);
  sample.excludedFromGameplay =
      sample.presentationHit.kind != PresentationUiControlKind::None;

  InputCapture input;
  gameplay::RealtimeTouchInputRouter router(
      33, makeLayout(), {.context = &input, .emit = &InputCapture::emit});
  PresentationCapture presentation;
  gameplay::RealtimeTouchPresentationDispatcher dispatcher(
      presentationSink(presentation));
  require(sample.presentationHit.kind ==
                  PresentationUiControlKind::NativeOverlay &&
              router.consume(sample) && input.events.empty() &&
              !dispatcher.consume(sample, 100).consumed &&
              !gameplay::realtimeTouchAllowsLegacyBuiltInControl(
                  sample.presentationHit),
          "the third native overlay excludes gameplay, skin dispatch, and "
          "legacy lane-cover authority");
}

void testImmutableHitSnapshotPublishesValueOwnedTopmostGeometry() {
  const PresentationUiHit lower{
      .kind = PresentationUiControlKind::Slider,
      .layoutRevision = 71,
      .sourceObject = 1,
      .authoredOrdinal = 3,
      .writer = skin::SkinFloatWriterId{4}};
  const PresentationUiHit topmost{
      .kind = PresentationUiControlKind::LaneCover,
      .layoutRevision = 71,
      .sourceObject = 2,
      .authoredOrdinal = 9,
      .writer = skin::SkinFloatWriterId{5}};
  gameplay::RealtimeTouchHitSnapshot source{
      .layoutRevision = 17,
      .uiTransform = {.renderWidth = 2400,
                      .renderHeight = 1200,
                      .uiScaleX = 1.0F,
                      .uiScaleY = 1.0F,
                      .uiOffsetX = 240,
                      .uiOffsetY = 60},
      .regionsTopmostFirst = {
          rectangleHitRegion(topmost, 950.0F, 500.0F, 1'050.0F, 600.0F),
          rectangleHitRegion(lower, 900.0F, 450.0F, 1'100.0F, 650.0F)}};
  gameplay::RealtimeTouchHitSnapshotPublication publication;
  require(publication.publish(source),
          "main thread atomically publishes value-owned hit geometry");
  source.regionsTopmostFirst.clear();

  const auto published = publication.acquire();
  require(published && published->layoutRevision == 17 &&
              published->hitTest(0.5F, 0.5F) == topmost,
          "raw hit testing uses the immutable topmost snapshot after the source changes");
}

void testRawHitCaptureFreezesDownIdentityAndResetPermitsReuse() {
  const PresentationUiHit topmost{
      .kind = PresentationUiControlKind::Slider,
      .layoutRevision = 81,
      .sourceObject = 7,
      .authoredOrdinal = 12,
      .writer = skin::SkinFloatWriterId{13}};
  const PresentationUiHit replacement{
      .kind = PresentationUiControlKind::NativeOverlay,
      .layoutRevision = 82,
      .sourceObject = 8,
      .authoredOrdinal = 14};
  gameplay::RealtimeTouchHitSnapshot first{
      .layoutRevision = 21,
      .uiTransform = {.renderWidth = 100,
                      .renderHeight = 100,
                      .uiScaleX = 1.0F,
                      .uiScaleY = 1.0F},
      .regionsTopmostFirst = {
          rectangleHitRegion(topmost, 20.0F, 20.0F, 80.0F, 80.0F)}};
  gameplay::RealtimeTouchHitSnapshot second{
      .layoutRevision = 22,
      .uiTransform = first.uiTransform,
      .regionsTopmostFirst = {
          rectangleHitRegion(replacement, 20.0F, 20.0F, 80.0F, 80.0F)}};
  gameplay::RealtimeTouchHitCaptureTracker captures;
  require(captures.consume({.fingerId = 99,
                            .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = 0.5F,
                            .normalizedY = 0.5F},
                           first) == topmost &&
              captures.consume({.fingerId = 99,
                                .phase = gameplay::RealtimeTouchPhase::Move,
                                .normalizedX = 0.5F,
                                .normalizedY = 0.5F},
                               second) == topmost,
          "move preserves the exact Down hit across overlapping snapshot replacement");
  captures.reset();
  require(captures.consume({.fingerId = 99,
                            .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = 0.5F,
                            .normalizedY = 0.5F},
                           second) == replacement,
          "overflow or layout reset clears raw capture state for pointer reuse");
}

void testRawMetadataFreezesNoHitPresentationPoint() {
  gameplay::RealtimeTouchHitSnapshot snapshot{
      .layoutRevision = 91,
      .uiTransform = {.renderWidth = 200,
                      .renderHeight = 100,
                      .uiScaleX = 2.0F,
                      .uiScaleY = 2.0F,
                      .uiOffsetX = 20,
                      .uiOffsetY = 10,
                      .uiWidth = 100,
                      .uiHeight = 50}};
  gameplay::RealtimeTouchHitCaptureTracker captures;
  gameplay::RealtimeTouchSample sample{
      .fingerId = 100,
      .phase = gameplay::RealtimeTouchPhase::Down,
      .normalizedX = 0.5F,
      .normalizedY = 0.5F};
  gameplay::populateRealtimeTouchPresentationMetadata(sample, snapshot,
                                                       captures);
  require(sample.presentationHit.kind == PresentationUiControlKind::None &&
              !sample.presentationUiPoint &&
              sample.presentationPoint ==
                  gameplay::RealtimeTouchPoint{0.4F, 0.4F},
          "raw gameplay touches freeze their presentation point even without a UI hit");
}

void testPresentationDispatchUsesTheRawSnapshotUiPoint() {
  gameplay::RealtimeTouchHitSnapshot snapshot{
      .layoutRevision = 31,
      .uiTransform = {.renderWidth = 200,
                      .renderHeight = 100,
                      .uiScaleX = 2.0F,
                      .uiScaleY = 2.0F,
                      .uiOffsetX = 20,
                      .uiOffsetY = 10,
                      .uiWidth = 100,
                      .uiHeight = 50}};
  const auto frozen = snapshot.uiPoint(0.5F, 0.5F);
  const auto frozenPresentation = snapshot.presentationPoint(0.5F, 0.5F);
  require(frozen == UiLogicalPoint{40.0F, 20.0F},
          "raw publication converts normalized input with its captured transform");
  require(frozenPresentation == gameplay::RealtimeTouchPoint{0.4F, 0.4F},
          "legacy fallback normalization is frozen from the same raw snapshot");

  PresentationCapture presentation;
  gameplay::RealtimeTouchPresentationDispatcher dispatcher(
      presentationSink(presentation));
  const gameplay::RealtimeTouchSample sample{
      .fingerId = 77,
      .phase = gameplay::RealtimeTouchPhase::Down,
      .normalizedX = 0.5F,
      .normalizedY = 0.5F,
      .presentationHit = {.kind = PresentationUiControlKind::Slider,
                          .layoutRevision = 31,
                          .sourceObject = 4,
                          .authoredOrdinal = 5,
                          .writer = skin::SkinFloatWriterId{6}},
      .presentationUiPoint = frozen};
  snapshot.uiTransform = {.renderWidth = 800,
                          .renderHeight = 600,
                          .uiScaleX = 1.0F,
                          .uiScaleY = 1.0F};
  require(dispatcher.consume(sample, 9'000).consumed &&
              presentation.records.size() == 1 &&
              presentation.records.front().event.uiPoint == *frozen,
          "main-thread drain uses the raw sample's frozen UI point after a resize");
}

void testStableTouchLayoutRevisionParticipatesInSwitchDetection() {
  const gameplay::RealtimeTouchLayoutRefreshKey current{
      .layoutRevision = 17,
      .hitRegionRevision = 23,
      .uiTransform = {.renderWidth = 100,
                      .renderHeight = 50,
                      .uiScaleX = 1.0F,
                      .uiScaleY = 1.0F}};
  auto sameFrame = current;
  auto presentationSwitch = current;
  auto hitRegionMotion = current;
  auto overlayVisibilityChange = current;
  presentationSwitch.layoutRevision = 18;
  hitRegionMotion.hitRegionRevision = 24;
  overlayVisibilityChange.nativeOverlays[0] = {
      .visible = true, .left = 10.0F, .top = 20.0F, .right = 30.0F,
      .bottom = 40.0F};
  require(sameFrame == current,
          "rendering another frame does not invalidate stable touch routing");
  require(presentationSwitch != current,
          "presentation revision invalidates routing with unchanged drawable geometry");
  require(hitRegionMotion != current &&
              hitRegionMotion.layoutRevision == current.layoutRevision,
          "lane-cover motion invalidates hit publication without changing lane routing");
  require(overlayVisibilityChange != current,
          "native overlay visibility invalidates hit publication without a presentation rebuild");
}

gameplay::RealtimeTouchLaneRegion makeLaneRegion(
    gameplay::RealtimeTouchPoint bottomLeft,
    gameplay::RealtimeTouchPoint bottomRight,
    gameplay::RealtimeTouchPoint topLeft,
    gameplay::RealtimeTouchPoint topRight, int lane, bool scratch = false) {
  return {.bottomLeft = bottomLeft,
          .bottomRight = bottomRight,
          .topLeft = topLeft,
          .topRight = topRight,
          .lane = lane,
          .scratch = scratch};
}

gameplay::RealtimeTouchLayout makeAuthoredLayout(bool dragMode = false) {
  gameplay::RealtimeTouchLayout layout;
  layout.dragMode = dragMode;
  layout.laneRegions = {
      makeLaneRegion({0.10F, 0.90F}, {0.34F, 0.90F}, {0.24F, 0.10F},
                     {0.36F, 0.10F}, 21),
      makeLaneRegion({0.42F, 0.90F}, {0.80F, 0.90F}, {0.40F, 0.10F},
                     {0.72F, 0.10F}, 47),
  };
  return layout;
}

void testChartLaneMappingCoversEveryReplayKeyMode() {
  for (const auto &layout : replay::kReplayKeyModeLayouts) {
    const auto first = replay::logicalControlForChartLane(
        layout.keyMode, 0, false);
    require(first == replay::LogicalControl{
                         .kind = replay::LogicalControlKind::Lane,
                         .player = 1,
                         .lane = 0},
            "the first chart lane maps to player one's first logical lane");

    if (layout.players == 2) {
      const int offset = layout.keyMode == 48 ? 26 : 8;
      const auto second = replay::logicalControlForChartLane(
          layout.keyMode, offset, false);
      require(second == replay::LogicalControl{
                            .kind = replay::LogicalControlKind::Lane,
                            .player = 2,
                            .lane = 0},
              "double-play chart lanes use the shared player offset");
    }

    if (layout.hasDirectionalScratch) {
      const auto scratch = replay::logicalControlForChartLane(
          layout.keyMode, 7, true,
          replay::LogicalControlKind::ScratchCounterClockwise);
      require(scratch == replay::LogicalControl{
                             .kind = replay::LogicalControlKind::
                                 ScratchCounterClockwise,
                             .player = 1,
                             .lane = -1},
              "directional scratch maps through the shared lane authority");
    }
  }
}

void testKeyboardWheelsKeepLaneReplayControls() {
  for (const int mode : {24, 48}) {
    const int laneCount = mode == 24 ? 26 : 52;
    for (int lane = 0; lane < laneCount; ++lane) {
      const bool wheel = lane % 26 >= 24;
      const auto control = replay::logicalControlForChartLane(mode, lane, wheel);
      require(control == replay::LogicalControl{
                             .kind = replay::LogicalControlKind::Lane,
                             .player = lane / 26 + 1,
                             .lane = lane % 26},
              "keyboard wheels retain ordinary lane controls, including player two");
      require(replay::physicalChartLaneForLogicalControl(mode, *control) == lane,
              "every keyboard replay lane maps back to its physical chart lane");
    }
    auto layout = makeLayout();
    layout.keyMode = mode;
    layout.laneRegions.clear();
    layout.lanes.clear();
    layout.scratch.clear();
    layout.laneCount = laneCount;
    layout.bottomLeft = {0, 1};
    layout.bottomRight = {1, 1};
    layout.topLeft = {0, 0};
    layout.topRight = {1, 0};
    layout.touchConfig.tapToScratch = false;
    for (int lane = 0; lane < laneCount; ++lane) {
      layout.lanes.push_back(lane);
      layout.scratch.push_back(lane % 26 >= 24);
    }
    InputCapture capture;
    gameplay::RealtimeTouchInputRouter router(
        42, layout, {.context = &capture, .emit = &InputCapture::emit});
    for (int lane = 0; lane < laneCount; ++lane) {
      const float x = (lane + 0.5F) / laneCount;
      require(router.consume({.fingerId = lane + 1,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = x, .normalizedY = 0.5F,
                              .steadyTimestampMicros = 1000 + lane * 2}),
              "every keyboard lane accepts touch down");
      require(capture.events.size() == static_cast<std::size_t>(lane * 2 + 1) &&
                  capture.events.back().lane == lane &&
                  capture.events.back().hasReplayControl &&
                  capture.events.back().replayControl.kind == replay::LogicalControlKind::Lane,
              "wheel touch presses immediately without turntable gestures");
      require(router.consume({.fingerId = lane + 1,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .normalizedX = x, .normalizedY = 0.5F,
                              .steadyTimestampMicros = 1001 + lane * 2}),
              "every keyboard lane releases on touch up");
      require(capture.events.back().lane == lane &&
                  capture.events.back().type == gameplay::RealtimeGameplayInputType::Release,
              "wheel lift releases its own lane");
    }
  }
}

void testDirectTouchEmitsTimestampedLaneEdges() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      42, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 11,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 123'456}),
          "touch down is accepted");
  require(router.consume({.fingerId = 11,
                          .phase = gameplay::RealtimeTouchPhase::Up,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 124'000}),
          "touch up is accepted");
  require(
      capture.events.size() == 2 && capture.events[0].epoch == 42 &&
          capture.events[0].type ==
              gameplay::RealtimeGameplayInputType::Press &&
          capture.events[0].source ==
              gameplay::RealtimeGameplayInputSource::Touch &&
          capture.events[0].lane == 0 && capture.events[0].hasReplayControl &&
          capture.events[0].replayControl ==
              replay::LogicalControl{.kind = replay::LogicalControlKind::Lane,
                                     .player = 1,
                                     .lane = 0} &&
          capture.events[0].steadyTimestampMicros == 123'456 &&
          capture.events[1].type ==
              gameplay::RealtimeGameplayInputType::Release &&
          capture.events[1].source ==
              gameplay::RealtimeGameplayInputSource::Touch &&
          capture.events[1].lane == 0,
      "native samples preserve their timestamp and lane edge order");
}

void testScratchlessTouchPreservesBmsChannelReplayMapping() {
  struct Case {
    int keyMode;
    std::vector<int> visualLanes;
  };
  for (const auto &[keyMode, visualLanes] :
       {Case{4, {0, 1, 3, 4}}, Case{6, {0, 1, 2, 4, 5, 6}},
        Case{8, {7, 0, 1, 2, 3, 4, 5, 6}}}) {
    InputCapture capture;
    auto layout = makeLayout();
    layout.keyMode = keyMode;
    layout.laneCount = visualLanes.size();
    layout.lanes = visualLanes;
    layout.scratch.assign(visualLanes.size(), false);
    gameplay::RealtimeTouchInputRouter router(
        42, layout, {.context = &capture, .emit = &InputCapture::emit});

    require(router.consume({.fingerId = keyMode,
                            .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = 0.21F,
                            .normalizedY = 0.5F,
                            .steadyTimestampMicros = 123'456}),
            "scratchless touch down reaches gameplay");
    require(router.consume({.fingerId = keyMode,
                            .phase = gameplay::RealtimeTouchPhase::Up,
                            .normalizedX = 0.21F,
                            .normalizedY = 0.5F,
                            .steadyTimestampMicros = 124'000}),
            "scratchless touch up reaches gameplay");
    require(capture.events.size() == 2 &&
                capture.events[0].lane == visualLanes.front() &&
                capture.events[1].lane == visualLanes.front() &&
                capture.events[0].hasReplayControl &&
                capture.events[1].hasReplayControl &&
                capture.events[0].replayControl == replay::LogicalControl{
                    .kind = replay::LogicalControlKind::Lane,
                    .player = 1,
                    .lane = visualLanes.front()} &&
                capture.events[1].replayControl ==
                    capture.events[0].replayControl,
            "non-stock BRD modes preserve their physical BMS channel lane");
  }
}

void testTouchLayoutDoesNotClampChartsAboveSixtyFourLanes() {
  InputCapture capture;
  auto layout = makeLayout();
  layout.keyMode = 65;
  layout.laneCount = 65;
  layout.lanes.clear();
  layout.scratch.assign(layout.laneCount, false);
  for (int lane = 0; lane < static_cast<int>(layout.laneCount); ++lane) {
    layout.lanes.push_back(lane);
  }
  gameplay::RealtimeTouchInputRouter router(
      42, std::move(layout),
      {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 65,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.899F,
                          .normalizedY = 0.9F,
                          .steadyTimestampMicros = 123'456}),
          "touch on a chart above sixty-four lanes reaches gameplay");
  require(capture.events.size() == 1 && capture.events.front().lane == 64 &&
              !capture.events.front().hasReplayControl,
          "touch routing preserves the final dynamic chart lane");
}

void testAuthoredLaneRegionsPreservePerspectiveWidthsAndGaps() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      66, makeAuthoredLayout(), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 1,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.25F,
                          .normalizedY = 0.20F,
                          .steadyTimestampMicros = 1}) &&
              router.consume({.fingerId = 1,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .steadyTimestampMicros = 2}) &&
              router.consume({.fingerId = 2,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 0.70F,
                              .normalizedY = 0.20F,
                              .steadyTimestampMicros = 3}) &&
              router.consume({.fingerId = 2,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .steadyTimestampMicros = 4}) &&
              router.consume({.fingerId = 3,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 0.38F,
                              .normalizedY = 0.50F,
                              .steadyTimestampMicros = 5}),
          "authored lane samples are accepted");
  require(capture.events.size() == 4 && capture.events[0].lane == 21 &&
              capture.events[1].lane == 21 && capture.events[2].lane == 47 &&
              capture.events[3].lane == 47,
          "perspective quads retain their authored widths while gaps stay inert");
}

void testAuthoredLaneRegionsUseFirstMatchForEdgesAndOverlaps() {
  auto layout = makeAuthoredLayout();
  layout.laneRegions = {
      makeLaneRegion({0.10F, 0.90F}, {0.50F, 0.90F}, {0.10F, 0.10F},
                     {0.50F, 0.10F}, 31),
      makeLaneRegion({0.50F, 0.90F}, {0.90F, 0.90F}, {0.50F, 0.10F},
                     {0.90F, 0.10F}, 32),
      makeLaneRegion({0.30F, 0.90F}, {0.49F, 0.90F}, {0.30F, 0.10F},
                     {0.49F, 0.10F}, 33),
  };
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      67, layout, {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 1,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.50F,
                          .normalizedY = 0.50F,
                          .steadyTimestampMicros = 1}) &&
              router.consume({.fingerId = 1,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .steadyTimestampMicros = 2}) &&
              router.consume({.fingerId = 2,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 0.40F,
                              .normalizedY = 0.50F,
                              .steadyTimestampMicros = 3}),
          "shared edges and overlaps are routable");
  require(capture.events.size() == 3 && capture.events[0].lane == 31 &&
              capture.events[1].lane == 31 && capture.events[2].lane == 31,
          "the first authored region owns shared edges and overlap priority");
}

void testAuthoredScratchRegionsFollowTheirOwnPlacement() {
  auto layout = makeAuthoredLayout();
  layout.laneRegions = {
      makeLaneRegion({0.10F, 0.90F}, {0.30F, 0.90F}, {0.10F, 0.10F},
                     {0.30F, 0.10F}, 7, true),
      makeLaneRegion({0.40F, 0.90F}, {0.60F, 0.90F}, {0.40F, 0.10F},
                     {0.60F, 0.10F}, 3),
      makeLaneRegion({0.70F, 0.90F}, {0.90F, 0.90F}, {0.70F, 0.10F},
                     {0.90F, 0.10F}, 15, true),
  };
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      68, layout, {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 1,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.50F,
                          .normalizedY = 0.50F,
                          .steadyTimestampMicros = 1}) &&
              router.consume({.fingerId = 2,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 0.20F,
                              .normalizedY = 0.50F,
                              .steadyTimestampMicros = 2}) &&
              router.consume({.fingerId = 2,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.20F,
                              .normalizedY = 0.48F,
                              .steadyTimestampMicros = 3}) &&
              router.consume({.fingerId = 3,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 0.80F,
                              .normalizedY = 0.50F,
                              .steadyTimestampMicros = 4}) &&
              router.consume({.fingerId = 3,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.80F,
                              .normalizedY = 0.48F,
                              .steadyTimestampMicros = 5}),
          "center normal and left/right scratch authored regions accept touch input");
  require(capture.events.size() == 3 && capture.events[0].lane == 3 &&
              capture.events[1].lane == 7 && capture.events[2].lane == 15 &&
              capture.events[1].replayControl.kind ==
                  replay::LogicalControlKind::ScratchClockwise,
          "scratch behavior follows authored geometry rather than lane order");
}

void testAuthoredLayoutReplacementCancelsTheOldRegion() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      69, makeAuthoredLayout(), {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 1,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.25F,
                          .normalizedY = 0.20F,
                          .steadyTimestampMicros = 1}),
          "authored layout begins a lane press");
  auto replacement = makeAuthoredLayout();
  replacement.laneRegions.front().lane = 99;
  require(router.updateLayout(replacement, 2),
          "authored layout replacement is accepted");
  require(capture.events.size() == 2 && capture.events[1].type ==
                                          gameplay::RealtimeGameplayInputType::Release &&
              capture.events[1].lane == 21,
          "replacing authored regions releases the old lane before switching");
}

void testLegacyLayoutAdapterKeepsItsRightSharedEdgeOwner() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      70, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 1,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.35F,
                          .normalizedY = 0.50F,
                          .steadyTimestampMicros = 1}),
          "legacy layout accepts its lane boundary");
  require(capture.events.size() == 1 && capture.events.front().lane == 1,
          "the built-in uniform adapter preserves legacy right-edge ownership");
}

void testLegacyLayoutAdapterStillClampsOutsideTheTrapezoid() {
  auto layout = makeLayout();
  layout.scratch.assign(layout.laneCount, false);
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      71, layout, {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 1,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = -0.5F,
                          .normalizedY = 1.2F,
                          .steadyTimestampMicros = 1}) &&
              router.consume({.fingerId = 1,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .steadyTimestampMicros = 2}) &&
              router.consume({.fingerId = 2,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 1.5F,
                              .normalizedY = -0.2F,
                              .steadyTimestampMicros = 3}),
          "legacy non-drag input accepts samples outside its trapezoid");
  require(capture.events.size() == 3 && capture.events[0].lane == 0 &&
              capture.events[1].lane == 0 && capture.events[2].lane == 7,
          "legacy uniform layout retains horizontal and vertical clamping");
}

void testDragModeChangesLaneWithoutWaitingForAFrame() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      7, makeLayout(true), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 1,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.39F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 1}),
          "drag touch starts in lane one");
  require(router.consume({.fingerId = 1,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.61F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 2}),
          "drag move changes lanes");
  require(capture.events.size() == 3 && capture.events[0].lane == 1 &&
              capture.events[1].type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events[1].lane == 1 &&
              capture.events[2].type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events[2].lane == 2,
          "drag movement serializes release before the next press");
}

void testDragThroughOccupiedLaneKeepsOtherTouches() {
  using Phase = gameplay::RealtimeTouchPhase;
  using Edge = gameplay::RealtimeGameplayInputType;
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      7, makeLayout(true), {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({1, Phase::Down, 0.25F, 0.5F, 10}) &&
              router.consume({2, Phase::Down, 0.39F, 0.5F, 20}) &&
              router.consume({3, Phase::Down, 0.61F, 0.5F, 30}) &&
              router.consume({3, Phase::Move, 0.25F, 0.5F, 40}) &&
              router.consume({3, Phase::Move, 0.61F, 0.5F, 50}),
          "an occupied drag destination is not a delivery failure");
  require(capture.events.size() == 5 && capture.events[3].lane == 2 &&
              capture.events[3].type == Edge::Release && capture.events[4].lane == 2 &&
              capture.events[4].type == Edge::Press,
          "the dragging finger can return to a free lane without releasing other fingers");
}

void testSpinScratchUsesPlatterCoordinatesInDragMode() {
  using Phase = gameplay::RealtimeTouchPhase;
  for (float radiusX : {0.15F, 0.25F, 0.40F}) {
    for (int from : {0, 90}) {
      for (int step : {-4, 4}) {
        gameplay::RealtimeTouchLayout layout;
        layout.keyMode = 7;
        layout.dragMode = true;
        layout.laneRegions = {{
            .lane = 7, .scratch = true, .spinScratch = true, .requiresInside = true,
            .circle = gameplay::RealtimeTouchCircle{
                .center = {0.5F, 0.5F}, .radiusX = radiusX, .radiusY = 0.25F}}};
        InputCapture capture;
        gameplay::RealtimeTouchInputRouter router(
            96, std::move(layout), {.context = &capture, .emit = &InputCapture::emit,
                                     .emitAnalogScratchTicks = &InputCapture::emitAnalogScratchTicks});
        for (int i = 0; i <= 2; ++i) {
          const float angle = (from + i * step) * std::numbers::pi_v<float> / 180;
          require(router.consume({1, i == 0 ? Phase::Down : Phase::Move,
                                  0.5F + 0.75F * radiusX * std::cos(angle),
                                  0.5F + 0.75F * 0.25F * std::sin(angle), 10 + i}),
                  "a continuous platter movement stays on its region");
        }
        requireNear(router.spinScratchRotationDegrees(), 2.0F * step,
                    "screen aspect and starting point do not alter platter angle");
        require(capture.events.size() == 1 && capture.analogScratchTicks.size() == 2 &&
                    capture.analogScratchTicks.front().ticks == 1 &&
                    capture.analogScratchTicks.back().ticks == 1,
                "each four-degree step produces one tick and no second hit");
      }
    }
  }
}

void testTapScratchAndSideTapPolicies() {
  for (const bool tap : {false, true}) {
    auto layout = makeLayout();
    layout.touchConfig.tapToScratch = tap;
    InputCapture capture;
    gameplay::RealtimeTouchInputRouter router(1, layout,
        {.context = &capture, .emit = &InputCapture::emit});
    require(router.consume({.fingerId = 1, .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = .75F, .normalizedY = .5F, .steadyTimestampMicros = 100}),
            "scratch touch-down is accepted");
    require(capture.events.size() == (tap ? 1 : 0), "tap scratch is opt-in");
    if (tap) {
      require(router.consume({.fingerId = 1, .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = .75F, .normalizedY = .2F, .steadyTimestampMicros = 110}) &&
                  capture.events.size() == 1, "tap scratch holds without flick direction changes");
      require(router.consume({.fingerId = 1, .phase = gameplay::RealtimeTouchPhase::Up,
                              .steadyTimestampMicros = 120}) && capture.events.size() == 2 &&
                  capture.events.back().type == gameplay::RealtimeGameplayInputType::Release,
              "lifting tap scratch releases it");
    }
  }
  for (const auto mode : {input::SideTapMode::EdgeLane, input::SideTapMode::Scratch,
                          input::SideTapMode::Ignore}) {
    auto layout = makeLayout();
    layout.touchConfig = {.tapToScratch = true, .sideTapMode = mode};
    InputCapture capture;
    gameplay::RealtimeTouchInputRouter router(1, layout,
        {.context = &capture, .emit = &InputCapture::emit});
    require(router.consume({.fingerId = 1, .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = -.2F, .normalizedY = .5F, .steadyTimestampMicros = 100}),
            "side touch is accepted or ignored safely");
    require(mode == input::SideTapMode::Ignore ? capture.events.empty()
                : capture.events.size() == 1 && capture.events.front().lane ==
                    (mode == input::SideTapMode::Scratch ? 7 : 0),
            "side touch follows its selected policy");
  }
}

void testDragBetweenTapScratchAndVirtualPlatter() {
  for (const bool spin : {false, true}) {
    gameplay::RealtimeTouchLayout layout;
    layout.keyMode = 7;
    layout.dragMode = true;
    layout.touchConfig.tapToScratch = true;
    auto playfield = makeLaneRegion({.1F, .9F}, {.4F, .9F}, {.1F, .1F}, {.4F, .1F}, 7, true);
    auto platter = makeLaneRegion({.6F, .9F}, {.9F, .9F}, {.6F, .1F}, {.9F, .1F}, 7, true);
    platter.requiresInside = true;
    platter.spinScratch = spin;
    platter.circle = gameplay::RealtimeTouchCircle{.center = {.75F, .5F}, .radiusX = .15F, .radiusY = .4F};
    layout.laneRegions = {playfield, platter};
    InputCapture capture;
    gameplay::RealtimeTouchInputRouter router(1, layout,
        {.context = &capture, .emit = &InputCapture::emit});
    require(router.consume({.fingerId = 1, .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = .2F, .normalizedY = .5F, .steadyTimestampMicros = 1}) &&
                router.consume({.fingerId = 1, .phase = gameplay::RealtimeTouchPhase::Move,
                                .normalizedX = .85F, .normalizedY = .5F, .steadyTimestampMicros = 2}) &&
                capture.events.size() == 2 &&
                capture.events.back().type == gameplay::RealtimeGameplayInputType::Release,
            "dragging a tap scratch onto its virtual platter releases the tap and waits for a gesture");
    require(router.consume({.fingerId = 1, .phase = gameplay::RealtimeTouchPhase::Move,
                            .normalizedX = .2F, .normalizedY = .5F, .steadyTimestampMicros = 3}) &&
                capture.events.size() == 3 &&
                capture.events.back().type == gameplay::RealtimeGameplayInputType::Press,
            "dragging a virtual platter onto its authored scratch immediately presses the tap");
    require(router.cancelAll(4) && capture.events.size() == 4,
            "cross-region tap scratch retains cancellation ownership");
  }
}

void testTapScratchOwnershipAndDoublePlaySides() {
  auto layout = makeAuthoredLayout(true);
  layout.keyMode = 14;
  layout.touchConfig = {.tapToScratch = true, .sideTapMode = input::SideTapMode::Scratch};
  layout.laneRegions[0].lane = 7;
  layout.laneRegions[0].scratch = true;
  layout.laneRegions[1].lane = 15;
  layout.laneRegions[1].scratch = true;
  require(!gameplay::hitTestRealtimeTouchLayout(layout, .38F, .5F, false),
          "side scratch does not fill the gap between authored DP playfields");
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(1, layout,
      {.context = &capture, .emit = &InputCapture::emit});
  for (const auto [finger, x] : {std::pair{1, -.2F}, std::pair{2, 1.2F}}) {
    require(router.consume({.fingerId = finger, .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = x, .normalizedY = .5F, .steadyTimestampMicros = 100}),
            "DP side scratch accepts both sides in drag mode");
  }
  require(capture.events.size() == 2 && capture.events[0].lane == 7 &&
              capture.events[1].lane == 15 && capture.events[0].hasReplayControl &&
              capture.events[0].replayControl.player == 1 &&
              capture.events[1].replayControl.player == 2 &&
              capture.events[0].replayControl.kind == replay::LogicalControlKind::ScratchClockwise,
          "DP side taps target each physical side with valid scratch replay identities");
  (void)router.consume({.fingerId = 3, .phase = gameplay::RealtimeTouchPhase::Down,
                        .normalizedX = -.1F, .normalizedY = .5F, .steadyTimestampMicros = 110});
  require(capture.events.size() == 2, "a second finger cannot duplicate a held tap scratch");
  capture.failedReleaseAttemptsRemaining = 1;
  require(!router.cancelAll(120) && router.cancelAll(121) && capture.events.size() == 4 &&
              capture.events[2].replayControl == capture.events[1].replayControl &&
              capture.events[3].replayControl == capture.events[0].replayControl,
          "tap scratch cancellation retries failed publication and releases both replay controls");
  require(router.cancelAll(122) && capture.events.size() == 4,
          "repeated cancellation does not duplicate tap scratch releases");
  layout.touchConfig.sideTapMode = input::SideTapMode::Ignore;
  require(!gameplay::hitTestRealtimeTouchLayout(layout, .15F, .1F, false) &&
              gameplay::hitTestRealtimeTouchLayout(layout, .15F, .85F, false).has_value(),
          "ignore policy follows sloped authored edges at the touch height");
}

void testScratchFlickEmitsAtomicBackspinAndPressPair() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      9, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 3,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.75F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 10}),
          "scratch touch begins without a key edge");
  require(router.consume({.fingerId = 3,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.75F,
                          .normalizedY = 0.48F,
                          .steadyTimestampMicros = 20}),
          "first scratch direction emits a press");
  require(router.consume({.fingerId = 3,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.75F,
                          .normalizedY = 0.51F,
                          .steadyTimestampMicros = 30}),
          "direction reversal emits backspin release and press");
  require(capture.events.size() == 3 &&
              capture.events[0].type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events[1].type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events[1].backSpin &&
              capture.events[1].hasReplayControl &&
              capture.events[1].replayControl.kind ==
                  replay::LogicalControlKind::ScratchClockwise &&
              capture.events[2].type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events[2].hasReplayControl &&
              capture.events[2].replayControl.kind ==
                  replay::LogicalControlKind::ScratchCounterClockwise,
          "scratch reversal remains ordered on the realtime ingress");
}

void testScratchLongNoteIgnoresSmallDirectionJitter() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      11, makeLayout(),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .scratchLongNoteHeld = &InputCapture::longScratchNoteHeld});
  require(router.consume({.fingerId = 24,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.75F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 130}) &&
              router.consume({.fingerId = 24,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.75F,
                              .normalizedY = 0.48F,
                              .steadyTimestampMicros = 140}),
          "scratch-LN fixture emits its initial direction press");
  capture.scratchLongNoteHeld = true;
  require(router.consume({.fingerId = 24,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.75F,
                          .normalizedY = 0.485F,
                          .steadyTimestampMicros = 150}),
          "small reverse movement is accepted during a scratch LN");
  require(capture.events.size() == 1 &&
              capture.events.front().type ==
                  gameplay::RealtimeGameplayInputType::Press,
          "active scratch LN jitter emits neither release nor re-press");
}

void testSpinScratchWaitsForAnAngularStepBeforePressing() {
  gameplay::RealtimeTouchLayout layout;
  layout.keyMode = 7;
  layout.touchConfig = {.tapToScratch = true, .sideTapMode = input::SideTapMode::Ignore};
  layout.laneRegions = {{
      .bottomLeft = {0.20F, 0.80F},
      .bottomRight = {0.80F, 0.80F},
      .topLeft = {0.20F, 0.20F},
      .topRight = {0.80F, 0.20F},
      .lane = 7,
      .scratch = true,
      .spinScratch = true,
      .requiresInside = true,
      .circle = gameplay::RealtimeTouchCircle{
          .center = {0.50F, 0.50F}, .radiusX = 0.30F, .radiusY = 0.30F},
  }};
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      94, std::move(layout), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 301,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.80F,
                          .normalizedY = 0.50F,
                          .steadyTimestampMicros = 1'000}) &&
              router.consume({.fingerId = 301,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.799F,
                              .normalizedY = 0.510F,
                              .steadyTimestampMicros = 1'010}),
          "spin scratch accepts a movement smaller than its first angular step");
  require(capture.events.empty(),
          "spin scratch does not treat a sub-step circular movement as a flick");

  require(router.consume({.fingerId = 301,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.799F,
                          .normalizedY = 0.521F,
                          .steadyTimestampMicros = 1'020}),
          "spin scratch accepts the movement that completes its first step");
  require(capture.events.size() == 1 &&
              capture.events.front().type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events.front().lane == 7 &&
              capture.events.front().replayControl.kind ==
                  replay::LogicalControlKind::ScratchClockwise,
          "a completed clockwise angular step produces the canonical scratch press");
}

void testSpinScratchDefersAngularTrackingUntilFingerLeavesCenterDeadZone() {
  gameplay::RealtimeTouchLayout layout;
  layout.keyMode = 7;
  layout.laneRegions = {{
      .bottomLeft = {0.20F, 0.80F},
      .bottomRight = {0.80F, 0.80F},
      .topLeft = {0.20F, 0.20F},
      .topRight = {0.80F, 0.20F},
      .lane = 7,
      .scratch = true,
      .spinScratch = true,
      .requiresInside = true,
      .circle = gameplay::RealtimeTouchCircle{
          .center = {0.50F, 0.50F}, .radiusX = 0.30F, .radiusY = 0.30F},
  }};
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      97, std::move(layout), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 304,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.50F,
                          .normalizedY = 0.50F,
                          .steadyTimestampMicros = 1'000}) &&
              router.consume({.fingerId = 304,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.50F,
                              .normalizedY = 0.51F,
                              .steadyTimestampMicros = 1'010}),
          "spin scratch accepts a small radial center movement");
  require(capture.events.empty(),
          "spin scratch does not convert a center movement into turntable ticks");

  require(router.consume({.fingerId = 304,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.80F,
                          .normalizedY = 0.50F,
                          .steadyTimestampMicros = 1'020}),
          "spin scratch accepts a radial move that leaves the center dead zone");
  require(capture.events.empty(),
          "leaving the center dead zone initializes the turntable without a tick");

  require(router.consume({.fingerId = 304,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.799F,
                          .normalizedY = 0.521F,
                          .steadyTimestampMicros = 1'030}) &&
              capture.events.size() == 1 &&
              capture.events.front().type ==
                  gameplay::RealtimeGameplayInputType::Press,
          "a subsequent rim rotation emits the first scratch press");
}

void testSpinScratchPublishesOnlyCompletedAngularTicksForControls() {
  gameplay::RealtimeTouchLayout layout;
  layout.keyMode = 7;
  layout.laneRegions = {{
      .bottomLeft = {0.20F, 0.80F},
      .bottomRight = {0.80F, 0.80F},
      .topLeft = {0.20F, 0.20F},
      .topRight = {0.80F, 0.20F},
      .lane = 7,
      .scratch = true,
      .spinScratch = true,
      .requiresInside = true,
      .circle = gameplay::RealtimeTouchCircle{
          .center = {0.50F, 0.50F}, .radiusX = 0.30F, .radiusY = 0.30F},
  }};
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      96, std::move(layout),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .emitAnalogScratchTicks = &InputCapture::emitAnalogScratchTicks});

  require(router.consume({.fingerId = 303,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.80F,
                          .normalizedY = 0.50F,
                          .steadyTimestampMicros = 1'000}) &&
              router.consume({.fingerId = 303,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.799F,
                              .normalizedY = 0.510F,
                              .steadyTimestampMicros = 1'010}),
          "spin scratch accepts a sub-tick angular movement");
  require(capture.analogScratchTicks.empty(),
          "a sub-tick angular movement publishes no Start/Select adjustment");

  require(router.consume({.fingerId = 303,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.799F,
                          .normalizedY = 0.521F,
                          .steadyTimestampMicros = 1'020}),
          "spin scratch accepts the first completed angular tick");
  require(capture.analogScratchTicks.size() == 1 &&
              capture.analogScratchTicks.front().control.kind ==
                  replay::LogicalControlKind::ScratchClockwise &&
              capture.analogScratchTicks.front().ticks == 1 &&
              capture.analogScratchTicks.front().timestampMicros == 1'020,
          "a completed turntable angle tick publishes one canonical analog scratch delta");

  require(router.advanceSpinScratch(2'000'000) &&
              capture.analogScratchTicks.size() == 1,
          "stopping the turntable does not synthesize time-based control ticks");
}

void testSpinScratchRefreshesAndExpiresItsHeldDirection() {
  gameplay::RealtimeTouchLayout layout;
  layout.keyMode = 7;
  layout.laneRegions = {{
      .bottomLeft = {0.20F, 0.80F},
      .bottomRight = {0.80F, 0.80F},
      .topLeft = {0.20F, 0.20F},
      .topRight = {0.80F, 0.20F},
      .lane = 7,
      .scratch = true,
      .spinScratch = true,
      .requiresInside = true,
      .circle = gameplay::RealtimeTouchCircle{
          .center = {0.50F, 0.50F}, .radiusX = 0.30F, .radiusY = 0.30F},
  }};
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      95, std::move(layout), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 302,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.80F,
                          .normalizedY = 0.50F,
                          .steadyTimestampMicros = 1'000}) &&
              router.consume({.fingerId = 302,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.799F,
                              .normalizedY = 0.521F,
                              .steadyTimestampMicros = 1'020}) &&
              router.advanceSpinScratch(151'019),
          "spin scratch remains held until its movement grace expires");
  require(capture.events.size() == 1 &&
              capture.events.front().type ==
                  gameplay::RealtimeGameplayInputType::Press,
          "the grace period retains the completed scratch direction");

  require(router.advanceSpinScratch(151'020),
          "spin scratch can release exactly at the grace deadline");
  require(capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events.back().lane == 7,
          "spin scratch releases when the turntable has stopped moving");

  require(router.consume({.fingerId = 302,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.797F,
                          .normalizedY = 0.542F,
                          .steadyTimestampMicros = 151'030}),
          "the retained physical contact accepts another turn after timeout");
  require(capture.events.size() == 3 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events.back().replayControl.kind ==
                  replay::LogicalControlKind::ScratchClockwise &&
              std::abs(router.spinScratchRotationDegrees()) > 6.0F,
          "a renewed circular turn re-presses and advances the rotating visual marker");
}

void testNormalModeMapsTouchesBelowProjectedPlayfield() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      5, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 20,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.98F,
                          .steadyTimestampMicros = 50}),
          "normal-mode touch below the judge line is accepted");
  require(capture.events.size() == 1 &&
              capture.events[0].type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events[0].lane == 1,
          "normal mode preserves horizontal lane mapping below the playfield");
}

void testUiExcludedFingerNeverEmitsGameplayEdges() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      6, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});

  require(router.consume({.fingerId = 21,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 60,
                          .excludedFromGameplay = true}) &&
              router.consume({.fingerId = 21,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.5F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 70,
                              .excludedFromGameplay = true}) &&
              router.consume({.fingerId = 21,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .normalizedX = 0.5F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 80,
                              .excludedFromGameplay = true}),
          "UI-owned touch lifecycle is accepted without gameplay mutation");
  require(capture.events.empty(),
          "pause and lane-cover fingers never reach gameplay authority");
}

void testPresentationTouchIsDeliveredOnceAndLayoutSwitchCancelsCapture() {
  InputCapture input;
  PresentationCapture presentation;
  gameplay::RealtimeTouchPresentationDispatcher dispatcher(
      presentationSink(presentation));
  gameplay::RealtimeTouchInputRouter router(
      72, makeLayout(),
      {.context = &input,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  const PresentationUiHit topmost{
      .kind = PresentationUiControlKind::Slider,
      .layoutRevision = 44,
      .sourceObject = 5,
      .authoredOrdinal = 9,
      .writer = skin::SkinFloatWriterId{2}};
  const PresentationUiHit overlappedLower{
      .kind = PresentationUiControlKind::Slider,
      .layoutRevision = 44,
      .sourceObject = 4,
      .authoredOrdinal = 8,
      .writer = skin::SkinFloatWriterId{1}};
  const gameplay::RealtimeTouchSample down{
      .fingerId = 41,
      .phase = gameplay::RealtimeTouchPhase::Down,
      .normalizedX = 0.31F,
      .normalizedY = 0.50F,
      .steadyTimestampMicros = 300,
      .excludedFromGameplay = true,
      .presentationHit = topmost,
      .presentationUiPoint = UiLogicalPoint{31.0F, 50.0F}};
  const gameplay::RealtimeTouchSample move{
      .fingerId = 41,
      .phase = gameplay::RealtimeTouchPhase::Move,
      .normalizedX = 0.35F,
      .normalizedY = 0.45F,
      .steadyTimestampMicros = 310,
      .excludedFromGameplay = true,
      .presentationHit = overlappedLower,
      .presentationUiPoint = UiLogicalPoint{35.0F, 45.0F}};
  require(router.consume(down) && router.consume(move),
          "captured presentation touch is excluded by gameplay routing");
  require(dispatcher.consume(down, 1'300).consumed &&
              dispatcher.consume(move, 1'310).consumed,
          "main-thread presentation dispatch consumes begin and update");
  require(router.updateLayout(makeLayout(), 320),
          "layout replacement cancels presentation-owned router state");
  require(input.cancelledTouches.size() == 1 &&
              input.cancelledTouches.front().presentationHit == topmost,
          "layout cancellation preserves the originally captured topmost control");
  require(dispatcher.consume(input.cancelledTouches.front(), 1'320).consumed,
          "the synthesized layout cancellation reaches presentation dispatch");
  require(presentation.records.size() == 3 &&
              presentation.records[0].call ==
                  PresentationCapture::Call::Begin &&
              presentation.records[0].event.pointerId == 41 &&
              presentation.records[0].event.uiPoint ==
                  UiLogicalPoint{31.0F, 50.0F} &&
              presentation.records[0].event.hit == topmost &&
              presentation.records[1].call ==
                  PresentationCapture::Call::Update &&
              presentation.records[1].event.hit == topmost &&
              presentation.records[2].call ==
                  PresentationCapture::Call::End &&
              presentation.records[2].event.hit == topmost &&
              presentation.records[2].cancelled,
          "presentation receives begin, update, and cancel with the exact captured topmost hit");
  require(input.events.empty(),
          "captured presentation lifecycle never emits gameplay edges");
}

void testPresentationSessionSwitchCancelsAllCapturesOnce() {
  PresentationCapture presentation;
  gameplay::RealtimeTouchPresentationDispatcher dispatcher(
      presentationSink(presentation));
  const gameplay::RealtimeTouchSample down{
      .fingerId = 42,
      .phase = gameplay::RealtimeTouchPhase::Down,
      .normalizedX = 0.2F,
      .normalizedY = 0.3F,
      .presentationHit = {.kind = PresentationUiControlKind::Slider,
                          .authoredOrdinal = 12,
                          .writer = skin::SkinFloatWriterId{7}},
      .presentationUiPoint = UiLogicalPoint{20.0F, 30.0F}};
  require(dispatcher.consume(down, 2'000).consumed,
          "session fixture begins one presentation capture");
  dispatcher.reconcileMetadataOverflow(2'100);
  dispatcher.reconcileMetadataOverflow(2'200);
  const gameplay::RealtimeTouchSample staleUp{
      .fingerId = 42,
      .phase = gameplay::RealtimeTouchPhase::Up,
      .normalizedX = 0.2F,
      .normalizedY = 0.3F,
      .presentationHit = down.presentationHit};
  require(!dispatcher.consume(staleUp, 2'300).consumed,
          "stale lift after a session switch is inert");
  require(presentation.records.size() == 2 &&
              presentation.records[0].call ==
                  PresentationCapture::Call::Begin &&
              presentation.records[1].call ==
                  PresentationCapture::Call::CancelAll &&
              presentation.records[1].event.eventMicros == 2'100,
          "session switch cancels all active captures exactly once");

  const gameplay::RealtimeTouchSample reusedDown{
      .fingerId = 42,
      .phase = gameplay::RealtimeTouchPhase::Down,
      .presentationHit = {.kind = PresentationUiControlKind::Slider,
                          .layoutRevision = 13,
                          .sourceObject = 8,
                          .authoredOrdinal = 14,
                          .writer = skin::SkinFloatWriterId{9}},
      .presentationUiPoint = UiLogicalPoint{25.0F, 35.0F}};
  require(dispatcher.consume(reusedDown, 2'400).consumed &&
              presentation.records.back().event.hit ==
                  reusedDown.presentationHit,
          "metadata overflow reconciliation permits the pointer ID to begin again");
}

void testUnconsumedPresentationBeginDoesNotCapturePointer() {
  PresentationCapture presentation;
  presentation.consumeTouches = false;
  gameplay::RealtimeTouchPresentationDispatcher dispatcher(
      presentationSink(presentation));
  for (std::int64_t pointer = 0;
       pointer < static_cast<std::int64_t>(
                     gameplay::kRealtimeTouchFingerCapacity);
       ++pointer) {
    const gameplay::RealtimeTouchSample down{
        .fingerId = pointer,
        .phase = gameplay::RealtimeTouchPhase::Down,
        .presentationHit = {
            .kind = PresentationUiControlKind::LaneCover,
            .permitsLegacyBuiltInFallback = true},
        .presentationUiPoint = UiLogicalPoint{10.0F, 20.0F}};
    require(!dispatcher.consume(down, 3'000 + pointer).consumed,
            "unconsumed built-in presentation begin remains router-owned");
  }
  const gameplay::RealtimeTouchSample staleMove{
      .fingerId = 0,
      .phase = gameplay::RealtimeTouchPhase::Move,
      .presentationHit = {.kind = PresentationUiControlKind::LaneCover}};
  require(!dispatcher.consume(staleMove, 3'100).consumed,
          "unconsumed begin receives no later update");
  const gameplay::RealtimeTouchSample staleUp{
      .fingerId = 0,
      .phase = gameplay::RealtimeTouchPhase::Up,
      .presentationHit = {.kind = PresentationUiControlKind::LaneCover}};
  require(!dispatcher.consume(staleUp, 3'101).consumed,
          "unconsumed begin receives no later end");
  dispatcher.cancelAll(3'102);
  require(presentation.records.size() ==
              gameplay::kRealtimeTouchFingerCapacity,
          "unconsumed begins do not participate in session cancellation");

  presentation.consumeTouches = true;
  const gameplay::RealtimeTouchSample acceptedDown{
      .fingerId = 999,
      .phase = gameplay::RealtimeTouchPhase::Down,
      .presentationHit = {.kind = PresentationUiControlKind::Slider},
      .presentationUiPoint = UiLogicalPoint{30.0F, 40.0F}};
  require(dispatcher.consume(acceptedDown, 3'200).consumed,
          "rejected begins release every bounded capture slot for reuse");
  dispatcher.cancelAll(3'300);
  require(presentation.records.size() ==
              gameplay::kRealtimeTouchFingerCapacity + 2 &&
              presentation.records[gameplay::kRealtimeTouchFingerCapacity]
                      .call == PresentationCapture::Call::Begin &&
              presentation.records.back().call ==
                  PresentationCapture::Call::CancelAll,
          "only the later consumed begin participates in session cancellation");
}

void testLayoutReplacementCancelsOldLaneBeforeNewMapping() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      8, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 22,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 90}),
          "layout fixture presses the old lane");
  auto replacement = makeLayout();
  replacement.lanes[0] = 10;
  require(router.updateLayout(replacement, 100),
          "resized layout replaces routing atomically");
  require(capture.events.size() == 2 &&
              capture.events[1].type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events[1].lane == 0,
          "layout replacement releases the old projected lane first");
}

void testFailedLayoutCancellationRetainsOwnershipAndRetriesAtomically() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      81, makeLayout(),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 51,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 1}),
          "failed-layout fixture presses the old lane");
  auto replacement = makeLayout();
  replacement.lanes[0] = 10;
  capture.failedReleaseAttemptsRemaining = 1;
  require(!router.updateLayout(replacement, 2) &&
              capture.events.size() == 1 &&
              capture.cancelledTouches.size() == 1,
          "failed release rejects layout replacement while preserving its cancellation record");
  require(router.updateLayout(replacement, 3) &&
              capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events.back().lane == 0 &&
              capture.cancelledTouches.size() == 1,
          "retry releases the retained old lane without duplicating lifecycle cancellation");
  require(router.consume({.fingerId = 52,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 4}) &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events.back().lane == 10,
          "only the successful retry commits the replacement mapping");
}

void testFailedLifecycleCancellationRetainsLaneUntilRetry() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      82, makeLayout(),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 61,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 10}),
          "failed-cancel fixture presses one lane");
  capture.failedCancelAttemptsRemaining = 1;
  require(!router.setGameplayEnabled(false, 11) &&
              capture.events.size() == 1 &&
              capture.cancelledTouches.empty(),
          "failed lifecycle publication leaves local and worker lane ownership paired");
  require(router.setGameplayEnabled(true, 12) &&
              capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.cancelledTouches.size() == 1,
          "resume retries cancellation before accepting new gameplay touches");
}

void testFailedMoveToPresentationOwnershipKeepsLaneUntilReleaseRetry() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      83, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 71,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 20}),
          "presentation-transition fixture presses a gameplay lane");
  capture.failedReleaseAttemptsRemaining = 1;
  require(!router.consume(
              {.fingerId = 71,
               .phase = gameplay::RealtimeTouchPhase::Move,
               .normalizedX = 0.4F,
               .normalizedY = 0.4F,
               .steadyTimestampMicros = 21,
               .excludedFromGameplay = true,
               .presentationHit = {
                   .kind = PresentationUiControlKind::Slider,
                   .writer = skin::SkinFloatWriterId{4}},
               .presentationUiPoint = UiLogicalPoint{40.0F, 40.0F}}),
          "failed release rejects transfer to presentation ownership");
  require(router.consume({.fingerId = 71,
                          .phase = gameplay::RealtimeTouchPhase::Up,
                          .normalizedX = 0.4F,
                          .normalizedY = 0.4F,
                          .steadyTimestampMicros = 22}) &&
              capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release,
          "later lift retries the retained gameplay release instead of bypassing it as presentation-owned");
}

void testPauseReleasesHeldFingerBeforeDisablingGameplay() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      10, makeLayout(),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 23,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 110}),
          "pause fixture presses a lane");
  require(router.consume({.fingerId = 23,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.35F,
                          .normalizedY = 0.45F,
                          .steadyTimestampMicros = 112}),
          "pause fixture tracks the finger's latest presentation point");
  require(router.setGameplayEnabled(false, 115),
          "closing the touch gate releases every active finger");
  require(capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events.back().steadyTimestampMicros == 115,
          "pause publishes the release before touch gameplay is disabled");
  require(capture.cancelledTouches ==
              std::vector<gameplay::RealtimeTouchSample>{{
                  .fingerId = 23,
                  .phase = gameplay::RealtimeTouchPhase::Cancel,
                  .normalizedX = 0.35F,
                  .normalizedY = 0.45F,
                  .steadyTimestampMicros = 115,
              }},
          "pause closes the recorded touch lifecycle before detaching input");
  require(router.setGameplayEnabled(true, 116),
          "resuming reopens touch gameplay");
  require(router.consume({.fingerId = 23,
                          .phase = gameplay::RealtimeTouchPhase::Up,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 120}),
          "the stale post-resume lift is harmless");
  require(capture.events.size() == 2,
          "a finger released at pause cannot strand or duplicate a lane edge");
}

void testCancelledDragPointerCannotReenterOnMoveAfterResume() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      84, makeLayout(true),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 88,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 1}) &&
              router.setGameplayEnabled(false, 2) &&
              router.setGameplayEnabled(true, 3),
          "forced cancellation releases a drag pointer and resumes routing");
  const std::size_t eventCountAfterResume = capture.events.size();
  require(router.consume({.fingerId = 88,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.69F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 4}) &&
              capture.events.size() == eventCountAfterResume,
          "a still-down cancelled pointer cannot claim the new layout from a stale Move");
  require(router.consume({.fingerId = 88,
                          .phase = gameplay::RealtimeTouchPhase::Up,
                          .normalizedX = 0.69F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 5}) &&
              router.consume({.fingerId = 88,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 6}) &&
              capture.events.size() == eventCountAfterResume + 1 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Press,
          "the physical lift clears the tombstone and a later Down may claim a lane");
}

void testResumeReclaimsDetachedTouchSlots() {
  gameplay::RealtimeTouchLayout layout;
  layout.revision = 85;
  layout.keyMode = 7;
  layout.dragMode = true;
  layout.laneRegions.reserve(gameplay::kRealtimeTouchFingerCapacity + 1U);
  for (std::size_t index = 0;
       index < gameplay::kRealtimeTouchFingerCapacity + 1U; ++index) {
    const float left = static_cast<float>(index) /
                       static_cast<float>(gameplay::kRealtimeTouchFingerCapacity +
                                          1U);
    const float right = static_cast<float>(index + 1U) /
                        static_cast<float>(gameplay::kRealtimeTouchFingerCapacity +
                                           1U);
    layout.laneRegions.push_back(
        {.bottomLeft = {left, 1.0F},
         .bottomRight = {right, 1.0F},
         .topLeft = {left, 0.0F},
         .topRight = {right, 0.0F},
         .lane = static_cast<int>(index),
         .requiresInside = true});
  }
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      85, std::move(layout), {.context = &capture, .emit = &InputCapture::emit});
  for (std::size_t index = 0; index < gameplay::kRealtimeTouchFingerCapacity;
       ++index) {
    const float x = (static_cast<float>(index) + 0.5F) /
                    static_cast<float>(gameplay::kRealtimeTouchFingerCapacity +
                                       1U);
    require(router.consume({.fingerId = static_cast<std::int64_t>(index + 1U),
                            .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = x,
                            .normalizedY = 0.5F,
                            .steadyTimestampMicros =
                                static_cast<std::int64_t>(index * 3U + 1U)}) &&
                router.setGameplayEnabled(
                    false, static_cast<std::int64_t>(index * 3U + 2U)) &&
                router.setGameplayEnabled(
                    true, static_cast<std::int64_t>(index * 3U + 3U)),
            "each detached touch can be cancelled and input reopened");
  }
  const auto firstFreshContact = router.consumeForPublication(
      {.fingerId = 99,
       .phase = gameplay::RealtimeTouchPhase::Down,
       .normalizedX = 0.985F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 200});
  require(firstFreshContact == gameplay::RealtimeTouchRoutingDisposition::Accepted,
          "unobserved lifts while ingress is detached do not exhaust touch slots");
}

void testVirtualSystemControlHasOneTouchOwner() {
  gameplay::RealtimeTouchLayout layout;
  layout.revision = 86;
  layout.keyMode = 7;
  layout.dragMode = true;
  layout.laneRegions = {
      {.bottomLeft = {0.0F, 1.0F},
       .bottomRight = {0.45F, 1.0F},
       .topLeft = {0.0F, 0.0F},
       .topRight = {0.45F, 0.0F},
       .lane = -1,
       .replayControl = replay::LogicalControl{
           .kind = replay::LogicalControlKind::Start, .player = 1, .lane = -1},
       .requiresInside = true},
      {.bottomLeft = {0.55F, 1.0F},
       .bottomRight = {1.0F, 1.0F},
       .topLeft = {0.55F, 0.0F},
       .topRight = {1.0F, 0.0F},
       .lane = -1,
       .replayControl = replay::LogicalControl{
           .kind = replay::LogicalControlKind::Select, .player = 1, .lane = -1},
       .requiresInside = true}};
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      86, std::move(layout), {.context = &capture, .emit = &InputCapture::emit});
  const auto first = router.consumeForPublication(
      {.fingerId = 401,
       .phase = gameplay::RealtimeTouchPhase::Down,
       .normalizedX = 0.2F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 1});
  const auto duplicate = router.consumeForPublication(
      {.fingerId = 402,
       .phase = gameplay::RealtimeTouchPhase::Down,
       .normalizedX = 0.2F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 2});
  require(first == gameplay::RealtimeTouchRoutingDisposition::Accepted &&
              duplicate == gameplay::RealtimeTouchRoutingDisposition::Inert &&
              router.consume({.fingerId = 402,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .normalizedX = 0.2F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 3}) &&
              router.consume({.fingerId = 401,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .normalizedX = 0.2F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 4}) &&
              capture.events.size() == 2 &&
              capture.events.front().type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events.front().replayControl.kind ==
                  replay::LogicalControlKind::Start &&
              capture.events.back().replayControl.kind ==
                  replay::LogicalControlKind::Start,
          "a second Start contact cannot release the first held virtual control");
  using Phase = gameplay::RealtimeTouchPhase;
  capture.events.clear();
  require(router.consume({403, Phase::Down, 0.2F, 0.5F, 5}) &&
              router.consume({403, Phase::Move, 0.5F, 0.5F, 6}) &&
              router.consume({404, Phase::Down, 0.2F, 0.5F, 7}) &&
              router.consume({404, Phase::Up, 0.2F, 0.5F, 8}) &&
              router.consume({403, Phase::Move, 0.2F, 0.5F, 9}) &&
              capture.events.size() == 5 &&
              capture.events.back().type == gameplay::RealtimeGameplayInputType::Press,
          "leaving Start clears its owner so another finger and the returning finger can press");
}

void testCancelledTouchUsesGraceAndContinuationCancelsExpiry() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      12, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 30,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 100'000}) &&
              router.consume({.fingerId = 30,
                              .phase = gameplay::RealtimeTouchPhase::Cancel,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 110'000}),
          "cancelled touch enters its grace period");
  require(capture.events.size() == 1,
          "cancellation does not release the lane immediately");
  require(router.consume({.fingerId = 30,
                          .phase = gameplay::RealtimeTouchPhase::Move,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.49F,
                          .steadyTimestampMicros = 130'000}) &&
              router.consume(
                  {.fingerId = 30,
                   .phase = gameplay::RealtimeTouchPhase::CancelExpired,
                   .steadyTimestampMicros = 160'000}) &&
              router.consume({.fingerId = 30,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.49F,
                              .steadyTimestampMicros = 170'000}),
          "continued touch cancels the pending expiry and later lifts");
  require(capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events.back().steadyTimestampMicros == 170'000,
          "continued touch stays held until its real lift");

  require(router.consume({.fingerId = 31,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 200'000}) &&
              router.consume({.fingerId = 31,
                              .phase = gameplay::RealtimeTouchPhase::Cancel,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 210'000}) &&
              router.consume(
                  {.fingerId = 31,
                   .phase = gameplay::RealtimeTouchPhase::CancelExpired,
                   .steadyTimestampMicros = 259'999}),
          "expiry before the grace deadline is ignored");
  require(capture.events.size() == 3,
          "early cancellation expiry emits no release");
  require(router.consume(
              {.fingerId = 31,
               .phase = gameplay::RealtimeTouchPhase::CancelExpired,
               .steadyTimestampMicros = 260'000}),
          "cancel grace expires at fifty milliseconds");
  require(capture.events.size() == 4 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events.back().steadyTimestampMicros == 260'000,
          "an uncontinued cancelled touch releases at the grace deadline");
}

void testCancelledTouchDownReleasesOldLaneBeforeStartingNewContact() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      85, makeLayout(),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 91,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 1}) &&
              router.consume({.fingerId = 91,
                              .phase = gameplay::RealtimeTouchPhase::Cancel,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 2}) &&
              router.consume({.fingerId = 91,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 0.50F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 3}),
          "a new Down during cancel grace starts a new physical contact");
  require(capture.events.size() == 3 &&
              capture.events[0].type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events[0].lane == 0 &&
              capture.events[1].type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events[1].lane == 0 &&
              capture.events[1].steadyTimestampMicros == 3 &&
              capture.events[2].type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events[2].lane != 0,
          "restart releases the old lane exactly once before pressing the new target");
  require(capture.cancelledTouches.empty(),
          "cancel grace restart does not duplicate forced-cancellation lifecycle metadata");
}

void testCancelledTouchDownRetainsOldLaneWhenRestartReleaseFails() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      86, makeLayout(),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 92,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 1}) &&
              router.consume({.fingerId = 92,
                              .phase = gameplay::RealtimeTouchPhase::Cancel,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 2}),
          "restart-failure fixture holds its initial lane through cancel grace");
  capture.failedReleaseAttemptsRemaining = 1;
  const auto rejected = router.consumeForPublication(
      {.fingerId = 92,
       .phase = gameplay::RealtimeTouchPhase::Down,
       .normalizedX = 0.50F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 3});
  require(rejected == gameplay::RealtimeTouchRoutingDisposition::RetryRequired &&
              !gameplay::realtimeTouchRoutingPublishesAuxiliary(rejected) &&
              gameplay::realtimeTouchRoutingRequiresRecovery(rejected) &&
              capture.events.size() == 1 && capture.attempts.size() == 2 &&
              capture.attempts.back().type ==
                  gameplay::RealtimeGameplayInputType::Release,
          "failed restart release rejects publication and requests fail-closed recovery without replacing old ownership");
  require(router.consume({.fingerId = 92,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.50F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 4}) &&
              capture.events.size() == 3 &&
              capture.events[1].type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events[1].lane == 0 &&
              capture.events[2].type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events[2].lane != 0,
          "the same new Down retries the retained release before beginning its fresh lane");
  require(capture.cancelledTouches.empty(),
          "retrying a grace restart keeps forced-cancellation metadata exact");
}

void testDuplicateDownWithoutCancelDoesNotDuplicatePress() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      87, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});
  const auto first = router.consumeForPublication(
      {.fingerId = 93,
       .phase = gameplay::RealtimeTouchPhase::Down,
       .normalizedX = 0.31F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 1});
  const auto duplicate = router.consumeForPublication(
      {.fingerId = 93,
       .phase = gameplay::RealtimeTouchPhase::Down,
       .normalizedX = 0.50F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 2});
  require(first == gameplay::RealtimeTouchRoutingDisposition::Accepted &&
              gameplay::realtimeTouchRoutingPublishesAuxiliary(first) &&
              duplicate == gameplay::RealtimeTouchRoutingDisposition::Inert &&
              !gameplay::realtimeTouchRoutingPublishesAuxiliary(duplicate) &&
              !gameplay::realtimeTouchRoutingRequiresRecovery(duplicate) &&
              capture.events.size() == 1 &&
              capture.events.front().type ==
                  gameplay::RealtimeGameplayInputType::Press &&
              capture.events.front().lane == 0,
          "duplicate Down without cancellation leaves the original press untouched");
  require(router.consume({.fingerId = 93,
                          .phase = gameplay::RealtimeTouchPhase::Up,
                          .normalizedX = 0.50F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 3}) &&
              capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release &&
              capture.events.back().lane == 0,
          "the eventual lift releases the original contact exactly once");
}

void testRejectedInitialDownSuppressesStaleMoveUntilLift() {
  InputCapture capture;
  capture.failedPressAttemptsRemaining = 1;
  gameplay::RealtimeTouchInputRouter router(
      88, makeLayout(true), {.context = &capture, .emit = &InputCapture::emit});
  const auto rejected = router.consumeForPublication(
      {.fingerId = 94,
       .phase = gameplay::RealtimeTouchPhase::Down,
       .normalizedX = 0.31F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 1});
  const auto staleMove = router.consumeForPublication(
      {.fingerId = 94,
       .phase = gameplay::RealtimeTouchPhase::Move,
       .normalizedX = 0.50F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 2});
  const auto staleCancel = router.consumeForPublication(
      {.fingerId = 94,
       .phase = gameplay::RealtimeTouchPhase::Cancel,
       .normalizedX = 0.50F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 3});
  const auto lift = router.consumeForPublication(
      {.fingerId = 94,
       .phase = gameplay::RealtimeTouchPhase::Up,
       .normalizedX = 0.50F,
       .normalizedY = 0.5F,
       .steadyTimestampMicros = 4});
  require(rejected == gameplay::RealtimeTouchRoutingDisposition::RetryRequired &&
              staleMove == gameplay::RealtimeTouchRoutingDisposition::Inert &&
              staleCancel == gameplay::RealtimeTouchRoutingDisposition::Inert &&
              lift == gameplay::RealtimeTouchRoutingDisposition::Inert &&
              capture.events.empty(),
          "a rejected initial Down suppresses every stale lifecycle sample from gameplay and auxiliary publication");
  require(router.consume({.fingerId = 94,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 5}) &&
              capture.events.size() == 1 &&
              capture.events.front().type ==
                  gameplay::RealtimeGameplayInputType::Press,
          "physical lift clears the rejected-contact tombstone for the next Down");
}

void testContinuedCancelledTouchPublishesAnotherCancellation() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      92, makeLayout(),
      {.context = &capture, .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 98,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F, .normalizedY = 0.5F,
                          .steadyTimestampMicros = 100'000}) &&
              router.consume({.fingerId = 98,
                              .phase = gameplay::RealtimeTouchPhase::Cancel,
                              .normalizedX = 0.31F, .normalizedY = 0.5F,
                              .steadyTimestampMicros = 110'000}) &&
              router.acknowledgePublishedCancellation(98) &&
              router.consume({.fingerId = 98,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.32F, .normalizedY = 0.5F,
                              .steadyTimestampMicros = 120'000}) &&
              router.cancelAll(130'000),
          "a cancelled touch can resume before a later global cancellation");
  require(capture.cancelledTouches.size() == 1 &&
              capture.cancelledTouches.front().fingerId == 98 &&
              capture.cancelledTouches.front().steadyTimestampMicros == 130'000 &&
              capture.events.size() == 2,
          "continued cancellation closes the resumed visual/replay lifecycle exactly once");
}

void testCancellationContinuationRetainsGameplayOwnership() {
  // The main-queue expiry can be delayed; the router remains authoritative
  // even when song time or callback delay exceeds the visual release linger.
  for (const auto moveTime : {140'000LL, 400'000LL}) {
    InputCapture capture;
    gameplay::RealtimeTouchInputRouter router(
        92, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});
    require(router.consume({.fingerId = 98,
                            .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = 0.31F, .normalizedY = 0.5F,
                            .steadyTimestampMicros = 100'000}) &&
                router.consume({.fingerId = 98,
                                .phase = gameplay::RealtimeTouchPhase::Cancel,
                                .normalizedX = 0.31F, .normalizedY = 0.5F,
                                .steadyTimestampMicros = 110'000}) &&
                router.acknowledgePublishedCancellation(98),
            "contact cancellation is published before its continuation");
    const auto resumed = router.consumeForPublication(
        {.fingerId = 98, .phase = gameplay::RealtimeTouchPhase::Move,
         .normalizedX = 0.32F, .normalizedY = 0.5F,
         .steadyTimestampMicros = moveTime});
    require(gameplay::realtimeTouchRoutingPublishesAuxiliary(resumed) &&
                capture.events.size() == 1,
            "accepted continuation publishes without a duplicate gameplay press");
    require(router.consume({.fingerId = 98,
                            .phase = gameplay::RealtimeTouchPhase::Up,
                            .steadyTimestampMicros = moveTime + 10'000}) &&
                capture.events.size() == 2,
            "resumed contact releases its original gameplay press");
  }
}

void testOutsideLaneTouchRemainsCancellable() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      93, makeLayout(true),
      {.context = &capture, .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 99,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.0F, .normalizedY = 0.0F,
                          .steadyTimestampMicros = 100'000}) &&
              router.consume({.fingerId = 99,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = 0.01F, .normalizedY = 0.01F,
                              .steadyTimestampMicros = 110'000}) &&
              router.cancelAll(120'000),
          "an outside-lane contact remains available for lifecycle cancellation");
  require(capture.events.empty() && capture.cancelledTouches.size() == 1 &&
              capture.cancelledTouches.front().fingerId == 99 &&
              capture.cancelledTouches.front().normalizedX == 0.01F,
          "outside-lane visualization gets its terminal without gameplay lane events");
}

void testUnpublishedLiftCanBeClosedByRecovery() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      94, makeLayout(),
      {.context = &capture, .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 100,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F, .normalizedY = 0.5F,
                          .steadyTimestampMicros = 100'000}),
          "publication-failure fixture starts a visible held contact");
  const auto lift = router.consumeForPublication(
      {.fingerId = 100, .phase = gameplay::RealtimeTouchPhase::Up,
       .normalizedX = 0.32F, .normalizedY = 0.51F,
       .steadyTimestampMicros = 110'000});
  // The lane release succeeds, but the caller cannot enqueue its auxiliary Up.
  // No publication acknowledgment arrives before overflow recovery.
  capture.failedCancelAttemptsRemaining = 1;
  require(!router.cancelAll(115'000) && capture.cancelledTouches.empty(),
          "an unpublished lift remains recoverable when its first cancellation also fails");
  require(lift == gameplay::RealtimeTouchRoutingDisposition::Accepted &&
              capture.events.size() == 2 && router.cancelAll(120'000),
          "recovery runs after a routed release loses auxiliary publication");
  require(capture.cancelledTouches.size() == 1 &&
              capture.cancelledTouches.front().fingerId == 100 &&
              capture.events.size() == 2 && router.cancelAll(130'000) &&
              capture.cancelledTouches.size() == 1,
          "recovery closes an unpublished lift once without another gameplay release");
}

void testPublishedLiftsRetireAuxiliaryOwnership() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      96, makeLayout(),
      {.context = &capture, .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  for (int contact = 0; contact < 64; ++contact) {
    // Reusing an ID must not retain a retired contact or exhaust the 32 slots.
    require(router.consume({.fingerId = 102,
                            .phase = gameplay::RealtimeTouchPhase::Down,
                            .normalizedX = 0.31F, .normalizedY = 0.5F,
                            .steadyTimestampMicros = contact * 10}) &&
                router.consumeForPublication(
                    {.fingerId = 102, .phase = gameplay::RealtimeTouchPhase::Up,
                     .normalizedX = 0.31F, .normalizedY = 0.5F,
                     .steadyTimestampMicros = contact * 10 + 1}) ==
                    gameplay::RealtimeTouchRoutingDisposition::Accepted &&
                router.acknowledgePublishedRelease(102),
            "successful publication retires each ordinary lift");
  }
  require(router.cancelAll(1'000) && capture.cancelledTouches.empty() &&
              capture.events.size() == 128,
          "published lifts leave no phantom recovery cancellation or retained slot");
}

void testUnknownMoveCannotPublishAPhantomTouch() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      95, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 101,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F, .normalizedY = 0.5F,
                          .steadyTimestampMicros = 100'000}) &&
              router.consume({.fingerId = 101,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .normalizedX = 0.31F, .normalizedY = 0.5F,
                              .steadyTimestampMicros = 110'000}),
          "phantom-move fixture completes an ordinary contact");
  const auto stale = router.consumeForPublication(
      {.fingerId = 101, .phase = gameplay::RealtimeTouchPhase::Move,
       .normalizedX = 0.32F, .normalizedY = 0.51F,
       .steadyTimestampMicros = 120'000});
  require(stale == gameplay::RealtimeTouchRoutingDisposition::Inert &&
              capture.events.size() == 2,
          "a move without physical ownership cannot resurrect recorded or live touch visuals");
}

void testPublishedNativeCancelIsNotSynthesizedAgain() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      89, makeLayout(),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 95,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 1}) &&
              router.consume({.fingerId = 95,
                              .phase = gameplay::RealtimeTouchPhase::Cancel,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 2}) &&
              router.acknowledgePublishedCancellation(95) &&
              router.cancelAll(3),
          "the router accepts acknowledgment only for a live native cancellation");
  require(capture.cancelledTouches.empty() && capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release,
          "global recovery releases an acknowledged cancellation without publishing a duplicate Cancel");
}

void testUnpublishedNativeCancelIsSynthesizedDuringRecovery() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      90, makeLayout(),
      {.context = &capture,
       .emit = &InputCapture::emit,
       .cancelTouchLifecycle = &InputCapture::cancelTouchLifecycle});
  require(router.consume({.fingerId = 96,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 1}) &&
              router.consume({.fingerId = 96,
                              .phase = gameplay::RealtimeTouchPhase::Cancel,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 2}) &&
              router.cancelAll(3),
          "recovery completes when the native Cancel could not be published");
  require(capture.cancelledTouches.size() == 1 &&
              capture.cancelledTouches.front().fingerId == 96 &&
              capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release,
          "recovery synthesizes exactly one missing cancellation before release");
}

void testFailedCancelExpiryRequestsRecovery() {
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      91, makeLayout(), {.context = &capture, .emit = &InputCapture::emit});
  require(router.consume({.fingerId = 97,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = 0.31F,
                          .normalizedY = 0.5F,
                          .steadyTimestampMicros = 100'000}) &&
              router.consume({.fingerId = 97,
                              .phase = gameplay::RealtimeTouchPhase::Cancel,
                              .normalizedX = 0.31F,
                              .normalizedY = 0.5F,
                              .steadyTimestampMicros = 110'000}),
          "expiry-recovery fixture enters cancellation grace");
  capture.failedReleaseAttemptsRemaining = 1;
  const auto expiry = router.consumeForPublication(
      {.fingerId = 97,
       .phase = gameplay::RealtimeTouchPhase::CancelExpired,
       .steadyTimestampMicros = 160'000});
  require(expiry == gameplay::RealtimeTouchRoutingDisposition::RetryRequired &&
              gameplay::realtimeTouchRoutingRequiresRecovery(expiry) &&
              router.cancelAll(160'001) && capture.events.size() == 2 &&
              capture.events.back().type ==
                  gameplay::RealtimeGameplayInputType::Release,
          "a failed grace-expiry release remains owned and succeeds through fail-closed recovery");
}

void testScratchlessVirtualControllerKeepsPlatter() {
  input::VirtualControllerConfig config;
  config.enabled = true;
  const gameplay::VirtualControllerCanvas canvas{0, 0, 1000, 600};
  for (int mode : {4, 5, 6, 7, 8}) {
    const auto layout = gameplay::makeVirtualControllerLayout(config, mode, canvas);
    require(layout.valid() && layout.elements.size() == static_cast<std::size_t>(mode + 3),
            "scratchless controller keeps its platter for Start/Select commands");
    const auto regions = gameplay::makeVirtualControllerTouchRegions(
        layout, {.renderWidth = 1000, .renderHeight = 600,
                 .uiScaleX = 1.0F, .uiScaleY = 1.0F,
                 .uiWidth = 1000, .uiHeight = 600});
    require(std::ranges::any_of(regions, [](const auto &region) { return region.scratch; }),
            "scratchless controller retains a touchable scratch region");
  }
  require(gameplay::makeVirtualControllerLayout(config, 14, canvas).elements.size() == 10,
          "double-play virtual scratch also remains available");
}

void testScratchlessVirtualControllerOptionalPlatter() {
  for (const int mode : {4, -5, 6, -7, 8}) {
    for (const auto player : {input::VirtualControllerPlayer::Player1,
                              input::VirtualControllerPlayer::Player2}) {
      auto config = input::VirtualControllerConfig::forKeyMode(mode);
      config.enabled = true;
      config.player = player;
      const auto layout = gameplay::makeVirtualControllerLayout(config, mode, {0, 0, 1000, 600});
      require(layout.valid() && layout.elements.size() == static_cast<std::size_t>(std::abs(mode) + 2) &&
                  std::ranges::none_of(layout.elements, [](const auto &element) { return element.scratch; }),
              "scratchless defaults retain keys and Start/Select without a platter");
      const auto regions = gameplay::makeVirtualControllerTouchRegions(layout,
          {.renderWidth = 1000, .renderHeight = 600, .uiScaleX = 1, .uiScaleY = 1,
           .uiWidth = 1000, .uiHeight = 600});
      require(regions.size() == layout.elements.size() &&
                  std::ranges::none_of(regions, [](const auto &region) { return region.scratch; }),
              "hidden platter leaves no active scratch touch region");
      std::vector<gameplay::VirtualControllerRect> keys;
      for (const auto &element : layout.elements) {
        if (element.control == gameplay::VirtualControllerControl::Key) keys.push_back(element.bounds);
      }
      for (std::size_t index = 1; index < keys.size(); ++index) {
        if (mode > 0) {
          require(keys[index].y == keys.front().y &&
                      keys[index].x >= keys[index - 1].x + keys[index - 1].width,
                  "even defaults form a straight, non-overlapping row");
        } else {
          require(index % 2 == 0 ? keys[index].y == keys.front().y
                                : keys[index].y < keys.front().y,
                  "odd scratchless keys retain their zig-zag layout");
        }
      }
      config.scratchEnabled = true;
      const auto withScratch = gameplay::makeVirtualControllerLayout(config, mode, {0, 0, 1000, 600});
      require(withScratch.elements.size() == layout.elements.size() + 1 &&
                  std::ranges::any_of(withScratch.elements, [](const auto &element) { return element.scratch; }),
              "scratchless platter can be enabled independently for either side");
    }
  }
}

void testEvenKeyVirtualScratchUsesCommandsAndPreservesKeyLanes() {
  for (const int mode : {4, 6, 8}) {
    for (const auto scratchMode : {input::VirtualControllerScratchMode::Flick,
                                   input::VirtualControllerScratchMode::Spin}) {
      input::VirtualControllerConfig config;
      config.enabled = true;
      config.scratchMode = scratchMode;
      const auto controller = gameplay::makeVirtualControllerLayout(config, mode, {0, 0, 1000, 600});
      std::vector<int> keys;
      std::vector<float> keyRows;
      const gameplay::VirtualControllerElement *scratch = nullptr;
      for (const auto &element : controller.elements) {
        if (element.control == gameplay::VirtualControllerControl::Key) {
          keys.push_back(element.lane);
          keyRows.push_back(element.bounds.y);
        }
        if (element.scratch) scratch = &element;
      }
      const std::vector<int> expected = mode == 4 ? std::vector<int>{0, 1, 3, 4}
          : mode == 6 ? std::vector<int>{0, 1, 2, 4, 5, 6}
                      : std::vector<int>{7, 0, 1, 2, 3, 4, 5, 6};
      require(keys == expected && scratch != nullptr && scratch->lane == -1,
              "4K/6K/8K virtual keys retain canonical lanes beside a command-only platter");
      for (const float row : keyRows) {
        require(row == keyRows.front(), "even-key controller uses a straight row");
      }
      gameplay::RealtimeTouchLayout layout;
      layout.keyMode = mode;
      layout.laneRegions = gameplay::makeVirtualControllerTouchRegions(controller,
          {.renderWidth = 1000, .renderHeight = 600, .uiScaleX = 1, .uiScaleY = 1,
           .uiWidth = 1000, .uiHeight = 600});
      InputCapture capture;
      gameplay::RealtimeTouchInputRouter router(7, std::move(layout),
          {.context = &capture, .emit = &InputCapture::emit,
           .emitAnalogScratchTicks = &InputCapture::emitAnalogScratchTicks});
      const float x = (scratch->bounds.centerX() + scratch->bounds.width * 0.4F) / 1000;
      const float y = scratch->bounds.centerY() / 600;
      require(!router.commandScratchPressed(), "idle command platter is not highlighted");
      require(router.consume({.fingerId = 400, .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = x, .normalizedY = y, .steadyTimestampMicros = 100'000}) &&
              router.consume({.fingerId = 400, .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = x, .normalizedY = y + .04F, .steadyTimestampMicros = 110'000}),
              "command-only platter accepts a flick or rotation");
      require(capture.events.size() == 1 && capture.events[0].lane == -1 &&
                  capture.events[0].hasReplayControl &&
                  capture.events[0].replayControl.kind == replay::LogicalControlKind::ScratchClockwise,
              "flick and spin emit scratch commands without borrowing an 8K key lane");
      require(router.commandScratchPressed(), "held command platter supplies pressed feedback");
      if (scratchMode == input::VirtualControllerScratchMode::Spin) {
        require(!capture.analogScratchTicks.empty() && capture.analogScratchTicks[0].ticks > 0,
                "command-only spin also emits analog adjustment ticks");
      }
      require(router.cancelAll(120'000) && capture.events.size() == 2 &&
                  capture.events[1].type == gameplay::RealtimeGameplayInputType::Release &&
                  capture.events[1].replayControl == capture.events[0].replayControl,
              "command-only scratch cancellation releases the same direction");
      require(!router.commandScratchPressed(), "cancellation clears command platter feedback");
      require(router.consume({.fingerId = 401, .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = x, .normalizedY = y, .steadyTimestampMicros = 200'000}) &&
              router.consume({.fingerId = 401, .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = x, .normalizedY = y + .04F, .steadyTimestampMicros = 210'000}) &&
              router.commandScratchPressed(), "command platter feedback can be held again");
      if (scratchMode == input::VirtualControllerScratchMode::Spin) {
        require(router.advanceSpinScratch(360'000) && !router.commandScratchPressed(),
                "spin grace expiry clears command platter feedback with the finger still down");
      }
      router.reset();
      require(!router.commandScratchPressed(), "router reset clears command platter feedback");
    }
  }
}

void testVirtualControllerLayoutRoutesKeysAndSystemControls() {
  input::VirtualControllerConfig config;
  config.enabled = true;
  config.centerX = 0.5F;
  config.centerY = 0.70F;
  config.buttonSize = 0.10F;
  config.keySpacingX = -0.35F;
  config.keySpacingY = 0.20F;
  config.scratchKeyplateSpacing = -0.25F;
  const gameplay::VirtualControllerCanvas canvas{
      .x = 0.0F, .y = 0.0F, .width = 1000.0F, .height = 600.0F};
  const auto controller =
      gameplay::makeVirtualControllerLayout(config, 7, canvas);
  require(controller.valid() && controller.elements.size() == 10,
          "the 7-key virtual controller has scratch, seven keys, Start, and Select");

  const auto findElement = [&](gameplay::VirtualControllerControl control,
                               int keyPosition = -1)
      -> const gameplay::VirtualControllerElement * {
    for (const auto &element : controller.elements) {
      if (element.control == control && element.keyPosition == keyPosition) {
        return &element;
      }
    }
    return nullptr;
  };
  const auto *scratch =
      findElement(gameplay::VirtualControllerControl::Scratch);
  const auto *keyOne = findElement(gameplay::VirtualControllerControl::Key, 0);
  const auto *keyTwo = findElement(gameplay::VirtualControllerControl::Key, 1);
  const auto *keyThree = findElement(gameplay::VirtualControllerControl::Key, 2);
  const auto *start = findElement(gameplay::VirtualControllerControl::Start);
  const auto *select = findElement(gameplay::VirtualControllerControl::Select);
  require(scratch != nullptr && scratch->scratch && scratch->lane == 7 &&
              !scratch->spinScratch &&
              keyOne != nullptr && keyOne->lane == 0 && keyTwo != nullptr &&
              keyTwo->lane == 1 && keyTwo->bounds.y < keyOne->bounds.y &&
              keyThree != nullptr && keyThree->lane == 2 &&
              start != nullptr &&
              start->replayControl == replay::LogicalControl{
                                          .kind = replay::LogicalControlKind::Start,
                                          .player = 1,
                                          .lane = -1} &&
              select != nullptr &&
              select->replayControl == replay::LogicalControl{
                                           .kind = replay::LogicalControlKind::Select,
                                           .player = 1,
                                           .lane = -1},
          "virtual controls preserve canonical lanes and the alternating key rows");
  auto spinConfig = config;
  spinConfig.scratchMode = input::VirtualControllerScratchMode::Spin;
  const auto spinController =
      gameplay::makeVirtualControllerLayout(spinConfig, 7, canvas);
  require(!spinController.elements.empty() &&
              std::ranges::any_of(
                  spinController.elements,
                  [](const gameplay::VirtualControllerElement &element) {
                    return element.control ==
                               gameplay::VirtualControllerControl::Scratch &&
                           element.spinScratch;
                  }),
          "Spin Mode opts in only the virtual scratch circle while Flick Mode remains legacy-compatible");
  const auto near = [](float left, float right) {
    return std::abs(left - right) < 0.01F;
  };
  require(near(start->bounds.width, start->bounds.height) &&
              near(select->bounds.width, select->bounds.height) &&
              near(keyOne->bounds.height, keyOne->bounds.width * 2.0F) &&
              near(keyTwo->bounds.x - keyOne->bounds.x,
                   keyOne->bounds.width * (1.0F + config.keySpacingX)) &&
              near(keyOne->bounds.y - keyTwo->bounds.y,
                   keyOne->bounds.height * (1.0F + config.keySpacingY)) &&
              near(keyOne->bounds.x - (scratch->bounds.x + scratch->bounds.width),
                   keyOne->bounds.width * config.scratchKeyplateSpacing),
          "virtual-controller geometry preserves square system buttons, 1:2 keys, and independent signed spacing");

  auto playerTwoConfig = config;
  playerTwoConfig.player = input::VirtualControllerPlayer::Player2;
  const auto playerTwoController =
      gameplay::makeVirtualControllerLayout(playerTwoConfig, 14, canvas);
  const auto findPlayerTwoElement =
      [&](gameplay::VirtualControllerControl control,
          int keyPosition = -1) -> const gameplay::VirtualControllerElement * {
    for (const auto &element : playerTwoController.elements) {
      if (element.control == control && element.keyPosition == keyPosition) {
        return &element;
      }
    }
    return nullptr;
  };
  const auto *playerTwoScratch =
      findPlayerTwoElement(gameplay::VirtualControllerControl::Scratch);
  const auto *playerTwoKeyOne =
      findPlayerTwoElement(gameplay::VirtualControllerControl::Key, 0);
  const auto *playerTwoKeySeven =
      findPlayerTwoElement(gameplay::VirtualControllerControl::Key, 6);
  const auto *playerTwoStart =
      findPlayerTwoElement(gameplay::VirtualControllerControl::Start);
  const auto *playerTwoSelect =
      findPlayerTwoElement(gameplay::VirtualControllerControl::Select);
  require(
      playerTwoController.valid() && playerTwoScratch != nullptr &&
          playerTwoKeyOne != nullptr && playerTwoKeySeven != nullptr &&
          playerTwoStart != nullptr && playerTwoSelect != nullptr &&
          playerTwoScratch->lane == 15 && playerTwoKeyOne->lane == 8 &&
          playerTwoKeySeven->lane == 14 &&
          playerTwoKeyOne->bounds.x < playerTwoKeySeven->bounds.x &&
          playerTwoScratch->bounds.x > playerTwoKeyOne->bounds.x &&
          playerTwoStart->bounds.x < playerTwoSelect->bounds.x &&
          playerTwoStart->replayControl ==
              replay::LogicalControl{.kind = replay::LogicalControlKind::Start,
                                     .player = 2,
                                     .lane = -1},
      "the 2P controller keeps key and system ordering while moving only the scratch right");

  const gameplay::RealtimeTouchUiTransform transform{
      .renderWidth = 1000,
      .renderHeight = 600,
      .uiScaleX = 1.0F,
      .uiScaleY = 1.0F,
      .uiWidth = 1000,
      .uiHeight = 600,
  };
  gameplay::RealtimeTouchHitSnapshot circularHitSnapshot{
      .uiTransform = transform,
      .regionsTopmostFirst = {
          {.hit = {.kind = PresentationUiControlKind::VirtualController},
           .boundary = {{{470.0F, 270.0F},
                         {530.0F, 270.0F},
                         {530.0F, 330.0F},
                         {470.0F, 330.0F}}},
           .circle = PresentationUiCircle{
               .center = {.x = 500.0F, .y = 300.0F}, .radius = 30.0F}}}};
  require(circularHitSnapshot.hitTest(0.5F, 0.5F).kind ==
                  PresentationUiControlKind::VirtualController &&
              circularHitSnapshot.hitTest(0.529F, 0.529F).kind ==
                  PresentationUiControlKind::None,
          "the scratch overlay uses its circular geometry instead of a bounding box");
  gameplay::RealtimeTouchLayout touchLayout;
  touchLayout.revision = 1;
  touchLayout.keyMode = 7;
  touchLayout.laneRegions =
      gameplay::makeVirtualControllerTouchRegions(controller, transform);
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      92, std::move(touchLayout), {.context = &capture, .emit = &InputCapture::emit});
  const auto center = [&](const gameplay::VirtualControllerElement &element) {
    return std::pair{(element.bounds.x + element.bounds.width * 0.5F) /
                         canvas.width,
                     (element.bounds.y + element.bounds.height * 0.5F) /
                         canvas.height};
  };
  const auto [keyX, keyY] = center(*keyOne);
  const auto [startX, startY] = center(*start);
  require(router.consume({.fingerId = 201,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = keyX,
                          .normalizedY = keyY,
                          .steadyTimestampMicros = 10}) &&
              router.consume({.fingerId = 201,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .normalizedX = keyX,
                              .normalizedY = keyY,
                              .steadyTimestampMicros = 11}) &&
              router.consume({.fingerId = 202,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = startX,
                              .normalizedY = startY,
                              .steadyTimestampMicros = 12}) &&
              router.consume({.fingerId = 202,
                              .phase = gameplay::RealtimeTouchPhase::Up,
                              .normalizedX = startX,
                              .normalizedY = startY,
                              .steadyTimestampMicros = 13}),
          "virtual control contacts are routable through the real-time router");
  require(capture.events.size() == 4 && capture.events[0].lane == 0 &&
              capture.events[1].lane == 0 && capture.events[2].lane == -1 &&
              capture.events[3].lane == -1 &&
              capture.events[2].replayControl.kind ==
                  replay::LogicalControlKind::Start &&
              capture.events[3].replayControl.kind ==
                  replay::LogicalControlKind::Start,
          "virtual keys and Start emit their canonical replay edges");

  gameplay::RealtimeTouchLayout dragLayout;
  dragLayout.revision = 2;
  dragLayout.keyMode = 7;
  dragLayout.dragMode = true;
  dragLayout.laneRegions =
      gameplay::makeVirtualControllerTouchRegions(controller, transform);
  InputCapture dragCapture;
  gameplay::RealtimeTouchInputRouter dragRouter(
      93, std::move(dragLayout),
      {.context = &dragCapture, .emit = &InputCapture::emit});
  const auto [selectX, selectY] = center(*select);
  require(dragRouter.consume({.fingerId = 203,
                              .phase = gameplay::RealtimeTouchPhase::Down,
                              .normalizedX = startX,
                              .normalizedY = startY,
                              .steadyTimestampMicros = 20}) &&
              dragRouter.consume({.fingerId = 203,
                                  .phase = gameplay::RealtimeTouchPhase::Move,
                                  .normalizedX = selectX,
                                  .normalizedY = selectY,
                                  .steadyTimestampMicros = 21}) &&
              dragRouter.consume({.fingerId = 203,
                                  .phase = gameplay::RealtimeTouchPhase::Up,
                                  .normalizedX = selectX,
                                  .normalizedY = selectY,
                                  .steadyTimestampMicros = 22}) &&
              dragCapture.events.size() == 4 &&
              dragCapture.events[0].replayControl.kind ==
                  replay::LogicalControlKind::Start &&
              dragCapture.events[1].replayControl.kind ==
                  replay::LogicalControlKind::Start &&
              dragCapture.events[2].replayControl.kind ==
                  replay::LogicalControlKind::Select &&
              dragCapture.events[3].replayControl.kind ==
                  replay::LogicalControlKind::Select,
          "drag mode changes between Start and Select instead of conflating their shared lane sentinel");
}

void testVirtualControllerCustomization() {
  using Control = gameplay::VirtualControllerControl;
  input::VirtualControllerConfig config;
  config.enabled = true;
  config.centerY = 0.5F;
  const gameplay::VirtualControllerCanvas canvas{0, 0, 1000, 600};
  const auto find = [](const auto &layout, int index) -> const gameplay::VirtualControllerElement & {
    for (const auto &element : layout.elements) {
      if (element.configIndex() == index) return element;
    }
    std::abort();
  };
  const auto base = gameplay::makeVirtualControllerLayout(config, 7, canvas);
  config.plateRotationDegrees = 90;
  config.controls[0].rotationDegrees = -45;
  const auto rotated = gameplay::makeVirtualControllerLayout(config, 7, canvas);
  const auto &one = find(rotated, 0);
  const auto &two = find(rotated, 1);
  requireNear(one.rotationDegrees, 45, "key angle composes with plate angle");
  requireNear(two.bounds.centerY() - one.bounds.centerY(),
              find(base, 1).bounds.centerX() - find(base, 0).bounds.centerX(),
              "plate rotates key centers together");
  const auto regions = gameplay::makeVirtualControllerTouchRegions(rotated,
      {.renderWidth = 1000, .renderHeight = 600, .uiScaleX = 1, .uiScaleY = 1});
  const auto region = std::ranges::find_if(regions, [&](const auto &r) { return r.lane == one.lane; });
  require(region != regions.end() && region->topRight.y > region->topLeft.y,
          "touch target follows the rotated top edge");
  config.plateRotationDegrees = config.controls[0].rotationDegrees = 0;
  config.startEnabled = false;
  auto layout = gameplay::makeVirtualControllerLayout(config, 7, canvas);
  require(layout.elements.size() == base.elements.size() - 1 &&
              std::ranges::none_of(layout.elements, [](const auto &e) { return e.control == Control::Start; }),
          "Start can be hidden independently of Select");
  config.selectEnabled = false;
  config.controls[0] = {.sizeScale = 1.5F, .offsetX = -0.5F, .offsetY = 0.25F};
  config.controls[input::VirtualControllerConfig::kScratchControl].sizeScale = 0.75F;
  layout = gameplay::makeVirtualControllerLayout(config, 7, canvas);
  require(layout.elements.size() == base.elements.size() - 2,
          "hidden system controls have no layout or touch targets");
  requireNear(find(layout, 0).bounds.width, find(base, 0).bounds.width * 1.5F,
              "key scale changes the individual key width");
  requireNear(find(layout, 0).bounds.centerX(), find(base, 0).bounds.centerX() - base.unit * 0.5F,
              "individual X offset uses the base button width");
  requireNear(find(layout, 0).bounds.centerY(), find(base, 0).bounds.centerY() + base.unit * 0.25F,
              "individual Y offset uses the base button width");
  requireNear(find(layout, 1).bounds.centerX(), find(base, 1).bounds.centerX(),
              "moving a key does not recenter its neighbors");
  requireNear(find(layout, 8).bounds.width, find(base, 8).bounds.width * 0.75F,
              "scratch has its own proportional size");
  config.controls[0].offsetX = 10;
  config.controls[0].offsetY = -10;
  layout = gameplay::makeVirtualControllerLayout(config, 7, canvas);
  require(find(layout, 0).bounds.x >= 0 && find(layout, 0).bounds.y >= 0 &&
              find(layout, 0).bounds.x + find(layout, 0).bounds.width <= canvas.width,
          "custom controls remain on the canvas at extreme offsets");

  gameplay::RealtimeTouchUiTransform transform{.renderWidth = 1000, .renderHeight = 600,
                                              .uiScaleX = 1, .uiScaleY = 1};
  config.touchCompensation = 0;
  const auto exact = gameplay::makeVirtualControllerLayout(config, 7, canvas);
  const auto exactRegions = gameplay::makeVirtualControllerTouchRegions(exact, transform);
  config.touchCompensation = 1;
  const auto expanded = gameplay::makeVirtualControllerLayout(config, 7, canvas);
  const auto expandedRegions = gameplay::makeVirtualControllerTouchRegions(expanded, transform);
  requireNear(exactRegions.front().circle->radiusX, find(exact, 8).bounds.width / 2000,
              "zero compensation matches the visible scratch circle");
  requireNear(expandedRegions.front().circle->radiusX, exactRegions.front().circle->radiusX * 2,
              "compensation expands the scratch hit target");
  requireNear(expandedRegions[1].bottomRight.x - expandedRegions[1].bottomLeft.x,
              (exactRegions[1].bottomRight.x - exactRegions[1].bottomLeft.x) * 2,
              "compensation expands a rectangular key without changing its drawing");
  gameplay::VirtualControllerLayoutCache cache;
  (void)cache.get(config, 7, canvas);
  config.controls[1].offsetX = 0.5F;
  const auto &cached = cache.get(config, 7, canvas);
  requireNear(find(cached, 1).bounds.centerX(), find(base, 1).bounds.centerX() + base.unit * 0.5F,
              "individual customization invalidates the layout cache");
}

void testVirtualControllerTouchScratch() {
  for (const int mode : {4, 6, 7, 8, 14, -7}) {
    for (const bool dragMode : {false, true}) {
      auto config = input::VirtualControllerConfig::forKeyMode(mode);
      config.enabled = config.scratchEnabled = true;
      config.player = input::VirtualControllerPlayer::Player2;
      config.scratchMode = input::VirtualControllerScratchMode::Touch;
      const auto controller = gameplay::makeVirtualControllerLayout(config, mode, {0, 0, 1000, 600});
      gameplay::RealtimeTouchLayout layout;
      // Binding scopes use signed modes; gameplay/replay uses the canonical chart mode.
      layout.keyMode = std::abs(mode);
      layout.dragMode = dragMode;
      layout.laneRegions = gameplay::makeVirtualControllerTouchRegions(controller,
          {.renderWidth = 1000, .renderHeight = 600, .uiScaleX = 1, .uiScaleY = 1});
      const auto scratch = std::ranges::find_if(layout.laneRegions, [](const auto &r) { return r.scratch; });
      require(scratch != layout.laneRegions.end() && scratch->touchScratch,
              "Touch scratch keeps the scratch role and opts into press-and-hold");
      const auto center = scratch->circle->center;
      InputCapture capture;
      gameplay::RealtimeTouchInputRouter router(98, layout,
          {.context = &capture, .emit = &InputCapture::emit});
      require(router.consume({.fingerId = 300, .phase = gameplay::RealtimeTouchPhase::Down,
                  .normalizedX = center.x, .normalizedY = center.y, .steadyTimestampMicros = 100}) &&
                  capture.events.size() == 1 && capture.events[0].type == gameplay::RealtimeGameplayInputType::Press,
              "Touch scratch presses on contact without a swipe");
      require(router.consume({.fingerId = 300, .phase = gameplay::RealtimeTouchPhase::Move,
                  .normalizedX = center.x, .normalizedY = center.y + 0.01F, .steadyTimestampMicros = 200}) &&
                  router.advanceSpinScratch(500000) && capture.events.size() == 1,
              "Touch scratch stays held through movement and spin release timeout");
      require(capture.events[0].hasReplayControl &&
                  replay::isDirectionalScratchControl(capture.events[0].replayControl.kind) &&
                  capture.events[0].replayControl.player == (mode == 14 ? 2 : 1),
              "Touch scratch emits the correct deck's scratch replay control, including command-only modes");
      require(router.consume({.fingerId = 300, .phase = gameplay::RealtimeTouchPhase::Up,
                  .normalizedX = center.x, .normalizedY = center.y, .steadyTimestampMicros = 600000}) &&
                  capture.events.size() == 2 && capture.events[1].type == gameplay::RealtimeGameplayInputType::Release,
              "Touch scratch releases on finger lift");
    }
  }
}

void testVirtualControllerLayoutCache() {
  gameplay::VirtualControllerLayoutCache cache;
  input::VirtualControllerConfig config;
  config.enabled = true;
  gameplay::VirtualControllerCanvas canvas{0, 0, 1000, 600};
  const auto &first = cache.get(config, 7, canvas);
  require(first.valid(), "cached controller has usable geometry");
  const auto *elements = first.elements.data();
  std::size_t allocations = 0;
  bool reused = true;
  {
    test_support::AllocationSizeObserver observer;
    for (int frame = 0; frame < 4; ++frame) {
      reused = reused && cache.get(config, 7, canvas).elements.data() == elements;
    }
    allocations = observer.count();
  }
  require(allocations == 0 && reused,
          "unchanged controller layout reuses geometry without allocation");
  const auto matchesFresh = [&](int mode) {
    const auto fresh = gameplay::makeVirtualControllerLayout(config, mode, canvas);
    const auto &cached = cache.get(config, mode, canvas);
    require(fresh.valid() == cached.valid() &&
                fresh.elements.size() == cached.elements.size(),
            "cache invalidation preserves controller availability and elements");
    for (std::size_t i = 0; i < fresh.elements.size(); ++i) {
      const auto &a = fresh.elements[i];
      const auto &b = cached.elements[i];
      require(a.lane == b.lane && a.control == b.control &&
                  a.shape == b.shape && a.spinScratch == b.spinScratch &&
                  a.replayControl == b.replayControl &&
                  a.bounds.x == b.bounds.x && a.bounds.y == b.bounds.y &&
                  a.bounds.width == b.bounds.width && a.bounds.height == b.bounds.height,
              "cached control geometry and routing match a fresh layout");
    }
  };
  canvas = {20, 30, 600, 1000};
  matchesFresh(7);
  config.player = input::VirtualControllerPlayer::Player2;
  config.scratchMode = input::VirtualControllerScratchMode::Spin;
  config.centerX = 0.3F;
  matchesFresh(14);
  config.enabled = false;
  matchesFresh(14);
  config.enabled = true;
  matchesFresh(5);
  canvas.width = 0;
  matchesFresh(5);
}

void testVirtualControllerAvailabilityMatchesTouchRouterPlatform() {
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  require(gameplay::virtualControllerTouchInputSupported(),
          "the virtual controller is available where the realtime touch router is installed");
#else
  require(!gameplay::virtualControllerTouchInputSupported(),
          "the virtual controller is unavailable where no realtime touch router is installed");
#endif
}

void testVirtualControllerFlickOnePlayerUpwardIsCounterClockwise() {
  input::VirtualControllerConfig config;
  config.enabled = true;
  const gameplay::VirtualControllerCanvas canvas{
      .x = 0.0F, .y = 0.0F, .width = 1000.0F, .height = 600.0F};
  const auto controller =
      gameplay::makeVirtualControllerLayout(config, 7, canvas);
  const auto scratch = std::ranges::find_if(
      controller.elements,
      [](const gameplay::VirtualControllerElement &element) {
        return element.control == gameplay::VirtualControllerControl::Scratch;
      });
  require(scratch != controller.elements.end(),
          "the virtual controller exposes its scratch circle");

  gameplay::RealtimeTouchLayout layout;
  layout.revision = 1;
  layout.keyMode = 7;
  layout.dragMode = true;
  layout.touchConfig = {.tapToScratch = true, .sideTapMode = input::SideTapMode::Ignore};
  layout.laneRegions = gameplay::makeVirtualControllerTouchRegions(
      controller, {.renderWidth = 1000,
                   .renderHeight = 600,
                   .uiScaleX = 1.0F,
                   .uiScaleY = 1.0F,
                   .uiWidth = 1000,
                   .uiHeight = 600});
  InputCapture capture;
  gameplay::RealtimeTouchInputRouter router(
      94, std::move(layout),
      {.context = &capture, .emit = &InputCapture::emit});
  const float centerX =
      (scratch->bounds.x + scratch->bounds.width * 0.5F) / canvas.width;
  const float centerY =
      (scratch->bounds.y + scratch->bounds.height * 0.5F) / canvas.height;
  require(router.consume({.fingerId = 301,
                          .phase = gameplay::RealtimeTouchPhase::Down,
                          .normalizedX = centerX,
                          .normalizedY = centerY,
                          .steadyTimestampMicros = 10}) &&
              router.consume({.fingerId = 301,
                              .phase = gameplay::RealtimeTouchPhase::Move,
                              .normalizedX = centerX,
                              .normalizedY = centerY - 0.04F,
                              .steadyTimestampMicros = 11}) &&
              capture.events.size() == 1 &&
              capture.events.front().replayControl.kind ==
                  replay::LogicalControlKind::ScratchCounterClockwise,
          "on the left 1P platter, an upward flick is counter-clockwise");
  require(router.consume({301, gameplay::RealtimeTouchPhase::Move, centerX, centerY - 0.05F, 12}) &&
              router.consume({301, gameplay::RealtimeTouchPhase::Up, centerX, centerY - 0.05F, 13}) &&
              capture.events.size() == 2 && capture.events.back().steadyTimestampMicros == 13,
          "a continued counter-clockwise drag releases only on lift");
}

} // namespace

int main() {
  testPracticeMenuTouchBeforePlayback();
  testUnpublishedLiftCanBeClosedByRecovery();
  testContinuedCancelledTouchPublishesAnotherCancellation();
  testCancellationContinuationRetainsGameplayOwnership();
  testOutsideLaneTouchRemainsCancellable();
  testUnknownMoveCannotPublishAPhantomTouch();
  testPublishedLiftsRetireAuxiliaryOwnership();
  testPresentationFrameContractCarriesExactSerialOnFailure();
  testTouchPresentationUsesUiNormalizedCoordinates();
  testLegacyBuiltInTouchFallbackRequiresExplicitOwnership();
  testImmutableHitSnapshotPublishesValueOwnedTopmostGeometry();
  testRawHitCaptureFreezesDownIdentityAndResetPermitsReuse();
  testRawMetadataFreezesNoHitPresentationPoint();
  testPresentationDispatchUsesTheRawSnapshotUiPoint();
  testStableTouchLayoutRevisionParticipatesInSwitchDetection();
  testThirdNativeOverlayIsHitTestedAndExcludedFromGameplay();
  testKeyboardWheelsKeepLaneReplayControls();
  testChartLaneMappingCoversEveryReplayKeyMode();
  testDirectTouchEmitsTimestampedLaneEdges();
  testScratchlessTouchPreservesBmsChannelReplayMapping();
  testTouchLayoutDoesNotClampChartsAboveSixtyFourLanes();
  testAuthoredLaneRegionsPreservePerspectiveWidthsAndGaps();
  testAuthoredLaneRegionsUseFirstMatchForEdgesAndOverlaps();
  testAuthoredScratchRegionsFollowTheirOwnPlacement();
  testAuthoredLayoutReplacementCancelsTheOldRegion();
  testLegacyLayoutAdapterKeepsItsRightSharedEdgeOwner();
  testLegacyLayoutAdapterStillClampsOutsideTheTrapezoid();
  testDragModeChangesLaneWithoutWaitingForAFrame();
  testDragThroughOccupiedLaneKeepsOtherTouches();
  testSpinScratchUsesPlatterCoordinatesInDragMode();
  testTapScratchAndSideTapPolicies();
  testTapScratchOwnershipAndDoublePlaySides();
  testDragBetweenTapScratchAndVirtualPlatter();
  testScratchFlickEmitsAtomicBackspinAndPressPair();
  testScratchLongNoteIgnoresSmallDirectionJitter();
  testSpinScratchWaitsForAnAngularStepBeforePressing();
  testSpinScratchDefersAngularTrackingUntilFingerLeavesCenterDeadZone();
  testSpinScratchPublishesOnlyCompletedAngularTicksForControls();
  testSpinScratchRefreshesAndExpiresItsHeldDirection();
  testNormalModeMapsTouchesBelowProjectedPlayfield();
  testUiExcludedFingerNeverEmitsGameplayEdges();
  testPresentationTouchIsDeliveredOnceAndLayoutSwitchCancelsCapture();
  testPresentationSessionSwitchCancelsAllCapturesOnce();
  testUnconsumedPresentationBeginDoesNotCapturePointer();
  testLayoutReplacementCancelsOldLaneBeforeNewMapping();
  testFailedLayoutCancellationRetainsOwnershipAndRetriesAtomically();
  testFailedLifecycleCancellationRetainsLaneUntilRetry();
  testFailedMoveToPresentationOwnershipKeepsLaneUntilReleaseRetry();
  testPauseReleasesHeldFingerBeforeDisablingGameplay();
  testCancelledDragPointerCannotReenterOnMoveAfterResume();
  testResumeReclaimsDetachedTouchSlots();
  testVirtualSystemControlHasOneTouchOwner();
  testCancelledTouchUsesGraceAndContinuationCancelsExpiry();
  testCancelledTouchDownReleasesOldLaneBeforeStartingNewContact();
  testCancelledTouchDownRetainsOldLaneWhenRestartReleaseFails();
  testDuplicateDownWithoutCancelDoesNotDuplicatePress();
  testRejectedInitialDownSuppressesStaleMoveUntilLift();
  testPublishedNativeCancelIsNotSynthesizedAgain();
  testUnpublishedNativeCancelIsSynthesizedDuringRecovery();
  testFailedCancelExpiryRequestsRecovery();
  testScratchlessVirtualControllerKeepsPlatter();
  testScratchlessVirtualControllerOptionalPlatter();
  testEvenKeyVirtualScratchUsesCommandsAndPreservesKeyLanes();
  testVirtualControllerLayoutRoutesKeysAndSystemControls();
  testVirtualControllerCustomization();
  testVirtualControllerTouchScratch();
  testVirtualControllerLayoutCache();
  testVirtualControllerAvailabilityMatchesTouchRouterPlatform();
  testVirtualControllerFlickOnePlayerUpwardIsCounterClockwise();
  return 0;
}
