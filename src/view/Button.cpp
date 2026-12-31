//
// Created by XF on 8/25/2024.
//

#include "Button.h"

#include "../input/SDLPointerEvent.h"

#include <cmath>
#include <utility>

namespace {
constexpr float kPi = 3.14159265358979323846f;

bool isInsideButton(const Button &button, float uiX, float uiY) {
  return uiX >= button.getX() && uiX <= button.getX() + button.getWidth() &&
         uiY >= button.getY() && uiY <= button.getY() + button.getHeight();
}

void mouseEventToUi(const SDL_MouseButtonEvent &event, int &uiX, int &uiY) {
  const int screenX = static_cast<int>(event.x * rendering::widthScale);
  const int screenY = static_cast<int>(event.y * rendering::heightScale);
  rendering::screenToUi(screenX, screenY, uiX, uiY);
}

void mouseCoordsToUi(int rawX, int rawY, int &uiX, int &uiY) {
  const int screenX = static_cast<int>(rawX * rendering::widthScale);
  const int screenY = static_cast<int>(rawY * rendering::heightScale);
  rendering::screenToUi(screenX, screenY, uiX, uiY);
}

void fingerEventToUi(const SDL_TouchFingerEvent &event, float &uiX,
                     float &uiY) {
  rendering::normalizedToUi(event.x, event.y, uiX, uiY);
}

void drawButtonRect(const RenderContext &context, int x, int y, int width,
                    int height, float radius, const Color &color) {
  if (width <= 0 || height <= 0 || color.a == 0) {
    return;
  }
  radius = std::clamp(radius, 0.0f,
                      static_cast<float>(std::min(width, height)) * 0.5f);
  std::array<rendering::PosColorVertex, 53> vertices;
  std::array<uint16_t, 156> indices;
  uint16_t vertexCount = 0;
  uint16_t indexCount = 0;
  const uint32_t abgr = color.toABGR();
  if (radius > 0.5f) {
    const int segments =
        std::clamp(static_cast<int>(std::ceil(radius / 4.0f)), 4, 12);
    const uint16_t ringVertexCount = static_cast<uint16_t>((segments + 1) * 4);
    vertices[vertexCount++] = {
        static_cast<float>(x) + static_cast<float>(width) * 0.5f,
        static_cast<float>(y) + static_cast<float>(height) * 0.5f, 0.0f, abgr};
    const auto appendCorner = [&](float cx, float cy, float startAngle) {
      for (int i = 0; i <= segments; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(segments);
        const float angle = startAngle + t * (kPi * 0.5f);
        vertices[vertexCount++] = {cx + std::cos(angle) * radius,
                                   cy + std::sin(angle) * radius, 0.0f, abgr};
      }
    };
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const float fw = static_cast<float>(width);
    const float fh = static_cast<float>(height);
    appendCorner(fx + fw - radius, fy + radius, -kPi * 0.5f);
    appendCorner(fx + fw - radius, fy + fh - radius, 0.0f);
    appendCorner(fx + radius, fy + fh - radius, kPi * 0.5f);
    appendCorner(fx + radius, fy + radius, kPi);
    for (uint16_t i = 0; i < ringVertexCount; ++i) {
      indices[indexCount++] = 0;
      indices[indexCount++] = static_cast<uint16_t>(i + 1);
      indices[indexCount++] =
          static_cast<uint16_t>((i + 1) % ringVertexCount + 1);
    }
  } else {
    vertices[vertexCount++] = {static_cast<float>(x), static_cast<float>(y),
                               0.0f, abgr};
    vertices[vertexCount++] = {static_cast<float>(x + width),
                               static_cast<float>(y), 0.0f, abgr};
    vertices[vertexCount++] = {static_cast<float>(x + width),
                               static_cast<float>(y + height), 0.0f, abgr};
    vertices[vertexCount++] = {static_cast<float>(x),
                               static_cast<float>(y + height), 0.0f, abgr};
    indices = {0, 1, 2, 0, 2, 3};
    indexCount = 6;
  }
  static const bgfx::ProgramHandle kSimpleProgram =
      rendering::ShaderManager::getInstance().getProgram(SHADER_SIMPLE);
  context.appendUiColor(
      std::span(vertices).first(vertexCount), std::span(indices).first(indexCount),
      context.makeUiBatchState(kSimpleProgram,
                               BGFX_STATE_WRITE_RGB | BGFX_STATE_BLEND_ALPHA |
                                   BGFX_STATE_MSAA));
}
} // namespace

