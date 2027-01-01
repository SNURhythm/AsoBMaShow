#include "../i18n/Localization.h"
#include "SettingsAudioVideoModel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <set>
#include <utility>

namespace {
using player_settings::DisplayMode;

template <typename Range, typename Predicate>
bool anyOf(const Range &range, Predicate predicate) {
  return std::ranges::any_of(range, std::move(predicate));
}

void addChoiceIfMissing(ChoiceControlModel &control, ChoiceOption option,
                        bool atFront = false) {
  const bool exists = anyOf(control.options, [&](const ChoiceOption &current) {
    return current.persistedValue == option.persistedValue;
  });
  if (exists) {
    return;
  }
  if (atFront) {
    control.options.insert(control.options.begin(), std::move(option));
  } else {
    control.options.push_back(std::move(option));
  }
}

const audio::DeviceInfo *
findAudioDevice(const audio::Capabilities &capabilities,
                const std::string &deviceId) {
  if (!deviceId.empty()) {
    const auto found = std::ranges::find_if(
        capabilities.outputDevices,
        [&](const audio::DeviceInfo &device) { return device.id == deviceId; });
    return found == capabilities.outputDevices.end() ? nullptr : &*found;
  }
  const auto defaultDevice = std::ranges::find_if(
      capabilities.outputDevices,
      [](const audio::DeviceInfo &device) { return device.isDefault; });
  if (defaultDevice != capabilities.outputDevices.end()) {
    return &*defaultDevice;
  }
  return capabilities.outputDevices.empty() ? nullptr
                                            : &capabilities.outputDevices[0];
}

std::string deviceLabel(const audio::Capabilities &capabilities,
                        const std::string &deviceId) {
  if (deviceId.empty()) {
    return i18n::tr("settings.audio_video.system_default.label");
  }
  if (const auto *device = findAudioDevice(capabilities, deviceId)) {
    return device->name.empty() ? device->id : device->name;
  }
  return deviceId + i18n::tr("settings.audio_video.unavailable.suffix");
}

ChoiceControlModel
buildUnsignedChoices(std::uint32_t selected,
                     const std::vector<std::uint32_t> &available, bool enabled,
                     i18n::Text explanation, const i18n::Text &automaticLabel,
                     const char *valueMessageKey) {
  ChoiceControlModel control{.selectedValue = std::to_string(selected),
                             .enabled = enabled,
                             .explanation = std::move(explanation)};
  const bool selectedAvailable =
      selected == 0 ||
      std::ranges::find(available, selected) != available.end();
  if (!selectedAvailable) {
    addChoiceIfMissing(
        control,
        {.persistedValue = std::to_string(selected),
         .label = i18n::message("settings.audio_video.option.unavailable",
                                {{"value", i18n::message(valueMessageKey,
                                    {{"value", std::to_string(selected)}})}}),
         .available = false},
        true);
  }
  addChoiceIfMissing(control, {.persistedValue = "0", .label = automaticLabel});
  for (const auto value : available) {
    addChoiceIfMissing(control, {.persistedValue = std::to_string(value),
                                 .label = i18n::message(valueMessageKey,
                                     {{"value", std::to_string(value)}})});
  }
  return control;
}

const display::DisplayInfo *
findDisplay(const display::Capabilities &capabilities, int index) {
  const auto found = std::ranges::find_if(
      capabilities.displays, [index](const display::DisplayInfo &display) {
        return display.index == index;
      });
  return found == capabilities.displays.end() ? nullptr : &*found;
}

std::string modeValue(DisplayMode mode) {
  switch (mode) {
  case DisplayMode::Windowed:
    return "windowed";
  case DisplayMode::BorderlessFullscreen:
    return "borderless";
  case DisplayMode::ExclusiveFullscreen:
    return "exclusive";
  }
  return "windowed";
}

std::string resolutionValue(int width, int height) {
  return std::to_string(width) + "x" + std::to_string(height);
}

float sanitizeVolume(float value) {
  if (!std::isfinite(value)) {
    return 1.0F;
  }
  return std::clamp(value, 0.0F, 1.0F);
}
} // namespace

