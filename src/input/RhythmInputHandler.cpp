//
// Created by XF on 9/5/2024.
//

#include "RhythmInputHandler.h"
#include "SDLTouchInputSource.h"
#include "../rendering/common.h"
#include "bx/math.h"
#include "../rendering/Camera.h"
#include "../scene/play/GameplayGeometry.h"
#include "../targets.h"
#include <algorithm>
#include <array>
#include <map>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
#include <SDL3/SDL_uikit_rawtouch.h>
#endif

namespace {
constexpr Uint64 kCancelledTouchGraceMs = 50;

bool hasActiveLongNote(FlickState &flickState) {
  if (flickState.activeLongNote == nullptr) {
    return false;
  }
  if (flickState.activeLongNote->IsHolding) {
    return true;
  }
  flickState.activeLongNote = nullptr;
  return false;
}
} // namespace

bool RhythmInputHandler::notifyTouchEvent(SDL_FingerID fingerIndex,
                                          ReplayTouchAction action,
                                          Vector3 normalizedLocation) {
  if (action == ReplayTouchAction::Down) {
    activeTouchPoints[fingerIndex] = normalizedLocation;
  } else if (action == ReplayTouchAction::Move) {
    if (auto active = activeTouchPoints.find(fingerIndex);
        active != activeTouchPoints.end()) {
      active->second = normalizedLocation;
    }
  } else {
    activeTouchPoints.erase(fingerIndex);
  }
  if (touchEventCallback != nullptr) {
    return touchEventCallback(fingerIndex, action, normalizedLocation,
                              touchEventTimestampMicros());
  }
  return false;
}

void RhythmInputHandler::onKeyDown(int keyCode, KeySource keySource) {
  if (applicationBackground) return;
  const auto scancode = InputNormalizer::normalizeScancode(keyCode, keySource);
  SDL_Log("KeyDown: %d (%d)", keyCode, scancode);
  if (logicalInputPipeline != nullptr) {
    logicalInputPipeline->consumeDirectKeyboard(static_cast<int>(scancode),
                                                true);
  }
}
void RhythmInputHandler::onKeyUp(int keyCode, KeySource keySource) {
  SDL_Log("KeyUp: %d", keyCode);
  const auto scancode = InputNormalizer::normalizeScancode(keyCode, keySource);
  if (logicalInputPipeline != nullptr) {
    logicalInputPipeline->consumeDirectKeyboard(static_cast<int>(scancode),
                                                false);
  }
}

Vector3 RhythmInputHandler::normalizedTouchToRenderLocation(
    Vector3 normalizedLocation) const {
  return {normalizedLocation.x * rendering::render_width,
          normalizedLocation.y * rendering::render_height,
          normalizedLocation.z};
}

bool RhythmInputHandler::isLaneOccupied(int lane,
                                        SDL_FingerID exceptFinger) const {
  for (const auto &[fingerId, fingerLane] : fingerToLane) {
    if (fingerId != exceptFinger && fingerLane == lane) {
      return true;
    }
  }
  return false;
}

void RhythmInputHandler::beginFingerLane(SDL_FingerID fingerIndex, int lane,
                                         Vector3 normalizedLocation) {
  fingerToLane[fingerIndex] = lane;
  fingerLanePressed[fingerIndex] = false;
  if (isScratchLane(lane) && !touchConfig.tapToScratch) {
    flickStates[fingerIndex] = FlickState{normalizedLocation.x,
                                          normalizedLocation.y,
                                          SDL_GetTicks(),
                                          true,
                                          0,
                                          nullptr};
    if (touchPressCallback) touchPressCallback(fingerIndex, gameplay::TouchPress::State::AwaitDirection);
    return;
  }

  flickStates.erase(fingerIndex);
  (void)pressFingerLane(fingerIndex, lane, std::nullopt);
  fingerLanePressed[fingerIndex] = true;
}

bms_parser::Note *RhythmInputHandler::pressFingerLane(
    SDL_FingerID finger, int lane, std::optional<int> direction) {
  auto *note = applyTouchLane(lane, true, direction);
  if (touchPressCallback) {
    touchPressCallback(finger, logicalInputPipeline && logicalInputPipeline->touchPressRejected()
        ? gameplay::TouchPress::State::Rejected : gameplay::TouchPress::State::Accepted);
  }
  return note;
}