namespace {
void syncContentFrame(Button &button, View *contentView, bool updateSize) {
  if (contentView == nullptr) {
    return;
  }
  contentView->setPositionNoLayout(button.getX(), button.getY(),
                                   YGPositionTypeAbsolute);
  if (updateSize) {
    contentView->setSize(button.getWidth(), button.getHeight());
  }
}
} // namespace

void Button::renderImpl(RenderContext &context) {
  const bool isPressed = mousePressedInside || activeTouchId != -1;
  Color background = normalBackgroundColor;
  Color border = normalBorderColor;
  if (isPressed) {
    background = pressedBackgroundColor;
    border = pressedBorderColor;
  } else if (isHovered) {
    background = hoverBackgroundColor;
    border = hoverBorderColor;
  }
  const float radius = getCornerRadius();
  if (hasStyledBorder && styleBorderWidth > 0) {
    if (radius <= 0.5f) {
      // Square application controls must not put an opaque border under their
      // translucent fill. Keep the rounded gameplay path unchanged.
      const int inset = std::min({styleBorderWidth, getWidth() / 2, getHeight() / 2});
      drawButtonRect(context, getX(), getY(), getWidth(), inset, 0, border);
      drawButtonRect(context, getX(), getY() + getHeight() - inset,
                     getWidth(), inset, 0, border);
      drawButtonRect(context, getX(), getY() + inset, inset,
                     getHeight() - 2 * inset, 0, border);
      drawButtonRect(context, getX() + getWidth() - inset, getY() + inset, inset,
                     getHeight() - 2 * inset, 0, border);
    } else {
      drawButtonRect(context, getX(), getY(), getWidth(), getHeight(), radius,
                     border);
    }
  }
  if (hasStyledBackground) {
    const int inset = hasStyledBorder ? styleBorderWidth : 0;
    drawButtonRect(context, getX() + inset, getY() + inset,
                   getWidth() - inset * 2, getHeight() - inset * 2,
                   std::max(0.0f, radius - inset), background);
  }

  ScissorScope scissor(context, getX(), getY(), getWidth(), getHeight());
  if (contentView) {
    contentView->render(context);
  }
}

void Button::setOnClickListener(std::function<void()> listener) {
  this->onClickListener = listener;
}

bool Button::navigate(NavigationAction action, int) {
  if (action != NavigationAction::Confirm || !isFocusable()) return false;
  // A click can destroy this button and its owning scene.
  auto click = onClickListener;
  click();
  return true;
}

void Button::setEnabled(bool value) {
  if (enabled == value) return;
  enabled = value;
  ui::invalidate();
  if (!enabled) {
    mousePressedInside = false;
    isHovered = false;
    activeTouchId = -1;
  }
}

void Button::setContentView(View *view) {
  if (contentView.get() == view) {
    return;
  }
  contentView.reset(view);
  ui::invalidate();
  if (contentView) {
    contentView->setAutoFitText(true);
  }
  syncContentFrame(*this, contentView.get(), true);
}

Button *Button::setBackgroundColors(const Color &normal, const Color &hover,
                                    const Color &pressed) {
  normalBackgroundColorProvider = nullptr;
  hoverBackgroundColorProvider = nullptr;
  pressedBackgroundColorProvider = nullptr;
  if (hasStyledBackground && normalBackgroundColor.toABGR() == normal.toABGR() &&
      hoverBackgroundColor.toABGR() == hover.toABGR() &&
      pressedBackgroundColor.toABGR() == pressed.toABGR()) return this;
  ui::invalidate();
  normalBackgroundColor = normal;
  hoverBackgroundColor = hover;
  pressedBackgroundColor = pressed;
  hasStyledBackground = true;
  return this;
}

Button *Button::setThemedBackgroundColors(ThemeColorProvider normal,
                                          ThemeColorProvider hover,
                                          ThemeColorProvider pressed) {
  const bool wasStyled = hasStyledBackground;
  const std::array previous{normalBackgroundColor.toABGR(),
                            hoverBackgroundColor.toABGR(), pressedBackgroundColor.toABGR()};
  normalBackgroundColorProvider = std::move(normal);
  hoverBackgroundColorProvider = std::move(hover);
  pressedBackgroundColorProvider = std::move(pressed);
  if (normalBackgroundColorProvider) {
    normalBackgroundColor = normalBackgroundColorProvider();
  }
  if (hoverBackgroundColorProvider) {
    hoverBackgroundColor = hoverBackgroundColorProvider();
  }
  if (pressedBackgroundColorProvider) {
    pressedBackgroundColor = pressedBackgroundColorProvider();
  }
  hasStyledBackground = true;
  if (!wasStyled || previous != std::array{normalBackgroundColor.toABGR(),
      hoverBackgroundColor.toABGR(), pressedBackgroundColor.toABGR()}) ui::invalidate();
  return this;
}

