#include "../platform/SDLMainThread.h"
#include "../GameplayKeyMode.h"
#include "../i18n/Localization.h"
#include "SettingsSceneShared.h"
#include "../settings/NumericInput.h"

#include "SettingsSceneInputActions.h"
#include "SettingsSceneInputLayout.h"
#include "../input/InputCaptureController.h"
#include "../input/InputBindingDirection.h"
#include "../view/BlockingOverlayView.h"
#include "../view/DropdownView.h"
#include "VirtualControllerEditorView.h"
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
#include "../iOSNatives.hpp"
#endif

#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_touch.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string_view>
#include <utility>

using namespace settings_scene;

namespace {

constexpr std::string_view kBlankStableIdFilter = "\x1fmissing-stable-id";

i18n::Text virtualControlLabel(int index) {
  switch (index) {
  case input::VirtualControllerConfig::kScratchControl:
    return i18n::message("settings.input.side_taps_scratch.label");
  case input::VirtualControllerConfig::kStartControl:
    return i18n::message("settings.input.start.label");
  case input::VirtualControllerConfig::kSelectControl:
    return i18n::message("settings.input.select.label");
  default:
    return i18n::message("settings.input.virtual_controller.key", {{"number", std::to_string(index + 1)}});
  }
}

std::vector<DropdownView::Option> virtualControlOptions(
    const input::VirtualControllerConfig &config, int keyMode) {
  std::vector<DropdownView::Option> options;
  const auto layout = gameplay::makeVirtualControllerLayout(config, keyMode, {0, 0, 1000, 600});
  for (const auto &element : layout.elements) {
    const int index = element.configIndex();
    options.push_back({.id = std::to_string(index), .label = virtualControlLabel(index)});
  }
  return options;
}

View *makeInputCardsColumn(const LayoutMetrics &metrics) {
  auto *column = new View();
  column->setFlexDirection(FlexDirection::Column);
  column->setGap(static_cast<float>(metrics.secondaryGap));
  column->setWidth(static_cast<float>(metrics.cardsWidth));
  return column;
}

std::string directionLabel(input::ControlDirection direction) {
  switch (direction) {
  case input::ControlDirection::Any:
    return {};
  case input::ControlDirection::Negative:
    return "-";
  case input::ControlDirection::Positive:
    return "+";
  case input::ControlDirection::Up:
    return "up";
  case input::ControlDirection::Right:
    return "right";
  case input::ControlDirection::Down:
    return "down";
  case input::ControlDirection::Left:
    return "left";
  }
  return {};
}

i18n::Text controlLabel(const input::PhysicalControl &control) {
  i18n::Text controlName;
  switch (control.kind) {
  case input::ControlKind::Key: {
    const char *name = SDL_GetScancodeName(
        static_cast<SDL_Scancode>(std::max(0, control.index)));
    controlName = name != nullptr && *name != '\0'
                      ? std::string(name)
                      : i18n::message("settings.input.control.number",
                            {{"kind", i18n::message("settings.input.scancode.prefix")},
                             {"number", std::to_string(control.index)}});
    break;
  }
  case input::ControlKind::Button:
    controlName = i18n::message("settings.input.control.number",
                            {{"kind", i18n::message("settings.input.button.prefix")},
                             {"number", std::to_string(control.index)}});
    break;
  case input::ControlKind::Axis:
    return axisControlLabel(control.deviceClass, control.index,
                            control.direction);
  case input::ControlKind::Hat:
    controlName = i18n::message("settings.input.control.number",
                            {{"kind", i18n::message("settings.input.hat.prefix")},
                             {"number", std::to_string(control.index)}});
    break;
  case input::ControlKind::TouchRegion:
    controlName = i18n::message("settings.input.control.number",
                            {{"kind", i18n::message("settings.input.touch_region.prefix")},
                             {"number", std::to_string(control.index)}});
    break;
  case input::ControlKind::MidiNote:
    controlName = i18n::message("settings.input.control.channel",
                          {{"kind", i18n::message("settings.input.note_ch.prefix")},
                           {"channel", std::to_string(control.index / 128 + 1)},
                           {"number", std::to_string(control.index % 128)}});
    break;
  case input::ControlKind::MidiControl:
    controlName = i18n::message("settings.input.control.channel",
                          {{"kind", i18n::message("settings.input.cc_ch.prefix")},
                           {"channel", std::to_string(control.index / 128 + 1)},
                           {"number", std::to_string(control.index % 128)}});
    break;
  }
  const std::string direction = directionLabel(control.direction);
  if (!direction.empty()) {
    return i18n::message("settings.input.control.direction",
                         {{"control", controlName}, {"direction", direction}});
  }
  return controlName;
}

bool matchesDeviceFilter(const input::InputBinding &binding,
                         std::string_view filter) {
  if (filter.empty()) {
    return true;
  }
  if (filter == kBlankStableIdFilter) {
    return binding.control.deviceId.empty();
  }
  return binding.control.deviceId == filter;
}

bool inputPointerTransactionActive() {
  if (!platform::isMainThread()) {
    return platform::onMain([] { return inputPointerTransactionActive(); });
  }
  if ((SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_LMASK) != 0) {
    return true;
  }
  int touchDeviceCount = 0;
  SDL_TouchID *devices = SDL_GetTouchDevices(&touchDeviceCount);
  bool active = false;
  for (int index = 0; index < touchDeviceCount; ++index) {
    int fingerCount = 0;
    SDL_Finger **fingers = SDL_GetTouchFingers(devices[index], &fingerCount);
    SDL_free(fingers);
    if (fingerCount > 0) {
      active = true;
      break;
    }
  }
  SDL_free(devices);
  return active;
}

} // namespace

void SettingsScene::ensureInputCaptureController() {
  if (inputCaptureController != nullptr) {
    return;
  }
  inputCaptureController = std::make_unique<InputCaptureController>(
      context.inputDeviceRegistry, context.inputProfile,
      [this](const InputProfile &profile, std::string &error) {
        if (!context.saveActiveInputProfile) {
          error = i18n::tr("settings.input.active_profile_input_save_operation_unavailable.message");
          return false;
        }
        return context.saveActiveInputProfile(profile, error);
      });
}

void SettingsScene::requestInputViewRebuild() {
  if (!inputViewRebuildGate.request()) {
    return;
  }
  View::deferAfterEvent([this]() { inputViewRebuildGate.markEventComplete(); });
}

void SettingsScene::commitGyroscopeTurntableSetting(bool stepAngle,
                                                    std::string_view text) {
  const auto value = player_settings::parseInteger(text);
  if (!value.has_value()) {
    inputGyroscopeSettingsError = stepAngle
                                      ? i18n::tr("settings.input.step_angle_must_whole_number.message")
                                      : i18n::tr("settings.input.release_delay_must_whole_number.message");
    requestInputViewRebuild();
    return;
  }

  input::GyroscopeTurntableConfig config =
      context.inputProfile.gyroscopeTurntable;
  if (stepAngle) {
    config.stepAngleDegrees = *value;
  } else {
    config.releaseDelayMs = *value;
  }
  if (inputCaptureController->updateGyroscopeTurntableConfig(config)) {
    inputGyroscopeSettingsError.clear();
  } else {
    inputGyroscopeSettingsError =
        inputCaptureController->lastError().empty()
            ? i18n::tr("settings.input.failed_save_input_profile.message")
            : std::string(inputCaptureController->lastError());
  }
  requestInputViewRebuild();
}

void SettingsScene::commitVirtualControllerSetting(
    int keyMode, input::VirtualControllerConfig config) {
  if (inputCaptureController->updateVirtualControllerConfig(keyMode, config)) {
    inputVirtualControllerSettingsError.clear();
  } else {
    inputVirtualControllerSettingsError =
        inputCaptureController->lastError().empty()
            ? i18n::tr("settings.input.failed_save_input_profile.message")
            : std::string(inputCaptureController->lastError());
  }
  requestInputViewRebuild();
}

void SettingsScene::commitPlayfieldTouchSetting(
    int keyMode, input::PlayfieldTouchConfig config) {
  if (inputCaptureController->updatePlayfieldTouchConfig(keyMode, config)) {
    inputPlayfieldTouchSettingsError.clear();
  } else {
    inputPlayfieldTouchSettingsError =
        inputCaptureController->lastError().empty()
            ? i18n::tr("settings.input.failed_save_input_profile.message")
            : std::string(inputCaptureController->lastError());
  }
  requestInputViewRebuild();
}

