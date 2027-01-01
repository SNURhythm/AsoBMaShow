#include "scene/SettingsAudioVideoModel.h"
#include "i18n/Localization.h"

#include <array>
#include <chrono>
#include <cmath>
#include <deque>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

bool nearlyEqual(double left, double right, double epsilon = 0.0001) {
  return std::abs(left - right) <= epsilon;
}

const ChoiceOption *findOption(const ChoiceControlModel &control,
                               const std::string &value) {
  for (const auto &option : control.options) {
    if (option.persistedValue == value) {
      return &option;
    }
  }
  return nullptr;
}

audio::Capabilities desktopAudioCapabilities() {
  return {
      .canSelectOutputDevice = true,
      .canSelectSampleRate = true,
      .canSelectBufferFrames = true,
      .outputDevices = {{.id = "builtin:output",
                         .name = "Built-in Output",
                         .isDefault = true,
                         .sampleRates = {44100, 48000},
                         .bufferFrames = {0, 128, 256}},
                        {.id = "usb:studio-dac",
                         .name = "Studio DAC",
                         .sampleRates = {48000, 96000},
                         .bufferFrames = {0, 64, 128}}},
  };
}

audio::Capabilities fixedAudioCapabilities() {
  return {
      .canSelectOutputDevice = false,
      .canSelectSampleRate = false,
      .canSelectBufferFrames = false,
      .outputDevices = {{.id = "system:default",
                         .name = "System Output",
                         .isDefault = true,
                         .sampleRates = {48000},
                         .bufferFrames = {256}}},
  };
}

display::Capabilities desktopDisplayCapabilities() {
  return {
      .canChangeMode = true,
      .canSelectDisplay = true,
      .canSelectResolution = true,
      .canChangeVsync = true,
      .canSetFrameCap = true,
      .canChangeAntiAliasing = true,
      .displays = {{.index = 0,
                    .name = "Laptop Display",
                    .resolutions = {{1280, 720, 60},
                                    {1920, 1080, 60},
                                    {1920, 1080, 120}}},
                   {.index = 2,
                    .name = "Projector",
                    .resolutions = {{1920, 1080, 60}}}},
  };
}

display::Capabilities fixedDisplayCapabilities() {
  return {
      .canChangeMode = false,
      .canSelectDisplay = false,
      .canSelectResolution = false,
      .canChangeVsync = false,
      .canSetFrameCap = true,
      .displays = {{.index = 0,
                    .name = "System Display",
                    .resolutions = {{2532, 1170, 60}}}},
  };
}

class FakeAudioRuntime final : public audio::IAudioRuntime {
public:
  audio::Capabilities exposedCapabilities = desktopAudioCapabilities();
  audio::RuntimeState state{
      .request = {.deviceId = "builtin:output",
                  .sampleRate = 48000,
                  .bufferFrames = 256},
      .effectiveSampleRate = 48000,
      .effectiveBufferFrames = 256,
      .effectiveLatencyMs = 999.0,
  };
  bool restartSucceeds = true;
  bool restoreSucceeds = true;
  int restartCalls = 0;
  audio::Volumes volumes;
  bool monoAudio = false;

  audio::Capabilities capabilities() const override {
    return exposedCapabilities;
  }

  audio::RuntimeState runtimeState() const override { return state; }

  bool restart(const audio::StreamRequest &request,
               std::string &errorMessage) override {
    ++restartCalls;
    if (!restartSucceeds) {
      errorMessage = "injected restart failure";
      return false;
    }
    state.request = request;
    state.effectiveSampleRate =
        request.sampleRate == 0 ? 48000 : request.sampleRate;
    state.effectiveBufferFrames =
        request.bufferFrames == 0 ? 256 : request.bufferFrames;
    state.effectiveLatencyMs =
        1000.0 * state.effectiveBufferFrames / state.effectiveSampleRate;
    return true;
  }

  bool restore(const audio::RuntimeState &previous,
               std::string &errorMessage) override {
    if (!restoreSucceeds) {
      errorMessage = "injected restore failure";
      return false;
    }
    state = previous;
    return true;
  }

  void setMonoAudio(bool enabled) override { monoAudio = enabled; }

  void setVolumes(const audio::Volumes &next) override { volumes = next; }
};

class FakePlayback final : public audio::IPlaybackSession {
public:
  audio::PlaybackSnapshot snapshot{
      .active = true, .paused = false, .positionMicros = 1234567};
  int suspendCalls = 0;

  audio::PlaybackSnapshot suspendAndDrain() override {
    ++suspendCalls;
    return snapshot;
  }

  bool restorePlayback(const audio::PlaybackSnapshot &,
                       std::string &) override {
    return true;
  }

  void leavePlaybackStopped() override {}
};

class FakeDisplayBackend final : public display::IDisplayBackend {
public:
  display::Capabilities exposedCapabilities = desktopDisplayCapabilities();
  display::RuntimeState state{.settings = {}};
  std::deque<display::RestoreStatus> restoreStatuses;
  bool applySucceeds = true;
  int applyCalls = 0;
  int restoreCalls = 0;

  display::Capabilities capabilities() const override {
    return exposedCapabilities;
  }

  display::RuntimeState capture() const override { return state; }

  bool apply(const player_settings::VideoSettings &settings,
             std::string &errorMessage) override {
    ++applyCalls;
    state.settings = settings;
    if (!applySucceeds) {
      errorMessage = "injected display apply failure";
      return false;
    }
    return true;
  }

  display::RestoreStatus restore(const display::RuntimeState &previous,
                                 std::string &errorMessage) override {
    ++restoreCalls;
    const auto status = restoreStatuses.empty()
                            ? display::RestoreStatus::Restored
                            : restoreStatuses.front();
    if (!restoreStatuses.empty()) {
      restoreStatuses.pop_front();
    }
    if (status != display::RestoreStatus::Restored) {
      errorMessage = "renderer busy";
      return status;
    }
    state = previous;
    return status;
  }
};

class FakeFrameCapRuntime final : public display::IFrameCapRuntime {
public:
  std::uint32_t cap = 0;

  std::uint32_t currentFrameCap() const override { return cap; }

  bool applyFrameCap(std::uint32_t next, std::string &) override {
    cap = next;
    return true;
  }
};

