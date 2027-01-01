#include "../i18n/Localization.h"
#include "SettingsSceneShared.h"
#include "../settings/NumericInput.h"

#include "../audio/AudioMix.h"
#include "../path.h"
#include "../view/BlockingOverlayView.h"
#include "../view/DropdownView.h"
#include "../view/ScrollView.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iomanip>
#include <sstream>

using namespace settings_scene;

namespace {
View *makeAudioVideoCardsColumn(const LayoutMetrics &metrics) {
  auto *cardsColumn = new View();
  cardsColumn->setFlexDirection(FlexDirection::Column);
  cardsColumn->setGap(static_cast<float>(metrics.secondaryGap));
  cardsColumn->setWidth(static_cast<float>(metrics.cardsWidth));
  return cardsColumn;
}

std::vector<DropdownView::Option>
dropdownOptions(const ChoiceControlModel &control) {
  std::vector<DropdownView::Option> options;
  options.reserve(control.options.size());
  for (const auto &option : control.options) {
    options.push_back({.id = option.persistedValue,
                       .label = option.label,
                       .available = option.available});
  }
  return options;
}

template <typename Control>
void refreshDropdown(Control *dropdown, const ChoiceControlModel &control,
                     bool open, const i18n::Text &label, float width) {
  if (dropdown == nullptr) {
    return;
  }
  dropdown->setWidth(width);
  dropdown->refresh({.label = label,
                     .selectedId = control.selectedValue,
                     .options = dropdownOptions(control),
                     .open = open,
                     .enabled = control.enabled,
                     .menuWidth = width});
}

View *makeChoiceField(const LayoutMetrics &metrics, const i18n::Text &title,
                      View *dropdown, const i18n::Text &explanation) {
  auto *field = new View();
  field->setFlexDirection(FlexDirection::Column);
  field->setGap(metrics.compact ? 7.0F : 9.0F);
  field->setMinWidth(static_cast<float>(metrics.compact ? 260 : 320));
  field->setFlex(1.0F);
  field->addView(
      makeText(title, metrics.bodyTextSize, app_theme::textSecondary()));
  field->addView(dropdown);
  if (!explanation.empty()) {
    field->addView(makeWrappedText(explanation, metrics.smallTextSize,
                                   app_theme::textMuted()));
  }
  return field;
}

player_settings::DisplayMode parseDisplayMode(const std::string &value) {
  if (value == "borderless") {
    return player_settings::DisplayMode::BorderlessFullscreen;
  }
  if (value == "exclusive") {
    return player_settings::DisplayMode::ExclusiveFullscreen;
  }
  return player_settings::DisplayMode::Windowed;
}

bool parseResolution(const std::string &value, int &width, int &height) {
  int parsedWidth = 0;
  int parsedHeight = 0;
  char trailing = '\0';
  if (std::sscanf(value.c_str(), "%dx%d%c", &parsedWidth, &parsedHeight,
                  &trailing) != 2 ||
      parsedWidth <= 0 || parsedHeight <= 0) {
    return false;
  }
  width = parsedWidth;
  height = parsedHeight;
  return true;
}

i18n::Text audioApplyMessage(const audio::ApplyResult &result) {
  if (!result.message.empty()) {
    return result.message;
  }
  switch (result.status) {
  case audio::ApplyStatus::Applied:
    return i18n::message("settings.audio_video.audio_saved.message");
  case audio::ApplyStatus::Unsupported:
    return i18n::message("settings.audio_video.audio_option_unavailable.message");
  case audio::ApplyStatus::FailedRolledBack:
    return i18n::message("settings.audio_video.could_not_apply_audio_previous_settings_restored.message");
  case audio::ApplyStatus::FailedStopped:
    return i18n::message("settings.audio_video.could_not_restore_audio_playback_stopped.message");
  }
  return i18n::message("settings.audio_video.audio_settings_not_applied.message");
}

SDL_Color audioApplyColor(audio::ApplyStatus status) {
  return status == audio::ApplyStatus::Applied ? app_theme::sdl(app_theme::lime())
                                               : app_theme::sdl(app_theme::coral());
}

i18n::Text displayApplyMessage(const display::ApplyResult &result) {
  if (!result.message.empty()) {
    return result.message;
  }
  switch (result.status) {
  case display::ApplyStatus::Applied:
    return i18n::message("settings.audio_video.display_saved.message");
  case display::ApplyStatus::PreviewPending:
    return i18n::message("settings.audio_video.confirm_within_15_seconds.message");
  case display::ApplyStatus::Unsupported:
    return i18n::message("settings.audio_video.display_option_unavailable.message");
  case display::ApplyStatus::FailedRolledBack:
    return i18n::message("settings.audio_video.display.apply_failed_restored");
  case display::ApplyStatus::RollbackPending:
    return i18n::message("settings.audio_video.restoring_previous_display.progress");
  case display::ApplyStatus::FailedUnrecoverable:
    return i18n::message("settings.audio_video.could_not_restore_previous_display.message");
  }
  return i18n::message("settings.audio_video.display_settings_not_applied.message");
}

SDL_Color displayApplyColor(display::ApplyStatus status) {
  if (status == display::ApplyStatus::Applied) {
    return app_theme::sdl(app_theme::lime());
  }
  if (status == display::ApplyStatus::PreviewPending ||
      status == display::ApplyStatus::RollbackPending) {
    return app_theme::sdl(app_theme::amber());
  }
  return app_theme::sdl(app_theme::coral());
}

void refreshFixedDisplayGeometry(player_settings::VideoSettings &draft,
                                 display::IDisplayBackend *backend) {
  if (backend == nullptr) {
    return;
  }
  const auto capabilities = backend->capabilities();
  if (capabilities.canChangeMode && capabilities.canSelectDisplay &&
      capabilities.canSelectResolution) {
    return;
  }
  const auto effective = backend->capture().settings;
  if (!capabilities.canChangeMode) {
    draft.mode = effective.mode;
  }
  if (!capabilities.canSelectDisplay) {
    draft.displayIndex = effective.displayIndex;
  }
  if (!capabilities.canSelectResolution) {
    draft.width = effective.width;
    draft.height = effective.height;
  }
}

int volumePercent(float value) {
  return static_cast<int>(std::lround(std::clamp(value, 0.0F, 1.0F) * 100.0F));
}

} // namespace

