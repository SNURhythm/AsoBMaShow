// Exercise the production factory with a synthetic PortAudio registry. The
// only miniaudio backend linked into this fixture is the silent test backend.
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_NULL
#define MINIAUDIO_IMPLEMENTATION
#include "audio/PortAudioEndpoints.h"
#include "audio/SharedAudioOutput.h"
#include "support/FixtureCheck.h"

namespace fixture {
struct Output { const char *name; const char *uid; int channels = 2; };
std::vector<Output> devices;
int previousCount = -1;
int primary = 0, selected = -1, scans = 0, checks = 0, aborts = 0, closes = 0;
bool detached = false, opened = false, started = false, reverse = false, identified = true;
bool simulateFallback = false, fallbackRunning = false;
ma_context fallbackContext{};
std::optional<bool> processRoute;
std::vector<bool> refreshRequests;
ma_result initializeFallback(ma_context *context, const ma_device_config *config, ma_device *device) {
  if (!simulateFallback) return ma_device_init(context, config, device);
  device->pContext = &fallbackContext;
  device->sampleRate = 44100;
  return MA_SUCCESS;
}
void releaseFallback(ma_device *device) {
  if (device->pContext != &fallbackContext) ma_device_uninit(device);
}
const PaDeviceInfo *device(int i) {
  static PaDeviceInfo info{};
  info.name = devices.at(i).name;
  info.maxOutputChannels = devices.at(i).channels;
  info.defaultSampleRate = 44100;
  return &info;
}
const PaHostApiInfo *host(int) {
  static PaHostApiInfo info{};
  info.type = paCoreAudio;
  info.name = "Fixture";
  return &info;
}
PaError open(PaStream **out, const PaStreamParameters *, const PaStreamParameters *output,
             double, unsigned long, PaStreamFlags, PaStreamCallback *, void *) {
  CHECK_FIXTURE(!opened && !started);
  selected = output->device;
  *out = &selected;
  opened = true;
  return paNoError;
}
PaError close() {
  CHECK_FIXTURE(opened && !started);
  ++closes;
  opened = false;
  return paNoError;
}
PaError terminate() {
  CHECK_FIXTURE(!opened);
  return paNoError;
}
}

namespace audio::fixture_endpoints {
using portaudio_endpoints::identifier;
using portaudio_endpoints::Endpoint;
constexpr auto nativeHost = paCoreAudio;
std::string address(int, const std::string &name) { return name; }
std::optional<std::vector<Endpoint>> snapshot() {
  if (!fixture::identified) return std::nullopt;
  std::vector<Endpoint> entries;
  for (const auto &device : fixture::devices)
    entries.push_back({device.uid, device.name, device.name, false});
  if (!entries.empty()) entries.at(fixture::primary).isDefault = true;
  if (fixture::reverse) std::ranges::reverse(entries);
  return entries;
}
std::string streamIdentifier(PaStream *) {
  return identifier(fixture::devices.at(fixture::selected).uid);
}
}

#define portaudio_endpoints fixture_endpoints
#define Pa_Initialize() paNoError
#define Pa_Terminate() fixture::terminate()
#define Pa_GetDeviceCount() (++fixture::scans, fixture::previousCount >= 0 ? fixture::previousCount : static_cast<int>(fixture::devices.size()))
#define Pa_GetDefaultOutputDevice() fixture::primary
#define Pa_GetDeviceInfo fixture::device
#define Pa_GetHostApiInfo fixture::host
#define Pa_IsFormatSupported(...) (++fixture::checks, paFormatIsSupported)
#define Pa_OpenStream fixture::open
#define Pa_GetStreamInfo(...) nullptr
#define Pa_IsStreamStopped(...) (fixture::detached ? int(paDeviceUnavailable) : int(!fixture::started))
#define Pa_AbortStream(...) (++fixture::aborts, fixture::started = false, paNoError)
#define Pa_CloseStream(...) fixture::close()
#define Pa_StartStream(...) (fixture::started = true, paNoError)
#define Pa_StopStream(...) (fixture::started = false, paNoError)
#define Pa_GetStreamTime(...) 1.0
#define Pa_GetErrorText(...) "fixture"
#define ma_device_init fixture::initializeFallback
#define ma_device_uninit fixture::releaseFallback
#define ma_device_start(...) (fixture::fallbackRunning = true, MA_SUCCESS)
#define ma_device_stop(...) (fixture::fallbackRunning = false, MA_SUCCESS)
#define ma_device_get_state(...) (fixture::fallbackRunning ? ma_device_state_started : ma_device_state_stopped)
#if TARGET_OS_OSX
// Exercise the process route used on Linux and Windows, keeping the Mac
// endpoint checks above. The process probe below uses no platform API.
#undef TARGET_OS_LINUX
#define TARGET_OS_LINUX 1
#endif
#include "audio/AudioBackend.cpp"

