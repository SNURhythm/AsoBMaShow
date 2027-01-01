#include "../src/view/BlockingOverlayView.h"
#include "../src/view/OverlayPortal.h"
#include "../src/view/View.h"
#include "../src/view/ViewVisibility.h"
#include "../src/view/UiTheme.h"
#include "scene/ResultLayoutGeometry.h"
#include "ir/IrRankingModal.h"
#include "scene/SettingsSceneInputActions.h"
#include "scene/SettingsSceneInputLayout.h"
#include "settings/NumericInput.h"
#include "scene/SettingsSceneInputRebuild.h"
#include "scene/SettingsSceneProfileEditorState.h"
#include "skin/SkinTypes.h"
#include "support/AllocationLifetimeProbe.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <string_view>
#include <utility>

namespace rendering {
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
int window_width = design_width;
int window_height = design_height;
int render_width = design_width;
int render_height = design_height;
float widthScale = 1.0f;
float heightScale = 1.0f;
float ui_scale_x = 1.0f;
float ui_scale_y = 1.0f;
int ui_offset_x = 0;
int ui_offset_y = 0;
int ui_view_width = design_width;
int ui_view_height = design_height;
} // namespace rendering

namespace {

void testVisualMutationsWakeIdlePresentation() {
  View root(0, 0, 300, 200);
  const auto changes = [](auto mutate) {
    const auto before = ui::revisions();
    mutate();
    assert(ui::revisions() != before);
  };
  const auto unchanged = [](auto mutate) {
    const auto before = ui::revisions();
    mutate();
    assert(ui::revisions() == before);
  };
  changes([&] { root.setBackgroundColor(Color(20, 30, 40)); });
  unchanged([&] { root.setBackgroundColor(Color(20, 30, 40)); });
  changes([&] { root.setBackgroundGradient(Color(1, 2, 3), Color(4, 5, 6)); });
  unchanged([&] { root.setBackgroundGradient(Color(1, 2, 3), Color(4, 5, 6)); });
  changes([&] { root.clearBackgroundColor(); });
  unchanged([&] { root.clearBackgroundColor(); });
  changes([&] { root.setVisible(false); });
  unchanged([&] { root.setVisible(false); });
  changes([&] { root.setVisible(true); });
  changes([&] { root.setRotationDegrees(15); });
  unchanged([&] { root.setRotationDegrees(15); });
  changes([&] { root.setAutoFitText(true); });
  unchanged([&] { root.setAutoFitText(true); });
  changes([&] { root.setCornerRadius(8); });
  unchanged([&] { root.setCornerRadius(8); });
  changes([&] { root.setBorderColor(Color(90, 80, 70)); });
  unchanged([&] { root.setBorderColor(Color(90, 80, 70)); });
  changes([&] { root.setBorderWidth(2); });
  unchanged([&] { root.setBorderWidth(2); });
  changes([&] { root.clearBorderColor(); });
  unchanged([&] { root.clearBorderColor(); });
  changes([&] { root.setShadow(Color(0, 0, 0, 80), 0, 2, 8); });
  unchanged([&] { root.setShadow(Color(0, 0, 0, 80), 0, 2, 8); });
  changes([&] { root.clearShadow(); });
  unchanged([&] { root.clearShadow(); });
  changes([&] { root.setSize(350, 250); });
  unchanged([&] { root.setSize(350, 250); });
  changes([&] { root.setPadding(Edge::All, 12); });
  unchanged([&] { root.setPadding(Edge::All, 12); });
  changes([&] { root.setPositionNoLayout(5, 10); });
  unchanged([&] { root.setPositionNoLayout(5, 10); });
  auto *child = new View(0, 0, 20, 20);
  changes([&] { root.addView(child); });
  changes([&] { child->setZIndex(2); });
  unchanged([&] { child->setZIndex(2); });
  changes([&] { root.clearChildren(); });
  unchanged([&] { root.clearChildren(); });
}

void testThemedStyleAndLayoutReapplicationSettle() {
  View root(0, 0, 300, 200);
  auto revision = ui::revisions();
  root.setThemedShadow({}, 0, 2, 8);
  assert(ui::revisions() == revision);

  Color theme(20, 30, 40, 80);
  const auto applyTheme = [&] {
    root.setThemedBackgroundColor([&] { return theme; });
    root.setThemedBorderColor([&] { return theme; });
    root.setThemedShadow([&] { return theme; }, ui_theme::kCardShadow);
  };
  applyTheme();
  root.setBorderWidth(2);
  root.applyYogaLayout();
  revision = ui::revisions();
  applyTheme();
  root.propagateThemeChange();
  root.applyYogaLayout();
  assert(ui::revisions() == revision);
  theme = Color(40, 50, 60, 100);
  root.propagateThemeChange();
  assert(ui::revisions() != revision);
  revision = ui::revisions();
  root.propagateThemeChange();
  root.applyYogaLayout();
  assert(ui::revisions() == revision);
}

void testPublishedGeometryWakesAfterExternalYogaCalculation() {
  View root(0, 0, 300, 200);
  auto *child = new View(0, 0, 20, 20);
  root.addView(child);
  root.applyYogaLayout();
  const auto revision = ui::revisions();
  YGNodeStyleSetWidth(child->getNode(), 70);
  YGNodeCalculateLayout(root.getNode(), YGUndefined, YGUndefined, YGDirectionLTR);
  assert(!YGNodeIsDirty(root.getNode()));
  root.applyYogaLayout();
  assert(child->getWidth() == 70);
  assert(ui::revisions() != revision);
  const auto settled = ui::revisions();
  root.applyYogaLayout();
  assert(ui::revisions() == settled);
}

class ScheduledRenderProbe final : public View {
public:
  using View::View;
  int paints = 0;
private:
  void renderImpl(RenderContext &) override {
    ++paints;
    // Real widgets may reapply layout while painting. Once geometry settles,
    // that must not force another presentation by itself.
    applyYogaLayout();
    if (paints == 1) ui::requestRedrawAt(500);
  }
};

void testIdleDrawingLeavesServiceTicksAndDeadlinesAlive() {
  ScheduledRenderProbe view(0, 0, 100, 100);
  RenderContext context;
  ui::PresentationSchedule schedule;
  const auto present = [&](std::uint64_t now) {
    if (!schedule.shouldRender(now)) return;
    const auto before = ui::revisions();
    ui::FrameDemand demand;
    {
      ui::FrameDemandScope frame(demand);
      view.render(context);
    }
    schedule.didPresent(before, demand, now);
  };
  present(0);
  int serviceTicks = 0;
  for (int tick = 1; tick <= 120; ++tick) {
    ++serviceTicks;
    present(tick * 8);
  }
  assert(serviceTicks == 120);
  assert(view.paints == 2); // Initial frame and the due 500 ms deadline.
  view.setWidth(120);
  present(968);
  assert(view.paints == 3);
  present(976);
  assert(view.paints == 3);
}

void testBatchedConstructorOwnership() {
  for (const bool explicitFrame : {false, true}) {
    const auto failures = test_support::checkAllocationFailures([&] {
      View::LayoutBatchScope batch;
      if (explicitFrame) {
        View view(10, 20, 100, 50);
      } else {
        View view;
      }
    });
    std::cout << (explicitFrame ? "Framed" : "Default")
              << " batched view construction: " << failures
              << " allocation failures passed\n";
  }
}

class ThrowingLayoutView final : public View {
public:
  bool failNextLayout = false;
  int layoutCalls = 0;