struct SessionFixture {
  AppSettings settings;
  FakeAudioRuntime audioRuntime;
  FakePlayback playback;
  audio::AudioDeviceManager audioManager{audioRuntime, playback,
                                         settings.audioVideo.audio};
  FakeDisplayBackend displayBackend;
  FakeFrameCapRuntime frameCap;
  display::DisplaySettingsManager displayManager{displayBackend, frameCap,
                                                 settings.audioVideo.video};
  int saves = 0;
  int testSounds = 0;
  SettingsAudioVideoSession session{settings,
                                    audioManager,
                                    displayManager,
                                    {.persist = [this]() { ++saves; return true; },
                                     .playTestSound =
                                         [this]() {
                                           ++testSounds;
                                           return true;
                                         }}};
};

player_settings::VideoSettings riskyDisplayCandidate() {
  player_settings::VideoSettings candidate;
  candidate.mode = player_settings::DisplayMode::ExclusiveFullscreen;
  candidate.displayIndex = 0;
  candidate.width = 1920;
  candidate.height = 1080;
  candidate.vsync = true;
  candidate.frameCap = 120;
  return candidate;
}

void testDeviceReselectionKeepsDependentDrafts() {
  auto capabilities = desktopAudioCapabilities();
  player_settings::AudioSettings audio;
  audio.outputDeviceId = "usb:studio-dac";
  audio.requestedSampleRate = 96000;
  audio.requestedBufferFrames = 64;
  SelectAudioDeviceDraft(audio, audio.outputDeviceId, capabilities);
  require(audio.requestedSampleRate == 96000 && audio.requestedBufferFrames == 64,
          "reselecting the current device keeps the requested stream parameters");
  capabilities.outputDevices.back().sampleRates.clear();
  SelectAudioDeviceDraft(audio, audio.outputDeviceId, capabilities);
  require(audio.requestedSampleRate == 96000,
          "unavailable imported settings are not silently discarded on reselection");
  SelectAudioDeviceDraft(audio, "builtin:output", capabilities);
  require(audio.outputDeviceId == "builtin:output" && audio.requestedSampleRate == 0 &&
              audio.requestedBufferFrames == 0, "a real device change resets unsupported values");
  audio.requestedSampleRate = 48000;
  audio.requestedBufferFrames = 128;
  SelectAudioDeviceDraft(audio, "", capabilities);
  require(audio.outputDeviceId.empty() && audio.requestedSampleRate == 48000 &&
              audio.requestedBufferFrames == 128, "supported default settings remain selected");

  const auto displays = desktopDisplayCapabilities();
  player_settings::VideoSettings video;
  video.width = 1350;
  video.height = 850;
  SelectDisplayDraft(video, video.displayIndex, displays);
  require(video.width == 1350 && video.height == 850,
          "reselecting a monitor keeps the custom window size");
  SelectDisplayDraft(video, 2, displays);
  require(video.displayIndex == 2 && video.width == 1920 && video.height == 1080,
          "an unsupported size is replaced only on a real monitor change");
  SelectDisplayDraft(video, 0, displays);
  require(video.displayIndex == 0 && video.width == 1920 && video.height == 1080,
          "a supported resolution survives a monitor change");
  SelectDisplayDraft(video, 9, displays);
  require(video.displayIndex == 0, "a disconnected monitor cannot replace the current draft");
}

void testKoreanDeviceChoicesPreserveDeviceNamesAndIds() {
  auto capabilities = desktopAudioCapabilities();
  capabilities.outputDevices[0].name = "Settings";
  i18n::setLanguage(i18n::Language::Korean);
  const auto model = BuildAudioControlModel({}, capabilities, {});
  player_settings::AudioSettings unavailableIntent;
  unavailableIntent.requestedBufferFrames = 999;
  const auto unavailable = BuildAudioControlModel(unavailableIntent, capabilities, {});
  require(findOption(unavailable.bufferFrames, "999")->label.resolve() ==
              "999 프레임 (사용 불가)",
          "unavailable buffer choices retain the translated unit and wrapper");
  require(unavailable.bufferFrames.selectedValue == "999" &&
              !findOption(unavailable.bufferFrames, "999")->available,
          "translated labels preserve unavailable persisted buffer intent");
  require(findOption(model.devices, "")->label.resolve() == "시스템 기본값",
          "application labels use the Korean catalog");
  require(findOption(model.devices, "builtin:output")->label.resolve() == "Settings",
          "device-provided names remain verbatim");
  require(findOption(model.bufferFrames, "128")->label.resolve() == "128 프레임",
          "selectable buffer sizes use translated units");
  i18n::setLanguage(i18n::Language::Japanese);
  require(findOption(model.devices, "")->label.resolve() ==
              i18n::tr("settings.audio_video.system_default.label"),
          "retained device choices resolve the current language");
  require(findOption(unavailable.bufferFrames, "999")->label.resolve() ==
              "999 フレーム（利用不可）",
          "unavailable nested values also follow a language change");
  require(findOption(model.bufferFrames, "128")->label.resolve() == "128 フレーム",
          "retained buffer-size units follow language changes");
  require(findOption(model.devices, "builtin:output")->label.resolve() == "Settings" &&
              model.devices.selectedValue.empty(),
          "changing language preserves device names and selected stable IDs");
  i18n::setLanguage(i18n::Language::English);
}

void testAudioModelPreservesUnavailableStableIdAndFriendlyLabels() {
  auto intent = player_settings::AudioSettings{
      .outputDeviceId = "missing:device",
      .requestedSampleRate = 96000,
      .requestedBufferFrames = 64,
  };
  const audio::RuntimeState effective{
      .request = {.deviceId = "builtin:output",
                  .sampleRate = 48000,
                  .bufferFrames = 256},
      .effectiveSampleRate = 48000,
      .effectiveBufferFrames = 256,
      .effectiveLatencyMs = 999.0,
  };

  const auto model =
      BuildAudioControlModel(intent, desktopAudioCapabilities(), effective);

  require(!model.devices.options.empty(), "device choices remain visible");
  require(model.devices.options.front().persistedValue == "missing:device",
          "missing stable ID remains the persisted choice");
  require(model.devices.options.front().label.resolve() == "missing:device (Unavailable)",
          "missing stable ID has an explicit unavailable label");
  require(!model.devices.options.front().available,
          "missing stable ID is not presented as selectable");
  const auto *friendly = findOption(model.devices, "usb:studio-dac");
  require(friendly != nullptr && friendly->label.resolve() == "Studio DAC",
          "available stable IDs use friendly labels");
  require(model.devices.selectedValue == "missing:device",
          "selection preserves imported unavailable intent");
  require(nearlyEqual(model.effectiveLatencyMs, 999.0),
          "reported output latency remains independent of callback size");
  require(model.effectiveSampleRate == 48000 &&
              model.effectiveBufferFrames == 256,
          "effective format is exposed independently from intent");
}