std::string SettingsScene::inputViewSignature() const {
  if (inputCaptureController == nullptr) {
    return {};
  }
  const auto &controller = context.inputProfile.virtualControllerForKeyMode(inputSelectedKeyMode);
  const auto &touch = context.inputProfile.playfieldTouchForKeyMode(inputSelectedKeyMode);
  std::ostringstream output;
  output << touch.tapToScratch << ':' << static_cast<int>(touch.sideTapMode) << ':'
         << inputPlayfieldTouchSettingsError << ':' << inputSelectedPlayer << ':' << inputSelectedKeyMode << ':'
         << inputSelectedDeviceId << ':'
         << static_cast<int>(inputCaptureController->state()) << ':'
         << inputCaptureController->lastError() << ':'
         << inputGyroscopeSettingsError << ':'
         << inputVirtualControllerSettingsError << ':'
         << context.inputProfile.gyroscopeTurntable.stepAngleDegrees << ':'
         << context.inputProfile.gyroscopeTurntable.releaseDelayMs << ':'
         << controller.startEnabled << ':' << controller.selectEnabled << ':'
         << controller.plateRotationDegrees << ':' << controller.touchCompensation << ':'
         << inputVirtualControllerEditMode << ':'
         << controller.scratchEnabled << ':'
         << controller.enabled << ':'
         << static_cast<int>(controller.scratchMode)
         << ':'
         << static_cast<int>(controller.player)
         << ':'
         << controller.centerX << ':'
         << controller.centerY << ':'
         << controller.buttonSize << ':'
         << controller.keySpacingX << ':'
         << controller.keySpacingY << ':'
         << controller.scratchKeyplateSpacing
         << ':' << inputVirtualControllerEditorVisible << ':';
  for (const auto &control : controller.controls) {
    output << control.rotationDegrees << ':' << control.sizeScale << ':' << control.offsetX << ':' << control.offsetY << ':';
  }
  if (inputCaptureAction.has_value()) {
    output << static_cast<int>(inputCaptureAction->kind) << ':'
           << inputCaptureAction->lane;
  }
  output << std::setprecision(9);
  for (const auto &binding : context.inputProfile.bindings) {
    output << '|' << binding.id << ':' << binding.scope.player << ':'
           << binding.scope.keyMode << ':'
           << static_cast<int>(binding.action.kind) << ':'
           << binding.action.lane << ':' << binding.control.deviceId << ':'
           << static_cast<int>(binding.control.deviceClass) << ':'
           << static_cast<int>(binding.control.kind) << ':'
           << binding.control.index << ':'
           << static_cast<int>(binding.control.direction) << ':'
           << binding.deadZone << ':' << binding.activationThreshold << ':'
           << binding.releaseThreshold << ':' << binding.inverted;
  }
  for (const auto &conflict : inputCaptureController->pendingConflicts()) {
    output << "|conflict:" << conflict.id;
  }
  for (const auto &device : context.inputDeviceRegistry.snapshot()) {
    output << "|device:" << device.stableId << ':' << device.displayName << ':'
           << device.connected << ':' << static_cast<int>(device.status);
  }
  return output.str();
}

void SettingsScene::updateInputSettingsState() {
  if (activeTab != SettingsTab::Input || settingsSearchOpen) {
    // The tab owns the monitor subscription. Configured bindings request
    // sensor sampling independently through the registry.
    inputCaptureController.reset();
    return;
  }
  ensureInputCaptureController();
  if (inputCaptureController->state() == InputCaptureController::State::Idle) {
    inputCaptureAction.reset();
  }
  refreshInputMonitorText();
  const std::string signature = inputViewSignature();
  if (!inputLastViewSignature.empty() && signature != inputLastViewSignature) {
    inputViewRebuildGate.noticeStateChange();
  }
  if (inputViewRebuildGate.consume(
          [this] { return inputPointerTransactionActive(); })) {
    inputLastViewSignature.clear();
    lastLayoutWidth = -1;
  }
}

void SettingsScene::refreshInputMonitorText() {
  if (inputCaptureController == nullptr) {
    return;
  }
  const auto sample = inputCaptureController->monitorSample();
  if (inputMonitorText != nullptr) {
    if (shouldShowGyroscopeSettingsCard(inputSelectedDeviceId)) {
      std::ostringstream text;
      text << i18n::tr("settings.input.turntable.prefix") << std::fixed << std::setprecision(3)
           << inputCaptureController->gyroscopeAxisValue();
      inputMonitorText->setText(text.str());
    } else if (!sample.has_value()) {
      inputMonitorText->setLocalizedText(i18n::message("settings.input.waiting_input.progress"));
    } else {
      std::ostringstream text;
      text << deviceClassLabel(sample->control.deviceClass).resolve() << " · "
           << controlLabel(sample->control).resolve() << " · " << std::fixed
           << std::setprecision(3) << sample->rawValue << " / "
           << sample->normalizedValue;
      inputMonitorText->setText(text.str());
    }
  }
  if (inputCaptureStateText != nullptr) {
    switch (inputCaptureController->state()) {
    case InputCaptureController::State::Idle:
      inputCaptureStateText->setText("");
      break;
    case InputCaptureController::State::Listening:
      inputCaptureStateText->setLocalizedText(i18n::message("settings.input.press_control.message"));
      break;
    case InputCaptureController::State::AwaitingConflictConfirmation:
      inputCaptureStateText->setText("");
      break;
    }
  }
  if (inputErrorText != nullptr) {
    const std::string_view error = inputCaptureController->lastError();
    inputErrorText->setText(
        error.empty() ||
                (shouldShowGyroscopeSettingsCard(inputSelectedDeviceId) &&
                 !inputGyroscopeSettingsError.empty())
            ? std::string()
            : std::string(error));
  }
}

void SettingsScene::refreshInputDropdowns() {
  std::vector<DropdownView::Option> playerOptions = {
      {.id = "1", .label = i18n::message("settings.input.player_1.label")},
  };
  if (hasSecondPlayerRows(inputSelectedKeyMode, context.inputProfile.bindings)) {
    playerOptions.push_back({
        .id = "2",
        .label = input_profile::supportsSecondPlayer(inputSelectedKeyMode)
                     ? i18n::message("settings.input.player_2.label")
                     : i18n::message("settings.input.player_2_saved.label")});
  }
  std::vector<DropdownView::Option> keyModeOptions;
  for (const int keyMode : kInputKeyModes) {
    keyModeOptions.push_back({.id = std::to_string(keyMode),
                              .label = gameplay::keyModeLabel(keyMode)});
  }

  std::vector<DropdownView::Option> deviceOptions = {
      {.id = "", .label = i18n::message("settings.input.all_devices.label")}};
  std::set<std::string> included;
  const auto devices = context.inputDeviceRegistry.snapshot();
  for (const auto &device : devices) {
    i18n::Text label = device.displayName.empty() ? device.stableId : device.displayName;
    if (!device.connected) {
      label = i18n::message("settings.input.device.missing",
                            {{"prefix", ""}, {"name", label},
                             {"suffix", i18n::message("settings.input.missing.suffix")}});
    }
    deviceOptions.push_back({.id = device.stableId, .label = std::move(label)});
    included.insert(device.stableId);
  }
  const auto scope = inputScopeForSelection(inputSelectedPlayer, inputSelectedKeyMode);
  bool blankStableIdIncluded = false;
  for (const auto &binding : context.inputProfile.bindings) {
    if (binding.scope != scope) {
      continue;
    }
    if (binding.control.deviceId.empty()) {
      blankStableIdIncluded = true;
      continue;
    }
    if (!included.contains(binding.control.deviceId)) {
      deviceOptions.push_back(
          {.id = binding.control.deviceId,
           .label = i18n::message("settings.input.device.missing",
                                 {{"prefix", i18n::message("settings.input.missing.prefix")},
                                  {"name", binding.control.deviceId}, {"suffix", ""}})});
      included.insert(binding.control.deviceId);
    }
  }
  if (blankStableIdIncluded) {
    deviceOptions.push_back({.id = std::string(kBlankStableIdFilter),
                             .label = i18n::message("settings.input.missing_stable_id.label")});
  }

  if (inputPlayerDropdown != nullptr) {
    inputPlayerDropdown->refresh(
        {.label = i18n::message("settings.input.player.label"),
         .selectedId = std::to_string(inputSelectedPlayer),
         .options = playerOptions,
         .open = inputPlayerDropdownOpen,
         .enabled = playerOptions.size() > 1});
  }
  if (inputKeyModeDropdown != nullptr) {
    inputKeyModeDropdown->refresh(
        {.label = i18n::message("settings.input.mode.label"),
         .selectedId = std::to_string(inputSelectedKeyMode),
         .options = std::move(keyModeOptions),
         .open = inputKeyModeDropdownOpen});
  }
  if (inputDeviceDropdown != nullptr) {
    inputDeviceDropdown->refresh({.label = i18n::message("settings.input.device.label"),
                                  .selectedId = inputSelectedDeviceId,
                                  .options = std::move(deviceOptions),
                                  .open = inputDeviceDropdownOpen});
  }
}

