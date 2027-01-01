#include "input/GyroscopeInputBackendCore.h"
#include "input/InputDeviceRegistry.h"
#include "input/NativeKeyboardInputState.h"
#include "input/QueuedMidiInputBackend.h"
#include "input/RealtimePhysicalInputRouter.h"
#include "scene/SettingsSceneInputLayout.h"
#include "input/InputCaptureController.h"
#include "settings/NumericInput.h"

#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace input;

struct Midi final : QueuedMidiInputBackend {
  explicit Midi(InputBackendSink sink, bool direct) : QueuedMidiInputBackend(std::move(sink), direct) {}
  bool start(std::string &) override { openQueue(); return true; }
  void stop() override { closeQueue(); }
  InputDeviceSnapshot snapshot{"midi:test", "Pad", DeviceClass::Midi, true};
  void connect() { beginDeviceActivation(snapshot).commit(); }
  void remove() { resetImmediateParser(snapshot.stableId); enqueueDeviceDisconnect(snapshot); }
  void sample(bool direct) {
    if (direct) enqueuePacket(snapshot.stableId, {0x90, 60, 127}, 100);
    else publishPacketImmediately(snapshot.stableId, std::array<std::uint8_t, 3>{0x90, 60, 127}, 100);
  }
};

void midi(bool direct, bool pumpBefore) {
  Midi *midi = nullptr;
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{[&](InputBackendSink sink) {
    auto backend = std::make_unique<Midi>(std::move(sink), direct);
    midi = backend.get();
    return backend;
  }});
  InputProfile profile;
  profile.bindings.push_back({.id = "note", .control = {"midi:test", DeviceClass::Midi, ControlKind::MidiNote, 60}});
  std::string published, edges;
  RealtimePhysicalInputRouter router(profile, makeGameplayInputScopes(7), [&](const auto &edge) {
    edges += edge.type == RealtimePhysicalInputTransitionType::Press ? 'P' : 'R';
    return true;
  });
  router.setGameplayEnabled(true, 1);
  registry.setRealtimeInputClaimed(DeviceClass::Midi, true);
  auto inputToken = registry.subscribeRealtimeInput([&](const auto &event) {
    published += 'N';
    router.consume(event, 100);
  });
  auto deviceToken = registry.subscribeRealtimeDevices([&](const auto &device) {
    if (device.deviceClass != DeviceClass::Midi) return;
    published += device.connected ? 'C' : 'D';
    if (!device.connected) router.disconnectDevice(device.stableId, 200);
  });
  midi->connect();
  registry.pump();
  published.clear();
  midi->remove();
  midi->connect();
  if (pumpBefore) registry.pump();
  midi->sample(direct);
  registry.pump();
  std::cout << "MIDI direct=" << direct << " pumpBefore=" << pumpBefore << " order=" << published
            << " edges=" << edges << " connected=" << registry.isConnected("midi:test") << '\n';
  registry.unsubscribe(inputToken);
  registry.unsubscribe(deviceToken);
}