void testAudioModelKeepsUnknownLatencySeparateFromCallbackSize() {
  audio::RuntimeState effective{
      .effectiveSampleRate = 48000,
      .effectiveBufferFrames = 64,
      .effectiveLatencyMs = 19.0,
  };
  auto model = BuildAudioControlModel({}, desktopAudioCapabilities(), effective);
  require(nearlyEqual(model.effectiveLatencyMs, 19.0),
          "a short callback does not replace the backend output latency estimate");
  require(nearlyEqual(model.effectiveCallbackPeriodMs, 1.333333),
          "observed callback frames expose their own duration");
  for (const double unknown : {0.0, -1.0,
                               std::numeric_limits<double>::infinity(),
                               std::numeric_limits<double>::quiet_NaN()}) {
    effective.effectiveLatencyMs = unknown;
    model = BuildAudioControlModel({}, desktopAudioCapabilities(), effective);
    require(model.effectiveLatencyMs == 0.0,
            "missing backend latency stays unknown instead of using callback duration");
  }
  effective.effectiveBufferFrames = 0;
  effective.effectiveLatencyMs = 19.0;
  model = BuildAudioControlModel({}, desktopAudioCapabilities(), effective);
  require(model.effectiveBufferFrames == 0 &&
              model.effectiveCallbackPeriodMs == 0.0 &&
              nearlyEqual(model.effectiveLatencyMs, 19.0),
          "unknown callback size does not hide a reported output latency");
  // A later native callback or route change can report a different native rate
  // from the app PCM rate. Its observed period must follow the native rate.
  effective.effectiveBufferFrames = 64;
  effective.effectiveCallbackSampleRate = 44100;
  model = BuildAudioControlModel({}, desktopAudioCapabilities(), effective);
  require(nearlyEqual(model.effectiveCallbackPeriodMs, 1000.0 * 64 / 44100),
          "a later observed callback uses its native route sample rate");
  effective.effectiveCallbackSampleRate = 0;
  effective.effectiveSampleRate = 0;
  model = BuildAudioControlModel({}, desktopAudioCapabilities(), effective);
  require(model.effectiveCallbackPeriodMs == 0.0,
          "callback duration remains unknown without a sample rate");
}

void testManagedOutputPreservesDesktopIntentWhileChangingBuffer() {
  SessionFixture fixture;
  auto &support = fixture.audioRuntime.exposedCapabilities;
  support = fixedAudioCapabilities();
  support.canSelectBufferFrames = true;
  support.outputDevices.front().bufferFrames = {0, 64, 128, 256};
  auto &saved = fixture.settings.audioVideo.audio;
  saved.outputDeviceId = "desktop:imported";
  saved.requestedSampleRate = 48000;
  saved.requestedBufferFrames = 256;
  const auto model = BuildAudioControlModel(saved, support, fixture.audioRuntime.state);
  require(!model.devices.enabled && !model.sampleRates.enabled && model.bufferFrames.enabled &&
              findOption(model.bufferFrames, "128") != nullptr,
          "the system output supplies buffer choices for an imported desktop profile");
  require(fixture.audioManager.apply(saved).status == audio::ApplyStatus::Applied &&
              fixture.audioRuntime.state.request == audio::StreamRequest{.bufferFrames = 256},
          "startup ignores the imported device and rate on a buffer-only platform");
  player_settings::AudioSettings change;
  change.requestedBufferFrames = 128;
  const auto applied = fixture.session.applyStreamIntent(change);
  require(applied.status == audio::ApplyStatus::Applied &&
              applied.effective.request == audio::StreamRequest{.bufferFrames = 128} &&
              saved.outputDeviceId == "desktop:imported" && saved.requestedSampleRate == 48000 &&
              saved.requestedBufferFrames == 128 && fixture.saves == 1,
          "editing the buffer leaves desktop output settings intact");
  require(fixture.audioManager.apply(saved).status == audio::ApplyStatus::Applied &&
              fixture.audioRuntime.state.request == audio::StreamRequest{.bufferFrames = 128},
          "reapplying this profile uses the newly saved buffer");
}

void testAudioModelShowsFixedControlsDisabledWithExplanations() {
  player_settings::AudioSettings intent;
  intent.outputDeviceId = "desktop:imported";
  intent.requestedSampleRate = 96000;
  intent.requestedBufferFrames = 64;
  const audio::RuntimeState effective{
      .request = {.deviceId = "system:default"},
      .effectiveSampleRate = 48000,
      .effectiveBufferFrames = 256,
  };

  const auto model =
      BuildAudioControlModel(intent, fixedAudioCapabilities(), effective);
  require(!model.devices.enabled && !model.sampleRates.enabled &&
              !model.bufferFrames.enabled,
          "fixed stream fields stay visible but disabled");
  require(!model.devices.explanation.empty() &&
              !model.sampleRates.explanation.empty() &&
              !model.bufferFrames.explanation.empty(),
          "every disabled stream field explains the platform limitation");
  require(model.masterVolume.enabled && model.bgmVolume.enabled &&
              model.keysoundVolume.enabled && model.menuSfxVolume.enabled &&
              model.gameplaySfxVolume.enabled,
          "app-owned volume controls remain enabled on fixed mobile audio");
  require(findOption(model.devices, "desktop:imported") != nullptr,
          "disabled imported stream intent remains visible");
}

void testDisplayModelUsesFriendlyLabelsAndShowsFixedFields() {
  player_settings::VideoSettings intent;
  intent.displayIndex = 9;
  intent.width = 1600;
  intent.height = 900;
  intent.frameCap = 75;
  intent.msaaSamples = 4;

  const auto desktop =
      BuildDisplayControlModel(intent, desktopDisplayCapabilities());
  require(desktop.displays.options.front().persistedValue == "9" &&
              desktop.displays.options.front().label.resolve() ==
                  "Display 9 (Unavailable)",
          "missing display intent remains the first unavailable choice");
  require(findOption(desktop.displays, "0") != nullptr &&
              findOption(desktop.displays, "0")->label.resolve() == "Laptop Display",
          "display indices use friendly runtime names");
  require(findOption(desktop.frameCaps, "75") != nullptr,
          "valid custom frame caps remain selectable");

  require(desktop.antiAliasing.enabled && desktop.antiAliasing.selectedValue == "4" &&
              findOption(desktop.antiAliasing, "-1") && findOption(desktop.antiAliasing, "0") &&
              findOption(desktop.antiAliasing, "2") && findOption(desktop.antiAliasing, "4") &&
              findOption(desktop.antiAliasing, "8") && findOption(desktop.antiAliasing, "16"),
          "MSAA control exposes default, off, and sample counts with the current selection");
  const auto fixed =
      BuildDisplayControlModel(intent, fixedDisplayCapabilities());
  require(!fixed.modes.enabled && !fixed.displays.enabled &&
              !fixed.resolutions.enabled && !fixed.vsync.enabled,
          "system-managed display fields remain visible but disabled");
  require(!fixed.modes.explanation.empty() &&
              !fixed.displays.explanation.empty() &&
              !fixed.resolutions.explanation.empty() &&
              !fixed.vsync.explanation.empty(),
          "fixed display controls explain why they cannot be changed");
  require(!fixed.antiAliasing.enabled && !fixed.antiAliasing.explanation.empty(),
          "unsupported renderer explains why MSAA cannot be changed");
  require(fixed.frameCaps.enabled,
          "app-owned frame limiting remains available on fixed displays");
}