View *SettingsScene::buildInputTab(const LayoutMetrics &metrics) {
  ensureInputCaptureController();
  if (!hasSecondPlayerRows(inputSelectedKeyMode, context.inputProfile.bindings)) {
    inputSelectedPlayer = 1;
  }
  const bool savedOnly = inputSelectedPlayer == 2 &&
                         !input_profile::supportsSecondPlayer(inputSelectedKeyMode);
  auto *cards = makeInputCardsColumn(metrics);
  const int bodyWidth = std::max(
      0, metrics.cardsWidth - metrics.cardPadding * 2 -
             kInputSettingsCardBorderWidth * 2);
  const InputSettingsLayout layout =
      resolveInputSettingsLayout(bodyWidth, metrics.compact);

  cards->addView(makeHeading(i18n::message("settings.input.general.label"), metrics.sectionTitleSize));
  cards->addView(makeWrappedText(i18n::message("settings.input.general.help"),
      metrics.smallTextSize, app_theme::textSecondary()));
  auto *notePriorityControls = new View();
  notePriorityControls->setFlexDirection(FlexDirection::Column);
  notePriorityControls->setGap(metrics.compact ? 12.0f : 16.0f);
  notePriorityControls->setAlignItems(YGAlignFlexStart);
  notePriorityControls->addView(makeEnumChoice(metrics, overlayPortal,
      context.settings.notePriorityMode,
      {AppSettings::NotePriorityMode::Lowest, AppSettings::NotePriorityMode::Combo,
       AppSettings::NotePriorityMode::Duration, AppSettings::NotePriorityMode::Score},
      formatNotePriorityModeLabel, [this](AppSettings::NotePriorityMode value) {
        context.settings.notePriorityMode = value;
        persistSettings();
      }));
  cards->addView(makeCard(
      metrics, i18n::message("settings.timing.note_priority.label"), i18n::message("settings.timing.choose_which_nearby_note_press_judges.message"),
      notePriorityControls, metrics.modeCardHeight,
      metrics.cardsWidth));

  auto *chatteringControls = new View();
  chatteringControls->setFlexDirection(FlexDirection::Column);
  chatteringControls->setGap(metrics.compact ? 12.0F : 16.0F);
  const bool chatteringEnabled = context.settings.chatteringPreventionEnabled;
  auto *chatteringToggle = makeControlButton(metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message(chatteringEnabled ? "settings.audio_video.on.label"
                                              : "settings.audio_video.off.label"),
               metrics.bodyTextSize + 6, app_theme::textPrimary()), true);
  chatteringToggle->setName("chatteringPreventionToggle");
  toggle_button::style(chatteringToggle, chatteringEnabled);
  chatteringToggle->setOnClickListener([this] {
    context.settings.chatteringPreventionEnabled = !context.settings.chatteringPreventionEnabled;
    persistSettings();
    requestInputViewRebuild();
  });
  chatteringControls->addView(chatteringToggle);
  if (chatteringEnabled) {
    appendNumericSetting(chatteringControls, metrics,
        i18n::message("settings.input.chattering.threshold",
                      {{"min", std::to_string(AppSettings::kMinChatteringThresholdMs)},
                       {"max", std::to_string(AppSettings::kMaxChatteringThresholdMs)}}),
        [this] { return std::to_string(context.settings.chatteringThresholdMs); },
        std::to_string(AppSettings::kDefaultChatteringThresholdMs), 1.0F, 0,
        [this](const std::string &text) {
          if (const auto value = player_settings::parseInteger(text)) {
            context.settings.chatteringThresholdMs = *value;
            persistSettings();
          }
        });
  }
  cards->addView(makeCard(metrics, i18n::message("settings.input.chattering.label"),
      i18n::message("settings.input.chattering.help"), chatteringControls,
      metrics.modeCardHeight, metrics.cardsWidth));

  auto *touchVisualizationControls = new View();
  touchVisualizationControls->setFlexDirection(FlexDirection::Column);
  touchVisualizationControls->setGap(metrics.compact ? 12.0f : 16.0f);
  touchVisualizationControls->setAlignItems(YGAlignFlexStart);
  touchVisualizationModeText =
      makeText("", metrics.bodyTextSize + 6, app_theme::textPrimary(),
               TextView::CENTER, TextView::MIDDLE);
  touchVisualizationModeButton =
      makeControlButton(metrics.actionButtonWidth, metrics.actionButtonHeight,
                        touchVisualizationModeText, true);
  touchVisualizationModeButton->setOnClickListener([this]() {
    context.settings.touchVisualizationEnabled =
        !context.settings.touchVisualizationEnabled;
    persistSettings();
  });
  touchVisualizationControls->addView(touchVisualizationModeButton);
  cards->addView(makeCard(
      metrics, i18n::message("settings.visual.touch_points.label"), i18n::message("settings.visual.show_touch_positions_during_play.message"),
      touchVisualizationControls, metrics.modeCardHeight, metrics.cardsWidth));

#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  if (IsIOSPad()) {
    auto *controls = new View();
    ipadGestureReminderModeText =
        makeText("", metrics.bodyTextSize + 6, app_theme::textPrimary(),
                 TextView::CENTER, TextView::MIDDLE);
    ipadGestureReminderModeButton = makeControlButton(metrics.actionButtonWidth,
                                                     metrics.actionButtonHeight,
                                                     ipadGestureReminderModeText, true);
    ipadGestureReminderModeButton->setOnClickListener([this]() {
      context.settings.ipadGestureReminderEnabled =
          !context.settings.ipadGestureReminderEnabled;
      persistSettings();
    });
    controls->addView(ipadGestureReminderModeButton);
    cards->addView(makeCard(
        metrics, i18n::message("settings.visual.ipad_gesture_reminder.label"),
        i18n::message("settings.visual.ipad_gesture_reminder.description"),
        controls, metrics.modeCardHeight, metrics.cardsWidth));
  }
#endif

  cards->addView(makeHeading(i18n::message("settings.input.scoped.label"), metrics.sectionTitleSize));
  auto *selectorBody = new View();
  selectorBody->setFlexDirection(FlexDirection::Column);
  selectorBody->setGap(static_cast<float>(layout.selectorGap));
  auto *selectorRow = new View();
  selectorRow->setFlexDirection(layout.stackSelectors ? FlexDirection::Column
                                                       : FlexDirection::Row);
  selectorRow->setGap(static_cast<float>(layout.selectorGap));
  selectorRow->setAlignItems(YGAlignStretch);
  selectorBody->addView(selectorRow);

  inputPlayerDropdown = new ChoiceControlView([this](const std::string &id) {
    inputCaptureController->cancel();
    inputCaptureAction.reset();
    inputSelectedPlayer = std::clamp(std::stoi(id), 1, 2);
    requestInputViewRebuild();
    return true;
  }, overlayPortal, metrics.smallTextSize, metrics.actionButtonHeight);
  inputPlayerDropdown->setWidth(static_cast<float>(layout.selectorWidth));
  inputPlayerDropdown->setFlexGrow(layout.stackSelectors ? 0.0F : 1.0F);
  selectorRow->addView(inputPlayerDropdown);
  inputKeyModeDropdown =
      new DropdownView({
                           .onOpenChanged =
                               [this](bool open) {
                                 inputKeyModeDropdownOpen = open;
                                 if (open) {
                                   inputPlayerDropdownOpen = false;
                                   inputDeviceDropdownOpen = false;
                                 }
                                 refreshInputDropdowns();
                               },
                           .onOptionSelected =
                               [this](const std::string &id) {
                                 inputCaptureController->cancel();
                                 inputCaptureAction.reset();
                                 inputSelectedKeyMode = std::stoi(id);
                                 if (!input_profile::supportsSecondPlayer(inputSelectedKeyMode)) {
                                   inputSelectedPlayer = 1;
                                 }
                                 inputKeyModeDropdownOpen = false;
                                 requestInputViewRebuild();
                               },
                       },
                       overlayPortal);
  inputDeviceDropdown =
      new DropdownView({
                           .onOpenChanged =
                               [this](bool open) {
                                 inputDeviceDropdownOpen = open;
                                 if (open) {
                                   inputPlayerDropdownOpen = false;
                                   inputKeyModeDropdownOpen = false;
                                 }
                                 refreshInputDropdowns();
                               },
                           .onOptionSelected =
                               [this](const std::string &id) {
                                 inputCaptureController->cancel();
                                 inputCaptureAction.reset();
                                 inputGyroscopeSettingsError.clear();
                                 inputSelectedDeviceId = id;
                                 inputDeviceDropdownOpen = false;
                                 requestInputViewRebuild();
                               },
                       },
                       overlayPortal);
  for (auto *dropdown :
       {inputKeyModeDropdown, inputDeviceDropdown}) {
    dropdown->setTriggerWidth(static_cast<float>(layout.selectorWidth));
    dropdown->setFlexGrow(layout.stackSelectors ? 0.0F : 1.0F);
    selectorRow->addView(dropdown);
  }
  refreshInputDropdowns();

  auto *resetRow = new View();
  resetRow->setFlexDirection(FlexDirection::Row);
  resetRow->setFlexWrap(YGWrapWrap);
  resetRow->setGap(static_cast<float>(layout.selectorGap));
  resetRow->setAlignItems(YGAlignCenter);
  auto *resetButton = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.input.reset_scope.label"), metrics.bodyTextSize + 2,
               app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE),
      app_theme::coral());
  resetButton->setEnabled(!savedOnly);
  resetButton->setOnClickListener([this]() {
    inputCaptureController->cancel();
    inputCaptureAction.reset();
    inputCaptureController->resetScopeToDefaults(
        inputScopeForSelection(inputSelectedPlayer, inputSelectedKeyMode));
    requestInputViewRebuild();
  });
  resetRow->addView(resetButton);
  selectorBody->addView(resetRow);
  cards->addView(makeCard(
      metrics, i18n::message("settings.input.binding_scope.label"), i18n::message("settings.input.choose_player_key_mode_device.message"),
      selectorBody, metrics.compact ? 280 : 220, metrics.cardsWidth));