Button *Button::setBorderColors(const Color &normal, const Color &hover,
                                const Color &pressed) {
  normalBorderColorProvider = nullptr;
  hoverBorderColorProvider = nullptr;
  pressedBorderColorProvider = nullptr;
  if (hasStyledBorder && normalBorderColor.toABGR() == normal.toABGR() &&
      hoverBorderColor.toABGR() == hover.toABGR() &&
      pressedBorderColor.toABGR() == pressed.toABGR()) return this;
  ui::invalidate();
  normalBorderColor = normal;
  hoverBorderColor = hover;
  pressedBorderColor = pressed;
  hasStyledBorder = true;
  return this;
}

Button *Button::setThemedBorderColors(ThemeColorProvider normal,
                                      ThemeColorProvider hover,
                                      ThemeColorProvider pressed) {
  const bool wasStyled = hasStyledBorder;
  const std::array previous{normalBorderColor.toABGR(),
                            hoverBorderColor.toABGR(), pressedBorderColor.toABGR()};
  normalBorderColorProvider = std::move(normal);
  hoverBorderColorProvider = std::move(hover);
  pressedBorderColorProvider = std::move(pressed);
  if (normalBorderColorProvider) {
    normalBorderColor = normalBorderColorProvider();
  }
  if (hoverBorderColorProvider) {
    hoverBorderColor = hoverBorderColorProvider();
  }
  if (pressedBorderColorProvider) {
    pressedBorderColor = pressedBorderColorProvider();
  }
  hasStyledBorder = true;
  if (!wasStyled || previous != std::array{normalBorderColor.toABGR(),
      hoverBorderColor.toABGR(), pressedBorderColor.toABGR()}) ui::invalidate();
  return this;
}

Button *Button::setStyledBorderWidth(int width) {
  width = std::max(0, width);
  if (styleBorderWidth == width) return this;
  styleBorderWidth = width;
  ui::invalidate();
  return this;
}

void Button::onThemeChanged() {
  View::onThemeChanged();
  const std::array previous{normalBackgroundColor.toABGR(),
      hoverBackgroundColor.toABGR(), pressedBackgroundColor.toABGR(),
      normalBorderColor.toABGR(), hoverBorderColor.toABGR(),
      pressedBorderColor.toABGR()};
  if (normalBackgroundColorProvider) {
    normalBackgroundColor = normalBackgroundColorProvider();
  }
  if (hoverBackgroundColorProvider) {
    hoverBackgroundColor = hoverBackgroundColorProvider();
  }
  if (pressedBackgroundColorProvider) {
    pressedBackgroundColor = pressedBackgroundColorProvider();
  }
  if (normalBorderColorProvider) {
    normalBorderColor = normalBorderColorProvider();
  }
  if (hoverBorderColorProvider) {
    hoverBorderColor = hoverBorderColorProvider();
  }
  if (pressedBorderColorProvider) {
    pressedBorderColor = pressedBorderColorProvider();
  }
  if (previous != std::array{normalBackgroundColor.toABGR(),
          hoverBackgroundColor.toABGR(), pressedBackgroundColor.toABGR(),
          normalBorderColor.toABGR(), hoverBorderColor.toABGR(),
          pressedBorderColor.toABGR()}) ui::invalidate();
}

void Button::propagateThemeChange() {
  View::propagateThemeChange();
  if (contentView) {
    contentView->propagateThemeChange();
  }
}

Button::~Button() = default;
void Button::propagateLanguageChange() {
  View::propagateLanguageChange();
  if (contentView) {
    contentView->propagateLanguageChange();
  }
}

void Button::onLayout() { syncContentFrame(*this, contentView.get(), true); }

void Button::onMove(int newX, int newY) {
  (void)newX;
  (void)newY;
  syncContentFrame(*this, contentView.get(), false);
}

void Button::onResize(int newWidth, int newHeight) {
  (void)newWidth;
  (void)newHeight;
  syncContentFrame(*this, contentView.get(), true);
}

