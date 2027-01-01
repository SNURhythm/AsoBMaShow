#include "input/RhythmInputHandler.h"
#include "input/SDLTouchInputSource.h"
#include "rendering/common.h"
#include "input/SDLInputBackend.h"
#include "input/RealtimePhysicalInputRouter.h"
#include "input/WindowsRealtimeInputMapping.h"
#if !defined(_WIN32)
#include "input/WindowsRealtimeInputMapping.cpp"
#endif

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace input;

struct Provider final : ISdlInputDeviceProvider {
  std::optional<std::vector<SDL_JoystickID>> deviceIds() const override { return {}; }
  bool isGameController(SDL_JoystickID id) const override { return id != 1; }
  std::optional<SdlInputDeviceInfo> openDevice(SDL_JoystickID id, bool pad, std::string &) override {
    return SdlInputDeviceInfo{.instanceId = id, .gameController = pad, .guid = "abcd",
                              .serial = "shared", .path = "XInput#0", .name = "Pad",
                              .buttons = 2, .axes = 2, .hats = 1, .playerIndex = pad ? 0 : -1};
  }
  void closeDevice(SDL_JoystickID) override {}
};

struct Fixture {
  std::shared_ptr<RealtimeControllerDeviceMap> map = std::make_shared<RealtimeControllerDeviceMap>();
  std::string id;
  int disconnects = 0;
  std::vector<PhysicalInputEvent> fallback;
  SDLInputBackend sdl{{.enqueueInput = [this](const auto &e) { fallback.push_back(e); },
                       .enqueueDevice = [this](const auto &d) {
                         if (d.connected) id = d.stableId;
                         else ++disconnects;
                       }}, std::make_shared<Provider>(), map};
  void add(SDL_JoystickID which) {
    SDL_Event event{};
    event.type = SDL_EVENT_JOYSTICK_ADDED;
    event.jdevice.which = which;
    sdl.handleSdlEvent(event);
  }
  void dispatch(SDL_Event event, RealtimePhysicalInputRouter &router, int time, bool watch) {
    event.common.timestamp = time * 1000;
    if (watch) {
      if (auto removed = sdl.realtimeDisconnectedDeviceId(event)) router.disconnectDevice(*removed, time);
      std::array<PhysicalInputEvent, 4> translated;
      auto count = sdl.translateRealtimeInputs(event, translated, true);
      for (std::size_t i = 0; i < count; ++i) router.consume(translated[i], time);
    }
    sdl.handleSdlEvent(event);
    for (const auto &e : fallback) router.consume(e, time);
    fallback.clear();
  }
};

struct Playing {
  std::string edges;
  RealtimePhysicalInputRouter router;
  explicit Playing(const InputProfile &profile)
      : router(profile, makeGameplayInputScopes(7), [this](const auto &edge) {
          if (edge.type == RealtimePhysicalInputTransitionType::Release)
            edges += edge.backSpin ? "B" : "R";
          if (edge.type == RealtimePhysicalInputTransitionType::Press) edges += "P";
          return true;
        }) {
    router.setGameplayEnabled(true, 1);
  }
};

void reconnect(bool xinput) {
  Fixture f;
  f.add(42);
  f.add(77);
  InputProfile profile;
  profile.bindings.push_back({.id = "south", .control = {f.id, DeviceClass::GameController,
                                                           ControlKind::Button, SDL_GAMEPAD_BUTTON_SOUTH}});
  Playing p(profile);
  SDL_Event press{};
  press.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
  press.gbutton.which = 77;
  press.gbutton.button = SDL_GAMEPAD_BUTTON_SOUTH;
  if (xinput) {
    f.map->setControllerRealtimeAvailable(true);
    f.sdl.setRealtimeInputClaimed(DeviceClass::GameController, true);
  } else {
    f.dispatch(press, p.router, 100, true);
  }
  SDL_Event removed{};
  removed.type = SDL_EVENT_JOYSTICK_REMOVED;
  removed.jdevice.which = 42;
  f.dispatch(removed, p.router, 200, true);
  if (xinput) f.dispatch(press, p.router, 300, true);
  std::cout << "overlap xinput=" << xinput << " disconnects=" << f.disconnects
            << " map=" << bool(f.map->stableId(0)) << " edges=" << p.edges
            << " survivingInstance=" << bool(f.sdl.translateRealtimeInput(press)) << '\n';
}

