#pragma once

#include <SDL3/SDL.h>
#include <yoga/Yoga.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>
#include "../rendering/common.h"
#include "../rendering/UiBatchRenderer.h"
#include "../rendering/ShaderManager.h"
#include "../rendering/UniformCache.h"
#include "../rendering/Color.h"
#include "../RAII.h"
#include "../ui/PresentationSchedule.h"
#include "../input/NavigationAction.h"
#include "TextHoverCursor.h"
#include "bgfx/bgfx.h"
#include "bgfx/defines.h"

namespace ui_theme {
struct ShadowSpec;
}

enum class Edge {
  Left = YGEdgeLeft,
  Top = YGEdgeTop,
  Right = YGEdgeRight,
  Bottom = YGEdgeBottom,
  Start = YGEdgeStart,
  End = YGEdgeEnd,
  All = YGEdgeAll
};

enum class FlexDirection {
  Row = YGFlexDirectionRow,
  Column = YGFlexDirectionColumn,
  RowReverse = YGFlexDirectionRowReverse,
  ColumnReverse = YGFlexDirectionColumnReverse
};
struct Scissor {
  int x, y, width, height;
};
struct RenderContext {
  struct Point {
    float x = 0.0f;
    float y = 0.0f;
  };

  RenderContext() {
    scissorStack.reserve(16);
    transformStack.reserve(16);
    refreshTransformMatrix();
  }
  explicit RenderContext(rendering::UiBatchRenderer &renderer)
      : RenderContext() {
    uiBatch = &renderer;
  }
  Scissor scissor = {0, 0, -1, -1};
  std::vector<Scissor> scissorStack;

  bool appendUiColor(std::span<const rendering::PosColorVertex> vertices,
                     std::span<const std::uint16_t> indices,
                     const rendering::UiBatchState &state) const {
    if (uiBatch != nullptr) {
      if (opacity < 1.0f) {
        std::vector<rendering::PosColorVertex> faded(vertices.begin(),
                                                    vertices.end());
        for (auto &vertex : faded) {
          const auto alpha = static_cast<std::uint32_t>(
              static_cast<float>(vertex.abgr >> 24U) * opacity);
          vertex.abgr = (vertex.abgr & 0x00ffffffU) | (alpha << 24U);
        }
        return uiBatch->appendColor(faded, indices, state);
      }
      return uiBatch->appendColor(vertices, indices, state);
    }
    return false;
  }

  bool appendUiTextured(
      std::span<const rendering::PosTexCoord0Vertex> vertices,
      std::span<const std::uint16_t> indices,
      const rendering::UiBatchState &state) const {
    if (uiBatch != nullptr) {
      if (opacity < 1.0f) {
        auto faded = state;
        auto &shaders = rendering::ShaderManager::getInstance();
        if (state.program.idx == shaders.getProgram(SHADER_TEXT).idx) {
          faded.program = shaders.getProgram("vs_skin_quad.bin",
                                              "fs_skin_quad.bin");
          faded.textureOpacity *= opacity;
          // UI textures use ordinary sampling regardless of the last skin
          // draw's filter uniform.
          faded.uniforms[0] = {
              .handle = rendering::UniformCache::getInstance().getVec4(
                  "u_skinSampling"),
              .value = {0.0f, 0.0f, 0.0f, 0.0f}};
          faded.uniformCount = 1;
        } else if (state.program.idx ==
                   shaders.getProgram(SHADER_UI_SHADOW).idx) {
          faded.uniforms[0].value[3] *= opacity;
        } else if (state.program.idx ==
                   shaders.getProgram("vs_text.bin", "fs_image_fade.bin").idx) {
          // ImageView's directional UV progress p is in [0, 1]. Its alpha
          // multiplier is 1-s+s*p. Fold opacity c into the existing shader:
          // s'=1-c+c*s, p'=c*s*p/s', so 1-s'+s'*p'=c*(1-s+s*p).
          auto &params = faded.uniforms[0].value;
          const float strength = params[3];
          const float fadedStrength = 1.0f - opacity + opacity * strength;
          const float progressScale = opacity * strength / fadedStrength;
          for (std::size_t i = 0; i < 3; ++i) {
            params[i] *= progressScale;
          }
          params[3] = fadedStrength;
        }
        return uiBatch->appendTextured(vertices, indices, faded);
      }
      return uiBatch->appendTextured(vertices, indices, state);
    }
    return false;
  }

  void flushUiBatch() noexcept {
    if (uiBatch != nullptr) {
      uiBatch->flush();
    }
  }

  // Retained shaders receive inherited opacity explicitly in their uniforms.
  [[nodiscard]] float getOpacity() const noexcept { return opacity; }
  bool submitUiRetained(const std::shared_ptr<const rendering::UiRetainedGeometry> &geometry,
                        const rendering::UiBatchState &state) const noexcept {
    return uiBatch && uiBatch->submitRetained(geometry, state);
  }