void SelectAudioDeviceDraft(player_settings::AudioSettings &draft,
                            const std::string &id, const audio::Capabilities &capabilities) {
  if (!capabilities.canSelectOutputDevice || draft.outputDeviceId == id) return;
  const auto *device = findAudioDevice(capabilities, id);
  if (!device) return;
  draft.outputDeviceId = id;
  if (capabilities.canSelectSampleRate &&
      std::ranges::find(device->sampleRates, draft.requestedSampleRate) == device->sampleRates.end())
    draft.requestedSampleRate = 0;
  if (capabilities.canSelectBufferFrames &&
      std::ranges::find(device->bufferFrames, draft.requestedBufferFrames) == device->bufferFrames.end())
    draft.requestedBufferFrames = 0;
}

void SelectDisplayDraft(player_settings::VideoSettings &draft,
                        int index, const display::Capabilities &capabilities) {
  if (!capabilities.canSelectDisplay || draft.displayIndex == index) return;
  const auto *target = findDisplay(capabilities, index);
  if (!target) return;
  draft.displayIndex = index;
  if (!capabilities.canSelectResolution || target->resolutions.empty()) return;
  if (std::ranges::none_of(target->resolutions, [&](const display::Resolution &mode) {
        return mode.width == draft.width && mode.height == draft.height;
      })) {
    draft.width = target->resolutions.front().width;
    draft.height = target->resolutions.front().height;
  }
}

AudioControlModel
BuildAudioControlModel(const player_settings::AudioSettings &intent,
                       const audio::Capabilities &capabilities,
                       const audio::RuntimeState &effective) {
  AudioControlModel model;
  model.devices.selectedValue = intent.outputDeviceId;
  const bool persistedDeviceAvailable =
      intent.outputDeviceId.empty() ||
      findAudioDevice(capabilities, intent.outputDeviceId) != nullptr;
  if (!persistedDeviceAvailable) {
    addChoiceIfMissing(model.devices,
                       {.persistedValue = intent.outputDeviceId,
                        .label = i18n::message("settings.audio_video.option.unavailable",
                                               {{"value", intent.outputDeviceId}}),
                        .available = false},
                       true);
  }
  addChoiceIfMissing(model.devices,
                     {.persistedValue = "", .label = i18n::message("settings.audio_video.system_default.label")});
  for (const auto &device : capabilities.outputDevices) {
    addChoiceIfMissing(
        model.devices,
        {.persistedValue = device.id,
         .label = device.name.empty() ? device.id : device.name});
  }
  model.devices.enabled =
      capabilities.canSelectOutputDevice && !capabilities.outputDevices.empty();
  if (!capabilities.canSelectOutputDevice) {
    model.devices.explanation = i18n::message("settings.audio_video.managed_by_system.message");
  } else if (capabilities.outputDevices.empty()) {
    model.devices.explanation = i18n::message("settings.audio_video.no_output_available.message");
  }

  const auto *selectedDevice = findAudioDevice(
      capabilities, capabilities.canSelectOutputDevice ? intent.outputDeviceId : std::string{});
  const std::vector<std::uint32_t> noValues;
  const auto &sampleRates =
      selectedDevice == nullptr ? noValues : selectedDevice->sampleRates;
  const auto &bufferFrames =
      selectedDevice == nullptr ? noValues : selectedDevice->bufferFrames;

  i18n::Text sampleRateExplanation;
  bool sampleRateEnabled = capabilities.canSelectSampleRate;
  if (!capabilities.canSelectSampleRate) {
    sampleRateExplanation = i18n::message("settings.audio_video.managed_by_system.message");
  } else if (selectedDevice == nullptr) {
    sampleRateEnabled = false;
    sampleRateExplanation = i18n::message("settings.audio_video.choose_output_first.message");
  }
  model.sampleRates = buildUnsignedChoices(
      intent.requestedSampleRate, sampleRates, sampleRateEnabled,
      std::move(sampleRateExplanation), i18n::message("settings.audio_video.automatic.label"),
      "settings.audio_video.sample_rate.value");

  i18n::Text bufferExplanation;
  bool bufferEnabled = capabilities.canSelectBufferFrames;
  if (!capabilities.canSelectBufferFrames) {
    bufferExplanation = i18n::message("settings.audio_video.managed_by_system.message");
  } else if (selectedDevice == nullptr) {
    bufferEnabled = false;
    bufferExplanation = i18n::message("settings.audio_video.choose_output_first.message");
  }
  model.bufferFrames = buildUnsignedChoices(
      intent.requestedBufferFrames, bufferFrames, bufferEnabled,
      std::move(bufferExplanation), i18n::message("settings.audio_video.automatic.label"),
      "settings.audio_video.buffer_frames.value");

  model.masterVolume.value = intent.masterVolume;
  model.bgmVolume.value = intent.bgmVolume;
  model.keysoundVolume.value = intent.keysoundVolume;
  model.menuSfxVolume.value = intent.menuSfxVolume;
  model.gameplaySfxVolume.value = intent.gameplaySfxVolume;
  model.effectiveDeviceLabel = effective.outputAvailable
      ? deviceLabel(capabilities, effective.activeDeviceId.empty()
            ? effective.request.deviceId : effective.activeDeviceId)
      : i18n::tr("settings.audio_video.no_output_available.message");
  model.effectiveSampleRate = effective.effectiveSampleRate;
  model.effectiveBufferFrames = effective.effectiveBufferFrames;
  const auto callbackSampleRate = effective.effectiveCallbackSampleRate > 0
      ? effective.effectiveCallbackSampleRate : effective.effectiveSampleRate;
  if (callbackSampleRate > 0 && effective.effectiveBufferFrames > 0) {
    model.effectiveCallbackPeriodMs =
        1000.0 * static_cast<double>(effective.effectiveBufferFrames) /
        static_cast<double>(callbackSampleRate);
  }
  if (std::isfinite(effective.effectiveLatencyMs) &&
      effective.effectiveLatencyMs > 0.0) {
    model.effectiveLatencyMs = effective.effectiveLatencyMs;
  }
  return model;
}