#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  constexpr bool showPlayfieldTouchSettings = true;
#else
  constexpr bool showPlayfieldTouchSettings = false;
#endif
  if (showPlayfieldTouchSettings) {
    auto *touchBody = new View();
    touchBody->setFlexDirection(FlexDirection::Column);
    touchBody->setGap(metrics.compact ? 10.0F : 14.0F);
    const int touchKeyMode = inputSelectedKeyMode;
    const auto touchConfig = context.inputProfile.playfieldTouchForKeyMode(touchKeyMode);
    const auto appendChoice = [&](const i18n::Text &label, DropdownView::State state,
                                  ChoiceControlView::Select select) {
      touchBody->addView(makeWrappedText(label, metrics.smallTextSize, app_theme::textSecondary()));
      auto *control = new ChoiceControlView(std::move(select), overlayPortal,
                                            metrics.smallTextSize, metrics.actionButtonHeight);
      control->refresh(std::move(state));
      touchBody->addView(control);
    };
    if (input::PlayfieldTouchConfig::supportsTapToScratch(touchKeyMode)) {
      appendChoice(i18n::message("settings.input.scratch_mode.label"),
          {.selectedId = touchConfig.tapToScratch ? "on" : "off",
           .options = {{.id = "off", .label = i18n::message("settings.input.tap_scratch_off.label")},
                       {.id = "on", .label = i18n::message("settings.input.tap_scratch_on.label")}}},
          [this, touchKeyMode, touchConfig](const std::string &id) {
            auto next = touchConfig;
            next.tapToScratch = id == "on";
            commitPlayfieldTouchSetting(touchKeyMode, next);
            return inputPlayfieldTouchSettingsError.empty();
          });
    }
    appendChoice(i18n::message("settings.input.side_taps.label"),
        {.selectedId = std::to_string(static_cast<int>(touchConfig.sideTapMode)),
         .options = {
             {.id = std::to_string(static_cast<int>(input::SideTapMode::EdgeLane)),
              .label = i18n::message("settings.input.side_taps_edge.label")},
             {.id = std::to_string(static_cast<int>(input::SideTapMode::Scratch)),
              .label = i18n::message("settings.input.side_taps_scratch.label"), .available = touchConfig.tapToScratch},
             {.id = std::to_string(static_cast<int>(input::SideTapMode::Ignore)),
              .label = i18n::message("settings.input.side_taps_ignore.label")}}},
        [this, touchKeyMode, touchConfig](const std::string &id) {
          auto next = touchConfig;
          next.sideTapMode = static_cast<input::SideTapMode>(std::stoi(id));
          commitPlayfieldTouchSetting(touchKeyMode, next);
          return inputPlayfieldTouchSettingsError.empty();
        });
    touchBody->addView(makeWrappedText(
        inputPlayfieldTouchSettingsError.empty()
            ? ""
            : i18n::message("settings.input.setting.error",
                            {{"prefix", i18n::message("settings.input.not_saved.prefix")},
                             {"error", inputPlayfieldTouchSettingsError}}),
        metrics.smallTextSize, app_theme::coral()));
    cards->addView(makeCard(
        metrics, i18n::message("settings.input.playfield_touch.label"),
        gameplay::keyModeLabel(touchKeyMode), touchBody,
        metrics.compact ? 280 : 250, metrics.cardsWidth));
  }

  if (gameplay::virtualControllerTouchInputSupported() &&
      gameplay::supportsVirtualControllerKeyMode(inputSelectedKeyMode)) {
    auto *virtualControllerBody = new View();
    virtualControllerBody->setFlexDirection(FlexDirection::Column);
    virtualControllerBody->setGap(metrics.compact ? 10.0F : 14.0F);
    const int controllerKeyMode = inputSelectedKeyMode;
    const auto virtualControllerConfig = context.inputProfile.virtualControllerForKeyMode(inputSelectedKeyMode);
    auto *virtualControllerToggle = makeAccentButton(
        std::min(bodyWidth, metrics.actionButtonWidth),
        metrics.actionButtonHeight,
        makeText(virtualControllerConfig.enabled ? i18n::message("settings.input.virtual_controller_on.label")
                                                 : i18n::message("settings.input.virtual_controller_off.label"),
                 metrics.bodyTextSize + 1, app_theme::textPrimary(),
                 TextView::CENTER, TextView::MIDDLE),
        virtualControllerConfig.enabled ? app_theme::cyan() : app_theme::coral(), true);
    toggle_button::style(virtualControllerToggle, virtualControllerConfig.enabled);
    virtualControllerToggle->setOnClickListener(
        [this, controllerKeyMode, virtualControllerConfig]() {
          auto next = virtualControllerConfig;
          next.enabled = !next.enabled;
          commitVirtualControllerSetting(controllerKeyMode, next);
        });
    virtualControllerBody->addView(virtualControllerToggle);
    if (virtualControllerConfig.enabled) {
      for (const bool start : {true, false}) {
        const bool enabled = start ? virtualControllerConfig.startEnabled : virtualControllerConfig.selectEnabled;
        auto *toggle = makeControlButton(std::min(bodyWidth, metrics.actionButtonWidth),
            metrics.actionButtonHeight, makeText(i18n::message(
                start ? (enabled ? "settings.input.virtual_start_on.label" : "settings.input.virtual_start_off.label")
                      : (enabled ? "settings.input.virtual_select_on.label" : "settings.input.virtual_select_off.label")),
                metrics.bodyTextSize + 1, app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE), true);
        toggle_button::style(toggle, enabled);
        toggle->setOnClickListener([this, controllerKeyMode, start] {
          auto next = context.inputProfile.virtualControllerForKeyMode(controllerKeyMode);
          auto &enabled = start ? next.startEnabled : next.selectEnabled;
          enabled = !enabled;
          commitVirtualControllerSetting(controllerKeyMode, next);
        });
        virtualControllerBody->addView(toggle);
      }
      if (input::VirtualControllerConfig::isScratchlessKeyMode(controllerKeyMode)) {
        auto *scratchToggle = makeControlButton(
            std::min(bodyWidth, metrics.actionButtonWidth), metrics.actionButtonHeight,
            makeText(virtualControllerConfig.scratchEnabled
                         ? i18n::message("settings.input.virtual_scratch_on.label")
                         : i18n::message("settings.input.virtual_scratch_off.label"),
                     metrics.bodyTextSize + 1, app_theme::textPrimary(),
                     TextView::CENTER, TextView::MIDDLE), true);
        toggle_button::style(scratchToggle, virtualControllerConfig.scratchEnabled);
        scratchToggle->setOnClickListener([this, controllerKeyMode, virtualControllerConfig]() {
          auto next = virtualControllerConfig;
          next.scratchEnabled = !next.scratchEnabled;
          commitVirtualControllerSetting(controllerKeyMode, next);
        });
        virtualControllerBody->addView(scratchToggle);
      }
      if (virtualControllerConfig.scratchEnabled) {
        virtualControllerBody->addView(makeEnumChoice(metrics, overlayPortal,
            virtualControllerConfig.scratchMode,
            {input::VirtualControllerScratchMode::Flick, input::VirtualControllerScratchMode::Spin,
             input::VirtualControllerScratchMode::Touch},
            [](input::VirtualControllerScratchMode mode) { return i18n::message(
                mode == input::VirtualControllerScratchMode::Touch
                    ? "settings.input.scratch_touch_mode.label" : mode == input::VirtualControllerScratchMode::Spin
                    ? "settings.input.scratch_spin_mode.label" : "settings.input.scratch_flick_mode.label"); },
            [this, controllerKeyMode, virtualControllerConfig](input::VirtualControllerScratchMode mode) {
              auto next = virtualControllerConfig;
              next.scratchMode = mode;
              commitVirtualControllerSetting(controllerKeyMode, next);
            }));
      }
      virtualControllerBody->addView(makeEnumChoice(metrics, overlayPortal,
          virtualControllerConfig.player,
          {input::VirtualControllerPlayer::Player1, input::VirtualControllerPlayer::Player2},
          [](input::VirtualControllerPlayer player) { return i18n::message(
              player == input::VirtualControllerPlayer::Player2
                  ? "settings.input.player_2_p.label" : "settings.input.player_1_p.label"); },
          [this, controllerKeyMode, virtualControllerConfig](input::VirtualControllerPlayer player) {
            auto next = virtualControllerConfig;
            next.player = player;
            commitVirtualControllerSetting(controllerKeyMode, next);
          }));
      auto *editButton =
          makeControlButton(std::min(bodyWidth, metrics.actionButtonWidth),
                            metrics.actionButtonHeight,
                            makeText(i18n::message("settings.input.edit_layout.label"), metrics.bodyTextSize + 1,
                                     app_theme::textPrimary(), TextView::CENTER,
                                     TextView::MIDDLE));
      editButton->setOnClickListener([this]() {
        inputVirtualControllerEditorVisible = true;
        requestInputViewRebuild();
      });
      virtualControllerBody->addView(editButton);
      const auto options = virtualControlOptions(virtualControllerConfig, controllerKeyMode);
      if (std::ranges::none_of(options, [this](const auto &option) {
            return option.id == std::to_string(inputVirtualControllerSelectedControl);
          })) inputVirtualControllerSelectedControl = 0;
      auto *controlChoice = new DropdownView({.onOptionSelected = [this](const std::string &id) {
        inputVirtualControllerSelectedControl = std::stoi(id);
        requestInputViewRebuild();
      }}, overlayPortal);
      controlChoice->refresh({.selectedId = std::to_string(inputVirtualControllerSelectedControl), .options = options});
      virtualControllerBody->addView(controlChoice);
      const int selected = inputVirtualControllerSelectedControl;
      const auto appendValue = [&](const char *label, const char *defaultValue, float displayScale,
                                   auto member) {
        const auto read = [this, controllerKeyMode, displayScale, member] {
          const auto &config = context.inputProfile.virtualControllerForKeyMode(controllerKeyMode);
          return formatFloatValue(member(config) * displayScale, 0);
        };
        appendNumericSetting(virtualControllerBody, metrics, i18n::message(label), read,
            defaultValue, 5.0F, 0, [this, controllerKeyMode, displayScale, member](const std::string &text) {
              const auto value = player_settings::parseFloat(text);
              if (!value) return;
              auto next = context.inputProfile.virtualControllerForKeyMode(controllerKeyMode);
              member(next) = *value / displayScale;
              commitVirtualControllerSetting(controllerKeyMode, next);
            });
      };
      appendValue("settings.input.virtual_controller.plate_rotation", "0", 1,
                  [](auto &config) -> auto & { return config.plateRotationDegrees; });
      appendValue("settings.input.virtual_controller.control_rotation", "0", 1,
                  [selected](auto &config) -> auto & { return config.controls[selected].rotationDegrees; });
      appendValue("settings.input.virtual_controller.size_percent", "100", 100,
                  [selected](auto &config) -> auto & { return config.controls[selected].sizeScale; });
      appendValue("settings.input.virtual_controller.offset_x", "0", 100,
                  [selected](auto &config) -> auto & { return config.controls[selected].offsetX; });
      appendValue("settings.input.virtual_controller.offset_y", "0", 100,
                  [selected](auto &config) -> auto & { return config.controls[selected].offsetY; });
      appendValue("settings.input.virtual_controller.compensation", "50", 100,
                  [](auto &config) -> auto & { return config.touchCompensation; });
      virtualControllerBody->addView(makeWrappedText(
          i18n::message("settings.input.virtual_controller.values_help"), metrics.smallTextSize, app_theme::textSecondary()));
    }
    virtualControllerBody->addView(makeWrappedText(
        inputVirtualControllerSettingsError.empty()
            ? ""
            : i18n::message("settings.input.setting.error",
                            {{"prefix", i18n::message("settings.input.not_saved.prefix")},
                             {"error", inputVirtualControllerSettingsError}}),
        metrics.smallTextSize, app_theme::coral()));
    cards->addView(makeCard(
        metrics, i18n::message("settings.input.virtual_controller.label"),
        gameplay::keyModeLabel(controllerKeyMode), virtualControllerBody,
        virtualControllerConfig.enabled ? (metrics.compact ? 400 : 360)
                                        : (metrics.compact ? 220 : 200),
        metrics.cardsWidth));
  }

  const bool showGyroscopeSettings =
      shouldShowGyroscopeSettingsCard(inputSelectedDeviceId);
  if (showGyroscopeSettings) {
    input::InputDeviceStatus status = input::InputDeviceStatus::Disconnected;
    for (const auto &device : context.inputDeviceRegistry.snapshot()) {
      if (device.stableId != input::kGyroscopeTurntableStableId) {
        continue;
      }
      status =
          !device.connected && device.status == input::InputDeviceStatus::Ready
              ? input::InputDeviceStatus::Disconnected
              : device.status;
      break;
    }

    auto *gyroscopeBody = new View();
    gyroscopeBody->setFlexDirection(FlexDirection::Column);
    gyroscopeBody->setGap(metrics.compact ? 10.0F : 12.0F);
    gyroscopeBody->addView(makeWrappedText(
        i18n::message("settings.input.gyroscope.status",
                      {{"prefix", i18n::message("settings.input.status.prefix")},
                       {"status", inputDeviceStatusLabel(status)}}),
        metrics.bodyTextSize, app_theme::textPrimary()));
    inputMonitorText = makeWrappedText(
        i18n::message("settings.input.turntable_0_000.label"), metrics.bodyTextSize, app_theme::textSecondary());
    gyroscopeBody->addView(inputMonitorText);

    const GyroscopeSettingsLayout gyroscopeLayout =
        resolveGyroscopeSettingsLayout(bodyWidth, metrics.compact);
    auto *editors = new View();
    editors->setFlexDirection(gyroscopeLayout.stackEditors
                                  ? FlexDirection::Column
                                  : FlexDirection::Row);
    editors->setGap(static_cast<float>(layout.selectorGap));
    editors->setAlignItems(YGAlignStretch);

    auto makeIntegerEditor = [&](std::string_view labelKey, int value,
                                 bool stepAngle) {
      auto *field = new View();
      field->setFlexDirection(FlexDirection::Column);
      field->setGap(4.0F);
      field->setWidth(static_cast<float>(gyroscopeLayout.editorWidth));
      field->setFlexGrow(gyroscopeLayout.stackEditors ? 0.0F : 1.0F);
      field->addView(makeText(i18n::message(std::string(labelKey).c_str()), metrics.smallTextSize,
                              app_theme::textMuted()));
      auto *input = new TextInputBox(kFontPath, metrics.bodyTextSize);
      input->setEditingText(std::to_string(value));
      input->setSize(gyroscopeLayout.editorWidth, metrics.actionButtonHeight);
      input->setThemedBackgroundColor(app_theme::control);
      input->setThemedBorderColor(app_theme::hairline);
      input->setBorderWidth(1);
      input->setCornerRadius(app_theme::controlRadius());
      input->setAlign(TextView::CENTER);
      input->setVAlign(TextView::MIDDLE);
      input->setThemedColor(app_theme::textPrimary);
      input->onEditingFinished([this, stepAngle](const std::string &text) {
        commitGyroscopeTurntableSetting(stepAngle, text);
      });
      field->addView(input);
      return field;
    };

    const auto &config = context.inputProfile.gyroscopeTurntable;
    editors->addView(makeIntegerEditor(kGyroscopeStepAngleLabelKey,
                                       config.stepAngleDegrees, true));
    editors->addView(makeIntegerEditor(kGyroscopeReleaseDelayLabelKey,
                                       config.releaseDelayMs, false));
    gyroscopeBody->addView(editors);
    gyroscopeBody->addView(makeWrappedText(
        gyroscopeSettingsErrorLabel(inputGyroscopeSettingsError),
        metrics.smallTextSize, app_theme::coral()));
    cards->addView(makeCard(
        metrics, i18n::message("settings.input.gyroscope_turntable.label"), i18n::message("settings.input.use_device_rotation_as_turntable.message"),
        gyroscopeBody, metrics.compact ? 300 : 240, metrics.cardsWidth));
  }

  auto *bindingsBody = new View();
  bindingsBody->setFlexDirection(FlexDirection::Column);
  bindingsBody->setGap(metrics.compact ? 16.0F : 20.0F);
  const auto scope = inputScopeForSelection(inputSelectedPlayer, inputSelectedKeyMode);
  const std::map<std::string, input::InputDeviceSnapshot> devices = [&]() {
    std::map<std::string, input::InputDeviceSnapshot> result;
    for (const auto &device : context.inputDeviceRegistry.snapshot()) {
      result.emplace(device.stableId, device);
    }
    return result;
  }();

  for (const auto &definition :
       inputActionsForScope(scope, context.inputProfile.bindings)) {
    if (savedOnly && std::ranges::none_of(context.inputProfile.bindings,
          [&](const auto &binding) {
            return binding.scope == scope && binding.action == definition.action;
          })) {
      continue;
    }
    auto *actionGroup = new View();
    actionGroup->setFlexDirection(FlexDirection::Column);
    actionGroup->setGap(metrics.compact ? 8.0F : 10.0F);
    actionGroup->setPadding(Edge::All,
                            static_cast<float>(layout.actionGroupPadding));
    actionGroup->setThemedBackgroundColor(app_theme::panelSubtle);
    actionGroup->setThemedBorderColor(app_theme::hairlineSubtle);
    actionGroup->setBorderWidth(kInputSettingsActionGroupBorderWidth);
    actionGroup->setCornerRadius(app_theme::controlRadius());

    auto *actionHeader = new View();
    actionHeader->setFlexDirection(FlexDirection::Row);
    actionHeader->setFlexWrap(YGWrapWrap);
    actionHeader->setAlignItems(YGAlignCenter);
    actionHeader->setJustifyContent(YGJustifySpaceBetween);
    actionHeader->setGap(static_cast<float>(layout.selectorGap));
    actionHeader->addView(makeWrappedText(
        definition.label, metrics.bodyTextSize + 2, app_theme::textPrimary()));
    if (definition.bindable) {
      const bool listeningForAction =
          inputCaptureController->state() ==
              InputCaptureController::State::Listening &&
          inputCaptureAction.has_value() &&
          *inputCaptureAction == definition.action;
      auto *bindButton = makeAccentButton(
          metrics.compact ? 150 : 190, metrics.actionButtonHeight,
          makeText(listeningForAction ? i18n::message("settings.input.listening.progress") : i18n::message("settings.input.bind.label"),
                   metrics.bodyTextSize + 1, app_theme::textPrimary(),
                   TextView::CENTER, TextView::MIDDLE),
          listeningForAction ? app_theme::amber() : app_theme::cyan());
      bindButton->setOnClickListener([this, action = definition.action]() {
        inputCaptureAction = action;
        inputCaptureController->begin(
            inputScopeForSelection(inputSelectedPlayer, inputSelectedKeyMode), action);
        requestInputViewRebuild();
      });
      actionHeader->addView(bindButton);
    }
    actionGroup->addView(actionHeader);

    std::vector<input::InputBinding> visibleBindings;
    for (const auto &binding : context.inputProfile.bindings) {
      if (binding.scope == scope && binding.action == definition.action &&
          matchesDeviceFilter(binding, inputSelectedDeviceId)) {
        visibleBindings.push_back(binding);
      }
    }
    if (visibleBindings.empty()) {
      actionGroup->addView(makeWrappedText(
          inputSelectedDeviceId.empty() ? i18n::message("settings.input.unbound.label")
                                        : i18n::message("settings.input.no_binding_device_filter.message"),
          metrics.smallTextSize, app_theme::textMuted()));
    }

    for (const auto &binding : visibleBindings) {
      auto *bindingRow = new View();
      bindingRow->setFlexDirection(FlexDirection::Column);
      bindingRow->setGap(metrics.compact ? 8.0F : 10.0F);
      bindingRow->setPadding(Edge::Top, 8.0F);
      bindingRow->setThemedBorderColor(app_theme::hairlineSubtle);
      bindingRow->setBorderWidth(kInputSettingsBindingRowBorderWidth);

      const auto device = devices.find(binding.control.deviceId);
      const bool missing =
          inputCaptureController->isBindingDeviceMissing(binding.id);
      i18n::Text deviceLabel;
      if (binding.control.deviceId.empty()) {
        deviceLabel = i18n::message("settings.input.unknown_device.label");
      } else if (device != devices.end() &&
                 !device->second.displayName.empty()) {
        deviceLabel = device->second.displayName;
      } else {
        deviceLabel = binding.control.deviceId;
      }
      if (missing) {
        deviceLabel = i18n::message("settings.input.device.missing",
                                    {{"prefix", i18n::message("settings.input.missing.prefix")},
                                     {"name", deviceLabel}, {"suffix", ""}});
      }
      bindingRow->addView(makeWrappedText(
          i18n::message("settings.input.binding.summary",
                        {{"class", deviceClassLabel(binding.control.deviceClass)},
                         {"control", controlLabel(binding.control)},
                         {"device", deviceLabel}}),
          metrics.smallTextSize,
          missing ? app_theme::amber() : app_theme::textSecondary()));

      if (savedOnly) {
        auto *copy = makeControlButton(
            metrics.actionButtonWidth, metrics.actionButtonHeight,
            makeText(i18n::message("settings.input.copy_to_player_1.label"),
                     metrics.smallTextSize, app_theme::textPrimary(),
                     TextView::CENTER, TextView::MIDDLE));
        copy->setOnClickListener([this, bindingId = binding.id] {
          inputCaptureController->copyToPlayerOne(bindingId);
          if (inputCaptureController->state() == InputCaptureController::State::Idle &&
              inputCaptureController->lastError().empty()) {
            inputSelectedPlayer = 1;
          }
          requestInputViewRebuild();
        });
        bindingRow->addView(copy);
        actionGroup->addView(bindingRow);
        continue;
      }

      auto *editor = new View();
      editor->setFlexDirection(layout.stackBindingEditor ? FlexDirection::Column
                                                         : FlexDirection::Row);
      editor->setFlexWrap(YGWrapWrap);
      editor->setGap(static_cast<float>(layout.selectorGap));
      editor->setAlignItems(YGAlignStretch);
      const auto editorCapabilities =
          settings_scene::inputBindingEditorCapabilities(
              binding.control.kind, binding.control.deviceClass);
      const int editorControlWidth =
          settings_scene::resolveInputBindingEditorControlWidth(
              layout, editorCapabilities);

      auto makeThresholdField = [&](const i18n::Text &label, float value,
                                    auto onCommit) {
        auto *field = new View();
        field->setFlexDirection(FlexDirection::Column);
        field->setGap(4.0F);
        field->setWidth(static_cast<float>(editorControlWidth));
        field->addView(
            makeText(label, metrics.smallTextSize, app_theme::textMuted()));
        auto *input = new TextInputBox(kFontPath, metrics.bodyTextSize);
        const auto initial = formatThreshold(value);
        input->setEditingText(initial);
        input->setSize(editorControlWidth, metrics.actionButtonHeight);
        input->setThemedBackgroundColor(app_theme::control);
        input->setThemedBorderColor(app_theme::hairline);
        input->setBorderWidth(1);
        input->setCornerRadius(app_theme::controlRadius());
        input->setAlign(TextView::CENTER);
        input->setVAlign(TextView::MIDDLE);
        input->setThemedColor(app_theme::textPrimary);
        input->onEditingFinished(
            [this, initial, value, onCommit = std::move(onCommit)](
                const std::string &text) {
              if (!inputCaptureController || text == initial) return;
              const auto parsed = player_settings::parseFloat(text);
              if (parsed != value) {
                onCommit(parsed.value_or(std::numeric_limits<float>::quiet_NaN()));
              }
            });
        field->addView(input);
        return field;
      };

      if (editorCapabilities.deadZone) {
        editor->addView(
            makeThresholdField(i18n::message("settings.input.dead_zone.label"), binding.deadZone,
                               [this, bindingId = binding.id](float value) {
                                 inputCaptureController->updateBinding(
                                     bindingId, {.deadZone = value});
                                 requestInputViewRebuild();
                               }));
      }
      if (editorCapabilities.activationThreshold) {
        const auto label = binding.control.kind == input::ControlKind::MidiNote
            ? i18n::message("settings.input.midi_activation.label",
                            {{"release", formatThreshold(binding.releaseThreshold)}})
            : i18n::message("settings.input.activate.label");
        editor->addView(makeThresholdField(
            label, binding.activationThreshold,
            [this, bindingId = binding.id](float value) {
              inputCaptureController->updateBinding(
                  bindingId, {.activationThreshold = value});
              requestInputViewRebuild();
            }));
      }
      if (editorCapabilities.releaseThreshold) {
        editor->addView(
            makeThresholdField(i18n::message("settings.input.release.label"), binding.releaseThreshold,
                               [this, bindingId = binding.id](float value) {
                                 inputCaptureController->updateBinding(
                                     bindingId, {.releaseThreshold = value});
                                 requestInputViewRebuild();
                               }));
      }
      if (editorCapabilities.inversion) {
        auto *invertButton = makeControlButton(
            editorControlWidth, metrics.actionButtonHeight,
            makeText(binding.inverted ? i18n::message("settings.input.inverted_on.label") : i18n::message("settings.input.inverted_off.label"),
                     metrics.smallTextSize, app_theme::textPrimary(),
                     TextView::CENTER, TextView::MIDDLE));
        invertButton->setOnClickListener([this, bindingId = binding.id]() {
          inputCaptureController->toggleBindingInversion(bindingId);
          requestInputViewRebuild();
        });
        editor->addView(invertButton);
      }
      auto *unbindButton = makeAccentButton(
          editorControlWidth, metrics.actionButtonHeight,
          makeText(i18n::message("settings.input.unbind.label"), metrics.smallTextSize, app_theme::textPrimary(),
                   TextView::CENTER, TextView::MIDDLE),
          app_theme::coral());
      unbindButton->setOnClickListener([this, bindingId = binding.id]() {
        inputCaptureController->cancel();
        inputCaptureAction.reset();
        inputCaptureController->removeBinding(bindingId);
        requestInputViewRebuild();
      });
      editor->addView(unbindButton);
      bindingRow->addView(editor);
      actionGroup->addView(bindingRow);
    }
    bindingsBody->addView(actionGroup);
  }
  cards->addView(makeCard(
      metrics, i18n::message("settings.input.bindings.label"),
      savedOnly ? i18n::message("settings.input.saved_bindings.message")
                : i18n::message("settings.input.select_bind_then_press_control.message"),
      bindingsBody, metrics.compact ? 400 : 360, metrics.cardsWidth));

  const bool showInputMonitor =
      !showGyroscopeSettings ||
      inputCaptureController->state() != InputCaptureController::State::Idle;
  if (showInputMonitor) {
    auto *monitorBody = new View();
    monitorBody->setFlexDirection(FlexDirection::Column);
    monitorBody->setGap(metrics.compact ? 8.0F : 12.0F);
    inputCaptureStateText =
        makeWrappedText("", metrics.bodyTextSize, app_theme::textPrimary());
    if (!showGyroscopeSettings) {
      inputMonitorText =
          makeWrappedText(i18n::message("settings.input.waiting_input.progress"), metrics.smallTextSize,
                          app_theme::textSecondary());
    }
    inputErrorText =
        makeWrappedText("", metrics.smallTextSize, app_theme::coral());
    monitorBody->addView(inputCaptureStateText);
    if (!showGyroscopeSettings) {
      monitorBody->addView(inputMonitorText);
    }
    monitorBody->addView(inputErrorText);
    if (inputCaptureController->state() !=
        InputCaptureController::State::Idle) {
      auto *cancelButton = makeControlButton(
          metrics.actionButtonWidth, metrics.actionButtonHeight,
          makeText(i18n::message("settings.input.cancel.label"), metrics.bodyTextSize + 2, app_theme::textPrimary(),
                   TextView::CENTER, TextView::MIDDLE));
      cancelButton->setOnClickListener([this]() {
        inputCaptureController->cancel();
        inputCaptureAction.reset();
        requestInputViewRebuild();
      });
      monitorBody->addView(cancelButton);
    }
    cards->addView(makeCard(metrics, i18n::message("settings.input.input_monitor.label"), "", monitorBody,
                            metrics.compact ? 210 : 190, metrics.cardsWidth));
  }

  refreshInputMonitorText();
  inputLastViewSignature = inputViewSignature();
  return cards;
}

