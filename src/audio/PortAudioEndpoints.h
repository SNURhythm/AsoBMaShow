#pragma once

#include "../StableHash.h"
#include "../targets.h"

#include <miniaudio.h>
#include <portaudio.h>
#if TARGET_OS_OSX
#include <CoreAudio/CoreAudio.h>
#include <pa_mac_core.h>
#elif TARGET_OS_WINDOWS
#include <mmdeviceapi.h>
#include <pa_win_wasapi.h>
#elif TARGET_OS_LINUX
#include <filesystem>
#include <fstream>
#endif

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace audio::portaudio_endpoints {

// PortAudio's public catalog is normally a snapshot from Pa_Initialize.
// Read current endpoints without terminating the active playback stream.
struct Endpoint {
  std::string key;
  std::string name;
  std::string address;
  bool isDefault = false;
};

inline std::string identifier(std::string_view key) {
  if (key.empty()) return {};
  return "portaudio-uid:" + stable_hash::hex64(stable_hash::fnv1a64(key));
}

#if TARGET_OS_OSX
inline constexpr auto nativeHost = paCoreAudio;
inline constexpr auto nativeBackend = ma_backend_coreaudio;

inline std::string streamIdentifier(PaStream *stream) {
  const auto device = PaMacCore_GetStreamOutputDevice(stream);
  AudioObjectPropertyAddress address{kAudioDevicePropertyDeviceUID,
                                     kAudioObjectPropertyScopeGlobal,
                                     kAudioObjectPropertyElementMain};
  CFStringRef uid = nullptr;
  UInt32 size = sizeof(uid);
  if (device == kAudioObjectUnknown ||
      AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &uid) != noErr ||
      !uid) return {};
  char value[256]{};
  const bool valid = CFStringGetCString(uid, value, sizeof(value), kCFStringEncodingUTF8);
  CFRelease(uid);
  return valid ? identifier(std::string("coreaudio:") + value) : std::string{};
}
#elif TARGET_OS_WINDOWS
inline constexpr auto nativeHost = paWASAPI;
inline constexpr auto nativeBackend = ma_backend_wasapi;

inline std::string wasapiKey(const wchar_t *id) {
  if (!id || !*id) return {};
  const std::wstring_view text(id);
  return "wasapi:" + std::string(reinterpret_cast<const char *>(text.data()),
                                 text.size() * sizeof(wchar_t));
}

inline std::string wasapiAddress(PaDeviceIndex index) {
  void *borrowed = nullptr;
  if (PaWasapi_GetIMMDevice(index, &borrowed) != paNoError || !borrowed) return {};
  LPWSTR id = nullptr;
  if (FAILED(static_cast<IMMDevice *>(borrowed)->GetId(&id))) return {};
  const auto key = wasapiKey(id);
  CoTaskMemFree(id);
  return key;
}
#elif TARGET_OS_LINUX
inline constexpr auto nativeHost = paALSA;
inline constexpr auto nativeBackend = ma_backend_alsa;

inline std::string alsaKey(std::string_view address) {
  // ALSA card numbers change at hotplug. Prefer a USB serial and PCM
  // subdevice, otherwise identify the physical bus path and PCM subdevice.
  if (!address.starts_with(':')) return {};
  const auto comma = address.find(',');
  if (comma == std::string_view::npos || comma < 2 ||
      address.substr(1, comma - 1).find_first_not_of("0123456789") != std::string_view::npos)
    return {};
  std::error_code error;
  const auto bus = std::filesystem::canonical(
      "/sys/class/sound/card" + std::string(address.substr(1, comma - 1)) + "/device", error);
  if (error) return {};
  const auto usb = bus.parent_path();
  std::string serial, vendor, product;
  const auto suffix = std::string(address.substr(comma));
  if (std::getline(std::ifstream(usb / "idVendor"), vendor)) {
    // The USB port alone can identify a different device after a swap.
    if (!std::getline(std::ifstream(usb / "serial"), serial) || serial.empty() ||
        !std::getline(std::ifstream(usb / "idProduct"), product)) return {};
    return "alsa-usb:" + vendor + ":" + product + ":" + serial + suffix;
  }
  return "alsa-bus:" + bus.string() + suffix;
}
#endif

inline std::optional<std::vector<Endpoint>> snapshot() {
  ma_context context{};
  if (ma_context_init(&nativeBackend, 1, nullptr, &context) != MA_SUCCESS)
    return std::nullopt;
  struct Close { ma_context &context; ~Close() { ma_context_uninit(&context); } } close{context};
  ma_device_info *outputs = nullptr;
  ma_uint32 count = 0;
  if (ma_context_get_devices(&context, &outputs, &count, nullptr, nullptr) != MA_SUCCESS)
    return std::nullopt;
  std::vector<Endpoint> result;
  for (ma_uint32 index = 0; index < count; ++index) {
    const auto &output = outputs[index];
    Endpoint entry{.name = output.name, .isDefault = output.isDefault != 0};
#if TARGET_OS_OSX
    entry.address = entry.name;
    if (*output.id.coreaudio) entry.key = std::string("coreaudio:") + output.id.coreaudio;
#elif TARGET_OS_WINDOWS
    entry.address = entry.key = wasapiKey(output.id.wasapi);
#elif TARGET_OS_LINUX
    entry.address = output.id.alsa;
    entry.key = alsaKey(entry.address);
    if (!entry.address.starts_with(':')) continue; // Keep PortAudio's logical PCMs.
#endif
    result.push_back(std::move(entry));
  }
  return result;
}

inline std::string address([[maybe_unused]] PaDeviceIndex index,
                           [[maybe_unused]] const std::string &name) {
#if TARGET_OS_OSX
  return name;
#elif TARGET_OS_WINDOWS
  return wasapiAddress(index);
#elif TARGET_OS_LINUX
  const auto start = name.rfind("hw:");
  return start != std::string::npos && name.ends_with(')')
      ? name.substr(start + 2, name.size() - start - 3) : std::string{};
#endif
}

} // namespace audio::portaudio_endpoints