DisplayControlModel
BuildDisplayControlModel(const player_settings::VideoSettings &intent,
                         const display::Capabilities &capabilities) {
  DisplayControlModel model;
  model.modes.selectedValue = modeValue(intent.mode);
  model.modes.options = {
      {.persistedValue = "windowed", .label = i18n::message("settings.audio_video.windowed.label")},
      {.persistedValue = "borderless", .label = i18n::message("settings.audio_video.borderless_fullscreen.label")},
      {.persistedValue = "exclusive", .label = i18n::message("settings.audio_video.exclusive_fullscreen.label")},
  };
  model.modes.enabled = capabilities.canChangeMode;
  if (!model.modes.enabled) {
    model.modes.explanation = i18n::message("settings.audio_video.managed_by_system.message");
  }

  model.displays.selectedValue = std::to_string(intent.displayIndex);
  if (findDisplay(capabilities, intent.displayIndex) == nullptr) {
    addChoiceIfMissing(model.displays,
                       {.persistedValue = std::to_string(intent.displayIndex),
                        .label = i18n::message("settings.audio_video.option.unavailable",
                            {{"value", i18n::message("settings.audio_video.display.label",
                                 {{"number", std::to_string(intent.displayIndex)}})}}),
                        .available = false},
                       true);
  }
  for (const auto &display : capabilities.displays) {
    addChoiceIfMissing(
        model.displays,
        {.persistedValue = std::to_string(display.index),
         .label = display.name.empty()
                      ? i18n::message("settings.audio_video.display.label",
                                      {{"number", std::to_string(display.index)}})
                      : display.name});
  }
  model.displays.enabled =
      capabilities.canSelectDisplay && !capabilities.displays.empty();
  if (!capabilities.canSelectDisplay) {
    model.displays.explanation = i18n::message("settings.audio_video.managed_by_system.message");
  } else if (capabilities.displays.empty()) {
    model.displays.explanation = i18n::message("settings.audio_video.no_display_available.message");
  }

  model.resolutions.selectedValue =
      resolutionValue(intent.width, intent.height);
  const auto *selectedDisplay = findDisplay(capabilities, intent.displayIndex);
  bool selectedResolutionAvailable = false;
  std::set<std::pair<int, int>> seenResolutions;
  if (selectedDisplay != nullptr) {
    for (const auto &resolution : selectedDisplay->resolutions) {
      if (!seenResolutions.emplace(resolution.width, resolution.height)
               .second) {
        continue;
      }
      selectedResolutionAvailable =
          selectedResolutionAvailable || (resolution.width == intent.width &&
                                          resolution.height == intent.height);
      const std::string value =
          resolutionValue(resolution.width, resolution.height);
      addChoiceIfMissing(model.resolutions,
                         {.persistedValue = value, .label = value});
    }
  }
  if (!selectedResolutionAvailable) {
    const std::string value = resolutionValue(intent.width, intent.height);
    addChoiceIfMissing(model.resolutions,
                       {.persistedValue = value,
                        .label = i18n::message("settings.audio_video.option.unavailable",
                                               {{"value", value}}),
                        .available = false},
                       true);
  }
  model.resolutions.enabled =
      capabilities.canSelectResolution && selectedDisplay != nullptr;
  if (!capabilities.canSelectResolution) {
    model.resolutions.explanation = i18n::message("settings.audio_video.managed_by_system.message");
  } else if (selectedDisplay == nullptr) {
    model.resolutions.explanation = i18n::message("settings.audio_video.choose_display_first.message");
  }

  model.vsync.selectedValue = intent.vsync ? "on" : "off";
  model.vsync.options = {{.persistedValue = "off", .label = i18n::message("settings.audio_video.off.label")},
                         {.persistedValue = "on", .label = i18n::message("settings.audio_video.on.label")}};
  model.vsync.enabled = capabilities.canChangeVsync;
  if (!model.vsync.enabled) {
    model.vsync.explanation = i18n::message("settings.audio_video.managed_by_system.message");
  }

  model.antiAliasing.selectedValue = std::to_string(intent.msaaSamples);
  model.antiAliasing.options = {
      {.persistedValue = "-1", .label = i18n::message("settings.display.anti_aliasing_default.label")},
      {.persistedValue = "0", .label = i18n::message("settings.audio_video.off.label")}};
  for (const int samples : {2, 4, 8, 16}) {
    model.antiAliasing.options.push_back(
        {.persistedValue = std::to_string(samples),
         .label = std::to_string(samples) + "× MSAA"});
  }
  model.antiAliasing.enabled = capabilities.canChangeAntiAliasing;
  model.antiAliasing.explanation = i18n::message(
      model.antiAliasing.enabled ? "settings.display.anti_aliasing.description"
                                : "settings.audio_video.unavailable_on_platform.message");

  model.frameCaps.selectedValue = std::to_string(intent.frameCap);
  constexpr std::array<std::uint32_t, 12> kCommonFrameCaps = {
      0, 1, 5, 15, 30, 60, 75, 90, 120, 144, 165, 240};
  if (std::ranges::find(kCommonFrameCaps, intent.frameCap) ==
      kCommonFrameCaps.end()) {
    addChoiceIfMissing(model.frameCaps,
                       {.persistedValue = std::to_string(intent.frameCap),
                        .label = std::to_string(intent.frameCap) + " FPS"},
                       true);
  }
  for (const auto cap : kCommonFrameCaps) {
    addChoiceIfMissing(
        model.frameCaps,
        {.persistedValue = std::to_string(cap),
         .label = cap == 0 ? i18n::message("settings.audio_video.uncapped.label") : std::to_string(cap) + " FPS"});
  }
  model.frameCaps.enabled = capabilities.canSetFrameCap;
  if (!model.frameCaps.enabled) {
    model.frameCaps.explanation = i18n::message("settings.audio_video.unavailable_on_platform.message");
  }
  return model;
}