void SettingsScene::buildInputConflictOverlay(const LayoutMetrics &metrics) {
  if (activeTab != SettingsTab::Input || inputCaptureController == nullptr ||
      inputCaptureController->state() !=
          InputCaptureController::State::AwaitingConflictConfirmation) {
    return;
  }

  inputConflictOverlayRoot = new BlockingOverlayView(
      0, 0, rendering::window_width, rendering::window_height);
  inputConflictOverlayRoot->setPositionType(YGPositionTypeAbsolute);
  inputConflictOverlayRoot->setPosition(Edge::Left, 0);
  inputConflictOverlayRoot->setPosition(Edge::Top, 0);
  inputConflictOverlayRoot->setZIndex(1050);
  inputConflictOverlayRoot->setFlexDirection(FlexDirection::Column);
  inputConflictOverlayRoot->setAlignItems(YGAlignCenter);
  inputConflictOverlayRoot->setJustifyContent(YGJustifyCenter);
  inputConflictOverlayRoot->setThemedBackgroundColor(app_theme::scrim);

  auto *panel = new View();
  panel->setWidth(static_cast<float>(std::min(
      metrics.compact ? 620 : 760,
      std::max(280, metrics.contentWidth - 32))));
  panel->setMinHeight(static_cast<float>(metrics.compact ? 260 : 300));
  panel->setFlexDirection(FlexDirection::Column);
  panel->setAlignItems(YGAlignStretch);
  panel->setGap(metrics.compact ? 14.0F : 18.0F);
  panel->setPadding(Edge::All, static_cast<float>(metrics.cardPadding));
  panel->setThemedBackgroundColor(app_theme::panelStrong);
  panel->setCornerRadius(app_theme::panelRadius());
  panel->setThemedBorderColor(app_theme::hairline);
  panel->setBorderWidth(1);
  panel->addView(makeHeading(i18n::message("settings.input.binding_conflict.label"), metrics.sectionTitleSize));

  for (const auto &conflict : inputCaptureController->pendingConflicts()) {
    auto control = conflict.control;
    if (control.kind == input::ControlKind::Axis) {
      control.direction = input::effectiveAxisDirection(conflict);
    }
    panel->addView(makeWrappedText(
        i18n::message("settings.input.binding_conflict.description",
                     {{"control", controlLabel(control)},
                      {"action", inputBindingActionLabel(conflict)}}),
        metrics.bodyTextSize, app_theme::amber()));
  }

  auto *actions = new View();
  actions->setFlexDirection(FlexDirection::Row);
  actions->setFlexWrap(YGWrapWrap);
  actions->setGap(metrics.compact ? 10.0F : 14.0F);
  actions->setJustifyContent(YGJustifyCenter);
  auto *replaceButton = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.input.replace.label"), metrics.bodyTextSize + 2, app_theme::textPrimary(),
               TextView::CENTER, TextView::MIDDLE),
      app_theme::amber());
  replaceButton->setOnClickListener([this]() {
    inputCaptureController->confirmReplace();
    if (inputCaptureController->state() ==
        InputCaptureController::State::Idle) {
      inputCaptureAction.reset();
      if (!input_profile::supportsSecondPlayer(inputSelectedKeyMode) &&
          inputCaptureController->lastError().empty()) {
        inputSelectedPlayer = 1;
      }
    }
    requestInputViewRebuild();
  });
  actions->addView(replaceButton);

  auto *keepButton = makeControlButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.input.keep.label"), metrics.bodyTextSize + 2,
               app_theme::textPrimary(), TextView::CENTER, TextView::MIDDLE));
  keepButton->setOnClickListener([this]() {
    inputCaptureController->rejectReplace();
    inputCaptureAction.reset();
    requestInputViewRebuild();
  });
  keepButton->setDefaultFocus();
  keepButton->setBackAction();
  actions->addView(keepButton);
  panel->addView(actions);

  inputConflictOverlayRoot->addView(panel);
  rootLayout->addView(inputConflictOverlayRoot);
}

