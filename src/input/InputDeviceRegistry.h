#pragma once

#include "IInputBackend.h"

#include <cstdint>
#include <array>
#include <bitset>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

#include <SDL3/SDL_scancode.h>

class InputDeviceRegistry {
public:
  using BackendFactory =
      std::function<std::unique_ptr<IInputBackend>(input::InputBackendSink)>;
  using InputListener =
      std::function<void(const input::PhysicalInputEvent &event)>;
  using DeviceListener =
      std::function<void(const input::InputDeviceSnapshot &device)>;
  using InterruptionListener =
      std::function<void(const input::InputInterruption &interruption)>;

  struct PointerPosition {
    float x = 0.0F;
    float y = 0.0F;
    // Touch uses normalized screen coordinates; mouse uses SDL window pixels.
    bool normalized = false;
  };
  // Shared across scene subscriptions, including after the pointer is released.
  [[nodiscard]] std::optional<PointerPosition> pointerPosition() const noexcept;

  InputDeviceRegistry();
  explicit InputDeviceRegistry(std::vector<BackendFactory> backendFactories);
  ~InputDeviceRegistry();

  InputDeviceRegistry(const InputDeviceRegistry &) = delete;
  InputDeviceRegistry &operator=(const InputDeviceRegistry &) = delete;

  void handleSdlEvent(const SDL_Event &event);
  // Dispatches this SDL event before returning without polling async backends.
  void handleSdlEventAndDispatch(const SDL_Event &event);
  void pump();
  // Publish pending input edges once after event acquisition, before scene update.
  void advanceLegacyInputFrame(int logicalWidth, int logicalHeight) noexcept;
  // Recheck at external dispatch: an asynchronously loaded skin may hold an older snapshot.
  [[nodiscard]] bool hasCurrentLegacyPressEdge() const noexcept;
  // Recover device topology after application event queue pressure.
  void reconcileSdlDevices();
  // Cancel maintained held state without changing lifecycle or realtime ownership.
  void clearSdlInputState();
  // Main thread only, after a ready interruption has gated gameplay input.
  void completeRealtimeInputFallback();
  void configureGyroscopeTurntable(input::GyroscopeTurntableConfig config);
  void setGyroscopeBindingsPresent(bool present);
  void resetGyroscopeTurntableSession();
  // Claimed classes are delivered to realtime listeners but omitted from the
  // ordinary frame queue, preventing delayed duplicate gameplay edges.
  void setRealtimeInputClaimed(input::DeviceClass deviceClass, bool claimed);
  [[nodiscard]] std::optional<input::PhysicalInputEvent>
  translateRealtimeSdlInput(const SDL_Event &) const;
  std::size_t translateRealtimeSdlInputs(
      const SDL_Event &, std::span<input::PhysicalInputEvent> output,
      bool consumeOnce = false);
  // Thread-safe exact acknowledgement cleanup after application queue discard.
  void discardRealtimeSdlInput(const SDL_Event &event);
  [[nodiscard]] std::optional<std::string>
  realtimeDisconnectedSdlDevice(const SDL_Event &) const;

  // Input subscriptions never inherit events queued before their sequence
  // boundary.
  // Monitoring keeps the sensor active before the first binding is captured.
  std::uint64_t subscribeInput(InputListener listener, bool monitorGyroscope = false);
  // Runs on the producing native callback thread before that input is queued
  // for ordinary frame dispatch. Unsubscribe waits for an active callback.
  std::uint64_t subscribeRealtimeInput(InputListener listener);
  std::uint64_t subscribeRealtimeDevices(DeviceListener listener);
  std::uint64_t subscribeRealtimeInterruptions(InterruptionListener listener);
  std::uint64_t subscribeDevices(DeviceListener listener);
  // Removing a subscription cancels any events not yet delivered to that
  // listener.
  void unsubscribe(std::uint64_t token);