bool PlaySettingsTestSound(const SettingsTestSoundCallbacks &callbacks) {
  if (!callbacks.loadGeneratedSound || !callbacks.playSound) {
    return false;
  }
  // An original C4–E4–G4 sine-wave arpeggio, generated without audio assets.
  constexpr int sampleRate = 48000;
  constexpr int channels = 2;
  constexpr int framesPerNote = 14400; // 300 ms, including a 50 ms gap.
  constexpr int soundingFrames = 12000;
  constexpr int attackFrames = 480;
  constexpr int releaseFrames = 1920;
  constexpr std::array frequencies{261.625565, 329.627557, 391.995436};
  std::vector<short> pcm(frequencies.size() * framesPerNote * channels, 0);
  for (std::size_t note = 0; note < frequencies.size(); ++note) {
    for (int frame = 0; frame < soundingFrames; ++frame) {
      const double envelope = std::min(
          {1.0, static_cast<double>(frame) / attackFrames,
           static_cast<double>(soundingFrames - 1 - frame) / releaseFrames});
      const double phase = 2.0 * std::numbers::pi * frequencies[note] *
                           static_cast<double>(frame) / sampleRate;
      const auto sample = static_cast<short>(
          std::sin(phase) * envelope * 0.25 * std::numeric_limits<short>::max());
      const auto offset = (note * framesPerNote + frame) * channels;
      pcm[offset] = sample;
      pcm[offset + 1] = sample;
    }
  }
  static const path_t key = PATH("@settings_test_c_major");
  if (!callbacks.loadGeneratedSound(key, std::move(pcm), channels, sampleRate)) {
    return false;
  }
  return callbacks.playSound(key);
}