void VirtualControllerEditorView::installHandleIcons() {
  const auto add = [&](DragMode mode, uint32_t glyph) {
    auto *icon = new TextView(ui_icons::kFontAwesomeSolidPath, 21);
    icon->setDeferredTextureMaterialization(true);
    icon->setText(ui_icons::textForCodepoint(glyph));
    icon->setAlign(TextView::CENTER);
    icon->setVAlign(TextView::MIDDLE);
    icon->setThemedColor(app_theme::backdrop);
    icon->setPositionType(YGPositionTypeAbsolute);
    icon->setSize(44, 44);
    addView(icon);
    handleIcons_[static_cast<size_t>(mode)] = icon;
  };
  if (editMode_ == EditMode::Compensation) return;
  add(DragMode::Rotate, ui_icons::kRotate);
  if (editMode_ == EditMode::Controls) {
    add(DragMode::ControlResize, ui_icons::kExpand);
  } else {
    add(DragMode::Move, ui_icons::kDrag);
    add(DragMode::Resize, ui_icons::kExpand);
    add(DragMode::KeySpacingX, ui_icons::kArrowRight);
    if (keyMode_ % 2 != 0 || keyMode_ == 10 || keyMode_ == 14)
      add(DragMode::KeySpacingY, ui_icons::kArrowDown);
    if (config_.scratchEnabled) add(DragMode::ScratchKeyplateSpacing, ui_icons::kGripLines);
  }
}

