#pragma once

#include <SDL3/SDL_events.h>
#include "../input/SDLPointerEvent.h"
#include "ScrollMomentum.h"
#include "ScrollbarFade.h"
#include "View.h"
#include <bgfx/bgfx.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <deque>
#include <functional>
#include <map>
#include <stdexcept>
#include "../rendering/common.h"
#include "../rendering/ShaderManager.h"
#include <bx/math.h>
#include <string>
#include <vector>
#include <unordered_set>

template <typename T> class RecyclerView : public View {
private:
  inline void destroyAllViews() {
    std::unordered_set<View *> unique;
    for (auto &entry : viewEntries) {
      unique.insert(entry.first);
    }
    for (auto *view : recycledViewEntries) {
      unique.insert(view);
    }
    for (auto *view : unique) {
      delete view;
    }
    viewEntries.clear();
    recycledViewEntries.clear();
    idxToView.clear();
  }

private:
  void renderImpl(RenderContext &context) override {
    if (visibleItemsNeedLayout()) {
      updateVisibleItems();
    }
    if (!touchDragging) {
      float momentumDelta = 0.0f;
      if (touchMomentum.step(SDL_GetTicks(), momentumDelta) && !scrollBy(momentumDelta)) {
        touchMomentum.stop();
      }
    }
    {
      ScissorScope scissor(context, this->getContentX(), this->getContentY(),
                           this->getContentWidth(),
                           this->getContentHeight());
      if (touchMomentum.isActive() && context.boundsIntersectScissor(
              getContentX(), getContentY(), getContentWidth(), getContentHeight())) {
        ui::requestAnimationFrame();
      }
      for (const auto &entry : viewEntries) {
        entry.first->render(context);
      }
      // In a checklist the rows' own marks show checked items, independently
      // of the row the user would activate next.
      if (hasKeyboardFocus() && !onSelected && onActivated) {
        if (auto *row = getViewByIndex(selectedIndex)) renderFocus(context, *row);
      }
      renderScrollbar(context);
    }
  }

protected:
  bool isTouchScrolling() const { return touchMomentum.isActive(); }
  inline bool handleEventsImpl(SDL_Event &event) override {
    EventDispatchLifetime lifetime(*this);
    if (sdl_pointer_event::isMouseSynthesizedTouch(event) ||
        sdl_pointer_event::isTouchSynthesizedMouse(event)) {
      return true;
    }
    const auto forwardToRows = [&] {
      for (auto it = viewEntries.rbegin(); it != viewEntries.rend(); ++it) {
        if (!it->first) continue;
        const bool propagate = it->first->handleEvents(event);
        if (!lifetime.alive()) return false;
        if (!propagate) {
          onPointerEventConsumed(event);
          return false;
        }
      }
      return true;
    };
    float x = 0;
    float y = 0;
    switch (event.type) {
    case SDL_EVENT_MOUSE_WHEEL: {
      rendering::screenToUi(event.wheel.mouse_x * rendering::widthScale,
                            event.wheel.mouse_y * rendering::heightScale, x, y);
      if (!isInsideContent(x, y)) return true;
      touchMomentum.stop();
      revealScrollbar();
      scrollBy(sdl_pointer_event::verticalWheelScrollDelta(event.wheel,
                                                           15.0F));
      break;
    }
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_MOUSE_BUTTON_UP:
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
      if (event.type == SDL_EVENT_MOUSE_MOTION) {
        rendering::screenToUi(event.motion.x * rendering::widthScale,
                              event.motion.y * rendering::heightScale, x, y);
      } else {
        rendering::screenToUi(event.button.x * rendering::widthScale,
                              event.button.y * rendering::heightScale, x, y);
      }
      if (!isInsideContent(x, y)) {
        // A clipped row must drop capture without receiving an actionable up.
        notifyPointerEventConsumed(event);
        return true;
      }
      if (!forwardToRows()) return false;
      if (!touchDragging && event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
          event.button.button == SDL_BUTTON_LEFT) {
        touchMomentum.stop();
        selectIndex(indexAtUiY(y));
      }
      break;
    }
    case SDL_EVENT_FINGER_DOWN: {
      if (touchId != SDL_FingerID(-1)) return true;
      rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, x, y);
      if (!isInsideContent(x, y)) return true;
      touchMomentum.beginDrag(event.tfinger.timestamp / 1000000);
      touchPressX = x;
      touchPressY = touchLastY = y;
      touchDragging = false;
      childDragging = false;
      touchDevice = event.tfinger.touchID;
      touchId = event.tfinger.fingerID;
      touchPressIndex = indexAtUiY(y);
      if (touchPressIndex >= itemCount()) touchPressIndex = -1;
      // Keep tracking the press even if a button owns the potential tap.
      if (!forwardToRows()) {
        if (lifetime.alive()) touchPressIndex = -1;
        return false;
      }
      break;
    }
    case SDL_EVENT_FINGER_MOTION: {
      if (!ownsTouch(event.tfinger)) return true;
      rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, x, y);
      if (!touchDragging) {
        if (!forwardToRows()) {
          if (lifetime.alive()) childDragging = true;
          return false;
        }
        if (childDragging) return false;
        if (isInsideContent(x, y) && withinTapSlop(x, y)) break;
        // Once the parent scrolls, no button may reclaim this contact.
        SDL_Event cancel = event;
        cancel.type = SDL_EVENT_FINGER_CANCELED;
        for (auto &[row, item] : viewEntries) {
          row->notifyPointerEventConsumed(cancel);
        }
        touchDragging = true;
        touchPressIndex = -1;
      }
      const float delta = touchLastY - y;
      revealScrollbar();
      scrollBy(delta);
      touchMomentum.recordDragDelta(delta, event.tfinger.timestamp / 1000000);
      touchLastY = y;
      break;
    }
    case SDL_EVENT_FINGER_UP: {
      if (!ownsTouch(event.tfinger)) return true;
      rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, x, y);
      if (touchDragging) {
        touchMomentum.release(event.tfinger.timestamp / 1000000);
      } else {
        if (!isInsideContent(x, y) || (!childDragging && !withinTapSlop(x, y))) {
          onPointerEventConsumed(event);
          return true;
        }
        if (!forwardToRows()) return false;
        touchMomentum.stop();
      }
      const int index = touchPressIndex;
      touchId = -1;
      touchPressIndex = -1;
      touchDragging = false;
      if (index >= 0 && !childDragging && index == indexAtUiY(y)) {
        selectIndex(index);
      }
      break;
    }
    }
    return true;
  }

  void onPointerInputCancelled() override {
    touchId = -1;
    touchPressIndex = -1;
    touchDragging = false;
    touchMomentum.stop();
    for (const auto &entry : viewEntries) {
      if (entry.first) entry.first->cancelPointerInput();
    }
    for (auto *entry : recycledViewEntries) {
      if (entry) entry->cancelPointerInput();
    }
  }

  void onPointerEventConsumed(const SDL_Event &event) override {
    if ((event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) &&
        !sdl_pointer_event::isMouseSynthesizedTouch(event) &&
        ownsTouch(event.tfinger)) {
      touchId = -1;
      touchPressIndex = -1;
      touchDragging = false;
      touchMomentum.stop();
    }
    // Virtualized rows are not View children, but still own pointer state.
    for (const auto &entry : viewEntries) {
      if (entry.first) entry.first->notifyPointerEventConsumed(event);
    }
    for (auto *entry : recycledViewEntries) {
      if (entry) entry->notifyPointerEventConsumed(event);
    }
  }

