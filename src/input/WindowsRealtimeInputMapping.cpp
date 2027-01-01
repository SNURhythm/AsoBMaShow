#include "WindowsRealtimeInputMapping.h"

#include <algorithm>
#include <array>
#include <limits>

namespace {

// Kept equivalent to SDL's Windows set-1 scan-code table so keys captured by
// the native realtime source resolve the same bindings as SDL events.
constexpr std::array<SDL_Scancode, 128> kWindowsScanCodes{
    SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_1,
    SDL_SCANCODE_2, SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5,
    SDL_SCANCODE_6, SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9,
    SDL_SCANCODE_0, SDL_SCANCODE_MINUS, SDL_SCANCODE_EQUALS,
    SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_TAB, SDL_SCANCODE_Q,
    SDL_SCANCODE_W, SDL_SCANCODE_E, SDL_SCANCODE_R, SDL_SCANCODE_T,
    SDL_SCANCODE_Y, SDL_SCANCODE_U, SDL_SCANCODE_I, SDL_SCANCODE_O,
    SDL_SCANCODE_P, SDL_SCANCODE_LEFTBRACKET, SDL_SCANCODE_RIGHTBRACKET,
    SDL_SCANCODE_RETURN, SDL_SCANCODE_LCTRL, SDL_SCANCODE_A,
    SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_G,
    SDL_SCANCODE_H, SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L,
    SDL_SCANCODE_SEMICOLON, SDL_SCANCODE_APOSTROPHE, SDL_SCANCODE_GRAVE,
    SDL_SCANCODE_LSHIFT, SDL_SCANCODE_BACKSLASH, SDL_SCANCODE_Z,
    SDL_SCANCODE_X, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_B,
    SDL_SCANCODE_N, SDL_SCANCODE_M, SDL_SCANCODE_COMMA,
    SDL_SCANCODE_PERIOD, SDL_SCANCODE_SLASH, SDL_SCANCODE_RSHIFT,
    SDL_SCANCODE_KP_MULTIPLY, SDL_SCANCODE_LALT, SDL_SCANCODE_SPACE,
    SDL_SCANCODE_CAPSLOCK, SDL_SCANCODE_F1, SDL_SCANCODE_F2,
    SDL_SCANCODE_F3, SDL_SCANCODE_F4, SDL_SCANCODE_F5,
    SDL_SCANCODE_F6, SDL_SCANCODE_F7, SDL_SCANCODE_F8,
    SDL_SCANCODE_F9, SDL_SCANCODE_F10, SDL_SCANCODE_NUMLOCKCLEAR,
    SDL_SCANCODE_SCROLLLOCK, SDL_SCANCODE_KP_7, SDL_SCANCODE_KP_8,
    SDL_SCANCODE_KP_9, SDL_SCANCODE_KP_MINUS, SDL_SCANCODE_KP_4,
    SDL_SCANCODE_KP_5, SDL_SCANCODE_KP_6, SDL_SCANCODE_KP_PLUS,
    SDL_SCANCODE_KP_1, SDL_SCANCODE_KP_2, SDL_SCANCODE_KP_3,
    SDL_SCANCODE_KP_0, SDL_SCANCODE_KP_PERIOD, SDL_SCANCODE_UNKNOWN,
    SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_NONUSBACKSLASH, SDL_SCANCODE_F11,
    SDL_SCANCODE_F12, SDL_SCANCODE_KP_EQUALS, SDL_SCANCODE_UNKNOWN,
    SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_INTERNATIONAL6, SDL_SCANCODE_UNKNOWN,
    SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN,
    SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN,
    SDL_SCANCODE_F13, SDL_SCANCODE_F14, SDL_SCANCODE_F15,
    SDL_SCANCODE_F16, SDL_SCANCODE_F17, SDL_SCANCODE_F18,
    SDL_SCANCODE_F19, SDL_SCANCODE_F20, SDL_SCANCODE_F21,
    SDL_SCANCODE_F22, SDL_SCANCODE_F23, SDL_SCANCODE_UNKNOWN,
    SDL_SCANCODE_INTERNATIONAL2, SDL_SCANCODE_LANG2, SDL_SCANCODE_LANG1,
    SDL_SCANCODE_INTERNATIONAL1, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_UNKNOWN,
    SDL_SCANCODE_F24, SDL_SCANCODE_LANG4, SDL_SCANCODE_LANG3,
    SDL_SCANCODE_INTERNATIONAL4, SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_INTERNATIONAL5,
    SDL_SCANCODE_UNKNOWN, SDL_SCANCODE_INTERNATIONAL3, SDL_SCANCODE_KP_COMMA,
    SDL_SCANCODE_UNKNOWN};

// E0 is a separate scan bank in SDL/src/events/scancodes_windows.h.
SDL_Scancode extendedScancode(std::uint32_t code) noexcept {
  switch (code) {
  case 0x07: return SDL_SCANCODE_AGAIN;
  case 0x08: return SDL_SCANCODE_UNDO;
  case 0x0A: return SDL_SCANCODE_PASTE;
  case 0x10: return SDL_SCANCODE_MEDIA_PREVIOUS_TRACK;
  case 0x17: return SDL_SCANCODE_CUT;
  case 0x18: return SDL_SCANCODE_COPY;
  case 0x19: return SDL_SCANCODE_MEDIA_NEXT_TRACK;
  case 0x1C: return SDL_SCANCODE_KP_ENTER;
  case 0x1D: return SDL_SCANCODE_RCTRL;
  case 0x20: return SDL_SCANCODE_MUTE;
  case 0x22: return SDL_SCANCODE_MEDIA_PLAY_PAUSE;
  case 0x24: return SDL_SCANCODE_MEDIA_STOP;
  case 0x2C: return SDL_SCANCODE_MEDIA_EJECT;
  case 0x2E: return SDL_SCANCODE_VOLUMEDOWN;
  case 0x30: return SDL_SCANCODE_VOLUMEUP;
  case 0x32: return SDL_SCANCODE_AC_HOME;
  case 0x35: return SDL_SCANCODE_KP_DIVIDE;
  case 0x36: return SDL_SCANCODE_RSHIFT;
  case 0x37: return SDL_SCANCODE_PRINTSCREEN;
  case 0x38: return SDL_SCANCODE_RALT;
  case 0x3B: return SDL_SCANCODE_HELP;
  case 0x3E: return SDL_SCANCODE_AC_NEW;
  case 0x3F: return SDL_SCANCODE_AC_OPEN;
  case 0x40: return SDL_SCANCODE_AC_CLOSE;
  case 0x45: return SDL_SCANCODE_NUMLOCKCLEAR;
  case 0x46: return SDL_SCANCODE_PAUSE;
  case 0x47: return SDL_SCANCODE_HOME;
  case 0x48: return SDL_SCANCODE_UP;
  case 0x49: return SDL_SCANCODE_PAGEUP;
  case 0x4B: return SDL_SCANCODE_LEFT;
  case 0x4D: return SDL_SCANCODE_RIGHT;
  case 0x4F: return SDL_SCANCODE_END;
  case 0x50: return SDL_SCANCODE_DOWN;
  case 0x51: return SDL_SCANCODE_PAGEDOWN;
  case 0x52: return SDL_SCANCODE_INSERT;
  case 0x53: return SDL_SCANCODE_DELETE;
  case 0x57: return SDL_SCANCODE_AC_SAVE;
  case 0x58: return SDL_SCANCODE_AC_PRINT;
  case 0x5B: return SDL_SCANCODE_LGUI;
  case 0x5C: return SDL_SCANCODE_RGUI;
  case 0x5D: return SDL_SCANCODE_APPLICATION;
  case 0x5E: return SDL_SCANCODE_POWER;
  case 0x5F: return SDL_SCANCODE_SLEEP;
  case 0x63: return SDL_SCANCODE_WAKE;
  case 0x65: return SDL_SCANCODE_AC_SEARCH;
  case 0x66: return SDL_SCANCODE_AC_BOOKMARKS;
  case 0x67: return SDL_SCANCODE_AC_REFRESH;
  case 0x68: return SDL_SCANCODE_AC_STOP;
  case 0x69: return SDL_SCANCODE_AC_FORWARD;
  case 0x6A: return SDL_SCANCODE_AC_BACK;
  case 0x6D: return SDL_SCANCODE_MEDIA_SELECT;
  default: return SDL_SCANCODE_UNKNOWN;
  }
}

SDL_Scancode virtualKeyScancode(std::uint32_t virtualKey) noexcept {
  switch (virtualKey) {
  case 0x08: return SDL_SCANCODE_BACKSPACE;
  case 0x14: return SDL_SCANCODE_CAPSLOCK;
  case 0x1F: return SDL_SCANCODE_MODE;
  case 0x29: return SDL_SCANCODE_SELECT;
  case 0x2B: return SDL_SCANCODE_EXECUTE;
  case 0x2F: return SDL_SCANCODE_HELP;
  case 0x13: return SDL_SCANCODE_PAUSE;
  case 0x90: return SDL_SCANCODE_NUMLOCKCLEAR;
  case 0x7C: return SDL_SCANCODE_F13;
  case 0x7D: return SDL_SCANCODE_F14;
  case 0x7E: return SDL_SCANCODE_F15;
  case 0x7F: return SDL_SCANCODE_F16;
  case 0x80: return SDL_SCANCODE_F17;
  case 0x81: return SDL_SCANCODE_F18;
  case 0x82: return SDL_SCANCODE_F19;
  case 0x83: return SDL_SCANCODE_F20;
  case 0x84: return SDL_SCANCODE_F21;
  case 0x85: return SDL_SCANCODE_F22;
  case 0x86: return SDL_SCANCODE_F23;
  case 0x87: return SDL_SCANCODE_F24;
  case 0x92: return SDL_SCANCODE_KP_EQUALS;
  case 0xA6: return SDL_SCANCODE_AC_BACK;
  case 0xA7: return SDL_SCANCODE_AC_FORWARD;
  case 0xA8: return SDL_SCANCODE_AC_REFRESH;
  case 0xA9: return SDL_SCANCODE_AC_STOP;
  case 0xAA: return SDL_SCANCODE_AC_SEARCH;
  case 0xAB: return SDL_SCANCODE_AC_BOOKMARKS;
  case 0xAC: return SDL_SCANCODE_AC_HOME;
  case 0xAD: return SDL_SCANCODE_MUTE;
  case 0xAE: return SDL_SCANCODE_VOLUMEDOWN;
  case 0xAF: return SDL_SCANCODE_VOLUMEUP;
  case 0xB0: return SDL_SCANCODE_MEDIA_NEXT_TRACK;
  case 0xB1: return SDL_SCANCODE_MEDIA_PREVIOUS_TRACK;
  case 0xB2: return SDL_SCANCODE_MEDIA_STOP;
  case 0xB3: return SDL_SCANCODE_MEDIA_PLAY_PAUSE;
  case 0xB5: return SDL_SCANCODE_MEDIA_SELECT;
  case 0xE2: return SDL_SCANCODE_NONUSBACKSLASH;
  case 0xF6: return SDL_SCANCODE_SYSREQ;
  case 0xF7: return SDL_SCANCODE_CRSEL;
  case 0xF8: return SDL_SCANCODE_EXSEL;
  case 0xFE: return SDL_SCANCODE_CLEAR;
  default: return SDL_SCANCODE_UNKNOWN;
  }
}

std::int16_t invertYAxis(std::int16_t value) noexcept {
  if (value == std::numeric_limits<std::int16_t>::min()) {
    return std::numeric_limits<std::int16_t>::max();
  }
  // Reach both normalized endpoints without shifting existing dead zones
  // or thresholds by one unit for intermediate XInput values.
  if (value == std::numeric_limits<std::int16_t>::max()) {
    return std::numeric_limits<std::int16_t>::min();
  }
  return static_cast<std::int16_t>(-value);
}

std::int16_t triggerAxis(std::uint8_t value) noexcept {
  return static_cast<std::int16_t>(
      static_cast<std::uint32_t>(value) * 32767U / 255U);
}

} // namespace