void SettingsScene::ensureAudioVideoSession() {
  if (audioVideoSession != nullptr ||
      context.displaySettingsManager == nullptr) {
    return;
  }
  audioDraft = context.settings.audioVideo.audio;
  resetDisplayDraft();
  audioDeviceDropdownOpen = false;
  audioSampleRateDropdownOpen = false;
  audioBufferDropdownOpen = false;
  displayModeDropdownOpen = false;
  displayIndexDropdownOpen = false;
  displayResolutionDropdownOpen = false;
  displayVsyncDropdownOpen = false;
  displayFrameCapDropdownOpen = false;
  displayAntiAliasingDropdownOpen = false;
  audioStatusMessage = {};
  displayStatusMessage = {};
  audioVideoSession = std::make_unique<SettingsAudioVideoSession>(
      context.settings, context.audioDeviceManager,
      *context.displaySettingsManager,
      SettingsAudioVideoSession::Callbacks{
          .persist = [this]() { return persistSettings(); },
          .activeProfileId = [this]() { return context.profileManager.activeProfile().id; },
          .playTestSound = [this]() { return playSettingsTestSound(); },
      });
  if (context.audioStartupApplyResult.status != audio::ApplyStatus::Applied) {
    setAudioStatus(audioApplyMessage(context.audioStartupApplyResult),
                   audioApplyColor(context.audioStartupApplyResult.status));
  }
}

Button *SettingsScene::makeAudioVideoSaveRetry(const LayoutMetrics &metrics) {
  audioVideoSaveRetry = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.audio_video.retry_save.label"), metrics.bodyTextSize + 2,
               app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE),
      app_theme::amber());
  audioVideoSaveRetry->setOnClickListener([this]() {
    if (!audioVideoSession || !audioVideoSession->hasPendingSave()) return;
    const bool saved = audioVideoSession->retrySave();
    const auto color = app_theme::sdl(saved ? app_theme::lime() : app_theme::coral());
    const auto message = saved ? i18n::message("settings.audio_video.saved.message")
                               : i18n::message("settings.audio_video.applied_unsaved.message");
    if (activeTab == SettingsTab::Audio) setAudioStatus(message, color);
    else setDisplayStatus(message, color);
    refreshAudioVideoControls();
  });
  syncAudioVideoSaveRetry();
  return audioVideoSaveRetry;
}

void SettingsScene::syncAudioVideoSaveRetry() {
  const bool pending = audioVideoSession && audioVideoSession->hasPendingSave();
  if (audioVideoSaveRetry) {
    audioVideoSaveRetry->setVisible(pending);
    audioVideoSaveRetry->setDisplay(pending ? YGDisplayFlex : YGDisplayNone);
  }
  if (pending) return;
  const auto warning = i18n::message("settings.audio_video.applied_unsaved.message");
  const auto saved = i18n::message("settings.audio_video.saved.message");
  if (audioStatusMessage == warning) setAudioStatus(saved, app_theme::sdl(app_theme::lime()));
  if (displayStatusMessage == warning) setDisplayStatus(saved, app_theme::sdl(app_theme::lime()));
}