  void onLayout() override {
    ++layoutCalls;
    if (std::exchange(failNextLayout, false)) throw std::bad_alloc{};
  }
};

void testRetainedRootMotionPreservesYogaAndPendingPublication() {
  ThrowingLayoutView root;
  auto *child = new ThrowingLayoutView();
  root.setWidth(120)->setHeight(80);
  root.setPosition(10, 20, YGPositionTypeAbsolute);
  YGNodeStyleSetMargin(root.getNode(), YGEdgeLeft, 3);
  root.addView(child);
  child->setWidth(40)->setHeight(20);
  root.applyYogaLayout();
  const int childX = child->getX() - root.getX();
  const int childY = child->getY() - root.getY();
  root.layoutCalls = child->layoutCalls = 0;
  root.setRootPositionRetainingLayout(30, -10);
  assert(root.layoutCalls == 0 && child->layoutCalls == 0);
  assert(root.getX() == YGNodeLayoutGetLeft(root.getNode()));
  assert(root.getY() == YGNodeLayoutGetTop(root.getNode()));
  assert(child->getX() == root.getX() + childX);
  assert(child->getY() == root.getY() + childY);
  assert(!YGNodeIsDirty(root.getNode()));
  const int translatedX = child->getX();
  const int translatedY = child->getY();
  root.applyYogaLayout();
  assert(child->getX() == translatedX && child->getY() == translatedY);

  root.layoutCalls = child->layoutCalls = 0;
  {
    View::LayoutBatchScope batch;
    // Explicit publication is meaningful even when Yoga itself is clean.
    root.applyYogaLayout();
    root.setRootPositionRetainingLayout(40, -20);
    assert(root.layoutCalls == 0);
  }
  assert(root.layoutCalls == 1 && child->layoutCalls == 1);
  assert(child->getX() == root.getX() + childX);
  assert(child->getY() == root.getY() + childY);

  struct ResizeOnMove : View {
    View *content = nullptr;
    void onMove(int, int) override {
      if (content) content->setWidth(55);
    }
  } moving;
  moving.setWidth(100)->setHeight(80);
  moving.setPosition(0, 0, YGPositionTypeAbsolute);
  moving.content = new View();
  moving.addView(moving.content);
  {
    View::LayoutBatchScope batch;
    moving.setRootPositionRetainingLayout(12, 15);
  }
  assert(moving.content->getWidth() == 55);
  assert(!YGNodeIsDirty(moving.getNode()));
  assert(moving.content->getX() == 12);
}

void testRetainedMotionPublishesRawYogaMovementCallbacks() {
  struct RawResizeOnMove : View {
    int layoutCalls = 0;
    void onLayout() override { ++layoutCalls; }
    View *target = nullptr;
    View *calculateRoot = nullptr;
    void onMove(int, int) override {
      if (auto *view = std::exchange(target, nullptr)) {
        YGNodeStyleSetHeight(view->getNode(), 30);
        if (calculateRoot) {
          YGNodeCalculateLayout(calculateRoot->getNode(), YGUndefined,
                                YGUndefined, YGDirectionLTR);
        }
      }
    }
  } root;
  root.setWidth(120)->setHeight(100);
  root.setPosition(0, 0, YGPositionTypeAbsolute);
  auto *first = new RawResizeOnMove();
  auto *second = new ThrowingLayoutView();
  first->setWidth(40)->setHeight(20);
  second->setWidth(40)->setHeight(20);
  root.addView(first);
  root.addView(second);
  // Both the root callback and a descendant callback must queue publication
  // after a single motion, without requiring another scroll to repair it.
  for (auto *callback : {&root, first}) {
    for (const bool calculateInCallback : {false, true}) {
      first->setHeight(20);
      root.applyYogaLayout();
      root.layoutCalls = first->layoutCalls = second->layoutCalls = 0;
      callback->target = first;
      callback->calculateRoot = calculateInCallback ? &root : nullptr;
      {
        View::LayoutBatchScope batch;
        root.setRootPositionRetainingLayout(0, root.getY() + 5);
        assert(YGNodeIsDirty(root.getNode()) == !calculateInCallback);
        assert(first->getHeight() == (calculateInCallback ? 30 : 20));
        // A raw calculation updates Yoga, but publication must wait for the
        // batch even when Yoga is already clean.
        if (calculateInCallback) {
          assert(YGNodeLayoutGetTop(second->getNode()) == 30);
        }
        assert(second->getY() == root.getY() + 20);
        assert(root.layoutCalls == 0 && first->layoutCalls == 0 &&
               second->layoutCalls == 0);
      }
      assert(!YGNodeIsDirty(root.getNode()));
      assert(first->getHeight() == 30);
      assert(second->getY() == root.getY() + 30);
      assert(root.layoutCalls == 1 && first->layoutCalls == 1 &&
             second->layoutCalls == 1);

      root.layoutCalls = first->layoutCalls = second->layoutCalls = 0;
      {
        View::LayoutBatchScope batch;
        root.setRootPositionRetainingLayout(0, root.getY() + 5);
      }
      assert(root.layoutCalls == 0 && first->layoutCalls == 0);
      assert(second->layoutCalls == 0);
      assert(second->getY() == root.getY() + 30);
      assert(!YGNodeIsDirty(root.getNode()));
      const int publishedY = second->getY();
      root.applyYogaLayout();
      assert(second->getY() == publishedY);
    }
  }
}

void testLayoutRecoversAfterCallbackFailure() {
  View root(0, 0, 300, 100);
  auto *child = new ThrowingLayoutView();
  root.addView(child);
  child->failNextLayout = true;
  bool threw = false;
  try { root.applyYogaLayout(); }
  catch (const std::bad_alloc &) { threw = true; }
  assert(threw);

  const auto calls = child->layoutCalls;
  child->setWidth(55);
  assert(child->layoutCalls > calls);
  assert(child->getWidth() == 55);

  View unrelated(0, 0, 20, 20);
  unrelated.setWidth(80);
  assert(unrelated.getWidth() == 80);
}

class EventRecordingView final : public View {
public:
  int eventCount = 0;

private:
  bool handleEventsImpl(SDL_Event &) override {
    ++eventCount;
    return true;
  }
};

class EventConsumingView final : public View {
public:
  int eventCount = 0;

private:
  bool handleEventsImpl(SDL_Event &) override {
    ++eventCount;
    return false;
  }
};

class OrderedView final : public View {
public:
  OrderedView(int id, std::vector<int> &renderOrder,
              std::vector<int> &eventOrder)
      : id(id), renderOrder(renderOrder), eventOrder(eventOrder) {}

private:
  void renderImpl(RenderContext &) override { renderOrder.push_back(id); }
  bool handleEventsImpl(SDL_Event &) override {
    eventOrder.push_back(id);
    return true;
  }

  int id;
  std::vector<int> &renderOrder;
  std::vector<int> &eventOrder;
};

class TransformRecordingView final : public View {
public:
  using View::View;
  RenderContext::Point mappedPoint;

private:
  void renderImpl(RenderContext &context) override {
    mappedPoint = context.transformPoint(
        static_cast<float>(getX() + getWidth()),
        static_cast<float>(getY()) + static_cast<float>(getHeight()) * 0.5f);
  }
};

class RenderProbeView final : public View {
public:
  using View::View;
  int renderCalls = 0;

private:
  void renderImpl(RenderContext &) override { ++renderCalls; }
};

class VisibleOverflowProbeView final : public View {
public:
  VisibleOverflowProbeView(int layoutX, int layoutY, int layoutWidth,
                           int layoutHeight, int paintX, int paintY,
                           int paintWidth, int paintHeight)
      : View(layoutX, layoutY, layoutWidth, layoutHeight),
        paintBounds{static_cast<float>(paintX), static_cast<float>(paintY),
                    static_cast<float>(paintWidth),
                    static_cast<float>(paintHeight)} {}