void gyro(bool pumpBefore, bool highThreshold) {
  InputProfile profile;
  profile.bindings.push_back({.id = "gyro", .control = {std::string(kGyroscopeTurntableStableId),
      DeviceClass::Gyroscope, ControlKind::Axis, 0, ControlDirection::Positive}});
  if (highThreshold) {
    auto &b = profile.bindings.front();
    b.deadZone = .8F;
    b.releaseThreshold = .9F;
    b.activationThreshold = 1;
  }
  std::vector<std::string> diagnostics;
  profile.sanitize(diagnostics);
  if (!diagnostics.empty()) throw std::runtime_error("invalid profile");
  std::string edges;
  RealtimePhysicalInputRouter router(profile, makeGameplayInputScopes(7), [&](const auto &edge) {
    edges += edge.type == RealtimePhysicalInputTransitionType::Press ? 'P' : 'R';
    edges += std::to_string(edge.steadyTimestampMicros / 1000);
    return true;
  });
  router.setGameplayEnabled(true, 0);
  GyroscopeInputBackendCore core({.enqueueInput = [&](const auto &e) { router.consume(e, e.timestampMicros); }});
  core.configure({.stepAngleDegrees = 3, .releaseDelayMs = 60}, 0);
  core.start(true, 0);
  core.setEnabled(true, 0);
  if (core.takeCommand() != GyroscopeSensorCommand::Start) throw std::runtime_error("no start");
  core.sensorStartSucceeded(0);
  for (int ms = 0; ms <= 72; ms += 8) {
    if (ms == 72 && pumpBefore) core.pump(69'000);
    core.observe({.headingDegrees = ms == 0 ? 0.0 : ms == 72 ? 6.0 : 3.0,
                  .clockwiseRateDegreesPerSecond = ms == 0 || ms == 72 ? 750.0 : 0.0,
                  .sensorTimestampSeconds = ms / 1000.0, .usableAccuracy = true}, ms * 1000);
    core.pump(ms * 1000);
  }
  core.pump(132'000);
  auto caps = settings_scene::inputBindingEditorCapabilities(profile.bindings.front().control.kind);
  std::cout << "gyro extraPump=" << pumpBefore << " high=" << highThreshold
            << " editable=" << caps.deadZone << caps.activationThreshold << caps.releaseThreshold
            << " edges=" << edges << '\n';
}

void keyboard(bool regain) {
  std::string edges;
  NativeKeyboardInputState keys([&](const auto &e) { edges += e.normalizedValue > 0 ? 'P' : 'R'; });
  keys.setClaimed(true, 100);
  if (regain) keys.setFocused(false, 1000);
  keys.setFocused(true, 12'000);
  keys.consume(0, SDL_SCANCODE_S, true, 10'000);
  keys.consume(0, SDL_SCANCODE_S, false, 13'000);
  std::cout << "keyboard regained=" << regain << " edges=" << edges << '\n';
}

void cancel(bool cancelled) {
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  SDL_Event key{};
  key.type = SDL_EVENT_KEY_DOWN;
  key.key.scancode = SDL_SCANCODE_RETURN;
  registry.handleSdlEvent(key);
  if (cancelled) {
    SDL_Event event{};
    event.type = SDL_EVENT_FINGER_CANCELED;
    event.tfinger.touchID = 1;
    event.tfinger.fingerID = 2;
    registry.handleSdlEvent(event);
  }
  registry.advanceLegacyInputFrame(100, 100);
  auto state = registry.legacyInputGeneration(100, 100);
  std::cout << "cancel=" << cancelled << " held=" << state.pressedGdxKeys.test(66)
            << " pressed=" << state.justPressedGdxKeys.test(66)
            << " edge=" << registry.hasCurrentLegacyPressEdge() << '\n';
}

void keyboardOrder(bool byDevice) {
  std::string edges;
  NativeKeyboardInputState keys([&](const auto &e) {
    edges += e.normalizedValue > 0 ? 'P' : 'R';
    edges += std::to_string(e.timestampMicros);
  });
  keys.setClaimed(true, 100);
  keys.consume(1, SDL_SCANCODE_S, true, 1000);
  if (byDevice) keys.consume(0, SDL_SCANCODE_S, true, 11000);
  keys.consume(1, SDL_SCANCODE_S, false, 10000);
  if (!byDevice) keys.consume(0, SDL_SCANCODE_S, true, 11000);
  keys.consume(0, SDL_SCANCODE_S, false, 20000);
  std::cout << "keyboard byDevice=" << byDevice << " edges=" << edges << '\n';
}

void monitor(bool addKey) {
  InputBackendSink emitter;
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{[&](InputBackendSink sink) {
    emitter = sink;
    return std::make_unique<Midi>(std::move(sink), false);
  }});
  InputProfile profile;
  InputCaptureController capture(registry, profile, {});
  const auto id = std::string(kGyroscopeTurntableStableId);
  emitter.enqueueDevice({.stableId = id, .deviceClass = DeviceClass::Gyroscope,
                         .connected = true, .status = InputDeviceStatus::Ready});
  const PhysicalControl axis{id, DeviceClass::Gyroscope, ControlKind::Axis, 0};
  emitter.enqueueInput({.control = axis, .rawValue = 1, .normalizedValue = 1});
  registry.pump();
  const auto before = capture.monitorSample().value();
  emitter.enqueueInput({.control = axis, .rawValue = 0, .normalizedValue = 0});
  if (addKey) emitter.enqueueInput({.control = {"keyboard", DeviceClass::Keyboard, ControlKind::Key,
                                               SDL_SCANCODE_S}, .rawValue = 1, .normalizedValue = 1});
  registry.pump();
  const auto after = capture.monitorSample().value();
  std::cout << "monitor key=" << addKey << " before=" << before.normalizedValue
            << " after=" << after.control.deviceId << "/" << after.normalizedValue << '\n';
}

void threshold() {
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  InputProfile profile;
  const PhysicalControl axis{"pad", DeviceClass::GameController, ControlKind::Axis,
                              0, ControlDirection::Positive};
  profile.bindings.push_back({.id = "stick", .control = axis});
  int saves = 0;
  InputCaptureController capture(registry, profile, [&](const auto &, auto &) { ++saves; return true; });
  const auto pressed = [&] {
    int count = 0;
    RealtimePhysicalInputRouter router(profile, makeGameplayInputScopes(7), [&](const auto &edge) {
      if (edge.type == RealtimePhysicalInputTransitionType::Press) ++count;
      return true;
    });
    router.setGameplayEnabled(true, 0);
    auto source = axis;
    source.direction = ControlDirection::Any;
    router.consume({.control = source, .rawValue = 6600, .normalizedValue = 6600.0F / 32767.0F}, 100);
    return count;
  };
  capture.updateBinding("stick", {.activationThreshold = player_settings::parseFloat("0.204")});
  auto before = profile.bindings.front().activationThreshold;
  auto first = pressed();
  std::ostringstream displayed;
  displayed << std::fixed << std::setprecision(2) << before;
  capture.updateBinding("stick", {.activationThreshold = player_settings::parseFloat(displayed.str())});
  std::cout << "threshold before=" << before << " after=" << profile.bindings.front().activationThreshold
            << " saves=" << saves << " presses=" << first << "/" << pressed() << '\n';
}

int main() {
  threshold();
  for (bool a : {false, true}) {
    for (bool b : {false, true}) {
      midi(a, b);
      gyro(a, b);
    }
    keyboard(a);
    cancel(a);
    keyboardOrder(a);
    monitor(a);
  }
}