View *SettingsScene::buildAudioTab(const LayoutMetrics &metrics) {
  ensureAudioVideoSession();
  auto *cardsColumn = makeAudioVideoCardsColumn(metrics);
  if (audioVideoSession == nullptr) {
    cardsColumn->addView(makeCard(
        metrics, i18n::message("settings.audio.audio.label"), i18n::message("settings.audio.still_initializing.message"),
        makeWrappedText(i18n::message("settings.audio.try_again_shortly.message"),
                        metrics.bodyTextSize, app_theme::textSecondary()),
        metrics.modeCardHeight, metrics.cardsWidth));
    return cardsColumn;
  }

  auto *volumeControls = new View();
  volumeControls->setFlexDirection(FlexDirection::Column);
  volumeControls->setGap(metrics.compact ? 14.0F : 18.0F);
  auto makeVolumeRow = [this, &metrics](const i18n::Text &label, VolumeMember member) {
    const auto adjust = [this, member](int delta) {
      const auto volumes = audio::VolumesFromSettings(context.settings.audioVideo.audio);
      commitVolumeInput(member, volumePercent(volumes.*member) + delta);
    };
    auto *group = new View();
    group->setFlexDirection(FlexDirection::Column);
    group->setGap(metrics.compact ? 7.0F : 9.0F);
    group->addView(
        makeText(label, metrics.bodyTextSize, app_theme::textSecondary()));
    auto *row = new View();
    row->setFlexDirection(FlexDirection::Row);
    row->setFlexWrap(YGWrapWrap);
    row->setGap(metrics.compact ? 8.0F : 10.0F);
    row->setAlignItems(YGAlignCenter);
    auto *minus =
        makeStepButton(metrics, metrics.offsetButtonWidthSmall, "-5");
    minus->setOnClickListener([adjust]() { adjust(-5); });
    row->addView(minus);
    auto *input = makeNumericInput(metrics);
    input->onEditingFinished([this, member](const std::string &text) {
      commitVolumeInput(member, player_settings::parseInteger(text));
    });
    volumeInputs.push_back({input, member});
    row->addView(makeInputFrame(metrics, input));
    auto *plus = makeStepButton(metrics, metrics.offsetButtonWidthSmall, "+5");
    plus->setOnClickListener([adjust]() { adjust(5); });
    row->addView(plus);
    group->addView(row);
    return group;
  };
  volumeControls->addView(makeVolumeRow(
      i18n::message("settings.audio.volume.master.label"), &audio::Volumes::master));
  volumeControls->addView(makeVolumeRow(
      i18n::message("settings.audio.volume.bgm.label"), &audio::Volumes::bgm));
  volumeControls->addView(makeVolumeRow(
      i18n::message("settings.audio.volume.keysound.label"), &audio::Volumes::keysound));
  volumeControls->addView(makeVolumeRow(
      i18n::message("settings.audio.volume.menu_sfx.label"), &audio::Volumes::menuSfx));
  volumeControls->addView(makeVolumeRow(
      i18n::message("settings.audio.volume.gameplay_sfx.label"), &audio::Volumes::gameplaySfx));
  cardsColumn->addView(makeCard(
      metrics, i18n::message("settings.audio.volume.label"), "",
      volumeControls, metrics.modeCardHeight, metrics.cardsWidth));

  auto *keysoundControls = new View();
  keysoundControls->setFlexDirection(FlexDirection::Column);
  keysoundControls->setGap(metrics.compact ? 12.0f : 16.0f);
  keysoundControls->setAlignItems(YGAlignFlexStart);
  keysoundControls->addView(makeEnumChoice(metrics, overlayPortal,
      context.settings.inputKeysoundEnabled, {true, false},
      [](bool input) { return i18n::message(input
          ? "settings.controls.keysound.input_trigger.label" : "settings.controls.keysound.auto_timed.label"); },
      [this](bool input) { context.settings.inputKeysoundEnabled = input; persistSettings(); }));
  cardsColumn->addView(makeCard(
      metrics, i18n::message("settings.timing.input_audio.label"),
      i18n::message("settings.timing.choose_hit_sounds.message"),
      keysoundControls, metrics.modeCardHeight, metrics.cardsWidth,
      context.settings.bluetoothAudioTimingActive()));

  auto *countInControls = new View();
  countInControls->setFlexDirection(FlexDirection::Column);
  countInControls->setGap(metrics.compact ? 12.0f : 16.0f);
  countInControls->setAlignItems(YGAlignFlexStart);
  prepMetronomeModeText =
      makeText("", metrics.bodyTextSize + 6, app_theme::textPrimary(),
               TextView::CENTER, TextView::MIDDLE);
  prepMetronomeModeButton =
      makeControlButton(metrics.actionButtonWidth, metrics.actionButtonHeight,
                        prepMetronomeModeText, true);
  prepMetronomeModeButton->setOnClickListener([this]() {
    context.settings.prepMetronomeEnabled =
        !context.settings.prepMetronomeEnabled;
    persistSettings();
  });
  countInControls->addView(prepMetronomeModeButton);
  countInControls->addView(makeWrappedText(
      i18n::message("settings.controls.prep_metronome.max_duration.label"),
      metrics.bodyTextSize, app_theme::textSecondary()));
  prepMetronomeMaxDurationInput = makeNumericInput(metrics);
  prepMetronomeMaxDurationInput->setEditingText(std::to_string(
      context.settings.prepMetronomeMaxDurationMilliseconds));
  prepMetronomeMaxDurationInput->onEditingFinished([this](const std::string &text) {
    context.settings.prepMetronomeMaxDurationMilliseconds = std::max(0,
        player_settings::parseInteger(text).value_or(
            context.settings.prepMetronomeMaxDurationMilliseconds));
    prepMetronomeMaxDurationInput->setEditingText(std::to_string(
        context.settings.prepMetronomeMaxDurationMilliseconds));
    persistSettings();
  });
  countInControls->addView(makeInputFrame(metrics, prepMetronomeMaxDurationInput));
  countInControls->addView(makeWrappedText(
      i18n::message("settings.controls.prep_metronome.max_duration.message"),
      metrics.smallTextSize, app_theme::textSecondary()));
  cardsColumn->addView(makeCard(
      metrics, i18n::message("settings.audio.count_in.label"), i18n::message("settings.audio.count_in.message"),
      countInControls, metrics.modeCardHeight, metrics.cardsWidth));

  const auto model = BuildAudioControlModel(
      audioDraft, context.audioDeviceManager.capabilities(),
      context.applicationAudio.runtimeState());

  auto *streamControls = new View();
  streamControls->setFlexDirection(FlexDirection::Column);
  streamControls->setGap(metrics.compact ? 14.0F : 18.0F);

  const auto applyMonoAudio = [this](bool enabled) {
    const auto result = audioVideoSession->applyMonoAudio(enabled);
    if (!result.message.empty()) setAudioStatus(result.message, app_theme::sdl(app_theme::coral()));
    syncAudioVideoSaveRetry();
    audioDraft.monoAudio = context.settings.audioVideo.audio.monoAudio;
  };
  streamControls->addView(makeGameplaySkinChoiceRow(
      metrics, overlayPortal, i18n::message("settings.audio.mono.label"), true,
      {{.label = i18n::message("settings.audio.mono.off.label"),
        .selected = !context.settings.audioVideo.audio.monoAudio,
        .action = [applyMonoAudio] { applyMonoAudio(false); }},
       {.label = i18n::message("settings.audio.mono.on.label"),
        .selected = context.settings.audioVideo.audio.monoAudio,
        .action = [applyMonoAudio] { applyMonoAudio(true); }}}, true));
  streamControls->addView(makeWrappedText(
      i18n::message("settings.audio.mono.description"), metrics.smallTextSize,
      app_theme::textSecondary()));

  auto closeOtherAudioDropdowns = [this](int openIndex, bool open) {
    audioDeviceDropdownOpen = open && openIndex == 0;
    audioSampleRateDropdownOpen = open && openIndex == 1;
    audioBufferDropdownOpen = open && openIndex == 2;
    refreshAudioVideoControls();
  };

  audioDeviceDropdown =
      new DropdownView({
                           .onOpenChanged =
                               [closeOtherAudioDropdowns](bool open) {
                                 closeOtherAudioDropdowns(0, open);
                               },
                           .onOptionSelected =
                               [this](const std::string &id) {
                                 audioDraft.outputDeviceId = id;
                                 audioDraft.requestedSampleRate = 0;
                                 audioDraft.requestedBufferFrames = 0;
                                 audioDeviceDropdownOpen = false;
                                 refreshAudioVideoControls();
                               },
                       },
                       overlayPortal);
  audioSampleRateDropdown =
      new DropdownView({
                           .onOpenChanged =
                               [closeOtherAudioDropdowns](bool open) {
                                 closeOtherAudioDropdowns(1, open);
                               },
                           .onOptionSelected =
                               [this](const std::string &id) {
                                 audioDraft.requestedSampleRate =
                                     player_settings::parseInteger<std::uint32_t>(id).value_or(0);
                                 audioSampleRateDropdownOpen = false;
                                 refreshAudioVideoControls();
                               },
                       },
                       overlayPortal);
  audioBufferDropdown =
      new DropdownView({
                           .onOpenChanged =
                               [closeOtherAudioDropdowns](bool open) {
                                 closeOtherAudioDropdowns(2, open);
                               },
                           .onOptionSelected =
                               [this](const std::string &id) {
                                 audioDraft.requestedBufferFrames =
                                     player_settings::parseInteger<std::uint32_t>(id).value_or(0);
                                 audioBufferDropdownOpen = false;
                                 refreshAudioVideoControls();
                               },
                       },
                       overlayPortal);

  const float dropdownWidth = static_cast<float>(
      std::max(260, metrics.cardsWidth - metrics.cardPadding * 2));
  refreshDropdown(audioDeviceDropdown, model.devices, audioDeviceDropdownOpen,
                  i18n::message("settings.audio.output.label"), dropdownWidth);
  refreshDropdown(audioSampleRateDropdown, model.sampleRates,
                  audioSampleRateDropdownOpen, i18n::message("settings.audio.rate.label"), dropdownWidth);
  refreshDropdown(audioBufferDropdown, model.bufferFrames,
                  audioBufferDropdownOpen, i18n::message("settings.audio.buffer.label"), dropdownWidth);
  streamControls->addView(makeChoiceField(metrics, i18n::message("settings.audio.output_device.label"),
                                          audioDeviceDropdown,
                                          model.devices.explanation));
  streamControls->addView(makeChoiceField(metrics, i18n::message("settings.audio.sample_rate.label"),
                                          audioSampleRateDropdown,
                                          model.sampleRates.explanation));
  streamControls->addView(makeChoiceField(metrics, i18n::message("settings.audio.buffer_size.label"),
                                          audioBufferDropdown,
                                          model.bufferFrames.explanation));

  if (model.devices.enabled || model.sampleRates.enabled ||
      model.bufferFrames.enabled) {
    auto *applyButton = makeAccentButton(
        metrics.actionButtonWidth, metrics.actionButtonHeight,
        makeText(i18n::message("settings.audio.apply.label"), metrics.bodyTextSize + 2,
                 app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE),
        app_theme::cyan());
    applyButton->setOnClickListener([this]() { applyAudioStreamDraft(); });
    streamControls->addView(applyButton);
  }
  cardsColumn->addView(makeCard(
      metrics, i18n::message("settings.audio.audio_output.label"), i18n::message("settings.audio.choose_output_latency.message"),
      streamControls, metrics.modeCardHeight, metrics.cardsWidth));

  auto *diagnostics = new View();
  diagnostics->setFlexDirection(FlexDirection::Column);
  diagnostics->setGap(metrics.compact ? 12.0F : 16.0F);
  audioEffectiveText =
      makeWrappedText("", metrics.bodyTextSize, app_theme::textSecondary());
  diagnostics->addView(audioEffectiveText);
  auto *testSoundButton = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.audio.test_sound.label"), metrics.bodyTextSize + 2,
               app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE),
      app_theme::lime());
  testSoundButton->setOnClickListener([this]() {
    const bool played =
        audioVideoSession != nullptr && audioVideoSession->playTestSound();
    setAudioStatus(played ? i18n::message("settings.audio.sound_played.message") : i18n::message("settings.audio.could_not_play_sound.message"),
                   played ? app_theme::sdl(app_theme::lime())
                          : app_theme::sdl(app_theme::coral()));
  });
  diagnostics->addView(testSoundButton);
  audioStatusText =
      makeWrappedText("", metrics.bodyTextSize, app_theme::textSecondary());
  diagnostics->addView(audioStatusText);
  diagnostics->addView(makeAudioVideoSaveRetry(metrics));
  cardsColumn->addView(makeCard(
      metrics, i18n::message("settings.audio.current_audio.label"), "",
      diagnostics, metrics.modeCardHeight, metrics.cardsWidth));

  refreshAudioVideoControls();
  return cardsColumn;
}