SettingsAudioVideoSession::SettingsAudioVideoSession(
    AppSettings &settings, audio::AudioDeviceManager &audioManager,
    display::DisplaySettingsManager &displayManager, Callbacks callbacks)
    : settings_(settings), audioManager_(audioManager),
      displayManager_(displayManager), callbacks_(std::move(callbacks)) {}

audio::ApplyResult SettingsAudioVideoSession::applyVolumes(float master,
                                                           float bgm,
                                                           float keysound,
                                                           float menuSfx,
                                                           float gameplaySfx) {
  auto candidate = audioManager_.lastWorkingSettings();
  candidate.masterVolume = sanitizeVolume(master);
  candidate.bgmVolume = sanitizeVolume(bgm);
  candidate.keysoundVolume = sanitizeVolume(keysound);
  candidate.menuSfxVolume = sanitizeVolume(menuSfx);
  candidate.gameplaySfxVolume = sanitizeVolume(gameplaySfx);
  audio::ApplyResult result = audioManager_.applyMixer(candidate);

  auto &persisted = settings_.audioVideo.audio;
  persisted.masterVolume = candidate.masterVolume;
  persisted.bgmVolume = candidate.bgmVolume;
  persisted.keysoundVolume = candidate.keysoundVolume;
  persisted.menuSfxVolume = candidate.menuSfxVolume;
  persisted.gameplaySfxVolume = candidate.gameplaySfxVolume;
  persist(result.message);
  return result;
}

audio::ApplyResult SettingsAudioVideoSession::applyMonoAudio(bool enabled) {
  auto candidate = audioManager_.lastWorkingSettings();
  candidate.monoAudio = enabled;
  auto result = audioManager_.applyMixer(candidate);
  settings_.audioVideo.audio.monoAudio = enabled;
  persist(result.message);
  return result;
}

audio::ApplyResult SettingsAudioVideoSession::applyStreamIntent(
    const player_settings::AudioSettings &candidateIntent) {
  auto candidate = settings_.audioVideo.audio;
  const auto capabilities = audioManager_.capabilities();
  if (capabilities.canSelectOutputDevice) candidate.outputDeviceId = candidateIntent.outputDeviceId;
  if (capabilities.canSelectSampleRate) candidate.requestedSampleRate = candidateIntent.requestedSampleRate;
  if (capabilities.canSelectBufferFrames) candidate.requestedBufferFrames = candidateIntent.requestedBufferFrames;
  audio::ApplyResult result = audioManager_.apply(candidate);
  if (result.status != audio::ApplyStatus::Applied) {
    return result;
  }

  auto &persisted = settings_.audioVideo.audio;
  // A legacy host/name ordinal cannot prove which identically named
  // hardware was attached. Keep it for reference on explicit confirmation.
  if (persisted.outputDeviceId.starts_with("portaudio:") &&
      candidate.outputDeviceId != persisted.outputDeviceId)
    persisted.legacyOutputDeviceId = persisted.outputDeviceId;
  persisted.outputDeviceId = candidate.outputDeviceId;
  persisted.requestedSampleRate = candidate.requestedSampleRate;
  persisted.requestedBufferFrames = candidate.requestedBufferFrames;
  persist(result.message);
  return result;
}

