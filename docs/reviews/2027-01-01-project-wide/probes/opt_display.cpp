#define main settings_model_original_main
#include "settings_audio_video_model_tests.cpp"
#undef main
#include "AppSettingsStore.h"
#include <fstream>
#include <iostream>

int main() {
  for (bool focus : {false, true}) {
    for (auto status : {display::RestoreStatus::Restored, display::RestoreStatus::Failed}) {
      SessionFixture f;
      const auto t = Clock::now();
      f.session.beginDisplayPreview(riskyDisplayCandidate(), t);
      f.displayBackend.restoreStatuses.push_back(status);
      const auto end = t + std::chrono::seconds(16);
      const auto first = focus ? f.displayManager.onFocusLost() : f.displayManager.tick(end);
      const auto second = focus ? f.session.onFocusLost() : f.session.tick(end);
      std::cout << "focus=" << focus
                << " failed=" << (first && first->status == display::ApplyStatus::FailedUnrecoverable)
                << " sceneResult=" << second.has_value()
                << " pending=" << f.session.hasDisplayPreview()
                << " restored=" << (f.displayBackend.state.settings == f.settings.audioVideo.video)
                << " saves=" << f.saves << '\n';
    }
  }
  {
    SessionFixture f;
    const auto now = Clock::now();
    f.session.beginDisplayPreview(riskyDisplayCandidate(), now - std::chrono::seconds(16));
    const auto left = f.session.displayPreviewSecondsRemaining(now);
    const auto kept = f.session.keepDisplayPreview();
    std::cout << "seconds=" << left << " kept=" << (kept.status == display::ApplyStatus::Applied)
              << " saves=" << f.saves << '\n';
  }
  {
    SessionFixture f;
    std::ofstream("file") << "x";
    std::string error;
    int failures = 0;
    SettingsAudioVideoSession session(f.settings, f.audioManager, f.displayManager,
        {.persist = [&] {
          if (!AppSettingsStore::Save("file/opt.json", f.settings, error)) ++failures;
        }});
    auto candidate = f.settings.audioVideo.audio;
    candidate.outputDeviceId = "usb:studio-dac";
    candidate.requestedSampleRate = 96000;
    candidate.requestedBufferFrames = 64;
    auto audioResult = session.applyStreamIntent(candidate);
    session.beginDisplayPreview(riskyDisplayCandidate(), Clock::now());
    auto displayResult = session.keepDisplayPreview();
    std::cout << "saveFailures=" << failures
              << " audioApplied=" << (audioResult.status == audio::ApplyStatus::Applied)
              << " displayApplied=" << (displayResult.status == display::ApplyStatus::Applied)
              << " audioMessage=" << audioResult.message.resolve()
              << " displayMessage=" << displayResult.message.resolve() << '\n';
  }
}