View *SettingsScene::buildDisplayTab(const LayoutMetrics &metrics) {
  ensureAudioVideoSession();
  auto *cardsColumn = makeAudioVideoCardsColumn(metrics);
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR || TARGET_OS_ANDROID
  std::vector<GameplaySkinChoiceButton> orientations;
  for (const auto &[mode, label] : {
           std::pair{screen_orientation::Mode::Auto, "settings.display.orientation_auto.label"},
           std::pair{screen_orientation::Mode::Landscape, "settings.display.orientation_landscape.label"},
           std::pair{screen_orientation::Mode::Portrait, "settings.display.orientation_portrait.label"}}) {
    orientations.push_back({.label = i18n::message(label),
        .selected = context.settings.screenOrientation == mode,
        .action = [this, mode] {
      context.settings.screenOrientation = mode;
      persistSettings();
      // Rebuild on the next update, after this button's callback returns.
      lastLayoutWidth = -1;
    }});
  }
  auto *orientationControls = makeGameplaySkinChoiceRow(metrics, overlayPortal, "", true,
                                                        std::move(orientations));
  cardsColumn->addView(makeCard(
      metrics, i18n::message("settings.display.orientation.label"),
      i18n::message("settings.display.orientation_help.message"),
      orientationControls, metrics.modeCardHeight, metrics.cardsWidth));
#endif
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  const auto applyMetalDisplayLink = [this](bool enabled) {
    context.settings.iosMetalDisplayLink = enabled;
    persistSettings();
  };
  auto *metalDisplayLinkControl = makeGameplaySkinChoiceRow(
      metrics, overlayPortal, "", true,
      {{.label = i18n::message("settings.audio_video.off.label"),
        .selected = !context.settings.iosMetalDisplayLink,
        .action = [applyMetalDisplayLink] { applyMetalDisplayLink(false); }},
       {.label = i18n::message("settings.audio_video.on.label"),
        .selected = context.settings.iosMetalDisplayLink,
        .action = [applyMetalDisplayLink] { applyMetalDisplayLink(true); }}}, true);
  cardsColumn->addView(makeCard(
      metrics, i18n::message("settings.display.metal_display_link.label"),
      i18n::message("settings.display.metal_display_link.description"),
      metalDisplayLinkControl, metrics.modeCardHeight, metrics.cardsWidth));
#endif
  if (audioVideoSession == nullptr ||
      context.displaySettingsManager == nullptr) {
    cardsColumn->addView(makeCard(
        metrics, i18n::message("settings.display.display.label"), i18n::message("settings.display.still_initializing.message"),
        makeWrappedText(i18n::message("settings.display.try_again_shortly.message"),
                        metrics.bodyTextSize, app_theme::textSecondary()),
        metrics.modeCardHeight, metrics.cardsWidth));
    return cardsColumn;
  }

  refreshFixedDisplayGeometry(displayDraft, context.displayBackend.get());
  const auto model = BuildDisplayControlModel(
      displayDraft, context.displaySettingsManager->capabilities());
  auto *controls = new View();
  controls->setFlexDirection(FlexDirection::Column);
  controls->setGap(metrics.compact ? 14.0F : 18.0F);

  auto closeOtherDisplayDropdowns = [this](int openIndex, bool open) {
    displayModeDropdownOpen = open && openIndex == 0;
    displayIndexDropdownOpen = open && openIndex == 1;
    displayResolutionDropdownOpen = open && openIndex == 2;
    displayVsyncDropdownOpen = open && openIndex == 3;
    displayFrameCapDropdownOpen = open && openIndex == 4;
    displayAntiAliasingDropdownOpen = open && openIndex == 5;
    refreshAudioVideoControls();
  };

  displayModeDropdown = new ChoiceControlView([this](const std::string &id) {
    displayDraft.mode = parseDisplayMode(id);
    refreshAudioVideoControls();
    return true;
  }, overlayPortal, metrics.smallTextSize, metrics.actionButtonHeight);
  displayIndexDropdown = new DropdownView(
      {
          .onOpenChanged =
              [closeOtherDisplayDropdowns](bool open) {
                closeOtherDisplayDropdowns(1, open);
              },
          .onOptionSelected =
              [this](const std::string &id) {
                displayDraft.displayIndex =
                    player_settings::parseInteger(id).value_or(displayDraft.displayIndex);
                if (context.displaySettingsManager != nullptr) {
                  const auto capabilities =
                      context.displaySettingsManager->capabilities();
                  const auto selected = std::ranges::find_if(
                      capabilities.displays,
                      [this](const display::DisplayInfo &entry) {
                        return entry.index == displayDraft.displayIndex;
                      });
                  if (selected != capabilities.displays.end() &&
                      !selected->resolutions.empty()) {
                    displayDraft.width = selected->resolutions.front().width;
                    displayDraft.height = selected->resolutions.front().height;
                  }
                }
                displayIndexDropdownOpen = false;
                refreshAudioVideoControls();
              },
      },
      overlayPortal);
  displayResolutionDropdown = new DropdownView(
      {
          .onOpenChanged =
              [closeOtherDisplayDropdowns](bool open) {
                closeOtherDisplayDropdowns(2, open);
              },
          .onOptionSelected =
              [this](const std::string &id) {
                parseResolution(id, displayDraft.width, displayDraft.height);
                displayResolutionDropdownOpen = false;
                refreshAudioVideoControls();
              },
      },
      overlayPortal);
  displayVsyncDropdown = new ChoiceControlView([this](const std::string &id) {
    displayDraft.vsync = id == "on";
    refreshAudioVideoControls();
    return true;
  }, overlayPortal, metrics.smallTextSize, metrics.actionButtonHeight, true);
  displayFrameCapDropdown =
      new DropdownView({
                           .onOpenChanged =
                               [closeOtherDisplayDropdowns](bool open) {
                                 closeOtherDisplayDropdowns(4, open);
                               },
                           .onOptionSelected =
                               [this](const std::string &id) {
                                 displayDraft.frameCap = player_settings::parseInteger<std::uint32_t>(id).value_or(0);
                                 displayFrameCapDropdownOpen = false;
                                 refreshAudioVideoControls();
                               },
                       },
                       overlayPortal);

  displayAntiAliasingDropdown = new DropdownView(
      {.onOpenChanged = [closeOtherDisplayDropdowns](bool open) {
         closeOtherDisplayDropdowns(5, open);
       },
       .onOptionSelected = [this](const std::string &id) {
         displayDraft.msaaSamples = player_settings::parseInteger(id).value_or(-1);
         displayAntiAliasingDropdownOpen = false;
         refreshAudioVideoControls();
       }},
      overlayPortal);

  const float dropdownWidth = static_cast<float>(
      std::max(260, metrics.cardsWidth - metrics.cardPadding * 2));
  refreshDropdown(displayModeDropdown, model.modes, displayModeDropdownOpen,
                  i18n::message("settings.display.mode.label"), dropdownWidth);
  refreshDropdown(displayIndexDropdown, model.displays,
                  displayIndexDropdownOpen, i18n::message("settings.display.display.label"), dropdownWidth);
  refreshDropdown(displayResolutionDropdown, model.resolutions,
                  displayResolutionDropdownOpen, i18n::message("settings.display.resolution.label"), dropdownWidth);
  refreshDropdown(displayVsyncDropdown, model.vsync, displayVsyncDropdownOpen,
                  "VSync", dropdownWidth);
  refreshDropdown(displayFrameCapDropdown, model.frameCaps,
                  displayFrameCapDropdownOpen, i18n::message("settings.display.frame_cap.label"), dropdownWidth);

  refreshDropdown(displayAntiAliasingDropdown, model.antiAliasing,
                  displayAntiAliasingDropdownOpen,
                  i18n::message("settings.display.anti_aliasing.label"), dropdownWidth);

  controls->addView(makeChoiceField(metrics, i18n::message("settings.display.window_mode.label"), displayModeDropdown,
                                    model.modes.explanation));
  controls->addView(makeChoiceField(metrics, i18n::message("settings.display.display.label"), displayIndexDropdown,
                                    model.displays.explanation));
  controls->addView(makeChoiceField(metrics, i18n::message("settings.display.resolution.label"),
                                    displayResolutionDropdown,
                                    model.resolutions.explanation));
  controls->addView(makeChoiceField(
      metrics, i18n::message("settings.display.vertical_sync.label"), displayVsyncDropdown, model.vsync.explanation));
  controls->addView(makeChoiceField(metrics, i18n::message("settings.display.frame_cap.label"),
                                    displayFrameCapDropdown,
                                    model.frameCaps.explanation));

  controls->addView(makeChoiceField(
      metrics, i18n::message("settings.display.anti_aliasing.label"),
      displayAntiAliasingDropdown, model.antiAliasing.explanation));

  auto *applyButton = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.display.apply.label"), metrics.bodyTextSize + 2,
               app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE),
      app_theme::cyan());
  applyButton->setOnClickListener([this]() { applyDisplayDraft(); });
  controls->addView(applyButton);
  displayStatusText =
      makeWrappedText("", metrics.bodyTextSize, app_theme::textSecondary());
  controls->addView(displayStatusText);
  controls->addView(makeAudioVideoSaveRetry(metrics));

  cardsColumn->addView(makeCard(
      metrics, i18n::message("settings.display.display.label"), i18n::message("settings.display.changes_preview_15_seconds.message"),
      controls, metrics.modeCardHeight, metrics.cardsWidth));
  refreshAudioVideoControls();
  return cardsColumn;
}

