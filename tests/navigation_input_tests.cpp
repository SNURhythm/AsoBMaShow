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
  profile.bindings.push_back({.action = {Kind::Lane, 2},
      .control = {.deviceId = "keyboard", .index = SDL_SCANCODE_1}});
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
  require(input.takeFrame(2).command == Command::None, "OS repeat cannot bypass the initial delay");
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
  frame = input.takeFrame(90);
  require(frame.command == Command::None && frame.shortcuts.size() == 1 &&
          frame.shortcuts.front().kind == MusicSelectInputActionKind::Event &&
          frame.shortcuts.front().value == 211, "F2 refreshes the selected folder");
  key.key = SDLK_O;
  key.scancode = SDL_SCANCODE_O;
  key.mod = SDL_KMOD_GUI;
  input.consumeKey(key);
  require(input.takeFrame(95).command == Command::Options, "Command+O opens persistent options");
  key.key = SDLK_1;
  key.scancode = SDL_SCANCODE_1;
  key.mod = SDL_KMOD_NONE;
  input.consumeKey(key);
  frame = input.takeFrame(100);
  require(frame.shortcuts.size() == 1 && frame.shortcuts[0].kind == MusicSelectInputActionKind::Practice,
          "a numeric encoder binding cannot also change the filter before launching");
  key.mod = SDL_KMOD_CTRL;
  input.consumeKey(key);
  frame = input.takeFrame(110);
  require(frame.shortcuts.empty() && frame.command == Command::SelectTab,
          "the explicit tab shortcut retains precedence over a mapped number");
}

void testArrowRepeat() {
  NavigationInput input(makeDefaultInputProfile(), {.scrollDurationLowMillis = 300,
                                                    .scrollDurationHighMillis = 50});
  auto key = [&](SDL_Keycode code, bool down, bool repeat = false) {
    SDL_KeyboardEvent event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key = code;
    event.repeat = repeat;
    input.consumeKey(event);
  };
  key(SDLK_DOWN, true);
  require(input.takeFrame(0).command == Command::Down, "immediate first step");
  key(SDLK_DOWN, true, true);
  require(input.takeFrame(299).command == Command::None &&
          input.takeFrame(300).command == Command::Down, "repeat starts on the configured delay");
  int last = 300;
  int interval = 300;
  int faster = 0;
  for (int now = 301; now <= 1600; ++now) {
    const auto frame = input.takeFrame(now);
    if (frame.command == Command::None) continue;
    require(frame.command == Command::Down && frame.argument == 1 && frame.shortcuts.empty(),
            "repeat issues one directional step");
    const int elapsed = now - last;
    require(elapsed <= interval && elapsed >= 50, "arrow acceleration stays within the speed limit");
    if (elapsed < interval) ++faster;
    interval = elapsed;
    last = now;
  }
  require(faster >= 3 && interval == 50, "holding an arrow gradually reaches the fast interval");
  key(SDLK_UP, true);
  key(SDLK_DOWN, false);
  require(input.takeFrame(1601).command == Command::Up &&
          input.takeFrame(1900).command == Command::None &&
          input.takeFrame(1901).command == Command::Up, "reversal starts a fresh delay");
  key(SDLK_UP, false);
  require(input.takeFrame(2300).command == Command::None, "release stops repeat");
  key(SDLK_LEFT, true);
  key(SDLK_LEFT, false);
  require(input.takeFrame(2400).command == Command::Left &&
          input.takeFrame(2900).command == Command::None, "a short tap moves exactly once");
  key(SDLK_RIGHT, true);
  require(input.takeFrame(3000).command == Command::Right, "right starts immediately");
  const auto late = input.takeFrame(5000);
  require(late.command == Command::Right && late.shortcuts.empty() &&
          input.takeFrame(5001).command == Command::None, "a late frame neither relaunches nor bursts");
  input.reset();
  key(SDLK_RIGHT, true, true);
  require(input.takeFrame(6000).command == Command::None, "focus loss cancels a held arrow");
  key(SDLK_PAGEDOWN, true);
  require(input.takeFrame(6100).command == Command::PageDown, "page navigation still works");
  key(SDLK_PAGEDOWN, true, true);
  require(input.takeFrame(6200).command == Command::PageDown, "page keys retain native repeat");
}