  [[nodiscard]] std::vector<input::InputDeviceSnapshot> snapshot() const;
  [[nodiscard]] input::LegacyInputGeneration
  legacyInputGeneration(int drawableWidth, int drawableHeight) const noexcept;
  [[nodiscard]] bool isConnected(std::string_view stableId) const;
  [[nodiscard]] const std::vector<std::string> &diagnostics() const;

private:
  using QueuedPayload =
      std::variant<input::PhysicalInputEvent, input::InputDeviceSnapshot,
                   input::InputInterruption>;
  struct QueuedEvent {
    std::uint64_t sequence = 0;
    QueuedPayload payload;
  };
  struct InputSubscription {
    std::uint64_t firstEventSequence = 0;
    InputListener listener;
    bool monitorGyroscope = false;
  };
  struct QueueState;
  struct BackendSinkGate;

  void enqueueInput(input::PhysicalInputEvent event);
  void enqueueDevice(input::InputDeviceSnapshot device);
  void dispatchPending();
  void pumpInternal(bool pumpBackends);
  void updateGyroscopeDemand();

  std::shared_ptr<QueueState> queueState_;
  std::vector<std::unique_ptr<IInputBackend>> backends_;
  class SDLInputBackend *sdlInputBackend_ = nullptr;
  mutable std::mutex legacyInputMutex_;
  std::optional<PointerPosition> pointerPosition_;
  std::bitset<SDL_SCANCODE_COUNT> pressedSdlScancodes_;
  std::bitset<input::kLegacyInputMaximumGdxKeyCode + 1> pressedGdxKeys_;
  std::array<std::uint16_t, input::kLegacyInputMaximumGdxKeyCode + 1>
      pressedGdxKeyCounts_{};
  static constexpr std::size_t kLegacyTouchSlots = 20;
  struct LegacyFrameEdges {
    std::bitset<input::kLegacyInputMaximumGdxKeyCode + 1> keys;
    std::bitset<kLegacyTouchSlots> touchDowns;
    bool mouseOrCompletedTap = false;
    double mouseDeltaX = 0.0;
    double mouseDeltaY = 0.0;
    double touchDeltaX = 0.0;
    double touchDeltaY = 0.0;
    double completedDeltaX = 0.0;
    double completedDeltaY = 0.0;

    bool justTouched() const noexcept { return mouseOrCompletedTap || touchDowns.any(); }

    void retireTouch(std::size_t index, bool cancelled) noexcept {
      if (!cancelled && touchDowns[index]) mouseOrCompletedTap = true;
      touchDowns.reset(index);
      if (index != 0) return;
      // Only slot zero contributes pointer motion. Preserve completed
      // contacts if the slot is reused and then cancelled in this frame.
      if (!cancelled) {
        completedDeltaX += touchDeltaX;
        completedDeltaY += touchDeltaY;
      }
      touchDeltaX = touchDeltaY = 0.0;
    }
  };
  LegacyFrameEdges pendingLegacyEdges_;
  LegacyFrameEdges currentLegacyEdges_;
  std::bitset<5> pressedMouseButtons_;
  struct LegacyTouch { std::uint64_t device; std::uint64_t finger; };
  std::array<std::optional<LegacyTouch>, kLegacyTouchSlots> legacyTouches_{};
  std::optional<PointerPosition> legacyPointerPosition_;
  int legacyLogicalWidth_ = 0;
  int legacyLogicalHeight_ = 0;
  mutable std::uint64_t legacyInputSequence_ = 0;
  std::vector<std::shared_ptr<BackendSinkGate>> backendSinkGates_;
  std::unordered_map<std::string, input::InputDeviceSnapshot> devices_;
  std::map<std::uint64_t, InputSubscription> inputListeners_;
  std::map<std::uint64_t, DeviceListener> deviceListeners_;
  std::vector<std::string> diagnostics_;
  std::uint64_t nextSubscriptionToken_ = 1;
  bool pumping_ = false;
  bool repumpRequested_ = false;
  bool repumpBackendsRequested_ = false;
  bool gyroscopeBindingsPresent_ = false;
  bool gyroscopeEnabled_ = false;
};
