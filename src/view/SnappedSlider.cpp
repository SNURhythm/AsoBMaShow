#include "SnappedSlider.h"

#include "../input/SDLPointerEvent.h"
#include "AppTheme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace {
constexpr float kTouchDragThreshold = 12.0F;
constexpr float kHorizontalInset = 12.0F;
constexpr float kTrackHeight = 6.0F;
constexpr float kThumbRadius = 10.0F;
constexpr float kPi = 3.14159265358979323846F;

void appendRoundedRect(RenderContext &context, float x, float y, float width,
                       float height, float radius, std::uint32_t color) {
  if (width <= 0.0F || height <= 0.0F) {
    return;
  }
  radius = std::clamp(radius, 0.0F, std::min(width, height) * 0.5F);
  std::vector<rendering::PosColorVertex> vertices;
  std::vector<std::uint16_t> indices;
  if (radius <= 0.5F) {
    vertices = {{x, y, 0.0F, color},
                {x + width, y, 0.0F, color},
                {x + width, y + height, 0.0F, color},
                {x, y + height, 0.0F, color}};
    indices = {0, 1, 2, 0, 2, 3};
  } else {
    const int segments =
        std::clamp(static_cast<int>(std::ceil(radius / 4.0F)), 4, 12);
    const auto ringVertexCount =
        static_cast<std::uint16_t>((segments + 1) * 4);
    vertices.reserve(static_cast<std::size_t>(ringVertexCount) + 1U);
    indices.reserve(static_cast<std::size_t>(ringVertexCount) * 3U);
    vertices.push_back({x + width * 0.5F, y + height * 0.5F, 0.0F, color});
    const auto appendCorner = [&](float centerX, float centerY,
                                  float startAngle) {
      for (int index = 0; index <= segments; ++index) {
        const float t = static_cast<float>(index) / static_cast<float>(segments);
        const float angle = startAngle + t * (kPi * 0.5F);
        vertices.push_back({centerX + std::cos(angle) * radius,
                            centerY + std::sin(angle) * radius, 0.0F, color});
      }
    };
    appendCorner(x + width - radius, y + radius, -kPi * 0.5F);
    appendCorner(x + width - radius, y + height - radius, 0.0F);
    appendCorner(x + radius, y + height - radius, kPi * 0.5F);
    appendCorner(x + radius, y + radius, kPi);
    for (std::uint16_t index = 0; index < ringVertexCount; ++index) {
      indices.push_back(0);
      indices.push_back(static_cast<std::uint16_t>(index + 1));
      indices.push_back(
          static_cast<std::uint16_t>((index + 1) % ringVertexCount + 1));
    }
  }
  static const bgfx::ProgramHandle kProgram =
      rendering::ShaderManager::getInstance().getProgram(SHADER_SIMPLE);
  context.appendUiColor(
      vertices, indices,
      context.makeUiBatchState(kProgram, BGFX_STATE_WRITE_RGB |
                                             BGFX_STATE_WRITE_A |
                                             BGFX_STATE_BLEND_ALPHA |
                                             BGFX_STATE_MSAA));
}

void mouseToUi(int rawX, int rawY, float &x, float &y) {
  rendering::screenToUi(rawX * rendering::widthScale,
                        rawY * rendering::heightScale, x, y);
}
} // namespace

SnappedSlider::SnappedSlider(std::function<void(int)> onValueChanged,
                             std::function<void()> onInteractionFinished)
    : onValueChanged(std::move(onValueChanged)),
      onInteractionFinished(std::move(onInteractionFinished)) {
  setHeight(44);
  setMinWidth(120);
}

void SnappedSlider::refresh(const State &state) {
  const State previous = current;
  current.minimum = std::min(state.minimum, state.maximum);
  current.maximum = std::max(state.minimum, state.maximum);
  current.step = std::max(1, state.step);
  current.enabled = state.enabled;
  const int clamped =
      std::clamp(state.value, current.minimum, current.maximum);
  const int offset = clamped - current.minimum;
  current.value = std::clamp(
      current.minimum +
          static_cast<int>(std::lround(static_cast<double>(offset) /
                                       current.step)) *
              current.step,
      current.minimum, current.maximum);
  if (!current.enabled) {
    cancelInteraction();
  }
  if (current != previous) ui::invalidate();
}