void SettingsScene::buildDisplayPreviewOverlay(const LayoutMetrics &metrics) {
  displayPreviewOverlayRoot = new BlockingOverlayView(
      0, 0, rendering::window_width, rendering::window_height);
  displayPreviewOverlayRoot->setPositionType(YGPositionTypeAbsolute);
  displayPreviewOverlayRoot->setPosition(Edge::Left, 0);
  displayPreviewOverlayRoot->setPosition(Edge::Top, 0);
  displayPreviewOverlayRoot->setZIndex(1100);
  displayPreviewOverlayRoot->setFlexDirection(FlexDirection::Column);
  displayPreviewOverlayRoot->setAlignItems(YGAlignCenter);
  displayPreviewOverlayRoot->setJustifyContent(YGJustifyCenter);
  displayPreviewOverlayRoot->setThemedBackgroundColor(app_theme::scrim);

  auto *panel = new View();
  panel->setWidth(static_cast<float>(std::min(
      metrics.compact ? 620 : 760, std::max(280, metrics.contentWidth - 32))));
  panel->setMinHeight(static_cast<float>(metrics.compact ? 300 : 340));
  panel->setFlexDirection(FlexDirection::Column);
  panel->setAlignItems(YGAlignStretch);
  panel->setGap(metrics.compact ? 14.0F : 18.0F);
  panel->setPadding(Edge::All, static_cast<float>(metrics.cardPadding));
  panel->setThemedBackgroundColor(app_theme::panelStrong);
  panel->setCornerRadius(app_theme::panelRadius());
  panel->setThemedBorderColor(app_theme::hairline);
  panel->setBorderWidth(1);
  panel->addView(makeHeading(i18n::message("settings.display.keep_display_changes.label"), metrics.sectionTitleSize));
  displayPreviewCountdownText =
      makeWrappedText(i18n::message("settings.display.reverting_in_15_seconds.label"), metrics.bodyTextSize + 4,
                      app_theme::amber(), TextView::CENTER);
  panel->addView(displayPreviewCountdownText);
  displayPreviewStatusText =
      makeWrappedText("", metrics.bodyTextSize, app_theme::textSecondary());
  panel->addView(displayPreviewStatusText);

  auto *actions = new View();
  actions->setFlexDirection(FlexDirection::Row);
  actions->setFlexWrap(YGWrapWrap);
  actions->setGap(metrics.compact ? 10.0F : 14.0F);
  actions->setJustifyContent(YGJustifyCenter);
  auto *revertButton = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.display.revert.label"), metrics.bodyTextSize + 2, app_theme::textPrimary(),
               TextView::CENTER, TextView::MIDDLE),
      app_theme::coral());
  revertButton->setOnClickListener([this]() { revertDisplayPreview(); });
  revertButton->setBackAction();
  actions->addView(revertButton);
  displayPreviewKeepButton = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.display.keep.label"), metrics.bodyTextSize + 2, app_theme::textPrimary(),
               TextView::CENTER, TextView::MIDDLE),
      app_theme::lime());
  displayPreviewKeepButton->setOnClickListener(
      [this]() { keepDisplayPreview(); });
  actions->addView(displayPreviewKeepButton);
  panel->addView(actions);
  displayPreviewOverlayRoot->addView(panel);
  rootLayout->addView(displayPreviewOverlayRoot);
  updateDisplayPreviewUi();
}