void RhythmInputHandler::releaseFingerLane(SDL_FingerID fingerIndex) {
  const auto laneIt = fingerToLane.find(fingerIndex);
  if (laneIt == fingerToLane.end()) {
    fingerLanePressed.erase(fingerIndex);
    flickStates.erase(fingerIndex);
    return;
  }

  const int lane = laneIt->second;
  const auto flick = flickStates.find(fingerIndex);
  const std::optional<int> scratchDirection =
      flick != flickStates.end() && flick->second.lastFlickDirection != 0
          ? std::optional<int>(flick->second.lastFlickDirection)
          : std::nullopt;
  const auto pressedIt = fingerLanePressed.find(fingerIndex);
  const bool shouldRelease =
      pressedIt != fingerLanePressed.end() && pressedIt->second;
  fingerToLane.erase(laneIt);
  fingerLanePressed.erase(fingerIndex);
  flickStates.erase(fingerIndex);
  if (shouldRelease) {
    (void)applyTouchLane(lane, false, scratchDirection);
  }
}

void RhythmInputHandler::handleScratchMove(SDL_FingerID fingerIndex,
                                           Vector3 normalizedLocation) {
  if (!flickStates.contains(fingerIndex)) {
    return;
  }
  const auto laneIt = fingerToLane.find(fingerIndex);
  if (laneIt == fingerToLane.end() || !isScratchLane(laneIt->second)) {
    return;
  }

  const int lane = laneIt->second;
  FlickState &flickState = flickStates[fingerIndex];
  if (!flickState.active) {
    return;
  }
  float dx = normalizedLocation.x - flickState.startX;
  float dy = normalizedLocation.y - flickState.startY;
  float distance = sqrtf(dx * dx + dy * dy);
  flickState.startX = normalizedLocation.x;
  flickState.startY = normalizedLocation.y;
  const auto pressedIt = fingerLanePressed.find(fingerIndex);
  const bool hasActiveScratchPress =
      pressedIt != fingerLanePressed.end() && pressedIt->second;
  const auto authoritativeHold = longNoteHeldCallback
                                     ? longNoteHeldCallback(lane)
                                     : std::nullopt;
  const bool hasActiveLongScratchNote = authoritativeHold.has_value()
                                            ? *authoritativeHold
                                            : hasActiveLongNote(flickState);
  const float flickThreshold =
      flickState.lastFlickDirection == 0 ? 0.001f
                                         : (hasActiveLongScratchNote ? 0.01f
                                                                     : 0.002f);
  if (distance > flickThreshold) {
    int direction = dy < 0 ? 1 : -1;
    if (direction != flickState.lastFlickDirection) {
      SDL_Log("Distance: %f, Direction: %d", distance, direction);
      const int previousDirection = flickState.lastFlickDirection;
      flickState.lastFlickDirection = direction;
      if (hasActiveScratchPress) {
        (void)applyTouchLane(lane, false, previousDirection, true);
        fingerLanePressed[fingerIndex] = false;
      }
      auto *note = pressFingerLane(fingerIndex, lane, direction);
      flickState.activeLongNote =
          note != nullptr && note->IsLongNote()
              ? static_cast<bms_parser::LongNote *>(note)
              : nullptr;
      fingerLanePressed[fingerIndex] = true;
    }
  }
}