void hats(bool watch, bool reverse, bool scratch) {
  Fixture f;
  f.add(1);
  InputProfile profile;
  for (bool down : {false, true}) {
    auto kind = !scratch ? LogicalActionKind::Lane :
        down ? LogicalActionKind::ScratchCounterClockwise : LogicalActionKind::ScratchClockwise;
    profile.bindings.push_back({.id = down ? "down" : "up", .action = {kind, 0},
        .control = {f.id, DeviceClass::Joystick, ControlKind::Hat, 0,
                    down ? ControlDirection::Down : ControlDirection::Up}});
  }
  Playing p(profile);
  SDL_Event event{};
  event.type = SDL_EVENT_JOYSTICK_HAT_MOTION;
  event.jhat.which = 1;
  int time = 0;
  for (int direction : {reverse ? SDL_HAT_DOWN : SDL_HAT_UP,
                        reverse ? SDL_HAT_UP : SDL_HAT_DOWN, SDL_HAT_CENTERED}) {
    event.jhat.value = direction;
    f.dispatch(event, p.router, time += 100, watch);
  }
  std::cout << "hat watch=" << watch << " reverse=" << reverse << " scratch=" << scratch
            << " edges=" << p.edges << '\n';
}

void winKeys() {
  struct Key { unsigned vk, code; bool extended; SDL_Scancode sdl; };
  for (auto k : {Key{0x15, 0x72, false, SDL_SCANCODE_LANG1}, Key{0x19, 0x71, false, SDL_SCANCODE_LANG2},
                 Key{0xB3, 0x22, true, SDL_SCANCODE_MEDIA_PLAY_PAUSE}, Key{0x41, 0x1e, false, SDL_SCANCODE_A}}) {
    auto native = windowsRealtimeSdlScancode(k.vk, k.code, k.extended);
    InputProfile profile;
    profile.bindings.push_back({.id = "key", .control = {"keyboard", DeviceClass::Keyboard, ControlKind::Key, k.sdl}});
    Playing p(profile);
    if (native != SDL_SCANCODE_UNKNOWN)
      p.router.consume({.control = {"keyboard", DeviceClass::Keyboard, ControlKind::Key, native},
                        .rawValue = 1, .normalizedValue = 1}, 100);
    std::cout << "win vk=" << k.vk << " sdl=" << k.sdl << " native=" << native << " edges=" << p.edges << '\n';
  }
}

void winAxis() {
  Fixture f;
  f.add(42);
  InputProfile profile;
  profile.bindings.push_back({.id = "y", .control = {f.id, DeviceClass::GameController, ControlKind::Axis,
                                                     SDL_GAMEPAD_AXIS_LEFTY, ControlDirection::Negative},
                              .activationThreshold = 1.0F});
  std::vector<std::string> diagnostics;
  profile.sanitize(diagnostics);
  if (!diagnostics.empty()) throw std::runtime_error("unexpected threshold rejection");
  WindowsXInputSample sample{.leftY = 32767};
  auto native = windowsRealtimeControllerState(sample).axes[SDL_GAMEPAD_AXIS_LEFTY];
  for (int y : {~sample.leftY, int(native)}) {
    SDL_Event event{};
    event.type = SDL_EVENT_GAMEPAD_AXIS_MOTION;
    event.gaxis.which = 42;
    event.gaxis.axis = SDL_GAMEPAD_AXIS_LEFTY;
    event.gaxis.value = y;
    auto physical = f.sdl.translateRealtimeInput(event).value();
    Playing p(profile);
    p.router.consume(physical, 200);
    std::cout << "win Y=" << y << " normalized=" << physical.normalizedValue << " edges=" << p.edges << '\n';
  }
}

struct Recorder final : IRhythmControl {
  std::string edges;
  bms_parser::Note *pressLane(int lane, double) override {
    edges += "P" + std::to_string(lane);
    return nullptr;
  }
  bms_parser::Note *pressLane(int lane, int, double delay) override { return pressLane(lane, delay); }
  bms_parser::Note *releaseLane(int lane, double, bool) override {
    edges += "R" + std::to_string(lane);
    return nullptr;
  }
};