  [[nodiscard]] rendering::UiBatchState
  makeUiBatchState(bgfx::ProgramHandle program, std::uint64_t state) const {
    rendering::UiBatchState result{.program = program, .state = state};
    if (scissor.width >= 0 && scissor.height >= 0) {
      result.scissor = {.x = scissor.x,
                        .y = scissor.y,
                        .width = scissor.width,
                        .height = scissor.height};
    }
    if (const float *matrix = getTransformMatrix(); matrix != nullptr) {
      std::array<float, 16> transform;
      std::copy_n(matrix, transform.size(), transform.begin());
      result.transform = transform;
    }
    return result;
  }

  struct UiBatchScope {
    explicit UiBatchScope(RenderContext &context) noexcept : context(context) {
      if (context.uiBatchDepth++ == 0 && context.uiBatch != nullptr) {
        context.uiBatch->begin();
      }
    }
    ~UiBatchScope() {
      if (context.uiBatchDepth == 0) {
        return;
      }
      if (--context.uiBatchDepth == 0 && context.uiBatch != nullptr) {
        context.uiBatch->end();
      }
    }

    UiBatchScope(const UiBatchScope &) = delete;
    UiBatchScope &operator=(const UiBatchScope &) = delete;

  private:
    RenderContext &context;
  };

  struct OpacityScope {
    OpacityScope(RenderContext &context, float value) noexcept
        : context(context), previous(context.opacity) {
      context.opacity *= std::clamp(value, 0.0f, 1.0f);
    }
    ~OpacityScope() { context.opacity = previous; }
    OpacityScope(const OpacityScope &) = delete;
    OpacityScope &operator=(const OpacityScope &) = delete;

  private:
    RenderContext &context;
    float previous;
  };

  inline void pushScissor(int x, int y, int width, int height) {
    scissorStack.push_back(scissor);
    if (!transformStack.empty()) {
      const Point topLeft = transformPoint(static_cast<float>(x),
                                           static_cast<float>(y));
      const Point topRight = transformPoint(static_cast<float>(x + width),
                                            static_cast<float>(y));
      const Point bottomRight =
          transformPoint(static_cast<float>(x + width),
                         static_cast<float>(y + height));
      const Point bottomLeft = transformPoint(static_cast<float>(x),
                                              static_cast<float>(y + height));
      const float minX =
          std::min({topLeft.x, topRight.x, bottomRight.x, bottomLeft.x});
      const float minY =
          std::min({topLeft.y, topRight.y, bottomRight.y, bottomLeft.y});
      const float maxX =
          std::max({topLeft.x, topRight.x, bottomRight.x, bottomLeft.x});
      const float maxY =
          std::max({topLeft.y, topRight.y, bottomRight.y, bottomLeft.y});
      x = static_cast<int>(std::floor(minX));
      y = static_cast<int>(std::floor(minY));
      width = std::max(0, static_cast<int>(std::ceil(maxX)) - x);
      height = std::max(0, static_cast<int>(std::ceil(maxY)) - y);
    }
    if (scissor.width < 0 || scissor.height < 0) {
      scissor = {x, y, width, height};
      return;
    }
    int left = std::max(scissor.x, x);
    int top = std::max(scissor.y, y);
    int right = std::min(scissor.x + scissor.width, x + width);
    int bottom = std::min(scissor.y + scissor.height, y + height);
    scissor = {left, top, std::max(0, right - left), std::max(0, bottom - top)};
  }

  inline void popScissor() {
    if (scissorStack.empty()) {
      return;
    }
    scissor = scissorStack.back();
    scissorStack.pop_back();
  }

  inline void pushRotation(float degrees, float centerX, float centerY) {
    transformStack.push_back(transform);
    const float radians = degrees * 3.14159265358979323846f / 180.0f;
    float cosine = std::cos(radians);
    float sine = std::sin(radians);
    if (std::abs(cosine) < 0.000001f) {
      cosine = 0.0f;
    }
    if (std::abs(sine) < 0.000001f) {
      sine = 0.0f;
    }

    const Transform local{
        .a = cosine,
        .b = sine,
        .c = -sine,
        .d = cosine,
        .tx = centerX - cosine * centerX + sine * centerY,
        .ty = centerY - sine * centerX - cosine * centerY,
    };
    transform = compose(transform, local);
    refreshTransformMatrix();
  }

  inline void popTransform() {
    if (transformStack.empty()) {
      return;
    }
    transform = transformStack.back();
    transformStack.pop_back();
    refreshTransformMatrix();
  }

  [[nodiscard]] inline Point transformPoint(float x, float y) const {
    return {.x = transform.a * x + transform.c * y + transform.tx,
            .y = transform.b * x + transform.d * y + transform.ty};
  }

  [[nodiscard]] inline bool boundsIntersectScissor(float x, float y,
                                                    float width,
                                                    float height) const {
    if (scissor.width < 0 || scissor.height < 0) {
      return true;
    }
    if (scissor.width == 0 || scissor.height == 0) {
      return false;
    }
    if (width <= 0.0f || height <= 0.0f) {
      return false;
    }
    if (transformStack.empty()) {
      return x + width > static_cast<float>(scissor.x) &&
             x < static_cast<float>(scissor.x + scissor.width) &&
             y + height > static_cast<float>(scissor.y) &&
             y < static_cast<float>(scissor.y + scissor.height);
    }

    const Point topLeft = transformPoint(x, y);
    const Point topRight = transformPoint(x + width, y);
    const Point bottomRight = transformPoint(x + width, y + height);
    const Point bottomLeft = transformPoint(x, y + height);
    const float minX =
        std::min({topLeft.x, topRight.x, bottomRight.x, bottomLeft.x});
    const float minY =
        std::min({topLeft.y, topRight.y, bottomRight.y, bottomLeft.y});
    const float maxX =
        std::max({topLeft.x, topRight.x, bottomRight.x, bottomLeft.x});
    const float maxY =
        std::max({topLeft.y, topRight.y, bottomRight.y, bottomLeft.y});
    return maxX > static_cast<float>(scissor.x) &&
           minX < static_cast<float>(scissor.x + scissor.width) &&
           maxY > static_cast<float>(scissor.y) &&
           minY < static_cast<float>(scissor.y + scissor.height);
  }

