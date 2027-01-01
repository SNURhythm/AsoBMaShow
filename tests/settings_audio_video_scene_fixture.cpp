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
  bool rollbackPending = false;
  bool unsaved = false;
  bool hasPendingSave() const { return unsaved; }
  bool hasDisplayPreview() const { return rollbackPending; }
  audio::ApplyResult streamResult;
  audio::ApplyResult applyStreamIntent(const player_settings::AudioSettings &) { return streamResult; }
  bool playTestSound() { return played; }
  std::optional<audio::Volumes> applied;
  audio::ApplyResult applyVolumes(float master, float bgm, float keysound, float menu, float gameplay) {
    applied = audio::Volumes{master, bgm, keysound, menu, gameplay};
    return {.status = audio::ApplyStatus::Applied};
  }
};
enum Display { YGDisplayNone, YGDisplayFlex };
struct Button {
  bool visible = false;
  Display layout = YGDisplayNone;
  void setVisible(bool next) { visible = next; }
  void setDisplay(Display next) { layout = next; }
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
  player_settings::VideoSettings displayDraft;
  player_settings::VideoSettings visibleDisplay;
  void resetDisplayDraft() { displayDraft = context.settings.audioVideo.video; }
  void refreshAudioVideoControls() { visibleDisplay = displayDraft; }
  // STATUS_FIELDS
  StatusView audio, display, preview;
  StatusView *audioStatusText = &audio;
  StatusView *displayStatusText = &display;
  StatusView *displayPreviewStatusText = &preview;
  SDL_Color audioStatusColor{}, displayStatusColor{};
  TestSoundSession session;
  TestSoundSession *audioVideoSession = &session;
  Button button, retry;
  Button *audioVideoSaveRetry = &retry;
  void bindTestSound() {
    auto *testSoundButton = &button;
    // TEST_SOUND_CALLBACK
  }
};
// STATUS_METHODS

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}

void testSaveFailureKeepsRetryVisible() {
  SettingsScene scene;
  const auto failed = i18n::message("settings.audio_video.applied_unsaved.message");
  scene.session.unsaved = true;
  scene.session.streamResult = {.status = audio::ApplyStatus::Applied, .message = failed};
  scene.applyAudioStreamDraft();
  scene.settleDisplayPreview({.status = display::ApplyStatus::Applied, .message = failed});
  scene.syncAudioVideoSaveRetry();
  require(scene.audioStatusMessage == failed && scene.displayStatusMessage == failed &&
              scene.retry.visible && scene.retry.layout == YGDisplayFlex,
          "the audio and display tabs retain save failure and an actionable retry");
  scene.session.unsaved = false;
  scene.syncAudioVideoSaveRetry();
  const auto saved = i18n::message("settings.audio_video.saved.message");
  require(scene.audioStatusMessage == saved && scene.displayStatusMessage == saved &&
              !scene.retry.visible && scene.retry.layout == YGDisplayNone,
          "a successful retry clears both warnings and removes the button from layout");
}

void testDisplayRecoveryRefreshesWithoutResize() {
  SettingsScene scene;
  const auto saved = scene.context.settings.audioVideo.video;
  auto candidate = saved;
  candidate.msaaSamples = 4;
  candidate.vsync = !saved.vsync;
  scene.displayDraft = candidate;
  scene.refreshAudioVideoControls();
  scene.session.rollbackPending = true;
  scene.settleDisplayPreview({.status = display::ApplyStatus::RollbackPending,
                              .effective = candidate, .message = "retrying"});
  require(scene.visibleDisplay == candidate && scene.preview.text.resolve() == "retrying",
          "an unfinished rollback keeps the overlay and the working selections");
  scene.session.rollbackPending = false;
  scene.settleDisplayPreview({.status = display::ApplyStatus::Applied,
                              .effective = saved, .message = "restored"});
  require(scene.displayDraft == saved && scene.visibleDisplay == saved &&
              scene.display.text.resolve() == "restored",
          "restoration refreshes both unchanged-size controls and the next apply draft");
  scene.settleDisplayPreview({.status = display::ApplyStatus::FailedUnrecoverable,
                              .effective = candidate, .message = "failed"});
  require(scene.displayDraft == candidate && scene.visibleDisplay == candidate &&
              scene.display.text.resolve() == "failed" && scene.context.settings.audioVideo.video == saved,
          "restore failure shows the authoritative settings and preserves the saved intent");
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
  testSaveFailureKeepsRetryVisible();
  testDisplayRecoveryRefreshesWithoutResize();
  testOnlyAWorkingStreamClearsStartupWarning();
  testVolumeEditsKeepStreamDraft();
  testTestSoundSurvivesLanguageSwitchAndTabRebuild();
  testApplyStatusesAndRawDiagnosticsKeepTheirIdentity();
  i18n::setLanguage(i18n::Language::English);
}
