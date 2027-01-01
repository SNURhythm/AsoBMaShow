#include "audio/ApplicationAudio.h"
#include "audio/Jukebox.h"
#include "rendering/ShaderManager.h"
#include "rendering/UniformCache.h"
#include <iostream>
#include <algorithm>
#include <array>
#include <chrono>

struct Device : audio::IBackend {
  int &live;
  bool active = false;
  audio::StreamRequest request;
  Device(int &count, audio::StreamRequest r) : live(count), request(r) { ++live; }
  ~Device() override { --live; }
  bool start(std::string &) override { active = true; return true; }
  bool stop(std::string &) override { active = false; return true; }
  bool isStarted() const override { return active; }
  audio::RuntimeState runtimeState() const override {
    return {.request = request, .effectiveSampleRate = 44100};
  }
};

struct Factory : audio::IBackendFactory {
  int opens = 0, live = 0;
  audio::Capabilities capabilities() const override {
    return {.canSelectOutputDevice = true,
            .outputDevices = {{.id = "A", .isDefault = true}, {.id = "B"}}};
  }
  std::unique_ptr<audio::IBackend> open(const audio::StreamRequest &r,
      audio::RenderCallback, void *, std::string &error) override {
    ++opens;
    if (opens == 2 || opens == 3) { error = "offline"; return {}; }
    return std::make_unique<Device>(live, r);
  }
};

void tryRecovery() {
  Stopwatch clock;
  auto factory = std::make_unique<Factory>();
  auto &counts = *factory;
  audio::ApplicationAudio app(&clock, std::move(factory));
  Jukebox playback(&clock, app.gameplay());
  audio::AudioDeviceManager manager(app, playback, {});
  player_settings::AudioSettings next;
  next.outputDeviceId = "B";
  const auto failed = manager.apply(next);
  std::cout << "failedStopped=" << (failed.status == audio::ApplyStatus::FailedStopped)
            << " opens=" << counts.opens << " live=" << counts.live << '\n';
  const auto retry = manager.apply({});
  const auto play = app.gameplay().startDevice();
  std::cout << "sameApplied=" << (retry.status == audio::ApplyStatus::Applied)
            << " gameplayStart=" << play.success << " opens=" << counts.opens
            << " live=" << counts.live << '\n';
  const auto other = manager.apply(next);
  std::cout << "otherApplied=" << (other.status == audio::ApplyStatus::Applied)
            << " opens=" << counts.opens << " live=" << counts.live << '\n';
}

void clubRetry() {
  Stopwatch clock;
  audio::ApplicationAudio app(&clock, std::make_unique<Factory>());
  Jukebox playback(&clock, app.gameplay());
  bms_parser::Chart chart;
  chart.Meta.Bpm = 120;
  chart.Measures.push_back(new bms_parser::Measure());
  std::atomic_bool cancelled = false;
  const auto schedule = [&](bool club) {
    playback.schedule(chart, true, cancelled, std::nullopt, nullptr, club);
  };
  schedule(true);
  const auto kick = app.gameplay().decodedSoundSnapshot(PATH("@club_kick"));
  const auto clap = app.gameplay().decodedSoundSnapshot(PATH("@club_clap"));
  if (!kick || !clap) throw std::runtime_error("club preparation failed");
  std::array<double, 41> on{}, off{};
  for (std::size_t i = 0; i < on.size(); ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    schedule(false);
    const auto t1 = std::chrono::steady_clock::now();
    schedule(true);
    const auto t2 = std::chrono::steady_clock::now();
    off[i] = std::chrono::duration<double, std::micro>(t1 - t0).count();
    on[i] = std::chrono::duration<double, std::micro>(t2 - t1).count();
  }
  std::ranges::sort(on);
  std::ranges::sort(off);
  const auto same = [&](const auto &key, const auto &owner) {
    return app.gameplay().decodedSoundSnapshot(key)->pcm.storage() == owner->pcm.storage();
  };
  std::cout << "club_us=" << on[20] << " noClub_us=" << off[20]
            << " kickSame=" << same(PATH("@club_kick"), kick)
            << " clapSame=" << same(PATH("@club_clap"), clap) << '\n';
}

int main() {
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = init.resolution.height = 64;
  if (!bgfx::init(init)) return 1;
  tryRecovery();
  clubRetry();
  rendering::ShaderManager::getInstance().release();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
}