  inline void applyTransform() const {
    if (!transformStack.empty()) {
      bgfx::setTransform(transformMatrix.data());
    }
  }

  [[nodiscard]] inline const float *getTransformMatrix() const {
    return transformStack.empty() ? nullptr : transformMatrix.data();
  }

private:
  struct Transform {
    float a = 1.0f;
    float b = 0.0f;
    float c = 0.0f;
    float d = 1.0f;
    float tx = 0.0f;
    float ty = 0.0f;
  };

  static inline Transform compose(const Transform &outer,
                                  const Transform &inner) {
    return {
        .a = outer.a * inner.a + outer.c * inner.b,
        .b = outer.b * inner.a + outer.d * inner.b,
        .c = outer.a * inner.c + outer.c * inner.d,
        .d = outer.b * inner.c + outer.d * inner.d,
        .tx = outer.a * inner.tx + outer.c * inner.ty + outer.tx,
        .ty = outer.b * inner.tx + outer.d * inner.ty + outer.ty,
    };
  }

  inline void refreshTransformMatrix() {
    transformMatrix = {
        transform.a,  transform.b, 0.0f, 0.0f,
        transform.c,  transform.d, 0.0f, 0.0f,
        0.0f,         0.0f,        1.0f, 0.0f,
        transform.tx, transform.ty, 0.0f, 1.0f,
    };
  }

  Transform transform;
  std::vector<Transform> transformStack;
  std::array<float, 16> transformMatrix{};
  rendering::UiBatchRenderer *uiBatch = nullptr;
  std::size_t uiBatchDepth = 0;
  float opacity = 1.0f;
};

struct ScissorScope {
  explicit ScissorScope(RenderContext &context, int x, int y, int width,
                        int height)
      : context(context) {
    context.pushScissor(x, y, width, height);
  }
  ~ScissorScope() { context.popScissor(); }

private:
  RenderContext &context;
};

struct RenderTransformScope {
  RenderTransformScope(RenderContext &context, float degrees, float centerX,
                       float centerY)
      : context(context) {
    active = std::abs(degrees) > 0.000001f;
    if (active) {
      context.pushRotation(degrees, centerX, centerY);
    }
  }
  ~RenderTransformScope() {
    if (active) {
      context.popTransform();
    }
  }

private:
  RenderContext &context;
  bool active = false;
};

class View {
protected:
  // Navigation can synchronously destroy the dispatching view. Keep the
  // lifetime check on the caller's stack, without allocating per event/view.
  class EventDispatchLifetime {
    friend class View;
  public:
    explicit EventDispatchLifetime(View &view)
        : view_(&view), previous_(view.activeEventDispatch_) {
      view.activeEventDispatch_ = this;
    }
    ~EventDispatchLifetime() {
      if (view_ != nullptr) view_->activeEventDispatch_ = previous_;
    }
    EventDispatchLifetime(const EventDispatchLifetime &) = delete;
    EventDispatchLifetime &operator=(const EventDispatchLifetime &) = delete;
    bool alive() const { return view_ != nullptr; }
  private:
    View *view_;
    EventDispatchLifetime *previous_;
  };

private:
  EventDispatchLifetime *activeEventDispatch_ = nullptr;

public:
  using ThemeColorProvider = std::function<Color()>;

  struct RenderBounds {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
  };

  struct LayoutBatchScope {
    LayoutBatchScope() { View::beginLayoutBatch(); }
    ~LayoutBatchScope() { View::endLayoutBatch(); }
  };

  inline View(int x, int y, int width, int height) : isVisible(true) {
    dbgColor = {static_cast<uint8_t>(rand() % 256),
                static_cast<uint8_t>(rand() % 256),
                static_cast<uint8_t>(rand() % 256), 64};
    UniqueResource<YGNode, YGNodeFree> pendingNode(YGNodeNew());
    node = pendingNode.get();
    YGNodeStyleSetPosition(node, YGEdgeLeft, x);
    YGNodeStyleSetPosition(node, YGEdgeTop, y);
    YGNodeStyleSetWidth(node, width);
    YGNodeStyleSetHeight(node, height);
    YGNodeSetContext(node, this);
    applyYogaLayout();
    pendingNode.release();
  }
  inline View() : isVisible(true) {
    dbgColor = {static_cast<uint8_t>(rand() % 256),
                static_cast<uint8_t>(rand() % 256),
                static_cast<uint8_t>(rand() % 256), 64};
    UniqueResource<YGNode, YGNodeFree> pendingNode(YGNodeNew());
    node = pendingNode.get();
    YGNodeSetContext(node, this);
    applyYogaLayout();
    pendingNode.release();
  }