  int renderCalls = 0;

private:
  RenderBounds renderingBounds() const override { return paintBounds; }
  void renderImpl(RenderContext &) override { ++renderCalls; }

  RenderBounds paintBounds;
};

void testViewSkipsOffscreenPaintingButStillVisitsVisibleChildren() {
  RenderContext context;
  context.pushScissor(0, 0, 100, 100);

  RenderProbeView visible(10, 10, 40, 40);
  visible.render(context);
  assert(visible.renderCalls == 1);

  RenderProbeView offscreenParent(0, 150, 40, 40);
  auto *visibleAbsoluteChild = new RenderProbeView(10, 0, 30, 30);
  offscreenParent.addView(visibleAbsoluteChild);
  visibleAbsoluteChild->setPositionNoLayout(10, -150);
  assert(visibleAbsoluteChild->getY() == 0);

  offscreenParent.render(context);
  assert(offscreenParent.renderCalls == 0);
  assert(visibleAbsoluteChild->renderCalls == 1);

  context.popScissor();
}

void testViewSkipsZeroExtentPaintingWithoutVisibleOverflowBounds() {
  RenderContext context;
  context.pushScissor(0, 0, 100, 100);

  // A collapsed ordinary view has no paint extent. Views that deliberately
  // overflow must provide their real bounds through renderingBounds().
  RenderProbeView zeroExtent(10, 10, 0, 0);
  zeroExtent.render(context);
  assert(zeroExtent.renderCalls == 0);

  context.popScissor();
}

void testViewUsesVisibleOverflowBoundsForOwnPainting() {
  RenderContext context;
  context.pushScissor(0, 0, 100, 100);

  // TextView's visible overflow may lie inside the viewport even when Yoga
  // positioned its layout slot outside it. Culling must use the actual paint
  // bounds rather than the layout slot.
  VisibleOverflowProbeView overflowing(0, 160, 20, 20, 10, 10, 40, 20);
  overflowing.render(context);
  assert(overflowing.renderCalls == 1);

  context.popScissor();
}

void testViewRotationTransformsRenderingAndScissor() {
  TransformRecordingView view(20, 30, 40, 20);
  view.setRotationDegrees(90.0f);
  RenderContext context;
  view.render(context);
  assert(std::abs(view.mappedPoint.x - 40.0f) < 0.001f);
  assert(std::abs(view.mappedPoint.y - 60.0f) < 0.001f);

  const auto unchanged = context.transformPoint(13.0f, 27.0f);
  assert(std::abs(unchanged.x - 13.0f) < 0.001f);
  assert(std::abs(unchanged.y - 27.0f) < 0.001f);

  context.pushRotation(90.0f, 50.0f, 50.0f);
  {
    ScissorScope scissor(context, 40, 45, 20, 10);
    assert(context.scissor.x == 45);
    assert(context.scissor.y == 40);
    assert(context.scissor.width == 10);
    assert(context.scissor.height == 20);
  }
  context.popTransform();
  assert(context.scissor.width == -1);
  assert(context.scissor.height == -1);
}

void testOverlayPortalDispatchesPresentedViewsAboveContent() {
  View root(0, 0, 640, 480);
  auto *background = new EventRecordingView();
  auto *portal = new OverlayPortal(0, 0, 640, 480);
  portal->setZIndex(900);
  EventConsumingView overlay;
  root.addView(background);
  root.addView(portal);
  portal->present(&overlay);
  portal->present(&overlay);
  assert(portal->isPresented(&overlay));

  SDL_Event event{};
  event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  assert(!root.handleEvents(event));
  assert(overlay.eventCount == 1);
  assert(background->eventCount == 0);

  portal->dismiss(&overlay);
  assert(!portal->isPresented(&overlay));
  assert(root.handleEvents(event));
  assert(overlay.eventCount == 1);
  assert(background->eventCount == 1);
}

void testRankingModalPanelStaysCenteredInsideSafeArea() {
  const auto geometry = ir::layoutIrRankingPanel(
      {.viewportWidth = 1000,
       .viewportHeight = 700,
       .safeTop = 20,
       .safeLeft = 40,
       .safeBottom = 30,
       .safeRight = 10,
       .margin = 24,
       .maximumWidth = 1180,
       .maximumHeight = 840});
  assert(geometry.x == 64);
  assert(geometry.y == 44);
  assert(geometry.width == 902);
  assert(geometry.height == 602);
  assert(geometry.compact);

  const auto wide = ir::layoutIrRankingPanel(
      {.viewportWidth = 1280,
       .viewportHeight = 800,
       .safeTop = 0,
       .safeLeft = 0,
       .safeBottom = 0,
       .safeRight = 0,
       .margin = 24,
       .maximumWidth = 1180,
       .maximumHeight = 840});
  assert(wide.width == 1180);
  assert(wide.compact == false);

  const auto compact = ir::layoutIrRankingPanel(
      {.viewportWidth = 640,
       .viewportHeight = 480,
       .safeTop = 0,
       .safeLeft = 0,
       .safeBottom = 0,
       .safeRight = 0});
  assert(compact.x >= 0);
  assert(compact.y >= 0);
  assert(compact.x + compact.width <= 640);
  assert(compact.y + compact.height <= 480);
  assert(compact.compact);
}

void testRankingJudgementColumnsUseOneSharedMeasurement() {
  const auto wide = ir::layoutIrRankingJudgementColumns(696.0f);
  assert(std::abs(wide.labelWidth - 152.0f) <= 0.001f);
  assert(std::abs(wide.valueWidth - (696.0f - 152.0f) / 3.0f) <= 0.001f);
  assert(std::abs(wide.labelWidth + wide.valueWidth * 3.0f - 696.0f) <= 0.001f);

  const auto compact = ir::layoutIrRankingJudgementColumns(300.0f);
  assert(compact.labelWidth < wide.labelWidth);
  assert(compact.valueWidth > 0.0f);
  assert(std::abs(compact.labelWidth + compact.valueWidth * 3.0f - 300.0f) <=
         0.001f);

  const auto empty = ir::layoutIrRankingJudgementColumns(-20.0f);
  assert(empty.labelWidth == 0.0f);
  assert(empty.valueWidth == 0.0f);
}

void testRankingDetailLampShrinksInsideCompactMetricCard() {
  View summary(0, 0, 282, 82);
  summary.setFlexDirection(FlexDirection::Row);
  summary.setAlignItems(YGAlignStretch);
  summary.setGap(10);

  View *lampCard = nullptr;
  View *lamp = nullptr;
  for (int index = 0; index < 3; ++index) {
    auto *card = new View();
    card->setFlex(1.0f)->setMinWidth(0);
    card->setPadding(Edge::All, 10);
    summary.addView(card);
    if (index == 2) {
      lampCard = card;
      lamp = new View();
      lamp->setWidth(174)->setHeight(32);
      ir::configureIrRankingDetailLampBadge(*lamp);
      card->addView(lamp);
    }
  }

  summary.applyYogaLayout();
  assert(lampCard != nullptr);
  assert(lamp != nullptr);
  assert(lampCard->getWidth() < 100);
  assert(lamp->getWidth() == lampCard->getContentWidth());
  assert(lamp->getWidth() < 174);
}

void testBlockingOverlayStopsAllInteractiveEvents() {
  View root(0, 0, 640, 480);
  auto *background = new EventRecordingView();
  auto *overlay = new BlockingOverlayView(0, 0, 640, 480);
  root.addView(background);
  root.addView(overlay);

  constexpr std::array eventTypes{
      SDL_EVENT_MOUSE_BUTTON_DOWN, SDL_EVENT_MOUSE_WHEEL, SDL_EVENT_FINGER_DOWN, SDL_EVENT_KEY_DOWN,
      SDL_EVENT_TEXT_INPUT, SDL_EVENT_TEXT_EDITING};
  for (const Uint32 eventType : eventTypes) {
    SDL_Event event{};
    event.type = eventType;
    assert(!root.handleEvents(event));
  }
  assert(background->eventCount == 0);

  overlay->setVisible(false);
  SDL_Event event{};
  event.type = SDL_EVENT_TEXT_INPUT;
  assert(root.handleEvents(event));
  assert(background->eventCount == 1);
}

void expectNear(float actual, float expected, const char *label) {
  if (std::abs(actual - expected) <= 0.5f) {
    return;
  }
  std::cerr << label << ": expected " << expected << ", got " << actual
            << "\n";
  std::abort();
}

View *makeGridRow() {
  auto *row = new View();
  row->setFlexDirection(FlexDirection::Row);
  row->setAlignItems(YGAlignStretch);
  row->setGap(8);
  row->setHeight(42);
  return row;
}

View *makeGridCell() {
  auto *cell = new View();
  cell->setFlexDirection(FlexDirection::Row);
  cell->setAlignItems(YGAlignStretch);
  cell->setHeight(42);
  cell->setWidth(160);
  cell->setFlexGrow(1);
  cell->setFlexBasis(0);
  cell->setFlexShrink(1);
  return cell;
}

View *makeGridContent(bool initialWidth = true) {
  auto *content = initialWidth ? new View(0, 0, 160, 42) : new View();
  content->setHeight(42);
  content->setWidthPercent(100);
  content->setFlexGrow(1);
  content->setFlexBasis(0);
  content->setFlexShrink(1);
  return content;
}

void applyMeasuredGridWidth(const std::vector<View *> &rows,
                            const std::vector<View *> &cells,
                            float panelWidth) {
  constexpr float kColumns = 3.0f;
  constexpr float kColumnGap = 8.0f;
  const float columnWidth =
      std::max(0.0f, (panelWidth - kColumnGap * (kColumns - 1.0f)) / kColumns);
  for (auto *row : rows) {
    row->setWidth(panelWidth);
    row->setFlexShrink(0);
  }
  for (auto *cell : cells) {
    cell->setWidth(columnWidth);
    cell->setFlexGrow(0);
    cell->setFlexBasis(columnWidth);
    cell->setFlexShrink(0);
    for (auto *child : cell->getChildren()) {
      child->setWidth(columnWidth);
      child->setFlexGrow(0);
      child->setFlexBasis(columnWidth);
      child->setFlexShrink(0);
    }
  }
}

void assertRowsAligned(View *referenceRow, View *row, int visibleCells = 3) {
  const auto &referenceCells = referenceRow->getChildren();
  const auto &cells = row->getChildren();
  assert(referenceCells.size() == 3);
  assert(static_cast<int>(cells.size()) >= visibleCells);
  for (int i = 0; i < visibleCells; ++i) {
    expectNear(cells[i]->getX(), referenceCells[i]->getX(), "cell x");
    expectNear(cells[i]->getWidth(), referenceCells[i]->getWidth(),
               "cell width");
    assert(!cells[i]->getChildren().empty());
    int widestChild = 0;
    for (auto *child : cells[i]->getChildren()) {
      widestChild = std::max(widestChild, child->getWidth());
    }
    expectNear(widestChild, referenceCells[i]->getWidth(), "cell child width");
  }
}

void testWrappedGridRowsKeepColumnMeasurements() {
  {
    View fixedCell(0, 0, 216, 42);
    fixedCell.setFlexDirection(FlexDirection::Row);
    fixedCell.setAlignItems(YGAlignStretch);
    auto *child = makeGridContent();
    fixedCell.addView(child);
    fixedCell.applyYogaLayout();
    expectNear(child->getWidth(), 216, "fixed cell child width");
  }
  {
    View flexRow(0, 0, 664, 42);
    flexRow.setFlexDirection(FlexDirection::Row);
    flexRow.setAlignItems(YGAlignStretch);
    flexRow.setGap(8);
    for (int i = 0; i < 3; ++i) {
      auto *cell = makeGridCell();
      cell->addView(makeGridContent());
      flexRow.addView(cell);
    }
    flexRow.applyYogaLayout();
    const auto &cells = flexRow.getChildren();
    expectNear(cells[0]->getWidth(), 216, "simple flex cell width");
    expectNear(cells[0]->getChildren().front()->getWidth(), 216,
               "simple flex cell child width");
  }
  {
    View column(0, 0, 664, 100);
    column.setFlexDirection(FlexDirection::Column);
    column.setAlignItems(YGAlignStretch);
    auto *row = makeGridRow();
    row->setWidth(664);
    column.addView(row);
    for (int i = 0; i < 3; ++i) {
      auto *cell = makeGridCell();
      cell->addView(makeGridContent());
      row->addView(cell);
    }
    column.applyYogaLayout();
    const auto &cells = row->getChildren();
    expectNear(cells[0]->getWidth(), 216, "nested flex cell width");
    expectNear(cells[0]->getChildren().front()->getWidth(), 216,
               "nested flex cell child width");
  }

  View root(0, 0, 1344, 860);
  root.setFlexDirection(FlexDirection::Row);
  root.setAlignItems(YGAlignStretch);
  root.setGap(24);
  root.setPadding(Edge::All, 20);

  auto *nav = new View();
  nav->setWidth(260);
  root.addView(nav);

  auto *left = new View();
  left->setFlexDirection(FlexDirection::Column);
  left->setAlignItems(YGAlignStretch);
  left->setFlex(1);
  left->setGap(14);
  left->setPadding(Edge::All, 16);
  root.addView(left);

  auto *right = new View();
  right->setWidth(300);
  root.addView(right);

  auto *sortPanel = new View();
  sortPanel->setFlexDirection(FlexDirection::Column);
  sortPanel->setAlignItems(YGAlignStretch);
  sortPanel->setGap(10);
  left->addView(sortPanel);

  auto *row1 = makeGridRow();
  auto *row2 = makeGridRow();
  auto *row3 = makeGridRow();
  std::vector<View *> gridRows{row1, row2, row3};
  std::vector<View *> gridCells;
  sortPanel->addView(row1);
  sortPanel->addView(row2);
  sortPanel->addView(row3);

  for (int i = 0; i < 3; ++i) {
    auto *cell = makeGridCell();
    cell->addView(makeGridContent());
    gridCells.push_back(cell);
    row1->addView(cell);
  }
  for (int i = 0; i < 3; ++i) {
    auto *cell = makeGridCell();
    cell->addView(makeGridContent());
    gridCells.push_back(cell);
    row2->addView(cell);
  }

  auto *difficultyCell = makeGridCell();
  auto *difficultyButton = makeGridContent();
  for (int i = 0; i < 2; ++i) {
    auto *cell = makeGridCell();
    cell->addView(makeGridContent());
    gridCells.push_back(cell);
    row3->addView(cell);
  }
  difficultyCell->addView(difficultyButton);
  gridCells.push_back(difficultyCell);
  row3->addView(difficultyCell);
  difficultyCell->setDisplay(YGDisplayNone);

  applyMeasuredGridWidth(gridRows, gridCells, 632.0f);
  root.applyYogaLayout();
  assertRowsAligned(row1, row2);
  assertRowsAligned(row1, row3, 2);

  difficultyCell->setDisplay(YGDisplayFlex);
  applyMeasuredGridWidth(gridRows, gridCells, 632.0f);
  root.applyYogaLayout();
  assertRowsAligned(row1, row3);
}

void testSiblingInsertionPreservesLayoutAndZOrders() {
  View root(0, 0, 500, 300);
  root.setFlexDirection(FlexDirection::Column);

  std::vector<int> renderOrder;
  std::vector<int> eventOrder;

  auto *content = new OrderedView(1, renderOrder, eventOrder);
  content->setName("content");
  content->setHeight(40);
  content->setZIndex(10);
  auto *actions = new OrderedView(2, renderOrder, eventOrder);
  actions->setName("resultActions");
  actions->setHeight(50);
  actions->setZIndex(-5);
  root.addView(content);
  root.addView(actions);

  SDL_Event sortEvent{};
  sortEvent.type = SDL_EVENT_USER;
  root.handleEvents(sortEvent);
  assert(root.getChildren()[0] == actions && root.getChildren()[1] == content);
  eventOrder.clear();

  auto *analytics = new OrderedView(3, renderOrder, eventOrder);
  analytics->setName("timingAnalytics");
  analytics->setWidthPercent(100.0f);
  analytics->setHeight(80);
  analytics->setZIndex(0);
  root.insertViewBefore(analytics, actions);

  assert(YGNodeGetChildCount(root.getNode()) == 3);
  assert(YGNodeGetChild(root.getNode(), 0) == content->getNode());
  assert(YGNodeGetChild(root.getNode(), 1) == analytics->getNode());
  assert(YGNodeGetChild(root.getNode(), 2) == actions->getNode());
  assert(analytics->getX() == root.getContentX());
  assert(analytics->getWidth() == root.getContentWidth());
  assert(analytics->getY() == content->getY() + content->getHeight());
  assert(actions->getY() == analytics->getY() + analytics->getHeight());

  RenderContext renderContext;
  root.render(renderContext);
  assert(renderOrder == std::vector<int>({2, 3, 1}));
  root.handleEvents(sortEvent);
  assert(eventOrder == std::vector<int>({1, 3, 2}));

  renderOrder.clear();
  eventOrder.clear();
  actions->setZIndex(20);
  root.render(renderContext);
  assert(renderOrder == std::vector<int>({3, 1, 2}));
  root.handleEvents(sortEvent);
  assert(eventOrder == std::vector<int>({2, 1, 3}));
  assert(content->getY() == 0 && analytics->getY() == 40 &&
         actions->getY() == 120);

  renderOrder.clear();
  eventOrder.clear();
  content->setZIndex(0);
  analytics->setZIndex(0);
  actions->setZIndex(0);
  root.render(renderContext);
  assert(renderOrder == std::vector<int>({1, 3, 2}));
  root.handleEvents(sortEvent);
  assert(eventOrder == std::vector<int>({2, 3, 1}));

  root.clearChildren();
  assert(root.getChildren().empty() &&
         YGNodeGetChildCount(root.getNode()) == 0);
}

void testMovingAViewPreservesOwnershipAndLayout() {
  View root(0, 0, 500, 300);
  auto *left = new View();
  auto *right = new View();
  root.addView(left);
  root.addView(right);
  auto *card = new View();
  card->setName("movingCard");
  card->setHeight(60);
  left->addView(card);
  auto *nested = new View();
  card->addView(nested);
  assert(!card->moveTo(*nested));
  assert(card->moveTo(*right));
  assert(left->getChildren().empty() && YGNodeGetChildCount(left->getNode()) == 0);
  assert(right->findViewByName("movingCard") == card);
  assert(YGNodeGetParent(card->getNode()) == right->getNode());
  assert(card->moveTo(*right) && right->getChildren().size() == 1);
  assert(card->moveTo(*left));
  assert(right->getChildren().empty() && left->findViewByName("movingCard") == card);
  assert(!root.moveTo(*left));
}

void testCompactResultVisualRowFitsActions() {
  const auto metrics = result_layout::metricsFor(885.0f, true);
  View root(0, 0, 1920, 885);
  root.setFlexDirection(FlexDirection::Column);
  root.setAlignItems(YGAlignStretch);
  root.setJustifyContent(YGJustifyCenter);
  root.setPadding(Edge::All, metrics.rootPadding);
  root.setGap(metrics.rootGap);

  const auto addFixedSection = [&](float height) {
    auto *section = new View();
    section->setHeight(height);
    section->setFlexShrink(0.0f);
    root.addView(section);
  };
  addFixedSection(result_layout::kHeaderHeight);
  addFixedSection(metrics.summaryHeight);
  addFixedSection(metrics.infoHeight);
  addFixedSection(metrics.detailsHeight);

  auto *visuals = new View();
  visuals->setHeight(metrics.visualHeight);
  visuals->setMinHeight(metrics.visualMinimumHeight);
  visuals->setFlexShrink(1.0f);
  visuals->setFlexDirection(FlexDirection::Row);
  visuals->setGap(metrics.visualGap);
  auto *graph = new View();
  graph->setFlexGrow(metrics.graphFlex);
  graph->setFlexBasis(0.0f);
  graph->setMinWidth(0.0f);
  auto *analytics = new View();
  analytics->setFlexGrow(metrics.analyticsFlex);
  analytics->setFlexBasis(0.0f);
  analytics->setMinWidth(0.0f);
  visuals->addView(graph);
  visuals->addView(analytics);
  root.addView(visuals);

  auto *actions = new View();
  actions->setHeight(result_layout::kActionHeight);
  actions->setFlexShrink(0.0f);
  root.addView(actions);
  root.applyYogaLayout();

  assert(graph->getWidth() < analytics->getWidth());
  assert(std::abs(static_cast<float>(graph->getWidth()) /
                      static_cast<float>(analytics->getWidth()) -
                  metrics.graphFlex / metrics.analyticsFlex) <
         0.02f);
  assert(actions->getY() + actions->getHeight() <= root.getHeight());
}

void testCompactIrFailureStatusPreservesResultActions() {
  const auto metrics = result_layout::metricsFor(885.0f, true);
  View root(0, 0, 1920, 885);
  root.setFlexDirection(FlexDirection::Column);
  root.setAlignItems(YGAlignStretch);
  root.setJustifyContent(YGJustifyCenter);
  root.setPadding(Edge::All, metrics.rootPadding);
  root.setGap(metrics.rootGap);

  const auto addFixedSection = [&](float height) {
    auto *section = new View();
    section->setHeight(height);
    section->setFlexShrink(0.0f);
    root.addView(section);
  };
  addFixedSection(result_layout::kHeaderHeight);
  addFixedSection(metrics.summaryHeight);
  addFixedSection(metrics.infoHeight);
  addFixedSection(metrics.detailsHeight);

  auto *visuals = new View();
  visuals->setName("resultVisuals");
  visuals->setHeight(metrics.visualHeight);
  visuals->setMinHeight(176.0f);
  visuals->setFlexShrink(1.0f);
  root.addView(visuals);

  auto *irFailure = new View();
  irFailure->setName("irResultStatus");
  irFailure->setHeight(72.0f);
  irFailure->setMinHeight(72.0f);
  irFailure->setFlexShrink(0.0f);
  root.addView(irFailure);

  auto *actions = new View();
  actions->setName("resultActions");
  actions->setHeight(result_layout::kActionHeight);
  actions->setMinHeight(result_layout::kActionHeight);
  actions->setFlexShrink(0.0f);
  actions->setFlexDirection(FlexDirection::Row);
  actions->setJustifyContent(YGJustifyCenter);
  actions->setGap(14.0f);
  auto *back = new View();
  back->setName("backButton");
  back->setSize(232, 64);
  auto *retry = new View();
  retry->setName("retryButton");
  retry->setSize(232, 64);
  auto *exportAction = new View();
  exportAction->setName("exportPhotoButton");
  exportAction->setSize(232, 64);
  actions->addView(back);
  actions->addView(retry);
  actions->addView(exportAction);
  root.addView(actions);

  root.applyYogaLayout();
  assert(irFailure->getVisible());
  assert(actions->getVisible());
  assert(back->getVisible() && retry->getVisible() &&
         exportAction->getVisible());
  assert(back->getWidth() > 0 && retry->getWidth() > 0 &&
         exportAction->getWidth() > 0);
  assert(actions->getY() + actions->getHeight() <= root.getHeight());
}

void testInputSettingsLayoutPolicy() {
  const auto wide = settings_scene::resolveInputSettingsLayout(1200, false);
  assert(!wide.stackSelectors);
  assert(!wide.stackBindingEditor);
  assert(wide.actionGroupPadding == 16);
  assert(wide.selectorWidth > 0 &&
         wide.selectorWidth * 3 + wide.selectorGap * 2 <= 1200);
  assert(wide.bindingEditorWidth == 1164);

  const auto compact = settings_scene::resolveInputSettingsLayout(520, true);
  assert(compact.stackSelectors);
  assert(compact.stackBindingEditor);
  assert(compact.actionGroupPadding == 12);
  assert(compact.selectorWidth == 520);
  assert(compact.bindingEditorWidth == 492);

  const auto narrow = settings_scene::resolveInputSettingsLayout(640, false);
  assert(narrow.stackSelectors);
  assert(narrow.stackBindingEditor);
  assert(narrow.selectorWidth == 640);

  const auto empty = settings_scene::resolveInputSettingsLayout(-50, true);
  assert(empty.selectorWidth == 0);
  assert(empty.bindingEditorWidth == 0);
}

void testInputBindingEditorCapabilitiesMatchControlSemantics() {
  assert(settings_scene::formatThreshold(0.204F) == "0.204");
  assert(settings_scene::formatThreshold(0.20F) == "0.2");
  assert(std::stof(settings_scene::formatThreshold(0.20456789F)) ==
         0.20456789F);
  assert(settings_scene::formatThreshold(0.0000001F) == "0.0000001");
  for (float value : {0.0F, 1.0F, std::nextafter(1.0F, 0.0F),
                      std::numeric_limits<float>::min()}) {
    const auto text = settings_scene::formatThreshold(value);
    assert(text.find_first_of("eE,") == std::string::npos);
    assert(player_settings::parseFloat(text) == value);
  }

  const auto key = settings_scene::inputBindingEditorCapabilities(
      input::ControlKind::Key);
  assert(!key.deadZone && !key.activationThreshold &&
         !key.releaseThreshold && !key.inversion);
  assert(settings_scene::inputBindingEditorControlCount(key) == 1);
  const auto wideLayout =
      settings_scene::resolveInputSettingsLayout(1200, false);
  assert(settings_scene::resolveInputBindingEditorControlWidth(wideLayout,
                                                               key) == 1164);

  const auto axis = settings_scene::inputBindingEditorCapabilities(
      input::ControlKind::Axis);
  assert(axis.deadZone && axis.activationThreshold && axis.releaseThreshold &&
         axis.inversion);
  assert(settings_scene::inputBindingEditorControlCount(axis) == 5);
  assert(settings_scene::resolveInputBindingEditorControlWidth(wideLayout,
                                                               axis) == 223);

  const auto gyro = settings_scene::inputBindingEditorCapabilities(
      input::ControlKind::Axis, input::DeviceClass::Gyroscope);
  assert(!gyro.deadZone && !gyro.activationThreshold &&
         !gyro.releaseThreshold && gyro.inversion);
  assert(settings_scene::inputBindingEditorControlCount(gyro) == 2);

  const auto midiNote = settings_scene::inputBindingEditorCapabilities(
      input::ControlKind::MidiNote);
  assert(!midiNote.deadZone && midiNote.activationThreshold &&
         !midiNote.releaseThreshold && !midiNote.inversion);
  assert(settings_scene::inputBindingEditorControlCount(midiNote) == 2);
  assert(settings_scene::resolveInputBindingEditorControlWidth(wideLayout,
                                                               midiNote) ==
         576);

  const auto midiControl = settings_scene::inputBindingEditorCapabilities(
      input::ControlKind::MidiControl);
  assert(midiControl.deadZone && midiControl.activationThreshold &&
         midiControl.releaseThreshold && !midiControl.inversion);
  assert(settings_scene::inputBindingEditorControlCount(midiControl) == 4);

  const auto compactLayout =
      settings_scene::resolveInputSettingsLayout(520, true);
  assert(settings_scene::resolveInputBindingEditorControlWidth(compactLayout,
                                                               axis) == 492);

  for (const auto kind : {input::ControlKind::Button,
                          input::ControlKind::Hat,
                          input::ControlKind::TouchRegion}) {
    const auto digital =
        settings_scene::inputBindingEditorCapabilities(kind);
    assert(!digital.deadZone && !digital.activationThreshold &&
           !digital.releaseThreshold && !digital.inversion);
  }

  const auto unknown = settings_scene::inputBindingEditorCapabilities(
      static_cast<input::ControlKind>(255));
  assert(settings_scene::inputBindingEditorControlCount(unknown) == 1);
}

void testInputBindingEditorStaysInsidePaddedActionGroup() {
  const auto verify = [](int bodyWidth, bool compact,
                         settings_scene::InputBindingEditorCapabilities
                             capabilities) {
    const auto layout =
        settings_scene::resolveInputSettingsLayout(bodyWidth, compact);
    constexpr int cardPadding = 20;
    View card(0, 0,
              bodyWidth + cardPadding * 2 +
                  settings_scene::kInputSettingsCardBorderWidth * 2,
              compact ? 440 : 180);
    card.setFlexDirection(FlexDirection::Column);
    card.setAlignItems(YGAlignStretch);
    card.setPadding(Edge::All, cardPadding);
    card.setBorderColor(Color(255, 255, 255, 255));
    card.setBorderWidth(settings_scene::kInputSettingsCardBorderWidth);

    auto *bindingsBody = new View();
    bindingsBody->setFlexDirection(FlexDirection::Column);
    bindingsBody->setAlignItems(YGAlignStretch);
    auto *actionGroup = new View();
    actionGroup->setFlexDirection(FlexDirection::Column);
    actionGroup->setAlignItems(YGAlignStretch);
    actionGroup->setPadding(
        Edge::All, static_cast<float>(layout.actionGroupPadding));
    actionGroup->setBorderColor(Color(255, 255, 255, 255));
    actionGroup->setBorderWidth(
        settings_scene::kInputSettingsActionGroupBorderWidth);
    auto *bindingRow = new View();
    bindingRow->setFlexDirection(FlexDirection::Column);
    bindingRow->setAlignItems(YGAlignStretch);
    bindingRow->setPadding(Edge::Top, 8);
    bindingRow->setBorderColor(Color(255, 255, 255, 255));
    bindingRow->setBorderWidth(
        settings_scene::kInputSettingsBindingRowBorderWidth);

    auto *editor = new View();
    editor->setFlexDirection(layout.stackBindingEditor
                                 ? FlexDirection::Column
                                 : FlexDirection::Row);
    editor->setGap(static_cast<float>(layout.selectorGap));
    editor->setAlignItems(YGAlignStretch);
    const int controlWidth =
        settings_scene::resolveInputBindingEditorControlWidth(layout,
                                                               capabilities);
    for (int index = 0;
         index < settings_scene::inputBindingEditorControlCount(capabilities);
         ++index) {
      auto *control = new View();
      control->setSize(controlWidth, 40);
      editor->addView(control);
    }
    bindingRow->addView(editor);
    actionGroup->addView(bindingRow);
    bindingsBody->addView(actionGroup);
    card.addView(bindingsBody);
    card.applyYogaLayout();

    expectNear(bindingsBody->getWidth(), bodyWidth,
               "input card content width");
    expectNear(editor->getWidth(), layout.bindingEditorWidth,
               "binding editor inner width");
    for (const auto *control : editor->getChildren()) {
      assert(YGNodeLayoutGetLeft(control->getNode()) + control->getWidth() <=
             editor->getWidth() + 0.01F);
      assert(control->getX() + control->getWidth() <=
             editor->getX() + editor->getWidth() + 0.01F);
    }
  };

  verify(1200, false, settings_scene::inputBindingEditorCapabilities(
                          input::ControlKind::Axis));
  verify(520, true, settings_scene::inputBindingEditorCapabilities(
                        input::ControlKind::Key));
}

void testLegacyDigitalScratchBindingsRemainManageable() {
  const input::InputBinding playerOneLegacy{
      .id = "legacy-p1-scratch",
      .scope = {1, 7},
      .action = {input::LogicalActionKind::Lane, 7},
  };
  const auto playerOneActions = settings_scene::inputActionsForScope(
      {1, 7}, std::span<const input::InputBinding>(&playerOneLegacy, 1));
  const auto playerOneRow = std::ranges::find_if(
      playerOneActions, [&](const auto &definition) {
        return definition.action == playerOneLegacy.action;
      });
  assert(playerOneRow != playerOneActions.end());
  assert(playerOneRow->label.resolve() == "Scratch (legacy digital)");
  assert(!playerOneRow->bindable);

  const input::InputBinding playerTwoLegacy{
      .id = "legacy-p2-scratch",
      .scope = {2, 14},
      .action = {input::LogicalActionKind::Lane, 15},
  };
  const auto playerTwoActions = settings_scene::inputActionsForScope(
      {2, 14}, std::span<const input::InputBinding>(&playerTwoLegacy, 1));
  assert(std::ranges::any_of(playerTwoActions, [&](const auto &definition) {
    return definition.action == playerTwoLegacy.action &&
           definition.label.resolve() == "Scratch (legacy digital)" &&
           !definition.bindable;
  }));

  const auto newProfileActions = settings_scene::inputActionsForScope(
      {1, 7}, std::span<const input::InputBinding>{});
  assert(std::ranges::none_of(newProfileActions, [](const auto &definition) {
    return definition.label.resolve() == "Scratch (legacy digital)";
  }));
}

void testScratchlessInputModesUseIndependentKeyBindings() {
  for (const int mode : {5, 7}) {
    assert(std::ranges::find(settings_scene::kInputKeyModes, -mode) !=
           settings_scene::kInputKeyModes.end());
    for (const int player : {1, 2}) {
      const input::InputScope canonical{player, mode};
      const input::InputScope scratchless{player, -mode};
      assert(settings_scene::inputScopeForSelection(player, -mode) == scratchless);
      assert(scratchless != canonical);
      const input::InputBinding legacy{
          .scope = canonical,
          .action = {input::LogicalActionKind::Lane, player == 1 ? 7 : 15}};
      const auto actions = settings_scene::inputActionsForScope(
          {player, -mode}, std::span<const input::InputBinding>(&legacy, 1));
      assert(std::ranges::count_if(actions, [](const auto &row) {
        return row.action.kind == input::LogicalActionKind::Lane;
      }) == mode);
      assert(std::ranges::none_of(actions, [](const auto &row) {
        return (row.action.kind == input::LogicalActionKind::Lane &&
                (row.action.lane == 7 || row.action.lane == 15));
      }));
      for (const auto kind : {input::LogicalActionKind::ScratchClockwise,
                              input::LogicalActionKind::ScratchCounterClockwise}) {
        assert(std::ranges::any_of(actions, [kind, player](const auto &row) {
          return row.action.kind == kind && row.bindable == (player == 1);
        }));
      }
    }
  }
}

void testInputConflictsUseTheDisplayedPlayerRow() {
  const input::InputBinding saved{.scope = {2, 7}};
  assert(!settings_scene::hasSecondPlayerRows(7, {}));
  assert(settings_scene::hasSecondPlayerRows(7, {&saved, 1}));
  assert(!settings_scene::hasSecondPlayerRows(-7, {&saved, 1}));
  assert(settings_scene::hasSecondPlayerRows(14, {}));
  for (const int mode : settings_scene::kInputKeyModes) {
    const auto rows = settings_scene::inputActionsForScope({2, mode}, {});
    const bool playable = mode == 10 || mode == 14 || mode == 48;
    for (const auto &row : rows) assert(row.bindable == playable);
  }
  auto label = [](int player, int mode, int lane) {
    return settings_scene::inputBindingActionLabel(
        {.scope = {player, mode},
         .action = {input::LogicalActionKind::Lane, lane}}).resolve();
  };
  assert(label(1, 7, 0) == "Lane 1");
  assert(label(2, 14, 8) == "Lane 1");
  assert(label(2, 48, 26) == "Lane 1");
  assert(label(1, 4, 3) == "Lane 3");
  assert(label(1, 8, 7) == "Lane 1");
  assert(label(1, -7, 2) == "Lane 3");
  assert(label(2, 14, 15) == "Scratch (legacy digital)");
}

void testDenseDoublePlaySettingsSplitChartLanesByPlayer() {
  for (const auto scope : {input::InputScope{1, 24}, input::InputScope{1, 48}, input::InputScope{2, 48}}) {
    const auto actions = settings_scene::inputActionsForScope(
        scope, std::span<const input::InputBinding>{});
    std::vector<int> lanes;
    for (const auto &row : actions) {
      if (row.action.kind == input::LogicalActionKind::Lane) {
        assert(row.bindable);
        lanes.push_back(row.action.lane);
      }
    }
    assert(lanes.size() == 26);
    for (int position = 0; position < 26; ++position) {
      assert(lanes[position] == (scope.player == 1 ? position : position + 26));
    }
  }
}

void testGyroscopeSettingsLayoutAndPresentation() {
  const auto wide = settings_scene::resolveGyroscopeSettingsLayout(900, false);
  assert(!wide.stackEditors);
  assert(wide.editorWidth > 0 && wide.editorWidth * 2 <= 900);

  const auto compact =
      settings_scene::resolveGyroscopeSettingsLayout(480, true);
  assert(compact.stackEditors);
  assert(compact.editorWidth == 480);

  const auto narrow =
      settings_scene::resolveGyroscopeSettingsLayout(540, false);
  assert(narrow.stackEditors);
  assert(narrow.editorWidth == 540);

  const auto empty = settings_scene::resolveGyroscopeSettingsLayout(-20, true);
  assert(empty.stackEditors);
  assert(empty.editorWidth == 0);

  assert(settings_scene::deviceClassLabel(input::DeviceClass::Gyroscope).resolve() ==
         "Gyroscope");
  assert(settings_scene::axisControlLabel(input::DeviceClass::Gyroscope, 0,
                                          input::ControlDirection::Positive).resolve() ==
         "Turntable +");
  assert(settings_scene::axisControlLabel(input::DeviceClass::Gyroscope, 0,
                                          input::ControlDirection::Negative).resolve() ==
         "Turntable -");
  assert(settings_scene::axisControlLabel(input::DeviceClass::Joystick, 2,
                                          input::ControlDirection::Any).resolve() ==
         "Axis 2");

  assert(settings_scene::inputDeviceStatusLabel(
             input::InputDeviceStatus::Ready).resolve() == "Ready");
  assert(settings_scene::inputDeviceStatusLabel(
             input::InputDeviceStatus::Calibrating).resolve() == "Calibrating");
  assert(settings_scene::inputDeviceStatusLabel(
             input::InputDeviceStatus::Disconnected).resolve() == "Disconnected");
  assert(settings_scene::inputDeviceStatusLabel(
             input::InputDeviceStatus::Retrying).resolve() == "Retrying");

  assert(player_settings::parseInteger("3") ==
         std::optional<int>{3});
  assert(player_settings::parseInteger("-20") ==
         std::optional<int>{-20});
  assert(!player_settings::parseInteger("").has_value());
  assert(!player_settings::parseInteger("3.0").has_value());
  assert(
      !player_settings::parseInteger("3 degrees").has_value());
  assert(!player_settings::parseInteger("999999999999999999")
              .has_value());

  assert(settings_scene::shouldShowGyroscopeSettingsCard(
      "builtin:gyroscope-turntable"));
  assert(!settings_scene::shouldShowGyroscopeSettingsCard("keyboard"));
  assert(i18n::tr(std::string(settings_scene::kGyroscopeStepAngleLabelKey)) == "Step angle (°)");
  assert(i18n::tr(std::string(settings_scene::kGyroscopeReleaseDelayLabelKey)) == "Release delay (ms)");
  assert(settings_scene::gyroscopeSettingsErrorLabel("").empty());
  assert(settings_scene::gyroscopeSettingsErrorLabel("disk full") ==
         "Not saved: disk full");
}

void testInputSettingsRebuildWaitsForPointerTransaction() {
  settings_scene::InputSettingsRebuildGate gate;
  int queries = 0;
  auto consume = [&](bool active) {
    return gate.consume([&] { ++queries; return active; });
  };
  for (int frame = 0; frame < 100; ++frame) {
    assert(!consume(false));
  }
  assert(gate.request());
  assert(!consume(false));
  assert(queries == 0);
  assert(!gate.request());
  gate.markEventComplete();
  assert(!consume(true));
  assert(!gate.request());
  assert(consume(false));
  assert(!consume(false));
  assert(queries == 2);

  assert(gate.request());
  gate.markEventComplete();
  gate.noticeStateChange();
  assert(consume(false));

  gate.reset();
  gate.prepareForProfileReplacement();
  assert(!consume(true));
  assert(consume(false));
}

void testProfileInlineEditorStaysBoundToItsCard() {
  settings_scene::ProfileInlineEditorState editor;
  editor.beginRename("alpha", "Alpha");
  editor.updateDraft("Renamed Alpha");

  assert(!editor.requestFor("bravo").has_value());
  const auto rename = editor.requestFor("alpha");
  assert(rename.has_value());
  assert(rename->action == settings_scene::ProfileInlineEditAction::Rename);
  assert(rename->profileId == "alpha");
  assert(rename->name == "Renamed Alpha");

  editor.beginDuplicate("bravo", "Bravo");
  const auto duplicate = editor.requestFor("bravo");
  assert(duplicate.has_value());
  assert(duplicate->action ==
         settings_scene::ProfileInlineEditAction::Duplicate);
  assert(duplicate->name == "Bravo Copy");
}

void testProfileInlineEditorClearsWhenUnavailable() {
  settings_scene::ProfileInlineEditorState editor;
  editor.beginRename("alpha", "Alpha");

  editor.clearIfUnavailable(true, true);
  assert(editor.activeFor("alpha"));

  editor.clearIfUnavailable(true, false);
  assert(!editor.active());

  editor.beginDuplicate("bravo", "Bravo");
  editor.clearIfUnavailable(false, true);
  assert(!editor.active());
}

} // namespace