void testMonoAudioAppliesAndPersistsWithoutRestartingImportedStream() {
  SessionFixture fixture;
  fixture.audioRuntime.exposedCapabilities = fixedAudioCapabilities();
  fixture.settings.audioVideo.audio.outputDeviceId = "desktop:imported";
  fixture.settings.audioVideo.audio.requestedSampleRate = 96000;
  fixture.session.applyMonoAudio(true);
  require(fixture.audioRuntime.monoAudio && fixture.settings.audioVideo.audio.monoAudio &&
              fixture.saves == 1,
          "mono applies and saves immediately even with unavailable imported device intent");
  fixture.session.applyVolumes(0.4F, 0.5F, 0.6F, 0.2F, 0.8F);
  require(fixture.audioRuntime.monoAudio, "changing volume retains mono output");
  fixture.session.applyMonoAudio(false);
  require(!fixture.audioRuntime.monoAudio && !fixture.settings.audioVideo.audio.monoAudio &&
              fixture.saves == 3,
          "stereo can be restored and saved immediately");
  require(fixture.audioRuntime.restartCalls == 0 && fixture.playback.suspendCalls == 0,
          "mono changes do not restart or suspend playback");
  require(fixture.settings.audioVideo.audio.outputDeviceId == "desktop:imported" &&
              fixture.settings.audioVideo.audio.requestedSampleRate == 96000,
          "mono changes preserve imported device intent");
}

void testVolumeChangesApplyAndPersistImmediatelyDespiteImportedStreamIntent() {
  SessionFixture fixture;
  fixture.audioRuntime.exposedCapabilities = fixedAudioCapabilities();
  fixture.settings.audioVideo.audio.outputDeviceId = "desktop:imported";
  fixture.settings.audioVideo.audio.requestedSampleRate = 96000;
  fixture.settings.audioVideo.audio.requestedBufferFrames = 64;

  const auto result = fixture.session.applyVolumes(0.4F, 0.5F, 0.6F, 0.2F, 0.8F);

  require(result.status == audio::ApplyStatus::Applied ||
              result.status == audio::ApplyStatus::Unsupported,
          "volume-only apply may report a fixed stream but never treats the "
          "safe gain update as a restart failure");
  require(fixture.audioRuntime.restartCalls == 0 &&
              fixture.playback.suspendCalls == 0,
          "volume-only changes never restart or suspend playback");
  require(nearlyEqual(fixture.audioRuntime.volumes.master, 0.4) &&
              nearlyEqual(fixture.audioRuntime.volumes.bgm, 0.5) &&
              nearlyEqual(fixture.audioRuntime.volumes.keysound, 0.6) &&
              nearlyEqual(fixture.audioRuntime.volumes.menuSfx, 0.2) &&
              nearlyEqual(fixture.audioRuntime.volumes.gameplaySfx, 0.8),
          "all app-owned volume groups apply immediately");
  require(fixture.settings.audioVideo.audio.outputDeviceId ==
                  "desktop:imported" &&
              fixture.settings.audioVideo.audio.requestedSampleRate == 96000 &&
              fixture.settings.audioVideo.audio.requestedBufferFrames == 64,
          "volume-only changes do not discard imported stream intent");
  require(nearlyEqual(fixture.settings.audioVideo.audio.masterVolume, 0.4) &&
              nearlyEqual(fixture.settings.audioVideo.audio.menuSfxVolume, 0.2) &&
              nearlyEqual(fixture.settings.audioVideo.audio.gameplaySfxVolume, 0.8) &&
              fixture.saves == 1,
          "volume-only changes save immediately");
  fixture.session.applyVolumes(0.4F, 0.5F, 0.6F, 0.0F, 0.3F);
  require(nearlyEqual(fixture.audioRuntime.volumes.menuSfx, 0.0) &&
              nearlyEqual(fixture.audioRuntime.volumes.gameplaySfx, 0.3) &&
              fixture.audioRuntime.restartCalls == 0,
          "SFX-only changes update gains without restarting the device");
}

void testConfirmedOutputRetainsPreviousOrdinal() {
  SessionFixture fixture;
  auto &profile = fixture.settings.audioVideo.audio;
  const std::string legacy = "portaudio:ddccffeeaabb1122:1";
  profile.outputDeviceId = legacy;
  auto candidate = profile;
  candidate.outputDeviceId = "usb:studio-dac";
  fixture.audioRuntime.restartSucceeds = false;
  fixture.session.applyStreamIntent(candidate);
  require(profile.outputDeviceId == legacy && profile.legacyOutputDeviceId.empty(),
          "failed confirmation leaves the original ID untouched");
  fixture.audioRuntime.restartSucceeds = true;
  const auto applied = fixture.session.applyStreamIntent(candidate);
  require(applied.status == audio::ApplyStatus::Applied &&
              profile.outputDeviceId == "usb:studio-dac" && profile.legacyOutputDeviceId == legacy,
          "confirmed selection preserves the legacy ordinal separately");
}

void testStreamIntentPersistsOnlyAfterSuccessfulApply() {
  SessionFixture fixture;
  auto candidate = fixture.settings.audioVideo.audio;
  candidate.outputDeviceId = "usb:studio-dac";
  candidate.requestedSampleRate = 96000;
  candidate.requestedBufferFrames = 64;

  fixture.audioRuntime.restartSucceeds = false;
  const auto failed = fixture.session.applyStreamIntent(candidate);
  require(failed.status == audio::ApplyStatus::FailedRolledBack,
          "failed stream restart is reported");
  require(fixture.settings.audioVideo.audio.outputDeviceId.empty() &&
              fixture.saves == 0,
          "failed stream intent neither replaces nor saves working intent");

  fixture.audioRuntime.restartSucceeds = true;
  const auto applied = fixture.session.applyStreamIntent(candidate);
  require(applied.status == audio::ApplyStatus::Applied,
          "working stream request applies");
  require(fixture.settings.audioVideo.audio.outputDeviceId ==
                  "usb:studio-dac" &&
              fixture.settings.audioVideo.audio.requestedSampleRate == 96000 &&
              fixture.settings.audioVideo.audio.requestedBufferFrames == 64 &&
              fixture.saves == 1,
          "successful stream intent replaces and saves persisted intent");
}