  View(const View &) = delete;
  View &operator=(const View &) = delete;
  View(View &&) = delete;
  View &operator=(View &&) = delete;

  virtual ~View() {
    if (focus_) focus_->view = nullptr;
    for (auto *dispatch = activeEventDispatch_; dispatch != nullptr;
         dispatch = dispatch->previous_) {
      dispatch->view_ = nullptr;
    }
    dirtyRoots.erase(this);
    for (auto *view : children) {
      dirtyRoots.erase(view);
      if (node != nullptr && view != nullptr && view->node != nullptr) {
        YGNodeRemoveChild(node, view->node);
      }
      if (view != nullptr) {
        view->parent = nullptr;
        delete view;
      }
    }
    children.clear();
    if (node != nullptr) {
      YGNodeFree(node);
      node = nullptr;
    }
  }

  void render(RenderContext &context) {
    if (!isVisible)
      return;
    sortChildrenIfNeeded();
    RenderContext::OpacityScope opacityScope(context, renderOpacity());
    RenderTransformScope transformScope(
        context, rotationDegrees,
        static_cast<float>(getX()) + static_cast<float>(getWidth()) * 0.5f,
        static_cast<float>(getY()) + static_cast<float>(getHeight()) * 0.5f);
    const RenderBounds bounds = renderingBounds();
    const bool selfIntersectsScissor = context.boundsIntersectScissor(
        bounds.x, bounds.y, bounds.width, bounds.height);
    if (selfIntersectsScissor) {
#if DEBUG
      if (drawBoundingBox) {
        float x = getX();
        float y = getY();
        float width = getWidth();
        float height = getHeight();
        uint32_t abgr = dbgColor.toABGR();
        const std::array vertices = {
            rendering::PosColorVertex{x, y, 0.0f, abgr},
            rendering::PosColorVertex{x + width, y, 0.0f, abgr},
            rendering::PosColorVertex{x + width, y + height, 0.0f, abgr},
            rendering::PosColorVertex{x, y + height, 0.0f, abgr}};
        constexpr std::array<uint16_t, 6> indices = {0, 1, 2, 2, 3, 0};
        static const bgfx::ProgramHandle kSimpleProgram =
            rendering::ShaderManager::getInstance().getProgram(SHADER_SIMPLE);
        context.appendUiColor(
            vertices, indices,
            context.makeUiBatchState(
                kSimpleProgram, BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA |
                                    BGFX_STATE_MSAA));
      }
#endif
      renderBoxDecoration(context);
      const bool uiBatchBoundary = requiresUiBatchBoundary();
      if (uiBatchBoundary) {
        context.flushUiBatch();
      }
      renderImpl(context);
      if (uiBatchBoundary) {
        context.flushUiBatch();
      }
    }
    // Children can be absolutely positioned outside their layout parent's
    // bounds, so cull only this view's own drawing work.
    for (auto view : children) {
      view->render(context);
    }
    if (selfIntersectsScissor && hasKeyboardFocus()) renderFocus(context, *this);
  }
  bool handleEvents(SDL_Event &event) {
    TextHoverCursorScope hover(event);
    if (!isVisible) {
      return true;
    }
    EventDispatchLifetime lifetime(*this);
    if (event.type == SDL_EVENT_FINGER_CANCELED) notifyPointerEventConsumed(event);
    sortChildrenIfNeeded();
    if (!shouldHandleChildEvents()) {
      return handleEventsImpl(event);
    }
    // Let top-most children handle first.
    for (auto it = children.rbegin(); it != children.rend(); ++it) {
      View *handled = *it;
      const bool propagate = handled->handleEvents(event);
      if (!lifetime.alive()) return false;
      if (!propagate) {
        // Covered siblings still need to finish pointer state, without
        // receiving the event as an actionable click or touch release.
        // A click listener can append views, invalidating the old iterator.
        const auto current =
            std::find(children.rbegin(), children.rend(), handled);
        if (current != children.rend()) {
          for (auto covered = current + 1; covered != children.rend();
               ++covered) {
            (*covered)->notifyPointerEventConsumed(event);
          }
        }
        onPointerEventConsumed(event);
        return false;
      }
    }
    return handleEventsImpl(event);
  }

  void notifyPointerEventConsumed(const SDL_Event &event) {
    if (event.type != SDL_EVENT_MOUSE_MOTION && event.type != SDL_EVENT_MOUSE_BUTTON_UP &&
        event.type != SDL_EVENT_FINGER_UP && event.type != SDL_EVENT_FINGER_CANCELED) {
      return;
    }
    for (auto *child : children) {
      child->notifyPointerEventConsumed(event);
    }
    onPointerEventConsumed(event);
  }

  // Lost input history has no reliable pointer ID. Cancel every capture,
  // including hidden children, without dispatching release/click callbacks.
  void cancelPointerInput() {
    for (auto *child : children) child->cancelPointerInput();
    onPointerInputCancelled();
  }