bool SettingsAudioVideoSession::playTestSound() {
  return callbacks_.playTestSound && callbacks_.playTestSound();
}

display::ApplyResult SettingsAudioVideoSession::beginDisplayPreview(
    const player_settings::VideoSettings &candidate,
    std::chrono::steady_clock::time_point now) {
  const auto capabilities = displayManager_.capabilities();
  const auto working = displayManager_.captureEffectiveSettings();
  auto runtimeCandidate = candidate;
  auto persistedCandidate = settings_.audioVideo.video;
  if (capabilities.canChangeMode) {
    persistedCandidate.mode = candidate.mode;
  } else {
    runtimeCandidate.mode = working.mode;
  }
  if (capabilities.canSelectDisplay) {
    persistedCandidate.displayIndex = candidate.displayIndex;
  } else {
    runtimeCandidate.displayIndex = working.displayIndex;
  }
  if (capabilities.canSelectResolution) {
    persistedCandidate.width = candidate.width;
    persistedCandidate.height = candidate.height;
  } else {
    runtimeCandidate.width = working.width;
    runtimeCandidate.height = working.height;
  }
  if (capabilities.canChangeVsync) {
    persistedCandidate.vsync = candidate.vsync;
  } else {
    runtimeCandidate.vsync = working.vsync;
  }
  if (capabilities.canChangeAntiAliasing) {
    persistedCandidate.msaaSamples = candidate.msaaSamples;
  } else {
    runtimeCandidate.msaaSamples = working.msaaSamples;
  }
  if (capabilities.canSetFrameCap) {
    persistedCandidate.frameCap = candidate.frameCap;
  } else {
    runtimeCandidate.frameCap = working.frameCap;
  }
  if (capabilities.canSelectResolution &&
      runtimeCandidate.mode == DisplayMode::BorderlessFullscreen) {
    if (const auto *selectedDisplay =
            findDisplay(capabilities, runtimeCandidate.displayIndex);
        selectedDisplay != nullptr && !selectedDisplay->resolutions.empty()) {
      const bool listed = std::ranges::any_of(
          selectedDisplay->resolutions,
          [&](const display::Resolution &resolution) {
            return resolution.width == runtimeCandidate.width &&
                   resolution.height == runtimeCandidate.height;
          });
      if (!listed) {
        runtimeCandidate.width = selectedDisplay->resolutions.front().width;
        runtimeCandidate.height = selectedDisplay->resolutions.front().height;
      }
    }
  }

  display::ApplyResult result =
      displayManager_.beginPreview(runtimeCandidate, now);
  if (result.status == display::ApplyStatus::PreviewPending) {
    displayPreviewCandidate_ = persistedCandidate;
    displayPreviewDeadline_ =
        now + display::DisplaySettingsManager::kConfirmationTimeout;
    displayPreviewBlocking_ = true;
  } else {
    displayPreviewCandidate_.reset();
    displayPreviewBlocking_ = displayManager_.hasPendingPreview();
    if (result.status == display::ApplyStatus::Applied) {
      settings_.audioVideo.video = persistedCandidate;
      persist(result.message);
    }
  }
  return result;
}

display::ApplyResult SettingsAudioVideoSession::keepDisplayPreview(
    std::chrono::steady_clock::time_point now) {
  auto restored = externalRollback();
  // Applied by cancelPreview means the old settings were restored, never
  // that the candidate can be saved.
  if (restored && restored->status == display::ApplyStatus::Applied) {
    restored->status = display::ApplyStatus::Unsupported;
  }
  auto result = restored ? *restored : displayManager_.confirmPreview(now);
  noteDisplayRollbackRecovery(result);
  if (result.status == display::ApplyStatus::Applied &&
      displayPreviewCandidate_.has_value()) {
    settings_.audioVideo.video = *displayPreviewCandidate_;
    displayPreviewCandidate_.reset();
    persist(result.message);
  }
  finishDisplayPreviewIfResolved();
  return result;
}