void testSettingsTestSoundUsesInjectedKeysoundPath() {
  SessionFixture fixture;
  require(fixture.session.playTestSound(), "test sound callback succeeds");
  require(fixture.testSounds == 1,
          "settings session routes test sound through its keysound callback");
}

void testSettingsTestSoundSynthesizesCMajorNotes() {
  int loads = 0;
  int plays = 0;
  path_t soundKey;
  const bool played = PlaySettingsTestSound({
      .loadGeneratedSound = [&](const path_t &key, const std::vector<short> &pcm,
                                int channels, int sampleRate) {
        ++loads;
        soundKey = key;
        require(channels == 2 && sampleRate == 48000,
                "test tone provides stereo PCM at a supported source rate");
        require(pcm.size() == 86400, "three short notes last 0.9 seconds");
        const std::array expectedCycles{65, 82, 98}; // C4, E4, G4 over 250 ms.
        for (int note = 0; note < 3; ++note) {
          const int start = note * 14400;
          int positiveCrossings = 0;
          int peak = 0;
          for (int frame = 0; frame < 14400; ++frame) {
            const int sample = pcm[(start + frame) * 2];
            require(sample == pcm[(start + frame) * 2 + 1],
                    "both output channels receive the tone");
            peak = std::max(peak, std::abs(sample));
            if (frame > 0 && sample > 0 && pcm[(start + frame - 1) * 2] <= 0) {
              ++positiveCrossings;
            }
            if (frame >= 12000) require(sample == 0, "notes have a silent gap");
          }
          require(std::abs(positiveCrossings - expectedCycles[note]) <= 1,
                  "test melody plays do, mi, sol at their expected pitches");
          require(peak > 1000 && peak <= 8192, "test tone is audible without clipping");
          require(pcm[start * 2] == 0 && pcm[(start + 11999) * 2] == 0,
                  "each note fades in and out without a discontinuity");
        }
        return true;
      },
      .playSound = [&](const path_t &key) {
        require(loads == 1 && key == soundKey, "generated sound is loaded before playback");
        ++plays;
        return true;
      }});
  require(played && plays == 1, "synthetic test sound starts successfully");
  require(!PlaySettingsTestSound({
              .loadGeneratedSound = [](const path_t &, std::vector<short>, int, int) {
                return false;
              },
              .playSound = [&](const path_t &) { ++plays; return true; }}) && plays == 1,
          "failed loading never starts playback");
}

void testAppliedSettingsCanRetrySavingOnlyInTheSameProfile() {
  SessionFixture fixture;
  std::string active = "a";
  bool writable = false;
  auto disk = fixture.settings.audioVideo;
  SettingsAudioVideoSession session(
      fixture.settings, fixture.audioManager, fixture.displayManager,
      {.persist = [&] {
         ++fixture.saves;
         if (writable) disk = fixture.settings.audioVideo;
         return writable;
       },
       .activeProfileId = [&] { return active; }});
  auto candidate = fixture.settings.audioVideo.audio;
  candidate.outputDeviceId = "usb:studio-dac";
  candidate.requestedSampleRate = 96000;
  candidate.requestedBufferFrames = 64;
  auto stream = session.applyStreamIntent(candidate);
  const auto warning = i18n::message("settings.audio_video.applied_unsaved.message");
  require(stream.status == audio::ApplyStatus::Applied && stream.message == warning &&
              session.hasPendingSave() && disk.audio != candidate,
          "a working stream remains distinct from failed persistence");
  const auto suspends = fixture.playback.suspendCalls;
  const auto start = Clock::time_point{};
  session.beginDisplayPreview(riskyDisplayCandidate(), start);
  const auto kept = session.keepDisplayPreview(start);
  require(kept.status == display::ApplyStatus::Applied && kept.message == warning &&
              disk.video != riskyDisplayCandidate() && session.hasPendingSave(),
          "the confirmed display reports unsaved intent without another preview");
  require(!session.retrySave() && fixture.saves == 3 && session.hasPendingSave(),
          "a failed retry remains available");
  writable = true;
  require(session.retrySave() && !session.hasPendingSave() &&
              disk == fixture.settings.audioVideo && disk.audio == candidate &&
              disk.video == riskyDisplayCandidate() && !session.retrySave() &&
              fixture.saves == 4 && fixture.displayBackend.applyCalls == 1 &&
              fixture.playback.suspendCalls == suspends,
          "retry writes current settings once without reopening either device");
  writable = false;
  require(session.applyMonoAudio(true).message == warning &&
              session.applyVolumes(0.5F, 1, 1, 1, 1).message == warning,
          "immediate mixer changes also report a failed save");
  active = "b";
  require(!session.hasPendingSave() && !session.retrySave() && fixture.saves == 6,
          "retry cannot write the failed profile into a different active profile");
  session.clearPendingSave();
  active = "a";
  require(!session.retrySave() && fixture.saves == 6,
          "returning to a reloaded profile does not resurrect its old retry");
}

void testDisplayPreviewPersistsOnlyWhenKept() {
  SessionFixture fixture;
  const auto candidate = riskyDisplayCandidate();
  const auto now = Clock::time_point{};

  const auto preview = fixture.session.beginDisplayPreview(candidate, now);
  require(preview.status == display::ApplyStatus::PreviewPending,
          "risky display changes open a confirmation preview");
  require(fixture.session.hasDisplayPreview() && fixture.saves == 0,
          "previewing does not persist candidate display intent");
  require(fixture.settings.audioVideo.video != candidate,
          "preview leaves active profile intent unchanged");
  require(fixture.session.displayPreviewSecondsRemaining(now) == 15,
          "preview begins with the full fifteen-second countdown");

  const auto kept = fixture.session.keepDisplayPreview(now);
  require(kept.status == display::ApplyStatus::Applied,
          "Keep confirms the working preview");
  require(!fixture.session.hasDisplayPreview() &&
              fixture.settings.audioVideo.video == candidate &&
              fixture.saves == 1,
          "Keep persists exactly the confirmed candidate");
}