  using TemporaryEventListener = std::function<void(SDL_Event &)>;
  static uint64_t addTemporaryEventListener(TemporaryEventListener listener);
  static void removeTemporaryEventListener(uint64_t listenerId);
  static void dispatchTemporaryEventListeners(SDL_Event &event);
  static void deferAfterEvent(std::function<void()> callback);
  static void dispatchDeferredEventCallbacks();

  virtual inline void onLayout() {};

  inline void setSize(int newWidth, int newHeight) {
    const float width = YGNodeLayoutGetWidth(node);
    const float height = YGNodeLayoutGetHeight(node);
    const bool isResized =
        !std::isfinite(width) || !std::isfinite(height) ||
        std::abs(width - static_cast<float>(newWidth)) > 0.1f ||
        std::abs(height - static_cast<float>(newHeight)) > 0.1f;

    YGNodeStyleSetWidth(node, newWidth);
    YGNodeStyleSetHeight(node, newHeight);

    if (isResized || YGNodeIsDirty(node)) {
      requestLayout();
    }
  }

  inline void setVisible(bool visible) {
    if (isVisible == visible) return;
    isVisible = visible;
    // Hidden subtrees will no longer see the matching release.
    if (!visible) cancelPointerInput();
    ui::invalidate();
  }
  [[nodiscard]] inline bool getVisible() const { return isVisible; }
  // Explicit orders precede automatic ones. Ties and unassigned controls
  // follow the current on-screen geometry, independent of insertion order.
  void setFocusOrder(std::optional<int> order) { focusBinding().order = order; }
  void setDefaultFocus(bool value = true) { focusBinding().initial = value; }
  void setBackAction(bool value = true) { focusBinding().backAction = value; }
  void requestFocus() { focusBinding().requested = true; }
  void setFocusScope(bool value = true) { focusBinding().scope = value; }
  void setOnNavigationBack(std::function<void()> callback) {
    focusBinding().back = std::move(callback);
  }
  // Extensions run from the focused control out to the current scope. Return
  // false to leave an action to the next extension or the shared navigator.
  using NavigationExtension = std::function<bool(NavigationAction, int, View *)>;
  using ShortcutExtension = std::function<bool(const NavigationShortcut &, View *)>;
  using NavigationHandler = std::variant<NavigationExtension, ShortcutExtension>;
  std::uint64_t addNavigationExtension(NavigationHandler handler) {
    auto &binding = focusBinding();
    const auto token = ++binding.nextExtension;
    binding.extensions.emplace_back(token, std::make_shared<NavigationHandler>(std::move(handler)));
    return token;
  }
  void removeNavigationExtension(std::uint64_t token) {
    if (focus_) std::erase_if(focus_->extensions, [token](const auto &entry) { return entry.first == token; });
  }
  void setOnFocusChanged(std::function<void(bool)> callback) {
    focusBinding().changed = std::move(callback);
  }
  [[nodiscard]] bool hasKeyboardFocus() const { return focus_ && focus_->focused; }
  [[nodiscard]] virtual bool isFocusable() const { return false; }
  [[nodiscard]] virtual bool isFocusScope() const { return focus_ && focus_->scope; }
  [[nodiscard]] virtual bool isEditingText() const { return false; }
  [[nodiscard]] virtual bool hasComposition() const { return false; }
  virtual bool navigate(NavigationAction, int) { return false; }
  virtual void visitNavigationChildren(const std::function<void(View *)> &visit) {
    if (!shouldHandleChildEvents()) return;
    sortChildrenIfNeeded();
    for (auto *child : children) visit(child);
  }
  inline void setZIndex(int zIndex) {
    if (this->zIndex == zIndex) return;
    this->zIndex = zIndex;
    ui::invalidate();
    if (parent != nullptr) {
      parent->markChildrenOrderDirty();
    }
  }
  [[nodiscard]] inline int getZIndex() const { return zIndex; }
  inline void setPosition(
      int newX, int newY,
      YGPositionType positionType = YGPositionType::YGPositionTypeRelative) {
    YGNodeStyleSetPositionType(node, positionType);
    YGNodeStyleSetPosition(node, YGEdgeLeft, newX);
    YGNodeStyleSetPosition(node, YGEdgeTop, newY);

    requestLayoutIfDirty();
  }
  // Use for absolute-positioned views to avoid full layout recalculation.
  inline void setPositionNoLayout(
      int newX, int newY,
      YGPositionType positionType = YGPositionType::YGPositionTypeAbsolute) {
    YGNodeStyleSetPositionType(node, positionType);
    YGNodeStyleSetPosition(node, YGEdgeLeft, newX);
    YGNodeStyleSetPosition(node, YGEdgeTop, newY);
    const int oldAbsX = absoluteX;
    const int oldAbsY = absoluteY;
    if (parent != nullptr) {
      absoluteX = parent->absoluteX + newX;
      absoluteY = parent->absoluteY + newY;
    } else {
      absoluteX = newX;
      absoluteY = newY;
    }
    const int dx = absoluteX - oldAbsX;
    const int dy = absoluteY - oldAbsY;
    if (dx != 0 || dy != 0) ui::invalidate();
    updateChildrenAbsolute(dx, dy);
    onMove(newX, newY);
  }
  // Standalone recycler rows can retain published descendant geometry when
  // only their origin changes. Synchronize Yoga's cached root position too:
  // leaving it dirty would hide subsequent content invalidation. Never consume
  // pending layout work or skip externally calculated, unpublished geometry.
  inline void setRootPositionRetainingLayout(int newX, int newY) {
    if (parent != nullptr || YGNodeGetParent(node) != nullptr ||
        YGNodeIsDirty(node) || dirtyRoots.count(this) != 0 ||
        !hasPublishedLayoutTree() ||
        YGNodeStyleGetPositionType(node) != YGPositionTypeAbsolute) {
      setPositionNoLayout(newX, newY);
      requestLayout();
      return;
    }
    YGNodeStyleSetPosition(node, YGEdgeLeft, newX);
    YGNodeStyleSetPosition(node, YGEdgeTop, newY);
    YGNodeCalculateLayout(node, YGUndefined, YGUndefined, YGDirectionLTR);
    // Use Yoga's position (including root margins), just as full publication
    // does. Run callbacks afterward so their invalidations are preserved.
    const int dx = static_cast<int>(YGNodeLayoutGetLeft(node)) - absoluteX;
    const int dy = static_cast<int>(YGNodeLayoutGetTop(node)) - absoluteY;
    absoluteX += dx;
    absoluteY += dy;
    publishedLayoutLeft = YGNodeLayoutGetLeft(node);
    publishedLayoutTop = YGNodeLayoutGetTop(node);
    if (dx != 0 || dy != 0) ui::invalidate();
    updateChildrenAbsolute(dx, dy);
    onMove(YGNodeLayoutGetLeft(node), YGNodeLayoutGetTop(node));
    // Raw Yoga setters in movement callbacks do not enqueue View work, even
    // when a callback calculates Yoga and leaves clean, unpublished geometry.
    // Request publication through the existing queue/enclosing motion batch.
    if (YGNodeIsDirty(node) || !hasPublishedLayoutTree()) {
      requestLayout();
    }
  }
  [[nodiscard]] inline int getX() const { return absoluteX; }
  [[nodiscard]] inline int getY() const { return absoluteY; }
  [[nodiscard]] inline int getWidth() const {
    return YGNodeLayoutGetWidth(node);
  }
  [[nodiscard]] inline int getHeight() const {
    return YGNodeLayoutGetHeight(node);
  }
  [[nodiscard]] inline int getContentX() const {
    return getX() + getLayoutInset(YGEdgeLeft);
  }
  [[nodiscard]] inline int getContentY() const {
    return getY() + getLayoutInset(YGEdgeTop);
  }
  [[nodiscard]] inline int getContentWidth() const {
    return std::max(0, getWidth() - getLayoutInset(YGEdgeLeft) -
                           getLayoutInset(YGEdgeRight));
  }
  [[nodiscard]] inline int getContentHeight() const {
    return std::max(0, getHeight() - getLayoutInset(YGEdgeTop) -
                           getLayoutInset(YGEdgeBottom));
  }

