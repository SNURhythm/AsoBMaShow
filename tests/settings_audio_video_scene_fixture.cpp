// Compiled through settings_audio_video_scene_extract.py with fake views and audio output.
#include "view/AppTheme.h"
#include "audio/AudioDeviceManager.h"
#include "video/DisplaySettingsManager.h"
#include "i18n/Localization.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>

namespace audio {
// READ_VOLUMES
}

namespace {
struct StatusView {
  i18n::Text text;
  void setText(const std::string &value) { text = value; }
  void setLocalizedText(const i18n::Text &value) { text = value; }
  void setColor(SDL_Color) {}
};
struct TestSoundSession {
  bool played = true;
  audio::ApplyResult streamResult;
  audio::ApplyResult applyStreamIntent(const player_settings::AudioSettings &) { return streamResult; }
  bool playTestSound() { return played; }
  std::optional<audio::Volumes> applied;
  audio::ApplyResult applyVolumes(float master, float bgm, float keysound, float menu, float gameplay) {
    applied = audio::Volumes{master, bgm, keysound, menu, gameplay};
    return {.status = audio::ApplyStatus::Applied};
  }
};
struct Button {
  std::function<void()> click;
  void setOnClickListener(std::function<void()> callback) { click = std::move(callback); }
};
class SettingsScene {
public:
  using VolumeMember = float audio::Volumes::*;
  struct {
    struct { player_settings::AudioVideoSettings audioVideo; } settings;
    audio::ApplyResult audioStartupApplyResult;
  } context;
  player_settings::AudioSettings audioDraft;
  void syncVolumeInputText(bool) {}
  void refreshAudioVideoControls() {}
  // STATUS_FIELDS
  StatusView audio, display, preview;
  StatusView *audioStatusText = &audio;
  StatusView *displayStatusText = &display;
  StatusView *displayPreviewStatusText = &preview;
  SDL_Color audioStatusColor{}, displayStatusColor{};
  TestSoundSession session;
  TestSoundSession *audioVideoSession = &session;
  Button button;
  void bindTestSound() {
    auto *testSoundButton = &button;
    // TEST_SOUND_CALLBACK
  }
};
// STATUS_METHODS

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void testOnlyAWorkingStreamClearsStartupWarning() {
  SettingsScene scene;
  auto &startup = scene.context.audioStartupApplyResult;
  startup = {.status = audio::ApplyStatus::Unsupported, .message = "missing output"};
  scene.commitVolumeInput(&audio::Volumes::bgm, 30);
  require(startup.status == audio::ApplyStatus::Unsupported && !startup.message.empty(),
          "a gain edit leaves the startup warning intact");
  scene.session.streamResult.status = audio::ApplyStatus::FailedRolledBack;
  scene.applyAudioStreamDraft();
  require(startup.status == audio::ApplyStatus::Unsupported,
          "rejecting a new draft leaves the current profile's startup result intact");
  scene.session.streamResult.status = audio::ApplyStatus::Applied;
  scene.applyAudioStreamDraft();
  require(startup.status == audio::ApplyStatus::Applied && startup.message.empty(),
          "rebuilding the settings session cannot replay a resolved warning");
}

void testVolumeEditsKeepStreamDraft() {
  SettingsScene scene;
  scene.context.settings.audioVideo.audio.masterVolume = 0.753F;
  scene.audioDraft = {.outputDeviceId = "pending", .requestedSampleRate = 48000,
                      .requestedBufferFrames = 256};
  scene.commitVolumeInput(&audio::Volumes::bgm, 60);
  require(scene.session.applied && scene.session.applied->bgm == 0.6F &&
              scene.session.applied->master == 0.753F,
          "a volume edit changes only the requested bus");
  require(scene.audioDraft.outputDeviceId == "pending" &&
              scene.audioDraft.requestedSampleRate == 48000 &&
              scene.audioDraft.requestedBufferFrames == 256,
          "volume changes preserve pending stream choices until Apply");
  scene.session.applied.reset();
  scene.commitVolumeInput(&audio::Volumes::master, 75);
  require(!scene.session.applied, "leaving the displayed percentage unchanged retains precise volume");
}

void testTestSoundSurvivesLanguageSwitchAndTabRebuild() {
  for (bool played : {true, false}) {
    i18n::setLanguage(i18n::Language::English);
    SettingsScene scene;
    scene.session.played = played;
    scene.bindTestSound();
    scene.button.click();
    const char *key = played ? "settings.audio.sound_played.message"
                             : "settings.audio.could_not_play_sound.message";
    require(scene.audio.text.resolve() == i18n::tr(key), "initial Test Sound status");
    for (auto language : {i18n::Language::Korean, i18n::Language::Japanese}) {
      i18n::setLanguage(language);
      require(scene.audio.text.resolve() == i18n::tr(key),
              "visible Test Sound status must follow language changes");
      StatusView rebuilt;
      rebuilt.setLocalizedText(scene.audioStatusMessage);
      require(rebuilt.text.resolve() == i18n::tr(key),
              "returning to Audio must rebuild status in current language");
    }
  }
}

void testApplyStatusesAndRawDiagnosticsKeepTheirIdentity() {
  i18n::setLanguage(i18n::Language::English);
  SettingsScene scene;
  audio::ApplyResult audioResult;
  audioResult.status = audio::ApplyStatus::Unsupported;
  display::ApplyResult displayResult;
  displayResult.status = display::ApplyStatus::PreviewPending;
  scene.setAudioStatus(audioApplyMessage(audioResult), {});
  scene.setDisplayStatus(displayApplyMessage(displayResult), {});
  i18n::setLanguage(i18n::Language::Japanese);
  require(scene.audio.text.resolve() == i18n::tr("settings.audio_video.audio_option_unavailable.message"),
          "audio apply fallback retains language identity");
  require(scene.display.text.resolve() == i18n::tr("settings.audio_video.confirm_within_15_seconds.message"),
          "display status retains language identity");
  require(scene.preview.text.resolve() == scene.display.text.resolve(),
          "preview and display show the same translated status");
  const std::string diagnostic = "Settings: ネイティブ 장치 /tmp/device";
  audioResult.message = diagnostic;
  displayResult.message = diagnostic;
  scene.setAudioStatus(audioApplyMessage(audioResult), {});
  scene.setDisplayStatus(displayApplyMessage(displayResult), {});
  audioResult.message = {};
  displayResult.message = {};
  i18n::setLanguage(i18n::Language::Korean);
  require(scene.audio.text.resolve() == diagnostic && scene.preview.text.resolve() == diagnostic,
          "provider diagnostics remain owned verbatim text");
}
} // namespace
int main() {
  testOnlyAWorkingStreamClearsStartupWarning();
  testVolumeEditsKeepStreamDraft();
  testTestSoundSurvivesLanguageSwitchAndTabRebuild();
  testApplyStatusesAndRawDiagnosticsKeepTheirIdentity();
  i18n::setLanguage(i18n::Language::English);
}