void RhythmInputHandler::onFingerDown(SDL_FingerID fingerIndex,
                                      Vector3 normalizedLocation) {
  if (applicationBackground) return;
  if (activeTouchPoints.contains(fingerIndex)) return;
  cancelGraceExpiry.erase(fingerIndex);
  // A fresh Down can reuse an ID before the previous cancellation expires.
  // Finish that lane at this ingress timestamp before assigning a new owner.
  if (fingerToLane.contains(fingerIndex)) releaseFingerLane(fingerIndex);
  if (notifyTouchEvent(fingerIndex, ReplayTouchAction::Down,
                       normalizedLocation)) {
    return;
  }

  const auto lane = playfieldTouchLane(normalizedLocation, dragModeEnabled);
  if (!lane.has_value() || isLaneOccupied(*lane, fingerIndex)) {
    return;
  }

  beginFingerLane(fingerIndex, *lane, normalizedLocation);
}
void RhythmInputHandler::onFingerUp(SDL_FingerID fingerIndex,
                                    Vector3 normalizedLocation) {
  cancelGraceExpiry.erase(fingerIndex);
  if (notifyTouchEvent(fingerIndex, ReplayTouchAction::Up,
                       normalizedLocation)) {
    return;
  }
  SDL_Log("FingerUp: %lld, (%f, %f, %f)", static_cast<long long>(fingerIndex),
          normalizedLocation.x, normalizedLocation.y, normalizedLocation.z);
  if (fingerToLane.contains(fingerIndex)) {
    releaseFingerLane(fingerIndex);
  } else {
    fingerLanePressed.erase(fingerIndex);
    flickStates.erase(fingerIndex);
  }
}
void RhythmInputHandler::onFingerMove(SDL_FingerID fingerIndex,
                                      Vector3 normalizedLocation) {
  if (applicationBackground) return;
  if (notifyTouchEvent(fingerIndex, ReplayTouchAction::Move,
                       normalizedLocation)) {
    return;
  }
  //  SDL_Log("FingerMove: %d, (%f, %f, %f)", fingerIndex, normalizedLocation.x,
  //  normalizedLocation.y,
  //          normalizedLocation.z);
  if (dragModeEnabled) {
    const auto targetLane = playfieldTouchLane(normalizedLocation, true);
    const auto currentLaneIt = fingerToLane.find(fingerIndex);
    if (currentLaneIt == fingerToLane.end()) {
      if (targetLane.has_value() &&
          !isLaneOccupied(*targetLane, fingerIndex)) {
        beginFingerLane(fingerIndex, *targetLane, normalizedLocation);
      }
      return;
    }

    const int currentLane = currentLaneIt->second;
    if (!targetLane.has_value()) {
      releaseFingerLane(fingerIndex);
      return;
    }
    if (*targetLane == currentLane) {
      if (isScratchLane(currentLane)) {
        handleScratchMove(fingerIndex, normalizedLocation);
      }
      return;
    }

    releaseFingerLane(fingerIndex);
    if (!isLaneOccupied(*targetLane, fingerIndex)) {
      beginFingerLane(fingerIndex, *targetLane, normalizedLocation);
    }
    return;
  }

  if (fingerToLane.contains(fingerIndex)) {
    const int lane = fingerToLane[fingerIndex];
    if (isScratchLane(lane)) {
      handleScratchMove(fingerIndex, normalizedLocation);
    }
  }
}
void RhythmInputHandler::onFingerCancel(SDL_FingerID fingerIndex,
                                        Vector3 normalizedLocation) {
  if (notifyTouchEvent(fingerIndex, ReplayTouchAction::Cancel,
                       normalizedLocation)) {
    return;
  }
  (void)normalizedLocation;
  if (!fingerToLane.contains(fingerIndex)) {
    flickStates.erase(fingerIndex);
    fingerLanePressed.erase(fingerIndex);
    cancelGraceExpiry.erase(fingerIndex);
    return;
  }
  cancelGraceExpiry[fingerIndex] = SDL_GetTicks() + kCancelledTouchGraceMs;
}

void RhythmInputHandler::releaseExpiredCancelledTouches() {
  if (cancelGraceExpiry.empty()) {
    return;
  }

  const Uint64 now = SDL_GetTicks();
  std::vector<SDL_FingerID> expiredFingers;
  expiredFingers.reserve(cancelGraceExpiry.size());
  for (const auto &[fingerId, expiry] : cancelGraceExpiry) {
    if (now >= expiry) {
      expiredFingers.push_back(fingerId);
    }
  }

  for (const auto fingerId : expiredFingers) {
    cancelGraceExpiry.erase(fingerId);
    releaseFingerLane(fingerId);
  }
}

