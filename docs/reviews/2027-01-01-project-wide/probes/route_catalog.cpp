// This source includes the production backend with its hardware calls redirected.
// No PortAudio initialization or device query reaches an actual driver.
#include <portaudio.h>
#include <miniaudio.h>
#include <chrono>
#include <thread>
#include <atomic>
#include <iostream>
#include <vector>

namespace fixture {
// Simulate all physical miniaudio backends failing by allowing only Null.
ma_result nullOnly(ma_context *, const ma_device_config *config, ma_device *device) {
  const ma_backend null = ma_backend_null;
  return ma_device_init_ex(&null, 1, nullptr, config, device);
}
struct Item { const char *name; char tag; };
std::vector<Item> outputs;
int primary = 0;
int opened = -1;
int scans = 0;
int formatChecks = 0;
int openCalls = 0;
bool detached = false;
bool running = false;
int streamState() {
  return detached ? static_cast<int>(paDeviceUnavailable) : !running;
}
int count() { ++scans; return static_cast<int>(outputs.size()); }
const PaDeviceInfo *device(int i) {
  static PaDeviceInfo value{};
  value.name = outputs.at(i).name;
  value.maxOutputChannels = 2;
  value.defaultSampleRate = 44100;
  return &value;
}
const PaHostApiInfo *host(int) {
  static PaHostApiInfo value{};
  value.name = "Fixture";
  return &value;
}
PaError open(PaStream **stream, const PaStreamParameters *,
             const PaStreamParameters *out, double, unsigned long, PaStreamFlags,
             PaStreamCallback *, void *) {
  ++openCalls;
  opened = out->device;
  *stream = &opened;
  return paNoError;
}
}
#define ma_device_init fixture::nullOnly
#define Pa_Initialize() paNoError
#define Pa_Terminate() paNoError
#define Pa_GetDeviceCount fixture::count
#define Pa_GetDefaultOutputDevice() fixture::primary
#define Pa_GetDeviceInfo fixture::device
#define Pa_GetHostApiInfo fixture::host
#define Pa_IsFormatSupported(...) (++fixture::formatChecks, paFormatIsSupported)
#define Pa_OpenStream fixture::open
#define Pa_GetStreamInfo(...) nullptr
#define Pa_IsStreamStopped(...) fixture::streamState()
#define Pa_AbortStream(...) (fixture::running = false, paNoError)
#define Pa_CloseStream(...) paNoError
#define Pa_StartStream(...) (fixture::running = true, paNoError)
#define Pa_StopStream(...) (fixture::running = false, paNoError)
#define Pa_GetStreamTime(...) 1.0
#define Pa_GetErrorText(...) "fixture"
#define desktopOutputIsBluetooth(...) fakeRoute(__VA_ARGS__)
#define SelectPortAudioBufferFrameOptions testBufferOptions
#define CreatePlatformBackendFactory testFactory
#include "audio/AudioBackend.cpp"

#include "audio/PreviewStreamPlayer.h"
#include "audio/ApplicationAudio.h"

namespace audio {
std::optional<bool> fakeRoute(void *, bool) { return std::nullopt; }
}

int main() {
  using namespace fixture;
  std::string error;
  {
    outputs = {{"A", 'a'}, {"B", 'b'}};
    audio::PortAudioFactory factory;
    outputs.push_back({"C",'c'});
    primary = 1;
    auto now = factory.capabilities();
    auto s = factory.open({}, nullptr, nullptr, error);
    if (!s) return 1;
    std::cout << "added=" << outputs.size() << " list=" << now.outputDevices.size()
              << " default=" << primary << " opened=" << opened << '\n';
    s.reset();
    outputs.pop_back();
    outputs.erase(outputs.begin() + 1);
    primary = 0;
    std::cout << "removed=" << outputs.size()
              << " list=" << factory.capabilities().outputDevices.size()
              << " scans=" << scans << '\n';
  }
  outputs = {{"Twin",'x'}, {"Twin",'y'}};
  audio::StreamRequest selected;
  {
    audio::PortAudioFactory factory;
    const auto devices = factory.capabilities().outputDevices;
    selected.deviceId = devices.at(1).id;
    auto s = factory.open(selected, nullptr, nullptr, error);
    if (!s) return 2;
    std::cout << "labelsEqual=" << (devices[0].name == devices[1].name)
              << " selected=" << outputs.at(opened).tag << '\n';
  }
  std::swap(outputs[0], outputs[1]);
  audio::PortAudioFactory factory;
  auto s = factory.open(selected, nullptr, nullptr, error);
  if (!s) return 3;
  std::cout << "sameIdReopened=" << outputs.at(opened).tag << '\n';
  s.reset();
  {
    outputs.assign(8, {"Output", 'a'});
    const int beforeChecks = formatChecks;
    const int beforeScans = scans;
    for (int i = 0; i < 10; ++i) {
      audio::PreviewStreamPlayer unused(audio::testFactory());
    }
    std::cout << "unusedPlayers=10 scans=" << scans - beforeScans
              << " formatChecks=" << formatChecks - beforeChecks << '\n';
  }
  {
    outputs = {{"A", 'a'}, {"B", 'b'}};
    Stopwatch clock;
    audio::ApplicationAudio app(&clock, audio::testFactory());
    audio::StreamRequest next{.deviceId = app.capabilities().outputDevices.at(1).id};
    detached = true;
    const int beforeOpens = openCalls;
    int successes = 0;
    for (int i = 0; i < 3; ++i) successes += app.restart(next, error);
    std::cout << "detachedRetries=3 switches=" << successes
              << " newOpens=" << openCalls - beforeOpens << " error=[" << error << "]\n";
    detached = false;
    std::cout << "reconnectedSwitch=" << app.restart(next, error) << " opened=" << opened << '\n';
  }
  outputs.clear();
  std::atomic_int calls = 0;
  audio::DesktopAudioFactory fallback;
  auto silent = fallback.open({}, [](void *out, std::uint32_t frames, int channels, void *data) {
    std::fill_n(static_cast<short *>(out), frames * channels, short{0});
    ++*static_cast<std::atomic_int *>(data);
  }, &calls, error);
  if (!silent) return 4;
  const bool started = silent->start(error);
  for (int i = 0; i < 100 && calls.load() == 0; ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  const auto state = silent->runtimeState();
  std::cout << "nullEnabled=" << ma_is_backend_enabled(ma_backend_null)
            << " started=" << started << " running=" << silent->isStarted()
            << " samples=" << state.effectiveBufferFrames
            << " callbacks=" << calls << " error=[" << error << "]\n";
  silent->stop(error);
}