  virtual void onSelected() {}
  virtual void onUnselected() {}

  View *setWidth(float width);
  View *setWidthPercent(float widthPercent);
  View *setHeight(float height);
  View *setMinWidth(float minWidth);
  View *setMinHeight(float minHeight);
  View *setFlex(float flex);
  View *setFlexGrow(float flexGrow);
  View *setFlexBasis(float flexBasis);
  View *setFlexWrap(YGWrap flexWrap);
  View *setFlexShrink(float flexShrink);
  View *setMargin(Edge edge, float margin);
  View *setPadding(Edge edge, float padding);
  View *setPosition(Edge edge, float position);
  View *setPositionType(YGPositionType positionType);
  View *setAlignItems(YGAlign align);
  View *setAlignSelf(YGAlign align);
  View *setAlignContent(YGAlign align);
  View *setJustifyContent(YGJustify justify);
  View *setFlexDirection(FlexDirection direction);
  View *setGap(YGGutter gutter, float gap);
  View *setGap(float gap);
  View *setDirection(YGDirection direction);
  View *setDisplay(YGDisplay display);
  View *setBackgroundColor(const Color &color);
  View *setThemedBackgroundColor(ThemeColorProvider provider);
  View *setBackgroundGradient(const Color &topColor, const Color &bottomColor);
  View *clearBackgroundColor();
  View *setCornerRadius(float radius);
  [[nodiscard]] float getCornerRadius() const { return cornerRadius; }
  View *setRotationDegrees(float degrees) {
    const float normalized = std::isfinite(degrees) ? std::fmod(degrees, 360.0f)
                                                   : 0.0f;
    if (rotationDegrees != normalized) ui::invalidate();
    rotationDegrees = normalized;
    return this;
  }
  [[nodiscard]] float getRotationDegrees() const { return rotationDegrees; }
  // Descendant text keeps its intrinsic size for layout, then fits its drawing
  // into the allocated content frames. Manually owned roots can opt in too.
  View *setAutoFitText(bool enabled) {
    if (autoFitText != enabled) ui::invalidate();
    autoFitText = enabled;
    return this;
  }
  View *setShadow(const Color &color, int offsetX, int offsetY, int spread);
  View *setShadow(const Color &color, const ui_theme::ShadowSpec &shadow);
  View *setThemedShadow(ThemeColorProvider provider, int offsetX, int offsetY,
                        int spread);
  View *setThemedShadow(ThemeColorProvider provider,
                        const ui_theme::ShadowSpec &shadow);
  View *clearShadow();
  View *setBorderColor(const Color &color);
  View *setThemedBorderColor(ThemeColorProvider provider);
  View *clearBorderColor();
  View *setBorderWidth(int width);
  View *addView(View *view);
  // Transfer an attached view without replacing its state or ownership.
  bool moveTo(View &newParent);
  View *insertViewBefore(View *view, const View *sibling);
  View *clearChildren();
  YGNodeRef getNode() const { return node; }
  // This collection may be z-sorted for render/event dispatch. It is not a
  // stable Yoga layout-order index; use sibling identity for layout insertion.
  std::vector<View *> &getChildren() { return children; }
  void setName(const std::string &name) { this->name = name; }
  const std::string &getName() const { return name; }
  View *findViewByName(const std::string &name);

