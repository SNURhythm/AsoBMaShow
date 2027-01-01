#pragma once

#include "../AppSettings.h"
#include "../i18n/Localization.h"
#include "../audio/AudioDeviceManager.h"
#include "../path.h"
#include "../video/DisplaySettingsManager.h"

#include <chrono>
#include <functional>
#include <optional>
#include <string>
#include <vector>

struct ChoiceOption {
  std::string persistedValue;
  i18n::Text label;
  bool available = true;
  bool operator==(const ChoiceOption &) const = default;
};

struct ChoiceControlModel {
  std::string selectedValue;
  std::vector<ChoiceOption> options;
  bool enabled = true;
  i18n::Text explanation;
  bool operator==(const ChoiceControlModel &) const = default;
};

struct VolumeControlModel {
  float value = 1.0F;
  bool enabled = true;
  i18n::Text explanation;
  bool operator==(const VolumeControlModel &) const = default;
};

struct AudioControlModel {
  ChoiceControlModel devices;
  ChoiceControlModel sampleRates;
  ChoiceControlModel bufferFrames;
  VolumeControlModel masterVolume;
  VolumeControlModel bgmVolume;
  VolumeControlModel keysoundVolume;
  VolumeControlModel menuSfxVolume;
  VolumeControlModel gameplaySfxVolume;
  std::string effectiveDeviceLabel;
  std::uint32_t effectiveSampleRate = 0;
  std::uint32_t effectiveBufferFrames = 0;
  double effectiveCallbackPeriodMs = 0.0;
  // Zero means the backend did not report a usable output-latency estimate.
  double effectiveLatencyMs = 0.0;
  bool operator==(const AudioControlModel &) const = default;
};

struct DisplayControlModel {
  ChoiceControlModel modes;
  ChoiceControlModel displays;
  ChoiceControlModel resolutions;
  ChoiceControlModel vsync;
  ChoiceControlModel frameCaps;
  ChoiceControlModel antiAliasing;
  bool operator==(const DisplayControlModel &) const = default;
};

void SelectAudioDeviceDraft(player_settings::AudioSettings &draft,
                            const std::string &id, const audio::Capabilities &capabilities);
void SelectDisplayDraft(player_settings::VideoSettings &draft,
                        int index, const display::Capabilities &capabilities);

AudioControlModel
BuildAudioControlModel(const player_settings::AudioSettings &intent,
                       const audio::Capabilities &capabilities,
                       const audio::RuntimeState &effective);

DisplayControlModel
BuildDisplayControlModel(const player_settings::VideoSettings &intent,
                         const display::Capabilities &capabilities);

struct SettingsTestSoundCallbacks {
  std::function<bool(const path_t &, std::vector<short>, int channels,
                     int sampleRate)> loadGeneratedSound;
  std::function<bool(const path_t &)> playSound;
};

bool PlaySettingsTestSound(const SettingsTestSoundCallbacks &callbacks);

class SettingsAudioVideoSession {
public:
  struct Callbacks {
    std::function<bool()> persist;
    std::function<std::string()> activeProfileId;
    std::function<bool()> playTestSound;
  };

  SettingsAudioVideoSession(AppSettings &settings,
                            audio::AudioDeviceManager &audioManager,
                            display::DisplaySettingsManager &displayManager,
                            Callbacks callbacks);

  audio::ApplyResult applyVolumes(float master, float bgm, float keysound,
                                  float menuSfx, float gameplaySfx);
  audio::ApplyResult applyMonoAudio(bool enabled);
  audio::ApplyResult
  applyStreamIntent(const player_settings::AudioSettings &candidate);
  bool playTestSound();
  [[nodiscard]] bool hasPendingSave() const;
  bool retrySave();
  void clearPendingSave() { failedSaveProfile_.reset(); }

  display::ApplyResult
  beginDisplayPreview(const player_settings::VideoSettings &candidate,
                      std::chrono::steady_clock::time_point now);
  display::ApplyResult keepDisplayPreview(
      std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now());
  display::ApplyResult revertDisplayPreview();
  display::ApplyResult leaveDisplayTab();
  display::ApplyResult cleanup();
  std::optional<display::ApplyResult>
  tick(std::chrono::steady_clock::time_point now);
  std::optional<display::ApplyResult> onFocusLost();
  bool reconcileDisplayPreview();

  [[nodiscard]] bool hasDisplayPreview() const;
  [[nodiscard]] int displayPreviewSecondsRemaining(
      std::chrono::steady_clock::time_point now) const;
  [[nodiscard]] const std::optional<player_settings::VideoSettings> &
  displayPreviewCandidate() const;

private:
  std::string activeProfileId() const;
  bool persist(i18n::Text &message);
  void noteDisplayRollbackRecovery(const display::ApplyResult &result);
  std::optional<display::ApplyResult> externalRollback();
  void finishDisplayPreviewIfResolved();

  AppSettings &settings_;
  audio::AudioDeviceManager &audioManager_;
  display::DisplaySettingsManager &displayManager_;
  Callbacks callbacks_;
  std::optional<std::string> failedSaveProfile_;
  std::optional<player_settings::VideoSettings> displayPreviewCandidate_;
  std::chrono::steady_clock::time_point displayPreviewDeadline_{};
  bool displayPreviewBlocking_ = false;
};
