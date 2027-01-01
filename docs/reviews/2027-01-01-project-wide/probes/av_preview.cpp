// Replace the entry point of audio_wrapper_lifecycle_tests.
#define main original_audio_test_entry
#include "tests/audio_wrapper_lifecycle_tests.cpp"
#undef main

int main() {
  Stopwatch clock;
  auto control = std::make_shared<FactoryControl>();
  audio::ApplicationAudio audio(&clock, std::make_unique<FakeConfigurableFactory>(control));
  auto &system = audio.systemSounds();
  const path_t path = PATH("preview.wav");
  require(system.loadGeneratedSound(path, std::vector<short>(64, 16000), 1, 44100), "PCM fixture");
  MusicSelectPreviewFilePlayer player(&system, {});
  std::atomic_bool cancelled{false};
  audio.setVolumes({.master = 0.0F});
  for (bool explicitlyPassMaster : {false, true}) {
    require(explicitlyPassMaster ? player.play(path, true, cancelled, {}, 0.0F)
                                 : player.play(path, true, cancelled, {}),
            "play file");
    std::array<short, 2> output{};
    control->renderCallback(output.data(), 1, 2, control->renderUserData);
    std::cout << "master=0 explicit=" << explicitlyPassMaster
              << " output=" << output[0] << ',' << output[1] << '\n';
    player.stopCurrent();
  }
}