bool SnappedSlider::navigate(NavigationAction action, int count) {
  using A = NavigationAction;
  if (!isFocusable()) return false;
  if (action == A::Confirm || (isAdjusting() && action == A::Back)) {
    setAdjusting(!isAdjusting());
    return true;
  }
  int steps = 0;
  if (action == A::Left) steps = -1;
  else if (action == A::Right) steps = 1;
  else if (isAdjusting() && action == A::Steps) steps = count;
  else return false;
  const auto next = std::clamp<std::int64_t>(
      current.value + std::int64_t(steps) * current.step, current.minimum, current.maximum);
  if (next == current.value) return true;
  current.value = static_cast<int>(next);
  ui::invalidate();
  EventDispatchLifetime lifetime(*this);
  auto change = onValueChanged;
  auto finish = onInteractionFinished;
  change(current.value);
  if (lifetime.alive() && finish) finish();
  return true;
}

void SnappedSlider::renderImpl(RenderContext &context) {
  const float width = static_cast<float>(getWidth());
  const float height = static_cast<float>(getHeight());
  const float trackWidth = std::max(0.0F, width - kHorizontalInset * 2.0F);
  if (trackWidth <= 0.0F || height <= 0.0F) {
    return;
  }

  const float fraction = current.maximum == current.minimum
                             ? 0.0F
                             : static_cast<float>(current.value -
                                                  current.minimum) /
                                   static_cast<float>(current.maximum -
                                                      current.minimum);
  const float trackX = static_cast<float>(getX()) + kHorizontalInset;
  const float trackY = static_cast<float>(getY()) +
                       (height - kTrackHeight) * 0.5F;
  const float thumbX = trackX + trackWidth * fraction;
  const float thumbY = static_cast<float>(getY()) + height * 0.5F;

  Color trackColor = app_theme::hairlineStrong();
  Color fillColor = app_theme::cyan();
  Color thumbColor = hovered || mouseDragging || activeTouchId != -1
                         ? app_theme::textPrimary()
                         : app_theme::cyan();
  if (!current.enabled) {
    trackColor = app_theme::withAlpha(trackColor, 110);
    fillColor = app_theme::withAlpha(fillColor, 90);
    thumbColor = app_theme::withAlpha(thumbColor, 110);
  }

  appendRoundedRect(context, trackX, trackY, trackWidth, kTrackHeight,
                    kTrackHeight * 0.5F, trackColor.toABGR());
  const float fillWidth = std::clamp(trackWidth * fraction, 0.0F, trackWidth);
  if (fillWidth > 0.0F) {
    appendRoundedRect(context, trackX, trackY, fillWidth, kTrackHeight,
                      kTrackHeight * 0.5F, fillColor.toABGR());
  }
  appendRoundedRect(context, thumbX - kThumbRadius, thumbY - kThumbRadius,
                    kThumbRadius * 2.0F, kThumbRadius * 2.0F, kThumbRadius,
                    thumbColor.toABGR());
}

void SnappedSlider::onPointerInputCancelled() {
  cancelInteraction();
}

void SnappedSlider::onPointerEventConsumed(const SDL_Event &event) {
  if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which != SDL_TOUCH_MOUSEID) {
    hovered = false;
  } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP &&
             event.button.button == SDL_BUTTON_LEFT &&
             event.button.which != SDL_TOUCH_MOUSEID && mouseDragging) {
    cancelInteraction();
  } else if ((event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) &&
             !sdl_pointer_event::isMouseSynthesizedTouch(event) &&
             event.tfinger.fingerID == activeTouchId) {
    cancelInteraction();
  }
}