void testAntiAliasingPreviewConfirmationAndTimeout() {
  SessionFixture fixture;
  auto candidate = fixture.settings.audioVideo.video;
  candidate.msaaSamples = 4;
  const auto now = Clock::time_point{};
  require(fixture.session.beginDisplayPreview(candidate, now).status ==
              display::ApplyStatus::PreviewPending && fixture.saves == 0,
          "anti-aliasing changes preview before saving");
  fixture.session.tick(now + std::chrono::seconds(16));
  require(fixture.displayBackend.state.settings.msaaSamples == -1 &&
              fixture.settings.audioVideo.video.msaaSamples == -1 && fixture.saves == 0,
          "timed out anti-aliasing restores the renderer without saving");
  fixture.session.beginDisplayPreview(candidate, now);
  require(fixture.session.keepDisplayPreview(now).status == display::ApplyStatus::Applied &&
              fixture.settings.audioVideo.video.msaaSamples == 4 && fixture.saves == 1,
          "confirmed anti-aliasing persists the chosen sample count");
}

void testUnavailableAntiAliasingPreservesImportedIntent() {
  AppSettings settings;
  settings.audioVideo.video.msaaSamples = 8;
  FakeAudioRuntime runtime;
  FakePlayback playback;
  audio::AudioDeviceManager audioManager(runtime, playback, settings.audioVideo.audio);
  FakeDisplayBackend backend;
  backend.exposedCapabilities.canChangeAntiAliasing = false;
  FakeFrameCapRuntime cap;
  display::DisplaySettingsManager manager(backend, cap, settings.audioVideo.video);
  int saves = 0;
  SettingsAudioVideoSession session(settings, audioManager, manager,
                                    {.persist = [&] { ++saves; return true; }});
  auto candidate = settings.audioVideo.video;
  candidate.msaaSamples = 4;
  candidate.frameCap = 120;
  require(session.beginDisplayPreview(candidate, Clock::time_point{}).status ==
              display::ApplyStatus::Applied && saves == 1 &&
              settings.audioVideo.video.msaaSamples == 8 &&
              backend.capture().settings.msaaSamples == -1,
          "unavailable MSAA keeps imported intent while unrelated settings apply");
}

void testSafeFrameCapOnlyChangePersistsWithoutOverlay() {
  SessionFixture fixture;
  auto candidate = fixture.settings.audioVideo.video;
  candidate.frameCap = 120;

  const auto result =
      fixture.session.beginDisplayPreview(candidate, Clock::time_point{});
  require(result.status == display::ApplyStatus::Applied,
          "frame-cap-only change applies without risky display preview");
  require(!fixture.session.hasDisplayPreview() && fixture.saves == 1 &&
              fixture.settings.audioVideo.video.frameCap == 120,
          "safe display change persists immediately without overlay");
}

void testFixedDisplayFrameCapPreservesImportedDisabledIntent() {
  AppSettings settings;
  settings.audioVideo.video.mode = player_settings::DisplayMode::Windowed;
  settings.audioVideo.video.displayIndex = 7;
  settings.audioVideo.video.width = 1600;
  settings.audioVideo.video.height = 900;
  settings.audioVideo.video.vsync = false;

  FakeAudioRuntime audioRuntime;
  FakePlayback playback;
  audio::AudioDeviceManager audioManager(audioRuntime, playback,
                                         settings.audioVideo.audio);
  FakeDisplayBackend displayBackend;
  displayBackend.exposedCapabilities = fixedDisplayCapabilities();
  displayBackend.state.settings.mode =
      player_settings::DisplayMode::ExclusiveFullscreen;
  displayBackend.state.settings.displayIndex = 0;
  displayBackend.state.settings.width = 2532;
  displayBackend.state.settings.height = 1170;
  displayBackend.state.settings.vsync = true;
  FakeFrameCapRuntime frameCap;
  display::DisplaySettingsManager displayManager(displayBackend, frameCap,
                                                 settings.audioVideo.video);
  int saves = 0;
  SettingsAudioVideoSession session(
      settings, audioManager, displayManager,
      {.persist = [&saves]() { ++saves; return true; }, .playTestSound = {}});

  auto candidate = settings.audioVideo.video;
  candidate.frameCap = 120;
  const auto result =
      session.beginDisplayPreview(candidate, Clock::time_point{});

  require(result.status == display::ApplyStatus::Applied,
          "fixed mobile display still accepts its app-owned frame cap");
  require(displayBackend.applyCalls == 0 && frameCap.cap == 120,
          "frame-cap-only update does not submit disabled display fields");
  require(settings.audioVideo.video.mode ==
                  player_settings::DisplayMode::Windowed &&
              settings.audioVideo.video.displayIndex == 7 &&
              settings.audioVideo.video.width == 1600 &&
              settings.audioVideo.video.height == 900 &&
              !settings.audioVideo.video.vsync &&
              settings.audioVideo.video.frameCap == 120 && saves == 1,
          "supported frame cap saves while imported fixed-field intent is "
          "preserved byte-for-byte");
}

void testMobileVsyncUsesCurrentNativeGeometryAfterRotation() {
  SessionFixture fixture;
  // The session is opened before a native orientation change. SDL may expose
  // only portrait display modes even though the drawable is now landscape.
  fixture.displayBackend.exposedCapabilities = fixedDisplayCapabilities();
  fixture.displayBackend.exposedCapabilities.canChangeVsync = true;
  fixture.displayBackend.state.settings.mode =
      player_settings::DisplayMode::BorderlessFullscreen;
  fixture.displayBackend.state.settings.width = 1080;
  fixture.displayBackend.state.settings.height = 2400;
  fixture.displayBackend.state.settings.vsync = true;
  display::DisplaySettingsManager manager(fixture.displayBackend,
      fixture.frameCap, fixture.settings.audioVideo.video);
  SettingsAudioVideoSession session(fixture.settings, fixture.audioManager, manager,
      {.persist = [&]() { ++fixture.saves; return true; }, .playTestSound = {}});
  fixture.displayBackend.state.settings.width = 2400;
  fixture.displayBackend.state.settings.height = 1080;
  auto candidate = fixture.settings.audioVideo.video;
  candidate.vsync = false;
  const auto preview = session.beginDisplayPreview(candidate, Clock::time_point{});
  require(preview.status == display::ApplyStatus::PreviewPending &&
              fixture.displayBackend.state.settings.width == 2400 &&
              fixture.displayBackend.state.settings.height == 1080 &&
              !fixture.displayBackend.state.settings.vsync,
          "VSync-only mobile preview uses the current native drawable");
  require(session.keepDisplayPreview(Clock::time_point{}).status == display::ApplyStatus::Applied &&
              !fixture.settings.audioVideo.video.vsync && fixture.saves == 1,
          "Android VSync choice persists after confirmation");
}

