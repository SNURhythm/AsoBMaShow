#include "input/NavigationInput.h"
#include "input/InputDeviceRegistry.h"
#include "input/SDLInputBackend.h"

#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <algorithm>
#include <cstdlib>
#include <iostream>

namespace {
using Command = NavigationInput::Command;
using Device = input::DeviceClass;
using Kind = input::LogicalActionKind;
using Control = input::ControlKind;
using Direction = input::ControlDirection;

void require(bool ok, const char *message) {
  if (!ok) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

input::PhysicalControl button(int index) {
  return {.deviceId = "iidx", .deviceClass = Device::Joystick,
          .kind = Control::Button, .index = index};
}

void testKeyboard() {
  auto profile = makeDefaultInputProfile();
  // A cabinet keyboard encoder may bind an arrow to a gameplay lane.
  profile.bindings.push_back({.action = {Kind::Lane, 0},
      .control = {.deviceId = "keyboard", .index = SDL_SCANCODE_DOWN}});
  NavigationInput input(profile, {});
  SDL_KeyboardEvent key{};
  key.type = SDL_EVENT_KEY_DOWN;
  key.key = SDLK_DOWN;
  key.scancode = SDL_SCANCODE_DOWN;
  input.consumeKey(key);
  auto frame = input.takeFrame(1);
  require(frame.rows == 0 && frame.command == Command::Down, "an arrow moves once even when bound to play");
  key.repeat = true;
  input.consumeKey(key);
  require(input.takeFrame(2).command == Command::Down, "held arrow repeats");
  key.key = SDLK_KP_ENTER;
  key.scancode = SDL_SCANCODE_KP_ENTER;
  input.consumeKey(key);
  require(input.takeFrame(3).command == Command::None, "repeat cannot launch");
  key.repeat = false;
  input.consumeKey(key);
  require(input.takeFrame(4).command == Command::Confirm, "keypad Enter confirms");
  key.key = SDLK_F;
  key.scancode = SDL_SCANCODE_F;
  for (const auto modifier : {SDL_KMOD_GUI, SDL_KMOD_CTRL}) {
    key.mod = modifier;
    input.consumeKey(key);
    require(input.takeFrame(5).command == Command::Search, "Find takes precedence over lane three");
  }
  key.key = SDLK_S;
  key.scancode = SDL_SCANCODE_S;
  input.consumeKey(key);
  require(input.takeFrame(6).command == Command::None, "shortcut cannot activate a gameplay binding");
  key.mod = SDL_KMOD_NONE;
  input.consumeKey(key);
  key.type = SDL_EVENT_KEY_UP;
  input.consumeKey(key);
  require(input.takeFrame(7).command == Command::Confirm, "quick keyboard lane tap survives to the next frame");

  key = {};
  key.type = SDL_EVENT_KEY_DOWN;
  key.key = SDLK_LSHIFT;
  key.scancode = SDL_SCANCODE_LSHIFT;
  key.mod = SDL_KMOD_LSHIFT;
  input.consumeKey(key);
  require(input.takeFrame(10).rows == 0, "a modifier does not move before a Tab chord");
  key.key = SDLK_TAB;
  key.scancode = SDL_SCANCODE_TAB;
  input.consumeKey(key);
  require(input.takeFrame(30).command == Command::Previous, "Shift+Tab moves to the previous control");
  key.type = SDL_EVENT_KEY_UP;
  key.key = SDLK_LSHIFT;
  key.scancode = SDL_SCANCODE_LSHIFT;
  key.mod = SDL_KMOD_NONE;
  input.consumeKey(key);
  require(input.takeFrame(50).rows == 0, "releasing Shift after Tab cannot turn the deck");
  key.type = SDL_EVENT_KEY_DOWN;
  input.consumeKey(key);
  key.type = SDL_EVENT_KEY_UP;
  input.consumeKey(key);
  require(input.takeFrame(80).rows != 0, "a standalone Shift tap still works as a scratch button");
  key.type = SDL_EVENT_KEY_DOWN;
  key.key = SDLK_F2;
  key.scancode = SDL_SCANCODE_F2;
  input.consumeKey(key);
  require(input.takeFrame(90).command == Command::Options, "F2 is the keyboard Play Options shortcut");
}

void testCabinetButtons() {
  InputProfile profile;
  profile.bindings = {
      {.action = {Kind::Lane, 0}, .control = button(12)},
      {.action = {Kind::Lane, 1}, .control = button(5)},
      {.action = {Kind::Lane, 5}, .control = button(6)},
      {.action = {Kind::Start}, .control = button(7)},
      {.action = {Kind::Select}, .control = button(8)},
      {.action = {Kind::ScratchCounterClockwise}, .control = button(9)},
      {.action = {Kind::ScratchClockwise}, .control = button(10)}};
  NavigationInput input(profile, {.scrollDurationLowMillis = 300, .scrollDurationHighMillis = 50});
  auto send = [&](int id, bool down) {
    input.consumeController({.control = button(id), .normalizedValue = down ? 1.0F : 0.0F});
  };
  for (auto [id, command] : {std::pair{12, Command::Confirm}, {5, Command::Back},
                             {6, Command::Options}, {7, Command::Confirm}, {8, Command::SwitchTab}}) {
    send(id, true);
    send(id, false);
    require(input.takeFrame(100).command == command, "configured cabinet controls use press edges");
    require(input.takeFrame(150).command == Command::None, "a tap is not replayed");
  }
  send(8, true);
  require(input.takeFrame(160).command == Command::None, "SELECT waits for a potential scratch chord");
  send(9, true);
  send(9, false);
  send(9, true);
  send(9, false);
  auto chord = input.takeFrame(170);
  require(chord.command == Command::Next && chord.argument == 2 && chord.rows == 0,
          "SELECT plus scratch moves between controls even when a list owns the wheel");
  send(10, true);
  send(10, false);
  send(8, false);
  require(input.takeFrame(180).command == Command::Previous, "a complete chord survives between frames");
  require(input.takeFrame(190).command == Command::None, "releasing the modifier cannot switch tabs");
  send(9, true);
  require(input.takeFrame(200).rows == 1, "scratch moves in the same direction as music select");
  require(input.takeFrame(499).rows == 0 && input.takeFrame(500).rows == 1, "initial repeat delay");
  require(input.takeFrame(549).rows == 0 && input.takeFrame(550).rows == 1, "fast repeat interval");
  send(9, false);
  send(10, true);
  require(input.takeFrame(551).rows == -1, "scratch reversal moves immediately");
  input.reset();
  require(input.takeFrame(1200).rows == 0, "input loss cancels repeat");
  send(9, true);
  input.disconnectDevice("iidx");
  require(input.takeFrame(1300).rows == 0 && input.takeFrame(1800).rows == 0, "unplug cancels queued and held movement");
}

void testTurntable() {
  InputProfile profile;
  input::PhysicalControl axis{.deviceId = "deck", .deviceClass = Device::Joystick, .kind = Control::Axis};
  auto positive = axis, negative = axis;
  positive.direction = Direction::Positive;
  negative.direction = Direction::Negative;
  profile.bindings = {
      {.action = {Kind::ScratchClockwise}, .control = positive},
      {.action = {Kind::ScratchCounterClockwise}, .control = negative},
      {.action = {Kind::Select}, .control = button(8)},
      {.action = {Kind::ScratchCounterClockwise}, .control = button(9)}};
  NavigationInput input(profile, {.analogTicksPerScroll = 3});
  auto turn = [&](float position) {
    input.consumeController({.control = axis, .normalizedValue = position});
  };
  turn(0.99F);
  require(input.takeFrame(0).rows == 0, "first absolute turntable report establishes the origin");
  turn(0.995F);
  require(input.takeFrame(1).rows == 0, "sub-row movement accumulates");
  turn(-0.996F);
  require(input.takeFrame(2).rows == -1, "a wrap advances by accumulated ticks, not a full revolution");
  turn(-0.973F);
  turn(-0.950F);
  require(input.takeFrame(3).rows == -2, "several reports coalesce into one movement");
  require(input.takeFrame(1000).rows == 0, "stationary axis does not autorepeat");
  input.consumeController({.control = button(9), .normalizedValue = 1.0F});
  require(input.takeFrame(1001).rows == 1, "a co-bound digital scratch still works");
  input.reset();
  turn(0.42F);
  require(input.takeFrame(2000).rows == 0, "returning to the selector re-baselines the deck");
  turn(0.4F);
  require(input.takeFrame(2001).rows == 1, "negative rotation moves the other way");
  input.consumeController({.control = button(8), .normalizedValue = 1.0F});
  turn(0.38F);
  input.consumeController({.control = button(8), .normalizedValue = 0.0F});
  require(input.takeFrame(2002).command == Command::Next, "SELECT works with an absolute turntable axis");
}

void testMappedTriggers() {
  input::PhysicalControl axis{"pad", Device::GameController, Control::Axis, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER};
  auto trigger = axis;
  trigger.direction = Direction::Positive;
  InputProfile profile;
  profile.bindings = {
      {.action = {Kind::Start}, .control = trigger, .activationThreshold = 0.6F},
      {.scope = {1, 9}, .action = {Kind::Lane, 3}, .control = trigger},
      {.scope = {1, 14}, .action = {Kind::ScratchClockwise}, .control = trigger}};
  NavigationInput beat(profile, {});
  NavigationInput popn(profile, {.layout = MusicSelectKeyLayout::Popn9K});
  auto press = [&](float value) {
    const input::PhysicalInputEvent event{.control = axis, .normalizedValue = value};
    beat.consumeController(event);
    popn.consumeController(event);
  };
  press(0);
  press(0.4F);
  require(beat.takeFrame(1).command == Command::None, "trigger respects mapped activation threshold");
  require(popn.takeFrame(1).rows == -1, "a 9K lane axis steps once without adding turntable ticks");
  press(0.7F);
  require(beat.takeFrame(2).command == Command::Confirm, "a mapped trigger can confirm");
  press(1);
  require(beat.takeFrame(3).command == Command::None && popn.takeFrame(3).rows == 0,
          "changing pressure above the threshold does not create another press");
  press(0);
  press(1);
  require(beat.takeFrame(4).command == Command::Confirm, "releasing the trigger arms a fresh tap");
}

void testVirtualDeck() {
  require(SDL_Init(SDL_INIT_GAMEPAD), "SDL joystick subsystem initializes");
  SDL_VirtualJoystickDesc deck{};
  SDL_INIT_INTERFACE(&deck);
  deck.type = SDL_JOYSTICK_TYPE_ARCADE_STICK;
  deck.name = "Selector test deck";
  deck.naxes = 1;
  deck.nbuttons = 9;
  const auto id = SDL_AttachVirtualJoystick(&deck);
  require(id != 0, "virtual deck attaches");
  {
    InputDeviceRegistry registry({[](input::InputBackendSink sink) {
      return std::make_unique<SDLInputBackend>(std::move(sink));
    }});
    auto dispatch = [&] {
      SDL_UpdateJoysticks();
      SDL_Event event{};
      while (SDL_PollEvent(&event)) registry.handleSdlEvent(event);
      registry.pump();
    };
    dispatch();
    const auto devices = registry.snapshot();
    const auto found = std::ranges::find(devices, deck.name, &input::InputDeviceSnapshot::displayName);
    require(found != devices.end() && found->deviceClass == Device::Joystick, "raw deck is available for mapping");
    auto *joystick = SDL_GetJoystickFromID(id);
    require(joystick, "SDL backend opens the virtual deck");
    InputProfile profile;
    profile.bindings = {
        {.action = {Kind::ScratchClockwise},
         .control = {found->stableId, Device::Joystick, Control::Axis, 0, Direction::Positive}},
        {.action = {Kind::Lane, 0},
         .control = {found->stableId, Device::Joystick, Control::Button, 5}}};
    NavigationInput browser(profile, {.analogTicksPerScroll = 3});
    const auto listener = registry.subscribeInput([&](const auto &event) { browser.consumeController(event); });
    const auto deviceListener = registry.subscribeDevices([&](const auto &device) {
      if (!device.connected) browser.disconnectDevice(device.stableId);
    });
    auto turn = [&](Sint16 position) {
      require(SDL_SetJoystickVirtualAxis(joystick, 0, position), "wheel position changes");
      dispatch();
    };
    turn(32100);
    require(browser.takeFrame(1).rows == 0, "connecting near a wrap point does not scroll");
    turn(-32600);
    require(browser.takeFrame(2).rows == -1, "wheel wraps through the real SDL event path");
    for (const bool down : {true, false}) {
      require(SDL_SetJoystickVirtualButton(joystick, 5, down), "key changes");
      dispatch();
    }
    require(browser.takeFrame(3).command == Command::Confirm, "mapped deck tap arrives once");
    turn(-31600);
    require(SDL_DetachVirtualJoystick(id), "virtual deck detaches");
    dispatch();
    require(browser.takeFrame(4).rows == 0, "removal cancels pending wheel input");
    registry.unsubscribe(listener);
    registry.unsubscribe(deviceListener);
  }
  SDL_Quit();
}

void testOtherLayoutsAndGamepad() {
  InputProfile profile;
  profile.bindings = {
      {.scope = {2, 14}, .action = {Kind::Lane, 8}, .control = button(8)},
      {.scope = {1, 9}, .action = {Kind::Lane, 3}, .control = button(8)}};
  NavigationInput doubles(profile, {.layout = MusicSelectKeyLayout::Beat14K});
  NavigationInput popn(profile, {.layout = MusicSelectKeyLayout::Popn9K});
  input::PhysicalInputEvent press{.control = button(8), .normalizedValue = 1.0F};
  doubles.consumeController(press);
  popn.consumeController(press);
  require(doubles.takeFrame(0).command == Command::Confirm, "2P white key confirms on 14K");
  require(popn.takeFrame(0).rows == -1, "Pop'n uses its configured selector row keys");

  input::PhysicalControl pad{.deviceId = "pad", .deviceClass = Device::GameController,
                             .kind = Control::Button, .index = SDL_GAMEPAD_BUTTON_DPAD_DOWN};
  doubles.consumeController({.control = pad, .normalizedValue = 1.0F});
  require(doubles.takeFrame(1).command == Command::Down, "standard gamepad d-pad works without setup");
  pad.index = SDL_GAMEPAD_BUTTON_DPAD_RIGHT;
  doubles.consumeController({.control = pad, .normalizedValue = 1.0F});
  require(doubles.takeFrame(2).command == Command::Right, "D-pad right moves focus without activation");
  require(doubles.takeFrame(400).command == Command::Right, "held D-pad repeats the active direction");
  pad.index = SDL_GAMEPAD_BUTTON_NORTH;
  doubles.consumeController({.control = pad, .normalizedValue = 1.0F});
  require(doubles.takeFrame(401).command == Command::Options, "north opens Play Options");
  pad.index = SDL_GAMEPAD_BUTTON_DPAD_DOWN;
  profile.bindings.push_back({.action = {Kind::Lane, 1}, .control = pad});
  NavigationInput mapped(profile, {});
  mapped.consumeController({.control = pad, .normalizedValue = 1.0F});
  auto frame = mapped.takeFrame(1);
  require(frame.command == Command::Back && frame.rows == 0, "configured pad lanes override gamepad defaults");
  pad.index = SDL_GAMEPAD_BUTTON_DPAD_UP;
  mapped.consumeController({.control = pad, .normalizedValue = 1.0F});
  require(mapped.takeFrame(2).command == Command::Up, "partially mapped gamepads retain unbound navigation buttons");
}
} // namespace

int main() {
  testKeyboard();
  testCabinetButtons();
  testTurntable();
  testMappedTriggers();
  testOtherLayoutsAndGamepad();
  testVirtualDeck();
}
