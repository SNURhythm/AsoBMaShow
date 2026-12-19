#pragma once

#include "View.h"

#include <functional>

class SnappedSlider final : public View {
public:
  struct State {
    int minimum = 0;
    int maximum = 100;
    int step = 1;
    int value = 0;
    bool enabled = true;
    bool operator==(const State &) const = default;
  };

  explicit SnappedSlider(std::function<void(int)> onValueChanged = {},
                         std::function<void()> onInteractionFinished = {});

  void refresh(const State &state);
  [[nodiscard]] int value() const { return current.value; }
  [[nodiscard]] bool isFocusable() const override {
    return current.enabled && current.minimum < current.maximum && bool(onValueChanged);
  }
  bool navigate(NavigationAction action, int count) override;

protected:
  void renderImpl(RenderContext &context) override;
  bool handleEventsImpl(SDL_Event &event) override;
  void onPointerEventConsumed(const SDL_Event &event) override;
  void onPointerInputCancelled() override;

private:
  State current;
  std::function<void(int)> onValueChanged;
  // Runs once after a changed interaction, including cancellation.
  std::function<void()> onInteractionFinished;
  bool interactionChanged = false;
  bool mouseDragging = false;
  bool hovered = false;
  SDL_FingerID activeTouchId = -1;
  bool touchDragging = false;
  float pressedTouchX = 0.0F;
  float pressedTouchY = 0.0F;

  [[nodiscard]] bool contains(float x, float y) const;
  [[nodiscard]] int snappedValueForX(float x) const;
  void updateFromX(float x);
  void cancelInteraction();
};
