#include "input/WindowsRealtimeInputMapping.h"

#include <cstdint>
#include <iostream>
#include <limits>
#include <string_view>
#include <utility>

namespace {
int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

void testKeyboardMappingMatchesSdlWindowsRules() {
  expect(windowsRealtimeSdlScancode(0x41, 0x1E, false) == SDL_SCANCODE_A,
         "set-1 letter scan codes map to SDL scancodes");
  expect(windowsRealtimeSdlScancode(0x0D, 0x1C, true) ==
             SDL_SCANCODE_KP_ENTER,
         "extended return maps to keypad enter");
  expect(windowsRealtimeSdlScancode(0x11, 0x1D, true) ==
             SDL_SCANCODE_RCTRL,
         "extended control maps to right control");
  expect(windowsRealtimeSdlScancode(0x24, 0x47, false) == SDL_SCANCODE_KP_7,
         "non-extended navigation scan codes map to keypad keys");
  expect(windowsRealtimeSdlScancode(0x19, 0x71, false) == SDL_SCANCODE_LANG2 &&
             windowsRealtimeSdlScancode(0x15, 0x72, false) == SDL_SCANCODE_LANG1 &&
             windowsRealtimeSdlScancode(0, 0x77, false) == SDL_SCANCODE_LANG4 &&
             windowsRealtimeSdlScancode(0, 0x78, false) == SDL_SCANCODE_LANG3,
         "language keys match SDL capture");
  expect(windowsRealtimeSdlScancode(0xB3, 0x22, true) == SDL_SCANCODE_MEDIA_PLAY_PAUSE &&
             windowsRealtimeSdlScancode(0, 0x22, true) == SDL_SCANCODE_MEDIA_PLAY_PAUSE &&
             windowsRealtimeSdlScancode(0xB3, 0, false) == SDL_SCANCODE_MEDIA_PLAY_PAUSE &&
             windowsRealtimeSdlScancode(0x47, 0x22, false) == SDL_SCANCODE_G,
         "extended media scan and virtual play/pause differ from unextended G");
  expect(windowsRealtimeSdlScancode(0x7F, 0, false) == SDL_SCANCODE_F16,
         "virtual-key-only extended function keys remain bindable");
}

void testXInputMappingMatchesSdlControllerLayout() {
  for (const auto [raw, expected] : {std::pair{-32768, 32767}, {-2000, 2000},
                                     {0, 0}, {2000, -2000}, {32766, -32766},
                                     {32767, -32768}}) {
    const auto value = static_cast<std::int16_t>(raw);
    const auto sticks = windowsRealtimeControllerState({.leftY = value, .rightY = value});
    expect(sticks.axes[SDL_GAMEPAD_AXIS_LEFTY] == expected &&
               sticks.axes[SDL_GAMEPAD_AXIS_RIGHTY] == expected,
           "both Y axes reach full scale while interior thresholds stay unchanged");
  }
  const auto state = windowsRealtimeControllerState(
      {.buttons = static_cast<std::uint16_t>(0x1000 | 0x0001 | 0x0200),
       .leftTrigger = 255,
       .rightTrigger = 0,
       .leftX = -1234,
       .leftY = 2000,
       .rightX = 3000,
       .rightY = std::numeric_limits<std::int16_t>::min()});
  expect(state.buttons[SDL_GAMEPAD_BUTTON_SOUTH],
         "XInput A maps to SDL controller A");
  expect(state.buttons[SDL_GAMEPAD_BUTTON_DPAD_UP],
         "XInput dpad up maps to SDL controller dpad up");
  expect(state.buttons[SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER],
         "XInput shoulder maps to SDL controller shoulder");
  expect(!state.buttons[SDL_GAMEPAD_BUTTON_EAST],
         "inactive XInput buttons stay inactive");
  expect(state.axes[SDL_GAMEPAD_AXIS_LEFTX] == -1234,
         "horizontal stick axes retain XInput polarity");
  expect(state.axes[SDL_GAMEPAD_AXIS_LEFTY] == -2000,
         "vertical stick axes use SDL polarity");
  expect(state.axes[SDL_GAMEPAD_AXIS_RIGHTY] == 32767,
         "minimum XInput Y saturates safely when inverted");
  expect(state.axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] == 32767 &&
             state.axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] == 0,
         "XInput triggers use SDL's zero-to-positive axis range");
}
} // namespace

int main() {
  testKeyboardMappingMatchesSdlWindowsRules();
  testXInputMappingMatchesSdlControllerLayout();
  return failures == 0 ? 0 : 1;
}