void Button::onPointerInputCancelled() {
  if (mousePressedInside || isHovered || activeTouchId != -1) ui::invalidate();
  mousePressedInside = false;
  isHovered = false;
  activeTouchId = -1;
  if (contentView) contentView->cancelPointerInput();
}

void Button::onPointerEventConsumed(const SDL_Event &event) {
  switch (event.type) {
  case SDL_EVENT_MOUSE_MOTION:
    if (event.motion.which != SDL_TOUCH_MOUSEID) {
      isHovered = false;
    }
    break;
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event.button.button == SDL_BUTTON_LEFT &&
        event.button.which != SDL_TOUCH_MOUSEID) {
      mousePressedInside = false;
    }
    break;
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_CANCELED:
    if (!sdl_pointer_event::isMouseSynthesizedTouch(event) &&
        event.tfinger.fingerID == activeTouchId) {
      activeTouchId = -1;
      isHovered = false;
    }
    break;
  default:
    break;
  }
  if (contentView) {
    contentView->notifyPointerEventConsumed(event);
  }
}

bool Button::handleEventsImpl(SDL_Event &event) {
  EventDispatchLifetime lifetime(*this);
  if (!enabled) {
    mousePressedInside = false;
    isHovered = false;
    activeTouchId = -1;
    switch (event.type) {
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP: {
      int uiX = 0;
      int uiY = 0;
      mouseEventToUi(event.button, uiX, uiY);
      return !isInsideButton(*this, uiX, uiY);
    }
    case SDL_EVENT_MOUSE_MOTION:
    case SDL_EVENT_FINGER_MOTION:
      // ScrollView treats consumed motion as a captured child drag. Inert
      // buttons leave motion available to scrollers, as enabled buttons do.
      return true;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_UP: {
      float uiX = 0.0f;
      float uiY = 0.0f;
      fingerEventToUi(event.tfinger, uiX, uiY);
      return !isInsideButton(*this, uiX, uiY);
    }
    default:
      return true;
    }
  }
  if (sdl_pointer_event::isMouseSynthesizedTouch(event)) {
    return true;
  }
  if (contentView) {
    if (!contentView->handleEvents(event)) {
      if (lifetime.alive()) onPointerEventConsumed(event);
      return false;
    }
    if (!lifetime.alive()) return false;
  }

  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID) {
      return true;
    }

    int uiX = 0;
    int uiY = 0;
    mouseEventToUi(event.button, uiX, uiY);
    mousePressedInside = isInsideButton(*this, uiX, uiY);
    return !mousePressedInside;
  }
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID) {
      return true;
    }

    const bool wasPressedInside = mousePressedInside;
    mousePressedInside = false;
    if (!wasPressedInside) {
      return true;
    }

    int uiX = 0;
    int uiY = 0;
    mouseEventToUi(event.button, uiX, uiY);
    if (isInsideButton(*this, uiX, uiY) && onClickListener) {
      onClickListener();
    }
    return false;
  }
  case SDL_EVENT_MOUSE_MOTION: {
    if (event.motion.which == SDL_TOUCH_MOUSEID) {
      return true;
    }
    int uiX = 0;
    int uiY = 0;
    mouseCoordsToUi(event.motion.x, event.motion.y, uiX, uiY);
    isHovered = isInsideButton(*this, uiX, uiY);
    break;
  }
  case SDL_EVENT_FINGER_DOWN: {
    if (activeTouchId != -1) {
      return true;
    }

    float uiX = 0.0f;
    float uiY = 0.0f;
    fingerEventToUi(event.tfinger, uiX, uiY);
    if (!isInsideButton(*this, uiX, uiY)) {
      return true;
    }

    activeTouchId = event.tfinger.fingerID;
    return false;
  }
  case SDL_EVENT_FINGER_UP: {
    if (event.tfinger.fingerID != activeTouchId) {
      return true;
    }

    activeTouchId = -1;
    isHovered = false;
    float uiX = 0.0f;
    float uiY = 0.0f;
    fingerEventToUi(event.tfinger, uiX, uiY);
    if (isInsideButton(*this, uiX, uiY) && onClickListener) {
      onClickListener();
    }
    return false;
  }
  case SDL_EVENT_WINDOW_MOUSE_LEAVE:
    if (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE) {
      isHovered = false;
    }
    break;
  default:
    break;
  }

  return true;
}