namespace audio {
std::optional<bool> desktopOutputIsBluetooth(void *, bool) { return std::nullopt; }
std::optional<bool> desktopProcessOutputIsBluetooth(bool refresh) {
  fixture::refreshRequests.push_back(refresh);
  return fixture::processRoute;
}
}

int main() {
  using namespace fixture;
  std::string error;
  devices = {{"A", "a"}, {"B", "b"}, {"Mono", "m", 1}};
  for (int i = 0; i < 10; ++i) (void)audio::CreatePlatformBackendFactory();
  CHECK_FIXTURE(scans == 0 && checks == 0);
  {
    audio::SharedAudioOutput output(std::make_unique<audio::PortAudioFactory>());
    CHECK_FIXTURE(output.start(error) && selected == 0);
    previousCount = static_cast<int>(devices.size());
    devices.push_back({"C", "c"});
    primary = 1;
    const auto available = output.capabilities();
    CHECK_FIXTURE(available.outputDevices.size() == 3 && available.outputDevices[1].isDefault);
    CHECK_FIXTURE(available.outputDevices.back().name == "Fixture — C");
    CHECK_FIXTURE(opened && started && closes == 0);
    previousCount = -1;
    detached = true;
    CHECK_FIXTURE(output.reopen({}, error) && output.start(error));
    CHECK_FIXTURE(selected == 1 && aborts == 1 && closes == 1);
    // Even a persistent status failure must drain and close each previous
    // stream before opening the next one. The open stub checks exclusivity.
    primary = 0;
    CHECK_FIXTURE(output.reopen({}, error) && output.start(error));
    CHECK_FIXTURE(selected == 0 && aborts == 2 && closes == 2);
    detached = false;
    devices.pop_back();
    CHECK_FIXTURE(output.capabilities().outputDevices.size() == 2);
  }
  devices = {{"Twin", "x"}, {"Twin", "y"}};
  primary = 0;
  audio::StreamRequest selectedDevice;
  {
    audio::PortAudioFactory factory;
    const auto rows = factory.capabilities().outputDevices;
    CHECK_FIXTURE(rows.size() == 2 && rows.front().name != rows.back().name);
    selectedDevice.deviceId = rows.back().id;
  }
  std::swap(devices[0], devices[1]);
  {
    audio::PortAudioFactory factory;
#if TARGET_OS_OSX
    reverse = true; // UID verification corrects an inconsistent native order.
#endif
    auto stream = factory.open(selectedDevice, nullptr, nullptr, error);
    CHECK_FIXTURE(stream && selected == 0);
    stream.reset();
    reverse = false;
    devices.erase(devices.begin());
    CHECK_FIXTURE(!factory.open(selectedDevice, nullptr, nullptr, error));
    const auto oldId = "portaudio:" + stable_hash::hex64(stable_hash::fnv1a64("Fixture\nTwin")) + ":1";
    CHECK_FIXTURE(!factory.open({.deviceId = oldId}, nullptr, nullptr, error));
  }
  identified = false;
  devices.push_back({"Twin", "y"});
  {
    audio::PortAudioFactory factory;
    selectedDevice.deviceId = factory.capabilities().outputDevices.back().id;
    CHECK_FIXTURE(factory.open(selectedDevice, nullptr, nullptr, error));
  }
  {
    audio::PortAudioFactory factory;
    CHECK_FIXTURE(!factory.open(selectedDevice, nullptr, nullptr, error));
  }
  devices.clear();
  audio::DesktopAudioFactory fallback;
  CHECK_FIXTURE(!fallback.open({}, nullptr, nullptr, error) && !error.empty());
  CHECK_FIXTURE(refreshRequests.empty());
  simulateFallback = true;
  fallbackContext.backend = ma_backend_pulseaudio;
  auto output = fallback.open({}, nullptr, nullptr, error);
  CHECK_FIXTURE(output && !output->outputIsBluetooth(true) && refreshRequests.empty());
  CHECK_FIXTURE(output->start(error));
  CHECK_FIXTURE(!output->outputIsBluetooth(true)); // Unknown or mixed.
  processRoute = false;
  CHECK_FIXTURE(output->outputIsBluetooth(false) == false);
  processRoute = true;
  CHECK_FIXTURE(output->outputIsBluetooth(true) == true);
  processRoute.reset();
  CHECK_FIXTURE(!output->outputIsBluetooth(true)); // Do not reuse the last known Bluetooth result.
  CHECK_FIXTURE(output->stop(error) && !output->outputIsBluetooth(true));
  CHECK_FIXTURE((refreshRequests == std::vector<bool>{true, false, true, true}));
}