void testSelectorShortcuts() {
  using A = MusicSelectInputActionKind;
  NavigationInput input(makeDefaultInputProfile(), {});
  auto key = [&](SDL_Scancode code, bool down) {
    SDL_KeyboardEvent event{};
    event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.scancode = code;
    event.key = code == SDL_SCANCODE_SPACE ? SDLK_SPACE :
                code == SDL_SCANCODE_5 ? SDLK_5 : SDLK_UNKNOWN;
    input.consumeKey(event);
  };
  auto take = [&](std::uint64_t now, A kind, int value = 0, int argument = 0) {
    auto frame = input.takeFrame(now);
    require(frame.shortcuts.size() == 1, "one selector action per press");
    const auto &a = frame.shortcuts.front();
    require(a.kind == kind && a.value == value && a.argument1 == argument,
            "selector shortcut matches the pinned input processor");
  };
  for (auto [code, kind] : {std::pair{SDL_SCANCODE_S, A::Play},
                            {SDL_SCANCODE_D, A::CloseFolder},
                            {SDL_SCANCODE_F, A::Practice},
                            {SDL_SCANCODE_SPACE, A::CloseFolder},
                            {SDL_SCANCODE_J, A::Autoplay},
                            {SDL_SCANCODE_K, A::CommandNextReplay},
                            {SDL_SCANCODE_L, A::Replay}}) {
    key(code, true);
    key(code, false);
    take(100, kind);
  }
  key(SDL_SCANCODE_Q, true);
  take(110, A::SetPanel, 1);
  key(SDL_SCANCODE_S, true);
  take(120, A::Event, 42, 1);
  require(input.takeFrame(130).shortcuts.empty(), "holding a lane cannot cycle repeatedly");
  key(SDL_SCANCODE_S, false);
  key(SDL_SCANCODE_D, true);
  key(SDL_SCANCODE_D, false);
  take(140, A::Event, 42, -1);
  key(SDL_SCANCODE_F, true);
  key(SDL_SCANCODE_F, false);
  take(150, A::Event, 40, 1);
  key(SDL_SCANCODE_W, true);
  take(160, A::SetPanel, 3);
  key(SDL_SCANCODE_SPACE, true);
  take(170, A::Event, 59, -1);
  require(input.takeFrame(280).shortcuts.empty(), "duration respects the initial delay");
  take(300, A::Event, 59, -1);
  key(SDL_SCANCODE_SPACE, false);
  key(SDL_SCANCODE_Q, false);
  take(310, A::SetPanel, 2);
  key(SDL_SCANCODE_K, true);
  key(SDL_SCANCODE_K, false);
  take(320, A::ToggleBpmGuide);
  key(SDL_SCANCODE_W, false);
  take(330, A::SetPanel, 0);
  key(SDL_SCANCODE_5, true);
  take(340, A::SetPanel, 3);
  key(SDL_SCANCODE_K, true);
  take(350, A::Event, 59, 1);
  key(SDL_SCANCODE_5, false);
  take(360, A::SetPanel, 0);
  require(input.takeFrame(500).shortcuts.empty(), "held lane does not become a launch on release");
  key(SDL_SCANCODE_K, false);
  key(SDL_SCANCODE_Q, true);
  take(510, A::SetPanel, 1);
  input.reset();
  take(520, A::SetPanel, 0);
  require(input.takeFrame(530).shortcuts.empty(), "reset dismisses a held panel only once");
  key(SDL_SCANCODE_5, true);
  take(540, A::SetPanel, 3);
  for (int i = 0; i < 2; ++i) {
    key(SDL_SCANCODE_K, true);
    key(SDL_SCANCODE_K, false);
  }
  auto rapid = input.takeFrame(550);
  require(rapid.shortcuts.size() == 2 && rapid.shortcuts[0].value == 59 && rapid.shortcuts[1].value == 59,
          "separate duration taps within a single frame survive the held-key repeat delay");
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
  require(chord.command == Command::Next && chord.argument == 2 && chord.rows == 0 &&
          chord.shortcuts.size() == 1 && chord.shortcuts.front().kind == MusicSelectInputActionKind::SetPanel &&
          chord.shortcuts.front().value == 0,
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
      {.action = {Kind::Start}, .control = button(7)},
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
  input.consumeController({.control = button(7), .normalizedValue = 1.0F});
  const auto open = input.takeFrame(2003).shortcuts;
  require(open.size() == 1 && open.front().value == 1, "START opens options");
  turn(0.36F);
  turn(0.34F);
  const auto targets = input.takeFrame(2004).shortcuts;
  require(targets.size() == 1 && targets[0].value == 77 && targets[0].argument1 == -1 &&
          targets[0].argument2 == 2, "START coalesces scratch ticks into one saved target change");
  turn(0.32F);
  input.consumeController({.control = button(7), .normalizedValue = 0.0F});
  const auto release = input.takeFrame(2005).shortcuts;
  require(release.size() == 2 && release.front().value == 77 &&
          release.back().kind == MusicSelectInputActionKind::SetPanel && !release.back().value,
          "a final turn before releasing START belongs to the target selector");
}

void testGameplayOnlyBindingsKeepGamepadDefaults() {
  const input::PhysicalControl east{"pad", Device::GameController,
                                    Control::Button, SDL_GAMEPAD_BUTTON_EAST};
  for (const auto action : {Kind::Pause, Kind::Retry, Kind::LaneCoverIncrease,
                            Kind::LaneCoverDecrease}) {
    InputProfile profile{.bindings = {
        {.action = {action}, .control = east},
        {.scope = {2, 7}, .action = {Kind::Start}, .control = east}}};
    NavigationInput browser(profile, {});
    browser.consumeController({.control = east, .normalizedValue = 1});
    require(browser.takeFrame(1).command == Command::Back &&
                browser.takeFrame(2).command == Command::None,
            "a gameplay-only binding preserves one default East back action");
    profile.bindings.push_back({.action = {Kind::Start}, .control = east});
    NavigationInput mapped(profile, {});
    mapped.consumeController({.control = east, .normalizedValue = 1});
    require(mapped.takeFrame(1).command == Command::Confirm,
            "a valid menu binding still overrides the default");
  }
}

void testMixedScratchAndStartAxis() {
  const input::PhysicalControl axis{"pad", Device::GameController,
                                    Control::Axis, SDL_GAMEPAD_AXIS_LEFTX};
  for (const bool inverted : {false, true}) {
    auto scratch = axis;
    scratch.direction = inverted ? Direction::Negative : Direction::Positive;
    auto start = axis;
    start.direction = Direction::Negative;
    InputProfile profile{.bindings = {
        {.action = {Kind::Start}, .control = start},
        {.action = {Kind::ScratchClockwise}, .control = scratch, .inverted = inverted}}};
    NavigationInput browser(profile, {});
    auto tilt = [&](float value, int time) {
      browser.consumeController({.control = axis, .normalizedValue = value});
      return browser.takeFrame(time);
    };
    tilt(0, 1);
    const auto confirm = tilt(-0.8F, 2);
    require(confirm.command == Command::Confirm && confirm.rows == 0,
            "the opposite side of a mixed axis can confirm without scrolling");
    require(tilt(-0.9F, 3).command == Command::None &&
                tilt(0.0F, 4).rows == 0,
            "holding START and returning to neutral never repeat or scroll");
    const auto turn = tilt(0.8F, 5);
    require(turn.command == Command::None && turn.rows < 0,
            "the scratch direction moves without confirming");
    require(tilt(0.0F, 6).rows == 0 && browser.takeFrame(999).rows == 0,
            "neutral clears mixed-axis movement and repeat");
    require(tilt(-0.8F, 1000).command == Command::Confirm,
            "a fresh START press is armed after a scratch");
  }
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
         .control = {found->stableId, Device::Joystick, Control::Button, 5}},
        {.action = {Kind::Start},
         .control = {found->stableId, Device::Joystick, Control::Button, 7}}};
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
    for (auto [buttonId, down] : {std::pair{7, true}, {5, true}, {5, false}, {7, false}}) {
      require(SDL_SetJoystickVirtualButton(joystick, buttonId, down), "chord edge changes");
      dispatch();
    }
    using A = MusicSelectInputActionKind;
    const auto chord = browser.takeFrame(4).shortcuts;
    require(chord.size() == 3 && chord[0].kind == A::SetPanel && chord[0].value == 1 &&
            chord[1].kind == A::Event && chord[1].value == 42 && chord[1].argument1 == 1 &&
            chord[2].kind == A::SetPanel && chord[2].value == 0,
            "a complete virtual START chord survives between frames without a Play action");
    require(SDL_SetJoystickVirtualButton(joystick, 7, true), "hold START");
    dispatch();
    require(browser.takeFrame(5).shortcuts.size() == 1, "open the virtual deck panel");
    turn(-31600);
    require(SDL_DetachVirtualJoystick(id), "virtual deck detaches");
    dispatch();
    const auto unplugged = browser.takeFrame(6);
    require(unplugged.rows == 0 && unplugged.shortcuts.size() == 1 &&
            unplugged.shortcuts.front().kind == A::SetPanel && unplugged.shortcuts.front().value == 0,
            "removal cancels pending wheel input and dismisses transient options");
    registry.unsubscribe(listener);
    registry.unsubscribe(deviceListener);
  }
  SDL_Quit();
}