void testConditionalRowsHideRenderingAndLayoutTogether() {
  View root(0, 0, 300, 200);
  root.setFlexDirection(FlexDirection::Column);
  auto *conditional = new View(0, 0, 100, 40);
  auto *following = new View(0, 0, 100, 40);
  root.addView(conditional);
  root.addView(following);
  assert(following->getY() == 40);
  view_visibility::setLayoutVisible(conditional, false);
  assert(!conditional->getVisible());
  assert(following->getY() == 0);
  view_visibility::setLayoutVisible(conditional, true);
  assert(conditional->getVisible());
  assert(following->getY() == 40);
}

int main() {
  testConditionalRowsHideRenderingAndLayoutTogether();
  testVisualMutationsWakeIdlePresentation();
  testThemedStyleAndLayoutReapplicationSettle();
  testPublishedGeometryWakesAfterExternalYogaCalculation();
  testIdleDrawingLeavesServiceTicksAndDeadlinesAlive();
  testBatchedConstructorOwnership();
  testLayoutRecoversAfterCallbackFailure();
  testRetainedRootMotionPreservesYogaAndPendingPublication();
  testRetainedMotionPublishesRawYogaMovementCallbacks();
  testViewSkipsOffscreenPaintingButStillVisitsVisibleChildren();
  testViewSkipsZeroExtentPaintingWithoutVisibleOverflowBounds();
  testViewUsesVisibleOverflowBoundsForOwnPainting();
  testViewRotationTransformsRenderingAndScissor();
  testOverlayPortalDispatchesPresentedViewsAboveContent();
  testRankingModalPanelStaysCenteredInsideSafeArea();
  testRankingJudgementColumnsUseOneSharedMeasurement();
  testRankingDetailLampShrinksInsideCompactMetricCard();
  testBlockingOverlayStopsAllInteractiveEvents();
  testInputSettingsLayoutPolicy();
  testInputBindingEditorCapabilitiesMatchControlSemantics();
  testInputBindingEditorStaysInsidePaddedActionGroup();
  testLegacyDigitalScratchBindingsRemainManageable();
  testScratchlessInputModesUseIndependentKeyBindings();
  testInputConflictsUseTheDisplayedPlayerRow();
  testDenseDoublePlaySettingsSplitChartLanesByPlayer();
  testGyroscopeSettingsLayoutAndPresentation();
  testInputSettingsRebuildWaitsForPointerTransaction();
  testProfileInlineEditorStaysBoundToItsCard();
  testProfileInlineEditorClearsWhenUnavailable();
  bool deferredRan = false;
  View::deferAfterEvent([&]() { deferredRan = true; });
  assert(!deferredRan);
  View::dispatchDeferredEventCallbacks();
  assert(deferredRan);
  bool nestedDeferredRan = false;
  View::deferAfterEvent([&]() {
    View::deferAfterEvent([&]() { nestedDeferredRan = true; });
  });
  View::dispatchDeferredEventCallbacks();
  assert(!nestedDeferredRan);
  View::dispatchDeferredEventCallbacks();
  assert(nestedDeferredRan);

  View root(0, 0, 300, 100);
  root.setFlexDirection(FlexDirection::Row);
  root.setAlignItems(YGAlignFlexStart);

  auto *first = new View();
  first->setWidth(40.0f)->setHeight(20.0f);
  auto *second = new View();
  second->setWidth(40.0f)->setHeight(20.0f);

  root.addView(first);
  root.addView(second);
  assert(second->getX() == 40);

  first->setWidth(80.0f);
  assert(second->getX() == 80);

  second->setDisplay(YGDisplayNone);
  assert(first->getWidth() == 80);

  second->setDisplay(YGDisplayFlex);
  assert(second->getX() == 80);

  testWrappedGridRowsKeepColumnMeasurements();
  testSiblingInsertionPreservesLayoutAndZOrders();
  testMovingAViewPreservesOwnershipAndLayout();
  testCompactResultVisualRowFitsActions();
  testCompactIrFailureStatusPreservesResultActions();

  return 0;
}