  bool drawBoundingBox = false;
  void applyYogaLayout();
  void applyYogaLayoutFromRoot();
  virtual void propagateThemeChange();
  virtual void propagateLanguageChange();
  static void beginLayoutBatch() { ++layoutBatchDepth; }
  static void endLayoutBatch() {
    if (layoutBatchDepth == 0) {
      return;
    }
    --layoutBatchDepth;
    if (layoutBatchDepth == 0) {
      flushLayoutBatches();
    }
  }

protected:
  static void renderFocus(const RenderContext &context, const View &control);
  [[nodiscard]] bool isAdjusting() const { return focus_ && focus_->adjusting; }
  void setAdjusting(bool value) {
    if (value == isAdjusting()) return;
    focusBinding().adjusting = value;
    ui::invalidate();
  }
  [[nodiscard]] virtual float renderOpacity() const noexcept { return 1.0f; }
  [[nodiscard]] virtual bool shouldHandleChildEvents() const noexcept {
    return true;
  }
  [[nodiscard]] std::optional<RenderBounds> textFitBounds() const;
  [[nodiscard]] virtual RenderBounds renderingBounds() const {
    return {.x = static_cast<float>(getX()),
            .y = static_cast<float>(getY()),
            .width = static_cast<float>(getWidth()),
            .height = static_cast<float>(getHeight())};
  }
  [[nodiscard]] virtual bool requiresUiBatchBoundary() const noexcept {
    return false;
  }
  virtual void renderImpl(RenderContext &context) {};
  virtual inline bool handleEventsImpl(SDL_Event &event) { return true; };
  virtual void onPointerEventConsumed(const SDL_Event &event) {}
  virtual void onPointerInputCancelled() {}
  virtual void onThemeChanged();
  virtual void onLanguageChanged();
  // onResize
  virtual void onResize(int newWidth, int newHeight) {}
  // onMove
  virtual void onMove(int newX, int newY) {}

private:
  friend class FocusNavigation;
  // Allocated only for controls that participate. Navigators keep weak links
  // so rebuilding a panel or destroying a scene cannot leave a live target.
  struct FocusBinding {
    View *view = nullptr;
    std::optional<int> order;
    bool initial = false;
    bool backAction = false;
    bool requested = false;
    bool scope = false;
    bool focused = false;
    bool adjusting = false;
    std::function<void()> back;
    std::function<void(bool)> changed;
    std::uint64_t nextExtension = 0;
    std::vector<std::pair<std::uint64_t, std::shared_ptr<NavigationHandler>>> extensions;
  };
  std::shared_ptr<FocusBinding> focus_;
  FocusBinding &focusBinding() {
    if (!focus_) {
      focus_ = std::make_shared<FocusBinding>();
      focus_->view = this;
    }
    return *focus_;
  }
  View *insertViewAtLayoutIndex(View *view, std::size_t layoutIndex);
  void refreshInsertionOrderFromLayout();
  void renderBoxDecoration(RenderContext &context) const;
  [[nodiscard]] int getLayoutInset(YGEdge edge) const {
    return (hasBorder ? std::max(0, borderWidth) : 0) + getStoredPadding(edge);
  }
  [[nodiscard]] int getStoredPadding(YGEdge edge) const {
    switch (edge) {
    case YGEdgeLeft:
    case YGEdgeStart:
      return paddingLeft;
    case YGEdgeTop:
      return paddingTop;
    case YGEdgeRight:
    case YGEdgeEnd:
      return paddingRight;
    case YGEdgeBottom:
      return paddingBottom;
    default:
      return 0;
    }
  }
  void updateStoredPadding(Edge edge, float padding) {
    const int value =
        std::max(0, static_cast<int>(std::round(std::max(0.0f, padding))));
    switch (edge) {
    case Edge::Left:
    case Edge::Start:
      paddingLeft = value;
      break;
    case Edge::Top:
      paddingTop = value;
      break;
    case Edge::Right:
    case Edge::End:
      paddingRight = value;
      break;
    case Edge::Bottom:
      paddingBottom = value;
      break;
    case Edge::All:
      paddingLeft = value;
      paddingTop = value;
      paddingRight = value;
      paddingBottom = value;
      break;
    }
  }
  void syncYogaBorderWidth() {
    YGNodeStyleSetBorder(
        node, YGEdgeAll,
        hasBorder ? static_cast<float>(std::max(0, borderWidth)) : 0.0f);
    requestLayoutIfDirty();
  }
  void markLayoutDirty() {
    View *root = this;
    while (root->parent != nullptr) {
      root = root->parent;
    }
    dirtyRoots.insert(root);
  }
  static void flushLayoutBatches() {
    if (dirtyRoots.empty()) {
      return;
    }
    while (!dirtyRoots.empty()) {
      auto roots = std::move(dirtyRoots);
      dirtyRoots.clear();
      for (auto *root : roots) {
        if (root != nullptr) {
          root->applyYogaLayoutImmediate();
        }
      }
    }
  }
  void requestLayout() {
    View *layoutRoot = this;
    while (layoutRoot->parent != nullptr) layoutRoot = layoutRoot->parent;
    if (YGNodeIsDirty(layoutRoot->node)) ui::invalidate();
    if (layoutBatchDepth > 0 || layoutApplyDepth > 0) {
      markLayoutDirty();
      return;
    }
    View *root = this;
    while (root->parent != nullptr) {
      root = root->parent;
    }
    root->applyYogaLayoutImmediate();
  }
  void requestLayoutIfDirty() {
    if (YGNodeIsDirty(node)) {
      requestLayout();
    }
  }
  void applyYogaLayoutImmediate();

