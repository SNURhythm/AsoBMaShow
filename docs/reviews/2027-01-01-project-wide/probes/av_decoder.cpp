// Temporary directory, fake PCM output, no network or device.
#include "audio/MusicSelectPreviewFilePlayer.h"
#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sndfile.h>

struct Output final : audio::IBackend {
  bool active = false;
  bool start(std::string &) override { return active = true; }
  bool stop(std::string &) override { active = false; return true; }
  bool isStarted() const override { return active; }
  audio::RuntimeState runtimeState() const override {
    return {.effectiveSampleRate = 44100, .effectiveBufferFrames = 64};
  }
};

struct Factory final : audio::IBackendFactory {
  audio::RenderCallback render = nullptr;
  void *target = nullptr;
  audio::Capabilities capabilities() const override { return {}; }
  std::unique_ptr<audio::IBackend> open(const audio::StreamRequest &,
                                        audio::RenderCallback callback, void *context,
                                        std::string &) override {
    render = callback;
    target = context;
    return std::make_unique<Output>();
  }
};

int main() {
  namespace fs = std::filesystem;
  const auto dir = fs::current_path();
  if (!fs::is_empty(dir)) return 1;
  auto device = std::make_unique<Factory>();
  auto *mock = device.get();
  Stopwatch clock;
  AudioWrapper wrapper(&clock, std::move(device));
  if (!mock->render) return 2;
  MusicSelectPreviewFilePlayer player(&wrapper, {});
  std::atomic_bool cancelled{false};
  for (int count : {0, 64}) {
    const auto path = dir / (std::to_string(count) + ".wav");
    SF_INFO info{};
    info.samplerate = 44100;
    info.channels = 1;
    info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
    auto *file = sf_open(path.c_str(), SFM_WRITE, &info);
    if (!file) return 3;
    std::array<short, 64> pcm;
    pcm.fill(16000);
    if (count && sf_writef_short(file, pcm.data(), count) != count) return 4;
    if (sf_close(file)) return 5;
    const auto started = player.play(path, true, cancelled);
    std::array<short, 128> out{};
    mock->render(out.data(), 64, 2, mock->target);
    std::cout << "frames=" << count << " accepted=" << started << " first=" << out[0] << '\n';
    player.stopCurrent();
  }
  const auto invalid = dir / "unreadable.wav";
  std::ofstream(invalid) << "This is not a WAV";
  int failures = 0;
  SDL_SetLogOutputFunction([](void *ctx, int, SDL_LogPriority, const char *message) {
    if (std::string_view(message).find("Failed to open audio file") != std::string_view::npos)
      ++*static_cast<int *>(ctx);
  }, &failures);
  const auto started = player.play(invalid, true, cancelled);
  SDL_SetLogOutputFunction(SDL_GetDefaultLogOutputFunction(), nullptr);
  std::cout << "invalid accepted=" << started << " openFailures=" << failures << '\n';
}