void SettingsScene::refreshAudioDiagnostics(bool force) {
  if (audioEffectiveText == nullptr) return;
  const auto state = context.applicationAudio.runtimeState();
  if (!force && displayedAudioState &&
      displayedAudioState->request == state.request &&
      displayedAudioState->effectiveSampleRate == state.effectiveSampleRate &&
      displayedAudioState->effectiveBufferFrames == state.effectiveBufferFrames &&
      displayedAudioState->effectiveCallbackSampleRate == state.effectiveCallbackSampleRate &&
      displayedAudioState->effectiveLatencyMs == state.effectiveLatencyMs) return;
  displayedAudioState = state;
  const auto audioModel = BuildAudioControlModel(
      audioDraft, context.audioDeviceManager.capabilities(), state);
  if (audioEffectiveText != nullptr) {
    std::ostringstream text;
    text << i18n::tr("settings.audio.output.prefix") << audioModel.effectiveDeviceLabel << "\n";
    text << i18n::tr(context.settings.bluetoothAudioTimingActive()
        ? "settings.audio.timing_profile.bluetooth" : "settings.audio.timing_profile.other") << "\n";
    if (audioModel.effectiveSampleRate > 0) {
      text << i18n::format("settings.audio.format.message",
                           {{"rate", std::to_string(audioModel.effectiveSampleRate)}});
    } else {
      text << i18n::tr("settings.audio.format_unavailable.message");
    }
    text << "\n" << i18n::tr("settings.audio.callback.prefix");
    if (audioModel.effectiveCallbackPeriodMs > 0.0) {
      text << i18n::format("settings.audio_video.buffer_frames.value",
                           {{"value", std::to_string(audioModel.effectiveBufferFrames)}})
           << " · " << std::fixed << std::setprecision(2)
           << audioModel.effectiveCallbackPeriodMs << " ms";
    } else {
      text << i18n::tr("settings.audio.unknown.label");
    }
    text << "\n" << i18n::tr("settings.audio.latency.prefix");
    if (audioModel.effectiveLatencyMs > 0.0) {
      text << std::fixed << std::setprecision(2)
           << audioModel.effectiveLatencyMs << " ms";
    } else {
      text << i18n::tr("settings.audio.unknown.label");
    }
    audioEffectiveText->setText(text.str());
  }
  if (rootLayout != nullptr) rootLayout->applyYogaLayout();
  if (scrollView != nullptr) scrollView->refreshContentLayout();
}

