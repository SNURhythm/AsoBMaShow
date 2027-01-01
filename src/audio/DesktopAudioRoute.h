#pragma once
#include <optional>

namespace audio {
// Windows sessions and PipeWire nodes belong to the process, independent
// of whether PortAudio or miniaudio opened the real playback device.
std::optional<bool> desktopProcessOutputIsBluetooth(bool refresh);
// PortAudio's stream is opaque (void). Unknown routes must not reset a profile.
std::optional<bool> desktopOutputIsBluetooth(void *stream, bool refresh = false);
}