display::ApplyResult SettingsAudioVideoSession::revertDisplayPreview() {
  displayPreviewCandidate_.reset();
  const auto restored = externalRollback();
  auto result = restored ? *restored
                         : displayManager_.cancelPreview(display::RollbackReason::Cancelled);
  noteDisplayRollbackRecovery(result);
  finishDisplayPreviewIfResolved();
  return result;
}

display::ApplyResult SettingsAudioVideoSession::leaveDisplayTab() {
  return revertDisplayPreview();
}

display::ApplyResult SettingsAudioVideoSession::cleanup() {
  displayPreviewCandidate_.reset();
  display::ApplyResult result = displayManager_.shutdown();
  noteDisplayRollbackRecovery(result);
  finishDisplayPreviewIfResolved();
  return result;
}

std::optional<display::ApplyResult>
SettingsAudioVideoSession::tick(std::chrono::steady_clock::time_point now) {
  auto result = externalRollback();
  if (!result) result = displayManager_.tick(now);
  if (result.has_value()) {
    noteDisplayRollbackRecovery(*result);
  }
  finishDisplayPreviewIfResolved();
  return result;
}

std::optional<display::ApplyResult> SettingsAudioVideoSession::onFocusLost() {
  auto result = externalRollback();
  if (!result) result = displayManager_.onFocusLost();
  if (result.has_value()) {
    noteDisplayRollbackRecovery(*result);
  }
  finishDisplayPreviewIfResolved();
  return result;
}

bool SettingsAudioVideoSession::reconcileDisplayPreview() {
  const bool hadPreview = displayPreviewBlocking_;
  finishDisplayPreviewIfResolved();
  return hadPreview && !displayPreviewBlocking_;
}

bool SettingsAudioVideoSession::hasDisplayPreview() const {
  return displayPreviewBlocking_;
}

int SettingsAudioVideoSession::displayPreviewSecondsRemaining(
    std::chrono::steady_clock::time_point now) const {
  if (!displayPreviewCandidate_.has_value() || now >= displayPreviewDeadline_) {
    return 0;
  }
  return static_cast<int>(
      std::chrono::ceil<std::chrono::seconds>(displayPreviewDeadline_ - now).count());
}

const std::optional<player_settings::VideoSettings> &
SettingsAudioVideoSession::displayPreviewCandidate() const {
  return displayPreviewCandidate_;
}

std::string SettingsAudioVideoSession::activeProfileId() const {
  return callbacks_.activeProfileId ? callbacks_.activeProfileId() : std::string{};
}

bool SettingsAudioVideoSession::hasPendingSave() const {
  return failedSaveProfile_ && *failedSaveProfile_ == activeProfileId();
}

bool SettingsAudioVideoSession::retrySave() {
  if (!hasPendingSave()) return false;
  i18n::Text message;
  return persist(message);
}

bool SettingsAudioVideoSession::persist(i18n::Text &message) {
  settings_.audioVideo.sanitize();
  const auto profile = activeProfileId();
  if (callbacks_.persist && callbacks_.persist()) {
    clearPendingSave();
    return true;
  }
  // Retain only the identity. A retry saves the active settings, never a
  // stale snapshot that could overwrite subsequent changes in the profile.
  failedSaveProfile_ = profile;
  message = i18n::message("settings.audio_video.applied_unsaved.message");
  return false;
}

void SettingsAudioVideoSession::noteDisplayRollbackRecovery(
    const display::ApplyResult &result) {
  if (result.status != display::ApplyStatus::RollbackPending) {
    return;
  }
  displayPreviewCandidate_.reset();
  displayPreviewBlocking_ = true;
}

std::optional<display::ApplyResult> SettingsAudioVideoSession::externalRollback() {
  return displayPreviewBlocking_ ? displayManager_.takePreviewRollback() : std::nullopt;
}

void SettingsAudioVideoSession::finishDisplayPreviewIfResolved() {
  // A restore initiated here was already delivered by the synchronous call.
  (void)displayManager_.takePreviewRollback();
  if (displayManager_.hasPendingPreview()) {
    displayPreviewBlocking_ = true;
    return;
  }
  displayPreviewCandidate_.reset();
  displayPreviewBlocking_ = false;
}