void SettingsScene::refreshAudioVideoControls(bool syncInputs) {
  if (audioVideoSession == nullptr) {
    return;
  }
  syncAudioVideoSaveRetry();
  const auto audioModel = BuildAudioControlModel(
      audioDraft, context.audioDeviceManager.capabilities(),
      context.applicationAudio.runtimeState());
  LayoutMetrics metrics = resolveLayoutMetrics();
  const int tabColumnWidth = std::min(
      metrics.contentWidth,
      metrics.compact ? std::clamp(metrics.contentWidth / 4, 150, 190)
                      : std::clamp(metrics.contentWidth / 6, 220, 280));
  const int scrollRightPadding = metrics.compact ? 12 : 16;
  const int cardsWidth = std::max(0, metrics.contentWidth - tabColumnWidth -
                                         metrics.bodyGap - scrollRightPadding);
  const float dropdownWidth =
      static_cast<float>(std::max(260, cardsWidth - metrics.cardPadding * 2));
  if (syncInputs) {
    refreshDropdown(audioDeviceDropdown, audioModel.devices,
                    audioDeviceDropdownOpen, i18n::message("settings.audio.output.label"), dropdownWidth);
    refreshDropdown(audioSampleRateDropdown, audioModel.sampleRates,
                    audioSampleRateDropdownOpen, i18n::message("settings.audio.rate.label"), dropdownWidth);
    refreshDropdown(audioBufferDropdown, audioModel.bufferFrames,
                    audioBufferDropdownOpen, i18n::message("settings.audio.buffer.label"), dropdownWidth);
  }

  refreshAudioDiagnostics(true);
  if (syncInputs) {
    syncVolumeInputText(false);
  }
  if (audioStatusText != nullptr) {
    audioStatusText->setLocalizedText(audioStatusMessage);
    audioStatusText->setColor(audioStatusColor);
  }

  if (syncInputs && context.displaySettingsManager != nullptr) {
    refreshFixedDisplayGeometry(displayDraft, context.displayBackend.get());
    const auto displayModel = BuildDisplayControlModel(
        displayDraft, context.displaySettingsManager->capabilities());
    refreshDropdown(displayModeDropdown, displayModel.modes,
                    displayModeDropdownOpen, i18n::message("settings.audio.mode.label"), dropdownWidth);
    refreshDropdown(displayIndexDropdown, displayModel.displays,
                    displayIndexDropdownOpen, i18n::message("settings.audio.display.label"), dropdownWidth);
    refreshDropdown(displayResolutionDropdown, displayModel.resolutions,
                    displayResolutionDropdownOpen, i18n::message("settings.audio.resolution.label"), dropdownWidth);
    refreshDropdown(displayVsyncDropdown, displayModel.vsync,
                    displayVsyncDropdownOpen, "VSync", dropdownWidth);
    refreshDropdown(displayAntiAliasingDropdown, displayModel.antiAliasing,
                    displayAntiAliasingDropdownOpen,
                    i18n::message("settings.display.anti_aliasing.label"), dropdownWidth);
    refreshDropdown(displayFrameCapDropdown, displayModel.frameCaps,
                    displayFrameCapDropdownOpen, i18n::message("settings.audio.frame_cap.label"), dropdownWidth);
  }
  if (displayStatusText != nullptr) {
    displayStatusText->setLocalizedText(displayStatusMessage);
    displayStatusText->setColor(displayStatusColor);
  }
  if (rootLayout != nullptr) {
    rootLayout->applyYogaLayout();
  }
  if (scrollView != nullptr) {
    scrollView->refreshContentLayout();
  }
}

void SettingsScene::updateDisplayPreviewUi() {
  if (displayPreviewOverlayRoot == nullptr) {
    return;
  }
  const bool visible =
      audioVideoSession != nullptr && audioVideoSession->hasDisplayPreview();
  displayPreviewOverlayRoot->setVisible(visible);
  if (!visible) {
    return;
  }
  const bool confirmable =
      audioVideoSession->displayPreviewCandidate().has_value();
  if (displayPreviewKeepButton != nullptr) {
    displayPreviewKeepButton->setVisible(confirmable);
  }
  const int seconds = audioVideoSession->displayPreviewSecondsRemaining(
      std::chrono::steady_clock::now());
  if (displayPreviewCountdownText != nullptr) {
    displayPreviewCountdownText->setLocalizedText(
        confirmable ? i18n::message(seconds == 1 ? "settings.display.preview.countdown.one"
                                                 : "settings.display.preview.countdown.other",
                                   {{"seconds", std::to_string(seconds)}})
                    : i18n::message("settings.display.restoring_previous_display_settings.progress"));
  }
}

