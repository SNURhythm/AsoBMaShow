#include "audio/ApplicationAudio.h"
#include "audio/PagedPreviewSource.h"
#include "audio/PreviewStreamPlayer.h"
#include "audio/SkinSystemSoundService.h"
#include "scene/SettingsAudioVideoModel.h"
#include <iostream>

struct Session final : audio::IPlaybackSession {
  int drains = 0;
  audio::PlaybackSnapshot suspendAndDrain() override {
    ++drains;
    return {.active = true};
  }
  bool restorePlayback(const audio::PlaybackSnapshot &, std::string &) override { return true; }
  void leavePlaybackStopped() override {}
};

struct Device final : audio::IBackend {
  bool running = false;
  audio::StreamRequest request;
  bool start(std::string &) override { running = true; return true; }
  bool stop(std::string &) override { running = false; return true; }
  bool isStarted() const override { return running; }
  audio::RuntimeState runtimeState() const override {
    return {.request = request, .effectiveSampleRate = 44100};
  }
};

struct Factory final : audio::IBackendFactory {
  int opens = 0;
  bool busy = true;
  bool mobile = false;
  audio::Capabilities capabilities() const override {
    if (mobile)
      return {.canSelectBufferFrames = true,
              .outputDevices = {{.name = "System Output", .isDefault = true,
                                 .bufferFrames = {0, 64, 128, 256, 512, 1024}}}};
    return {.canSelectOutputDevice = true,
            .outputDevices = {{.id = "default", .isDefault = true}, {.id = "usb"}}};
  }
  std::unique_ptr<audio::IBackend> open(const audio::StreamRequest &r,
      audio::RenderCallback, void *, std::string &error) override {
    ++opens;
    if (!r.deviceId.empty() && (mobile || r.deviceId != "usb" || busy)) {
      error = "unavailable";
      return {};
    }
    auto output = std::make_unique<Device>();
    output->request = r;
    return output;
  }
};

void testSavedRequests() {
  Stopwatch clock;
  auto factory = std::make_unique<Factory>();
  auto &counts = *factory;
  audio::ApplicationAudio runtime(&clock, std::move(factory));
  Session session;
  audio::AudioDeviceManager manager(runtime, session, {});
  player_settings::AudioSettings saved;
  saved.outputDeviceId = "unplugged";
  auto startup = manager.apply(saved);
  std::cout << "unsupported=" << (startup.status == audio::ApplyStatus::Unsupported)
            << " defaultActive=" << runtime.runtimeState().request.deviceId.empty() << '\n';
  bms_parser::Chart chart;
  chart.Meta.TotalLength = 1000000;
  audio::PreviewStreamPlayer player(std::make_unique<Factory>());
  for (std::string id : {saved.outputDeviceId, runtime.runtimeState().request.deviceId}) {
    player.SetRequest({.deviceId = id});
    std::string error;
    auto source = audio::PagedPreviewSource::Create(chart, {}, 0);
    std::cout << "preview[" << id << "]=" << player.Start(source, error) << '\n';
    player.Stop();
  }
  saved.outputDeviceId = "usb";
  for (float gain : {1.f, .8f, .6f, .4f}) {
    if (gain == .4f) counts.busy = false;
    saved.masterVolume = gain;
    auto result = manager.apply(saved);
    std::cout << "gain=" << gain << " rolledBack="
              << (result.status == audio::ApplyStatus::FailedRolledBack)
              << " opens=" << counts.opens << " drains=" << session.drains
              << " output=[" << runtime.runtimeState().request.deviceId << "]\n";
  }
}

void testImportedMobileSettings() {
  Stopwatch clock;
  auto factory = std::make_unique<Factory>();
  factory->mobile = true;
  audio::ApplicationAudio runtime(&clock, std::move(factory));
  Session session;
  audio::AudioDeviceManager manager(runtime, session, {});
  for (bool id : {true, false}) {
    player_settings::AudioSettings saved;
    saved.outputDeviceId = id ? "usb" : "";
    saved.requestedSampleRate = 48000;
    auto controls = BuildAudioControlModel(saved, manager.capabilities(), runtime.runtimeState());
    saved.requestedBufferFrames = 128;
    auto result = manager.apply(saved);
    std::cout << "importId=" << id << " enabled=" << controls.devices.enabled
              << controls.sampleRates.enabled << controls.bufferFrames.enabled
              << " unsupported=" << (result.status == audio::ApplyStatus::Unsupported) << '\n';
  }
  std::cout << "bufferOnly="
            << (manager.apply({.requestedBufferFrames = 128}).status == audio::ApplyStatus::Applied)
            << '\n';
}

void testScratchLookups() {
  std::vector<std::filesystem::path> roots{"chosen", "assets"};
  int probes = 0, plays = 0;
  skin::SkinSystemSoundService service(roots, [&](const auto &) { ++plays; }, {},
    [&](const auto &p) { ++probes; return p == "chosen/scratch.mp3"; });
  for (int i = 0; i < 100; ++i) service.playScratch();
  std::cout << "scratchPlays=" << plays << " probes=" << probes << '\n';
}

int main() {
  testSavedRequests();
  testImportedMobileSettings();
  testScratchLookups();
}