  bool hasPublishedLayoutTree() const {
    // Yoga can be clean after an external calculation while View still holds
    // old geometry. Check every local rectangle, not just the row's size.
    if (publishedLayoutLeft != YGNodeLayoutGetLeft(node) ||
        publishedLayoutTop != YGNodeLayoutGetTop(node) ||
        publishedLayoutWidth != YGNodeLayoutGetWidth(node) ||
        publishedLayoutHeight != YGNodeLayoutGetHeight(node)) {
      return false;
    }
    for (const auto *child : children) {
      if (!child->hasPublishedLayoutTree()) return false;
    }
    return true;
  }

  void updateChildrenAbsolute(int dx, int dy) {
    if (dx == 0 && dy == 0) {
      return;
    }
    for (auto *child : children) {
      child->absoluteX += dx;
      child->absoluteY += dy;
      child->updateChildrenAbsolute(dx, dy);
      child->onMove(YGNodeLayoutGetLeft(child->node),
                    YGNodeLayoutGetTop(child->node));
    }
  }
  void markChildrenOrderDirty() { childrenOrderDirty = true; }
  void sortChildrenIfNeeded() {
    if (!childrenOrderDirty) {
      return;
    }
    std::sort(children.begin(), children.end(),
              [](const View *a, const View *b) {
                if (a->zIndex != b->zIndex) {
                  return a->zIndex < b->zIndex;
                }
                return a->insertionOrder < b->insertionOrder;
              });
    childrenOrderDirty = false;
  }
  struct TemporaryEventListenerEntry {
    uint64_t id = 0;
    TemporaryEventListener listener;
    bool active = false;
  };
  static void eraseInactiveTemporaryEventListeners();

  Color dbgColor;
  Color backgroundColor;
  Color backgroundGradientTopColor;
  Color backgroundGradientBottomColor;
  Color borderColor;
  Color shadowColor;
  ThemeColorProvider themedBackgroundColorProvider;
  ThemeColorProvider themedBorderColorProvider;
  ThemeColorProvider themedShadowColorProvider;
  int absoluteX = 0;
  int absoluteY = 0;
  float publishedLayoutLeft = YGUndefined;
  float publishedLayoutTop = YGUndefined;
  float publishedLayoutWidth = 0;
  float publishedLayoutHeight = 0;
  bool isVisible; // Visibility of the view
  bool hasBackground = false;
  bool hasGradientBackground = false;
  bool hasBorder = false;
  bool hasShadow = false;
  bool autoFitText = false;
  int borderWidth = 0;
  int paddingLeft = 0;
  int paddingTop = 0;
  int paddingRight = 0;
  int paddingBottom = 0;
  float cornerRadius = 0.0f;
  float rotationDegrees = 0.0f;
  int shadowOffsetX = 0;
  int shadowOffsetY = 0;
  int shadowSpread = 0;
  float shadowRadiusInset = 0.0f;
  YGNodeRef node;
  View *parent = nullptr;

  std::vector<View *> children;
  bool childrenOrderDirty = false;
  int zIndex = 0;
  uint64_t insertionOrder = 0;
  inline static std::atomic<uint64_t> nextInsertionOrder{1};
  // Export workers own separate view trees while the main thread updates UI.
  // A batch, layout callback, or destructor must only touch its thread's roots.
  // Finish batches before handing a tree exclusively to another thread.
  static thread_local int layoutBatchDepth;
  static thread_local int layoutApplyDepth;
  static thread_local std::unordered_set<View *> dirtyRoots;
  inline static std::vector<TemporaryEventListenerEntry>
      temporaryEventListeners;
  inline static std::vector<std::function<void()>> deferredEventCallbacks;
  inline static uint64_t nextTemporaryEventListenerId = 1;
  inline static bool dispatchingTemporaryEventListeners = false;
  std::string name;
};