bool RhythmInputHandler::startListenSDL() {
  if (inputDeviceRegistry == nullptr || inputSubscriptionToken != 0 ||
      deviceSubscriptionToken != 0) {
    return false;
  }
  inputSubscriptionToken = inputDeviceRegistry->subscribeInput(
      [this](const input::PhysicalInputEvent &event) {
        if (applicationBackground) return;
        const auto deviceClass = static_cast<std::size_t>(event.control.deviceClass);
        if (logicalInputPipeline != nullptr &&
            deviceClass < registryDeviceClassEnabled.size() &&
            registryDeviceClassEnabled[deviceClass]) {
          logicalInputPipeline->consumeRegistryEvent(event);
        }
      });
  deviceSubscriptionToken = inputDeviceRegistry->subscribeDevices(
      [this](const input::InputDeviceSnapshot &device) {
        if (!device.connected && logicalInputPipeline != nullptr) {
          logicalInputPipeline->disconnectDevice(device.stableId);
        }
      });
  return true;
}
bool RhythmInputHandler::startListenTouch() {
  if (touchInputSource != nullptr) {
    return false;
  }
  // SDL watchers run separately from scene state on every platform. Legacy
  // pointers are drained by the application owner; native gameplay adapters
  // may install a raw callback that uses copied geometry instead.
  touchInputSource = std::make_unique<SDLTouchInputSource>(true);
  touchInputSource->setHandler(this);
  touchInputSource->setRawEventCallback(touchIngressCallback);
  return touchInputSource->startListen();
}
void RhythmInputHandler::setTouchIngressCallback(
    std::function<void(const SDL_Event &, std::uint64_t)> callback) {
  touchIngressCallback = std::move(callback);
  if (touchInputSource != nullptr) {
    touchInputSource->setRawEventCallback(touchIngressCallback);
  }
  discardPendingTouchEvents();
}
void RhythmInputHandler::stopListen() {
  if (inputDeviceRegistry != nullptr) {
    if (inputSubscriptionToken != 0) {
      inputDeviceRegistry->unsubscribe(inputSubscriptionToken);
      inputSubscriptionToken = 0;
    }
    if (deviceSubscriptionToken != 0) {
      inputDeviceRegistry->unsubscribe(deviceSubscriptionToken);
      deviceSubscriptionToken = 0;
    }
  }
  if (logicalInputPipeline != nullptr) {
    logicalInputPipeline->reset();
  }
  if (touchInputSource != nullptr) {
    touchInputSource->stopListen();
    touchInputSource.reset();
  }
  fingerToLane.clear();
  activeTouchPoints.clear();
  fingerLanePressed.clear();
  flickStates.clear();
  cancelGraceExpiry.clear();
}
void RhythmInputHandler::setApplicationBackground(bool background) {
  applicationBackground = background;
  if (background) cancelInputState();
  else discardPendingTouchEvents();
}

void RhythmInputHandler::cancelInputState() {
  discardPendingTouchEvents();
  if (logicalInputPipeline != nullptr) {
    // Reset resolves held bindings into ordinary logical releases, retaining
    // their gameplay/replay semantics before clearing the ownership state.
    logicalInputPipeline->reset();
  }
}

void RhythmInputHandler::discardPendingTouchEvents() {
  if (touchInputSource != nullptr) {
    touchInputSource->discardPendingEvents();
  }
  // A callback-owned drag may never enter fingerToLane. Close its published
  // touch lifecycle before releasing gameplay lanes, even during a pause.
  auto cancelledTouches = std::move(activeTouchPoints);
  activeTouchPoints.clear();
  for (const auto &[finger, point] : cancelledTouches) {
    (void)notifyTouchEvent(finger, ReplayTouchAction::Cancel, point);
  }
  std::vector<SDL_FingerID> activeFingers;
  activeFingers.reserve(fingerToLane.size());
  for (const auto &[fingerId, lane] : fingerToLane) {
    (void)lane;
    activeFingers.push_back(fingerId);
  }
  for (const SDL_FingerID fingerId : activeFingers) {
    releaseFingerLane(fingerId);
  }
  fingerToLane.clear();
  fingerLanePressed.clear();
  flickStates.clear();
  cancelGraceExpiry.clear();
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  std::array<IOSRawTouchEvent, 64> pendingEvents{};
  while (IOSPopRawTouchEvents(pendingEvents.data(), pendingEvents.size()) != 0) {
  }
#endif
}
void RhythmInputHandler::pumpPendingTouchEvents() {
  if (applicationBackground) {
    discardPendingTouchEvents();
    return;
  }
  if (touchInputSource != nullptr) {
    touchInputSource->pumpPendingEvents();
  }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  std::array<IOSRawTouchEvent, 64> pendingEvents{};
  while (true) {
    const size_t count =
        IOSPopRawTouchEvents(pendingEvents.data(), pendingEvents.size());
    if (count == 0) {
      break;
    }

    for (size_t i = 0; i < count; ++i) {
      const auto &event = pendingEvents[i];
      float uiNormX = 0.0f;
      float uiNormY = 0.0f;
      rendering::normalizedToUiNormalized(event.normalizedX, event.normalizedY,
                                          uiNormX, uiNormY);
      const Vector3 location(uiNormX, uiNormY, 0.0f);
      const SDL_FingerID fingerId = static_cast<SDL_FingerID>(event.fingerId);
      switch (event.phase) {
      case IOSRawTouchPhaseBegan:
        onFingerDown(fingerId, location);
        break;
      case IOSRawTouchPhaseMoved:
        onFingerMove(fingerId, location);
        break;
      case IOSRawTouchPhaseEnded:
        onFingerUp(fingerId, location);
        break;
      case IOSRawTouchPhaseCancelled:
        onFingerCancel(fingerId, location);
        break;
      }
    }
  }
#endif
  releaseExpiredCancelledTouches();
}

