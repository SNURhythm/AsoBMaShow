#include "input/NavigationInput.h"
#include <SDL3/SDL_gamepad.h>
#include <iostream>
using Kind = input::LogicalActionKind;
using Direction = input::ControlDirection;

void report(const char *label, NavigationInput::Frame frame) {
  std::cout << label << " back=" << (frame.command == NavigationAction::Back)
            << " confirm=" << (frame.command == NavigationAction::Confirm)
            << " none=" << (frame.command == NavigationAction::None)
            << " rows=" << frame.rows << " shortcuts=" << frame.shortcuts.size() << '\n';
}

int main() {
  input::PhysicalControl east{"pad", input::DeviceClass::GameController,
                              input::ControlKind::Button, SDL_GAMEPAD_BUTTON_EAST};
  InputProfile profile;
  auto testEast = [&](const char *label) {
    NavigationInput reader(profile, {});
    reader.consumeController({.control = east, .normalizedValue = 1});
    report(label, reader.takeFrame(100));
  };
  testEast("unmapped");
  profile.bindings.push_back({.action = {Kind::Pause}, .control = east});
  testEast("pause");
  profile.bindings.front().action = {Kind::Lane, 1};
  testEast("lane1");

  input::PhysicalControl stick{"pad", input::DeviceClass::GameController,
                               input::ControlKind::Axis, SDL_GAMEPAD_AXIS_LEFTX};
  auto left = stick, right = stick;
  left.direction = Direction::Negative;
  right.direction = Direction::Positive;
  profile.bindings = {{.action = {Kind::Start}, .control = left}};
  auto testStick = [&](const char *label) {
    NavigationInput reader(profile, {});
    reader.consumeController({.control = stick, .normalizedValue = 0});
    (void)reader.takeFrame(100);
    reader.consumeController({.control = stick, .normalizedValue = -0.8F});
    report(label, reader.takeFrame(200));
    reader.consumeController({.control = stick, .normalizedValue = 0});
    report("release", reader.takeFrame(300));
  };
  testStick("start");
  profile.bindings.push_back({.action = {Kind::ScratchClockwise}, .control = right});
  testStick("start+scratch");
}