void testOtherLayoutsAndGamepad() {
  using A = MusicSelectInputActionKind;
  InputProfile profile;
  profile.bindings = {
      {.scope = {2, 14}, .action = {Kind::Lane, 8}, .control = button(8)},
      {.scope = {2, 14}, .action = {Kind::Lane, 10}, .control = button(9)},
      {.scope = {1, 9}, .action = {Kind::Select}, .control = button(9)},
      {.scope = {1, 9}, .action = {Kind::Lane, 3}, .control = button(8)}};
  NavigationInput doubles(profile, {.layout = MusicSelectKeyLayout::Beat14K});
  NavigationInput popn(profile, {.layout = MusicSelectKeyLayout::Popn9K});
  input::PhysicalInputEvent press{.control = button(8), .normalizedValue = 1.0F};
  doubles.consumeController(press);
  popn.consumeController(press);
  require(doubles.takeFrame(0).command == Command::Confirm, "2P white key confirms on 14K");
  require(popn.takeFrame(0).rows == -1, "Pop'n uses its configured selector row keys");
  popn.consumeController({.control = button(8), .normalizedValue = 0.0F});
  popn.consumeController({.control = button(9), .normalizedValue = 1.0F});
  popn.consumeController(press);
  const auto panel = popn.takeFrame(1);
  require(panel.shortcuts.size() == 2 && panel.shortcuts[0].value == 2 &&
          panel.shortcuts[1].kind == A::ToggleLegacyNote && panel.command != Command::Previous,
          "Pop'n SELECT with lane four uses the assist mapping even on a row key");
  doubles.consumeController({.control = button(9), .normalizedValue = 1.0F});
  const auto secondSide = doubles.takeFrame(1);
  require(secondSide.shortcuts.size() == 1 && secondSide.shortcuts.front().kind == A::Practice,
          "the second deck in 14K uses the same practice lane");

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
  testArrowRepeat();
  testSelectorShortcuts();
  testCabinetButtons();
  testTurntable();
  testGameplayOnlyBindingsKeepGamepadDefaults();
  testMixedScratchAndStartAxis();
  testMappedTriggers();
  testOtherLayoutsAndGamepad();
  testVirtualDeck();
}