void RhythmInputHandler::setPlayAreaWidth(float configuredPlayAreaWidth) {
  if (!std::isfinite(configuredPlayAreaWidth) ||
      configuredPlayAreaWidth <= 0.001f) {
    configuredPlayAreaWidth = gameplay_geometry::kDefaultPlayAreaWidth;
  }
  playAreaWidth = configuredPlayAreaWidth;
  playAreaLeftX = gameplay_geometry::playAreaLeft(playAreaWidth);
}

void RhythmInputHandler::setTouchLaneOrder(
    const std::vector<int> &displayedLaneOrder) {
  if (displayedLaneOrder == laneOrder || displayedLaneOrder.empty()) return;
  for (const int lane : displayedLaneOrder) {
    if (std::find(chartLaneOrder.begin(), chartLaneOrder.end(), lane) ==
            chartLaneOrder.end() ||
        std::count(displayedLaneOrder.begin(), displayedLaneOrder.end(), lane) != 1) {
      return;
    }
  }
  for (const int lane : chartLaneOrder) {
    if (!isScratchLane(lane) &&
        std::find(displayedLaneOrder.begin(), displayedLaneOrder.end(), lane) ==
            displayedLaneOrder.end()) return;
  }
  // Release touches against their original raw lanes before changing hit testing.
  while (!fingerToLane.empty()) {
    releaseFingerLane(fingerToLane.begin()->first);
  }
  cancelGraceExpiry.clear();
  laneOrder = displayedLaneOrder;
  totalLaneCount = static_cast<int>(laneOrder.size());
}

void RhythmInputHandler::setTouchEventCallback(
    std::function<bool(SDL_FingerID, ReplayTouchAction, Vector3, std::uint64_t)> callback,
    std::function<void(SDL_FingerID, gameplay::TouchPress::State)> pressCallback) {
  touchEventCallback = std::move(callback);
  touchPressCallback = std::move(pressCallback);
}

void RhythmInputHandler::setTouchLaneLayout(
    std::optional<gameplay::RealtimeTouchLayout> layout) {
  if (touchLaneLayout.has_value() != layout.has_value() ||
      (touchLaneLayout && layout &&
       touchLaneLayout->revision != layout->revision)) {
    // Preserve held touches across ordinary frames, releasing their original
    // lanes only when the selected layout/topology changes.
    while (!fingerToLane.empty()) {
      releaseFingerLane(fingerToLane.begin()->first);
    }
    cancelGraceExpiry.clear();
  }
  if (layout) layout->touchConfig = touchConfig;
  touchLaneLayout = std::move(layout);
}

std::optional<int> RhythmInputHandler::authoredTouchLane(
    Vector3 normalizedLocation, bool requireInside) const {
  if (!touchLaneLayout || rendering::render_width <= 0 ||
      rendering::render_height <= 0 || rendering::window_width <= 0 ||
      rendering::window_height <= 0 ||
      !std::isfinite(rendering::ui_scale_x) ||
      !std::isfinite(rendering::ui_scale_y) || rendering::ui_scale_x <= 0 ||
      rendering::ui_scale_y <= 0) {
    return std::nullopt;
  }
  // SDLTouchInputSource has converted the event to UI-normalized coordinates.
  // PlaySkinSession publishes lane quads in drawable-normalized coordinates.
  const float x = (normalizedLocation.x * rendering::window_width *
                       rendering::ui_scale_x + rendering::ui_offset_x) /
                  rendering::render_width;
  const float y = (normalizedLocation.y * rendering::window_height *
                       rendering::ui_scale_y + rendering::ui_offset_y) /
                  rendering::render_height;
  const auto index = gameplay::hitTestRealtimeTouchLayout(
      *touchLaneLayout, x, y, requireInside);
  return index ? std::optional<int>(touchLaneLayout->laneRegions[*index].lane)
               : std::nullopt;
}