void SettingsScene::applyAudioStreamDraft() {
  if (audioVideoSession == nullptr) {
    return;
  }
  const auto result = audioVideoSession->applyStreamIntent(audioDraft);
  setAudioStatus(audioApplyMessage(result), audioApplyColor(result.status));
  if (result.status == audio::ApplyStatus::Applied) {
    context.audioStartupApplyResult = result;
    audioDraft = context.settings.audioVideo.audio;
  }
  refreshAudioVideoControls();
}

void SettingsScene::resetDisplayDraft() {
  displayDraft = context.settings.audioVideo.video;
  syncDisplayGeometry();
}

void SettingsScene::syncDisplayGeometry() {
  const auto &manager = context.displaySettingsManager;
  displayRevision = manager ? manager->displayRevision() : 0;
  if (displayRevision != 0) {
    const auto current = manager->captureEffectiveSettings();
    displayDraft.displayIndex = current.displayIndex;
    displayDraft.mode = current.mode;
    displayDraft.width = current.width;
    displayDraft.height = current.height;
  }
}

bool SettingsScene::refreshConnectedDisplays() {
  if (!context.displaySettingsManager ||
      displayRevision == context.displaySettingsManager->displayRevision() ||
      context.displaySettingsManager->hasPendingPreview()) {
    return false;
  }
  syncDisplayGeometry();
  displayIndexDropdownOpen = false;
  displayResolutionDropdownOpen = false;
  refreshAudioVideoControls();
  return true;
}

void SettingsScene::applyDisplayDraft() {
  if (audioVideoSession == nullptr || refreshConnectedDisplays()) {
    return;
  }
  refreshFixedDisplayGeometry(displayDraft, context.displayBackend.get());
  const auto result = audioVideoSession->beginDisplayPreview(
      displayDraft, std::chrono::steady_clock::now());
  setDisplayStatus(displayApplyMessage(result),
                   displayApplyColor(result.status));
  if (result.status == display::ApplyStatus::Applied) {
    resetDisplayDraft();
  }
  updateDisplayPreviewUi();
  refreshAudioVideoControls();
}

void SettingsScene::settleDisplayPreview(const display::ApplyResult &result) {
  setDisplayStatus(displayApplyMessage(result), displayApplyColor(result.status));
  if (audioVideoSession->hasDisplayPreview()) return;
  resetDisplayDraft();
  if (result.status == display::ApplyStatus::FailedUnrecoverable) {
    // The old intent stays on disk even when the backend could not restore it.
    displayDraft = result.effective;
  }
  refreshAudioVideoControls();
}

void SettingsScene::keepDisplayPreview() {
  if (audioVideoSession == nullptr) return;
  settleDisplayPreview(audioVideoSession->keepDisplayPreview());
  updateDisplayPreviewUi();
}

void SettingsScene::revertDisplayPreview() {
  if (audioVideoSession == nullptr) return;
  settleDisplayPreview(audioVideoSession->revertDisplayPreview());
  updateDisplayPreviewUi();
}

void SettingsScene::cancelDisplayPreviewForTabExit() {
  if (audioVideoSession == nullptr || !audioVideoSession->hasDisplayPreview()) {
    return;
  }
  settleDisplayPreview(audioVideoSession->leaveDisplayTab());
  updateDisplayPreviewUi();
}

void SettingsScene::setAudioStatus(const i18n::Text &message,
                                   const SDL_Color &color) {
  audioStatusMessage = message;
  audioStatusColor = message == i18n::message("settings.audio_video.applied_unsaved.message")
                         ? app_theme::sdl(app_theme::coral()) : color;
  if (audioStatusText != nullptr) {
    audioStatusText->setLocalizedText(message);
    audioStatusText->setColor(audioStatusColor);
  }
}

void SettingsScene::setDisplayStatus(const i18n::Text &message,
                                     const SDL_Color &color) {
  displayStatusMessage = message;
  displayStatusColor = message == i18n::message("settings.audio_video.applied_unsaved.message")
                           ? app_theme::sdl(app_theme::coral()) : color;
  if (displayStatusText != nullptr) {
    displayStatusText->setLocalizedText(message);
    displayStatusText->setColor(displayStatusColor);
  }
  if (displayPreviewStatusText != nullptr && !message.empty()) {
    displayPreviewStatusText->setLocalizedText(message);
  }
}

void SettingsScene::syncVolumeInputText(bool force) {
  const auto volumes = audio::VolumesFromSettings(context.settings.audioVideo.audio);
  for (const auto &[input, member] : volumeInputs) {
    if (force || !input->getSelected()) {
      input->setEditingText(std::to_string(volumePercent(volumes.*member)));
    }
  }
}

void SettingsScene::commitVolumeInput(VolumeMember member, std::optional<int> percent) {
  if (!audioVideoSession) return;
  auto volumes = audio::VolumesFromSettings(context.settings.audioVideo.audio);
  if (percent && *percent != volumePercent(volumes.*member)) {
    // Volumes apply immediately. Keep the pending device, rate and buffer
    // in audioDraft until the player applies those stream changes.
    volumes.*member = static_cast<float>(std::clamp(*percent, 0, 100)) / 100.0F;
    const auto result = audioVideoSession->applyVolumes(
        volumes.master, volumes.bgm, volumes.keysound, volumes.menuSfx, volumes.gameplaySfx);
    if (result.status != audio::ApplyStatus::Applied || !result.message.empty()) {
      setAudioStatus(audioApplyMessage(result), audioApplyColor(result.status));
    }
  }
  syncVolumeInputText(true);
  refreshAudioVideoControls();
}

bool SettingsScene::playSettingsTestSound() {
  auto &runtime = context.systemAudio();
  return PlaySettingsTestSound(
      {.loadGeneratedSound =
           [&](const path_t &key, std::vector<short> pcm, int channels,
               int sampleRate) {
             return runtime.loadGeneratedSound(key, std::move(pcm), channels,
                                               sampleRate);
           },
       .playSound =
           [&](const path_t &key) {
             return runtime.playSound(
                 key, audioBusForJukeboxSource(
                          JukeboxAudioSource::SettingsTestTone),
                 0, audio::EffectiveGain(
                        audio::Bus::Keysound,
                        audio::VolumesFromSettings(
                            context.settings.audioVideo.audio)));
           }});
}