void testBorderlessPreviewIgnoresStaleWindowedResolutionIntent() {
  AppSettings settings;
  settings.audioVideo.video.width = 1600;
  settings.audioVideo.video.height = 900;
  FakeAudioRuntime audioRuntime;
  FakePlayback playback;
  audio::AudioDeviceManager audioManager(audioRuntime, playback,
                                         settings.audioVideo.audio);
  FakeDisplayBackend displayBackend;
  FakeFrameCapRuntime frameCap;
  display::DisplaySettingsManager displayManager(displayBackend, frameCap,
                                                 settings.audioVideo.video);
  int saves = 0;
  SettingsAudioVideoSession session(
      settings, audioManager, displayManager,
      {.persist = [&saves]() { ++saves; return true; }, .playTestSound = {}});

  auto candidate = settings.audioVideo.video;
  candidate.mode = player_settings::DisplayMode::BorderlessFullscreen;
  const auto preview =
      session.beginDisplayPreview(candidate, Clock::time_point{});

  require(preview.status == display::ApplyStatus::PreviewPending,
          "borderless preview does not reject an irrelevant stale windowed "
          "resolution");
  require(displayBackend.state.settings.mode ==
              player_settings::DisplayMode::BorderlessFullscreen,
          "borderless runtime candidate is applied");
  require(session.keepDisplayPreview(Clock::time_point{}).status == display::ApplyStatus::Applied,
          "canonical borderless runtime can be confirmed");
  require(settings.audioVideo.video.width == 1600 &&
              settings.audioVideo.video.height == 900 && saves == 1,
          "confirmation preserves separate imported windowed-size intent");
}

void testDisplayPreviewDeadlineAndGlobalRollback() {
  const auto start = Clock::time_point{};
  const auto deadline = start + display::DisplaySettingsManager::kConfirmationTimeout;
  for (const auto delta : {-1, 0, 1}) {
    for (bool globalFirst : {false, true}) {
      SessionFixture fixture;
      const auto previous = fixture.settings.audioVideo.video;
      const auto candidate = riskyDisplayCandidate();
      fixture.session.beginDisplayPreview(candidate, start);
      const auto now = deadline + std::chrono::microseconds(delta);
      require(fixture.session.displayPreviewSecondsRemaining(now) == (delta < 0 ? 1 : 0),
              "the last fraction of a second stays confirmable until the deadline");
      if (globalFirst) fixture.displayManager.tick(now);
      const auto keep = fixture.session.keepDisplayPreview(now);
      const bool accepted = delta < 0;
      require((keep.status == display::ApplyStatus::Applied) == accepted &&
                  fixture.saves == (accepted ? 1 : 0) &&
                  fixture.settings.audioVideo.video == (accepted ? candidate : previous) &&
                  fixture.displayBackend.state.settings == fixture.settings.audioVideo.video &&
                  !fixture.session.hasDisplayPreview(),
              "the deadline applies even when Keep reaches the manager before or after tick");
      require(!fixture.session.tick(deadline + std::chrono::seconds(1)),
              "a handled rollback is not reported twice");
    }
  }

  for (bool focus : {false, true}) {
    for (auto status : {display::RestoreStatus::Restored, display::RestoreStatus::Failed,
                        display::RestoreStatus::RetryableFailure}) {
      SessionFixture fixture;
      fixture.session.beginDisplayPreview(riskyDisplayCandidate(), start);
      fixture.displayBackend.restoreStatuses = {status, display::RestoreStatus::Failed};
      const auto global = focus ? fixture.displayManager.onFocusLost()
                                : fixture.displayManager.tick(deadline);
      const auto scene = focus ? fixture.session.onFocusLost() : fixture.session.tick(deadline);
      const bool pending = status == display::RestoreStatus::RetryableFailure;
      require(global && scene && global->status == scene->status &&
                  global->effective == scene->effective &&
                  global->message.resolve() == scene->message.resolve() && !scene->message.empty() &&
                  fixture.displayBackend.restoreCalls == 1 && fixture.saves == 0 &&
                  fixture.session.hasDisplayPreview() == pending &&
                  !fixture.session.displayPreviewCandidate(),
              "the scene observes the exact global restore result without a second restore");
      if (pending) {
        fixture.displayManager.tick(deadline);
        const auto final = fixture.session.tick(deadline);
        require(final && final->status == display::ApplyStatus::FailedUnrecoverable &&
                    !fixture.session.hasDisplayPreview() && fixture.saves == 0,
                "the final retry failure reaches the scene without saving");
      }
      require(!fixture.session.tick(deadline), "a completed rollback is reported once");
    }
  }
}

void testDisplayTimeoutFocusLossAndTabExitRevertWithoutSaving() {
  {
    SessionFixture fixture;
    const auto now = Clock::time_point{};
    fixture.session.beginDisplayPreview(riskyDisplayCandidate(), now);
    const auto result = fixture.session.tick(
        now + display::DisplaySettingsManager::kConfirmationTimeout);
    require(result.has_value() &&
                result->status == display::ApplyStatus::Applied,
            "timeout completes rollback at the exact manager deadline");
    require(!fixture.session.hasDisplayPreview() && fixture.saves == 0 &&
                fixture.displayBackend.state.settings ==
                    player_settings::VideoSettings{},
            "timeout restores runtime and leaves persisted intent untouched");
  }

  {
    SessionFixture fixture;
    fixture.session.beginDisplayPreview(riskyDisplayCandidate(),
                                        Clock::time_point{});
    const auto result = fixture.session.onFocusLost();
    require(result.has_value() &&
                result->status == display::ApplyStatus::Applied,
            "focus loss completes immediate rollback");
    require(!fixture.session.hasDisplayPreview() && fixture.saves == 0,
            "focus loss closes overlay without saving candidate");
  }

  {
    SessionFixture fixture;
    fixture.session.beginDisplayPreview(riskyDisplayCandidate(),
                                        Clock::time_point{});
    const auto result = fixture.session.leaveDisplayTab();
    require(result.status == display::ApplyStatus::Applied &&
                !fixture.session.hasDisplayPreview() && fixture.saves == 0,
            "leaving Display explicitly restores the working configuration");
  }
}