std::optional<int> RhythmInputHandler::playfieldTouchLane(
    Vector3 normalizedLocation, bool requireInside) const {
  if (touchLaneLayout) return authoredTouchLane(normalizedLocation, requireInside);
  if (laneOrder.empty() || totalLaneCount <= 0) return std::nullopt;
  const int line = touchToLaneIndex(normalizedTouchToRenderLocation(normalizedLocation));
  if (line < 0 || line >= totalLaneCount) {
    if (touchConfig.sideTapMode == input::SideTapMode::Ignore) return std::nullopt;
    if (touchConfig.sideTapMode == input::SideTapMode::Scratch && touchConfig.tapToScratch) {
      for (std::size_t index = 0; index < laneOrder.size(); ++index) {
        const int lane = laneOrder[line < 0 ? index : laneOrder.size() - 1 - index];
        if (isScratchLane(lane)) return lane;
      }
      return std::nullopt;
    }
    if (requireInside) return std::nullopt;
  }
  return clampLane(line);
}

int RhythmInputHandler::clampLane(int lane) const {
  if (laneOrder.empty()) {
    return 0;
  }
  const int clampedLane =
      std::clamp(lane, 0, static_cast<int>(laneOrder.size()) - 1);
  return laneOrder[clampedLane];
}
bool RhythmInputHandler::isScratchLane(int lane) const {
  if (keyMode == 24 || keyMode == 48) return false;
  return (scratchLaneCount > 0 && lane == 7) ||
         (scratchLaneCount > 1 && lane == 15);
}
int RhythmInputHandler::touchToLaneIndex(Vector3 location) const {
  if (totalLaneCount <= 0) {
    return 0;
  }
  const bx::Vec3 nearPoint = rendering::game_camera.deproject(
      location.x, location.y, rendering::game_camera.getNearClip());
  const bx::Vec3 farPoint = rendering::game_camera.deproject(
      location.x, location.y, rendering::game_camera.getFarClip());
  bx::Vec3 ray = {farPoint.x - nearPoint.x, farPoint.y - nearPoint.y,
                  farPoint.z - nearPoint.z};

  bx::Vec3 position = nearPoint;
  if (std::abs(ray.z) > 0.0001f) {
    const float t = -nearPoint.z / ray.z;
    position = {nearPoint.x + ray.x * t, nearPoint.y + ray.y * t,
                nearPoint.z + ray.z * t};
  }
  return static_cast<int>(
      std::floor((position.x - playAreaLeftX) * totalLaneCount /
                 playAreaWidth));
}

std::optional<int> RhythmInputHandler::touchToLaneIfInside(
    Vector3 location) const {
  const int line = touchToLaneIndex(location);
  if (totalLaneCount <= 0 || line < 0 || line >= totalLaneCount ||
      laneOrder.empty()) {
    return std::nullopt;
  }
  return laneOrder[line];
}

int RhythmInputHandler::touchToLane(Vector3 location) {
  SDL_Log("Touch to lane: %f, %f, %f", location.x, location.y, location.z);
  const int line = touchToLaneIndex(location);
  const int lane = clampLane(line);
  SDL_Log("Touch to lane: %d", lane);
  return lane;
}

void RhythmInputHandler::setBindings(
    const InputProfile &profile, std::vector<input::InputScope> activeScopes) {
  const auto next = profile.playfieldTouchForKeyMode(activeScopes.empty() ? keyMode : activeScopes.front().keyMode);
  if (next != touchConfig) discardPendingTouchEvents();
  touchConfig = next;
  if (touchLaneLayout) touchLaneLayout->touchConfig = touchConfig;
  logicalInputPipeline->setBindings(profile, std::move(activeScopes));
}