void hotplug(bool windows) {
  Fixture f;
  SDL_Event event{};
  event.type = SDL_EVENT_JOYSTICK_BUTTON_DOWN;
  event.jbutton.which = 1;
  event.jbutton.button = 0;
  event.jbutton.timestamp = 100000;
  std::array<PhysicalInputEvent, 4> out;
  if (f.sdl.translateRealtimeInputs(event, out, true)) throw std::runtime_error("early delivery");
  f.add(1);
  InputProfile profile;
  profile.bindings.push_back({.id = "joy", .control = {f.id, DeviceClass::Joystick, ControlKind::Button, 0}});
  Playing p(profile);
  Recorder control;
  LogicalGameplayInputPipeline legacy(control, profile, makeGameplayInputScopes(7));
  const auto owner = [&] {
    f.sdl.handleSdlEvent(event);
    for (const auto &e : f.fallback) {
      if (windows) legacy.consumeRegistryEvent(e);
      else p.router.consume(e, e.timestampMicros);
    }
    f.fallback.clear();
  };
  owner();
  event.type = SDL_EVENT_JOYSTICK_BUTTON_UP;
  event.jbutton.timestamp = 200000;
  const auto count = f.sdl.translateRealtimeInputs(event, out, true);
  for (std::size_t i = 0; i < count; ++i) p.router.consume(out[i], 200);
  owner();
  std::cout << "hotplug windows=" << windows << " upCount=" << count
            << " legacy=" << control.edges << " realtime=" << p.edges << '\n';
}

void pointers(int mode) {
  rendering::window_width = rendering::render_width = 1000;
  rendering::window_height = rendering::render_height = 500;
  rendering::widthScale = rendering::heightScale = 1;
  rendering::ui_scale_x = rendering::ui_scale_y = 1;
  rendering::ui_offset_x = rendering::ui_offset_y = 0;
  InputDeviceRegistry registry(std::vector<InputDeviceRegistry::BackendFactory>{});
  bms_parser::ChartMeta meta;
  meta.KeyMode = 7;
  Recorder control;
  RhythmInputHandler handler(&control, meta, registry, InputProfile{}, makeGameplayInputScopes(7));
  gameplay::RealtimeTouchLayout layout;
  layout.revision = 1;
  layout.laneRegions = {
      {.bottomLeft = {.2F, .8F}, .bottomRight = {.3F, .8F},
       .topLeft = {.2F, .2F}, .topRight = {.3F, .2F}, .lane = 3},
      {.bottomLeft = {.7F, .8F}, .bottomRight = {.8F, .8F},
       .topLeft = {.7F, .2F}, .topRight = {.8F, .2F}, .lane = 4}};
  handler.setTouchLaneLayout(layout);
  SDLTouchInputSource source(true);
  source.setHandler(&handler);
  const auto finger = [&](Uint32 type, float x, SDL_FingerID finger) {
    SDL_Event event{};
    event.type = type;
    event.tfinger.touchID = 10;
    event.tfinger.fingerID = finger;
    event.tfinger.x = x;
    event.tfinger.y = .5F;
    SDLTouchInputSource::EventHandler(&source, &event);
  };
  const auto mouse = [&](Uint32 type, float x, Uint8 button) {
    SDL_Event event{};
    event.type = type;
    event.button.which = 1;
    event.button.button = button;
    event.button.x = x;
    event.button.y = 250;
    SDLTouchInputSource::EventHandler(&source, &event);
  };
  if (mode == 0) {
    mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 250, SDL_BUTTON_LEFT);
    mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, 750, SDL_BUTTON_RIGHT);
    mouse(SDL_EVENT_MOUSE_BUTTON_UP, 750, SDL_BUTTON_RIGHT);
    mouse(SDL_EVENT_MOUSE_BUTTON_UP, 750, SDL_BUTTON_LEFT);
  } else {
    finger(SDL_EVENT_FINGER_DOWN, .25F, 1);
    if (mode == 1) finger(SDL_EVENT_FINGER_CANCELED, .25F, 1);
    finger(SDL_EVENT_FINGER_DOWN, .75F, mode);
    finger(SDL_EVENT_FINGER_UP, .75F, mode);
    if (mode != 1) finger(SDL_EVENT_FINGER_UP, .25F, 1);
  }
  source.pumpPendingEvents();
  const auto first = control.edges;
  finger(SDL_EVENT_FINGER_DOWN, .25F, 3);
  finger(SDL_EVENT_FINGER_UP, .25F, 3);
  source.pumpPendingEvents();
  std::cout << "pointer mode=" << mode << " first=" << first << " retap=" << control.edges.substr(first.size()) << '\n';
}

int main() {
  for (bool mode : {false, true}) reconnect(mode);
  for (bool watch : {false, true})
    for (bool scratch : {false, true})
      for (bool reverse : {false, true}) hats(watch, reverse, scratch);
  winKeys();
  winAxis();
  for (bool windows : {true, false}) hotplug(windows);
  for (int mode : {0, 1, 2}) pointers(mode);
}