public:
  inline RecyclerView(std::function<bool(const T &, const T &)> itemComparator)
      : scrollOffset(0), itemHeight(100), topMargin(1), bottomMargin(1),
        itemComparator(itemComparator), View() {}
  inline ~RecyclerView() { destroyAllViews(); }

  // scroll offset in pixels
  double scrollOffset;

  // fixed height of all items in the list
  int itemHeight;
  int topMargin;    // Number of items to keep ready above the visible area
  int bottomMargin; // Number of items to keep ready below the visible area
  // Keep false for overlay scrollbars; set true when item layout should avoid
  // the scrollbar by shrinking content width.
  bool reserveScrollbarGutter = false;

  [[nodiscard]] inline int getVisibleItemWidth() const {
    return visibleItemWidth();
  }

  inline void setItems(std::vector<T> &&items) {
    cancelPointerInput();
    ui::invalidate();
    itemProvider = nullptr;
    externalItemCount = 0;
    this->items = std::move(items);
    // reset selected index
    selectedIndex = -1;
    // reset scroll offset
    scrollOffset = 0;
    visibleItemsNeedRebind = true;
    updateVisibleItems();
  }

  inline void setItems(const std::vector<T> &items) {
    cancelPointerInput();
    ui::invalidate();
    itemProvider = nullptr;
    externalItemCount = 0;
    this->items = items;
    // reset selected index
    selectedIndex = -1;
    // reset scroll offset
    scrollOffset = 0;
    visibleItemsNeedRebind = true;
    updateVisibleItems();
  }

  inline void setItemProvider(int count,
                              std::function<const T &(int)> provider) {
    cancelPointerInput();
    ui::invalidate();
    items.clear();
    externalItemCount = std::max(0, count);
    itemProvider = std::move(provider);
    selectedIndex = -1;
    scrollOffset = 0;
    visibleItemsNeedRebind = true;
    updateVisibleItems();
  }

  // Replace an externally owned provider after an append without moving the
  // viewport back to the first row.
  inline void updateItemProvider(int count,
                                 std::function<const T &(int)> provider) {
    // Pagination can replace row bindings while momentum is still active.
    touchPressIndex = -1;
    for (auto &[row, item] : viewEntries) row->cancelPointerInput();
    ui::invalidate();
    items.clear();
    externalItemCount = std::max(0, count);
    itemProvider = std::move(provider);
    if (selectedIndex >= externalItemCount) {
      selectedIndex = -1;
    }
    clampScrollOffset();
    visibleItemsNeedRebind = true;
    updateVisibleItems();
  }

  inline void push(T item) {
    ui::invalidate();
    if (itemProvider) cancelPointerInput();
    itemProvider = nullptr;
    externalItemCount = 0;
    items.push_back(item);
    updateVisibleItems();
  }

  inline void pop() {
    cancelPointerInput();
    ui::invalidate();
    itemProvider = nullptr;
    externalItemCount = 0;
    items.pop_back();
    updateVisibleItems();
  }

  inline void remove(int index) {
    cancelPointerInput();
    ui::invalidate();
    itemProvider = nullptr;
    externalItemCount = 0;
    items.erase(items.begin() + index);
    visibleItemsNeedRebind = true;
    updateVisibleItems();
  }

  inline void clear() {
    cancelPointerInput();
    if (!items.empty() || externalItemCount != 0 || !viewEntries.empty()) ui::invalidate();
    items.clear();
    itemProvider = nullptr;
    externalItemCount = 0;
    for (auto &entry : viewEntries) {
      recycleView(entry.first);
    }
    viewEntries.clear();
    idxToView.clear();
  }

  inline const T &get(int index) const { return itemAt(index); }

  inline int size() const { return itemCount(); }

  inline const std::vector<T> &getItems() const { return items; }

  // on bound to the view (delegate)
  std::function<void(View *, const T &, int, bool isSelected)> onBind;
  std::function<View *(const T &)> onCreateView;
  std::function<bool(const T &, const T &)> itemComparator;

  // on click
  std::function<bool(const T &, int)> isSelectable;
  std::function<void(const T &, int)> onSelected;
  // Override onSelected for a row click, completed tap or explicit Confirm.
  std::function<void(const T &, int)> onActivated;
  std::function<void(const T &, int)> onUnselected;
  int selectedIndex = -1;

  // A navigation extension can own the selection rules of a specialized list.
  bool keyboardNavigationEnabled = true;

  [[nodiscard]] bool isFocusable() const override {
    return bool(onSelected) || bool(onActivated);
  }

  void visitNavigationChildren(const std::function<void(View *)> &visit) override {
    View::visitNavigationChildren(visit);
    // Recycled rows exist outside Yoga's child list. Expose only the rows
    // currently drawn inside the viewport, never the detached reuse pool.
    for (const auto &[index, row] : idxToView) {
      if (row && row->getY() < getContentY() + getContentHeight() &&
          row->getY() + row->getHeight() > getContentY()) visit(row);
    }
  }

  [[nodiscard]] int navigationIndex(NavigationAction action, int steps, int from) const {
    using A = NavigationAction;
    const int count = itemCount();
    if (!count) return -1;
    if (action == A::First) return nextSelectableIndex(-1, 1);
    if (action == A::Last) return nextSelectableIndex(-1, -1);
    if (action == A::PageUp || action == A::PageDown) {
      const int page = std::max(1, getContentHeight() / std::max(1, itemHeight));
      const int direction = action == A::PageUp ? -1 : 1;
      const int row = std::clamp(std::max(from, 0) + direction * page, 0, count - 1);
      return nextSelectableIndex(row - direction, direction);
    }
    if (action == A::Up) steps = -1;
    if (action == A::Down) steps = 1;
    const int direction = steps < 0 ? -1 : 1;
    if (!isSelectable) {
      const int index = from >= 0 && from < count ? from : (steps < 0 ? 0 : -1);
      return ((index + steps % count) % count + count) % count;
    }
    for (; steps; steps -= direction) {
      from = nextSelectableIndex(from, direction);
      if (from == -1) break;
    }
    return from;
  }

  bool navigate(NavigationAction action, int steps) override {
    using A = NavigationAction;
    if (!keyboardNavigationEnabled || !itemCount()) return false;
    if (action == A::Confirm) {
      if (selectedIndex < 0) browseTo(nextSelectableIndex(-1, 1));
      else selectIndex(selectedIndex);
      return true;
    }
    if (!isRowNavigation(action)) return false;
    const int next = navigationIndex(action, steps, selectedIndex);
    if (next < 0) selectedIndex = -1;
    else browseTo(next);
    return true;
  }

  [[nodiscard]] int nextSelectableIndex(int from, int direction) const {
    const int count = itemCount();
    int index = from >= 0 && from < count ? from : (direction < 0 ? 0 : -1);
    for (int checked = 0; checked < count; ++checked) {
      index += direction < 0 ? -1 : 1;
      if (index < 0) index = count - 1;
      if (index >= count) index = 0;
      if (!isSelectable || isSelectable(itemAt(index), index)) return index;
    }
    return -1;
  }

  void revealIndex(int index) {
    if (index < 0 || index >= itemCount()) return;
    touchMomentum.stop();
    const double top = static_cast<double>(index) * itemHeight;
    const double previous = scrollOffset;
    scrollOffset = std::clamp(scrollOffset,
        top - std::max(0, getContentHeight() - itemHeight), top);
    clampScrollOffset();
    if (scrollOffset != previous) revealScrollbar();
    if (visibleItemsNeedLayout()) updateVisibleItems(true);
  }

  void browseTo(int index) {
    if (index < 0 || index >= itemCount() ||
        (isSelectable && !isSelectable(itemAt(index), index))) return;
    if (selectedIndex != index) {
      ui::invalidate();
      EventDispatchLifetime lifetime(*this);
      const int previous = selectedIndex;
      selectedIndex = index;
      if (onUnselected && previous >= 0 && previous < itemCount()) {
        onUnselected(itemAt(previous), previous);
        if (!lifetime.alive()) return;
      }
      if (onSelected && selectedIndex >= 0 && selectedIndex < itemCount()) {
        onSelected(itemAt(selectedIndex), selectedIndex);
        if (!lifetime.alive()) return;
      }
    }
    revealIndex(selectedIndex);
  }

  inline View *getViewByIndex(int index) {
    if (idxToView.find(index) != idxToView.end()) {
      return idxToView[index];
    }
    return nullptr;
  }

  inline void rebindVisibleItems() {
    ui::invalidate();
    visibleItemsNeedRebind = true;
    updateVisibleItems();
  }

  inline void propagateThemeChange() override {
    View::propagateThemeChange();
    std::unordered_set<View *> themedViews;
    for (auto &entry : viewEntries) {
      themedViews.insert(entry.first);
    }
    for (auto *view : recycledViewEntries) {
      themedViews.insert(view);
    }
    for (auto *view : themedViews) {
      if (view != nullptr) {
        view->propagateThemeChange();
      }
    }
  }

  inline void propagateLanguageChange() override {
    View::propagateLanguageChange();
    std::unordered_set<View *> retainedViews;
    for (auto &entry : viewEntries) {
      retainedViews.insert(entry.first);
    }
    for (auto *view : recycledViewEntries) {
      retainedViews.insert(view);
    }
    for (auto *view : retainedViews) {
      if (view != nullptr) {
        view->propagateLanguageChange();
      }
    }
  }