void testRetryablePreviewRollbackBecomesBlockingNonConfirmableRecovery() {
  enum class Trigger { Timeout, FocusLoss, Revert, TabExit };
  constexpr std::array triggers = {Trigger::Timeout, Trigger::FocusLoss,
                                   Trigger::Revert, Trigger::TabExit};

  for (const auto trigger : triggers) {
    SessionFixture fixture;
    const auto now = Clock::time_point{};
    require(fixture.session.beginDisplayPreview(riskyDisplayCandidate(), now)
                    .status == display::ApplyStatus::PreviewPending,
            "test setup opens a normal confirmable preview");
    fixture.displayBackend.restoreStatuses = {
        display::RestoreStatus::RetryableFailure,
        display::RestoreStatus::Restored,
    };

    display::ApplyResult pending;
    switch (trigger) {
    case Trigger::Timeout: {
      const auto result = fixture.session.tick(
          now + display::DisplaySettingsManager::kConfirmationTimeout);
      require(result.has_value(), "timeout initiates rollback");
      pending = *result;
      break;
    }
    case Trigger::FocusLoss: {
      const auto result = fixture.session.onFocusLost();
      require(result.has_value(), "focus loss initiates rollback");
      pending = *result;
      break;
    }
    case Trigger::Revert:
      pending = fixture.session.revertDisplayPreview();
      break;
    case Trigger::TabExit:
      pending = fixture.session.leaveDisplayTab();
      break;
    }

    require(pending.status == display::ApplyStatus::RollbackPending,
            "retryable restore enters rollback recovery");
    require(fixture.session.hasDisplayPreview(),
            "rollback recovery keeps the blocking overlay active");
    require(!fixture.session.displayPreviewCandidate().has_value(),
            "rollback recovery clears the confirmable candidate immediately");
    require(fixture.session.displayPreviewSecondsRemaining(now) == 0,
            "rollback recovery no longer exposes a confirmation countdown");
    require(fixture.saves == 0,
            "rollback transition never persists the preview candidate");

    const auto recovered = fixture.session.tick(
        now + display::DisplaySettingsManager::kConfirmationTimeout);
    require(recovered.has_value() &&
                recovered->status == display::ApplyStatus::Applied,
            "subsequent tick completes retryable preview rollback");
    require(!fixture.session.hasDisplayPreview() && fixture.saves == 0,
            "blocking recovery ends after restoration without saving");
  }
}

void testCleanupDrainsRetryableDisplayRollback() {
  SessionFixture fixture;
  fixture.session.beginDisplayPreview(riskyDisplayCandidate(),
                                      Clock::time_point{});
  fixture.displayBackend.restoreStatuses = {
      display::RestoreStatus::RetryableFailure,
      display::RestoreStatus::Restored,
  };

  const auto result = fixture.session.cleanup();
  require(result.status == display::ApplyStatus::Applied,
          "cleanup drains a transiently busy rollback");
  require(fixture.displayBackend.restoreCalls == 2 &&
              !fixture.session.hasDisplayPreview() && fixture.saves == 0,
          "cleanup retries until runtime is restored and never saves preview");
}

void testFailedDisplayApplyBlocksUntilRetryableRollbackFinishes() {
  SessionFixture fixture;
  fixture.displayBackend.applySucceeds = false;
  fixture.displayBackend.restoreStatuses = {
      display::RestoreStatus::RetryableFailure,
      display::RestoreStatus::Restored,
  };
  const auto now = Clock::time_point{};

  const auto failed =
      fixture.session.beginDisplayPreview(riskyDisplayCandidate(), now);
  require(failed.status == display::ApplyStatus::RollbackPending,
          "partial display failure reports pending recovery");
  require(fixture.session.hasDisplayPreview(),
          "pending recovery keeps the blocking overlay state active");
  require(!fixture.session.displayPreviewCandidate().has_value(),
          "pending recovery is not a confirmable display candidate");
  require(!fixture.session.reconcileDisplayPreview() &&
              fixture.session.hasDisplayPreview(),
          "reconciliation retains blocking state while rollback is pending");
  require(fixture.saves == 0,
          "failed display candidate is never persisted during recovery");

  const auto keep = fixture.session.keepDisplayPreview(now);
  require(keep.status == display::ApplyStatus::RollbackPending &&
              fixture.displayBackend.restoreCalls == 1,
          "Keep cannot confirm or interfere with rollback recovery");

  const auto recovered = fixture.session.tick(now);
  require(recovered.has_value() &&
              recovered->status == display::ApplyStatus::FailedRolledBack,
          "session tick retries and completes the pending rollback");
  require(!fixture.session.hasDisplayPreview() && fixture.saves == 0 &&
              fixture.displayBackend.state.settings ==
                  player_settings::VideoSettings{},
          "blocking state ends only after runtime restoration without saving");
}
} // namespace

int main() {
  testMonoAudioAppliesAndPersistsWithoutRestartingImportedStream();
  testDeviceReselectionKeepsDependentDrafts();
  testKoreanDeviceChoicesPreserveDeviceNamesAndIds();
  testAudioModelPreservesUnavailableStableIdAndFriendlyLabels();
  testAudioModelKeepsUnknownLatencySeparateFromCallbackSize();
  testManagedOutputPreservesDesktopIntentWhileChangingBuffer();
  testAudioModelShowsFixedControlsDisabledWithExplanations();
  testDisplayModelUsesFriendlyLabelsAndShowsFixedFields();
  testVolumeChangesApplyAndPersistImmediatelyDespiteImportedStreamIntent();
  testConfirmedOutputRetainsPreviousOrdinal();
  testStreamIntentPersistsOnlyAfterSuccessfulApply();
  testSettingsTestSoundUsesInjectedKeysoundPath();
  testSettingsTestSoundSynthesizesCMajorNotes();
  testAppliedSettingsCanRetrySavingOnlyInTheSameProfile();
  testDisplayPreviewPersistsOnlyWhenKept();
  testAntiAliasingPreviewConfirmationAndTimeout();
  testUnavailableAntiAliasingPreservesImportedIntent();
  testSafeFrameCapOnlyChangePersistsWithoutOverlay();
  testFixedDisplayFrameCapPreservesImportedDisabledIntent();
  testMobileVsyncUsesCurrentNativeGeometryAfterRotation();
  testBorderlessPreviewIgnoresStaleWindowedResolutionIntent();
  testDisplayPreviewDeadlineAndGlobalRollback();
  testDisplayTimeoutFocusLossAndTabExitRevertWithoutSaving();
  testRetryablePreviewRollbackBecomesBlockingNonConfirmableRecovery();
  testCleanupDrainsRetryableDisplayRollback();
  testFailedDisplayApplyBlocksUntilRetryableRollbackFinishes();
  return 0;
}