SDL_Scancode windowsRealtimeSdlScancode(std::uint32_t virtualKey,
                                        std::uint32_t scanCode,
                                        bool extended) noexcept {
  scanCode &= 0x7f;
  if (scanCode != 0) {
    if (extended) return extendedScancode(scanCode);
    if (scanCode == 0x45) return SDL_SCANCODE_PAUSE;
    return kWindowsScanCodes[scanCode];
  }
  const SDL_Scancode result = virtualKeyScancode(virtualKey);
  if (result == SDL_SCANCODE_UNKNOWN) {
    switch (virtualKey) {
    case 0x25: return SDL_SCANCODE_LEFT;
    case 0x26: return SDL_SCANCODE_UP;
    case 0x27: return SDL_SCANCODE_RIGHT;
    case 0x28: return SDL_SCANCODE_DOWN;
    case 0x11: return SDL_SCANCODE_LCTRL;
    case 0x56: return SDL_SCANCODE_V;
    default: break;
    }
  }
  return result;
}

WindowsGameControllerState
windowsRealtimeControllerState(const WindowsXInputSample &sample) noexcept {
  WindowsGameControllerState result;
  constexpr std::array buttonMasks{
      std::pair{SDL_GAMEPAD_BUTTON_SOUTH, std::uint16_t{0x1000}},
      std::pair{SDL_GAMEPAD_BUTTON_EAST, std::uint16_t{0x2000}},
      std::pair{SDL_GAMEPAD_BUTTON_WEST, std::uint16_t{0x4000}},
      std::pair{SDL_GAMEPAD_BUTTON_NORTH, std::uint16_t{0x8000}},
      std::pair{SDL_GAMEPAD_BUTTON_BACK, std::uint16_t{0x0020}},
      std::pair{SDL_GAMEPAD_BUTTON_GUIDE, std::uint16_t{0x0400}},
      std::pair{SDL_GAMEPAD_BUTTON_START, std::uint16_t{0x0010}},
      std::pair{SDL_GAMEPAD_BUTTON_LEFT_STICK, std::uint16_t{0x0040}},
      std::pair{SDL_GAMEPAD_BUTTON_RIGHT_STICK, std::uint16_t{0x0080}},
      std::pair{SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, std::uint16_t{0x0100}},
      std::pair{SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, std::uint16_t{0x0200}},
      std::pair{SDL_GAMEPAD_BUTTON_DPAD_UP, std::uint16_t{0x0001}},
      std::pair{SDL_GAMEPAD_BUTTON_DPAD_DOWN, std::uint16_t{0x0002}},
      std::pair{SDL_GAMEPAD_BUTTON_DPAD_LEFT, std::uint16_t{0x0004}},
      std::pair{SDL_GAMEPAD_BUTTON_DPAD_RIGHT, std::uint16_t{0x0008}}};
  for (const auto &[button, mask] : buttonMasks) {
    result.buttons[static_cast<std::size_t>(button)] =
        (sample.buttons & mask) != 0;
  }
  result.axes[SDL_GAMEPAD_AXIS_LEFTX] = sample.leftX;
  result.axes[SDL_GAMEPAD_AXIS_LEFTY] = invertYAxis(sample.leftY);
  result.axes[SDL_GAMEPAD_AXIS_RIGHTX] = sample.rightX;
  result.axes[SDL_GAMEPAD_AXIS_RIGHTY] = invertYAxis(sample.rightY);
  result.axes[SDL_GAMEPAD_AXIS_LEFT_TRIGGER] =
      triggerAxis(sample.leftTrigger);
  result.axes[SDL_GAMEPAD_AXIS_RIGHT_TRIGGER] =
      triggerAxis(sample.rightTrigger);
  return result;
}