void RhythmInputHandler::setLongNoteHeldCallback(
    std::function<std::optional<bool>(int)> callback) {
  longNoteHeldCallback = std::move(callback);
}

void RhythmInputHandler::setDragModeEnabled(bool enabled) {
  dragModeEnabled = enabled;
}

void RhythmInputHandler::setRegistryDeviceClassEnabled(
    input::DeviceClass deviceClass, bool enabled) {
  const auto index = static_cast<std::size_t>(deviceClass);
  if (index < registryDeviceClassEnabled.size()) {
    registryDeviceClassEnabled[index] = enabled;
  }
}
RhythmInputHandler::RhythmInputHandler(
    IRhythmControl *control, const bms_parser::ChartMeta &meta,
    InputDeviceRegistry &registry, const InputProfile &profile,
    std::vector<input::InputScope> activeScopes,
    LogicalGameplayInputAdapter::CommandCallback commandCallback,
    float configuredPlayAreaWidth, LogicalGameplayRegistryPolicy registryPolicy,
    LogicalGameplayInputAdapter::AppliedTransitionCallback
        configuredAppliedTransitionCallback)
    : inputDeviceRegistry(&registry), keyMode(meta.KeyMode), control(control) {
  touchConfig = profile.playfieldTouchForKeyMode(activeScopes.empty() ? keyMode : activeScopes.front().keyMode);
  logicalInputPipeline = std::make_unique<LogicalGameplayInputPipeline>(
      *control, profile, std::move(activeScopes), std::move(commandCallback),
      registryPolicy, std::move(configuredAppliedTransitionCallback));
  chartLaneOrder = meta.GetTotalLaneIndices();
  laneOrder = chartLaneOrder;
  totalLaneCount = static_cast<int>(laneOrder.size());
  scratchLaneCount = meta.GetScratchLaneCount();
  if (!std::isfinite(configuredPlayAreaWidth) ||
      configuredPlayAreaWidth <= 0.001f) {
    configuredPlayAreaWidth = gameplay_geometry::kDefaultPlayAreaWidth;
  }
  playAreaWidth = configuredPlayAreaWidth;
  playAreaLeftX = gameplay_geometry::playAreaLeft(playAreaWidth);
}

RhythmInputHandler::~RhythmInputHandler() { stopListen(); }

bms_parser::Note *RhythmInputHandler::applyTouchLane(
    int lane, bool pressed, std::optional<int> scratchDirection, bool backSpin) {
  if (logicalInputPipeline == nullptr) {
    return nullptr;
  }
  const int player = keyMode == 48 ? (lane >= 26 ? 2 : 1)
                     : (keyMode == 10 || keyMode == 14) && lane >= 8 ? 2 : 1;
  return logicalInputPipeline->consumePhysicalTouchLane(
      {.player = player, .keyMode = keyMode}, lane, pressed,
      scratchDirection, touchEventTimestampMicros(), backSpin);
}

void RhythmInputHandler::applyRoutedTouchInput(
    const gameplay::RealtimeGameplayInput &input) {
  if (logicalInputPipeline == nullptr || !input.hasReplayControl) return;
  input::LogicalActionKind kind;
  switch (input.replayControl.kind) {
  case replay::LogicalControlKind::Lane: kind = input::LogicalActionKind::Lane; break;
  case replay::LogicalControlKind::ScratchClockwise:
    kind = input::LogicalActionKind::ScratchClockwise; break;
  case replay::LogicalControlKind::ScratchCounterClockwise:
    kind = input::LogicalActionKind::ScratchCounterClockwise; break;
  case replay::LogicalControlKind::Start: kind = input::LogicalActionKind::Start; break;
  case replay::LogicalControlKind::Select: kind = input::LogicalActionKind::Select; break;
  }
  const bool pressed = input.type == gameplay::RealtimeGameplayInputType::Press;
  (void)logicalInputPipeline->consumeTouchTransition(
      {.scope = {.player = input.replayControl.player, .keyMode = keyMode},
       .action = {.kind = kind, .lane = input.lane},
       .pressed = pressed,
       .value = pressed ? 1.0F : 0.0F,
       .timestampMicros = static_cast<std::uint64_t>(std::max<std::int64_t>(0, input.steadyTimestampMicros))},
      input.backSpin);
}