private:
  std::vector<T> items;
  int externalItemCount = 0;
  std::function<const T &(int)> itemProvider;
  std::deque<std::pair<View *, T>> viewEntries; // Pair of view and item

  std::deque<View *> recycledViewEntries; // Pool of recycled views
  std::map<int, View *> idxToView;
  float touchLastY = 0;
  float touchPressX = 0;
  float touchPressY = 0;
  ScrollMomentum touchMomentum;
  SDL_TouchID touchDevice = 0;
  SDL_FingerID touchId = -1;
  bool childDragging = false;
  int touchPressIndex = -1;
  bool touchDragging = false;
  Uint64 scrollbarFadeInStartedAt = 0;
  Uint64 scrollbarLastActivityAt = 0;
  bool visibleItemsLayoutDirty = true;
  bool visibleItemsNeedRebind = false;
  int visibleItemsLayoutX = 0;
  int visibleItemsLayoutY = 0;
  int visibleItemsLayoutWidth = 0;
  int visibleItemsLayoutHeight = 0;
  int visibleItemsLayoutItemHeight = 0;
  double visibleItemsLayoutScrollOffset = 0.0;

  static constexpr int kScrollbarContentInset = 14;
  static constexpr int kScrollbarWidth = 4;
  static constexpr int kScrollbarTrackWidth = 2;
  static constexpr int kScrollbarRightInset = 5;
  static constexpr int kScrollbarVerticalInset = 6;
  static constexpr int kScrollbarMinThumbHeight = 28;

  inline bool canScroll() const {
    return itemCount() * itemHeight > this->getContentHeight();
  }

  inline int itemCount() const {
    return itemProvider ? externalItemCount : static_cast<int>(items.size());
  }

  inline const T &itemAt(int index) const {
    return itemProvider ? itemProvider(index) : items[index];
  }

  inline bool isInsideContent(float uiX, float uiY) const {
    return uiX >= this->getContentX() &&
           uiX < this->getContentX() + this->getContentWidth() &&
           uiY >= this->getContentY() &&
           uiY < this->getContentY() + this->getContentHeight();
  }

  inline int indexAtUiY(float uiY) const {
    return static_cast<int>((uiY - this->getContentY() + scrollOffset) /
                            itemHeight);
  }

  inline void selectIndex(int index) {
    if (index < 0 || index >= itemCount() ||
        (isSelectable && !isSelectable(itemAt(index), index))) {
      return;
    }
    if (selectedIndex >= 0 && selectedIndex < itemCount() && onUnselected) {
      EventDispatchLifetime lifetime(*this);
      onUnselected(itemAt(selectedIndex), selectedIndex);
      if (!lifetime.alive() || index >= itemCount()) return;
    }
    selectedIndex = index;
    auto activate = onActivated ? onActivated : onSelected;
    if (activate) activate(itemAt(selectedIndex), selectedIndex);
  }

  inline int visibleItemWidth() const {
    const int reservedWidth =
        reserveScrollbarGutter && canScroll() ? kScrollbarContentInset : 0;
    return std::max(0, this->getContentWidth() - reservedWidth);
  }

  inline bool visibleItemsNeedLayout() const {
    return visibleItemsLayoutDirty ||
           visibleItemsLayoutX != this->getContentX() ||
           visibleItemsLayoutY != this->getContentY() ||
           visibleItemsLayoutWidth != visibleItemWidth() ||
           visibleItemsLayoutHeight != this->getContentHeight() ||
           visibleItemsLayoutItemHeight != itemHeight ||
           std::fabs(visibleItemsLayoutScrollOffset - scrollOffset) > 0.001f;
  }

  bool ownsTouch(const SDL_TouchFingerEvent &event) const {
    return touchId != SDL_FingerID(-1) && event.touchID == touchDevice &&
           event.fingerID == touchId;
  }

  bool withinTapSlop(float x, float y) const {
    return std::fabs(x - touchPressX) < 12.0F &&
           std::fabs(y - touchPressY) < 12.0F;
  }

  inline float currentScrollbarAlpha(Uint64 now) const {
    if (!canScroll()) return 0.0f;
    return scrollbarPresentation(now, scrollbarFadeInStartedAt,
                                 scrollbarLastActivityAt, touchDragging).alpha;
  }

  inline void revealScrollbar() {
    if (!canScroll()) {
      return;
    }
    // Zero denotes an unrevealed scrollbar, including SDL's first tick.
    const Uint64 now = std::max<Uint64>(1, SDL_GetTicks());
    if (currentScrollbarAlpha(now) <= 0.01f) {
      scrollbarFadeInStartedAt = now;
    }
    scrollbarLastActivityAt = now;
    ui::invalidate();
  }

  inline static uint32_t scrollbarColor(uint8_t r, uint8_t g, uint8_t b,
                                        float alpha) {
    const auto a = static_cast<uint8_t>(
        std::clamp(static_cast<int>(std::round(alpha * 255.0f)), 0, 255));
    return Color(r, g, b, a).toABGR();
  }

  inline void drawScrollbarRect(RenderContext &context, int x, int y, int width,
                                int height, uint32_t color) const {
    if (width <= 0 || height <= 0) {
      return;
    }
    const std::array vertices = {
        rendering::PosColorVertex{static_cast<float>(x), static_cast<float>(y),
                                  0.0f, color},
        rendering::PosColorVertex{static_cast<float>(x + width),
                                  static_cast<float>(y), 0.0f, color},
        rendering::PosColorVertex{static_cast<float>(x + width),
                                  static_cast<float>(y + height), 0.0f, color},
        rendering::PosColorVertex{static_cast<float>(x),
                                  static_cast<float>(y + height), 0.0f, color}};
    constexpr std::array<uint16_t, 6> indices = {0, 1, 2, 0, 2, 3};
    static const bgfx::ProgramHandle kProgram =
        rendering::ShaderManager::getInstance().getProgram(SHADER_SIMPLE);
    context.appendUiColor(
        vertices, indices,
        context.makeUiBatchState(
            kProgram, BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA));
  }

  inline void renderScrollbar(RenderContext &context) const {
    if (!canScroll()) return;
    const auto presentation = scrollbarPresentation(SDL_GetTicks(),
        scrollbarFadeInStartedAt, scrollbarLastActivityAt, touchDragging);
    const float alpha = presentation.alpha;

    const int itemsSize = std::max(1, itemCount()) * itemHeight;
    const int trackHeight =
        std::max(0, this->getContentHeight() - (kScrollbarVerticalInset * 2));
    if (trackHeight <= 0) {
      return;
    }

    const int maxOffset = std::max(1, itemsSize - this->getContentHeight());
    const int thumbHeight =
        std::clamp(this->getContentHeight() * trackHeight / itemsSize,
                   std::min(kScrollbarMinThumbHeight, trackHeight), trackHeight);
    const float progress =
        std::clamp(scrollOffset / maxOffset, 0.0, 1.0);
    const int trackX = this->getContentX() + this->getContentWidth() -
                       kScrollbarRightInset - kScrollbarWidth;
    const int trackY = this->getContentY() + kScrollbarVerticalInset;
    if (!context.boundsIntersectScissor(trackX, trackY, kScrollbarWidth, trackHeight)) return;
    if (presentation.animate) ui::requestAnimationFrame();
    if (presentation.redrawAt) ui::requestRedrawAt(*presentation.redrawAt);
    if (alpha <= 0.0f) return;
    const int thumbY =
        trackY +
        static_cast<int>(std::round((trackHeight - thumbHeight) * progress));

    const int trackCenterOffset = (kScrollbarWidth - kScrollbarTrackWidth) / 2;
    drawScrollbarRect(context, trackX + trackCenterOffset, trackY,
                      kScrollbarTrackWidth, trackHeight,
                      scrollbarColor(215, 226, 240, 0.12f * alpha));
    drawScrollbarRect(context, trackX, thumbY, kScrollbarWidth, thumbHeight,
                      scrollbarColor(226, 236, 247, 0.72f * alpha));
  }

  inline void clampScrollOffset() {
    const int itemsSize = std::max(1, itemCount()) * itemHeight;
    const double maxOffset =
        std::max(0.0,
                 static_cast<double>(itemsSize - this->getContentHeight()));
    scrollOffset = std::clamp(scrollOffset, 0.0, maxOffset);
  }

  inline bool scrollBy(float delta) {
    const double previousOffset = scrollOffset;
    scrollOffset += delta;
    clampScrollOffset();
    if (std::fabs(scrollOffset - previousOffset) <= 0.001f) {
      return false;
    }
    revealScrollbar();
    updateVisibleItems(true);
    return true;
  }

  inline void updateVisibleItems(bool allowRetainedMotion = false) {
    const int layoutX = this->getContentX();
    const int layoutY = this->getContentY();
    const int layoutWidth = visibleItemWidth();
    const int layoutHeight = this->getContentHeight();

    // Determine the range of visible items
    int startIndex = getStartIndex();
    int endIndex = getEndIndex();
    // if all items are visible
    if (itemCount() * itemHeight < this->getContentHeight()) {
      startIndex = 0;
      endIndex = itemCount() - 1;
      scrollOffset = 0;
    }

    // Only scrolling may bypass item comparison: data/provider updates can
    // change identities without changing the visible range.
    if (allowRetainedMotion && !visibleItemsLayoutDirty &&
        !visibleItemsNeedRebind && !idxToView.empty() &&
        idxToView.begin()->first == startIndex &&
        idxToView.rbegin()->first == endIndex &&
        visibleItemsLayoutWidth == layoutWidth &&
        visibleItemsLayoutHeight == layoutHeight &&
        visibleItemsLayoutItemHeight == itemHeight) {
      LayoutBatchScope motionBatch;
      for (const auto &[index, view] : idxToView) {
        if (view->getWidth() != layoutWidth || view->getHeight() != itemHeight) {
          view->setPositionNoLayout(layoutX,
              layoutY + (index * itemHeight) - scrollOffset);
          view->setWidth(layoutWidth)->setHeight(itemHeight)->applyYogaLayout();
        } else {
          view->setRootPositionRetainingLayout(layoutX,
              layoutY + (index * itemHeight) - scrollOffset);
        }
      }
      visibleItemsLayoutX = layoutX;
      visibleItemsLayoutY = layoutY;
      visibleItemsLayoutScrollOffset = scrollOffset;
      return;
    }

    // Temporary container for newly visible items
    std::deque<std::pair<View *, T>> newVisibleItems;
    std::vector<std::pair<View *, int>> pendingBindings;
    idxToView.clear();
    {
      LayoutBatchScope sizingBatch;
      // Iterate over the range of visible items
      for (int i = startIndex; i <= endIndex; ++i) {
        const T &item = itemAt(i);
        View *view = nullptr;
        bool shouldBind = false;

        // Check if the item already has a corresponding view
        auto it =
            std::find_if(viewEntries.begin(), viewEntries.end(),
                         [&item, this](const std::pair<View *, T> &entry) {
                           return itemComparator(entry.second, item);
                         });

        if (it != viewEntries.end()) {
          // If the view is already visible, use it
          view = it->first;
          idxToView[i] = view;
          viewEntries.erase(it); // Remove from current visible items
          shouldBind = visibleItemsNeedRebind;
        } else {
          // Otherwise, get a recycled view or create a new one
          view = getViewForItem(item);
          idxToView[i] = view;
          shouldBind = true;
        }

        if (!shouldBind && view->getWidth() == layoutWidth &&
            view->getHeight() == itemHeight) {
          view->setRootPositionRetainingLayout(layoutX,
              layoutY + (i * itemHeight) - scrollOffset);
        } else {
          view->setPositionNoLayout(layoutX,
                                    layoutY + (i * itemHeight) - scrollOffset,
                                    YGPositionType::YGPositionTypeAbsolute);
          view->setWidth(layoutWidth)->setHeight(itemHeight)->applyYogaLayout();
        }
        if (shouldBind && onBind) {
          pendingBindings.emplace_back(view, i);
        }

        newVisibleItems.emplace_back(view, item);
      }
    }

    // Bind only after the sizing batch has flushed so responsive row content
    // observes the current recycler width instead of stale recycled geometry.
    {
      LayoutBatchScope bindingBatch;
      for (const auto &[view, index] : pendingBindings) {
        onBind(view, itemAt(index), index, selectedIndex == index);
      }
    }

    // Recycle any views that are no longer visible
    for (auto &entry : viewEntries) {
      recycleView(entry.first);
    }

    // Update the list of visible items
    viewEntries = std::move(newVisibleItems);
    visibleItemsLayoutDirty = false;
    visibleItemsNeedRebind = false;
    visibleItemsLayoutX = layoutX;
    visibleItemsLayoutY = layoutY;
    visibleItemsLayoutWidth = layoutWidth;
    visibleItemsLayoutHeight = layoutHeight;
    visibleItemsLayoutItemHeight = itemHeight;
    visibleItemsLayoutScrollOffset = scrollOffset;
  }

  inline int getStartIndex() {
    return std::max(0.0, (scrollOffset / itemHeight) - topMargin);
  }

  inline int getEndIndex() {
    int viewportHeight = this->getContentHeight();
    int lastPossibleIndex =
        (scrollOffset + viewportHeight) / itemHeight + bottomMargin;
    return std::min(itemCount() - 1, lastPossibleIndex);
  }

  inline View *getViewForItem(const T &item) {
    if (!recycledViewEntries.empty()) {
      View *view = recycledViewEntries.front();
      recycledViewEntries.pop_front();
      return view;
    } else {
      // Create a new view if no recycled view is available
      if (!onCreateView) {
        throw std::runtime_error("onCreateView is not set");
      }
      return onCreateView(item);
    }
  }

  inline void recycleView(View *view) {
    view->cancelPointerInput();
    recycledViewEntries.push_back(view);
  }

protected:
  inline void onResize(int newWidth, int newHeight) override {
    View::onResize(newWidth, newHeight);
    updateVisibleItems();
  }
  void onMove(int newX, int newY) override {
    (void)newX;
    (void)newY;
    visibleItemsLayoutDirty = true;
  }
  void onLayout() override {
    View::onLayout();
    updateVisibleItems();
  }
};