void SettingsScene::buildInputVirtualControllerEditorOverlay(
    const LayoutMetrics &metrics) {
  if (activeTab != SettingsTab::Input || !inputVirtualControllerEditorVisible ||
      !context.inputProfile.virtualControllerForKeyMode(inputSelectedKeyMode).enabled ||
      !gameplay::virtualControllerTouchInputSupported()) {
    return;
  }

  inputVirtualControllerEditorOverlayRoot = new BlockingOverlayView(
      0, 0, rendering::window_width, rendering::window_height);
  inputVirtualControllerEditorOverlayRoot->setPositionType(
      YGPositionTypeAbsolute);
  inputVirtualControllerEditorOverlayRoot->setPosition(Edge::Left, 0);
  inputVirtualControllerEditorOverlayRoot->setPosition(Edge::Top, 0);
  inputVirtualControllerEditorOverlayRoot->setZIndex(1060);
  inputVirtualControllerEditorOverlayRoot->setFlexDirection(
      FlexDirection::Column);
  inputVirtualControllerEditorOverlayRoot->setAlignItems(YGAlignStretch);
  inputVirtualControllerEditorOverlayRoot->setGap(metrics.compact ? 10.0F
                                                                    : 14.0F);
  inputVirtualControllerEditorOverlayRoot->setPadding(
      Edge::Top, static_cast<float>(metrics.safe.top + 18));
  inputVirtualControllerEditorOverlayRoot->setPadding(
      Edge::Left, static_cast<float>(metrics.safe.left + 18));
  inputVirtualControllerEditorOverlayRoot->setPadding(
      Edge::Right, static_cast<float>(metrics.safe.right + 18));
  inputVirtualControllerEditorOverlayRoot->setPadding(
      Edge::Bottom, static_cast<float>(metrics.safe.bottom + 18));
  inputVirtualControllerEditorOverlayRoot->setThemedBackgroundColor(
      app_theme::backdrop);

  auto *header = new View();
  header->setFlexDirection(FlexDirection::Row);
  header->setAlignItems(YGAlignCenter);
  header->setJustifyContent(YGJustifySpaceBetween);
  auto *title = new View();
  title->setFlexDirection(FlexDirection::Column);
  title->setFlex(1.0F);
  title->setGap(4.0F);
  title->addView(makeHeading(i18n::message("settings.input.virtual_controller_layout.label"), metrics.sectionTitleSize));
  header->addView(title);

  auto *doneButton = makeAccentButton(
      metrics.actionButtonWidth, metrics.actionButtonHeight,
      makeText(i18n::message("settings.input.done.label"), metrics.bodyTextSize + 2, app_theme::textPrimary(),
               TextView::CENTER, TextView::MIDDLE),
      app_theme::cyan());
  doneButton->setFlexShrink(0.0F);
  doneButton->setOnClickListener([this]() {
    inputVirtualControllerEditorVisible = false;
    requestInputViewRebuild();
  });
  doneButton->setBackAction();
  header->addView(doneButton);
  inputVirtualControllerEditorOverlayRoot->addView(header);

  inputVirtualControllerEditorOverlayRoot->addView(makeEnumChoice(metrics, nullptr,
      inputVirtualControllerEditMode, {0, 1, 2}, [](int mode) {
        return i18n::message(mode == 0 ? "settings.input.virtual_controller.whole" :
                             mode == 1 ? "settings.input.virtual_controller.individual" :
                                         "settings.input.virtual_controller.touch_area");
      }, [this](int mode) { inputVirtualControllerEditMode = mode; requestInputViewRebuild(); }));
  auto *selectionRow = new View();
  selectionRow->setFlexDirection(FlexDirection::Row);
  selectionRow->setAlignItems(YGAlignCenter);
  selectionRow->setGap(12);
  auto *selectionLabel = makeWrappedText(
      inputVirtualControllerEditMode == 1 ? virtualControlLabel(inputVirtualControllerSelectedControl) :
          i18n::message("settings.input.virtual_controller.all_controls"),
      metrics.bodyTextSize, app_theme::textPrimary());
  selectionLabel->setFlex(1);
  selectionRow->addView(selectionLabel);
  auto *editor = new VirtualControllerEditorView(
      context.inputProfile.virtualControllerForKeyMode(inputSelectedKeyMode), inputSelectedKeyMode,
      [this, keyMode = inputSelectedKeyMode](input::VirtualControllerConfig config) {
        commitVirtualControllerSetting(keyMode, config);
      }, static_cast<VirtualControllerEditorView::EditMode>(inputVirtualControllerEditMode),
      inputVirtualControllerSelectedControl, [this, selectionLabel](int index) {
        inputVirtualControllerSelectedControl = index;
        selectionLabel->setLocalizedText(virtualControlLabel(index));
      });
  auto *reset = makeResetButton(metrics);
  reset->setOnClickListener([this, editor] {
    if (editor->hasActiveDrag()) return;
    auto next = context.inputProfile.virtualControllerForKeyMode(inputSelectedKeyMode);
    const auto defaults = input::VirtualControllerConfig::forKeyMode(inputSelectedKeyMode);
    if (inputVirtualControllerEditMode == 1) next.controls[inputVirtualControllerSelectedControl] = {};
    else if (inputVirtualControllerEditMode == 2) next.touchCompensation = defaults.touchCompensation;
    else {
      next.plateRotationDegrees = 0;
      next.centerX = defaults.centerX;
      next.centerY = defaults.centerY;
      next.buttonSize = defaults.buttonSize;
      next.keySpacingX = defaults.keySpacingX;
      next.keySpacingY = defaults.keySpacingY;
      next.scratchKeyplateSpacing = defaults.scratchKeyplateSpacing;
    }
    commitVirtualControllerSetting(inputSelectedKeyMode, next);
  });
  if (inputVirtualControllerEditMode != 2) {
    for (const int degrees : {-5, 5}) {
      auto *rotate = makeStepButton(metrics, metrics.offsetButtonWidthLarge, degrees < 0 ? "−5°" : "+5°");
      rotate->setOnClickListener([this, editor, degrees] {
        if (editor->hasActiveDrag()) return;
        auto next = context.inputProfile.virtualControllerForKeyMode(inputSelectedKeyMode);
        auto &angle = inputVirtualControllerEditMode == 0 ? next.plateRotationDegrees
            : next.controls[inputVirtualControllerSelectedControl].rotationDegrees;
        angle += degrees;
        commitVirtualControllerSetting(inputSelectedKeyMode, next);
      });
      selectionRow->addView(rotate);
    }
  }
  selectionRow->addView(reset);
  inputVirtualControllerEditorOverlayRoot->addView(selectionRow);
  inputVirtualControllerEditorOverlayRoot->addView(makeWrappedText(
      i18n::message(inputVirtualControllerEditMode == 0 ? "settings.input.virtual_controller.handle_legend" :
                    inputVirtualControllerEditMode == 1 ? "settings.input.virtual_controller.individual_help" :
                                                         "settings.input.virtual_controller.compensation_help"),
      metrics.smallTextSize, app_theme::textSecondary()));

  // Keep the editing canvas at full-screen scale, especially on landscape phones.
  // Toolbar views sit above it; touches on them never reach the drag surface.
  editor->installHandleIcons();
  editor->setPositionType(YGPositionTypeAbsolute);
  editor->setPosition(Edge::Left, static_cast<float>(metrics.safe.left));
  editor->setPosition(Edge::Top, static_cast<float>(metrics.safe.top));
  editor->setPosition(Edge::Right, static_cast<float>(metrics.safe.right));
  editor->setPosition(Edge::Bottom, static_cast<float>(metrics.safe.bottom));
  inputVirtualControllerEditorOverlayRoot->insertViewBefore(editor, header);
  if (inputVirtualControllerEditMode == 1) {
    for (const int direction : {-1, 1}) {
      auto *step = makeStepButton(metrics, metrics.offsetButtonWidthSmall, direction < 0 ? "<" : ">");
      step->setOnClickListener([this, editor, selectionLabel, direction] {
        const auto options = virtualControlOptions(
            context.inputProfile.virtualControllerForKeyMode(inputSelectedKeyMode), inputSelectedKeyMode);
        if (options.empty()) return;
        const auto selected = std::ranges::find_if(options, [this](const auto &option) {
          return option.id == std::to_string(inputVirtualControllerSelectedControl);
        });
        const int index = selected == options.end() ? 0 : static_cast<int>(selected - options.begin());
        const int count = static_cast<int>(options.size());
        inputVirtualControllerSelectedControl = std::stoi(options[(index + direction + count) % count].id);
        editor->selectControl(inputVirtualControllerSelectedControl);
        selectionLabel->setLocalizedText(virtualControlLabel(inputVirtualControllerSelectedControl));
      });
      selectionRow->addView(step);
    }
  }
  if (!inputVirtualControllerSettingsError.empty()) {
    inputVirtualControllerEditorOverlayRoot->addView(makeWrappedText(
        i18n::message("settings.input.setting.error",
            {{"prefix", i18n::message("settings.input.not_saved.prefix")},
             {"error", inputVirtualControllerSettingsError}}), metrics.smallTextSize, app_theme::coral()));
  }
  rootLayout->addView(inputVirtualControllerEditorOverlayRoot);
}