bool SnappedSlider::handleEventsImpl(SDL_Event &event) {
  if (!current.enabled) {
    cancelInteraction();
    return true;
  }

  if (sdl_pointer_event::isMouseSynthesizedTouch(event)) return true;

  float x = 0.0F;
  float y = 0.0F;
  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID || activeTouchId != -1) {
      return true;
    }
    mouseToUi(event.button.x, event.button.y, x, y);
    if (!contains(x, y)) {
      return true;
    }
    mouseDragging = true;
    updateFromX(x);
    return false;
  case SDL_EVENT_MOUSE_MOTION:
    if (event.motion.which == SDL_TOUCH_MOUSEID) return true;
    mouseToUi(event.motion.x, event.motion.y, x, y);
    hovered = contains(x, y);
    if (!mouseDragging) {
      return true;
    }
    updateFromX(x);
    return false;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID || !mouseDragging) {
      return true;
    }
    mouseToUi(event.button.x, event.button.y, x, y);
    updateFromX(x);
    cancelInteraction();
    return false;
  case SDL_EVENT_FINGER_DOWN:
    if (activeTouchId != -1 || mouseDragging) {
      return true;
    }
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, x, y);
    if (!contains(x, y)) {
      return true;
    }
    activeTouchId = event.tfinger.fingerID;
    pressedTouchX = x;
    pressedTouchY = y;
    touchDragging = false;
    ui::invalidate();
    return false;
  case SDL_EVENT_FINGER_MOTION:
    if (event.tfinger.fingerID != activeTouchId) {
      return true;
    }
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, x, y);
    if (!touchDragging) {
      const float dx = std::abs(x - pressedTouchX);
      const float dy = std::abs(y - pressedTouchY);
      if (std::max(dx, dy) < kTouchDragThreshold) return true;
      if (dy >= dx) {
        // Leave vertical intent to the enclosing scroller without changing value.
        cancelInteraction();
        return true;
      }
      touchDragging = true;
    }
    updateFromX(x);
    return false;
  case SDL_EVENT_FINGER_UP:
    if (event.tfinger.fingerID != activeTouchId) {
      return true;
    }
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, x, y);
    {
      const bool commit = touchDragging ||
          (contains(x, y) && std::abs(x - pressedTouchX) < kTouchDragThreshold &&
           std::abs(y - pressedTouchY) < kTouchDragThreshold);
      activeTouchId = -1;
      touchDragging = false;
      ui::invalidate();
      if (commit) updateFromX(x);
      cancelInteraction();
    }
    return false;
  case SDL_EVENT_WINDOW_MOUSE_LEAVE:
  case SDL_EVENT_WINDOW_FOCUS_LOST:
    if (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE ||
        event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
      cancelInteraction();
    }
    return true;
  default:
    return true;
  }
}

bool SnappedSlider::contains(float x, float y) const {
  return x >= static_cast<float>(getX()) &&
         x <= static_cast<float>(getX() + getWidth()) &&
         y >= static_cast<float>(getY()) &&
         y <= static_cast<float>(getY() + getHeight());
}

int SnappedSlider::snappedValueForX(float x) const {
  const float trackWidth =
      std::max(1.0F, static_cast<float>(getWidth()) - kHorizontalInset * 2.0F);
  const float fraction = std::clamp(
      (x - static_cast<float>(getX()) - kHorizontalInset) / trackWidth, 0.0F,
      1.0F);
  const double raw = static_cast<double>(current.minimum) +
                     fraction * (current.maximum - current.minimum);
  const int stepIndex = static_cast<int>(std::lround(
      (raw - static_cast<double>(current.minimum)) / current.step));
  return std::clamp(current.minimum + stepIndex * current.step,
                    current.minimum, current.maximum);
}

void SnappedSlider::updateFromX(float x) {
  const int next = snappedValueForX(x);
  if (next == current.value) {
    return;
  }
  current.value = next;
  interactionChanged = true;
  ui::invalidate();
  if (onValueChanged) {
    onValueChanged(next);
  }
}

void SnappedSlider::cancelInteraction() {
  if (mouseDragging || hovered || activeTouchId != -1) ui::invalidate();
  mouseDragging = false;
  hovered = false;
  activeTouchId = -1;
  touchDragging = false;
  if (std::exchange(interactionChanged, false) && onInteractionFinished) {
    onInteractionFinished();
  }
}
