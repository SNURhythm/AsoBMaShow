#include "../../platform/SDLMainThread.h"
#include "../../ScratchlessGameplayPolicy.h"
#include "RealtimeSdlTouchInput.h"
#include "../../GameplayKeyMode.h"
#include "../../i18n/Localization.h"
//
// Created by XF on 8/25/2024.
//

#include "GamePlayScene.h"
#include "../DecideSkin.h"
#include "QuickRetrySummary.h"
#include "../../input/SDLPointerEvent.h"
#include "BestReplayLoad.h"

#include "../../BeatorajaScoreMetrics.h"
#include "GameplayBmsResourceAvailability.h"
#include "GamePlayStartup.h"
#include "GuidedAccessButtonCue.h"
#include "GamePlayTiming.h"
#include "GameplaySkinPracticeClock.h"
#include "GameplaySkinPracticeSongInformation.h"
#include "JudgementTimingSample.h"
#include "PracticeNoteFinalizer.h"
#include "../../ChartPlaybackDuration.h"
#include "../../ArchiveFile.h"
#include "../../archive/ChartImageBatch.h"
#include "../../ReplayGhostUtils.h"
#include "../../ReplayResultStateBuilder.h"
#include "../../GBattleMode.h"
#include "../../ir/IrSkinProvider.h"
#include "../../CourseConstraintUtils.h"
#include "../../PlayOptionUtils.h"
#include "../../PrepMetronome.h"
#include "../../repositories/ReplayRepository.h"
#include "../../replay/ChartReplayCapture.h"
#include "../../replay/ReplayOption.h"
#include "../../replay/ReplaySetupProvenance.h"
#include "../../ResultPresentationUtils.h"
#include "../../goals/GoalPacemaker.h"
#include "../../Uuid.h"
#include "../../practice/PracticeResultFlow.h"
#include "../../rendering/SimpleBatchRenderer.h"
#include "../../skin/beatoraja/GameplaySkinEndAnimation.h"
#include "../../view/TextView.h"
#include "../../view/IconText.h"
#include "../../view/ImageView.h"
#include "BuiltInPlayfieldPresentation.h"
#include "PlayfieldPresentationCoordinator.h"
#include "BeatorajaHiSpeedChart.h"
#include "GameplayNoteJudgeRole.h"
#include "LongNoteJudgement.h"
#include "../../ChartTiming.h"
#include "RealtimeGameplayAuthorityPolicy.h"
#include "RhythmLaneInputController.h"
#include "RealtimeGameplayInputBridge.h"
#include "RealtimeGameplayWorker.h"
#include "RealtimeGameplayInputRegistration.h"
#include "ReplayKeysoundSchedule.h"
#include "RealtimeTouchInputRouter.h"
#include "RealtimeTouchPresentation.h"
#include "SkinTextInputLifecycle.h"
#include "VirtualControllerLayout.h"
#include "../../input/RhythmInputHandler.h"
#include "../../input/RealtimePhysicalInputRouter.h"
#include "../../input/AndroidRealtimeInputGate.h"
#include "../../input/NativeRawTouchInput.h"
#include "../../RAII.h"
#include "../../input/InputTimestamp.h"
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
#include "../../input/AppleInputTimestamp.h"
#include "../../input/IOSTouchInput.h"
#include "../../input/NativeCallbackLifetime.h"
#endif
#include "../../targets.h"
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
#include "GameplaySkinSessionFactory.h"
#include "../../skin/beatoraja/LuaSkinApplicationAudioBackend.h"
#include "../../skin/beatoraja/LuaSkinCurlHttpTransport.h"
#include "../../PlatformOpen.h"
#endif
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "../../iOSNatives.hpp"
#include "../../platform/IOSApplicationRuntime.h"
#endif
#include "../../view/Button.h"
#include "../../view/UiTheme.h"
#include "../../view/AppTheme.h"
#include "../../scene/MainMenuScene.h"
#include "../ResultScene.h"
#include "../../rendering/UiSafeArea.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <unordered_set>
#include <vector>

#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
#include <SDL3/SDL_uikit_rawtouch.h>
#include <dispatch/dispatch.h>
#endif

namespace {
constexpr uint32_t kIconBack = 0xf060;
constexpr uint32_t kIconLockOpen = 0xf3c1;
constexpr uint32_t kIconLock = 0xf023;
constexpr uint32_t kIconPause = 0xf04c;
constexpr uint32_t kIconSkip = 0xf051;
constexpr uint32_t kIconRestart = 0xf2f9;
constexpr long long kReplayTouchMoveMinIntervalMicros = 8000LL;
constexpr float kReplayTouchMoveMinDistance = 0.002f;
constexpr long long kHellChargeGaugeTickMicros = 200000LL;

constexpr long long kCoursePauseHoldMicros = 650000LL;
constexpr long long kCoursePauseRewindMicros = 260000LL;
constexpr float kPi = 3.14159265358979323846f;

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
skin::UiLogicalRect gameplaySkinSafeUiBounds() noexcept {
  double top = 0.0;
  double left = 0.0;
  double bottom = 0.0;
  double right = 0.0;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  const IOSNormalizedSafeAreaInsets normalized =
      GetIOSSafeAreaInsetsNormalized();
  if (std::isfinite(normalized.top) && std::isfinite(normalized.left) &&
      std::isfinite(normalized.bottom) && std::isfinite(normalized.right)) {
    top = std::clamp(static_cast<double>(normalized.top), 0.0, 1.0) *
          static_cast<double>(rendering::window_height);
    left = std::clamp(static_cast<double>(normalized.left), 0.0, 1.0) *
           static_cast<double>(rendering::window_width);
    bottom = std::clamp(static_cast<double>(normalized.bottom), 0.0, 1.0) *
             static_cast<double>(rendering::window_height);
    right = std::clamp(static_cast<double>(normalized.right), 0.0, 1.0) *
            static_cast<double>(rendering::window_width);
  }
#endif
  const double width = static_cast<double>(rendering::window_width) - left - right;
  const double height =
      static_cast<double>(rendering::window_height) - top - bottom;
  if (!std::isfinite(width) || !std::isfinite(height) || width <= 0.0 ||
      height <= 0.0) {
    return {.x = 0.0,
            .y = 0.0,
            .width = static_cast<double>(rendering::window_width),
            .height = static_cast<double>(rendering::window_height)};
  }
  return {.x = left, .y = top, .width = width, .height = height};
}

void appendGameplaySkinDiagnostic(
    ApplicationContext &context, const skin::SkinEntryId &entry,
    std::string revisionDigest, std::string configurationDigest,
    skin::SkinDiagnosticPhase phase, skin::SkinDiagnostic diagnostic,
    std::optional<std::uint64_t> frameSerial = std::nullopt) noexcept {
  if (!context.skinDiagnosticHistory) {
    return;
  }
  try {
    const std::optional<std::uint32_t> luaLine =
        diagnostic.source && diagnostic.source->line != 0
            ? std::optional<std::uint32_t>(diagnostic.source->line)
            : std::nullopt;
    context.skinDiagnosticHistory->append({
        .entry = entry,
        .revisionDigest = std::move(revisionDigest),
        .configurationDigest = std::move(configurationDigest),
        .phase = phase,
        .diagnostic = std::move(diagnostic),
        .luaLine = luaLine,
        .frameSerial = frameSerial,
    });
  } catch (...) {
  }
}

GameplaySkinSessionServices
gameplaySkinSessionServices(ApplicationContext &context) {
  return {.acquire = context.acquireGameplaySkinForNextChart,
          .storageRoots =
              context.skinStorageRoots ? &*context.skinStorageRoots : nullptr,
          .resourcePreparation = context.skinResourcePreparationService.get(),
          .builtinImageReader = archive_file::readFileBounded,
          .builtinImageBatchReader = archive_file::readChartImageBatch<skin::SkinBuiltinImageBatch>,
          .builtinImageCache = &ImageView::sharedDecodedImageCache(),
          .builtinImageCacheKey =
              [](const std::filesystem::path &path) {
                return ImageView::chartImageCacheKey(path);
              },
          .liveResourceCounters = context.skinLiveResourceCounters,
          .createHttpTransport = [](std::stop_token stop) {
            return skin::createLuaSkinProductionHttpTransport(stop);
          },
          .audioBackend = skin::createLuaSkinApplicationAudioBackend(
              context.systemAudio(), [&context] {
                return context.settings.audioVideo.audio.masterVolume;
              }, {}, context.skinLiveResourceCounters),
          .captureLegacyInputGeneration = [&context] {
            return context.inputDeviceRegistry.legacyInputGeneration(
                rendering::render_width, rendering::render_height);
          },
          .configurationWrites = context.skinConfigurationWriteQueue.get(),
          .diagnosticHistory = context.skinDiagnosticHistory.get(),
          .openBrowser = [&context](std::string_view url) {
            if (context.replayVideoExportActive.load(std::memory_order_acquire) ||
                context.rendererAccess.exportRequested() ||
                !context.inputDeviceRegistry.hasCurrentLegacyPressEdge()) return false;
            std::string error;
            return platform_open::openExternalUrl(url, error);
          },
          .externalActionsAllowed = [&context] {
            return !context.replayVideoExportActive.load(std::memory_order_acquire) &&
                   !context.rendererAccess.exportRequested();
          }};
}

std::string gameplaySkinFailureMessage(const skin::SkinDiagnostic &diagnostic) {
  std::string message = i18n::tr("gameplay.selected_gameplay_skin_failed_used.message");
  if (!diagnostic.message.empty()) {
    message.append("\n\n");
    message.append(diagnostic.message);
  }
  if (!diagnostic.code.empty()) {
    message.append("\n\n[");
    message.append(diagnostic.code);
    message.push_back(']');
  }
  return message;
}
#endif

const char *
resultPersistenceStateName(result_persistence::SaveState state) noexcept {
  switch (state) {
  case result_persistence::SaveState::Saved:
    return i18n::tr("gameplay.saved.label");
  case result_persistence::SaveState::InvalidAttempt:
    return "InvalidAttempt";
  case result_persistence::SaveState::Unstaged:
    return "Unstaged";
  case result_persistence::SaveState::PendingScore:
    return "PendingScore";
  case result_persistence::SaveState::PendingAcknowledgement:
    return "PendingAcknowledgement";
  case result_persistence::SaveState::UnstagedConflict:
    return "UnstagedConflict";
  case result_persistence::SaveState::PendingConflict:
    return "PendingConflict";
  }
  return i18n::tr("gameplay.unknown.label");
}

const char *chartReplayPersistenceStateName(
    replay::ChartReplayPersistenceState state) noexcept {
  switch (state) {
  case replay::ChartReplayPersistenceState::SavedWithReplay:
    return "SavedWithReplay";
  case replay::ChartReplayPersistenceState::SavedWithoutReplay:
    return "SavedWithoutReplay";
  case replay::ChartReplayPersistenceState::PendingScore:
    return "PendingScore";
  case replay::ChartReplayPersistenceState::PendingAcknowledgement:
    return "PendingAcknowledgement";
  case replay::ChartReplayPersistenceState::Retryable:
    return "Retryable";
  case replay::ChartReplayPersistenceState::InvalidAttempt:
    return "InvalidAttempt";
  case replay::ChartReplayPersistenceState::IntegrityConflict:
    return "IntegrityConflict";
  }
  return i18n::tr("gameplay.unknown.label");
}

replay::ReplayTouchAction modernTouchAction(ReplayTouchAction action) noexcept {
  switch (action) {
  case ReplayTouchAction::Down:
    return replay::ReplayTouchAction::Down;
  case ReplayTouchAction::Move:
    return replay::ReplayTouchAction::Move;
  case ReplayTouchAction::Up:
    return replay::ReplayTouchAction::Up;
  case ReplayTouchAction::Cancel:
    return replay::ReplayTouchAction::Cancel;
  }
  return replay::ReplayTouchAction::Cancel;
}
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
constexpr auto kPlayStartInputPlatform = PlayStartInputPlatform::Mobile;
#else
constexpr auto kPlayStartInputPlatform = PlayStartInputPlatform::Desktop;
#endif

StartOptions resolvePlayStartInputDevices(StartOptions options,
                                          const InputProfile &profile,
                                          int keyMode) {
  if (options.practiceSession != nullptr) {
    const auto &configuration = options.practiceSession->configuration();
    applyPracticeConfigurationToStartOptions(options, configuration);
  }
  if (!options.inputDeviceCategories.empty()) {
    return options;
  }
  InputBindingResolver resolver(profile, makeGameplayInputScopes(keyMode), {});
  const auto activeDeviceClasses = resolver.activeDeviceClasses();
  const std::vector<input::DeviceClass> resolverDeviceClasses(
      activeDeviceClasses.begin(), activeDeviceClasses.end());
  options.inputDeviceCategories = collectPlayStartInputDeviceCategories(
      resolverDeviceClasses, kPlayStartInputPlatform);
  return options;
}

std::optional<NoteTimeRange>
practiceAllowedNoteRange(const StartOptions &options) {
  if (options.practiceSession == nullptr) {
    return std::nullopt;
  }
  const auto &configuration = options.practiceSession->configuration();
  return NoteTimeRange{
      .startMicros = configuration.startMicros,
      .endMicros = configuration.endMicros,
  };
}

constexpr std::int32_t kBeatorajaPlaytimeMarginMillis = 5'000;

std::int32_t javaLongToInt(std::int64_t value) noexcept {
  return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(value));
}

std::int32_t javaIntAdd(std::int32_t left, std::int32_t right) noexcept {
  const auto bits = static_cast<std::uint32_t>(left) +
                    static_cast<std::uint32_t>(right);
  return std::bit_cast<std::int32_t>(bits);
}

std::optional<std::int32_t>
beatorajaPlaytimeMillis(const bms_parser::Chart *chart,
                        const StartOptions &options,
                        long long lastEventMicros) noexcept {
  if (chart == nullptr) {
    return std::nullopt;
  }
  if (options.practiceSession != nullptr) {
    // Pinned practice also preloads TIMER_PLAY by a frequency-adjusted
    // starttimeoffset. Aso has only chart-time playback here, so its elapsed
    // origin cannot yet reproduce the paired upstream formula exactly.
    return std::nullopt;
  }
  if (options.practiceMode) {
    // A legacy practice launch lacks the upstream range/frequency authority.
    return std::nullopt;
  }
  const long long terminalMicros =
      gameplay::terminalMicrosForGameplayMode(chart->Meta.PlayLength,
                                              lastEventMicros,
                                              options.autoPlay && options.replayData == nullptr);
  return javaIntAdd(javaLongToInt(terminalMicros / 1'000),
                    kBeatorajaPlaytimeMarginMillis);
}

long long nowMicros() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}

std::int64_t nowUnixMillis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

std::string formatPracticeTime(long long micros) {
  const long long totalMillis = std::max(0LL, micros) / 1000LL;
  const long long minutes = totalMillis / 60000LL;
  const long long seconds = (totalMillis / 1000LL) % 60LL;
  const long long millis = totalMillis % 1000LL;
  std::ostringstream stream;
  stream << minutes << ':' << std::setfill('0') << std::setw(2) << seconds
         << '.' << std::setw(3) << millis;
  return stream.str();
}

std::pair<bool, bool> practiceLegacyInputState(
    const std::unordered_map<int, bool> &lanePressed, int keyMode,
    bool popnFiveKeys) {
  const auto pressed = [&lanePressed](int index) {
    const auto found = lanePressed.find(index);
    return found != lanePressed.end() && found->second;
  };
  if (keyMode == 9 && !popnFiveKeys) {
    return {false, pressed(4)};
  }
  const bool baseTurbo = pressed(3);
  const bool turbo = baseTurbo || (keyMode == 14 && pressed(11)) ||
                     ((keyMode == 24 || keyMode == 48) && pressed(8));
  return {pressed(1) || baseTurbo, turbo};
}

void markPracticeSkippedNote(bms_parser::Note *note, long long startTime) {
  if (note == nullptr) {
    return;
  }
  note->IsPlayed = true;
  note->IsDead = true;
  note->PlayedTime = startTime;
  if (auto *longNote = dynamic_cast<bms_parser::LongNote *>(note);
      longNote != nullptr) {
    longNote->IsHolding = false;
    if (!longNote->IsTail() && longNote->Tail != nullptr) {
      longNote->Tail->IsPlayed = true;
      longNote->Tail->IsDead = true;
      longNote->Tail->PlayedTime = startTime;
      longNote->Tail->IsHolding = false;
    }
    if (longNote->IsTail() && longNote->Head != nullptr) {
      longNote->Head->IsPlayed = true;
      longNote->Head->IsDead = true;
      longNote->Head->PlayedTime = startTime;
      longNote->Head->IsHolding = false;
    }
  }
}

bool laneIsPressed(const std::unordered_map<int, bool> &lanePressed, int lane) {
  const auto it = lanePressed.find(lane);
  return it != lanePressed.end() && it->second;
}

bool isInsideButton(const Button &button, float uiX, float uiY) {
  return uiX >= button.getX() && uiX <= button.getX() + button.getWidth() &&
         uiY >= button.getY() && uiY <= button.getY() + button.getHeight();
}

gameplay::RealtimeTouchNativeOverlayRegion
realtimeTouchOverlayRegion(const View *button) noexcept {
  if (button == nullptr || !button->getVisible() || button->getWidth() <= 0 ||
      button->getHeight() <= 0) {
    return {};
  }
  const float left = static_cast<float>(button->getX());
  const float top = static_cast<float>(button->getY());
  return {.visible = true,
          .left = left,
          .top = top,
          .right = left + static_cast<float>(button->getWidth()),
          .bottom = top + static_cast<float>(button->getHeight())};
}

gameplay::RealtimeTouchUiTransform realtimeTouchUiTransform() noexcept {
  return {.renderWidth = rendering::render_width,
          .renderHeight = rendering::render_height,
          .uiScaleX = rendering::ui_scale_x,
          .uiScaleY = rendering::ui_scale_y,
          .uiOffsetX = rendering::ui_offset_x,
          .uiOffsetY = rendering::ui_offset_y,
          .uiWidth = rendering::window_width,
          .uiHeight = rendering::window_height,
          .inputScaleX = rendering::widthScale,
          .inputScaleY = rendering::heightScale};
}

std::uint64_t effectiveRealtimeTouchLayoutRevision(
    std::uint64_t presentationRevision,
    const input::VirtualControllerConfig &virtualController,
    int keyMode) noexcept {
  if (virtualController.enabled &&
      gameplay::supportsVirtualControllerKeyMode(keyMode)) {
    return presentationRevision == 0 ? 1 : presentationRevision;
  }
  return presentationRevision;
}

const gameplay::VirtualControllerLayout &currentVirtualControllerLayout(
    gameplay::VirtualControllerLayoutCache &cache,
    const input::VirtualControllerConfig &config, int keyMode,
    const gameplay::RealtimeTouchUiTransform &transform) {
  return cache.get(
      config, keyMode,
      {.x = 0.0F,
       .y = 0.0F,
       .width = static_cast<float>(transform.uiWidth),
       .height = static_cast<float>(transform.uiHeight)});
}

void appendVirtualControllerHitRegions(
    std::vector<PresentationUiHitRegion> &regions,
    const gameplay::VirtualControllerLayout &layout,
    std::uint64_t layoutRevision) {
  if (!layout.valid()) {
    return;
  }
  regions.reserve(regions.size() + layout.elements.size());
  for (const auto &element : layout.elements) {
    const auto &bounds = element.bounds;
    std::optional<PresentationUiCircle> circle;
    if (element.shape == gameplay::VirtualControllerShape::Circle) {
      circle = PresentationUiCircle{
          .center = {.x = bounds.centerX(), .y = bounds.centerY()},
          .radius = std::min(bounds.width, bounds.height) * 0.5F};
    }
    const auto corner = [&](float x, float y) {
      const auto point = element.pointAt(x * bounds.width, y * bounds.height);
      return UiLogicalPoint{point.x, point.y};
    };
    regions.push_back(
        {.hit = {.kind = PresentationUiControlKind::VirtualController,
                 .layoutRevision = layoutRevision},
         .boundary = {{corner(-0.5F, -0.5F), corner(0.5F, -0.5F),
                       corner(0.5F, 0.5F), corner(-0.5F, 0.5F)}},
         .circle = circle});
  }
}

void renderVirtualControllerOverlay(rendering::SimpleBatchRenderer &batch,
                                  const gameplay::VirtualControllerLayout &layout,
                                  float spinScratchRotationDegrees,
                                  const std::unordered_map<int, bool> &lanePressed,
                                  bool startButtonPressed,
                                  bool selectButtonPressed,
                                  bool commandScratchPressed) {
  if (!layout.valid()) {
    return;
  }
  constexpr float kBorder = 3.0F;
  const uint32_t border = Color(177, 243, 255, 112).toABGR();
  const uint32_t fill = Color(28, 77, 90, 54).toABGR();
  const uint32_t pressedBorder =
      ui_theme::withAlpha(ui_theme::amber(), 198).toABGR();
  const uint32_t pressedFill =
      ui_theme::withAlpha(ui_theme::amber(), 72).toABGR();
  const uint32_t startPressedBorder =
      ui_theme::withAlpha(ui_theme::coral(), 198).toABGR();
  const uint32_t startPressedFill =
      ui_theme::withAlpha(ui_theme::coral(), 72).toABGR();
  const uint32_t selectPressedBorder =
      ui_theme::withAlpha(ui_theme::lime(), 198).toABGR();
  const uint32_t selectPressedFill =
      ui_theme::withAlpha(ui_theme::lime(), 72).toABGR();
  batch.setSubmitView(rendering::ui_view);
  batch.begin();
  for (const auto &element : layout.elements) {
    const auto &bounds = element.bounds;
    const bool pressed =
        (element.lane >= 0 && lanePressed.contains(element.lane) &&
         lanePressed.at(element.lane)) ||
        (element.scratch && element.lane < 0 && commandScratchPressed);
    const bool startPressed =
        element.control == gameplay::VirtualControllerControl::Start &&
        startButtonPressed;
    const bool selectPressed =
        element.control == gameplay::VirtualControllerControl::Select &&
        selectButtonPressed;
    const bool isPressed = pressed || startPressed || selectPressed;
    const uint32_t elementBorder =
        isPressed ? (startPressed
                         ? startPressedBorder
                         : selectPressed ? selectPressedBorder : pressedBorder)
                  : border;
    const uint32_t elementFill =
        isPressed ? (startPressed ? startPressedFill
                                  : selectPressed ? selectPressedFill
                                                 : pressedFill)
                  : fill;
    if (element.shape == gameplay::VirtualControllerShape::Circle) {
      const float radius = std::min(bounds.width, bounds.height) * 0.5F;
      batch.addCircle(bounds.centerX(), bounds.centerY(), radius, elementBorder);
      batch.addCircle(bounds.centerX(), bounds.centerY(),
                      std::max(0.0F, radius - kBorder), elementFill);
      // A hub and spoke give the transparent platter a stable visual
      // orientation. Spin Mode rotates this decoration with the finger.
      const float angle = element.rotationDegrees * kPi / 180.0F + (element.spinScratch
                              ? spinScratchRotationDegrees *
                                    kPi / 180.0F
                              : 0.0F);
      const float markerRadius = radius * 0.66F;
      const float markerX = bounds.centerX() + std::cos(angle) * markerRadius;
      const float markerY = bounds.centerY() + std::sin(angle) * markerRadius;
      batch.addLine(bounds.centerX(), bounds.centerY(), markerX, markerY,
                    std::max(2.0F, radius * 0.045F), elementBorder);
      batch.addCircle(bounds.centerX(), bounds.centerY(), radius * 0.14F,
                      elementBorder);
      batch.addCircle(markerX, markerY, radius * 0.09F, elementBorder);
      continue;
    }
    const float radius = std::min(bounds.height * 0.22F, 12.0F);
    batch.addRoundedRect(bounds.x, bounds.y, bounds.width, bounds.height,
                        radius, elementBorder, element.rotationDegrees);
    batch.addRoundedRect(bounds.x + kBorder, bounds.y + kBorder,
                         std::max(0.0F, bounds.width - kBorder * 2.0F),
                         std::max(0.0F, bounds.height - kBorder * 2.0F),
                         std::max(0.0F, radius - kBorder), elementFill, element.rotationDegrees);
  }
  batch.end();
}

gameplay::RealtimeTouchLayoutRefreshKey makeRealtimeTouchLayoutRefreshKey(
    std::uint64_t layoutRevision, std::uint64_t hitRegionRevision,
    const Button *pauseButton, const Button *practiceRestartButton,
    const Button *skinResetLayoutButton) noexcept {
  return {.layoutRevision = layoutRevision,
          .hitRegionRevision = hitRegionRevision,
          .uiTransform = realtimeTouchUiTransform(),
          .nativeOverlays = {
              realtimeTouchOverlayRegion(pauseButton),
              realtimeTouchOverlayRegion(practiceRestartButton),
              realtimeTouchOverlayRegion(skinResetLayoutButton)}};
}

void mouseEventToUi(const SDL_MouseButtonEvent &event, float &uiX, float &uiY) {
  const float screenX = static_cast<float>(event.x) * rendering::widthScale;
  const float screenY = static_cast<float>(event.y) * rendering::heightScale;
  rendering::screenToUi(screenX, screenY, uiX, uiY);
}

void mouseMotionToUi(const SDL_MouseMotionEvent &event, float &uiX,
                     float &uiY) {
  const float screenX = static_cast<float>(event.x) * rendering::widthScale;
  const float screenY = static_cast<float>(event.y) * rendering::heightScale;
  rendering::screenToUi(screenX, screenY, uiX, uiY);
}

void fingerEventToUi(const SDL_TouchFingerEvent &event, float &uiX,
                     float &uiY) {
  rendering::normalizedToUi(event.x, event.y, uiX, uiY);
}

void addRingArc(rendering::SimpleBatchRenderer &batch, float cx, float cy,
                float radius, float startAngle, float sweep, float thickness,
                uint32_t color) {
  if (radius <= 0.0f || thickness <= 0.0f || sweep <= 0.0f) {
    return;
  }

  const int segments =
      std::max(2, static_cast<int>(std::ceil(std::abs(sweep) / (kPi / 28.0f))));
  float previousX = cx + std::cos(startAngle) * radius;
  float previousY = cy + std::sin(startAngle) * radius;
  for (int i = 1; i <= segments; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(segments);
    const float angle = startAngle + sweep * t;
    const float x = cx + std::cos(angle) * radius;
    const float y = cy + std::sin(angle) * radius;
    batch.addLine(previousX, previousY, x, y, thickness, color);
    previousX = x;
    previousY = y;
  }
}

bool shouldRecordInputTiming(const StartOptions &options) {
  return !options.autoPlay &&
         (options.replayData == nullptr || !options.replayData->autoPlay);
}

bool isClassicLongNoteTail(const bms_parser::Note *note,
                           const bms_parser::Chart *chart,
                           int longNoteModeOverride) {
  const auto *longNote = dynamic_cast<const bms_parser::LongNote *>(note);
  return longNote != nullptr && longNote->IsTail() &&
         effectiveLongNoteIsClassic(longNote, chart, longNoteModeOverride);
}

JudgeResult judgeClassicLongNoteRelease(
    const gameplay::CompiledGameplayJudge &judge,
    const bms_parser::ChartMeta &chartMeta, int longNoteModeOverride,
    bms_parser::LongNote *tail, long long releasedTime) {
  if (tail == nullptr || !tail->IsTail() || tail->Head == nullptr) {
    return JudgeResult(None, 0);
  }

  const auto noteTiming = [](const bms_parser::Note *note) {
    return note != nullptr && note->Timeline != nullptr ? note->Timeline->Timing
               : 0LL;
  };
  const JudgeResult headJudge = judge.judgeAt(
      gameplay::judgeRoleFor(tail->Head, chartMeta, longNoteModeOverride),
      noteTiming(tail->Head), tail->Head->PlayedTime);
  const long long tailDiff = chart_timing::subtract(releasedTime, noteTiming(tail));
  if (judge.rules().ruleset == GameplayRuleset::LR2) {
    const JudgeResult head = gameplay::normalizeLongNoteReleaseJudge(headJudge);
    if (gameplay::timingMagnitude(tailDiff) <= 120'000) {
      return head;
    }
    return head.judgement == Bad &&
                   gameplay::timingMagnitude(head.Diff) > gameplay::timingMagnitude(tailDiff)
               ? head
               : JudgeResult(Bad, tailDiff);
  }
  const JudgeResult tailJudge = judge.judgeAt(
      gameplay::judgeRoleFor(tail, chartMeta, longNoteModeOverride),
      noteTiming(tail), releasedTime);
  return gameplay::normalizeLongNoteReleaseJudge(
      gameplay::timingMagnitude(tailJudge.Diff) > gameplay::timingMagnitude(headJudge.Diff)
          ? tailJudge : headJudge);
}

bool longNoteTailJudgedBeforeTiming(const bms_parser::LongNote *longNote,
                                    long long judgedTime) {
  return longNote != nullptr && longNote->IsTail() &&
         longNote->Timeline != nullptr && longNote->Head != nullptr &&
         judgedTime < longNote->Timeline->Timing;
}

void markLongNoteMissed(bms_parser::LongNote *longNote, long long judgedTime,
                        bool dead = true) {
  if (longNote == nullptr) {
    return;
  }
  longNote->IsPlayed = true;
  longNote->IsDead = dead;
  longNote->PlayedTime = judgedTime;
  longNote->IsHolding = false;
}

void markReplayMissedNote(bms_parser::Note *note, long long judgedTime) {
  if (note == nullptr) {
    return;
  }
  note->IsPlayed = true;
  note->PlayedTime = judgedTime;
  if (auto *longNote = dynamic_cast<bms_parser::LongNote *>(note);
      longNote != nullptr) {
    note->IsDead = !longNoteTailJudgedBeforeTiming(longNote, judgedTime);
    longNote->IsHolding = false;
    if (longNote->IsTail() && longNote->Head != nullptr) {
      longNote->Head->IsHolding = false;
    } else if (!longNote->IsTail() && longNote->Tail != nullptr) {
      longNote->Tail->IsHolding = false;
    }
  } else {
    note->IsDead = true;
  }
}

using GameplayPlayOptionSelection = PlayfieldPlayOptionSelection;

GameplayPlayOptionSelection
gameplayPlayOptionSelection(const StartOptions &options) {
  GameplayPlayOptionSelection selection{.option = options.playOption,
                                        .seed = options.playOptionSeed,
                                        .option2 = options.playOption2,
                                        .seed2 = options.playOption2Seed};

  if (options.replayData != nullptr) {
    if (!selection.option.has_value()) {
      selection.option = options.replayData->playOption;
    }
    if (!selection.seed.has_value()) {
      selection.seed = options.replayData->playOptionSeed;
    }
    if (!selection.option2.has_value()) {
      selection.option2 = options.replayData->playOption2;
    }
    if (!selection.seed2.has_value()) {
      selection.seed2 = options.replayData->playOption2Seed;
    }
  }
  if (options.gbattleRecordData != nullptr) {
    if (!selection.option.has_value()) {
      selection.option = options.gbattleRecordData->playOption;
    }
    if (!selection.seed.has_value()) {
      selection.seed = options.gbattleRecordData->playOptionSeed;
    }
    if (!selection.option2.has_value()) {
      selection.option2 = options.gbattleRecordData->playOption2;
    }
    if (!selection.seed2.has_value()) {
      selection.seed2 = options.gbattleRecordData->playOption2Seed;
    }
  }

  return selection;
}

int gameplayRandomOptionIndex(const std::optional<std::string> &option) {
  return replay::projectedBeatorajaReplayOptionIndex(
             option.value_or("NORMAL"))
      .value_or(0);
}

std::string gameplayPlayOptionLabel(const GameplayPlayOptionSelection &selection) {
  const std::string label =
      play_options::formatPlayOptionLabel(selection.option, selection.seed,
                                          selection.option2, selection.seed2);
  return label.empty() ? "" : "Option: " + label;
}

Judge presentationJudgeForPolicy(
    const gameplay::GameplayPolicyBuildOutcome &outcome, int sourceRank) {
  Judge result(sourceRank);
  if (!outcome.policy.has_value()) {
    return result;
  }
  result.timingWindows.clear();
  for (const Judgement judgement : {PGreat, Great, Good, Bad, Kpoor}) {
    const auto window = outcome.policy->judge.window(
        gameplay::JudgeWindowContext::Normal, judgement);
    if (window.has_value()) {
      result.timingWindows[judgement] = {window->earlyMicros,
                                         window->lateMicros};
    }
  }
  return result;
}

bool gameplayHasSamePatternRandomization(const bms_parser::Chart &chart,
                                         const StartOptions &options) {
  std::optional<std::string> option = options.playOption;
  std::optional<std::string> option2 = options.playOption2;

  if (options.replayData != nullptr) {
    if (!option.has_value()) {
      option = options.replayData->playOption;
    }
    if (!option2.has_value()) {
      option2 = options.replayData->playOption2;
    }
  }
  if (options.gbattleRecordData != nullptr) {
    if (!option.has_value()) {
      option = options.gbattleRecordData->playOption;
    }
    if (!option2.has_value()) {
      option2 = options.gbattleRecordData->playOption2;
    }
  }

  return play_options::hasSamePatternRandomization(chart.Meta, option, option2);
}

bool prepareRetryChart(const bms_parser::ChartMeta &meta,
                       const StartOptions &sourceOptions,
                       std::unique_ptr<bms_parser::Chart> &retryChart,
                       StartOptions &retryOptions,
                       std::atomic_bool &cancelled,
                       const play_options::RetryChartLookup &lookup) {
  retryChart = play_options::parseVerifiedRetrySource(
      meta, meta.BmsPath, cancelled, lookup, [&](const auto &path) {
        return play_options::parseChart(path, cancelled, "retry");
      });
  if (retryChart == nullptr || cancelled) {
    return false;
  }
  if (sourceOptions.courseSession != nullptr) {
    applyCourseConstraintsToChart(*retryChart, sourceOptions.courseConstraints);
  }

  retryOptions = sourceOptions;
  retryOptions.startPosition = 0;
  retryOptions.autoPlay = false;
  retryOptions.replayData = nullptr;
  retryOptions.gbattleRecordData = nullptr;
  retryOptions.playOption.reset();
  retryOptions.playOptionSeed.reset();
  retryOptions.playOption2.reset();
  retryOptions.playOption2Seed.reset();
  retryOptions.ownsChart = true;

  std::optional<std::string> playOption = sourceOptions.playOption;
  std::optional<std::string> playOption2 = sourceOptions.playOption2;
  if (sourceOptions.replayData != nullptr) {
    if (!playOption.has_value()) {
      playOption = sourceOptions.replayData->playOption;
    }
    if (!playOption2.has_value()) {
      playOption2 = sourceOptions.replayData->playOption2;
    }
  }
  if (sourceOptions.gbattleRecordData != nullptr) {
    if (!playOption.has_value()) {
      playOption = sourceOptions.gbattleRecordData->playOption;
    }
    if (!playOption2.has_value()) {
      playOption2 = sourceOptions.gbattleRecordData->playOption2;
    }
  }

  if (retryOptions.practiceSession == nullptr && retryOptions.doublePlayFlip) {
    applyDoublePlayFlipToChart(*retryChart);
  }
  if (playOption.has_value() &&
      !play_options::applyPlayOptionModifier(
          *retryChart, *playOption, std::nullopt, 0, retryOptions.playOption,
          retryOptions.playOptionSeed, "retry")) {
    return false;
  }

  if (retryChart->Meta.IsDP && playOption2.has_value() &&
      !play_options::applyPlayOptionModifier(
          *retryChart, *playOption2, std::nullopt, 1, retryOptions.playOption2,
          retryOptions.playOption2Seed, "retry")) {
    return false;
  }

  applyEffectiveLongNoteModeToChart(*retryChart, retryOptions.longNoteMode);
  return true;
}

#if defined(DEBUG) || defined(_DEBUG)
constexpr bool kShowLaneStateOverlay = true;
#else
constexpr bool kShowLaneStateOverlay = false;
#endif

bool hasReachedFirstPlayableNote(const bms_parser::Chart &chart,
                                 long long gameplayTimeMicros) {
  for (const auto *measure : chart.Measures) {
    if (measure == nullptr) continue;
    for (const auto *timeline : measure->TimeLines) {
      if (timeline == nullptr || timeline->Timing > gameplayTimeMicros) continue;
      for (auto *note : timeline->Notes) {
        if (note != nullptr) return true;
      }
      for (auto *mine : timeline->LandmineNotes) {
        if (mine != nullptr) return true;
      }
    }
  }
  return false;
}

std::vector<bms_parser::Note *>
buildRealtimeGameplayNoteLookup(const bms_parser::Chart &chart) {
  return chart_playability::noteIdentities(chart).notes;
}

std::optional<gameplay::RealtimeTouchLayout>
buildRealtimeTouchLayout(const PlayfieldPresentation &presentation,
                         gameplay::VirtualControllerLayoutCache &controllerCache,
                         bool dragMode, const bms_parser::ChartMeta &chartMeta,
                         const input::VirtualControllerConfig &virtualController,
                         input::PlayfieldTouchConfig touchConfig,
                         const gameplay::RealtimeTouchUiTransform &transform) {
  auto layout = presentation.touchLayout();
  layout.dragMode = dragMode;
  layout.touchConfig = touchConfig;
  const auto &controller = currentVirtualControllerLayout(
      controllerCache, virtualController, chartMeta.KeyMode, transform);
  auto controllerRegions =
      gameplay::makeVirtualControllerTouchRegions(controller, transform);
  if (!controllerRegions.empty()) {
    layout.laneRegions.insert(
        layout.laneRegions.begin(),
        std::make_move_iterator(controllerRegions.begin()),
        std::make_move_iterator(controllerRegions.end()));
    if (layout.revision == 0) {
      layout.revision = 1;
    }
  }
  if (layout.revision == 0 ||
      (layout.laneRegions.empty() &&
      (layout.laneCount == 0 || layout.lanes.size() < layout.laneCount ||
       layout.scratch.size() < layout.laneCount))) {
    return std::nullopt;
  }
  return layout;
}

ReplayEventAction
replayActionFromRealtime(gameplay::GameplayReplayAction action) {
  switch (action) {
  case gameplay::GameplayReplayAction::Release:
    return ReplayEventAction::Release;
  case gameplay::GameplayReplayAction::Miss:
    return ReplayEventAction::Miss;
  case gameplay::GameplayReplayAction::Mine:
    return ReplayEventAction::Mine;
  case gameplay::GameplayReplayAction::Gauge:
    return ReplayEventAction::Gauge;
  case gameplay::GameplayReplayAction::MultiBad:
    return ReplayEventAction::MultiBad;
  case gameplay::GameplayReplayAction::Press:
  default:
    return ReplayEventAction::Press;
  }
}
} // namespace

struct GamePlayScene::RealtimeGameplaySession {
  static constexpr std::size_t kAuxiliaryTouchCapacity = 4096;
  static constexpr std::size_t kInputCommandCapacity = 256;
  static constexpr std::size_t kStartSelectInputCapacity = 512;

  GamePlayScene *scene = nullptr;
  AudioWrapper *audio = nullptr;
  long long audioOffsetMicros = 0;
  std::uint64_t epoch = 0;
  std::atomic_bool acceptingTouch{false};
  std::atomic_bool acceptingNativeInput{false};
  std::atomic_bool keyboardTextFocused{false};
  std::mutex inputInterruptionMutex;
  std::atomic_bool inputInterrupted{false};
  std::atomic_bool inputFallbackReady{false};
  std::uint64_t inputInterruptionGeneration = 0; // Protected by inputInterruptionMutex.
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  input::apple::HostToSteadyTimestampSession touchTimestampSession;
#endif
  InputDeviceRegistry *inputRegistry = nullptr;
  std::vector<std::optional<audio::RealtimeSoundHandle>> soundHandles;
  std::vector<bms_parser::Note *> notes;
  std::unique_ptr<gameplay::RealtimeGameplayInputBridge> legacyInputBridge;
  std::unique_ptr<gameplay::RealtimeTouchInputRouter> touchRouter;
  std::mutex touchRouterMutex;
  gameplay::TouchPress routedTouchPress; // Protected by touchRouterMutex.
  gameplay::TouchPress legacyTouchPress; // Scene thread only.
  std::unique_ptr<input::RealtimePhysicalInputRouter> physicalInputRouter;
#if TARGET_OS_ANDROID
  std::unique_ptr<input::AndroidRealtimeInputGate> androidPhysicalInputGate;

#endif
  // Presentation owns the coordinator; native callbacks read only a copy.
  void publishKeyboardTextFocus() {
    const auto *coordinator = scene == nullptr ? nullptr :
        dynamic_cast<const PlayfieldPresentationCoordinator *>(scene->presentation);
    const bool focused = coordinator != nullptr && coordinator->hasFocusedTextInput();
#if TARGET_OS_ANDROID
    const std::lock_guard lock(inputInterruptionMutex);
    if (androidPhysicalInputGate != nullptr) {
      androidPhysicalInputGate->setKeyboardTextFocused(focused, nowMicros());
    }
#else
    const std::lock_guard lock(inputInterruptionMutex);
    const bool previouslyFocused = keyboardTextFocused.exchange(focused, std::memory_order_acq_rel);
    if (focused && !previouslyFocused && physicalInputRouter != nullptr)
      physicalInputRouter->disconnectDevice("keyboard", nowMicros());
#endif
  }
  gameplay::BoundedMpscQueue<input::LogicalInputTransition,
                             kInputCommandCapacity>
      inputCommands;
  std::atomic_bool inputCommandOverflow{false};
  gameplay::BoundedMpscQueue<gameplay::StartSelectControlInput,
                             kStartSelectInputCapacity>
      startSelectInputs;
  std::atomic_bool startSelectInputOverflow{false};
  std::array<bool, 6> registryRealtimeClasses{};
  gameplay::BoundedMpscQueue<gameplay::RealtimeTouchSample,
                             kAuxiliaryTouchCapacity>
      auxiliaryTouches;
  std::atomic_bool auxiliaryTouchOverflow{false};
  std::atomic_bool touchRoutingRecoveryRequested{false};
  gameplay::RealtimeTouchPresentationDispatcher presentationTouches;
  gameplay::RealtimeTouchHitSnapshotPublication touchHitSnapshots;
  gameplay::RealtimeTouchHitCaptureTracker rawHitCaptures;
  std::atomic<std::uint64_t> requestedHitCaptureReset{0};
  std::uint64_t appliedRawHitCaptureReset = 0;
  bool resultTransferred = false;
  std::uint64_t appliedSnapshotGeneration = 0;
  std::uint64_t appliedNoteRevision = 0;
  std::uint64_t appliedGraphJudgementRevision = 0;
  std::uint64_t appliedGraphGaugeRevision = 0;
  std::uint64_t appliedTransactionSequence = 0;
  std::size_t visualMeasureIndex = 0;
  std::size_t visualTimelineIndex = 0;
  gameplay::RealtimeTouchLayoutRefreshKey layoutRefreshKey;
  bool touchHitSnapshotDirty = true;
  bool touchIngressDesired = false;
  // Join the worker before its router, queues and mutex are destroyed.
  std::unique_ptr<gameplay::RealtimeGameplayWorker> worker;
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  std::unique_ptr<input::native_touch::RawTouchRegistration> nativeTouchRegistration;

  void cancelNativeUiTouches() {
    if (nativeTouchRegistration == nullptr || scene == nullptr) return;
    const auto cancelled = nativeTouchRegistration->cancelUiTouches();
    for (std::size_t index = 0; index < cancelled.size; ++index) {
      SDL_Event event{};
      event.type = SDL_EVENT_FINGER_CANCELED;
      event.tfinger.touchID = 1;
      event.tfinger.fingerID =
          static_cast<SDL_FingerID>(cancelled.events[index].pointerId) + 1;
      event.tfinger.x = cancelled.events[index].x;
      event.tfinger.y = cancelled.events[index].y;
      for (auto *view : scene->views) view->notifyPointerEventConsumed(event);
    }
    scene->resetCoursePauseHold();
  }
#endif
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  std::unique_ptr<NativeCallbackLifetime> touchCallbackLifetime;
#endif
  // Detach native callbacks before any of their session dependencies die.
  std::unique_ptr<gameplay::RealtimeGameplayInputRegistration> inputRegistration;

  void enqueueStartSelectInput(
      const gameplay::RealtimeGameplayInput &input) noexcept {
    if (!input.hasReplayControl) {
      return;
    }
    if (!gameplay::tracksStartSelectInput(input.replayControl.kind, input.replayOnly)) {
      return;
    }
    if (!startSelectInputs.tryPush(
            {.control = input.replayControl,
             .pressed = input.type == gameplay::RealtimeGameplayInputType::Press,
             .timestampMicros = input.steadyTimestampMicros,
             .analogScratch = input.analogScratch})) {
      startSelectInputOverflow.store(true, std::memory_order_release);
    }
  }

  void enqueueAnalogScratchTicks(replay::LogicalControl control, int ticks,
                                 std::int64_t timestampMicros) noexcept {
    if (worker == nullptr || ticks <= 0 ||
        (control.kind != replay::LogicalControlKind::ScratchClockwise &&
         control.kind != replay::LogicalControlKind::ScratchCounterClockwise)) {
      return;
    }
    if (!startSelectInputs.tryPush(
            {.control = control,
             .timestampMicros = timestampMicros,
             .analogScratch = true,
             .analogScratchTicks = ticks})) {
      startSelectInputOverflow.store(true, std::memory_order_release);
    }
  }

  void populateImmutableHit(gameplay::RealtimeTouchSample &sample) {
    const auto requested =
        requestedHitCaptureReset.load(std::memory_order_acquire);
    if (appliedRawHitCaptureReset != requested) {
      rawHitCaptures.reset();
      appliedRawHitCaptureReset = requested;
    }
    const auto snapshot = touchHitSnapshots.acquire();
    static const gameplay::RealtimeTouchHitSnapshot emptySnapshot;
    const auto &published = snapshot ? *snapshot : emptySnapshot;
    gameplay::populateRealtimeTouchPresentationMetadata(
        sample, published, rawHitCaptures);
  }

  void requestHitCaptureReset() noexcept {
    requestedHitCaptureReset.fetch_add(1, std::memory_order_release);
  }

  [[nodiscard]] bool
  registryRealtimeEnabled(input::DeviceClass deviceClass) const noexcept {
    const auto index = static_cast<std::size_t>(deviceClass);
    return index < registryRealtimeClasses.size() &&
           registryRealtimeClasses[index];
  }

  static std::optional<std::int64_t>
  mapSteadyToSong(void *context, std::int64_t steadyMicros) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (session.audio == nullptr) {
      return std::nullopt;
    }
    const auto rawSongTime =
        session.audio->songTimeMicrosAtSteadyMicros(steadyMicros);
    if (!rawSongTime.has_value()) {
      return std::nullopt;
    }
    return *rawSongTime + session.audioOffsetMicros;
  }

  static std::optional<std::int64_t> currentSongTime(void *context) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (session.audio != nullptr && session.audio->isClockPaused()) {
      return session.audio->getTimeMicros() + session.audioOffsetMicros;
    }
    return mapSteadyToSong(context, nowMicros());
  }

  void interruptInput(const input::InputInterruption &interruption) {
    const std::lock_guard lock(inputInterruptionMutex);
    if (interruption.fallbackReady) {
      if (inputInterrupted.load(std::memory_order_acquire)) {
        inputFallbackReady.store(true, std::memory_order_release);
      }
      return;
    }
    ++inputInterruptionGeneration;
    inputFallbackReady.store(false, std::memory_order_release);
    inputInterrupted.store(true, std::memory_order_release);
    if (physicalInputRouter != nullptr) {
      // Release held controls while gameplay continues. The sink accepts
      // releases through the handoff gate, but rejects stale new presses.
      physicalInputRouter->cancelInputs(interruption.timestampMicros);
      physicalInputRouter->setGameplayEnabled(false, interruption.timestampMicros);
    }
  }

  static bool
  reserveAudio(void *context, gameplay::NoteId noteId,
               gameplay::RealtimeGameplayAudioReservation &reservation) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (noteId >= session.soundHandles.size()) {
      return false;
    }
    if (!session.soundHandles[noteId].has_value()) {
      reservation.value = 0;
      reservation.requiresCommit = false;
      return true;
    }
    const auto reserved = session.audio->tryReserveRealtimeSoundCommand();
    if (!reserved.has_value()) {
      return false;
    }
    reservation.value = reserved->cursor;
    reservation.requiresCommit = true;
    return true;
  }

  static bool
  commitAudio(void *context,
              gameplay::RealtimeGameplayAudioReservation reservation,
              gameplay::NoteId noteId) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (noteId >= session.soundHandles.size()) {
      return false;
    }
    const auto &handle = session.soundHandles[noteId];
    if (!handle.has_value()) {
      return true;
    }
    return session.audio->commitRealtimeKeysound(
        {.cursor = static_cast<std::uint32_t>(reservation.value)}, *handle,
        0, static_cast<std::uint64_t>(noteId) + 1);
  }

  static bool setAudioGain(void *context,
                           gameplay::RealtimeGameplayAudioReservation reservation,
                           gameplay::NoteId noteId, float gain) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (!reservation.requiresCommit) return true;
    return session.audio->commitRealtimeVoiceGain(
        {.cursor = static_cast<std::uint32_t>(reservation.value)},
        static_cast<std::uint64_t>(noteId) + 1, gain);
  }

  static void
  cancelAudio(void *context,
              gameplay::RealtimeGameplayAudioReservation reservation,
              gameplay::NoteId noteId) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (!reservation.requiresCommit || noteId >= session.soundHandles.size() ||
        !session.soundHandles[noteId].has_value()) {
      return;
    }
    session.audio->cancelRealtimeSoundCommand(
        {.cursor = static_cast<std::uint32_t>(reservation.value)});
  }

  static bool emitTouchInput(void *context,
                             const gameplay::RealtimeGameplayInput &input) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (!gameplay::realtimeTouchRouterTransitionCanReachWorker(
            session.acceptingTouch.load(std::memory_order_acquire),
            session.worker != nullptr)) {
      return false;
    }
    auto owned = input;
    owned.source = gameplay::RealtimeGameplayInputSource::Touch;
    // A platter in 4K/6K/8K controls Start/Select without creating a note
    // input or an invalid scratch event in the chart's replay stream.
    if (owned.lane < 0 && owned.hasReplayControl &&
        replay::isDirectionalScratchControl(owned.replayControl.kind)) {
      session.enqueueStartSelectInput(owned);
      return true;
    }
    const bool accepted = session.worker->enqueueInput(owned, &session.routedTouchPress);
    if (accepted) {
      session.enqueueStartSelectInput(owned);
    }
    return accepted;
  }

  static void maintainTouchInput(void *context,
                                 std::int64_t steadyTimestampMicros) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (!session.acceptingTouch.load(std::memory_order_acquire)) return;
    std::lock_guard lock(session.touchRouterMutex);
    if (!session.acceptingTouch.load(std::memory_order_acquire) ||
        session.inputInterrupted.load(std::memory_order_acquire) ||
        (session.scene != nullptr &&
         session.scene->context.appInBackground.load(std::memory_order_acquire)) ||
        session.touchRouter == nullptr) {
      return;
    }
    if (!session.touchRouter->advanceSpinScratch(steadyTimestampMicros)) {
      session.acceptingTouch.store(false, std::memory_order_release);
      session.touchRoutingRecoveryRequested.store(true,
                                                  std::memory_order_release);
    }
  }

  static void emitTouchAnalogScratchTicks(void *context,
                                          replay::LogicalControl control,
                                          int ticks,
                                          std::int64_t timestampMicros) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    session.enqueueAnalogScratchTicks(control, ticks, timestampMicros);
  }

  static bool emitLegacyInput(void *context,
                              const gameplay::RealtimeGameplayInput &input) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (session.inputInterrupted.load(std::memory_order_acquire) &&
        input.type != gameplay::RealtimeGameplayInputType::Release) return true;
    return session.worker != nullptr && session.worker->enqueueInput(input, &session.legacyTouchPress);
  }

  bool prepareLegacyInput(gameplay::RealtimeGameplayInputType type, int lane,
                          int compensateLane, bool backSpin,
                          std::int64_t inputDelayMicros,
                          std::int64_t timestampMicros = 0) {
    return legacyInputBridge != nullptr &&
           legacyInputBridge->prepare(type, lane, compensateLane, backSpin,
                                      timestampMicros != 0 ? timestampMicros : nowMicros(),
                                      inputDelayMicros);
  }

  bool emitLegacyApplied(int physicalLane, replay::LogicalControl control,
                         bool hasReplayControl, bool pressed,
                         bool replayOnly, std::int64_t timestampMicros) {
    return legacyInputBridge != nullptr &&
           legacyInputBridge->emitApplied(physicalLane, control,
                                          hasReplayControl, pressed,
                                          replayOnly, timestampMicros != 0
                                              ? timestampMicros : nowMicros());
  }

  static bool scratchLongNoteHeld(void *context, int lane) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (session.worker == nullptr || lane < 0) {
      return false;
    }
    auto snapshot = session.worker->acquireLatestSnapshot();
    return snapshot && static_cast<std::size_t>(lane) <
                           snapshot->longNoteHoldingByLane.size() &&
           snapshot->longNoteHoldingByLane[static_cast<std::size_t>(lane)];
  }

  static bool cancelTouchLifecycle(
      void *context, const gameplay::RealtimeTouchSample &sample) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (session.auxiliaryTouches.tryPush(sample)) {
      return true;
    }
    session.auxiliaryTouchOverflow.store(true, std::memory_order_release);
    return false;
  }

  static PresentationTouchResult beginPresentationTouch(
      void *context, const PresentationTouchEvent &event) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    return session.scene != nullptr && session.scene->presentation != nullptr
               ? session.scene->presentation->beginPresentationTouch(event)
               : PresentationTouchResult{};
  }

  static PresentationTouchResult updatePresentationTouch(
      void *context, const PresentationTouchEvent &event) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    return session.scene != nullptr && session.scene->presentation != nullptr
               ? session.scene->presentation->updatePresentationTouch(event)
               : PresentationTouchResult{};
  }

  static PresentationTouchResult endPresentationTouch(
      void *context, const PresentationTouchEvent &event, bool cancelled) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    return session.scene != nullptr && session.scene->presentation != nullptr
               ? session.scene->presentation->endPresentationTouch(event,
                                                                    cancelled)
               : PresentationTouchResult{};
  }

  static void cancelPresentationTouches(void *context,
                                        long long eventMicros) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (session.scene != nullptr && session.scene->presentation != nullptr) {
      session.scene->presentation->cancelPresentationTouches(eventMicros);
    }
  }

  static bool
  emitPhysicalInput(void *context,
                    const input::RealtimePhysicalInputTransition &transition) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (transition.type ==
        input::RealtimePhysicalInputTransitionType::Command) {
      if (session.inputInterrupted.load(std::memory_order_acquire)) {
        return true;
      }
      if (const auto control = scratchCommandControl(transition.command)) {
        session.enqueueStartSelectInput({
            .type = transition.command.pressed ? gameplay::RealtimeGameplayInputType::Press
                                               : gameplay::RealtimeGameplayInputType::Release,
            .steadyTimestampMicros = transition.steadyTimestampMicros,
            .hasReplayControl = true, .replayControl = *control});
        return true;
      }
      if (!session.inputCommands.tryPush(transition.command)) {
        session.inputCommandOverflow.store(true, std::memory_order_release);
        return false;
      }
      return true;
    }
    if (session.inputInterrupted.load(std::memory_order_acquire) &&
        transition.type != input::RealtimePhysicalInputTransitionType::Release) return false;
    if (session.worker == nullptr) {
      return false;
    }
    const gameplay::RealtimeGameplayInput input{
        .epoch = session.epoch,
         .type = transition.type ==
                         input::RealtimePhysicalInputTransitionType::Press
                     ? gameplay::RealtimeGameplayInputType::Press
                     : gameplay::RealtimeGameplayInputType::Release,
         .source = gameplay::RealtimeGameplayInputSource::Physical,
         .lane = transition.lane,
         .compensateLane = transition.lane,
         .backSpin = transition.backSpin,
         .steadyTimestampMicros = transition.steadyTimestampMicros,
         .hasReplayControl = transition.hasReplayControl,
        .replayControl = transition.replayControl,
        .replayOnly = transition.replayOnly};
    const bool accepted = session.worker->enqueueInput(input);
    if (accepted) {
      session.enqueueStartSelectInput(input);
    }
    return accepted;
  }

  static bool SDLCALL sdlInputWatch(void *context, SDL_Event *event) {
    if (context == nullptr || event == nullptr) {
      return 0;
    }
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (!session.acceptingNativeInput.load(std::memory_order_acquire) ||
        session.inputRegistry == nullptr ||
        session.physicalInputRouter == nullptr) {
      return 0;
    }
#if TARGET_OS_ANDROID
    if (session.androidPhysicalInputGate != nullptr) {
      if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
          event->type == SDL_EVENT_WILL_ENTER_BACKGROUND) {
        const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
        session.androidPhysicalInputGate->setFocused(false, nowMicros());
        return 0;
      }
      if (event->type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
        const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
        session.androidPhysicalInputGate->setFocused(true, nowMicros());
        return 0;
      }
    }
#elif TARGET_OS_IPHONE
    if (event->type == SDL_EVENT_WILL_ENTER_BACKGROUND ||
        event->type == SDL_EVENT_DID_ENTER_BACKGROUND ||
        event->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
        event->type == SDL_EVENT_WINDOW_HIDDEN || event->type == SDL_EVENT_WINDOW_MINIMIZED) {
      // UIKit may already be inactive. Release published physical controls
      // before closing delivery, without waiting for the scene owner's frame.
      const auto timestamp = static_cast<std::uint64_t>(nowMicros());
      session.interruptInput({input::DeviceClass::Keyboard, timestamp, false});
      session.interruptInput({input::DeviceClass::Keyboard, timestamp, true});
      return 0;
    }
    if (!IOSApplicationActive()) return 0;
    if ((event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_KEY_UP) &&
        session.keyboardTextFocused.load(std::memory_order_acquire)) return 0;
#else
    if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST ||
        event->type == SDL_EVENT_WINDOW_HIDDEN || event->type == SDL_EVENT_WINDOW_MINIMIZED) {
      // Release held controls immediately even while the scene owner is busy.
      // Focus loss changes input ownership, never the playback clock.
      const auto timestamp = static_cast<std::uint64_t>(nowMicros());
      session.interruptInput({input::DeviceClass::Keyboard, timestamp, false});
      session.interruptInput({input::DeviceClass::Keyboard, timestamp, true});
      return 0;
    }
    if ((event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_KEY_UP) &&
        session.keyboardTextFocused.load(std::memory_order_acquire)) return 0;
#endif
    if (const auto disconnected =
            session.inputRegistry->realtimeDisconnectedSdlDevice(*event);
        disconnected.has_value()) {
#if TARGET_OS_ANDROID
      const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
      session.androidPhysicalInputGate->disconnectDevice(*disconnected, nowMicros());
#else
      const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
      session.physicalInputRouter->disconnectDevice(*disconnected, nowMicros());
#endif
      return 0;
    }
    if (session.scene != nullptr &&
        session.scene->context.appInBackground.load(std::memory_order_acquire)) return 0;
    std::array<input::PhysicalInputEvent, 4> physicalInputs{};
    const std::size_t inputCount =
        session.inputRegistry->translateRealtimeSdlInputs(*event,
                                                          physicalInputs,
                                                          true);
    if (inputCount == 0) return 0;
    const std::int64_t timestamp = nowMicros();
#if TARGET_OS_ANDROID
    // Translation locks the SDL device map. Do not hold the lifecycle mutex
    // there: MIDI registry callbacks can run while holding the registry queue.
    const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
    if (!session.acceptingNativeInput.load(std::memory_order_acquire) ||
        (session.scene != nullptr &&
         session.scene->context.appInBackground.load(std::memory_order_acquire))) return 0;
#else
    const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
    if (!session.acceptingNativeInput.load(std::memory_order_acquire) ||
        (session.scene != nullptr &&
         session.scene->context.appInBackground.load(std::memory_order_acquire))) return 0;
#if TARGET_OS_IPHONE
    if (!IOSApplicationActive()) return 0;
#endif
    if ((event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_KEY_UP) &&
        session.keyboardTextFocused.load(std::memory_order_acquire)) return 0;
#endif
    for (std::size_t index = 0; index < inputCount; ++index) {
      const auto &physical = physicalInputs[index];
      if (physical.control.deviceClass != input::DeviceClass::Keyboard &&
          physical.control.deviceClass != input::DeviceClass::GameController &&
          physical.control.deviceClass != input::DeviceClass::Joystick) {
        continue;
      }
      const auto eventTime = physical.timestampMicros == 0 ? timestamp
          : input::rebaseTimestampMicros(physical.timestampMicros,
                                         SDL_GetTicksNS() / 1000, timestamp);
#if TARGET_OS_ANDROID
      session.androidPhysicalInputGate->consume(physical, eventTime);
#else
      session.physicalInputRouter->consume(physical, eventTime);
#endif
    }
    return 0;
  }

  static void registryRealtimeInput(void *context,
                                    const input::PhysicalInputEvent &event) {
    if (context == nullptr) {
      return;
    }
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
#if TARGET_OS_IPHONE
    if (!IOSApplicationActive()) return;
#endif
    if ((session.scene != nullptr &&
         session.scene->context.appInBackground.load(std::memory_order_acquire)) ||
        !session.acceptingNativeInput.load(std::memory_order_acquire) ||
        session.physicalInputRouter == nullptr ||
        !session.registryRealtimeEnabled(event.control.deviceClass)) {
      return;
    }
#if !TARGET_OS_ANDROID
    if (event.control.deviceClass == input::DeviceClass::Keyboard &&
        session.keyboardTextFocused.load(std::memory_order_acquire)) return;
#endif
    std::int64_t timestamp = nowMicros();
    if (event.timestampMicros != 0) {
      if (event.timestampDomain ==
          input::InputTimestampDomain::SdlTicks) {
        timestamp = input::rebaseTimestampMicros(
            event.timestampMicros, SDL_GetTicksNS() / 1000, timestamp);
      } else {
        timestamp = event.timestampMicros >
                            static_cast<std::uint64_t>(
                                std::numeric_limits<std::int64_t>::max())
                        ? std::numeric_limits<std::int64_t>::max()
                        : static_cast<std::int64_t>(event.timestampMicros);
      }
    }
#if TARGET_OS_ANDROID
    session.androidPhysicalInputGate->consume(event, timestamp);
#else
    session.physicalInputRouter->consume(event, timestamp);
#endif
  }

  static void registryRealtimeDevice(void *context,
                                     const input::InputDeviceSnapshot &device) {
    if (context == nullptr || device.connected) {
      return;
    }
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
    if (!session.acceptingNativeInput.load(std::memory_order_acquire) ||
        session.physicalInputRouter == nullptr ||
        !session.registryRealtimeEnabled(device.deviceClass)) {
      return;
    }
#if TARGET_OS_ANDROID
    session.androidPhysicalInputGate->disconnectDevice(device.stableId, nowMicros());
#else
    session.physicalInputRouter->disconnectDevice(device.stableId, nowMicros());
#endif
  }

  // Both native producers use published geometry only. Keep routing, auxiliary
  // publication, and release acknowledgement atomic with lifecycle cancellation.
  static void consumeTouchSampleLocked(RealtimeGameplaySession &session,
                                       gameplay::RealtimeTouchSample sample,
                                       bool terminalCancellation = false) {
    if (!session.acceptingTouch.load(std::memory_order_acquire) ||
        session.touchRouter == nullptr) return;
    const auto phase = sample.phase;
    const bool terminalRelease = phase == gameplay::RealtimeTouchPhase::Up ||
        (terminalCancellation && phase == gameplay::RealtimeTouchPhase::Cancel);
    session.populateImmutableHit(sample);
    sample.excludedFromGameplay =
        sample.presentationHit.kind != PresentationUiControlKind::None &&
        sample.presentationHit.kind !=
            PresentationUiControlKind::VirtualController;
    gameplay::RealtimeTouchRoutingDisposition disposition =
        gameplay::RealtimeTouchRoutingDisposition::RetryRequired;
    {
      if (session.touchRouter != nullptr) {
        // Android cancellation ends a contact permanently. Reuse the router's
        // transactional Up release while retaining Cancel metadata for replay
        // and presentation. UIKit retains its separate continuation grace.
        auto routingSample = sample;
        if (terminalRelease) routingSample.phase = gameplay::RealtimeTouchPhase::Up;
        session.routedTouchPress = {};
        disposition = session.touchRouter->consumeForPublication(routingSample, &session.routedTouchPress);
        sample.press = session.routedTouchPress;
      }
    }
    bool auxiliaryPublished = false;
    if (gameplay::realtimeTouchRoutingPublishesAuxiliary(disposition)) {
      if (!session.auxiliaryTouches.tryPush(sample)) {
        // Stop admitting later callbacks until the game thread drains and
        // transactionally cancels every ownership domain.
        session.acceptingTouch.store(false, std::memory_order_release);
        session.auxiliaryTouchOverflow.store(true, std::memory_order_release);
      } else {
        auxiliaryPublished = true;
      }
    } else if (gameplay::realtimeTouchRoutingRequiresRecovery(disposition)) {
      // The sample was not accepted by the router, so publishing it to
      // presentation/replay would create mismatched ownership. Fail closed;
      // the normal overflow recovery releases the old contact and republishes
      // a clean snapshot before ingress resumes.
      session.acceptingTouch.store(false, std::memory_order_release);
      session.touchRoutingRecoveryRequested.store(true,
                                                  std::memory_order_release);
    }
    if (terminalRelease && auxiliaryPublished) {
      if (session.touchRouter == nullptr ||
          !session.touchRouter->acknowledgePublishedRelease(sample.fingerId)) {
        session.acceptingTouch.store(false, std::memory_order_release);
        session.touchRoutingRecoveryRequested.store(true,
                                                    std::memory_order_release);
      }
    }
    bool cancellationAcknowledged = false;
    if (phase == gameplay::RealtimeTouchPhase::Cancel &&
        !terminalRelease && auxiliaryPublished) {
      cancellationAcknowledged =
          session.touchRouter != nullptr &&
          session.touchRouter->acknowledgePublishedCancellation(
              sample.fingerId);
      if (!cancellationAcknowledged) {
        session.acceptingTouch.store(false, std::memory_order_release);
        session.touchRoutingRecoveryRequested.store(true,
                                                    std::memory_order_release);
      }
    }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
    if (phase == gameplay::RealtimeTouchPhase::Cancel &&
        gameplay::realtimeTouchShouldScheduleCancelExpiry(
            disposition, auxiliaryPublished, cancellationAcknowledged)) {
      scheduleCancelledTouchExpiry(session, sample);
    }
#endif
  }

  static void sdlTouchSink(RealtimeGameplaySession &session, const SDL_Event &event,
                           std::uint64_t timestampMicros) {
    std::lock_guard lock(session.touchRouterMutex);
    if (!session.acceptingTouch.load(std::memory_order_acquire) ||
        session.inputInterrupted.load(std::memory_order_acquire) ||
        (session.scene != nullptr &&
         session.scene->context.appInBackground.load(std::memory_order_acquire))) return;
    const auto snapshot = session.touchHitSnapshots.acquire();
    if (!snapshot) return;
    auto sample = gameplay::realtimeTouchSampleFromSdl(
        event, timestampMicros, snapshot->uiTransform);
    if (sample) consumeTouchSampleLocked(session, *sample, /*terminalCancellation=*/true);
  }

  static void nativeRawTouchSink(const input::native_touch::RawTouchEvent &event,
                                  void *context) {
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    std::lock_guard lock(session.touchRouterMutex);
    if (!session.acceptingTouch.load(std::memory_order_acquire) ||
        session.inputInterrupted.load(std::memory_order_acquire) ||
        (session.scene != nullptr &&
         session.scene->context.appInBackground.load(std::memory_order_acquire))) return;
    using input::native_touch::TouchPhase;
    gameplay::RealtimeTouchSample sample{
        .fingerId = static_cast<std::int64_t>(event.pointerId) + 1,
        .phase = event.phase == TouchPhase::Down ? gameplay::RealtimeTouchPhase::Down
            : event.phase == TouchPhase::Up ? gameplay::RealtimeTouchPhase::Up
            : event.phase == TouchPhase::Cancel ? gameplay::RealtimeTouchPhase::Cancel
                                               : gameplay::RealtimeTouchPhase::Move,
        .normalizedX = event.x, .normalizedY = event.y,
        .steadyTimestampMicros = event.steadyTimestampMicros};
    consumeTouchSampleLocked(session, sample, /*terminalCancellation=*/!TARGET_OS_IPHONE);
  }

#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  struct CancelledTouchExpiry {
    void *lifetimeToken = nullptr;
    gameplay::RealtimeTouchSample sample;
  };

  static void expireCancelledTouch(void *context) {
    std::unique_ptr<CancelledTouchExpiry> expiry(
        static_cast<CancelledTouchExpiry *>(context));
    if (!expiry) {
      return;
    }
    auto lease = NativeCallbackLifetime::acquire(expiry->lifetimeToken);
    auto *session = lease.ownerAs<RealtimeGameplaySession>();
    if (session == nullptr) {
      return;
    }
    gameplay::RealtimeTouchRoutingDisposition disposition =
        gameplay::RealtimeTouchRoutingDisposition::Inert;
    {
      std::lock_guard lock(session->touchRouterMutex);
      if (session->touchRouter == nullptr) {
        return;
      }
      disposition =
          session->touchRouter->consumeForPublication(expiry->sample);
    }
    if (gameplay::realtimeTouchRoutingRequiresRecovery(disposition)) {
      session->acceptingTouch.store(false, std::memory_order_release);
      session->touchRoutingRecoveryRequested.store(true,
                                                    std::memory_order_release);
    }
  }

  static void scheduleCancelledTouchExpiry(
      RealtimeGameplaySession &session,
      const gameplay::RealtimeTouchSample &cancelSample) {
    if (session.touchCallbackLifetime == nullptr) {
      return;
    }
    auto *expiry = new (std::nothrow) CancelledTouchExpiry{
        .lifetimeToken = session.touchCallbackLifetime->token(),
        .sample = cancelSample,
    };
    if (expiry == nullptr) {
      SDL_LogWarn(SDL_LOG_CATEGORY_INPUT,
                  "Could not schedule cancelled-touch expiry");
      return;
    }
    expiry->sample.phase = gameplay::RealtimeTouchPhase::CancelExpired;
    expiry->sample.steadyTimestampMicros =
        cancelSample.steadyTimestampMicros >
                std::numeric_limits<std::int64_t>::max() - 50'000
            ? std::numeric_limits<std::int64_t>::max()
            : cancelSample.steadyTimestampMicros + 50'000;
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC),
                     dispatch_get_main_queue(), expiry,
                     &RealtimeGameplaySession::expireCancelledTouch);
  }

  static void SDLCALL rawTouchSink(const IOSRawTouchEvent *event,
                                   void *context) {
    if (event == nullptr || context == nullptr) {
      return;
    }
    auto &session = *static_cast<RealtimeGameplaySession *>(context);
    if (!session.acceptingTouch.load(std::memory_order_acquire) ||
        session.touchRouter == nullptr) {
      return;
    }
    gameplay::RealtimeTouchPhase phase;
    switch (event->phase) {
    case IOSRawTouchPhaseBegan:
      phase = gameplay::RealtimeTouchPhase::Down;
      break;
    case IOSRawTouchPhaseMoved:
      phase = gameplay::RealtimeTouchPhase::Move;
      break;
    case IOSRawTouchPhaseEnded:
      phase = gameplay::RealtimeTouchPhase::Up;
      break;
    case IOSRawTouchPhaseCancelled:
      phase = gameplay::RealtimeTouchPhase::Cancel;
      break;
    default:
      return;
    }
    gameplay::RealtimeTouchSample sample{
        .fingerId = event->fingerId,
        .phase = phase,
        .normalizedX = event->normalizedX,
        .normalizedY = event->normalizedY,
        .steadyTimestampMicros =
            session.touchTimestampSession.toSteadyMicros(
                event->timestampMicros),
    };
    std::lock_guard lock(session.touchRouterMutex);
    consumeTouchSampleLocked(session, sample);
  }
#endif
};

bool GamePlayScene::realtimeGameplayAuthorityActive() const noexcept {
  return realtimeGameplaySession != nullptr &&
         realtimeGameplaySession->worker != nullptr;
}

void GamePlayScene::acquireGameplaySkinForAttempt() {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  auto *coordinator =
      dynamic_cast<PlayfieldPresentationCoordinator *>(presentation);
  if (coordinator == nullptr || chart == nullptr) {
    return;
  }
  const skin::UiLogicalRect safeUiBounds = gameplaySkinSafeUiBounds();
  gameplaySkinSessionStopOwner.resetForNextSession();
  auto services = gameplaySkinSessionServices(context);
  services.stop = gameplaySkinSessionStopOwner.token();
  services.applyAudioVolume =
      [this](skin::SkinAudioVolumeWriterTarget target, float value) {
        applySkinAudioVolume(target, value);
      };
  services.applyPracticeItemScroll = [this](float position) {
    if (options.practiceSession != nullptr) {
      options.practiceSession->setSkinItemScrollPosition(position);
    }
  };
  services.applyPracticeMenuItem = [this](std::size_t index, bool increment) {
    if (options.practiceSession != nullptr) {
      (void)options.practiceSession->changeSkinMenuVisibleItem(index, increment);
    }
  };
  services.applyPracticeVisibleItems = [this](int count) {
    if (options.practiceSession != nullptr) {
      options.practiceSession->setSkinVisibleItemCount(count);
    }
  };
  auto result = createGameplaySkinSession(std::move(services), {
      .keyMode = presentationKeyMode(),
      .chartModel = &playfieldChartVisualModel,
      .initialState = &capturedPlayfieldVisualState,
      .initialProjection = &capturedPlayfieldProjection,
      .safeUiBounds = safeUiBounds,
  });
  if (result.disposition == GameplaySkinSessionDisposition::Failed) {
    gameplaySkinSessionStopOwner.requestStop();
    showPlaybackInitializationFailure(
        gameplaySkinFailureMessage(result.failure->diagnostic));
    return;
  }
  if (result.disposition == GameplaySkinSessionDisposition::Ready) {
    coordinator->installSkinSession(std::move(result.session));
    gameplaySkinSafeBoundsInitialized = true;
    gameplaySkinSafeBoundsX = safeUiBounds.x;
    gameplaySkinSafeBoundsY = safeUiBounds.y;
    gameplaySkinSafeBoundsWidth = safeUiBounds.width;
    gameplaySkinSafeBoundsHeight = safeUiBounds.height;
  } else {
    gameplaySkinSessionStopOwner.requestStop();
  }
#endif
}

bool GamePlayScene::shouldEnterPracticeMenu() const noexcept {
  return options.practiceSession != nullptr && !options.autoPlay &&
         !isReplayPlayback();
}

bool GamePlayScene::enterPracticeMenu() {
  if (!shouldEnterPracticeMenu() || chart == nullptr ||
      options.practiceSession == nullptr) {
    return false;
  }
  const bool retainedSkinMenuAttempt =
      options.practiceSession->hasActivatedSkinMenuAttempt();
  options.practiceSession->configureSkinMenu(
      {.lastTimelineMicros = playfieldChartVisualModel.timelines.empty()
                                 ? 0
                                 : playfieldChartVisualModel.timelines.back()
                                       .timeMicros,
       .judgeRank = practice::sourcePracticeJudgeRank(
           chart->Meta.KeyMode, chart->Meta.Rank,
           rulesetPolicyBuild.policy->judge.rules().effectiveJudgeRankPercent),
       .chartTotal = rulesetPolicyBuild.policy->gauge.effectiveTotal,
       .keyMode = playfieldChartVisualModel.keyCount,
       .random1P = gameplayRandomOptionIndex(options.playOption),
       .random2P = gameplayRandomOptionIndex(options.playOption2),
       .doublePlay = options.doublePlayFlip ? 1 : 0,
       .horizontalInputMode =
           practiceLegacyInputState(lanePressed,
                                    playfieldChartVisualModel.keyCount, chart->Meta.IsPopnFiveKey())
               .first,
       .inputTurbo = practiceLegacyInputState(
                         lanePressed, playfieldChartVisualModel.keyCount, chart->Meta.IsPopnFiveKey())
                         .second});
  ownedState = std::make_unique<RhythmState>(chart, false,
                                             rulesetPolicyBuild.policy->gauge);
  state = ownedState.get();
  state->configureGauge(options.gaugeType, options.gaugeAutoShift,
                        options.gaugeProfile, options.gaugeAutoShiftLowerBound);
  state->isPlaying = false;
  practiceMenuActive = true;
  practiceMenuStartRequested = false;
  practiceMenuPresentationStartMicros = nowMicros();
  practiceMenuStartBlockedUntilMicros = practiceMenuPresentationStartMicros + 1'000'000;
  capturePlayfieldVisualState(0, getVisualTimeMicros(0), false, false, true);
  acquireGameplaySkinForAttempt();
  if (presentation == nullptr) {
    return false;
  }
  if (presentation->activeMode() != PresentationMode::Skin) {
    practiceMenuActive = false;
    if (retainedSkinMenuAttempt) {
      const auto attempt = options.practiceSession->beginSkinMenuAttempt();
      return attempt.has_value() &&
             preparePracticeAttemptFromMenu(*attempt, "practice fallback");
    }
    if (!applyPracticePlayOptions(*chart, options, "practice fallback")) {
      showPlaybackInitializationFailure(
          "Practice play option could not be applied");
      return false;
    }
    rulesetPolicyBuild = buildGameplayRulesetPolicyAtPlayStart(
        options, *chart, context.settings.notePriorityMode);
    if (!rulesetPolicyBuild.built()) {
      showPlaybackInitializationFailure(rulesetPolicyBuild.diagnostic);
      return false;
    }
    ownedState = std::make_unique<RhythmState>(chart, false,
                                               rulesetPolicyBuild.policy->gauge);
    state = ownedState.get();
    state->configureGauge(options.gaugeType, options.gaugeAutoShift,
                          options.gaugeProfile, options.gaugeAutoShiftLowerBound);
    state->isPlaying = false;
    playfieldChartVisualModel =
        buildPlayfieldChartVisualModel(*chart, options.longNoteMode,
                                     rulesetPolicyBuild.policy->gauge.effectiveTotal);
    initializePlayfieldVisualNoteSources();
    if (playfieldVisualStateStore != nullptr) {
      playfieldVisualStateStore->resetModel(playfieldChartVisualModel);
    }
    attemptProvenance = captureScoreProvenanceAtPlayStart(
        options, chart->Meta, *rulesetPolicyBuild.policy);
    return true;
  }
  practiceMenuActive = true;
  if (const auto timing = presentation->selectedSkinGameplayTiming()) {
    const long long loadMillis = static_cast<long long>(timing->loadStartMillis) +
                                 timing->loadEndMillis;
    practiceMenuStartBlockedUntilMicros = std::max(
        practiceMenuStartBlockedUntilMicros,
        practiceMenuPresentationStartMicros + loadMillis * 1'000LL);
  }
  practiceMenuStartRequested = false;
  return true;
}

void GamePlayScene::consumePracticeMenuLaneInput(int lane, bool pressed) {
  if (!practiceMenuActive || chart == nullptr) {
    return;
  }
  const auto lanes = chart->Meta.GetTotalLaneIndices();
  if (std::ranges::find(lanes, lane) == lanes.end()) return;
  if (pressed && ((pauseLayout && pauseLayout->getVisible()) ||
                  context.appInBackground.load(std::memory_order_acquire))) return;
  lanePressed[lane] = pressed;
  practiceMenuInput.setLanePressed(chart->Meta.KeyMode, lane, pressed);
  if (options.practiceSession) {
    const auto [horizontal, turbo] = practiceLegacyInputState(lanePressed, chart->Meta.KeyMode, chart->Meta.IsPopnFiveKey());
    options.practiceSession->setSkinMenuInputModifiers(horizontal, turbo);
  }
  const auto keys = chart->Meta.GetKeyLaneIndices();
  if (keys.empty() || lane != keys.front()) {
    return;
  }
  // Retain a valid press until update() even if a quick touch Up is drained
  // in the same batch. Beatoraja's one-second guard belongs to Start/Select,
  // not to the duration of the first-key press.
  if (pressed && !startButtonPressed && !selectButtonPressed &&
      nowMicros() > practiceMenuStartBlockedUntilMicros) {
    practiceMenuStartRequested = true;
  }
}

bool GamePlayScene::preparePracticeAttemptFromMenu(
    const practice::SkinMenuAttemptPlan &attempt,
    std::string_view logContext) {
  const GameplaySkinPracticeSongInformation originalInformation(
      playfieldChartVisualModel);
  applySkinMenuAttemptPlanToStartOptions(options, attempt);
  if (!originalPracticeTotalNotes.has_value()) {
    originalPracticeTotalNotes = chart->Meta.TotalNotes;
  }
  practice::applySkinMenuPracticeModifier(*chart, attempt);
  if (!applyPracticePlayOptions(*chart, options, logContext)) {
    showPlaybackInitializationFailure(
        "Practice play option could not be applied");
    return false;
  }

  rulesetPolicyBuild = buildGameplayRulesetPolicyAtPlayStart(
      options, *chart, context.settings.notePriorityMode);
  if (!rulesetPolicyBuild.built()) {
    showPlaybackInitializationFailure(rulesetPolicyBuild.diagnostic);
    return false;
  }
  auto sourceJudgeRules =
      practice::sourcePracticeJudgeRules(chart->Meta.KeyMode, attempt.judgeRank);
  const auto &existingJudgeRules = rulesetPolicyBuild.policy->judge.rules();
  sourceJudgeRules.ruleset = existingJudgeRules.ruleset;
  sourceJudgeRules.keyMode = existingJudgeRules.keyMode;
  sourceJudgeRules.comboKpoor = existingJudgeRules.comboKpoor;
  sourceJudgeRules.singleMiss = existingJudgeRules.singleMiss;
  sourceJudgeRules.vanishBad = existingJudgeRules.vanishBad;
  sourceJudgeRules.normalReleaseMarginMicros = existingJudgeRules.normalReleaseMarginMicros;
  sourceJudgeRules.scratchReleaseMarginMicros = existingJudgeRules.scratchReleaseMarginMicros;
  sourceJudgeRules.candidateSelection = existingJudgeRules.candidateSelection;
  sourceJudgeRules.repeatedKpoor = existingJudgeRules.repeatedKpoor;
  sourceJudgeRules.multiBad = existingJudgeRules.multiBad;
  sourceJudgeRules.rejectsLateBadForLongNoteHead =
      existingJudgeRules.rejectsLateBadForLongNoteHead;
  rulesetPolicyBuild.policy->judge =
      gameplay::CompiledGameplayJudge::from(std::move(sourceJudgeRules));
  judge = Judge(3);
  judge.timingWindows.clear();
  for (const auto &window :
       rulesetPolicyBuild.policy->judge.rules()
           .contexts[static_cast<std::size_t>(
               gameplay::JudgeWindowContext::Normal)]
           .windows) {
    judge.timingWindows.emplace(window.judgement,
                                std::pair{window.earlyMicros,
                                          window.lateMicros});
  }
  judge.setAllowedNoteRange(practiceAllowedNoteRange(options));
  latePoorTiming = rulesetPolicyBuild.policy->judge.automaticPoorLateMicros();
  if (builtInPresentation != nullptr) {
    builtInPresentation->updateJudgeTimingWindows(judge.timingWindows);
  }
  playfieldChartVisualModel =
      buildPlayfieldChartVisualModel(*chart, options.longNoteMode,
                                     rulesetPolicyBuild.policy->gauge.effectiveTotal);
  originalInformation.restore(playfieldChartVisualModel);
  initializePlayfieldVisualNoteSources();
  if (playfieldVisualStateStore != nullptr) {
    playfieldVisualStateStore->resetModel(playfieldChartVisualModel);
  }
  ownedLaneInputController = std::make_unique<RhythmLaneInputController>(
      chart, presentationEventFanout, lanePressed, rulesetPolicyBuild.policy->judge,
      options.longNoteMode, practiceNoteRange());
  laneInputController = ownedLaneInputController.get();
  attemptProvenance = captureScoreProvenanceAtPlayStart(
      options, chart->Meta, *rulesetPolicyBuild.policy);
  return true;
}

void GamePlayScene::startPracticeAttemptFromMenu() {
  if (!practiceMenuActive || chart == nullptr ||
      options.practiceSession == nullptr) {
    return;
  }
  const auto attempt = options.practiceSession->skinMenuAttemptPlan();
  if (!attempt) return;
  auto configuration = options.practiceSession->configuration();
  configuration.gaugeType = attempt->gaugeType;
  configuration.startingGaugePercent = attempt->startingGaugePercent;
  configuration.gaugeAutoShift = options.gaugeAutoShift;
  configuration.gaugeAutoShiftLowerBound = options.gaugeAutoShiftLowerBound;
  if (practice::startsWithFailedGauge(configuration, *chart, options.ruleset,
                                    attempt->gaugeProfile)) {
    clearPracticeMenuInput();
    practiceGaugeWarningUntilMicros = nowMicros() + 2'500'000;
    return;
  }
  options.practiceSession->beginSkinMenuAttempt(*attempt);
  if (!preparePracticeAttemptFromMenu(*attempt, "practice")) return;
  clearPracticeMenuInput();
  if (inputHandler != nullptr) inputHandler->cancelInputState();
  practiceMenuActive = false;
  practiceMenuStartRequested = false;
  updatePracticeMenuControls();
  (void)reset();
}

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
void GamePlayScene::applySkinAudioVolume(
    skin::SkinAudioVolumeWriterTarget target, float value) {
  bool changed = false;
  switch (target) {
  case skin::SkinAudioVolumeWriterTarget::Master:
    changed = context.settings.audioVideo.audio.masterVolume != value;
    context.settings.audioVideo.audio.masterVolume = value;
    playfieldPresentationConfiguration.masterVolume = value;
    break;
  case skin::SkinAudioVolumeWriterTarget::Keysound:
    changed = context.settings.audioVideo.audio.keysoundVolume != value;
    context.settings.audioVideo.audio.keysoundVolume = value;
    playfieldPresentationConfiguration.keysoundVolume = value;
    break;
  case skin::SkinAudioVolumeWriterTarget::Bgm:
    changed = context.settings.audioVideo.audio.bgmVolume != value;
    context.settings.audioVideo.audio.bgmVolume = value;
    playfieldPresentationConfiguration.bgmVolume = value;
    break;
  }
  skinAudioSettingsDirty = skinAudioSettingsDirty || changed;

  // FloatPropertyFactory mutates Config.AudioConfig directly. Aso routes the
  // resulting three-field configuration through its live audio boundary,
  // without introducing a skin-specific range policy.
  (void)context.audioDeviceManager.applyMixer(context.settings.audioVideo.audio);
  if (playfieldVisualStateStore != nullptr) {
    playfieldVisualStateStore->setConfiguration(
        playfieldPresentationConfiguration);
  }
  if (presentation != nullptr) {
    presentation->configure(playfieldPresentationConfiguration);
  }
}
#endif

void GamePlayScene::refreshGameplayPresentationGeometry() {
  refreshLegacyTouchLayout();
  if (inputHandler != nullptr && presentation != nullptr &&
      presentation->activeMode() == PresentationMode::BuiltIn) {
    inputHandler->setPlayAreaWidth(playfieldPresentationConfiguration.playAreaWidth);
    const auto revision = presentation->touchLayoutRevision();
    if (inputLaneOrderRevision != revision) {
      const auto layout = presentation->touchLayout();
      if (!layout.lanes.empty()) {
        inputHandler->setTouchLaneOrder(layout.lanes);
        inputLaneOrderRevision = revision;
      }
    }
  } else {
    inputLaneOrderRevision.reset();
  }
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  auto *coordinator =
      dynamic_cast<PlayfieldPresentationCoordinator *>(presentation);
  if (coordinator == nullptr ||
      coordinator->activeMode() != PresentationMode::Skin) {
    return;
  }
  const skin::UiLogicalRect safeUiBounds = gameplaySkinSafeUiBounds();
  if (gameplaySkinSafeBoundsInitialized &&
      gameplaySkinSafeBoundsX == safeUiBounds.x &&
      gameplaySkinSafeBoundsY == safeUiBounds.y &&
      gameplaySkinSafeBoundsWidth == safeUiBounds.width &&
      gameplaySkinSafeBoundsHeight == safeUiBounds.height) {
    return;
  }
  coordinator->updateSkinViewportGeometry(safeUiBounds);
  gameplaySkinSafeBoundsInitialized = true;
  gameplaySkinSafeBoundsX = safeUiBounds.x;
  gameplaySkinSafeBoundsY = safeUiBounds.y;
  gameplaySkinSafeBoundsWidth = safeUiBounds.width;
  gameplaySkinSafeBoundsHeight = safeUiBounds.height;
#endif
}

void GamePlayScene::refreshLegacyTouchLayout() {
  if (inputHandler == nullptr || presentation == nullptr ||
      (!TARGET_OS_ANDROID && realtimeGameplayAuthorityActive())) {
    return;
  }
  inputHandler->setTouchLaneLayout(
      presentation->activeMode() == PresentationMode::Skin
          ? std::optional<gameplay::RealtimeTouchLayout>(presentation->touchLayout())
          : std::nullopt);
}

void GamePlayScene::clearPracticeMenuInput() {
  if (practiceMenuTouchInput) practiceMenuTouchInput->cancel(nowMicros());
  practiceMenuTouchInput.reset();
  practiceMenuTouchLayoutKey.reset();
  practiceMenuInput = {};
  practiceMenuStartRequested = false;
  if (practiceMenuActive) {
    for (auto &[lane, pressed] : lanePressed) pressed = false;
    if (options.practiceSession) options.practiceSession->setSkinMenuInputModifiers(false, false);
    startButtonPressed = false;
    selectButtonPressed = false;
    if (startSelectControl) startSelectControl->reset();
  }
}

void GamePlayScene::refreshPracticeMenuInput() {
  if (!practiceMenuActive || !options.practiceSession || inputHandler == nullptr ||
      presentation == nullptr || chart == nullptr) return;
  updatePracticeMenuControls();
  if ((pauseLayout && pauseLayout->getVisible()) ||
      context.appInBackground.load(std::memory_order_acquire)) return;
  const auto key = makeRealtimeTouchLayoutRefreshKey(
      effectiveRealtimeTouchLayoutRevision(presentation->touchLayoutRevision(),
                                          virtualControllerConfig, chart->Meta.KeyMode),
      presentation->touchHitRegionsRevision(), pauseButton, practiceRestartButton,
      skinResetLayoutButton);
  if (practiceMenuTouchLayoutKey == key) return;
  auto layout = buildRealtimeTouchLayout(
      *presentation, virtualControllerLayoutCache,
      assist_options::isDragMode(options.assistOption), chart->Meta,
      virtualControllerConfig,
      context.inputProfile.playfieldTouchForKeyMode(presentationKeyMode()),
      key.uiTransform);
  // Skin controls are usable even before the first lane geometry is published.
  if (!layout) layout = gameplay::RealtimeTouchLayout{.revision = key.layoutRevision};
  if (!practiceMenuTouchInput) {
    practiceMenuTouchInput = std::make_unique<gameplay::PracticeMenuTouchInput>(
        gameplay::RealtimeTouchInputSink{
            .context = this,
            .emit = [](void *context, const gameplay::RealtimeGameplayInput &input) {
              auto &scene = *static_cast<GamePlayScene *>(context);
              if (input.analogScratch && input.hasReplayControl &&
                  replay::isDirectionalScratchControl(input.replayControl.kind)) {
                const bool pressed = input.type == gameplay::RealtimeGameplayInputType::Press;
                scene.consumePracticeMenuLaneInput(input.lane, pressed);
                scene.consumeStartSelectInput({.control = input.replayControl,
                    .pressed = pressed, .timestampMicros = input.steadyTimestampMicros,
                    .analogScratch = true});
              } else if (scene.inputHandler) {
                scene.inputHandler->applyRoutedTouchInput(input);
              }
              return true;
            },
            .emitAnalogScratchTicks = [](void *context, replay::LogicalControl control,
                                         int ticks, std::int64_t time) {
              auto &scene = *static_cast<GamePlayScene *>(context);
              scene.consumeStartSelectInput({.control = control,
                  .timestampMicros = time, .analogScratchTicks = ticks});
            }},
        gameplay::RealtimeTouchPresentationSink{
            .context = this,
            .begin = [](void *context, const PresentationTouchEvent &event) {
              return static_cast<GamePlayScene *>(context)->presentation->beginPresentationTouch(event);
            },
            .update = [](void *context, const PresentationTouchEvent &event) {
              return static_cast<GamePlayScene *>(context)->presentation->updatePresentationTouch(event);
            },
            .end = [](void *context, const PresentationTouchEvent &event, bool cancelled) {
              return static_cast<GamePlayScene *>(context)->presentation->endPresentationTouch(event, cancelled);
            },
            .cancelAll = [](void *context, long long time) {
              auto *presentation = static_cast<GamePlayScene *>(context)->presentation;
              if (presentation) presentation->cancelPresentationTouches(time);
            }});
  }
  practiceMenuTouchInput->publish(std::move(*layout), makeGameplayTouchHitSnapshot(key),
                                  nowMicros());
  practiceMenuTouchLayoutKey = key;
}

bool GamePlayScene::handlePracticeMenuTouch(SDL_FingerID finger,
                                           ReplayTouchAction action,
                                           Vector3 normalizedLocation) {
  const bool cancelled = action == ReplayTouchAction::Cancel;
  if (cancelled) practiceMenuStartRequested = false;
  if (!cancelled && ((pauseLayout && pauseLayout->getVisible()) ||
                    context.appInBackground.load(std::memory_order_acquire))) return true;
  if (!practiceMenuTouchInput && !cancelled) refreshPracticeMenuInput();
  if (practiceMenuTouchInput) {
    const auto phase = action == ReplayTouchAction::Down ? gameplay::RealtimeTouchPhase::Down
                     : action == ReplayTouchAction::Up ? gameplay::RealtimeTouchPhase::Up
                     : cancelled ? gameplay::RealtimeTouchPhase::Cancel
                                 : gameplay::RealtimeTouchPhase::Move;
    practiceMenuTouchInput->consume(finger, phase, normalizedLocation.x,
                                    normalizedLocation.y, nowMicros());
  }
  return true;
}

void GamePlayScene::createPracticeMenuControls() {
  practiceMenuControls = new View();
  addView(practiceMenuControls);
  practiceMenuControls->setSize(520, 116);
  practiceMenuControls->setFlexDirection(FlexDirection::Column);
  practiceMenuControls->setPadding(Edge::All, 8);
  practiceMenuControls->setGap(8);
  practiceMenuControls->setThemedBackgroundColor(app_theme::panelStrong);
  practiceMenuControls->setCornerRadius(app_theme::panelRadius());
  practiceMenuSelectionText = new TextView(app_theme::font, 20);
  practiceMenuSelectionText->setSize(504, 28);
  practiceMenuSelectionText->setColor(app_theme::sdl(app_theme::textPrimary()));
  practiceMenuControls->addView(practiceMenuSelectionText);
  auto row = new View();
  row->setSize(504, 56);
  row->setFlexDirection(FlexDirection::Row);
  row->setGap(8);
  practiceMenuControls->addView(row);
  const auto addControl = [&](const std::string &label, int width, auto action) {
    auto button = new Button();
    button->setSize(width, 56);
    auto text = new TextView(app_theme::font, 24);
    text->setText(label);
    text->setAlign(TextView::CENTER);
    text->setVAlign(TextView::MIDDLE);
    text->setColor(app_theme::sdl(app_theme::textPrimary()));
    button->setContentView(text);
    button->setCornerRadius(app_theme::controlRadius());
    button->setThemedBackgroundColors(app_theme::control, app_theme::controlHover,
                                      app_theme::controlPressed);
    button->setOnClickListener(action);
    row->addView(button);
  };
  addControl("↑", 56, [this] { options.practiceSession->moveSkinMenuSelection(false); });
  addControl("↓", 56, [this] { options.practiceSession->moveSkinMenuSelection(true); });
  addControl("−", 56, [this] { (void)options.practiceSession->changeSkinMenuSelection(false); });
  addControl("+", 56, [this] { (void)options.practiceSession->changeSkinMenuSelection(true); });
  addControl(i18n::tr("gameplay.start_section.label"), 248,
             [this] { if (practiceMenuActive) restartCurrentPattern(); });
  updatePracticeMenuControls();
}

void GamePlayScene::updatePracticeMenuControls() {
  if (practiceMenuControls == nullptr) return;
  const bool visible = practiceMenuActive && options.practiceSession != nullptr &&
                       !(pauseLayout && pauseLayout->getVisible());
  if (practiceMenuControls->getVisible() != visible) practiceMenuTouchLayoutKey.reset();
  practiceMenuControls->setVisible(visible);
  if (practiceRestartButton) practiceRestartButton->setVisible(!practiceMenuActive);
  if (practiceHudText) practiceHudText->setVisible(!practiceMenuActive);
  if (!visible) return;
  const auto safe = rendering::uiSafeAreaInsets();
  practiceMenuControls->setPositionNoLayout(safe.left + 24, safe.top + 24);
  const auto menu = options.practiceSession->skinMenuState();
  if (nowMicros() < practiceGaugeWarningUntilMicros) {
    practiceMenuSelectionText->setText(i18n::tr("practice.controls.raise_start_gauge.message"));
  } else if (menu.cursorPosition < menu.legacyItems.size()) {
    practiceMenuSelectionText->setText(menu.legacyItems[menu.cursorPosition].text);
  }
}

void GamePlayScene::updateSkinResetLayoutVisibility() {
  if (skinResetLayoutButton == nullptr) {
    return;
  }
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  skinResetLayoutButton->setVisible(
      presentation != nullptr &&
      presentation->activeMode() == PresentationMode::Skin &&
      (pauseLayout == nullptr || !pauseLayout->getVisible()));
#else
  skinResetLayoutButton->setVisible(false);
#endif
}

bool GamePlayScene::startRealtimeGameplayAuthority() {
  if (practiceMenuActive || guidedAccessReminderPending || realtimeGameplayAuthorityActive() ||
      chart == nullptr || state == nullptr || presentation == nullptr) {
    return false;
  }

  // Warm the ordinary lookup before its first input, only when the worker
  // won't own judging. A skin awaiting geometry can still start the worker.
  const auto useOrdinaryInput = [this] {
    if (laneInputController != nullptr) laneInputController->prepareOrdinaryInput();
    return false;
  };
  std::optional<gameplay::GameplayTimeRange> realtimePracticeRange;
  if (const auto range = practiceNoteRange(); range.has_value()) {
    realtimePracticeRange = gameplay::GameplayTimeRange{
        .startMicros = range->startMicros,
        .endMicros = range->endMicros,
    };
  }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_WINDOWS
  constexpr bool nativeManualInputAvailable = true;
#else
  constexpr bool nativeManualInputAvailable = false;
#endif
  const auto policy = gameplay::makeRealtimeGameplayAuthorityPolicy({
      .nativeManualInputAvailable = nativeManualInputAvailable,
      .autoPlay = options.autoPlay,
      .inputHandlerAvailable = inputHandler != nullptr,
      .replayPlayback = isReplayPlayback(),
      .practiceMode = options.practiceMode,
      .practiceRange = realtimePracticeRange,
      .startPositionMicros = getStartPositionMicros(),
      .preparationActivationSongTimeMicros =
          preparationPlan.laneIndicator.enabled()
              ? std::optional<std::int64_t>(getGameplayTimeMicros(
                    preparationPlan.laneIndicator.endTimeMicros))
              : std::nullopt,
  });
  if (!policy.eligible) {
    return useOrdinaryInput();
  }

#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  std::optional<gameplay::RealtimeTouchLayout> touchLayout;
  if (!options.autoPlay) {
    presentation->refreshGeometry();
    touchLayout = buildRealtimeTouchLayout(
        *presentation, virtualControllerLayoutCache,
        assist_options::isDragMode(options.assistOption),
        chart->Meta, virtualControllerConfig,
        context.inputProfile.playfieldTouchForKeyMode(presentationKeyMode()),
        realtimeTouchUiTransform());
    if (!touchLayout.has_value()) {
      realtimeGameplayAuthorityWaitingForSkinGeometry =
          presentation->activeMode() == PresentationMode::Skin;
      SDL_Log("Realtime gameplay input unavailable: invalid touch layout");
      return realtimeGameplayAuthorityWaitingForSkinGeometry ? false : useOrdinaryInput();
    }
  }
#endif

  auto session = std::make_unique<RealtimeGameplaySession>();
  auto definition = gameplay::buildGameplayDefinition(
      *chart, options.longNoteMode, &session->notes);
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  session->touchCallbackLifetime =
      std::make_unique<NativeCallbackLifetime>(session.get());
#endif
  session->scene = this;
  session->presentationTouches.setSink(
      {.context = session.get(),
       .begin = &RealtimeGameplaySession::beginPresentationTouch,
       .update = &RealtimeGameplaySession::updatePresentationTouch,
       .end = &RealtimeGameplaySession::endPresentationTouch,
       .cancelAll = &RealtimeGameplaySession::cancelPresentationTouches});
  session->audio = &context.jukebox.audioRuntime();
  session->inputRegistry = &context.inputDeviceRegistry;
  session->audioOffsetMicros = getAudioOffsetMicros();
  session->epoch = ++realtimeGameplayEpoch;
  if (session->notes.size() != definition.noteCount()) {
    SDL_Log("Realtime gameplay input unavailable: note identity mismatch");
    return useOrdinaryInput();
  }
  session->soundHandles.resize(definition.keysoundSourceCount());
  if (!options.autoKeySound) {
    for (gameplay::NoteId id = 0; id < definition.keysoundSourceCount(); ++id) {
      const int wav = definition.keysoundSource(id).wav;
      if (wav != bms_parser::Parser::NoWav) {
        session->soundHandles[id] =
            context.jukebox.resolveRealtimeKeySound(wav);
      }
    }
  }

  const auto capacities = gameplay::realtimeGameplayCapacities(
      definition.noteCount(), definition.metadata().finalTimelineTimeMicros);
  gameplay::GameplaySimulationConfig simulationConfig{
      .judge = rulesetPolicyBuild.policy->judge,
      .gaugeRules = rulesetPolicyBuild.policy->gauge,
      .notePriorityMode = context.settings.notePriorityMode,
      .attempt =
          {
              .initialGaugeType = state->selectedGaugeType,
              .gaugeAutoShift = state->gaugeAutoShift,
              .gaugeProfile = state->gaugeProfile,
              .gaugeAutoShiftLowerBound = state->gaugeAutoShiftLowerBound,
              .carriedGauge = state->gaugeSnapshot(),
              .carriedCombo = state->combo,
              .carriedMaxCombo = state->maxCombo,
              .assistClearMark = state->assistClearMark,
              .lightAssistClearMark = state->lightAssistClearMark,
              .autoPlay = options.autoPlay,
              .replayCapacity = capacities.replayEvents,
              .automaticResultCapacity = capacities.automaticResults,
              .gaugeHistoryCapacity = capacities.gaugeHistory,
          },
  };
  simulationConfig.allowedNoteRange = policy.allowedNoteRange;
  gameplay::RealtimeGameplayWorkerConfig workerConfig{
      .epoch = session->epoch,
      .simulation = std::move(simulationConfig),
      .clock = {.context = session.get(),
                .mapSteadyToSong = &RealtimeGameplaySession::mapSteadyToSong,
                .currentSongTime = &RealtimeGameplaySession::currentSongTime},
      .audio = {.context = session.get(),
                .reserve = &RealtimeGameplaySession::reserveAudio,
                .commit = &RealtimeGameplaySession::commitAudio,
                .cancel = &RealtimeGameplaySession::cancelAudio,
                .setGain = &RealtimeGameplaySession::setAudioGain},
      .inputMaintenance = {.context = session.get(),
                            .run = &RealtimeGameplaySession::maintainTouchInput},
      .inputTriggeredKeysounds = !options.autoKeySound,
      .chatteringWindowMicros = context.settings.chatteringWindowMicros(),
      .publishQuickRetryProjection = !quickRetryTargets.empty() ||
          pacemaker::displayModeFromId(context.settings.pacemakerDisplayMode) == pacemaker::DisplayMode::ScoreMinus,
      .maximumReplayJudgementUpdates = modernReplayInputRecorder
          ? replay::kReplayLimits.maxJudgementUpdates : 0,
      .activationSongTimeMicros = policy.activationSongTimeMicros,
      .practiceCompletionSongTimeMicros =
          policy.practiceCompletionSongTimeMicros,
  };
  session->worker = std::make_unique<gameplay::RealtimeGameplayWorker>(
      std::move(definition), std::move(workerConfig));
  session->legacyInputBridge =
      std::make_unique<gameplay::RealtimeGameplayInputBridge>(
          session->epoch,
          gameplay::RealtimeGameplayInputBridgeSink{
              .context = session.get(),
              .emit = &RealtimeGameplaySession::emitLegacyInput});
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  if (touchLayout.has_value()) {
    session->touchRouter = std::make_unique<gameplay::RealtimeTouchInputRouter>(
        session->epoch, *touchLayout,
        gameplay::RealtimeTouchInputSink{
            .context = session.get(),
            .emit = &RealtimeGameplaySession::emitTouchInput,
            .emitAnalogScratchTicks =
                &RealtimeGameplaySession::emitTouchAnalogScratchTicks,
            .scratchLongNoteHeld =
                &RealtimeGameplaySession::scratchLongNoteHeld,
            .cancelTouchLifecycle =
                &RealtimeGameplaySession::cancelTouchLifecycle});
  }
#endif
  if (!options.autoPlay) {
    const auto activeInputScopes =
        makeGameplayInputScopes(presentationKeyMode());
    const auto &realtimeInputProfile = context.inputProfile;
    session->physicalInputRouter =
        std::make_unique<input::RealtimePhysicalInputRouter>(
            realtimeInputProfile, activeInputScopes,
            [context = session.get()](const auto &transition) {
              return RealtimeGameplaySession::emitPhysicalInput(context,
                                                                transition);
            });
  }
#if TARGET_OS_ANDROID
  if (session->physicalInputRouter != nullptr) {
    session->androidPhysicalInputGate = std::make_unique<input::AndroidRealtimeInputGate>(
        *session->physicalInputRouter);
  }
#endif
  session->visualMeasureIndex = state->passedMeasureCount;
  session->visualTimelineIndex = state->passedTimelineCount;
  session->layoutRefreshKey = makeRealtimeTouchLayoutRefreshKey(
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
      effectiveRealtimeTouchLayoutRevision(
          presentation->touchLayoutRevision(),
          virtualControllerConfig, chart->Meta.KeyMode),
      presentation->touchHitRegionsRevision(),
#else
      0, 0,
#endif
      pauseButton, practiceRestartButton, skinResetLayoutButton);
  if (!session->worker->start()) {
    SDL_Log("Realtime gameplay worker failed to start");
    return useOrdinaryInput();
  }

  if (inputHandler != nullptr) {
    inputHandler->discardPendingTouchEvents();
  }
  realtimeGameplaySession = std::move(session);
  realtimeGameplayAuthorityWaitingForSkinGeometry = false;
  auto &activeSession = *realtimeGameplaySession;
  if (options.autoPlay) {
    SDL_Log("Realtime autoplay authority active (epoch %llu)",
            static_cast<unsigned long long>(realtimeGameplayEpoch));
    return true;
  }
  gameplay::RealtimeGameplayInputRegistration::DeviceClasses claimedClasses{};
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  for (const auto deviceClass :
       {input::DeviceClass::Keyboard, input::DeviceClass::GameController,
        input::DeviceClass::Joystick, input::DeviceClass::Midi,
        input::DeviceClass::Gyroscope}) {
    claimedClasses[static_cast<std::size_t>(deviceClass)] = true;
    // Unknown hotplug devices are opened on the owner thread. The registry
    // delivers those edges later; acknowledged producer edges stay deduplicated.
    activeSession.registryRealtimeClasses[static_cast<std::size_t>(deviceClass)] = true;
  }
#elif TARGET_OS_ANDROID
  for (const auto deviceClass :
       {input::DeviceClass::Keyboard, input::DeviceClass::GameController,
        input::DeviceClass::Joystick, input::DeviceClass::Midi,
        input::DeviceClass::Gyroscope}) {
    claimedClasses[static_cast<std::size_t>(deviceClass)] = true;
    // SDL's normal backend is a correctness fallback for hotplug events whose
    // device mapping was not available to the producer watch. Event ownership
    // in that backend suppresses only the edges already delivered natively.
    activeSession.registryRealtimeClasses[static_cast<std::size_t>(deviceClass)] = true;
  }
#elif TARGET_OS_WINDOWS || TARGET_OS_OSX || TARGET_OS_LINUX
  // Route deferred hotplug presses and immediate SDL releases to the same
  // logical owner, including joysticks outside Windows XInput.
  for (const auto deviceClass :
       {input::DeviceClass::Keyboard, input::DeviceClass::GameController,
        input::DeviceClass::Joystick, input::DeviceClass::Midi}) {
    claimedClasses[static_cast<std::size_t>(deviceClass)] = true;
    activeSession
        .registryRealtimeClasses[static_cast<std::size_t>(deviceClass)] = true;
  }
#endif
  activeSession.inputRegistration =
      std::make_unique<gameplay::RealtimeGameplayInputRegistration>(
          context.inputDeviceRegistry, activeSession.acceptingNativeInput,
          gameplay::RealtimeGameplayInputRegistration::Configuration{
              .claimedClasses = claimedClasses,
              .setLegacyClassEnabled = [this](input::DeviceClass deviceClass,
                                               bool enabled) {
                if (inputHandler != nullptr) {
                  inputHandler->setRegistryDeviceClassEnabled(deviceClass, enabled);
                }
              },
              .onInput = [session = &activeSession](const auto &event) {
                RealtimeGameplaySession::registryRealtimeInput(session, event);
              },
              .onDevice = [session = &activeSession](const auto &device) {
                RealtimeGameplaySession::registryRealtimeDevice(session, device);
              },
              .onInterruption = [session = &activeSession](const auto &interruption) {
                session->interruptInput(interruption);
              },
              .sdlWatch = &RealtimeGameplaySession::sdlInputWatch,
              .sdlWatchContext = &activeSession,
          });
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  if (IOSGameplayTouchInputInstalled()) {
#endif
  activeSession.nativeTouchRegistration =
      std::make_unique<input::native_touch::RawTouchRegistration>(
          &RealtimeGameplaySession::nativeRawTouchSink, &activeSession);
  if (inputHandler != nullptr) {
    inputHandler->setTouchIngressCallback(
        [session = &activeSession](const SDL_Event &event, std::uint64_t time) {
          // Owned finger samples arrive directly from the native adapter.
          // Keep the SDL path only for independent real mouse input.
          if (input::native_touch::isSdlFingerEvent(event.type)) return;
          RealtimeGameplaySession::sdlTouchSink(*session, event, time);
        });
  }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  }
#endif
#endif
  setRealtimeGameplayIngressEnabled(true);
  (void)activeSession.inputRegistration->activate();
  SDL_Log("Realtime gameplay native input authority active (epoch %llu)",
          static_cast<unsigned long long>(realtimeGameplayEpoch));
  return true;
}

void GamePlayScene::setRealtimeGameplayIngressEnabled(bool enabled) {
  // Close legacy fallback ownership and queued pointers at every boundary.
  if (inputHandler != nullptr) inputHandler->discardPendingTouchEvents();
  if (!realtimeGameplayAuthorityActive()) {
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
    IOSSetRawTouchEventSink(nullptr, nullptr);
#endif
    return;
  }
  auto &session = *realtimeGameplaySession;
  const auto timestampMicros = nowMicros();
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  if (!enabled) session.cancelNativeUiTouches();
#endif
  session.publishKeyboardTextFocus();
  {
    const std::lock_guard lock(session.inputInterruptionMutex);
    if (enabled && session.inputInterrupted.load(std::memory_order_acquire)) return;
    if (session.physicalInputRouter != nullptr) {
#if TARGET_OS_ANDROID
      session.androidPhysicalInputGate->setEnabled(enabled, timestampMicros);
#else
      session.physicalInputRouter->setGameplayEnabled(enabled, timestampMicros);
#endif
    }
  }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  session.touchIngressDesired = enabled;
  if (enabled) {
    if (session.acceptingTouch.load(std::memory_order_acquire)) {
      return;
    }
    // SDL's UIKit bridge holds its callback spinlock until an in-flight raw
    // callback returns. Detach before mutating any raw-thread-owned state.
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
    IOSSetRawTouchEventSink(nullptr, nullptr);
#endif
    session.acceptingTouch.store(false, std::memory_order_release);
    const auto expectedKey = makeRealtimeTouchLayoutRefreshKey(
        presentation != nullptr
            ? effectiveRealtimeTouchLayoutRevision(
                  presentation->touchLayoutRevision(),
                  virtualControllerConfig,
                  chart != nullptr ? chart->Meta.KeyMode : 0)
            : 0,
        presentation != nullptr ? presentation->touchHitRegionsRevision() : 0,
        pauseButton, practiceRestartButton, skinResetLayoutButton);
    if (presentation == nullptr || session.layoutRefreshKey != expectedKey) {
      SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                   "Realtime touch ingress remains disabled until current layout publication succeeds");
      session.touchHitSnapshotDirty = true;
      return;
    }
    if ((session.touchHitSnapshotDirty ||
         !session.touchHitSnapshots.acquire()) &&
        !publishRealtimeTouchHitSnapshot()) {
      SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                   "Realtime touch ingress remains disabled without an immutable hit snapshot");
      return;
    }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
    session.touchTimestampSession.reanchor();
#endif
    bool routerEnabled = true;
    {
      std::lock_guard lock(session.touchRouterMutex);
      routerEnabled = session.touchRouter == nullptr ||
                      session.touchRouter->setGameplayEnabled(
                          true, timestampMicros);
    }
    if (!routerEnabled) {
      SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                   "Realtime touch ingress remains disabled until held lanes release");
      return;
    }
    session.acceptingTouch.store(true, std::memory_order_release);
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
    if (session.nativeTouchRegistration == nullptr) {
      IOSSetRawTouchEventSink(&RealtimeGameplaySession::rawTouchSink, &session);
    }
#endif
    return;
  }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  IOSSetRawTouchEventSink(nullptr, nullptr);
#endif
  session.acceptingTouch.store(false, std::memory_order_release);
  bool routerDisabled = true;
  {
    std::lock_guard lock(session.touchRouterMutex);
    routerDisabled = session.touchRouter == nullptr ||
                     session.touchRouter->setGameplayEnabled(
                         false, timestampMicros);
  }
  if (!routerDisabled) {
    SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                 "Realtime touch release failed while closing ingress");
  }
  drainRealtimeTouchSamples(timestampMicros);
  cancelLegacyFloatingLaneCoverTouch();
  session.requestHitCaptureReset();
#else
  (void)enabled;
#endif
}

gameplay::RealtimeTouchHitSnapshot GamePlayScene::makeGameplayTouchHitSnapshot(
    const gameplay::RealtimeTouchLayoutRefreshKey &key) {
  gameplay::RealtimeTouchHitSnapshot snapshot{
      .layoutRevision = key.layoutRevision, .uiTransform = key.uiTransform};
  const auto appendOverlay = [&](const auto &overlay) {
    if (!overlay.visible) return;
    snapshot.regionsTopmostFirst.push_back(
        {.hit = {.kind = PresentationUiControlKind::NativeOverlay},
         .boundary = {{{overlay.left, overlay.top},
                       {overlay.right, overlay.top},
                       {overlay.right, overlay.bottom},
                       {overlay.left, overlay.bottom}}}});
  };
  if (pauseLayout != nullptr && pauseLayout->getVisible()) {
    appendOverlay(realtimeTouchOverlayRegion(pauseLayout));
  }
  appendOverlay(realtimeTouchOverlayRegion(practiceMenuControls));
  for (const auto &overlay : key.nativeOverlays) appendOverlay(overlay);
  if (chart != nullptr) {
    appendVirtualControllerHitRegions(
        snapshot.regionsTopmostFirst,
        currentVirtualControllerLayout(virtualControllerLayoutCache,
                                       virtualControllerConfig,
                                       chart->Meta.KeyMode, key.uiTransform),
        key.layoutRevision);
  }
  auto presentationRegions = presentation->touchHitRegions();
  snapshot.regionsTopmostFirst.insert(
      snapshot.regionsTopmostFirst.end(),
      std::make_move_iterator(presentationRegions.begin()),
      std::make_move_iterator(presentationRegions.end()));
  return snapshot;
}

bool GamePlayScene::publishRealtimeTouchHitSnapshot() {
  if (!realtimeGameplayAuthorityActive() || presentation == nullptr) return false;
  auto &session = *realtimeGameplaySession;
  try {
    if (session.touchHitSnapshots.publish(
            makeGameplayTouchHitSnapshot(session.layoutRefreshKey))) {
      session.touchHitSnapshotDirty = false;
      return true;
    }
  } catch (...) {
  }
  SDL_LogError(SDL_LOG_CATEGORY_INPUT,
               "Realtime touch hit snapshot publication failed; preserving the last good snapshot");
  session.touchHitSnapshotDirty = true;
  return false;
}

void GamePlayScene::drainRealtimeTouchSamples(
    std::optional<long long> cancelPresentationAtSteadyMicros) {
  const auto publishTextFocus = makeScopeExit([this] {
    if (realtimeGameplaySession != nullptr) realtimeGameplaySession->publishKeyboardTextFocus();
  });
  if (!realtimeGameplayAuthorityActive()) {
    return;
  }
  auto &session = *realtimeGameplaySession;
  const auto consumeSample = [&](const gameplay::RealtimeTouchSample &sample) {
    const auto gameplayTime = RealtimeGameplaySession::mapSteadyToSong(
        &session, sample.steadyTimestampMicros);
    const long long eventMicros =
        gameplayTime.value_or(sample.steadyTimestampMicros);
    auto *coordinator =
        dynamic_cast<PlayfieldPresentationCoordinator *>(presentation);
    if (sample.phase == gameplay::RealtimeTouchPhase::Down &&
        coordinator != nullptr && coordinator->hasFocusedTextInput() &&
        sample.presentationHit.kind != PresentationUiControlKind::Text &&
        sample.presentationUiPoint) {
      (void)coordinator->focusTextInput(*sample.presentationUiPoint,
                                        eventMicros);
      if (!coordinator->hasFocusedTextInput()) {
        platform::stopFocusedTextInput();
      }
    }
    const auto presentationResult =
        session.presentationTouches.consume(sample, eventMicros);
    if (presentationResult.consumed && coordinator != nullptr &&
        coordinator->hasFocusedTextInput()) {
      platform::startFocusedTextInput();
    }
    if (!gameplayTime.has_value()) {
      return;
    }
    ReplayTouchAction action = ReplayTouchAction::Move;
    switch (sample.phase) {
    case gameplay::RealtimeTouchPhase::Down:
      action = ReplayTouchAction::Down;
      break;
    case gameplay::RealtimeTouchPhase::Move:
      action = ReplayTouchAction::Move;
      break;
    case gameplay::RealtimeTouchPhase::Up:
      action = ReplayTouchAction::Up;
      break;
    case gameplay::RealtimeTouchPhase::Cancel:
      action = ReplayTouchAction::Cancel;
      break;
    case gameplay::RealtimeTouchPhase::CancelExpired:
      return;
    }
    const auto presentationPoint = sample.presentationPoint.value_or(
        gameplay::realtimeTouchPresentationPoint(sample.normalizedX,
                                                  sample.normalizedY));
    (void)handleTouchInputAtGameplayTime(
        static_cast<SDL_FingerID>(sample.fingerId), action,
        Vector3(presentationPoint.x, presentationPoint.y, 0.0F), *gameplayTime,
        gameplay::realtimeTouchAllowsLegacyBuiltInControl(
            sample.presentationHit), sample.press);
  };
  gameplay::RealtimeTouchSample sample;
  while (session.auxiliaryTouches.tryPop(sample)) {
    consumeSample(sample);
  }
  const bool metadataOverflow = session.auxiliaryTouchOverflow.exchange(
      false, std::memory_order_acq_rel);
  const bool routingRecovery = session.touchRoutingRecoveryRequested.exchange(
      false, std::memory_order_acq_rel);
  if (metadataOverflow || routingRecovery) {
    SDL_LogWarn(
        SDL_LOG_CATEGORY_INPUT,
        metadataOverflow
            ? "Realtime touch metadata queue overflowed; cancelling active touch ownership"
            : "Realtime touch routing rejected a sample; cancelling active touch ownership");
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
    IOSSetRawTouchEventSink(nullptr, nullptr);
#endif
    session.acceptingTouch.store(false, std::memory_order_release);
    const auto recoverySteadyMicros = nowMicros();
    bool routerCancelled = true;
    {
      std::lock_guard lock(session.touchRouterMutex);
      if (session.touchRouter != nullptr) {
        routerCancelled =
            session.touchRouter->cancelAll(recoverySteadyMicros);
      }
    }
    while (session.auxiliaryTouches.tryPop(sample)) {
      consumeSample(sample);
    }
    const auto recoveryEventMicros = RealtimeGameplaySession::mapSteadyToSong(
        &session, recoverySteadyMicros);
    session.presentationTouches.reconcileMetadataOverflow(
        recoveryEventMicros.value_or(recoverySteadyMicros));
    cancelLegacyFloatingLaneCoverTouch();
    session.requestHitCaptureReset();
    if (session.touchIngressDesired && routerCancelled) {
      setRealtimeGameplayIngressEnabled(true);
    }
  }
  if (cancelPresentationAtSteadyMicros) {
    const auto eventMicros = RealtimeGameplaySession::mapSteadyToSong(
        &session, *cancelPresentationAtSteadyMicros);
    session.presentationTouches.cancelAll(
        eventMicros.value_or(*cancelPresentationAtSteadyMicros));
  }
}

bool GamePlayScene::drainRealtimeInputInterruption() {
  if (!realtimeGameplayAuthorityActive()) return false;
  auto &session = *realtimeGameplaySession;
  std::uint64_t generation;
  {
    const std::lock_guard lock(session.inputInterruptionMutex);
    if (!session.inputInterrupted.load(std::memory_order_acquire)) return false;
    if (!session.inputFallbackReady.load(std::memory_order_acquire)) return true;
    generation = session.inputInterruptionGeneration;
  }
  // Close all old touch/physical ownership and discard stale commands. Audio,
  // scoring, and scene updates continue throughout the input-source handoff.
  setRealtimeGameplayIngressEnabled(false);
  if (inputHandler != nullptr) inputHandler->cancelInputState();
  context.inputDeviceRegistry.completeRealtimeInputFallback();
  input::LogicalInputTransition ignoredCommand;
  while (session.inputCommands.tryPop(ignoredCommand)) {}
  gameplay::StartSelectControlInput ignoredControl;
  while (session.startSelectInputs.tryPop(ignoredControl)) {}
  session.startSelectInputOverflow.store(false, std::memory_order_release);
  if (startSelectControl) startSelectControl->reset();
  startButtonPressed = false;
  selectButtonPressed = false;
  cancelCoursePauseHold();
  {
    const std::lock_guard lock(session.inputInterruptionMutex);
    // A second native failure may arrive while the registry drains. Leave its
    // handoff gate intact rather than acknowledging the wrong generation.
    if (generation != session.inputInterruptionGeneration) return true;
    if (session.physicalInputRouter != nullptr)
      session.physicalInputRouter->cancelInputs(nowMicros());
    session.inputFallbackReady.store(false, std::memory_order_release);
    session.inputInterrupted.store(false, std::memory_order_release);
  }
  setRealtimeGameplayIngressEnabled(!context.appInBackground.load(std::memory_order_acquire) &&
      state != nullptr && state->isPlaying && (!state->isEnding || naturalResultDelay) &&
      !context.jukebox.isPaused() && (pauseLayout == nullptr || !pauseLayout->getVisible()));
  SDL_LogWarn(SDL_LOG_CATEGORY_INPUT, "Gameplay input recovered; playback state unchanged.");
  return true;
}

void GamePlayScene::drainRealtimeInputCommands() {
  if (!realtimeGameplayAuthorityActive()) {
    return;
  }
  auto &session = *realtimeGameplaySession;
  input::LogicalInputTransition transition;
  while (session.inputCommands.tryPop(transition)) {
    handleLogicalInputCommand(transition);
  }
  if (session.inputCommandOverflow.exchange(false, std::memory_order_acq_rel)) {
    SDL_LogWarn(SDL_LOG_CATEGORY_INPUT,
                "Realtime input command queue overflowed");
  }
}

void GamePlayScene::drainRealtimeStartSelectInputs() {
  if (!realtimeGameplayAuthorityActive()) {
    return;
  }
  auto &session = *realtimeGameplaySession;
  gameplay::StartSelectControlInput input;
  while (session.startSelectInputs.tryPop(input)) {
    consumeStartSelectInput(input);
    if (!realtimeGameplayAuthorityActive()) {
      return;
    }
  }
  if (session.startSelectInputOverflow.exchange(false,
                                                std::memory_order_acq_rel)) {
    SDL_LogWarn(SDL_LOG_CATEGORY_INPUT,
                "Start/Select input queue overflowed; a control edge was dropped");
    if (startSelectControl.has_value()) {
      startSelectControl->reset();
    }
    startButtonPressed = false;
    selectButtonPressed = false;
  }
}

void GamePlayScene::refreshRealtimeTouchLayout() {
  if (!realtimeGameplayAuthorityActive() || chart == nullptr ||
      presentation == nullptr || realtimeGameplaySession->worker == nullptr ||
      !realtimeGameplaySession->worker->running() ||
      realtimeGameplaySession->touchRouter == nullptr) {
    return;
  }
  auto &session = *realtimeGameplaySession;
  const auto safeInsets = rendering::uiSafeAreaInsets();
  if (pauseButton != nullptr) {
    pauseButton->setPositionNoLayout(rendering::window_width - safeInsets.right - 88,
                                    safeInsets.top + 38);
  }
  if (practiceRestartButton != nullptr) {
    practiceRestartButton->setPositionNoLayout(rendering::window_width - safeInsets.right - 88,
                                               safeInsets.top + 98);
  }
  refreshGameplayPresentationGeometry();
  const auto currentKey = makeRealtimeTouchLayoutRefreshKey(
      effectiveRealtimeTouchLayoutRevision(
          presentation->touchLayoutRevision(),
          virtualControllerConfig, chart->Meta.KeyMode),
      presentation->touchHitRegionsRevision(), pauseButton,
      practiceRestartButton, skinResetLayoutButton);
  if (session.layoutRefreshKey == currentKey &&
      !session.touchHitSnapshotDirty) {
    if (session.touchIngressDesired &&
        !session.acceptingTouch.load(std::memory_order_acquire)) {
      setRealtimeGameplayIngressEnabled(true);
    }
    return;
  }
  const bool presentationLayoutChanged =
      session.layoutRefreshKey.layoutRevision != currentKey.layoutRevision ||
      session.layoutRefreshKey.uiTransform != currentKey.uiTransform;
  if (!presentationLayoutChanged) {
    session.layoutRefreshKey = currentKey;
    if (publishRealtimeTouchHitSnapshot() && session.touchIngressDesired &&
        !session.acceptingTouch.load(std::memory_order_acquire)) {
      setRealtimeGameplayIngressEnabled(true);
    }
    return;
  }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  // A changed topology or transform invalidates the currently published raw
  // routing immediately. Detach before asking the presentation to rebuild so
  // an invalid/transient resize cannot keep accepting touches through stale
  // geometry.
  IOSSetRawTouchEventSink(nullptr, nullptr);
#endif
  session.acceptingTouch.store(false, std::memory_order_release);
  const auto switchMicros = nowMicros();
  presentation->refreshGeometry();
  const auto layout = buildRealtimeTouchLayout(
      *presentation, virtualControllerLayoutCache,
      assist_options::isDragMode(options.assistOption),
      chart->Meta, virtualControllerConfig,
      context.inputProfile.playfieldTouchForKeyMode(presentationKeyMode()),
      currentKey.uiTransform);
  if (!layout.has_value()) {
    SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                 "Realtime touch layout refresh failed");
    bool cancelled = true;
    {
      std::lock_guard lock(session.touchRouterMutex);
      cancelled = session.touchRouter == nullptr ||
                  session.touchRouter->cancelAll(switchMicros);
    }
    drainRealtimeTouchSamples(switchMicros);
    cancelLegacyFloatingLaneCoverTouch();
    session.requestHitCaptureReset();
    session.touchHitSnapshotDirty = true;
    if (!cancelled) {
      SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                   "Realtime touch cancellation will retry while layout remains invalid");
    }
    return;
  }
  bool updated = false;
  {
    std::lock_guard lock(session.touchRouterMutex);
    updated = session.touchRouter != nullptr &&
              session.touchRouter->updateLayout(*layout, switchMicros);
  }
  drainRealtimeTouchSamples(switchMicros);
  if (!updated) {
    SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                 "Realtime touch layout refresh failed");
    cancelLegacyFloatingLaneCoverTouch();
    session.requestHitCaptureReset();
    return;
  }
  cancelLegacyFloatingLaneCoverTouch();
  session.requestHitCaptureReset();
  session.layoutRefreshKey = currentKey;
  session.layoutRefreshKey.layoutRevision = layout->revision;
  session.layoutRefreshKey.hitRegionRevision =
      presentation->touchHitRegionsRevision();
  const bool published = publishRealtimeTouchHitSnapshot();
  if (published && session.touchIngressDesired) {
    setRealtimeGameplayIngressEnabled(true);
  }
}

void GamePlayScene::updateRealtimeVisualTimeline(long long gameplayTimeMicros) {
  if (!realtimeGameplayAuthorityActive() || chart == nullptr) {
    return;
  }
  auto &session = *realtimeGameplaySession;
  while (session.visualMeasureIndex < chart->Measures.size()) {
    const auto *measure = chart->Measures[session.visualMeasureIndex];
    if (measure == nullptr ||
        session.visualTimelineIndex >= measure->TimeLines.size()) {
      ++session.visualMeasureIndex;
      session.visualTimelineIndex = 0;
      continue;
    }
    const auto *timeline = measure->TimeLines[session.visualTimelineIndex];
    if (timeline == nullptr) {
      ++session.visualTimelineIndex;
      continue;
    }
    if (timeline->Timing > gameplayTimeMicros) {
      return;
    }
    applyTimelineBpm(timeline);
    ++session.visualTimelineIndex;
  }
}

void GamePlayScene::syncRealtimeGameplaySnapshot() {
  if (!realtimeGameplayAuthorityActive() || state == nullptr) {
    return;
  }
  auto &session = *realtimeGameplaySession;
  refreshRealtimeTouchLayout();
  auto snapshot = session.worker->acquireLatestSnapshot();
  if (!snapshot || snapshot->generation == session.appliedSnapshotGeneration) {
    return;
  }
  // The preceding prepared frame has rendered before this update. Drop only
  // our lease; retained diagnostic/presentation consumers still trigger COW.
  capturedPlayfieldVisualState.noteSnapshot.reset();
  session.appliedSnapshotGeneration = snapshot->generation;
  const auto &graph = snapshot->skinGameplayGraph;
  if (session.appliedNoteRevision == 0 ||
      session.appliedGraphJudgementRevision != graph.judgementRevision ||
      session.appliedGraphGaugeRevision != graph.gaugeRevision) {
    playfieldVisualStateStore->applyGameplayGraphState(graph);
    session.appliedGraphJudgementRevision = graph.judgementRevision;
    session.appliedGraphGaugeRevision = graph.gaugeRevision;
  }

  snapshot->noteChanges.forEachSince(
      session.appliedNoteRevision, snapshot->noteStates.size(),
      [&](gameplay::NoteId index) {
    if (index >= session.notes.size()) {
      return;
    }
    auto *note = session.notes[index];
    if (note == nullptr) {
      return;
    }
    const auto &runtime = snapshot->noteStates[index];
    note->IsPlayed = runtime.played;
    note->IsDead = runtime.dead;
    note->PlayedTime = runtime.playedTimeMicros;
    if (const auto visual = skinGameplayGraphSourceIds.find(note);
        visual != skinGameplayGraphSourceIds.end()) {
      playfieldVisualStateStore->setNoteState(
          {.id = visual->second,
           .judged = runtime.played,
           .dead = runtime.dead,
           .playedTimeMicros = runtime.played ? runtime.playedTimeMicros
                                             : kPlayfieldTimestampOff,
           .longActive = runtime.holding});
    }
    if (auto *longNote = dynamic_cast<bms_parser::LongNote *>(note);
        longNote != nullptr) {
      longNote->IsHolding = runtime.holding;
      longNote->ReleaseTime = runtime.releaseTimeMicros;
    }
  });
  session.appliedNoteRevision = snapshot->noteChanges.revision;

  auto gaugeHistory = std::move(state->gaugeHistory);
  auto gaugeHistories = std::move(state->gaugeHistories);
  state->restoreGaugeState(snapshot->gaugeState);
  state->gaugeHistory = std::move(gaugeHistory);
  state->gaugeHistories = std::move(gaugeHistories);
  state->combo = snapshot->attempt.combo;
  state->maxCombo = snapshot->attempt.maxCombo;
  state->comboBreak = snapshot->attempt.comboBreak;
  state->stageCombo = snapshot->attempt.stageCombo;
  state->stagePassedNotes = snapshot->attempt.stagePassedNotes;
  realtimeQuickRetryProjection = snapshot->quickRetryProjection;
  state->fastCount = snapshot->fastCount;
  state->slowCount = snapshot->slowCount;
  for (int judgement = 0; judgement < JudgementCount; ++judgement) {
    const auto value = static_cast<Judgement>(judgement);
    state->judgeCount[value] = snapshot->attempt.judgeCounts[judgement];
    state->judgementFastSlowCount[value] = snapshot->fastSlowCounts[judgement];
  }

  std::array<int, gameplay::kRealtimeGameplayTransactionHistorySize>
      lanesWithNewVisual{};
  std::size_t lanesWithNewVisualCount = 0;
  const long long visualCatchUpMicros = playfieldVisualEventTimeMicros(
      getGameplayTimeMicros(context.jukebox.getTimeMicros()),
      getVisualOffsetMicros());
  for (std::size_t index = 0; index < snapshot->transactionCount; ++index) {
    const auto &transaction = snapshot->transactions[index];
    if (transaction.sequence <= session.appliedTransactionSequence) {
      continue;
    }
    const auto &result = transaction.result;
    if (result.hasLaneVisual) {
      const auto &visual = result.laneVisual;
      const long long eventVisualTimeMicros =
          playfieldVisualEventTimeMicros(
              visual.songTimeMicros, getVisualOffsetMicros());
      if (visual.lane >= 0 &&
          lanesWithNewVisualCount < lanesWithNewVisual.size()) {
        lanesWithNewVisual[lanesWithNewVisualCount++] = visual.lane;
      }
      if (visual.action == gameplay::LaneVisualAction::Press) {
        presentationEventFanout->onLanePressed(
            visual.lane, visual.judge, eventVisualTimeMicros);
      } else {
        presentationEventFanout->onLaneReleased(visual.lane,
                                                eventVisualTimeMicros);
      }
    }
    const auto *timingNote = result.noteId < session.notes.size()
                                 ? session.notes[result.noteId] : nullptr;
    const bool sampleInputTiming = shouldRecordInputTiming(options) &&
        result.hasReplayEvent && judgement_indicator::recordsInputTiming(
            result.replayEvent.action,
            isClassicLongNoteTail(timingNote, chart, options.longNoteMode));
    if (result.hasJudge) {
      const long long eventSongTimeMicros = result.replayEvent.songTimeMicros;
      const int eventCombo = result.replayEvent.combo;
      const int eventScore = result.replayEvent.score;
      presentationEventFanout->onLaneJudge(
          result.replayEvent.lane, result.judge, eventCombo, eventScore,
          judgeEventClock(eventSongTimeMicros), sampleInputTiming);
    } else if (sampleInputTiming) {
      presentationEventFanout->onTimingSample(
          result.judge, judgeEventClock(result.replayEvent.songTimeMicros));
    }
    session.appliedTransactionSequence = transaction.sequence;
  }

  auto completion = snapshot->completionCelebration;
  if (completion.achievement != completion_celebration::Achievement::None) {
    completion.startMicros = playfieldVisualEventTimeMicros(
        completion.startMicros, getVisualOffsetMicros());
  }
  playfieldVisualStateStore->setAuthoritativeCompletionCelebration(completion);

  const auto lanes = chart->Meta.GetTotalLaneIndices();
  for (const int lane : lanes) {
    if (lane < 0 ||
        static_cast<std::size_t>(lane) >= snapshot->lanePressed.size()) {
      continue;
    }
    const bool pressed = snapshot->lanePressed[lane];
    const bool previous = lanePressed[lane];
    lanePressed[lane] = pressed;
    if (pressed == previous ||
        std::find(lanesWithNewVisual.begin(),
                  lanesWithNewVisual.begin() + lanesWithNewVisualCount,
                  lane) != lanesWithNewVisual.begin() +
                               lanesWithNewVisualCount) {
      continue;
    }
    if (pressed) {
      presentationEventFanout->onLanePressed(
          lane, JudgeResult(None, 0), visualCatchUpMicros);
    } else {
      presentationEventFanout->onLaneReleased(lane, visualCatchUpMicros);
    }
  }
  session.appliedTransactionSequence = std::max(
      session.appliedTransactionSequence, snapshot->transactionSequence);
  updatePacemakerStatus();
  updateLaneStateText();
}

bool GamePlayScene::retainRealtimeCompletionFeedback(long long gameplayTimeMicros) {
  if (!realtimeGameplayAuthorityActive()) return true;
  auto &worker = *realtimeGameplaySession->worker;
  // Capture the final score/replay without tearing down physical/touch ownership.
  // The completed simulation now accepts only beam feedback and keysounds.
  if (!worker.suspend() || !worker.completeChartWhileSuspended(gameplayTimeMicros)) return false;
  syncRealtimeGameplaySnapshot();
  transferRealtimeGameplayResult(true);
  return worker.resume();
}

void GamePlayScene::transferRealtimeGameplayResult(bool transferReplay) {
  auto &session = *realtimeGameplaySession;
  if (session.resultTransferred) return;
  if (state != nullptr) {
    state->gaugeHistory = session.worker->copyGaugeHistoryWhileQuiescent();
    state->gaugeHistories = session.worker->copyGaugeHistoriesWhileQuiescent();
  }

  if (transferReplay) {
    if (modernReplayInputRecorder != nullptr) {
      completedModernReplayInput =
          session.worker->copyAcceptedReplayInputWhileQuiescent();
      completedJudgementTimeline = session.worker->copyJudgementTimelineWhileQuiescent();
      if (!completedModernReplayInput.has_value()) {
        modernReplayCaptureDiagnostic =
            "Realtime raw replay input capture was unavailable.";
      }
      modernReplayInputRecorder.reset();
    }
    const auto capturePolicy = resultCapturePolicy();
    const auto workerEvents = session.worker->copyReplayEventsWhileQuiescent();
    for (const auto &source : workerEvents) {
      ReplayEvent event{
          .action = replayActionFromRealtime(source.action),
          .lane = source.lane,
          .noteTimeMicros = source.noteTimeMicros,
          .songTimeMicros = source.songTimeMicros,
          .judgeTimeMicros = source.judgeTimeMicros,
          .judgement = source.judgement,
          .diffMicros = source.diffMicros,
          .gauge = source.gauge,
          .gaugeType = source.gaugeType,
          .combo = source.combo,
          .score = source.score,
          .releaseByBackspin = source.releaseByBackspin,
          .releaseByHolding = source.releaseByHolding,
          .audioLanePressed = source.audioLanePressed,
      };
      const bool representable = source.noteId == gameplay::kInvalidNoteId ||
          (source.noteId < session.notes.size() &&
           replay_note::hasActiveIdentity(session.notes[source.noteId]));
      if (capturePolicy.captureAnalytics) {
        analyticsReplay.consumerIdentityCompatible &= representable;
        analyticsReplay.events.push_back(event);
      }
      if (capturePolicy.recordReplay) {
        recordedReplay.consumerIdentityCompatible &= representable;
        recordedReplay.events.push_back(event);
      }
    }
  }
  session.resultTransferred = transferReplay;
}

void GamePlayScene::stopRealtimeGameplayAuthority(bool transferReplay) {
  if (!realtimeGameplayAuthorityActive()) {
    return;
  }
  auto &session = *realtimeGameplaySession;
  setRealtimeGameplayIngressEnabled(false);
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  session.nativeTouchRegistration.reset();
  if (inputHandler != nullptr) inputHandler->setTouchIngressCallback({});
#endif
  if (session.inputRegistration != nullptr) {
    session.inputRegistration->close();
  }
  drainRealtimeTouchSamples();
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  // A first cancellation can fail transactionally when either bounded queue
  // is full. Draining above makes the normal recovery path available; retry
  // before stopping the worker so every accepted Press can still acquire its
  // matching Release. If the retry also fails, do not publish an incomplete
  // replay as valid evidence.
  bool touchCancellationComplete = true;
  const auto finalTouchMicros = nowMicros();
  {
    std::lock_guard lock(session.touchRouterMutex);
    touchCancellationComplete = session.touchRouter == nullptr ||
                                session.touchRouter->setGameplayEnabled(
                                    false, finalTouchMicros);
  }
  drainRealtimeTouchSamples(finalTouchMicros);
  if (!touchCancellationComplete) {
    SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                 "Realtime touch cancellation failed during final shutdown; replay transfer is invalid");
    transferReplay = false;
  }
#endif
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  // No raw callback can enter after sink detachment. Closing the delayed
  // callback lifetime here also prevents a queued cancellation-expiry callback
  // from racing worker shutdown; destruction remains an idempotent fallback.
  if (session.touchCallbackLifetime != nullptr) {
    session.touchCallbackLifetime->closeAndWait();
  }
#endif
  session.worker->stop();
  drainTouchVisualization();
  syncRealtimeGameplaySnapshot();
  transferRealtimeGameplayResult(transferReplay);
  if (inputHandler != nullptr) {
    inputHandler->discardPendingTouchEvents();
  }
  realtimeGameplaySession.reset();
}

GamePlayScene::GamePlayScene(ApplicationContext &context,
                             bms_parser::Chart *chart, StartOptions options)
    : Scene(context), ownedChart(options.ownsChart ? chart : nullptr),
      chart(options.ownsChart ? ownedChart.get() : chart),
      scratchlessAllowed(gameplay::scratchlessAllowed(
          context.settings, this->chart->Meta, context.chartRepository)),
      virtualControllerConfig(context.inputProfile.virtualControllerForKeyMode(presentationKeyMode())),
      options(enforceCoursePlaybackRules(resolvePlayStartInputDevices(
          std::move(options), context.inputProfile,
          presentationKeyMode()))),
      rulesetPolicyBuild(buildGameplayRulesetPolicyAtPlayStart(
          this->options, *this->chart, context.settings.notePriorityMode)),
      judge(presentationJudgeForPolicy(rulesetPolicyBuild,
                                       this->chart->Meta.Rank)) {
  judge.setAllowedNoteRange(practiceAllowedNoteRange(this->options));
  latePoorTiming =
      rulesetPolicyBuild.policy.has_value()
          ? rulesetPolicyBuild.policy->judge.automaticPoorLateMicros()
                       : judge.timingWindows[Bad].second;
  if (rulesetPolicyBuild.policy.has_value()) {
    attemptProvenance = captureScoreProvenanceAtPlayStart(
        this->options, this->chart->Meta, *rulesetPolicyBuild.policy);
  }
}

GamePlayScene::GamePlayScene(ApplicationContext &context,
                             std::unique_ptr<bms_parser::Chart> chart,
                             StartOptions options)
    : Scene(context), ownedChart(std::move(chart)), chart(ownedChart.get()),
      scratchlessAllowed(gameplay::scratchlessAllowed(
          context.settings, this->chart->Meta, context.chartRepository)),
      virtualControllerConfig(context.inputProfile.virtualControllerForKeyMode(presentationKeyMode())),
      options(enforceCoursePlaybackRules(
          resolvePlayStartInputDevices(std::move(options), context.inputProfile,
                                       presentationKeyMode()))),
      rulesetPolicyBuild(buildGameplayRulesetPolicyAtPlayStart(
          this->options, *this->chart, context.settings.notePriorityMode)),
      judge(presentationJudgeForPolicy(rulesetPolicyBuild,
                                       this->chart->Meta.Rank)) {
  this->options.ownsChart = true;
  judge.setAllowedNoteRange(practiceAllowedNoteRange(this->options));
  latePoorTiming =
      rulesetPolicyBuild.policy.has_value()
          ? rulesetPolicyBuild.policy->judge.automaticPoorLateMicros()
                       : judge.timingWindows[Bad].second;
  if (rulesetPolicyBuild.policy.has_value()) {
    attemptProvenance = captureScoreProvenanceAtPlayStart(
        this->options, this->chart->Meta, *rulesetPolicyBuild.policy);
  }
}

int GamePlayScene::presentationKeyMode() const {
  return gameplay::presentationKeyMode(*chart, scratchlessAllowed);
}

GamePlayScene::~GamePlayScene() {
  stopCompletionSounds(true);
  clearPracticeMenuInput();
  if (skinIrRankingGeneration != 0 && context.irRankingService) {
    context.irRankingService->close(skinIrRankingGeneration);
  }
  cancelGameplaySkinPreparation();
  if (auto *coordinator =
          dynamic_cast<PlayfieldPresentationCoordinator *>(presentation);
      coordinator != nullptr && coordinator->hasFocusedTextInput()) {
    coordinator->cancelTextInput();
    platform::stopFocusedTextInput();
  }
  persistFloatingLaneCoverSettings();
  persistAutoAdjustedNotesDisplayTiming();
  persistSkinAudioSettings();
  stopBestReplayLoad();
  stopRealtimeGameplayAuthority(false);
  if (profileGameplayBlockerActive) {
    context.profileGameplayActive.store(false, std::memory_order_release);
  }
}

GameplaySkinSessionStopHandle
GamePlayScene::gameplaySkinPreparationCancellationHandle() const noexcept {
  return gameplaySkinSessionStopOwner.handle();
}

void GamePlayScene::cancelGameplaySkinPreparation() noexcept {
  gameplaySkinSessionStopOwner.requestStop();
}

void GamePlayScene::init() {
  context.refreshAudioTimingProfile(true);
  context.profileGameplayActive.store(true, std::memory_order_release);
  profileGameplayBlockerActive = true;
  context.jukebox.setEmbeddedBgaBrightnessPercent(
      context.settings.bgaBrightnessPercent);
  if (!rulesetPolicyBuild.built()) {
    showPlaybackInitializationFailure(
        rulesetPolicyBuild.diagnostic.empty()
            ? i18n::tr("gameplay.selected_gameplay_ruleset_failed_started.message")
            : rulesetPolicyBuild.diagnostic);
    return;
  }
  startSelectControl.emplace(
      gameplay::StartSelectControl::Configuration{.keyMode = chart->Meta.KeyMode});
  startButtonPressed = false;
  selectButtonPressed = false;
  const auto replayInitialLaneCover =
      isReplayPlayback() && !courseNoSpeed()
          ? replayInitialLaneCoverState(
                *options.replayData, context.settings.presentation().noteStartPositionPercent,
                context.settings.presentation().laneCoverEnabled)
          : ReplayInitialLaneCoverState{
                .percent = effectiveNoteStartPositionPercent(),
                .enabled = context.settings.presentation().laneCoverEnabled};
  playfieldLaneCoverEnabled = replayInitialLaneCover.enabled;
  playfieldLaneCoverPercent = replayInitialLaneCover.percent;
  playfieldLiftEnabled = context.settings.presentation().liftEnabled;
  playfieldLiftRatio = courseNoSpeed() ? 0.0F : context.settings.presentation().liftRatio;
  playfieldHiddenEnabled = context.settings.presentation().hiddenEnabled;
  playfieldHiddenRatio =
      courseNoSpeed() ? 0.0F : context.settings.presentation().hiddenRatio;
  if (isReplayPlayback() && !courseNoSpeed() && options.replayData->initialCoverState) {
    const auto &covers = *options.replayData->initialCoverState;
    playfieldLiftEnabled = covers.liftEnabled;
    playfieldLiftRatio = covers.liftRatio;
    playfieldHiddenEnabled = covers.hiddenEnabled;
    playfieldHiddenRatio = covers.hiddenRatio;
  }
  playfieldChangeLiftTarget = true;
  gameplay_hispeed::ChartBpmSummary initialBpm;
  playfieldChartVisualModel =
      buildPlayfieldChartVisualModel(*chart, options.longNoteMode,
                                     rulesetPolicyBuild.policy->gauge.effectiveTotal,
                                     &initialBpm);
  playfieldHispeedState.emplace(
      gameplay_hispeed::Settings{
          .mode = gameplay_hispeed::fixModeFromEncoded(
              static_cast<int>(context.settings.hispeedFixMode)),
          .durationMilliseconds = effectiveVisibleTimeDurationMilliseconds(),
          .hispeed = context.settings.gameplayHispeed,
          .margin = context.settings.hispeedMargin,
          .laneCoverPercent = playfieldLaneCoverPercent,
          .laneCoverEnabled = playfieldLaneCoverEnabled,
      },
      initialBpm);
  if (courseNoSpeed()) {
    playfieldHispeedState->setHispeed(1.0F);
  }
  activePersistedScore = context.scoreRepository.LoadChartScoreHistory(
      chart->Meta, options.longNoteMode);
  activeRivalScore.reset();
  activeTargetPlayOption =
      targetScorePlayOptionForGameplay(options, chart->Meta);
  if (options.targetScore.has_value()) {
    const auto &target = *options.targetScore;
    activeRivalScore = PlayfieldRivalScoreState{
        // ScoreDataProperty.update(score, rival) reads ScoreData.getExscore,
        // which is recomputed from the target's PGREAT/GREAT counts.
        .score = target.pGreat * 2 + target.great,
        .totalNotes = target.maxScore / 2,
        .judgementCounts = {target.pGreat, target.great, target.good,
                            target.bad, target.poor},
    };
  }
  activePlayerScoreHistory = context.scoreRepository.LoadPlayerScoreHistory();
  playfieldSongReviewFavorite = 0;
  playfieldChartHasDocument = false;
  if (auto chartSession = context.chartRepository.OpenSession()) {
    const std::array<std::filesystem::path, 1> paths{chart->Meta.BmsPath};
    const auto records = chartSession->SelectChartMetaByPaths(paths);
    if (records.status == ChartMetaPathBatchReadStatus::Loaded &&
        !records.records.empty()) {
      playfieldSongReviewFavorite = records.records.front().songReviewFavorite;
      playfieldChartHasDocument = records.records.front().hasDocument;
    }
  }
  initializePlayfieldVisualNoteSources();
  ownedPlayfieldVisualStateStore =
      std::make_unique<PlayfieldVisualStateStore>(playfieldChartVisualModel);
  playfieldVisualStateStore = ownedPlayfieldVisualStateStore.get();
  auto builtIn = createBuiltInPlayfieldPresentation({
      .chart = *chart,
      .timingWindows = judge.timingWindows,
      .visibleTimeDurationMilliseconds =
          effectiveVisibleTimeDurationMilliseconds(),
      .renderHud = true,
      .playbackRate = options.playback,
      .replayData = options.replayData.get(),
      .replayGhostsEnabled =
          options.replayGhostRenderingEnabled.value_or(true),
      .replayTouches = verifiedReplayTouches(options.replayData),
  });
  builtInPresentation = builtIn.get();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  auto coordinator = std::make_unique<PlayfieldPresentationCoordinator>(
      PlayfieldPresentationCoordinatorDependencies{
          .builtIn = std::move(builtIn),
          .skin = {},
          .bga = context.jukebox,
          .persistViewport =
              [](const skin::PlaySkinSessionIdentity &,
                 skin::ViewportSettings) {
                return GameplayViewportPersistenceResult{
                    .disposition =
                        GameplayViewportPersistenceDisposition::Rejected,
                    .diagnostic = skin::SkinDiagnostic{
                        .code = "skin.presentation.viewport_lifecycle_pending",
                        .message =
                            "The Fit viewport is active for this chart; "
                            "durable lifecycle persistence is not connected.",
                        .severity = skin::DiagnosticSeverity::Warning,
                    }};
              },
          .recordFailure =
              [this](const PresentationFailure &failure) {
                appendGameplaySkinDiagnostic(
                    context, failure.entry, failure.revisionDigest,
                    failure.configurationDigest,
                    skin::SkinDiagnosticPhase::FrameFallback,
                    failure.diagnostic,
                    failure.frameSerial == 0
                        ? std::nullopt
                        : std::optional<std::uint64_t>(failure.frameSerial));
              },
          .replayGhostEvents =
              options.replayGhostRenderingEnabled.value_or(true) &&
                      options.replayData
                  ? replay_ghost::buildReplayGhostEvents(
                        *options.replayData, playfieldChartVisualModel)
                  : std::vector<ReplayGhostEvent>{},
      });
  ownedPresentation = std::move(coordinator);
#else
  ownedPresentation = std::move(builtIn);
#endif
  presentation = ownedPresentation.get();
  playfieldPresentationConfiguration = {
      .visibleTimeDurationMilliseconds =
          effectiveVisibleTimeDurationMilliseconds(),
      .configuredHispeed = playfieldHispeedState->hispeed(),
      .hispeedMultiplier = 1.0F,
      .visibleTimeUseMilliseconds =
          !courseNoSpeed() && context.settings.visibleTimeUseMilliseconds,
      .hispeedFixMode = context.settings.hispeedFixMode,
      .playAreaWidth =
          context.settings.playAreaWidthForKeyMode(presentationKeyMode()),
      .orientation = context.settings.activePresentationOrientation(),
      .laneLength = context.settings.presentation().laneLength,
      .laneAngleDegrees = context.settings.presentation().laneAngleDegrees,
      .scratchLaneOnRight = context.settings.presentation().scratchLaneOnRight,
      .hideEmptyScratchLane = scratchlessAllowed && (chart->Meta.KeyMode == 5
          ? context.settings.presentation().hideEmptyScratchLane5K
          : context.settings.presentation().hideEmptyScratchLane7K),
      .laneBeamsEnabled = true,
      .laneCoverHispeedFactor = 1.0F,
      .laneCoverEnabled = playfieldLaneCoverEnabled,
      .laneBeamLengthPercent = context.settings.presentation().laneBeamLengthPercent,
      .noteStartPositionPercent = playfieldLaneCoverPercent,
      .liftEnabled = playfieldLiftEnabled,
      .liftRatio = playfieldLiftRatio,
      .hiddenEnabled = playfieldHiddenEnabled,
      .hiddenRatio = playfieldHiddenRatio,
      .builtInNotes = built_in_notes::snapshotModeStyles(
          context.settings.builtInNotesForKeyMode(presentationKeyMode())),
      .builtInJudgeLine = context.settings.builtInJudgeLineForKeyMode(presentationKeyMode()),
      .builtInLane = context.settings.builtInLaneForKeyMode(presentationKeyMode()),
      .laneBeamClockUsesRenderTime = true,
      .showInvisibleNotes = context.settings.showInvisibleNotes,
      .showPastNotes = context.settings.showPastNotes,
      .masterVolume = context.settings.audioVideo.audio.masterVolume,
      .keysoundVolume = context.settings.audioVideo.audio.keysoundVolume,
      .bgmVolume = context.settings.audioVideo.audio.bgmVolume,
      .bgaEnabled = context.settings.bgaEnabled,
      .bpmGuideEnabled = assist_options::isBpmGuide(
          options.replayData != nullptr ? options.replayData->assistOption
                                        : options.assistOption),
      .hispeedAutoAdjust = context.settings.hispeedAutoAdjust,
      .markProcessedNotes = context.settings.markProcessedNotes,
      .customJudge = context.settings.customJudge,
      .showJudgeArea = context.settings.showJudgeArea,
      .notesDisplayTimingMilliseconds =
          context.settings.notesDisplayTimingMilliseconds,
      .notesDisplayTimingAutoAdjust =
          context.settings.notesDisplayTimingAutoAdjust,
      .autoSaveReplay = context.settings.autoSaveReplay,
      .guideSoundEffects = context.settings.guideSoundEffects,
      .extraNoteDepth = context.settings.extraNoteDepth,
      .mineMode = context.settings.mineMode,
      .scrollMode = context.settings.scrollMode,
      .longNoteModifierMode = context.settings.longNoteModifierMode,
      .sevenToNinePattern = context.settings.sevenToNinePattern,
      .sevenToNineType = context.settings.sevenToNineType,
      .constantScroll = !courseNoSpeed() && context.settings.constantScroll,
      .constantFadeInMilliseconds =
          context.settings.constantFadeInMilliseconds,
      .judgementIndicatorEnabled = context.settings.presentation().judgementIndicatorEnabled,
      .judgementIndicatorY = context.settings.presentation().judgementIndicatorY,
      .judgementIndicatorWidthScale =
          context.settings.presentation().judgementIndicatorWidthScale,
      .judgementIndicatorLineThicknessPercent = context.settings.presentation().judgementIndicatorLineThicknessPercent,
      .judgementIndicatorEventHeightPercent = context.settings.presentation().judgementIndicatorEventHeightPercent,
      .judgementIndicatorEventThicknessPercent = context.settings.presentation().judgementIndicatorEventThicknessPercent,
      .judgementIndicatorColorization = judgement_indicator::snapshotColorization(
          context.settings.presentation().judgementIndicatorColorization),
      .judgementIndicatorHudMode =
          context.settings.presentation().judgementIndicatorRenderMode ==
          AppSettings::JudgementIndicatorRenderMode::Hud2D,
      .judgementIndicatorRangeMilliseconds =
          context.settings.presentation().judgementIndicatorRangeMilliseconds,
      .keybombs = context.settings.keybombsForKeyMode(presentationKeyMode()),
      .judgementTextVisibility = context.settings.presentation().judgementTextVisibility,
      .judgementTextY = context.settings.presentation().judgementTextY,
      .judgementTimingY = context.settings.presentation().judgementTimingY,
      .judgementTextSizePercent = context.settings.presentation().judgementTextSizePercent,
      .judgementTextBold = context.settings.presentation().judgementTextBold,
      .judgementComboSeparated = context.settings.presentation().judgementComboSeparated,
      .comboTextY = context.settings.presentation().comboTextY,
      .comboTextSizePercent = context.settings.presentation().comboTextSizePercent,
      .comboTextBold = context.settings.presentation().comboTextBold,
      .judgementTimingSizePercent = context.settings.presentation().judgementTimingSizePercent,
      .judgementTimingBold = context.settings.presentation().judgementTimingBold,
      .pacemakerDiffY = context.settings.presentation().pacemakerDiffY,
      .pacemakerDiffSizePercent = context.settings.presentation().pacemakerDiffSizePercent,
      .pacemakerDiffBold = context.settings.presentation().pacemakerDiffBold,
      .pacemakerDisplayMode = pacemaker::displayModeFromId(context.settings.pacemakerDisplayMode),
      .judgementCounterEnabled = context.settings.presentation().judgementCounterEnabled,
      .judgementCounterPosition = context.settings.presentation().judgementCounterPosition,
      .fastSlowCriteria = context.settings.presentation().judgementTimingFastSlowCriteria,
      .millisecondsCriteria =
          context.settings.presentation().judgementTimingMillisecondsCriteria,
      .gaugeBarPosition = context.settings.presentation().gaugeBarPosition,
      .touchVisualizationEnabled = options.touchVisualizationEnabled.value_or(
          context.settings.touchVisualizationEnabled),
      .replayGhostRenderingEnabled =
          options.replayGhostRenderingEnabled.value_or(true),
      .judgeAlgorithmImageIndex =
          beatorajaJudgeAlgorithmImageIndex(context.settings.notePriorityMode),
  };
  playfieldVisualStateStore->setConfiguration(playfieldPresentationConfiguration);
  presentation->configure(playfieldPresentationConfiguration);
  ownedPresentationEventFanout =
      std::make_unique<PlayfieldPresentationEventFanout>(
          *playfieldVisualStateStore, *presentation);
  presentationEventFanout = ownedPresentationEventFanout.get();
  std::string musicStopError;
  context.musicPlayer.Stop(musicStopError);
  // The chart's audio was already loaded and scheduled (preload worker or
  // launch thread); keep the audio device open so play() short-circuits the
  // multi-hundred-ms device start instead of stopping and re-opening it.
  (void)context.jukebox.stopKeepDevice();
  if (shouldEnterPracticeMenu()) {
    if (!enterPracticeMenu()) {
      return;
    }
  }
  if (!practiceMenuActive && !reset()) {
    return;
  }
  if (!isReplayPlayback() && !options.autoPlay) {
    const auto activeInputScopes =
        makeGameplayInputScopes(presentationKeyMode());
    const auto &gameplayInputProfile = context.inputProfile;
    pauseHandledByInputPipeline = true;
    ownedInputHandler = std::make_unique<RhythmInputHandler>(
        this, chart->Meta, context.inputDeviceRegistry, gameplayInputProfile,
        activeInputScopes,
        [this](const input::LogicalInputTransition &transition) {
          handleLogicalInputCommand(transition);
        },
        context.settings.playAreaWidthForKeyMode(presentationKeyMode()),
        LogicalGameplayRegistryPolicy{},
        [this](const auto &transition) {
          consumePracticeMenuLaneInput(transition.physicalLane,
                                       transition.pressed);
          captureModernReplayInput(
              transition.physicalLane, transition.control,
              transition.hasReplayControl, transition.pressed,
              transition.replayOnly, transition.source.timestampMicros);
          if (transition.hasReplayControl &&
              gameplay::tracksStartSelectInput(transition.control.kind, transition.replayOnly)) {
            consumeStartSelectInput(
                {.control = transition.control,
                 .pressed = transition.pressed,
                 .timestampMicros = static_cast<std::int64_t>(
                     transition.source.timestampMicros)});
          }
        });
    inputHandler = ownedInputHandler.get();
    inputLaneOrderRevision.reset();
    inputHandler->setDragModeEnabled(
        assist_options::isDragMode(options.assistOption));
    inputHandler->setLongNoteHeldCallback([this](int lane) -> std::optional<bool> {
      if (!realtimeGameplayAuthorityActive()) {
        return std::nullopt;
      }
      return RealtimeGameplaySession::scratchLongNoteHeld(
          realtimeGameplaySession.get(), lane);
    });
    inputHandler->setTouchEventCallback([this](SDL_FingerID fingerIndex,
                                               ReplayTouchAction action,
                                               Vector3 normalizedLocation,
                                               std::uint64_t timestampMicros) {
      if (realtimeGameplaySession) realtimeGameplaySession->legacyTouchPress = {};
      return handleTouchInput(fingerIndex, action, normalizedLocation, timestampMicros);
    }, [this](SDL_FingerID finger, gameplay::TouchPress::State state) {
      gameplay::TouchPress press{state};
      if (state == gameplay::TouchPress::State::Accepted && realtimeGameplaySession &&
          realtimeGameplaySession->legacyTouchPress.ticket) {
        press = realtimeGameplaySession->legacyTouchPress;
      }
      touchVisualization.setLegacyPress(finger, press);
    });
    inputHandler->discardPendingTouchEvents();
    refreshGameplayPresentationGeometry();
    if (!guidedAccessReminderPending) {
      inputHandler->startListenSDL();
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
      // The practice menu has no realtime worker/raw touch registration yet.
      if (practiceMenuActive) inputHandler->startListenTouch();
#else
      inputHandler->startListenTouch();
#endif
    }
  }

  for (const auto &lane : chart->Meta.GetTotalLaneIndices()) {
    lanePressed[lane] = false;
  }
  startButtonPressed = false;
  selectButtonPressed = false;

  ownedLaneInputController = std::make_unique<RhythmLaneInputController>(
      chart, presentationEventFanout, lanePressed,
      rulesetPolicyBuild.policy->judge,
      options.longNoteMode, practiceNoteRange());
  laneInputController = ownedLaneInputController.get();

  if (!practiceMenuActive) {
    (void)startRealtimeGameplayAuthority();
  }

  if constexpr (kShowLaneStateOverlay) {
    ownedLaneStateText =
        std::make_unique<TextView>("assets/fonts/notosanscjkjp.ttf", 32);
    laneStateText = ownedLaneStateText.get();
    laneStateText->setPosition(100, 100);
    updateLaneStateText();
  }

  /* pause screen */
  const bool coursePlayback = isCoursePlayback();
  pauseLayout =
      new View(0, 0, rendering::window_width, rendering::window_height);
  addView(pauseLayout);
  pauseLayout->setFocusScope();
  pauseLayout->setOnNavigationBack([this] { closePauseMenu(); });
  pauseLayout->setFlexDirection(FlexDirection::Column);
  pauseLayout->setAlignItems(YGAlignCenter);
  pauseLayout->setJustifyContent(YGJustifyCenter);
  pauseLayout->setThemedBackgroundColor(app_theme::scrim);
  {
    auto pauseScreen = new View();
    pauseScreen->setWidth(520);
    const bool showsPausePenalty = !coursePlayback && !isReplayPlayback();
    pauseScreen->setHeight((options.practiceSession != nullptr ? 500 : 430) +
                            (showsPausePenalty ? 64 : 0));
    pauseScreen->setFlexDirection(FlexDirection::Column);
    pauseScreen->setAlignItems(YGAlignCenter);
    pauseScreen->setJustifyContent(YGJustifyCenter);
    pauseScreen->setGap(14);
    pauseScreen->setPadding(Edge::All, 28);
    pauseScreen->setThemedBackgroundColor(app_theme::panelStrong);
    pauseScreen->setCornerRadius(app_theme::panelRadius());
    pauseScreen->setBorderColor(app_theme::hairlineSubtle());
    pauseScreen->setBorderWidth(1);
    {
      auto makePauseButton = [](const std::string &label, const Color &normal,
                                const Color &hover, const Color &pressed,
                                const Color &border, auto onClick) {
        auto button = new Button();
        auto text = new TextView(app_theme::font, 24);
        text->setText(label);
        text->setAlign(TextView::CENTER);
        text->setVAlign(TextView::MIDDLE);
        text->setColor(app_theme::sdl(normal.a >= 230
            ? app_theme::onAction() : app_theme::textPrimary()));
        button->setContentView(text);
        button->setOnClickListener(onClick);
        button->setSize(360, 64);
        button->setCornerRadius(app_theme::controlRadius());
        button->setBackgroundColors(normal, hover, pressed);
        button->setBorderColors(app_theme::withAlpha(border, 150),
                                app_theme::withAlpha(border, 190),
                                app_theme::withAlpha(border, 220));
        button->setStyledBorderWidth(1);
        return button;
      };

      auto pauseText = new TextView(app_theme::boldFont, 46, TextView::FontWeight::Bold);
      pauseText->setSize(420, 72);
      pauseText->setText(coursePlayback ? i18n::tr("gameplay.course_menu.badge") : i18n::tr("gameplay.paused.badge"));
      pauseText->setAlign(TextView::CENTER);
      pauseText->setVAlign(TextView::MIDDLE);
      pauseText->setColor(app_theme::sdl(app_theme::textPrimary()));
      pauseScreen->addView(pauseText);
      if (showsPausePenalty) {
        auto penaltyText = new View();
        pausePenaltyText = penaltyText;
        penaltyText->setVisible(false);
        penaltyText->setDisplay(YGDisplayNone);
        penaltyText->setSize(420, 56);
        penaltyText->setFlexDirection(FlexDirection::Column);
        std::istringstream lines(i18n::tr("gameplay.paused.penalty"));
        for (std::string line; std::getline(lines, line);) {
          auto label = new TextView(app_theme::font, 18);
          label->setSize(420, 28);
          label->setText(line);
          label->setAlign(TextView::CENTER);
          label->setVAlign(TextView::MIDDLE);
          label->setColor(app_theme::sdl(app_theme::textSecondary()));
          penaltyText->addView(label);
        }
        pauseScreen->addView(penaltyText);
      }
      pauseScreen->addView(makePauseButton(
          coursePlayback ? i18n::tr("gameplay.close.label") : i18n::tr("gameplay.resume.label"), app_theme::action(),
          app_theme::actionHover(), app_theme::actionPressed(),
          app_theme::accentBorderStrong(), [this]() { closePauseMenu(); }));
      if (options.practiceSession != nullptr) {
        pauseScreen->addView(makePauseButton(
            i18n::tr("gameplay.restart_section.label"), app_theme::control(), app_theme::controlHover(),
            app_theme::controlPressed(), app_theme::hairline(),
            [this]() { restartCurrentPattern(); }));
        pauseScreen->addView(makePauseButton(
            i18n::tr("gameplay.finish_practice.label"), app_theme::primaryAction(),
            app_theme::primaryActionHover(), app_theme::primaryActionPressed(),
            app_theme::cyan(), [this]() { finishPractice(); }));
        pauseScreen->addView(makePauseButton(
            i18n::tr("gameplay.exit_without_summary.label"), app_theme::dangerAction(),
            app_theme::dangerActionHover(), app_theme::dangerActionPressed(), app_theme::coral(),
            [this]() { exitPracticeWithoutSummary(); }));
      } else {
        const bool canRetrySame =
            !coursePlayback && !isReplayPlayback() && !options.practiceMode &&
            chart != nullptr &&
            gameplayHasSamePatternRandomization(*chart, options);
        pauseScreen->addView(makePauseButton(
            coursePlayback ? i18n::tr("gameplay.restart_course.label")
                           : (isReplayPlayback() ? i18n::tr("gameplay.replay.label") : i18n::tr("gameplay.retry.label")),
            app_theme::control(), app_theme::controlHover(),
            app_theme::controlPressed(), app_theme::hairline(), [this, canRetrySame]() {
              if (isCoursePlayback()) {
                restartCourseFromBeginning();
              } else if (isReplayPlayback() || options.practiceMode ||
                         options.autoPlay || !canRetrySame) {
                restartCurrentPattern();
              } else {
                retryWithNewPattern();
              }
            }));
        if (canRetrySame) {
          pauseScreen->addView(makePauseButton(
              i18n::tr("gameplay.retry_same.label"), app_theme::control(), app_theme::controlHover(),
              app_theme::controlPressed(), app_theme::hairline(),
              [this]() { restartCurrentPattern(); }));
        }
        pauseScreen->addView(makePauseButton(
            i18n::tr("gameplay.exit.label"), app_theme::dangerAction(), app_theme::dangerActionHover(),
            app_theme::dangerActionPressed(), app_theme::coral(), [this]() {
              context.jukebox.stop();
              defer(
                  [this]() {
                    if (options.returnScene != nullptr) {
                      context.sceneManager->changeScene(options.returnScene,
                                                        false);
                    } else {
                      context.sceneManager->changeScene("MainMenu");
                    }
                    return false;
                  },
                  0, true);
            }));
      }
    }

    pauseLayout->addView(pauseScreen);
  }
  pauseLayout->setVisible(false);

  /* pause button */
  pauseButton = new Button(rendering::window_width - 70, 50, 40, 40);
  addView(pauseButton);
  auto pauseText = new TextView(ui_icons::kFontAwesomeSolidPath, 24);
  pauseText->setText(ui_icons::textForCodepoint(kIconPause));
  pauseText->setAlign(TextView::CENTER);
  pauseText->setVAlign(TextView::MIDDLE);
  pauseText->setColor(app_theme::sdl(app_theme::textPrimary()));
  pauseButton->setContentView(pauseText);
  pauseButton->setSize(52, 52);
  pauseButton->setCornerRadius(app_theme::controlRadius());
  pauseButton->setThemedBackgroundColors(app_theme::control,
                                         app_theme::controlHover,
                                         app_theme::controlPressed);
  pauseButton->setThemedBorderColors(app_theme::hairline,
                                     app_theme::accentBorder,
                                     app_theme::accentBorderStrong);
  pauseButton->setStyledBorderWidth(1);
  pauseButton->setOnClickListener([this]() {
    if (canSkipResultDelay()) {
      skipResultDelay();
      return;
    }
    if (isCoursePlayback()) {
      return;
    }
    showPauseMenu(true);
  });

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  skinResetLayoutButton =
      new Button(rendering::window_width - 250, 38, 162, 52);
  addView(skinResetLayoutButton);
  auto resetLayoutText =
      new TextView(app_theme::font, 20);
  resetLayoutText->setText(i18n::tr("gameplay.reset_layout.label"));
  resetLayoutText->setAlign(TextView::CENTER);
  resetLayoutText->setVAlign(TextView::MIDDLE);
  resetLayoutText->setColor(app_theme::sdl(app_theme::textPrimary()));
  skinResetLayoutButton->setContentView(resetLayoutText);
  skinResetLayoutButton->setSize(162, 52);
  skinResetLayoutButton->setCornerRadius(app_theme::controlRadius());
  skinResetLayoutButton->setThemedBackgroundColors(
      app_theme::control, app_theme::controlHover, app_theme::controlPressed);
  skinResetLayoutButton->setThemedBorderColors(
      app_theme::hairline, app_theme::accentBorder, app_theme::accentBorderStrong);
  skinResetLayoutButton->setStyledBorderWidth(1);
  skinResetLayoutButton->setOnClickListener([this]() {
    auto *coordinator =
        dynamic_cast<PlayfieldPresentationCoordinator *>(presentation);
    if (coordinator != nullptr && coordinator->resetLayoutToFit()) {
      refreshRealtimeTouchLayout();
      updateSkinResetLayoutVisibility();
    }
  });
  skinResetLayoutButton->setVisible(false);
#endif

  if (options.practiceSession != nullptr) {
    createPracticeMenuControls();
    practiceRestartButton =
        new Button(rendering::window_width - 70, 110, 52, 52);
    addView(practiceRestartButton);
    auto restartText = new TextView(ui_icons::kFontAwesomeSolidPath, 24);
    restartText->setText(ui_icons::textForCodepoint(kIconRestart));
    restartText->setAlign(TextView::CENTER);
    restartText->setVAlign(TextView::MIDDLE);
    restartText->setColor(app_theme::sdl(app_theme::textPrimary()));
    practiceRestartButton->setContentView(restartText);
    practiceRestartButton->setCornerRadius(app_theme::controlRadius());
    practiceRestartButton->setThemedBackgroundColors(
        app_theme::control, app_theme::controlHover, app_theme::controlPressed);
    practiceRestartButton->setThemedBorderColors(
        app_theme::hairline, app_theme::accentBorder, app_theme::accentBorderStrong);
    practiceRestartButton->setStyledBorderWidth(1);
    practiceRestartButton->setOnClickListener(
        [this]() { restartCurrentPattern(); });

    practiceHudText = new TextView(app_theme::font, 20);
    addView(practiceHudText);
    practiceHudText->setSize(620, 58);
    practiceHudText->setPositionNoLayout(24, 118);
    practiceHudText->setAlign(TextView::LEFT);
    practiceHudText->setVAlign(TextView::MIDDLE);
    practiceHudText->setColor(app_theme::sdl(app_theme::textPrimary()));
    updatePracticeHud(context.jukebox.getTimeMicros());
  }
  updateSkinResetLayoutVisibility();
  refreshRealtimeTouchLayout();
  setRealtimeGameplayIngressEnabled(!guidedAccessReminderPending);
}

bool GamePlayScene::reset() {
  clearPracticeMenuInput();
  stopCompletionSounds();
  completionSoundTrigger.reset();
  stopGuidedAccessChime(true);
  guidedAccessReminderExiting = false;
  guidedAccessReminder.reset();
  guidedAccessReminderPending = false;
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  guidedAccessReminderPending = !options.guidedAccessReminderSkipped &&
      gameplay::GuidedAccessReminder::required(
      context.settings.ipadGestureReminderEnabled, IsIOSPad(),
      isReplayPlayback(), options.autoPlay,
      isGuidedAccessEnabled());
#endif
  if (guidedAccessReminderLayout != nullptr) {
    guidedAccessReminderLayout->setVisible(false);
  }
  stopRealtimeGameplayAuthority(false);
  context.refreshAudioTimingProfile(true);
  if (!isReplayPlayback() && !options.autoPlay && !options.practiceMode && !options.practiceSession)
    options.autoKeySound = !context.settings.inputKeysoundEnabled;
  if (ownedInputHandler != nullptr) {
    const auto scopes =
        makeGameplayInputScopes(presentationKeyMode());
    ownedInputHandler->setBindings(
        context.inputProfile,
        scopes);
  }
  if (guidedAccessReminderPending && inputHandler != nullptr) {
    inputHandler->stopListen();
    inputHandler->discardPendingTouchEvents();
  }
  realtimeGameplayAuthorityWaitingForSkinGeometry = false;
  playbackInitializationFailed = false;
  backgroundGaugeFailurePending = false;
  quickRetryPending = false;
  context.inputDeviceRegistry.resetGyroscopeTurntableSession();
  // Retry and Retry Same both begin a new attempt. Rebuild all attempt facts
  // so runtime modifiers (including pause use) never leak into the retry.
  if (!isReplayPlayback() && rulesetPolicyBuild.policy.has_value()) {
    attemptProvenance = captureScoreProvenanceAtPlayStart(
        options, chart->Meta, *rulesetPolicyBuild.policy);
  }
  ownedState.reset();
  state = nullptr;
  presentation->reset();
  playfieldPresentationConfiguration.playAreaWidth =
      context.settings.playAreaWidthForKeyMode(presentationKeyMode());
  presentation->configure(playfieldPresentationConfiguration);
  gameplaySkinSafeBoundsInitialized = false;
  updateSkinResetLayoutVisibility();
  playfieldProjection.reset();
  capturedPlayfieldVisualState = {};
  capturedPlayfieldProjection = {};
  if (laneInputController != nullptr) {
    laneInputController->resetLaneStates();
    updateLaneStateText();
  }
  // reset all notes
  for (const auto &measure : chart->Measures) {
    for (const auto &timeline : measure->TimeLines) {
      for (const auto &note : timeline->Notes) {
        if (note == nullptr) {
          continue;
        }
        note->Reset();
      }
      for (const auto &note : timeline->InvisibleNotes) {
        if (note == nullptr) {
          continue;
        }
        note->Reset();
      }
      for (const auto &note : timeline->LandmineNotes) {
        if (note == nullptr) {
          continue;
        }
        note->Reset();
      }
    }
  }
  for (auto *note : chart_playability::noteIdentities(*chart).notes) {
    note->Reset();
  }
  context.jukebox.stop();
  std::string playbackRateError;
  const bool playbackRateApplied =
      context.jukebox.setPlaybackRate(options.playback, playbackRateError);
  const auto playbackInitialization =
      gameplay_startup::playbackInitializationResult(playbackRateApplied,
                                                     playbackRateError);
  if (!playbackInitialization.mayStartAttempt) {
    SDL_LogError(SDL_LOG_CATEGORY_AUDIO,
                 "Gameplay playback rate could not be applied: %s",
                 playbackInitialization.visibleStatus.c_str());
    showPlaybackInitializationFailure(playbackInitialization.visibleStatus);
    return false;
  }
  const long long startPositionMicros = getStartPositionMicros();
  const std::optional<long long> practiceKeySoundCutoff =
      options.practiceSession != nullptr || options.practiceLeadInMicros > 0
          ? std::optional<long long>(startPositionMicros)
          : std::nullopt;
  const long long audioSeekPosition = getAudioSeekPositionMicros();
  if (options.practiceSession != nullptr) {
    const auto &configuration = options.practiceSession->configuration();
    preparationPlan = preparation::buildPracticePlan(
        *chart, context.settings.startLaneIndicatorsEnabled,
        configuration.startMicros, configuration.endMicros,
        configuration.countInBeats, configuration.playback);
  } else {
    const bool prepMetronomeEnabled = gameplay_timing::shouldApplyPrepMetronome(
        context.settings.prepMetronomeEnabled, options.practiceLeadInMicros,
        startPositionMicros);
    preparationPlan = preparation::buildNormalPlan(
        *chart, context.settings.startLaneIndicatorsEnabled,
        prepMetronomeEnabled, audioSeekPosition, startPositionMicros,
        std::nullopt, options.playback,
        context.settings.prepMetronomeMaxDurationMilliseconds);
  }
  context.jukebox.schedule(
      *chart, options.autoKeySound, isCancelled, practiceKeySoundCutoff,
      preparationPlan.metronome.enabled ? &preparationPlan.metronome : nullptr,
      options.clubMode);
  if (options.replayData != nullptr && !options.autoKeySound) {
    std::optional<gameplay::GameplayTimeRange> allowedRange;
    std::optional<gameplay::GameplayTimeRange> preparationRange;
    if (const auto range = practiceNoteRange(); range.has_value()) {
      allowedRange = {.startMicros = range->startMicros,
                      .endMicros = range->endMicros};
      preparationRange = {
          .startMicros = getGameplayTimeMicros(
              preparationPlan.laneIndicator.startTimeMicros),
          .endMicros = getGameplayTimeMicros(
              preparationPlan.laneIndicator.endTimeMicros),
      };
    }
    const auto definition =
        gameplay::buildGameplayDefinition(*chart, options.longNoteMode);
    const auto replayKeysounds =
        buildReplayKeysoundSchedule(definition, options.replayData->events,
                                    getAudioOffsetMicros(), allowedRange,
                                    preparationRange, options.ruleset,
                                    options.replayData->audioUpdates);
    context.jukebox.appendScheduledAudioEvents(replayKeysounds);
  }
  playfieldFrameSerial = 0;
  playfieldLaneCoverResetPending = false;
  if (startSelectControl.has_value()) {
    startSelectControl->reset();
  }
  if (playfieldVisualStateStore != nullptr) {
    playfieldVisualStateStore->resetModel(playfieldChartVisualModel);
    if (options.replayData != nullptr) {
      playfieldVisualStateStore->setReplayTouchTimeline(
          verifiedReplayTouches(options.replayData));
    }
    playfieldVisualStateStore->setSceneStartMicros(
        getVisualTimeMicros(getGameplayTimeMicros(
            preparationPlan.skinAnimationStartTimeMicros())));
    playfieldVisualStateStore->setPlayStartMicros(getStartPositionMicros());
    playfieldVisualStateStore->clearLiveTouchPoints();
  }
  touchVisualization.clear();
  currentGameplayBpm = chart != nullptr ? chart->Meta.Bpm : 0.0;
  currentGameplayScrollRate = 1.0;
  ownedState = std::make_unique<RhythmState>(chart, false,
                                             rulesetPolicyBuild.policy->gauge);
  state = ownedState.get();
  const bool courseReplayPlayback = isReplayPlayback() && isCoursePlayback() &&
                                    options.courseSession != nullptr &&
                                    options.courseSession->courseReplayPlayback;
  const GaugeType initialGaugeType =
      courseReplayPlayback
          ? options.gaugeType
          : (isReplayPlayback() ? options.replayData->initialGaugeType
                                : options.gaugeType);
  const GaugeProfile gaugeProfile = isReplayPlayback() && !isCoursePlayback()
                                        ? GaugeProfile::Standard
                                        : options.gaugeProfile;
  const GaugeAutoShiftMode gaugeAutoShift =
      courseReplayPlayback
          ? options.gaugeAutoShift
          : (isReplayPlayback() ? options.replayData->gaugeAutoShift
                                : options.gaugeAutoShift);
  state->configureGauge(initialGaugeType, gaugeAutoShift, gaugeProfile,
                        options.gaugeAutoShiftLowerBound);
  if (options.startingGaugePercent.has_value()) {
    state->setStartingGaugePercent(*options.startingGaugePercent);
  }
  if (options.courseSession != nullptr &&
      options.courseSession->courseCarriedGauge() != nullptr) {
    GaugeStateSnapshot carriedGauge =
        *options.courseSession->courseCarriedGauge();
    carriedGauge.gaugeProfile = state->gaugeProfile;
    state->restoreGaugeState(carriedGauge);
  }
  if (isCoursePlayback()) {
    state->combo = options.courseSession->courseCarriedCombo();
    state->maxCombo = options.courseSession->courseMaximumCombo();
    state->resetGaugeEvidence();
    courseStageInitialGauge = state->gaugeSnapshot();
  } else {
    courseStageInitialGauge.reset();
  }
  const std::string assistOption = isReplayPlayback()
                                       ? options.replayData->assistOption
                                       : options.assistOption;
  state->setAssistClearMark(clear_policy::assistClearMarkRequired(
      assistOption, chart->Meta.MinBpm, chart->Meta.MaxBpm, options.playback));
  resetSkinGameplayGraph();
  initializeStartPositionState();
  configurePacemakerTarget();
  configureSkinIrTarget();
  updatePacemakerStatus();
  resetHellChargeGaugeTracking(
      getGameplayTimeMicros(context.jukebox.getTimeMicros()));
  configureQuickRetry();
  state->isPlaying = !guidedAccessReminderPending;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  const long long initialRawSongTimeMicros = context.jukebox.getTimeMicros();
  const long long initialGameplayTimeMicros =
      getGameplayTimeMicros(initialRawSongTimeMicros);
  capturePlayfieldVisualState(
      initialGameplayTimeMicros,
      getVisualTimeMicros(initialGameplayTimeMicros),
      preparationIndicatorActive(initialRawSongTimeMicros),
      practiceCountInActive(initialRawSongTimeMicros), true);
  acquireGameplaySkinForAttempt();
  if (playbackInitializationFailed) {
    return false;
  }
  updateSkinResetLayoutVisibility();
#endif
  prepareCompletionSounds();
  if (guidedAccessReminderPending) {
    prepareGuidedAccessChime();
    showGuidedAccessReminder();
    return true;
  }
  return startPreparedAttempt();
}

void GamePlayScene::prepareCompletionSounds() {
  if (options.practiceMode || options.practiceSession) return;
  std::atomic_bool cancelled{false};
  for (std::size_t i = 0; i < completionSounds.size(); ++i) {
    if (!completionSounds[i]) {
      completionSounds[i] = context.systemAudio().loadSkinSound(
          fspath_to_path_t(std::filesystem::path(completion_celebration::kSoundPaths[i])),
          cancelled, 1024 * 1024, std::numeric_limits<std::size_t>::max()).handle;
    }
  }
}

void GamePlayScene::stopCompletionSounds(bool release) {
  for (auto &sound : completionSounds) {
    if (!sound) continue;
    context.systemAudio().stopSkinSound(*sound);
    if (release) {
      context.systemAudio().disposeSkinSound(*sound);
      sound.reset();
    }
  }
}

void GamePlayScene::playCompletionSound(bool builtInPresented) {
  if (context.jukebox.isPaused() || isGamePaused) return;
  const auto sound = completionSoundTrigger.poll(
      capturedPlayfieldVisualState.completionCelebration,
      capturedPlayfieldVisualState.clock.visualTimeMicros, builtInPresented);
  if (sound && completionSounds[*sound]) {
    context.systemAudio().playSkinSound(*completionSounds[*sound],
        1.0F, false, audio::Bus::GameplaySfx);
  }
}

void GamePlayScene::prepareGuidedAccessChime() {
  std::atomic<bool> cancelled{false};
  guidedAccessChime = context.systemAudio().loadSkinSound(
      fspath_to_path_t(std::filesystem::path("assets/guided-access-enabled.wav")),
      cancelled, 256 * 1024, std::numeric_limits<std::size_t>::max()).handle;
}

void GamePlayScene::playGuidedAccessChime() {
  if (guidedAccessChime) {
    context.systemAudio().playSkinSound(*guidedAccessChime, 1.0F, false, audio::Bus::MenuSfx);
  }
}

void GamePlayScene::stopGuidedAccessChime(bool release) {
  if (!guidedAccessChime) return;
  auto &audio = context.systemAudio();
  audio.stopSkinSound(*guidedAccessChime);
  if (release) {
    audio.disposeSkinSound(*guidedAccessChime);
    guidedAccessChime.reset();
  }
}

bool GamePlayScene::isGuidedAccessEnabled() const {
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  return IsIOSGuidedAccessEnabled();
#else
  return false;
#endif
}

bool GamePlayScene::continuesAudioInBackground() const {
  return !backgroundGaugeFailurePending &&
         !playbackInitializationFailed && !guidedAccessReminderPending &&
         !practiceMenuActive && state != nullptr && state->isPlaying &&
         !state->isEnding && !context.jukebox.isPaused();
}

void GamePlayScene::updateWhileBackgrounded() {
  if (!continuesAudioInBackground()) return;
  const auto rawSongTimeMicros = context.jukebox.getTimeMicros();
  if (preparationIndicatorActive(rawSongTimeMicros)) return;
  auto gameplayTimeMicros = getGameplayTimeMicros(rawSongTimeMicros);
  bool practiceSectionComplete = false;
  if (options.practiceSession != nullptr) {
    const auto timing = gameplay_timing::practiceFrameTiming(
        rawSongTimeMicros, getAudioOffsetMicros(),
        options.practiceSession->configuration().endMicros);
    gameplayTimeMicros = timing.chartTimeMicros;
    practiceSectionComplete = timing.sectionComplete;
  }
  const auto playtimeMillis = beatorajaPlaytimeMillis(
      chart, options, playfieldChartVisualModel.staticMetadata.lastEventTimeMicros);
  bool sourcePlaytimeElapsed = playtimeMillis.has_value() &&
      skin::beatorajaGameplayStateFinished(gameplayTimeMicros, *playtimeMillis);
  if (realtimeGameplayAuthorityActive()) {
    // The worker owns judging. Only retire audio at the same terminal boundary
    // as the foreground; snapshot/UI transfer waits until rendering resumes.
    const auto snapshot = realtimeGameplaySession->worker->acquireLatestSnapshot();
    const auto action = gameplay::classifyRealtimeGameplayTerminal(
        snapshot ? snapshot->terminalReason : gameplay::GameplayTerminalReason::None,
        options.practiceSession != nullptr, sourcePlaytimeElapsed,
        snapshot && snapshot->attempt.stagePassedNotes >= chart->Meta.TotalNotes);
    if (realtimeGameplaySession->worker->fault() != gameplay::RealtimeGameplayFault::None ||
        action != gameplay::RealtimeGameplayTerminalAction::Wait) {
      context.jukebox.pause();
    }
    return;
  }
  const bool replayAborted = isReplayPlayback() &&
      options.replayData->abortedAtSongTimeMicros.has_value() &&
      gameplayTimeMicros >= *options.replayData->abortedAtSongTimeMicros;
  if (replayAborted) {
    gameplayTimeMicros = *options.replayData->abortedAtSongTimeMicros;
  }
  // Judgement callbacks update CPU presentation state; terminal handling and
  // texture/layout work wait for the next ordinary foreground update.
  advancingGameplayInBackground = true;
  const auto gaugeFailed = [&] {
    // Recorded abort time remains authoritative for survival-gauge replays.
    return state->activeGaugeFailed() &&
        (!isReplayPlayback() || !options.replayData->abortedAtSongTimeMicros.has_value());
  };
  if (isReplayPlayback()) processReplayEvents(gameplayTimeMicros);
  // A long late window can outlast the skin margin in fallback play too.
  // A recorded attempt ends with its own events, even if it ended early.
  sourcePlaytimeElapsed = sourcePlaytimeElapsed &&
      (options.practiceSession || state->stagePassedNotes >= chart->Meta.TotalNotes ||
       (isReplayPlayback() ? replayEventCursor == options.replayData->events.size()
                           : state->passedMeasureCount == chart->Measures.size()));
  if (!gaugeFailed() &&
      !gameplay::shouldCompleteLegacyGameplayState(
          playtimeMillis.has_value(), sourcePlaytimeElapsed,
          state->passedMeasureCount == chart->Measures.size())) {
    updateHellChargeGauge(gameplayTimeMicros);
    if (!gaugeFailed()) checkPassedTimeline(gameplayTimeMicros);
  }
  advancingGameplayInBackground = false;
  if (gaugeFailed() || practiceSectionComplete || replayAborted ||
      gameplay::shouldCompleteLegacyGameplayState(
          playtimeMillis.has_value(), sourcePlaytimeElapsed,
          state->passedMeasureCount == chart->Measures.size())) {
    context.jukebox.pause();
  }
}

void GamePlayScene::onInputQueueOverflow() {
  Scene::onInputQueueOverflow();
  if (practiceMenuActive) clearPracticeMenuInput();
  if (realtimeGameplayAuthorityActive()) {
    const auto timestamp = static_cast<std::uint64_t>(nowMicros());
    realtimeGameplaySession->interruptInput({input::DeviceClass::Keyboard, timestamp, false});
    realtimeGameplaySession->interruptInput({input::DeviceClass::Keyboard, timestamp, true});
    (void)drainRealtimeInputInterruption();
  } else {
    if (inputHandler != nullptr) inputHandler->cancelInputState();
    if (startSelectControl) startSelectControl->reset();
    startButtonPressed = false;
    selectButtonPressed = false;
    cancelCoursePauseHold();
  }
}

void GamePlayScene::onApplicationBackgroundChanged(bool background) {
  if (background && practiceMenuActive) clearPracticeMenuInput();
  if (background) persistFloatingLaneCoverSettings();
  if (inputHandler != nullptr) inputHandler->setApplicationBackground(background);
  if (realtimeGameplayAuthorityActive()) {
    auto &session = *realtimeGameplaySession;
    {
      const std::lock_guard lifecycleLock(session.inputInterruptionMutex);
      const auto timestamp = nowMicros();
#if TARGET_OS_ANDROID
      if (session.androidPhysicalInputGate != nullptr)
        session.androidPhysicalInputGate->setFocused(!background, timestamp);
#else
      if (background && session.physicalInputRouter != nullptr)
        session.physicalInputRouter->cancelInputs(timestamp);
#endif
      if (background) {
        input::LogicalInputTransition command;
        while (session.inputCommands.tryPop(command)) {}
        gameplay::StartSelectControlInput control;
        while (session.startSelectInputs.tryPop(control)) {}
        session.startSelectInputOverflow.store(false, std::memory_order_release);
      }
    }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
    // Close UI samples queued during inactivity before accepting fresh input.
    if (!background) session.cancelNativeUiTouches();
#endif
    setRealtimeGameplayIngressEnabled(!background && state != nullptr &&
        state->isPlaying && (!state->isEnding || naturalResultDelay) && !context.jukebox.isPaused() &&
        (pauseLayout == nullptr || !pauseLayout->getVisible()));
  }
  if (background) {
    if (startSelectControl) startSelectControl->reset();
    startButtonPressed = false;
    selectButtonPressed = false;
    cancelCoursePauseHold();
  }
  guidedAccessReminderBackground = background;
  if (!background && skinIrRankingRequest) {
    // Application backgrounding closes the service's active generation.
    // Reopen through its cache/worker when this scene becomes active again.
    configureSkinIrTarget();
  }
  if (guidedAccessReminderPending) {
    guidedAccessReminder.interrupt();
    if (background) stopGuidedAccessChime();
    if (inputHandler != nullptr) inputHandler->discardPendingTouchEvents();
  }
}

void GamePlayScene::returnFromGuidedAccessReminder() {
  if (guidedAccessReminderExiting) return;
  guidedAccessReminderExiting = true;
  stopGuidedAccessChime(true);
  guidedAccessReminder.reset();
  defer([this]() {
    if (options.returnScene != nullptr &&
        context.sceneManager->backgroundScenes.contains(options.returnScene)) {
      context.sceneManager->changeScene(options.returnScene, false);
    } else {
      context.sceneManager->changeScene("MainMenu", false);
    }
    return false;
  }, 0, true);
}

void GamePlayScene::discardGuidedAccessReminderTouches() {
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR
  std::array<IOSRawTouchEvent, 64> events{};
  while (IOSPopRawTouchEvents(events.data(), events.size()) != 0) {
    // Reminder touches must never reach gameplay or replay capture.
  }
#endif
}

void GamePlayScene::showGuidedAccessReminder() {
  if (guidedAccessReminderLayout == nullptr) {
    auto *overlay = new View();
    guidedAccessReminderLayout = overlay;
    overlay->setFocusScope();
    overlay->setOnNavigationBack([this] { returnFromGuidedAccessReminder(); });
    addView(overlay);
    overlay->setThemedBackgroundColor(app_theme::backdrop);
    overlay->setFlexDirection(FlexDirection::Column);
    overlay->setAlignItems(YGAlignCenter);
    overlay->setJustifyContent(YGJustifyCenter);
    overlay->setGap(18);
    overlay->setPadding(Edge::All, 32);
    auto *title = new TextView(app_theme::boldFont, 40, TextView::FontWeight::Bold);
    guidedAccessReminderTitle = title;
    title->setWidthPercent(100);
    title->setMinHeight(72);
    title->setWrap(true);
    title->setAlign(TextView::CENTER);
    title->setVAlign(TextView::MIDDLE);
    title->setThemedColor(app_theme::textPrimary);
    overlay->addView(title);
    auto *guide = new View();
    guide->setSize(300, 200);
    overlay->addView(guide);
    auto *lock = new TextView(ui_icons::kFontAwesomeSolidPath, 112);
    guidedAccessReminderIcon = lock;
    lock->setAlign(TextView::CENTER);
    lock->setVAlign(TextView::MIDDLE);
    lock->setThemedColor(app_theme::textPrimary);
    lock->setSize(180, 160);
    lock->setPosition(60, 32, YGPositionTypeAbsolute);
    guide->addView(lock);
    auto *why = new TextView(app_theme::boldFont, 26, TextView::FontWeight::Bold);
    guidedAccessReminderWhy = why;
    why->setWidthPercent(100);
    why->setMinHeight(60);
    why->setWrap(true);
    why->setAlign(TextView::CENTER);
    why->setVAlign(TextView::MIDDLE);
    why->setThemedColor(app_theme::cyan);
    why->setMargin(Edge::Bottom, 6);
    overlay->addView(why);
    auto *help = new GuidedAccessInstructionView();
    guidedAccessReminderHelp = help;
    help->setWidthPercent(100);
    help->setMinHeight(140);
    overlay->addView(help);
    auto *disableHelp = new GuidedAccessInstructionView();
    guidedAccessReminderDisableHelp = disableHelp;
    disableHelp->setWidthPercent(100);
    disableHelp->setMinHeight(60);
    disableHelp->setMargin(Edge::Top, 6);
    overlay->addView(disableHelp);
    auto *controls = new View();
    controls->setFlexDirection(FlexDirection::Row);
    controls->setGap(20);
    overlay->addView(controls);
    auto *back = new Button();
    auto *label = new TextView(app_theme::font, 22);
    label->setLocalizedText(i18n::message("gameplay.ipad_gesture_reminder.back"));
    label->setAlign(TextView::CENTER);
    label->setVAlign(TextView::MIDDLE);
    label->setThemedColor(app_theme::textPrimary);
    back->setContentView(label);
    back->setSize(300, 64);
    back->setCornerRadius(app_theme::controlRadius());
    back->setThemedBackgroundColors(
        []() { return app_theme::withAlpha(app_theme::textPrimary(), 12); },
        []() { return app_theme::withAlpha(app_theme::textPrimary(), 26); },
        []() { return app_theme::withAlpha(app_theme::textPrimary(), 38); });
    back->setOnClickListener([this]() { returnFromGuidedAccessReminder(); });
    controls->addView(back);
    auto *dismiss = new Button();
    auto *dismissLabel = new TextView(app_theme::font, 22);
    dismissLabel->setLocalizedText(i18n::message("gameplay.ipad_gesture_reminder.dismiss"));
    dismissLabel->setAlign(TextView::CENTER);
    dismissLabel->setVAlign(TextView::MIDDLE);
    dismissLabel->setThemedColor(app_theme::textPrimary);
    dismiss->setContentView(dismissLabel);
    dismiss->setSize(300, 64);
    dismiss->setCornerRadius(app_theme::controlRadius());
    dismiss->setThemedBackgroundColors(
        []() { return app_theme::withAlpha(app_theme::textPrimary(), 12); },
        []() { return app_theme::withAlpha(app_theme::textPrimary(), 26); },
        []() { return app_theme::withAlpha(app_theme::textPrimary(), 38); });
    dismiss->setOnClickListener([this]() { options.guidedAccessReminderSkipped = true; });
    controls->addView(dismiss);
    guidedAccessButtonMarker = new View();
    guidedAccessButtonMarker->setPosition(0, 0, YGPositionTypeAbsolute);
    guidedAccessButtonMarker->setCornerRadius(0);
    overlay->addView(guidedAccessButtonMarker);
    guidedAccessButtonHint = new TextView(app_theme::font, 22);
    guidedAccessButtonHint->setPosition(0, 0, YGPositionTypeAbsolute);
    guidedAccessButtonHint->setAlign(TextView::CENTER);
    guidedAccessButtonHint->setVAlign(TextView::MIDDLE);
    guidedAccessButtonHint->setWrap(true);
    guidedAccessButtonHint->setPadding(Edge::All, 8);
    guidedAccessButtonHint->setThemedColor(app_theme::textPrimary);
    guidedAccessButtonHint->setThemedBackgroundColor(app_theme::panelStrong);
    guidedAccessButtonHint->setCornerRadius(app_theme::controlRadius());
    overlay->addView(guidedAccessButtonHint);
    guidedAccessButtonCheck = new TextView(ui_icons::kFontAwesomeSolidPath, 24);
    guidedAccessButtonCheck->setText(ui_icons::textForCodepoint(0xf00c));
    guidedAccessButtonCheck->setSize(28, 40);
    guidedAccessButtonCheck->setPosition(0, 0, YGPositionTypeAbsolute);
    guidedAccessButtonCheck->setAlign(TextView::CENTER);
    guidedAccessButtonCheck->setVAlign(TextView::MIDDLE);
    // TextView is a measured Yoga leaf; the icon must be an overlay sibling.
    overlay->addView(guidedAccessButtonCheck);
  }
  guidedAccessReminderLayout->setSize(rendering::window_width,
                                     rendering::window_height);
  guidedAccessReminderLayout->setVisible(true);
  const bool confirming = guidedAccessReminder.confirming();
  ipad_hardware::ButtonLocation buttonLocation;
  gameplay::ButtonCueInsets cueInsets;
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  buttonLocation = GetIOSHardwareButtonLocation();
  const auto safeInsets = GetIOSSafeAreaInsetsNormalized();
  cueInsets = {static_cast<int>(safeInsets.top * rendering::window_height),
               static_cast<int>(safeInsets.right * rendering::window_width),
               static_cast<int>(safeInsets.bottom * rendering::window_height),
               static_cast<int>(safeInsets.left * rendering::window_width)};
#endif
  const float progress = guidedAccessReminder.progress();
  auto cue = gameplay::layoutButtonCue(buttonLocation, rendering::window_width,
                                       rendering::window_height, cueInsets);
  if (confirming) {
    cue = gameplay::confirmButtonCue(cue, buttonLocation.edge,
        rendering::window_width, rendering::window_height, progress);
  }
  guidedAccessButtonMarker->setVisible(cue.marker.width > 0);
  guidedAccessButtonMarker->setSize(cue.marker.width, cue.marker.height);
  guidedAccessButtonMarker->setPositionNoLayout(cue.marker.x, cue.marker.y);
  // Three gentle pulses suggest triple-clicking, followed by a pause.
  const float pulseTime = static_cast<float>(SDL_GetTicks() % 1800);
  const float pulse = pulseTime < 900 ? std::sin(3.14159265F * pulseTime / 300) : 0;
  guidedAccessButtonMarker->setBackgroundColor(
      app_theme::withAlpha(app_theme::lime(), confirming
          ? 255 : 150 + static_cast<int>(105 * pulse * pulse)));
  guidedAccessButtonHint->setSize(cue.label.width, cue.label.height);
  guidedAccessButtonHint->setPositionNoLayout(cue.label.x, cue.label.y);
  guidedAccessButtonHint->setPadding(Edge::Left, confirming ? 48 : 8);
  guidedAccessButtonHint->setLocalizedText(i18n::message(
      confirming ? "gameplay.ipad_gesture_reminder.enabled"
      : buttonLocation.button == ipad_hardware::Button::Home
          ? "gameplay.ipad_gesture_reminder.home_button"
          : "gameplay.ipad_gesture_reminder.top_button"));
  guidedAccessButtonHint->setThemedColor(app_theme::textPrimary);
  guidedAccessButtonHint->setThemedBackgroundColor(app_theme::panelStrong);
  guidedAccessButtonCheck->setThemedColor(app_theme::lime);
  guidedAccessButtonHint->setVisible(cue.label.width > 0);
  guidedAccessButtonCheck->setVisible(confirming && guidedAccessButtonHint->getVisible());
  if (confirming && cue.label.width > 0) {
    const int textWidth = guidedAccessButtonHint->measureTextWidth(guidedAccessButtonHint->getText());
    guidedAccessButtonCheck->setPositionNoLayout(
        cue.label.x + (cue.label.width - textWidth) / 2 - 16,
        cue.label.y + (cue.label.height - 40) / 2);
  }
  const bool locked = confirming && progress >= 0.18F;
  guidedAccessReminderIcon->setText(
      ui_icons::textForCodepoint(locked ? kIconLock : kIconLockOpen));
  // Close the lock near the top of the first hop, then settle with a smaller bounce.
  constexpr float pi = 3.14159265F;
  const float bounce = progress < 0.60F
      ? 32.0F * std::sin(pi * progress / 0.60F)
      : progress < 0.82F ? 7.0F * std::sin(pi * (progress - 0.60F) / 0.22F) : 0.0F;
  guidedAccessReminderIcon->setPositionNoLayout(60, 32 - std::lround(bounce));
  guidedAccessReminderIcon->setColor(
      app_theme::sdl(locked ? app_theme::lime() : app_theme::textPrimary()));
  guidedAccessReminderTitle->setLocalizedText(i18n::message(confirming
      ? "gameplay.ipad_gesture_reminder.ready_title"
      : "gameplay.ipad_gesture_reminder.title"));
  guidedAccessReminderWhy->setLocalizedText(i18n::message("gameplay.ipad_gesture_reminder.why"));
  guidedAccessReminderWhy->setVisible(!confirming);
  guidedAccessReminderDisableHelp->setLocalizedText(
      i18n::message("gameplay.ipad_gesture_reminder.disable_help"));
  guidedAccessReminderDisableHelp->setVisible(!confirming);
  const char *buttonNameKey = buttonLocation.button == ipad_hardware::Button::Home
      ? "gameplay.ipad_gesture_reminder.button.home"
      : buttonLocation.button == ipad_hardware::Button::Top
          ? "gameplay.ipad_gesture_reminder.button.top"
          : "gameplay.ipad_gesture_reminder.button.unknown";
  guidedAccessReminderHelp->setLocalizedText(confirming
      ? i18n::message("gameplay.ipad_gesture_reminder.ready_help")
      : i18n::message("gameplay.ipad_gesture_reminder.help",
                     {{"button", i18n::message(buttonNameKey)}}));
  if (pauseButton != nullptr) pauseButton->setVisible(false);
  if (practiceRestartButton != nullptr) practiceRestartButton->setVisible(false);
  if (practiceHudText != nullptr) practiceHudText->setVisible(false);
  if (skinResetLayoutButton != nullptr) skinResetLayoutButton->setVisible(false);
  if (pauseLayout != nullptr) pauseLayout->setVisible(false);
}

bool GamePlayScene::startPreparedAttempt() {
  stopGuidedAccessChime(true);
  state->isPlaying = true;
  if (pauseButton != nullptr) pauseButton->setVisible(true);
  if (practiceRestartButton != nullptr) practiceRestartButton->setVisible(true);
  if (practiceHudText != nullptr) practiceHudText->setVisible(true);
  if (inputHandler != nullptr) {
    inputHandler->discardPendingTouchEvents();
    inputHandler->startListenSDL();
#if !(TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR)
    inputHandler->startListenTouch();
#endif
  }
  const auto playbackStarted =
      context.jukebox.play(preparationPlan.playbackStartTimeMicros);
  if (!playbackStarted.success) {
    showPlaybackInitializationFailure(
        gameplay_startup::playbackInitializationResult(
            false, playbackStarted.diagnostic).visibleStatus);
    return false;
  }
  replayEventCursor = 0;
  replayLaneCoverCursor = 0;
  floatingLaneCoverDragActive = false;
  floatingLaneCoverDragChanged = false;
  floatingLaneCoverFinger = -1;
  floatingLaneCoverDragOffsetY = 0.0f;
  if (isReplayPlayback()) {
    const long long initialReplayTime =
        getGameplayTimeMicros(context.jukebox.getTimeMicros());
    processReplayLaneCoverEvents(initialReplayTime);
  }
  buildReplayNoteLookup();
  beginReplayRecording();
  if (options.practiceSession != nullptr) {
    options.practiceSession->beginAttempt();
  }
  updatePracticeHud(context.jukebox.getTimeMicros());
  updateGaugeStatusText();
  if (gameplay::shouldAttemptRealtimeGameplayReset(
          laneInputController != nullptr, inputHandler != nullptr,
          options.autoPlay)) {
    (void)startRealtimeGameplayAuthority();
  }
  return true;
}

void GamePlayScene::showPlaybackInitializationFailure(
    const std::string &message, bool allowRetry) {
  if (allowRetry) stopRealtimeGameplayAuthority(false);
  guidedAccessReminderPending = false;
  if (guidedAccessReminderLayout != nullptr) {
    guidedAccessReminderLayout->setVisible(false);
  }
  playbackInitializationFailed = true;
  pauseHandledByInputPipeline = true;
  if (state != nullptr) {
    state->isPlaying = false;
    state->isEnding = true;
  }
  context.jukebox.stop();
  if (inputHandler != nullptr) {
    inputHandler->stopListen();
  }
  ownedInputHandler.reset();
  inputHandler = nullptr;
  if (pauseLayout != nullptr) {
    pauseLayout->setVisible(false);
  }
  if (pauseButton != nullptr) {
    pauseButton->setVisible(false);
  }
  if (practiceRestartButton != nullptr) {
    practiceRestartButton->setVisible(false);
  }
  if (skinResetLayoutButton != nullptr) {
    skinResetLayoutButton->setVisible(false);
  }
  if (playbackFailureLayout != nullptr) {
    if (playbackFailureMessage) playbackFailureMessage->setText(message);
    if (playbackRetryButton) playbackRetryButton->setEnabled(allowRetry);
    return;
  }

  playbackFailureLayout =
      new View(0, 0, rendering::window_width, rendering::window_height);
  addView(playbackFailureLayout);
  playbackFailureLayout->setFlexDirection(FlexDirection::Column);
  playbackFailureLayout->setAlignItems(YGAlignCenter);
  playbackFailureLayout->setJustifyContent(YGJustifyCenter);
  playbackFailureLayout->setGap(18);
  playbackFailureLayout->setPadding(Edge::All, 32);
  playbackFailureLayout->setThemedBackgroundColor(app_theme::backdrop);

  auto *title = new TextView(app_theme::boldFont, 38, TextView::FontWeight::Bold);
  title->setText(i18n::tr("gameplay.playback_unavailable.badge"));
  title->setAlign(TextView::CENTER);
  title->setVAlign(TextView::MIDDLE);
  title->setColor(app_theme::sdl(app_theme::textPrimary()));
  title->setSize(720, 64);
  playbackFailureLayout->addView(title);

  auto *detail = new TextView(app_theme::font, 22);
  detail->setText(message);
  detail->setAlign(TextView::CENTER);
  detail->setVAlign(TextView::MIDDLE);
  detail->setColor(app_theme::sdl(app_theme::textSecondary()));
  detail->setSize(820, 84);
  playbackFailureMessage = detail;
  playbackFailureLayout->addView(detail);
  if (allowRetry) {
    playbackRetryButton = new Button();
    auto *label = new TextView(app_theme::font, 24);
    label->setText(i18n::tr("gameplay.retry.label"));
    label->setAlign(TextView::CENTER);
    label->setVAlign(TextView::MIDDLE);
    label->setThemedColor(app_theme::textPrimary);
    playbackRetryButton->setContentView(label);
    playbackRetryButton->setSize(320, 64);
    playbackRetryButton->setCornerRadius(app_theme::controlRadius());
    playbackRetryButton->setBackgroundColors(app_theme::control(),
                                             app_theme::controlHover(),
                                             app_theme::controlPressed());
    playbackRetryButton->setOnClickListener([this]() {
      if (!playbackRetryButton->isEnabled()) return;
      playbackRetryButton->setEnabled(false);
      if (isCoursePlayback()) {
        if (!restartCourseFromBeginning()) playbackRetryButton->setEnabled(true);
      } else {
        retryWithNewPattern();
      }
    });
    playbackFailureLayout->addView(playbackRetryButton);
  }

  auto *returnButton = new Button();
  auto *returnText = new TextView(app_theme::font, 24);
  returnText->setText(i18n::tr("gameplay.return.label"));
  returnText->setAlign(TextView::CENTER);
  returnText->setVAlign(TextView::MIDDLE);
  returnText->setThemedColor(app_theme::onAction);
  returnButton->setContentView(returnText);
  returnButton->setSize(320, 64);
  returnButton->setCornerRadius(app_theme::controlRadius());
  returnButton->setBackgroundColors(app_theme::primaryAction(),
                                    app_theme::primaryActionHover(),
                                    app_theme::primaryActionPressed());
  returnButton->setThemedBorderColors(app_theme::action,
                                      app_theme::actionHover,
                                      app_theme::actionPressed);
  returnButton->setStyledBorderWidth(1);

  const bool requestedReturnSceneIsLive =
      options.returnScene != nullptr && context.sceneManager != nullptr &&
      context.sceneManager->backgroundScenes.contains(options.returnScene);
  const auto returnTarget =
      gameplay_startup::failureReturnTarget(requestedReturnSceneIsLive);
  const auto returnToSelector = [this, returnTarget, returnButton]() {
    if (!returnButton->isEnabled()) return;
    returnButton->setEnabled(false);
    defer(
        [this, returnTarget]() {
          if (context.sceneManager == nullptr) {
            return false;
          }
          if (returnTarget ==
                  gameplay_startup::FailureReturnTarget::RequestedScene &&
              options.returnScene != nullptr &&
              context.sceneManager->backgroundScenes.contains(
                  options.returnScene)) {
            context.sceneManager->changeScene(options.returnScene, false);
          } else {
            context.sceneManager->changeScene("MainMenu", false);
          }
          return false;
        },
        0, true);
  };
  playbackFailureLayout->setFocusScope();
  playbackFailureLayout->setOnNavigationBack(returnToSelector);
  returnButton->setDefaultFocus();
  returnButton->setOnClickListener(returnToSelector);
  playbackFailureLayout->addView(returnButton);
}

void GamePlayScene::showPauseMenu(bool pausePlayback) {
  if (practiceMenuActive) practiceMenuStartRequested = false;
  setRealtimeGameplayIngressEnabled(false);
  if (startSelectControl) startSelectControl->cancelModifiers();
  startButtonPressed = false;
  selectButtonPressed = false;
  if (gameplay::shouldSuspendRealtimeGameplayForPause(pausePlayback) &&
      realtimeGameplayAuthorityActive() &&
      !realtimeGameplaySession->worker->suspend()) {
    SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                 "Realtime gameplay worker failed to suspend");
  }
  drainTouchVisualization();
  touchVisualization.clear();
  if (pausePlayback) {
    context.jukebox.pause();
    persistFloatingLaneCoverSettings();
    const long long gameplayTimeMicros =
        getGameplayTimeMicros(context.jukebox.getTimeMicros());
    int handledNotes = state != nullptr ? state->stagePassedNotes : 0;
    // TotalNotes excludes mines, and an early HCN tail judgement can finish
    // the score count before its gauge interval ends. Those effects still
    // make pausing an advantage after the last counted judgement.
    const auto hasRemainingEffect = [&](bms_parser::Note *note, bool played,
                                         bool dead, long long playedTime) {
      if (note == nullptr) return false;
      if (note->IsLandmineNote()) return !dead;
      const auto *tail = dynamic_cast<bms_parser::LongNote *>(note);
      if (tail == nullptr || !tail->IsTail()) return false;
      if (!played && !dead) return true;
      return chart != nullptr && tail->Timeline != nullptr &&
             tail->Head != nullptr && tail->Head->Timeline != nullptr &&
             effectiveLongNoteIsHellCharge(tail, chart, options.longNoteMode) &&
             tail->Timeline->Timing > tail->Head->Timeline->Timing &&
             gameplayTimeMicros >= tail->Head->Timeline->Timing &&
             gameplayTimeMicros < tail->Timeline->Timing && played &&
             playedTime < tail->Timeline->Timing;
    };
    bool remainingEffect = false;
    if (realtimeGameplayAuthorityActive()) {
      const auto snapshot = realtimeGameplaySession->worker->acquireLatestSnapshot();
      if (snapshot) {
        handledNotes = snapshot->attempt.stagePassedNotes;
        const auto &notes = realtimeGameplaySession->notes;
        for (std::size_t index = 0; index < notes.size(); ++index) {
          if (index >= snapshot->noteStates.size()) {
            remainingEffect = true;
            break;
          }
          const auto &runtime = snapshot->noteStates[index];
          if (hasRemainingEffect(notes[index], runtime.played, runtime.dead,
                                 runtime.playedTimeMicros)) {
            remainingEffect = true;
            break;
          }
        }
      } else {
        // Do not declare completion from the stale UI copy when the worker
        // is the score authority but cannot provide its suspended snapshot.
        remainingEffect = true;
      }
    } else if (chart != nullptr) {
      for (auto *note : buildRealtimeGameplayNoteLookup(*chart)) {
        if (hasRemainingEffect(note, note->IsPlayed, note->IsDead,
                               note->PlayedTime)) {
          remainingEffect = true;
          break;
        }
      }
    }
    if (!isCoursePlayback() && !isReplayPlayback() && state != nullptr &&
        state->isPlaying && !state->isEnding && chart != nullptr &&
        (handledNotes < chart->Meta.TotalNotes || remainingEffect) &&
        (handledNotes > 0 ||
         hasReachedFirstPlayableNote(*chart, gameplayTimeMicros))) {
      if (!assist_options::isEnabled(attemptProvenance.assistOption)) {
        attemptProvenance.assistOption = assist_options::kAssisted;
      }
      attemptProvenance.eligibility = ScoreEligibility::Modified;
      recordedReplay.provenance = attemptProvenance;
      recordedReplay.assistOption = attemptProvenance.assistOption;
      analyticsReplay.provenance = attemptProvenance;
      analyticsReplay.assistOption = attemptProvenance.assistOption;
      state->lightAssistClearMark = true;
    }
  }
  if (pausePenaltyText != nullptr) {
    const bool showPenalty = state != nullptr &&
                            (state->lightAssistClearMark || state->assistClearMark);
    pausePenaltyText->setVisible(showPenalty);
    pausePenaltyText->setDisplay(showPenalty ? YGDisplayFlex : YGDisplayNone);
  }
  if (playfieldVisualStateStore != nullptr) {
    playfieldVisualStateStore->clearLiveTouchPoints();
  }
  if (pauseLayout != nullptr) {
    pauseLayout->setVisible(true);
  }
  // Flush pre-pause control edges before a second command can resume play.
  drainRealtimeStartSelectInputs();
  if (pauseButton != nullptr) {
    pauseButton->setVisible(false);
  }
  updateSkinResetLayoutVisibility();
  if (practiceRestartButton != nullptr) {
    practiceRestartButton->setVisible(false);
  }
  resetCoursePauseHold();
}

#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
bool GamePlayScene::recoverInterruptedAudio(bool playerRequested) {
  return audio::recoverIOSGameplayAudioIfNeeded(playerRequested, [this] {
    return context.jukebox.audioRuntime().startDevice();
  });
}
#endif

void GamePlayScene::closePauseMenu() {
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  if (state && state->isPlaying && !practiceMenuActive && !recoverInterruptedAudio(true)) return;
#endif
  if (!practiceMenuActive && !isCoursePlayback() && context.jukebox.isPaused()) {
    context.jukebox.resume();
  }
  if (realtimeGameplayAuthorityActive() &&
      !realtimeGameplaySession->worker->resume()) {
    SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                 "Realtime gameplay worker failed to resume");
    return;
  }
  if (context.requestImprovedFramePacing) context.requestImprovedFramePacing();
  if (pauseLayout != nullptr) {
    pauseLayout->setVisible(false);
  }
  if (pauseButton != nullptr) {
    pauseButton->setVisible(true);
  }
  updateSkinResetLayoutVisibility();
  if (practiceRestartButton != nullptr) {
    practiceRestartButton->setVisible(true);
  }
  resetCoursePauseHold();
  // Publish the post-pause overlay geometry and any resize that occurred
  // while detached before raw touch ingress becomes observable again.
  refreshRealtimeTouchLayout();
  setRealtimeGameplayIngressEnabled(true);
}

void GamePlayScene::togglePauseMenuFromInput() {
  if (practiceMenuActive || isCoursePlayback()) {
    if (pauseLayout != nullptr && pauseLayout->getVisible()) {
      closePauseMenu();
    } else {
      showPauseMenu(false);
    }
  } else if (context.jukebox.isPaused()) {
    closePauseMenu();
  } else {
    showPauseMenu(true);
  }
}

void GamePlayScene::handleLogicalInputCommand(
    const input::LogicalInputTransition &transition) {
  if (const auto control = scratchCommandControl(transition)) {
    consumeStartSelectInput({.control = *control, .pressed = transition.pressed,
        .timestampMicros = static_cast<std::int64_t>(transition.timestampMicros)});
    return;
  }
  if (!transition.pressed) {
    return;
  }
  switch (transition.action.kind) {
  case input::LogicalActionKind::Pause:
    togglePauseMenuFromInput();
    break;
  case input::LogicalActionKind::Retry:
    if (isCoursePlayback()) {
      (void)restartCourseFromBeginning();
    } else {
      restartCurrentPattern();
    }
    break;
  case input::LogicalActionKind::LaneCoverIncrease:
    adjustLaneCoverFromInput(1);
    break;
  case input::LogicalActionKind::LaneCoverDecrease:
    adjustLaneCoverFromInput(-1);
    break;
  case input::LogicalActionKind::Start:
  case input::LogicalActionKind::Select:
  case input::LogicalActionKind::Lane:
  case input::LogicalActionKind::ScratchClockwise:
  case input::LogicalActionKind::ScratchCounterClockwise:
    break;
  }
}

void GamePlayScene::consumeStartSelectInput(
    const gameplay::StartSelectControlInput &input) {
  if (!startSelectControl.has_value() || isReplayPlayback() ||
      options.autoPlay) {
    return;
  }
  if (pauseLayout && pauseLayout->getVisible() &&
      (input.control.kind == replay::LogicalControlKind::Start ||
       input.control.kind == replay::LogicalControlKind::Select)) {
    return;
  }
  if (practiceMenuActive && options.practiceSession &&
      replay::isDirectionalScratchControl(input.control.kind)) {
    if ((pauseLayout && pauseLayout->getVisible()) ||
        context.appInBackground.load(std::memory_order_acquire)) return;
    const bool clockwise = input.control.kind == replay::LogicalControlKind::ScratchClockwise;
    if (input.analogScratchTicks > 0) {
      practiceMenuInput.addAnalogTicks(clockwise, input.analogScratchTicks);
    } else if (!input.analogScratch) {
      practiceMenuInput.setScratchPressed(chart->Meta.KeyMode,
          input.control.player, clockwise, input.pressed);
    }
    return;
  }
  const bool noteEnd = state != nullptr && state->isEnding;
  switch (input.control.kind) {
  case replay::LogicalControlKind::Start:
    startButtonPressed = input.pressed;
    break;
  case replay::LogicalControlKind::Select:
    selectButtonPressed = input.pressed;
    break;
  default:
    break;
  }
  if (practiceMenuActive &&
      (input.control.kind == replay::LogicalControlKind::Start ||
       input.control.kind == replay::LogicalControlKind::Select)) {
    practiceMenuStartBlockedUntilMicros = std::max(
        practiceMenuStartBlockedUntilMicros, nowMicros() + 1'000'000);
    practiceMenuStartRequested = false;
  }
  applyStartSelectControlActions(
      input.analogScratchTicks > 0
          ? startSelectControl->applyAnalogScratchTicks(
                input.control, input.analogScratchTicks, input.timestampMicros,
                {.noteEnd = noteEnd})
          : startSelectControl->apply(input.control, input.pressed,
                                      input.timestampMicros,
                                      {.noteEnd = noteEnd},
                                      input.analogScratch));
}

void GamePlayScene::applyStartSelectControlActions(
    const std::vector<gameplay::StartSelectControlAction> &actions) {
  for (const auto &action : actions) {
    switch (action.kind) {
    case gameplay::StartSelectControlActionKind::AdjustHispeed:
      if (!courseNoSpeed() && action.delta != 0) {
        playfieldHispeedState->changeHispeed(action.delta > 0);
        if (context.settings.hispeedFixMode == AppSettings::HiSpeedFixMode::Off) {
          context.settings.gameplayHispeed = playfieldHispeedState->hispeed();
        }
        refreshRuntimePresentationConfiguration();
        floatingLaneCoverSettingsDirty = true;
      }
      break;
    case gameplay::StartSelectControlActionKind::AdjustDuration:
      if (!courseNoSpeed() && action.delta != 0) {
        context.settings.visibleTimeDurationMilliseconds = std::clamp(
            context.settings.visibleTimeDurationMilliseconds + action.delta,
            AppSettings::kMinVisibleTimeMs, AppSettings::kMaxVisibleTimeMs);
        playfieldHispeedState->setDurationMilliseconds(
            context.settings.visibleTimeDurationMilliseconds);
        refreshRuntimePresentationConfiguration();
        floatingLaneCoverSettingsDirty = true;
      }
      break;
    case gameplay::StartSelectControlActionKind::AdjustLaneCover:
      adjustLaneCoverFromInput(static_cast<float>(action.delta) * 0.1F);
      break;
    case gameplay::StartSelectControlActionKind::ToggleLaneCover:
      if (!courseNoSpeed()) {
        playfieldLaneCoverEnabled = !playfieldLaneCoverEnabled;
        context.settings.presentation().laneCoverEnabled = playfieldLaneCoverEnabled;
        playfieldHispeedState->setLaneCoverEnabled(playfieldLaneCoverEnabled);
        playfieldLaneCoverResetPending = false;
        refreshRuntimePresentationConfiguration();
        appendReplayLaneCoverEvent(
            playfieldLaneCoverPercent,
            getGameplayTimeMicros(context.jukebox.getTimeMicros()),
            false, ReplayLaneCoverChangeKind::Enabled);
        floatingLaneCoverSettingsDirty = true;
      }
      break;
    case gameplay::StartSelectControlActionKind::ToggleLiftHiddenTarget:
      playfieldChangeLiftTarget = !playfieldChangeLiftTarget;
      break;
    case gameplay::StartSelectControlActionKind::Exit:
      abortPlayFromStartSelectControl();
      return;
    }
  }
}

void GamePlayScene::refreshRuntimePresentationConfiguration() {
  if (playfieldVisualStateStore == nullptr || presentation == nullptr) {
    return;
  }
  // Native controls can change the custom playfield while ordinary pause idles.
  ui::invalidate();
  playfieldPresentationConfiguration.visibleTimeDurationMilliseconds =
      effectiveVisibleTimeDurationMilliseconds();
  playfieldPresentationConfiguration.configuredHispeed =
      playfieldHispeedState ? playfieldHispeedState->hispeed() : 0.0F;
  playfieldPresentationConfiguration.hispeedMultiplier = 1.0F;
  playfieldPresentationConfiguration.laneCoverHispeedFactor = 1.0F;
  playfieldPresentationConfiguration.laneCoverEnabled =
      playfieldLaneCoverEnabled;
  playfieldPresentationConfiguration.noteStartPositionPercent = playfieldLaneCoverPercent;
  playfieldPresentationConfiguration.liftEnabled = playfieldLiftEnabled;
  playfieldPresentationConfiguration.liftRatio = playfieldLiftRatio;
  playfieldPresentationConfiguration.hiddenEnabled = playfieldHiddenEnabled;
  playfieldPresentationConfiguration.hiddenRatio = playfieldHiddenRatio;
  playfieldPresentationConfiguration.notesDisplayTimingMilliseconds =
      context.settings.notesDisplayTimingMilliseconds;
  playfieldVisualStateStore->setConfiguration(
      playfieldPresentationConfiguration);
  presentation->configure(playfieldPresentationConfiguration);
}

void GamePlayScene::abortPlayFromStartSelectControl() {
  cancelGameplaySkinPreparation();
  if (state == nullptr || state->isEnding || resultTransitionScheduled) {
    return;
  }
  if (options.practiceSession != nullptr) {
    finishPractice();
    return;
  }
  context.jukebox.stop();
  stopRealtimeGameplayAuthority(true);
  const long long finalizationTimeMicros =
      isReplayPlayback() && options.replayData->abortedAtSongTimeMicros.has_value()
          ? *options.replayData->abortedAtSongTimeMicros
          : getGameplayTimeMicros(context.jukebox.getTimeMicros());
  const auto gaugeEvidenceBeforeAbort = state->gaugeEvidence;
  if (chart != nullptr) {
    const NoteTimeRange remainingRange{
        std::numeric_limits<long long>::min(),
        std::numeric_limits<long long>::max()};
    for (auto *note : finalizePendingPracticeNotes(
             *chart, remainingRange, finalizationTimeMicros,
             options.longNoteMode)) {
      const JudgeResult miss(Poor,
                             finalizationTimeMicros - note->Timeline->Timing);
      onJudge(miss, judgeEventClock(finalizationTimeMicros), false, note);
      appendReplayEvent(ReplayEventAction::Miss, note->Lane, note,
                        finalizationTimeMicros, finalizationTimeMicros, miss,
                        false);
    }
  }
  state->failUnfinishedAttempt();
  state->gaugeEvidence = gaugeEvidenceBeforeAbort;
  recordedReplay.abortedAtSongTimeMicros = finalizationTimeMicros;
  state->isEnding = true;
  finishReplayRecording();
  recordedAttemptCompleted = options.practiceMode;
  publishPracticeGhost();
  if (isCoursePlayback()) {
    if (options.courseSession->modernCourseContinuation.has_value()) {
      auto continuation = *options.courseSession->modernCourseContinuation;
      continuation.gauge = state->gaugeSnapshot();
      continuation.adoptedGauge = state->gaugeType;
      continuation.combo = 0;
      options.courseSession->adoptModernCourseContinuation(
          std::move(continuation));
    } else {
      options.courseSession->carriedGauge = state->gaugeSnapshot();
      options.courseSession->carriedCombo = state->combo;
      options.courseSession->maxCombo =
          std::max(options.courseSession->maxCombo, state->maxCombo);
    }
    options.courseSession->recordResult(chart->Meta, *state);
    if (!options.courseSession->courseReplayPlayback) {
      options.courseSession->recordStageProvenance(
          options.courseSession->currentIndex, attemptProvenance);
    }
    if (shouldRecordReplay()) {
      options.courseSession->recordReplayStage(recordedReplay);
    }
  }
  scheduleResultTransition(0);
}

lane_cover::State GamePlayScene::laneCoverState() const noexcept {
  return {.laneCoverPercent = playfieldLaneCoverPercent,
          .laneCoverEnabled = playfieldLaneCoverEnabled,
          .liftEnabled = playfieldLiftEnabled, .liftRatio = playfieldLiftRatio,
          .hiddenEnabled = playfieldHiddenEnabled, .hiddenRatio = playfieldHiddenRatio};
}

void GamePlayScene::adjustLaneCoverFromInput(float deltaPercent) {
  // Replay covers belong to the recording, not to the viewer's saved options.
  if (isReplayPlayback()) return;
  const long long chartTimeMicros =
      getGameplayTimeMicros(context.jukebox.getTimeMicros());
  if (!practiceInputAllowed(chartTimeMicros) || courseNoSpeed() ||
      !playfieldHispeedState) return;
  auto covers = laneCoverState();
  const auto target = lane_cover::adjustmentTarget(covers, playfieldChangeLiftTarget);
  if (!lane_cover::adjust(covers, deltaPercent, playfieldChangeLiftTarget)) return;
  playfieldLaneCoverPercent = covers.laneCoverPercent;
  playfieldLiftRatio = covers.liftRatio;
  playfieldHiddenRatio = covers.hiddenRatio;
  context.settings.presentation().setLaneCoverState(covers);
  const auto bpm = noteDisplayBpmAtGameplayTime(chartTimeMicros);
  if (target == lane_cover::Target::Sudden) {
    playfieldHispeedState->setLaneCover(playfieldLaneCoverPercent, bpm,
                                       context.settings.hispeedAutoAdjust);
  } else if (context.settings.hispeedAutoAdjust) {
    playfieldHispeedState->resetHispeed(bpm);
  }
  playfieldLaneCoverResetPending = false;
  refreshRuntimePresentationConfiguration();
  floatingLaneCoverSettingsDirty = true;
  appendReplayLaneCoverEvent(playfieldLaneCoverPercent, chartTimeMicros,
      context.settings.hispeedAutoAdjust,
      target == lane_cover::Target::Sudden ? ReplayLaneCoverChangeKind::Value :
      target == lane_cover::Target::Lift ? ReplayLaneCoverChangeKind::Lift :
                                           ReplayLaneCoverChangeKind::Hidden);
}

void GamePlayScene::restartCurrentPattern() {
  if (context.requestImprovedFramePacing) context.requestImprovedFramePacing();
  if (options.practiceSession != nullptr) {
    options.practiceSession->abandonAttempt();
  }
  if (pauseLayout != nullptr) {
    pauseLayout->setVisible(false);
  }
  if (pauseButton != nullptr) {
    pauseButton->setVisible(true);
  }
  if (practiceRestartButton != nullptr) {
    practiceRestartButton->setVisible(true);
  }
  resetCoursePauseHold();
  context.jukebox.stop();
  defer(
      [this]() {
        if (practiceMenuActive) {
          startPracticeAttemptFromMenu();
        } else {
          reset();
        }
        return true;
      },
      0, true);
}

static void resetCourseForRestart(CoursePlaySession *session) {
  session->currentIndex = 0;
  session->completedResults.clear();
  if (!session->courseReplayPlayback) {
    session->replayStages.clear();
    session->stageProvenance.clear();
  }
  session->carriedGauge.reset();
  session->carriedCombo = 0;
  session->maxCombo = 0;
  session->courseScoreSaved = false;
  if (!session->courseReplayPlayback) {
    session->resetModernCourseAttempt();
  }
  session->playOption.reset();
  session->playOptionSeed.reset();
  session->playOption2.reset();
  session->playOption2Seed.reset();
}

bool GamePlayScene::restartCourseFromBeginning() {
  auto session = options.courseSession;
  if (session == nullptr || session->entries.empty()) {
    return false;
  }
  if (context.requestImprovedFramePacing) context.requestImprovedFramePacing();

  if (pauseLayout != nullptr) {
    pauseLayout->setVisible(false);
  }
  if (pauseButton != nullptr) {
    pauseButton->setVisible(true);
  }
  resetCoursePauseHold();

  context.jukebox.stop();
  defer(
      [this, session]() {
        const auto previous = session->currentIndex;
        session->currentIndex = 0;
        if (session->courseReplayPlayback) {
          resetCourseForRestart(session.get());
          if (!startCourseReplayChartAtCurrentIndex()) {
            if (context.sceneManager->hasBackgroundScene(options.returnScene)) {
              context.sceneManager->changeScene(options.returnScene, false);
            } else {
              context.sceneManager->changeScene("MainMenu");
            }
          }
        } else if (!startCourseChartAtCurrentIndex(true)) {
          session->currentIndex = previous;
          showPlaybackInitializationFailure(
              i18n::tr("gameplay.retry_audio_failed.message"), true);
          return true;
        }
        return false;
      },
      0, true);
  return true;
}

void GamePlayScene::retryWithNewPattern() {
  if (isReplayPlayback()) {
    restartCurrentPattern();
    return;
  }
  if (context.requestImprovedFramePacing) context.requestImprovedFramePacing();

  pauseLayout->setVisible(false);
  if (pauseButton != nullptr) {
    pauseButton->setVisible(true);
  }
  resetCoursePauseHold();
  context.jukebox.stop();

  defer(
      [this]() {
        std::atomic_bool parseCancelled = false;
        std::unique_ptr<bms_parser::Chart> retryChart;
        StartOptions retryOptions;
        if (!prepareRetryChart(chart->Meta, options, retryChart, retryOptions,
                               parseCancelled, play_options::retryChartLookup(
                                                   context.chartRepository))) {
          SDL_Log("Failed to prepare retry chart for: %s",
                  chart->Meta.Title.c_str());
          showPlaybackInitializationFailure(
              i18n::tr("gameplay.retry_source_unavailable.message"), true);
          return true;
        }

        const auto media = context.jukebox.reloadChartResources(
            *retryChart, true, parseCancelled);
        if (!media.success || parseCancelled) {
          showPlaybackInitializationFailure(
              i18n::tr("gameplay.retry_audio_failed.message"), true);
          return true;
        }

        context.sceneManager->changeScene(
            std::make_unique<GamePlayScene>(context, std::move(retryChart),
                                            retryOptions),
            false);
        return false;
      },
      0, true);
}

bool GamePlayScene::isReplayPlayback() const {
  return options.replayData != nullptr;
}

std::optional<NoteTimeRange> GamePlayScene::practiceNoteRange() const {
  return practiceAllowedNoteRange(options);
}

bool GamePlayScene::practiceInputAllowed(long long chartTimeMicros) const {
  const auto range = practiceNoteRange();
  return !range.has_value() || chartTimeMicros < range->endMicros;
}

bool GamePlayScene::practiceReplayEventAllowed(const ReplayEvent &event) const {
  const auto range = practiceNoteRange();
  if (!range.has_value()) {
    return true;
  }
  return replayEventAllowedForPlayback(
      event,
      gameplay::GameplayTimeRange{.startMicros = range->startMicros,
                                  .endMicros = range->endMicros},
      gameplay::GameplayTimeRange{
          .startMicros = getGameplayTimeMicros(
              preparationPlan.laneIndicator.startTimeMicros),
          .endMicros = getGameplayTimeMicros(
              preparationPlan.laneIndicator.endTimeMicros),
      });
}

bool GamePlayScene::preparationIndicatorActive(
    long long rawSongTimeMicros) const {
  return preparationPlan.indicatorVisibleAt(rawSongTimeMicros);
}

bool GamePlayScene::practiceCountInActive(long long rawSongTimeMicros) const {
  return options.practiceSession != nullptr && preparationPlan.metronome.enabled &&
         rawSongTimeMicros >= preparationPlan.metronome.startTimeMicros &&
         rawSongTimeMicros < getStartPositionMicros();
}

bool GamePlayScene::isCoursePlayback() const {
  return options.courseSession != nullptr &&
         options.courseSession->validCurrentIndex();
}

bool GamePlayScene::courseNoSpeed() const {
  return isCoursePlayback() && options.courseConstraints.noSpeed;
}

int GamePlayScene::effectiveVisibleTimeDurationMilliseconds() const {
  return context.settings.visibleTimeDurationMilliseconds;
}

float GamePlayScene::effectiveNoteStartPositionPercent() const {
  return courseNoSpeed() ? AppSettings::kDefaultNoteStartPositionPercent
                         : context.settings.presentation().noteStartPositionPercent;
}

bool GamePlayScene::shouldRecordReplay() const {
  return resultCapturePolicy().recordReplay;
}

bool GamePlayScene::shouldPersistRecordedReplay() const {
  return resultCapturePolicy().persistReplay;
}

bool GamePlayScene::usesModernCourseContinuation() const {
  if (!isCoursePlayback() || options.courseSession == nullptr ||
      options.courseSession->courseReplayPlayback) {
    return false;
  }
  const auto policy = resultCapturePolicy();
  return gameplay_startup::completedAttemptPersistenceRoute(
             policy.persistScore && policy.persistReplay, true) ==
         gameplay_startup::CompletedAttemptPersistenceRoute::ModernCourseFile;
}

practice::ResultCapturePolicy GamePlayScene::resultCapturePolicy() const {
  return practice::resultCapturePolicy({
      .autoPlay = options.autoPlay,
      .practice = options.practiceMode || options.practiceSession != nullptr,
      .replayPlayback = isReplayPlayback(),
      .coursePlayback = isCoursePlayback(),
  });
}

void GamePlayScene::configurePacemakerTarget() {
  stopBestReplayLoad();
  activePacemakerTarget = {};
  activeBestScoreTarget = {};
  activePacemakerBest.reset();
  activeReplayPacemakerPreviousBest.reset();

  const std::string selected =
      pacemaker::normalizeTargetId(options.pacemakerTarget);
  if (chart == nullptr || options.autoPlay || options.practiceMode ||
      isCoursePlayback()) {
    return;
  }

  if (isReplayPlayback()) {
    if (options.replayData == nullptr || options.replayData->autoPlay) {
      return;
    }

    const auto previousBest =
        result_presentation::previousBestForReplayChart(
            context.scoreRepository, chart->Meta, *options.replayData);
    activeReplayPacemakerPreviousBest = previousBest;
    if (previousBest.has_value()) {
      activePacemakerBest =
          result_presentation::scoreBestSnapshotFromPreviousBest(*previousBest);
    }
  } else {
    activePacemakerBest = context.scoreRepository.LoadBestScore(chart->Meta);
  }

  if (activePacemakerBest.has_value()) {
    activeBestScoreTarget =
        pacemaker::targetFromBestSnapshot(*chart, *activePacemakerBest);
    if (activePacemakerBest->attemptId.has_value()) {
      startBestReplayLoad(*activePacemakerBest->attemptId,
                          chart->Meta.BmsPath);
    }
  }

  if (options.gbattleRecordData != nullptr) {
    activePacemakerTarget =
        gbattle::targetFromRecord(*chart, *options.gbattleRecordData);
    return;
  }

  if (selected == pacemaker::kTargetOff) {
    return;
  }

  // Beatoraja's BMSPlayer passes a decoded ghost for the personal best, but
  // explicitly passes null for the selected target ghost.  Its target score
  // therefore stays proportional to passed notes, including when BEST is the
  // selected pacemaker; do not substitute our persisted-best replay here.
  std::optional<chart_goals::Target> goalTarget;
  if (selected == pacemaker::kTargetGoal) {
    std::string error;
    goalTarget = chart_goals::loadPacemakerTarget(context.scoreRepository, chart->Meta,
        options.longNoteMode, context.settings.selectedPacemakerGoalId, error);
    if (!error.empty()) SDL_Log("Cannot load GOAL pacemaker: %s", error.c_str());
  }
  activePacemakerTarget = pacemaker::targetFromSelection(
      *chart, selected, activePacemakerBest, nullptr, goalTarget ? &*goalTarget : nullptr);
}

void GamePlayScene::configureQuickRetry() {
  quickRetryTargets = {};
  quickRetryHellChargeTicks.clear();
  quickRetryRemainingHellChargeTicks = 0;
  realtimeQuickRetryProjection = {};
  quickRetryNewPattern = context.settings.quickRetryNewPattern;
  if (!context.settings.quickRetryEnabled || chart == nullptr || state == nullptr ||
      options.autoPlay || isReplayPlayback() || isCoursePlayback() ||
      options.practiceMode || options.practiceSession != nullptr || options.startPosition != 0)
    return;

  quickRetryTargets.allConditionsFail = context.settings.quickRetryAllConditionsFail;
  quickRetryTargets.requireGaugeClear = context.settings.quickRetryGauge;
  if (context.settings.quickRetryGoals) {
    std::string error;
    const auto goals = context.scoreRepository.LoadChartGoalsForChart(chart->Meta, error);
    if (!goals) {
      SDL_Log("Cannot load Quick Retry goals: %s", error.c_str());
    }
    if (goals) {
      const int mode = scoreLongNoteModeForClearLamp(chart->Meta, options.longNoteMode);
      const auto compiled = quick_retry::compileGoalTargets(*goals, mode, chart->Meta.TotalNotes);
      quickRetryTargets.score = compiled.targets.score;
      quickRetryTargets.lamp = compiled.targets.lamp;
    }
  }
  // GOAL is governed by the Goals toggle and its alternative unfinished conditions,
  // rather than duplicating only the displayed goal as an independent score target.
  if (context.settings.quickRetryPacemaker && activePacemakerTarget.enabled &&
      pacemaker::normalizeTargetId(options.pacemakerTarget) != pacemaker::kTargetGoal)
    quickRetryTargets.pacemakerScore = activePacemakerTarget.finalScore;
  if (quickRetryTargets.empty()) return;
  if (quickRetryTargets.requireGaugeClear || quickRetryTargets.lamp >= 0) {
    for (auto *measure : chart->Measures) {
      if (measure == nullptr) continue;
      for (auto *timeline : measure->TimeLines) {
        if (timeline == nullptr) continue;
        for (auto *note : timeline->Notes) {
          if (note == nullptr || !note->IsLongNote()) continue;
          auto *head = static_cast<bms_parser::LongNote *>(note);
          if (!head->IsTail() && head->Tail && head->Timeline && head->Tail->Timeline &&
              effectiveLongNoteIsHellCharge(head, chart, options.longNoteMode)) {
            const auto ticks = quick_retry::remainingHellChargeTicks(
                head->Timeline->Timing, head->Tail->Timeline->Timing,
                std::numeric_limits<std::int64_t>::min(), 0,
                quick_retry::hellChargeEarlyAllowance(rulesetPolicyBuild.policy->judge.rules(),
                    gameplay::judgeRoleFor(head, chart->Meta, options.longNoteMode)));
            quickRetryHellChargeTicks.emplace(head, ticks);
            quickRetryRemainingHellChargeTicks += ticks;
          }
        }
      }
    }
  }
  quickRetryTargets = quick_retry::armReachableTargets(
      *state, chart->Meta.TotalNotes, quickRetryTargets, currentQuickRetryProjection());
  if (!quickRetryTargets.empty()) prepareQuickRetryFeedback();
}

quick_retry::Projection GamePlayScene::currentQuickRetryProjection() const {
  // The worker publishes projection and score atomically. Never combine an
  // older gauge with a newer presentation clock at an HCN tail boundary. Keep
  // the final projection after worker shutdown, until configureQuickRetry resets
  // the attempt: the fallback controller never consumed those worker judgements.
  if (realtimeQuickRetryProjection) return *realtimeQuickRetryProjection;
  auto result = laneInputController != nullptr ? laneInputController->quickRetryProjection()
                                               : quick_retry::Projection{};
  result.hellChargeTicks = quickRetryRemainingHellChargeTicks;
  return result;
}

void GamePlayScene::updateQuickRetryHellCharge(const bms_parser::LongNote *head, long long timeMicros) {
  const auto found = quickRetryHellChargeTicks.find(head);
  if (found == quickRetryHellChargeTicks.end()) return;
  const auto end = head->Tail->Timeline->Timing;
  const bool dead = head->Tail->IsDead && !(head->Tail->IsPlayed && head->Tail->PlayedTime < end);
  const auto balance = hellChargeGaugeBalanceMicros.find(const_cast<bms_parser::LongNote *>(head));
  const auto ticks = dead ? 0 : quick_retry::remainingHellChargeTicks(
      head->Timeline->Timing, end, timeMicros,
      balance == hellChargeGaugeBalanceMicros.end() ? 0 : balance->second,
      quick_retry::hellChargeEarlyAllowance(rulesetPolicyBuild.policy->judge.rules(),
          gameplay::judgeRoleFor(head, chart->Meta, options.longNoteMode)));
  quickRetryRemainingHellChargeTicks += ticks - found->second;
  found->second = ticks;
}

bool GamePlayScene::retryIfTargetsUnreachable() {
  if (quickRetryPending) return true;
  if (quickRetryTargets.empty() || state == nullptr || state->isEnding ||
      !state->isPlaying || advancingGameplayInBackground || context.jukebox.isPaused())
    return false;
  const auto projection = currentQuickRetryProjection();
  if (!quick_retry::shouldRetry(*state, chart->Meta.TotalNotes, quickRetryTargets, projection))
    return false;
  context.quickRetryFeedback.reason = quick_retry::failureReason(
      *state, chart->Meta.TotalNotes, quickRetryTargets, projection, activePacemakerTarget.label);
  quickRetryPending = true;
  state->isEnding = true;
  stopRealtimeGameplayAuthority(false);
  playQuickRetryFeedback();
  if (quickRetryNewPattern) retryWithNewPattern();
  else restartCurrentPattern();
  return true;
}

void GamePlayScene::prepareQuickRetryFeedback() {
  if (!quickRetryReasonText) {
    quickRetryReasonText = std::make_unique<TextView>(
        app_theme::boldFont, 34, TextView::FontWeight::Bold);
    quickRetryReasonText->setDeferredTextureMaterialization(true);
    quickRetryReasonText->setGlyphAtlasEnabled(true);
    quickRetryReasonText->setMinimumFontSize(16);
    quickRetryReasonText->setAlign(TextView::CENTER);
    quickRetryReasonText->setVAlign(TextView::MIDDLE);
    quickRetryReasonText->setColor({255, 239, 205, 255});
  }
  auto &feedback = context.quickRetryFeedback;
  if (feedback.loadAttempted) return;
  feedback.loadAttempted = true;
  std::atomic_bool cancelled{false};
  feedback.sound = context.systemAudio().loadSkinSound(
      fspath_to_path_t(std::filesystem::path("assets/quick-retry.wav")),
      cancelled, 256 * 1024, std::numeric_limits<std::size_t>::max()).handle;
}

void GamePlayScene::playQuickRetryFeedback() {
  auto &feedback = context.quickRetryFeedback;
  feedback.startedMicros = nowMicros();
  if (feedback.sound) {
    auto &audio = context.systemAudio();
    audio.stopSkinSound(*feedback.sound);
    audio.playSkinSound(*feedback.sound, 1.0F, false, audio::Bus::GameplaySfx);
  }
}

void GamePlayScene::renderQuickRetryFeedback(RenderContext &renderContext) {
  auto &started = context.quickRetryFeedback.startedMicros;
  if (!started) return;
  constexpr float durationMicros = 450'000.0F;
  const float progress = std::clamp(float(nowMicros() - *started) / durationMicros, 0.0F, 1.0F);
  if (progress >= 1.0F) {
    started.reset();
    return;
  }
  // A reshuffled #RANDOM branch can disarm every target. Its carried feedback
  // still needs a label even when configureQuickRetry did not prepare one.
  if (!quickRetryReasonText) prepareQuickRetryFeedback();
  const float fade = (1.0F - progress) * (1.0F - progress);
  const auto color = app_theme::withAlpha(app_theme::amber(),
      static_cast<std::uint8_t>(190.0F * fade)).toABGR();
  const auto clear = app_theme::withAlpha(app_theme::amber(), 0).toABGR();
  const float width = rendering::window_width;
  const float height = rendering::window_height;
  const float edge = std::min(28.0F + 30.0F * progress, std::min(width, height) * 0.5F);
  renderContext.flushUiBatch();
  auto &batch = quickRetryFeedbackBatch;
  batch.setSubmitView(rendering::ui_view);
  batch.begin();
  // Four mitered strips share the outer and inner corners. Their gradients
  // meet continuously, without gaps or brighter overlapping corner patches.
  const auto strip = [&](float ax, float ay, float bx, float by,
                         float cx, float cy, float dx, float dy) {
    batch.addTriangleColors(ax, ay, bx, by, cx, cy, color, color, clear);
    batch.addTriangleColors(ax, ay, cx, cy, dx, dy, color, clear, clear);
  };
  strip(0, 0, width, 0, width - edge, edge, edge, edge);
  strip(width, 0, width, height, width - edge, height - edge, width - edge, edge);
  strip(width, height, 0, height, edge, height - edge, width - edge, height - edge);
  strip(0, height, 0, 0, edge, edge, edge, height - edge);
  // A crisp inner rim makes the broad glow visible over bright BGA/skins.
  const auto rim = Color(255, 239, 205,
      static_cast<std::uint8_t>(145.0F * fade)).toABGR();
  constexpr float rimWidth = 3.0F;
  batch.addRect(0, 0, width, rimWidth, rim);
  batch.addRect(0, height - rimWidth, width, rimWidth, rim);
  batch.addRect(0, rimWidth, rimWidth, height - 2 * rimWidth, rim);
  batch.addRect(width - rimWidth, rimWidth, rimWidth, height - 2 * rimWidth, rim);
  batch.end();
  if (quickRetryReasonText && !context.quickRetryFeedback.reason.empty()) {
    quickRetryReasonText->setText(context.quickRetryFeedback.reason);
    quickRetryReasonText->setSize(static_cast<int>(std::max(1.0F, width - 64.0F)), 64);
    quickRetryReasonText->setPosition(32, static_cast<int>((height - 64.0F) * 0.5F));
    RenderContext::OpacityScope opacity(renderContext, fade);
    quickRetryReasonText->render(renderContext);
  }
}

void GamePlayScene::configureSkinIrTarget() {
  if (state != nullptr && state->isEnding) return;
  if (skinIrRankingGeneration != 0 && context.irRankingService) {
    context.irRankingService->close(skinIrRankingGeneration);
  }
  skinIrRankingGeneration = 0;
  skinIrRankingRevision = 0;
  skinIrRankingRequest.reset();
  activeSkinIrTarget.reset();
  skinIrTargetSelection = context.settings.skinTargetId;
  skinIrPreviousUserRank.reset();
  skinIrAccountRevision =
      context.irAccountEvidenceRevision.load(std::memory_order_acquire);
  skinIrRankingEvidenceRevision =
      context.irRankingEvidenceRevision.load(std::memory_order_acquire);
  if (chart == nullptr || options.practiceMode || options.practiceSession ||
      isCoursePlayback()) {
    return;
  }
  if (isGameplaySkinIrTarget(skinIrTargetSelection)) {
    activeSkinIrTarget = PlayfieldIrTargetState{
        .targetId = skinIrTargetSelection};
    const auto best = context.scoreRepository.LoadBestScore(chart->Meta);
    skinIrLocalBestScore = best ? best->score : 0;
  }
  if (!context.irRankingService || context.irAccountNameSnapshot().empty()) {
    return;
  }
  const auto providerId = ir::firstEnabledRankingProvider(
      context.settings.irProviders, context.irDrivers);
  if (!providerId) return;
  const auto &provider = context.settings.irProviders.at(*providerId);
  const auto query = ir::makeIrChartQuery(chart->Meta);
  if (!query.value) return;
  skinIrRankingRequest = ir::IrRankingRequest{
      .profileId = context.profileManager.activeProfile().id,
      .providerId = *providerId,
      .serverOrigin = provider.serverOrigin,
      .chart = *query.value};
  if (const auto key = ir::makeIrRankingCacheKey(*skinIrRankingRequest);
      key.value) {
    skinIrRankingRequest->serverOrigin = key.value->serverOrigin;
  } else {
    skinIrRankingRequest.reset();
    return;
  }
  // open() reuses the selector's completed cache and queues missing data on
  // the ranking worker. Neither skin evaluation nor audio performs HTTP.
  skinIrRankingGeneration = context.irRankingService->open(*skinIrRankingRequest);
  updateSkinIrTarget();
}

void GamePlayScene::updateSkinIrTarget() {
  // Finalization can submit this attempt before the result scene is built.
  // Freeze the pre-upload authority once ending starts; a late response may
  // already include the newly submitted score.
  if (state != nullptr && state->isEnding) return;
  if (guidedAccessReminderBackground) return;
  if (skinIrAccountRevision !=
          context.irAccountEvidenceRevision.load(std::memory_order_acquire) ||
      skinIrRankingEvidenceRevision !=
          context.irRankingEvidenceRevision.load(std::memory_order_acquire)) {
    configureSkinIrTarget();
    return;
  }
  if (!context.irRankingService || !skinIrRankingRequest ||
      skinIrRankingGeneration == 0) return;
  const auto provider = context.settings.irProviders.find(
      skinIrRankingRequest->providerId);
  if (skinIrRankingRequest->profileId != context.profileManager.activeProfile().id ||
      provider == context.settings.irProviders.end() || !provider->second.enabled ||
      ir::normalizeServerOrigin(provider->second.serverOrigin) !=
          std::optional<std::string>{skinIrRankingRequest->serverOrigin} ||
      skinIrTargetSelection != context.settings.skinTargetId) {
    configureSkinIrTarget();
    return;
  }
  auto snapshot = context.irRankingService->snapshot();
  if (snapshot.generation != skinIrRankingGeneration) return;
  if (!gameplaySkinRankingMatches(snapshot, *skinIrRankingRequest)) {
    if (activeSkinIrTarget) {
      activeSkinIrTarget = PlayfieldIrTargetState{
          .targetId = skinIrTargetSelection};
    }
    skinIrPreviousUserRank.reset();
    return;
  }
  if (snapshot.state == ir::IrRankingSnapshotState::Cancelled) {
    // An older attempt can invalidate this chart while it is being played.
    // Closed/authentication failures wait for lifecycle/account changes;
    // retrying those on every frame would loop while the service is paused.
    configureSkinIrTarget();
    return;
  }
  // Ordinary targets only need the observed pre-submission rank. IR targets
  // still require the complete population to resolve their target score.
  if (snapshot.state == ir::IrRankingSnapshotState::Succeeded &&
      snapshot.ranking && snapshot.ranking->nextPageToken &&
      (activeSkinIrTarget || !gameplaySkinIrCurrentUserRank(snapshot)) &&
      !snapshot.loadingNextPage && !snapshot.paginationBlocked) {
    if (context.irRankingService->loadNextPage(skinIrRankingGeneration)) {
      snapshot = context.irRankingService->snapshot();
    }
  }
  // A page can complete before the re-read, or queueing can temporarily fail
  // while an older worker retires. Check continuation before revision dedup
  // so neither case strands a ready page with an unrequested next token.
  if (snapshot.revision == skinIrRankingRevision) return;
  skinIrRankingRevision = snapshot.revision;
  if (activeSkinIrTarget) {
    activeSkinIrTarget = projectGameplaySkinIrTarget(
        skinIrTargetSelection, snapshot, skinIrLocalBestScore);
  }
  skinIrPreviousUserRank = gameplaySkinIrCurrentUserRank(snapshot);
}

void GamePlayScene::startBestReplayLoad(
    std::string attemptId, std::filesystem::path chartPath) {
  replay::startBestReplayLoad(
      bestReplayLoadTask,
      [&repository = context.replayRepository] {
        return replay::makeRuntimeBestReplayResolver(repository);
      },
      std::move(attemptId), std::move(chartPath),
      [this](const ReplayData &loaded) { applyLoadedBestReplay(loaded); });
}

void GamePlayScene::applyPendingBestReplay() {
  if (auto completion = bestReplayLoadTask.takeCompletion()) {
    completion();
  }
}

void GamePlayScene::applyLoadedBestReplay(const ReplayData &loaded) {
  if (chart == nullptr) {
    return;
  }

  if (activePacemakerBest.has_value()) {
    // The saved best maps to ScoreDataProperty.bestGhost.  This is the only
    // ghost BMSPlayer supplies to ScoreDataProperty during gameplay.
    activeBestScoreTarget =
        pacemaker::targetFromBestSnapshot(*chart, *activePacemakerBest, &loaded);
    ui::invalidate();
  }
}

void GamePlayScene::stopBestReplayLoad() {
  bestReplayLoadTask.cancelAndWait();
}

void GamePlayScene::updatePacemakerStatus() {
  // Pacemaker authority is captured atomically in PlayfieldAuthorityUpdate.
}

bool GamePlayScene::startCourseReplayChartAtCurrentIndex() {
  auto session = options.courseSession;
  if (session == nullptr ||
      !session->hasCourseReplayStage(session->currentIndex)) {
    return false;
  }

  auto stageReplay = session->currentCourseReplayStageReplay();
  if (stageReplay == nullptr) {
    return false;
  }
  session->applyReplayStagePlayOptions(*stageReplay);

  std::atomic_bool parseCancelled = false;
  auto replayChart = session->takePreparedCourseChart(session->currentIndex);
  if (replayChart == nullptr) {
    replayChart = play_options::prepareReplayChart(
        stageReplay->chartMeta.BmsPath, *stageReplay, parseCancelled);
  }
  if (replayChart == nullptr || parseCancelled) {
    return false;
  }

  context.jukebox.stop();
  context.jukebox.loadChart(*replayChart, true, parseCancelled);
  if (parseCancelled) {
    return false;
  }

  StartOptions nextOptions =
      makeCourseReplayStageStartOptions(session, stageReplay);
  nextOptions.returnScene = options.returnScene;
  nextOptions.guidedAccessReminderSkipped = options.guidedAccessReminderSkipped;
  nextOptions.pacemakerTarget = options.pacemakerTarget;
  nextOptions.tableName = options.tableName;
  nextOptions.tableLevel = options.tableLevel;

  context.sceneManager->changeScene(
      std::make_unique<GamePlayScene>(context, std::move(replayChart),
                                      std::move(nextOptions)),
      false);
  return true;
}

bool GamePlayScene::startCourseChartAtCurrentIndex(bool restarting) {
  auto session = options.courseSession;
  if (session == nullptr || !session->validCurrentIndex()) {
    return false;
  }

  const bms_parser::ChartMeta *nextMeta = session->currentMeta();
  if (nextMeta == nullptr || nextMeta->BmsPath.empty()) {
    return false;
  }

  if (session->directoryAutoplay && session->currentIndex > 0 &&
      resumeDirectoryDecide(context, options.returnScene, session,
                            options.guidedAccessReminderSkipped)) {
    return true;
  }

  std::atomic_bool parseCancelled = false;
  const ReplayData *retrySetup =
      session->courseRetrySameStageSetup(session->currentIndex);
  std::unique_ptr<bms_parser::Chart> nextChart =
      session->takePreparedCourseChart(session->currentIndex);
  const bool prepared = nextChart != nullptr;
  if (nextChart == nullptr) {
    try {
      nextChart = retrySetup != nullptr
                      ? play_options::prepareReplayChart(
                            nextMeta->BmsPath, *retrySetup, parseCancelled)
                      : play_options::parseChart(nextMeta->BmsPath,
                                                 parseCancelled, "course");
    } catch (const std::exception &e) {
      SDL_Log("Course parse failed %s: %s",
              fspath_to_utf8(nextMeta->BmsPath).c_str(), e.what());
      archive_file::appendDebugLogLine(
          "Course parse exception: " + fspath_to_utf8(nextMeta->BmsPath) +
          ": " + e.what());
      return false;
    }
  }
  if (nextChart == nullptr || parseCancelled ||
      (!retrySetup && !play_options::matchesSelectedChart(nextMeta->SHA256, *nextChart))) {
    return false;
  }
  // Keep the prepared chart and stage options intact until audio is ready.
  context.jukebox.stop();
  const auto media = context.jukebox.loadChart(*nextChart, true, parseCancelled);
  if (!media.success || parseCancelled) {
    if (prepared)
      session->preparedCourseCharts[session->currentIndex] = std::move(nextChart);
    return false;
  }
  if (restarting) resetCourseForRestart(session.get());
  play_options::PlayOptionReplayInfo playInfo;
  if (retrySetup != nullptr) {
    session->applyReplayStagePlayOptions(*retrySetup);
    playInfo = {.option = retrySetup->playOption,
                .seed = retrySetup->playOptionSeed,
                .option2 = retrySetup->playOption2,
                .seed2 = retrySetup->playOption2Seed};
  } else {
    applyCourseConstraintsToChart(*nextChart, session->constraints);
    playInfo = play_options::applySelectedPlayOptions(
        *nextChart, session->requestedPlayOption,
        session->requestedPlayOption2, session->doublePlayFlip);
    applyEffectiveLongNoteModeToChart(*nextChart, options.longNoteMode);
    session->playOption = playInfo.option;
    session->playOptionSeed = playInfo.seed;
    session->playOption2 = playInfo.option2;
    session->playOption2Seed = playInfo.seed2;
  }

  StartOptions nextOptions =
      retrySetup != nullptr
          ? makeCourseRetrySameStageStartOptions(session, *retrySetup)
          : StartOptions{};
  if (retrySetup == nullptr) {
    nextOptions.startPosition = 0;
    nextOptions.autoKeySound = session->autoKeySound;
    nextOptions.autoPlay = session->autoPlay;
    nextOptions.gaugeType = session->gaugeType;
    nextOptions.gaugeProfile = session->gaugeProfile;
    nextOptions.gaugeAutoShift = session->gaugeAutoShift;
    nextOptions.gaugeAutoShiftLowerBound =
        session->gaugeAutoShiftLowerBound;
    nextOptions.playOption = playInfo.option;
    nextOptions.playOptionSeed = playInfo.seed;
    nextOptions.playOption2 = playInfo.option2;
    nextOptions.playOption2Seed = playInfo.seed2;
    nextOptions.doublePlayFlip = nextChart->Meta.IsDP && session->doublePlayFlip;
    nextOptions.longNoteMode = options.longNoteMode;
    nextOptions.assistOption = session->assistOption;
    nextOptions.playback = course_rules::kRequiredPlaybackRate;
    nextOptions.clubMode = options.clubMode;
    nextOptions.courseSession = session;
    nextOptions.courseConstraints = session->constraints;
    nextOptions.ruleset = session->ruleset;
    nextOptions.requiredRulesetDescriptor = session->rulesetDescriptor;
    nextOptions.ownsChart = true;
  }
  nextOptions.returnScene = options.returnScene;
  nextOptions.guidedAccessReminderSkipped = options.guidedAccessReminderSkipped;

  context.sceneManager->changeScene(
      std::make_unique<GamePlayScene>(context, std::move(nextChart),
                                      std::move(nextOptions)),
      false);
  return true;
}

bool GamePlayScene::startNextCourseChart() {
  auto session = options.courseSession;
  if (session == nullptr || !session->hasNextChart()) {
    return false;
  }

  session->currentIndex++;
  if (startCourseChartAtCurrentIndex()) return true;
  --session->currentIndex;
  return false;
}

void GamePlayScene::beginReplayRecording() {
  resultPersistenceOptions = {};
  resultPersistenceAttemptId.clear();
  resultPersistenceAttemptCreationTried = false;
  modernReplayInputRecorder.reset();
  completedModernReplayInput.reset();
  completedJudgementTimeline.reset();
  modernReplayCaptureDiagnostic.clear();
  practiceGhostPublished = false;
  recordedAttemptCompleted = false;
  lastRecordedTouchSamples.clear();
  const auto capturePolicy = resultCapturePolicy();
  if (gameplay_startup::completedAttemptPersistenceRoute(
          capturePolicy.persistScore && capturePolicy.persistReplay,
          isCoursePlayback()) !=
      gameplay_startup::CompletedAttemptPersistenceRoute::None) {
    modernReplayInputRecorder = std::make_unique<replay::ReplayInputRecorder>();
  }
  analyticsReplay = {};
  if (capturePolicy.captureAnalytics) {
    analyticsReplay.autoPlay = options.autoPlay;
    analyticsReplay.chartMeta = chart->Meta;
    analyticsReplay.provenance = attemptProvenance;
    analyticsReplay.events.reserve(
        static_cast<size_t>(std::max(0, chart->Meta.TotalNotes)) * 2);
  }
  if (!capturePolicy.recordReplay) {
    recordedReplay = {};
    return;
  }

  recordedReplay = {};
  recordedReplay.chartMeta = chart->Meta;
  recordedReplay.randomSeed = chart->Meta.RandomSeed;
  recordedReplay.randomPrng = chart->Meta.RandomPrng;
  recordedReplay.randomValues = chart->Meta.RandomValues;
  recordedReplay.playOption = options.playOption;
  recordedReplay.playOptionSeed = options.playOptionSeed;
  recordedReplay.playOption2 = options.playOption2;
  recordedReplay.playOption2Seed = options.playOption2Seed;
  recordedReplay.assistOption = assist_options::normalize(options.assistOption);
  recordedReplay.provenance = attemptProvenance;
  recordedReplay.initialGaugeType = options.gaugeType;
  recordedReplay.gaugeAutoShift = options.gaugeAutoShift;
  recordedReplay.gaugeAutoShiftLowerBound = options.gaugeAutoShiftLowerBound;
  recordedReplay.finalScore = 0;
  recordedReplay.finalGauge = state != nullptr ? state->currentGauge : 0.0f;
  recordedReplay.clearType = kClearTypeFailedRank;
  recordedReplay.events.reserve(
      static_cast<size_t>(std::max(0, chart->Meta.TotalNotes)) * 2);
  recordedReplay.touchSamples.reserve(1024);
  recordedReplay.laneCoverEvents.reserve(128);
  recordedReplay.initialCoverState = laneCoverState();
  appendReplayLaneCoverEvent(
      playfieldLaneCoverPercent,
      getGameplayTimeMicros(preparationPlan.playbackStartTimeMicros), false,
      ReplayLaneCoverChangeKind::Value);
}

void GamePlayScene::captureModernReplayInput(
    int physicalLane, replay::LogicalControl control, bool hasReplayControl,
    bool pressed, bool replayOnly, std::int64_t timestampMicros) {
  if (realtimeGameplayAuthorityActive()) {
    (void)realtimeGameplaySession->emitLegacyApplied(
        physicalLane, control, hasReplayControl, pressed, replayOnly, timestampMicros);
    return;
  }
  if (modernReplayInputRecorder == nullptr || !hasReplayControl) {
    return;
  }
  const auto rawSongTime = timestampMicros != 0
      ? context.jukebox.audioRuntime().songTimeMicrosAtSteadyMicros(
            timestampMicros).value_or(context.jukebox.getTimeMicros())
      : context.jukebox.getTimeMicros();
  std::string diagnostic;
  if (!modernReplayInputRecorder->recordSongTime(
          getGameplayTimeMicros(rawSongTime), control,
          pressed, diagnostic, replayOnly)) {
    modernReplayCaptureDiagnostic = diagnostic.empty()
                                        ? "Raw replay input capture failed."
                           : std::move(diagnostic);
  }
}

void GamePlayScene::finishReplayRecording() {
  if (!shouldRecordReplay() || state == nullptr) {
    return;
  }

  recordedReplay.finalScore = state->getScore();
  recordedReplay.resultPassedNotes = state->stagePassedNotes;
  recordedReplay.maxCombo = state->maxCombo;
  recordedReplay.finalGauge = state->currentGauge;
  recordedReplay.clearType = state->getClearTypeRank();
  const int totalNotes =
      chart != nullptr ? std::max(0, chart->Meta.TotalNotes) : 0;
  recordedReplay.clearType = state->completedClearTypeRank(totalNotes, options.playback);
}

GamePlayScene::CompletedModernReplayCapture
GamePlayScene::completeModernReplayCapture() {
  CompletedModernReplayCapture capture;
  const std::int64_t completionSongTimeMicros =
      recordedReplay.abortedAtSongTimeMicros.has_value()
          ? *recordedReplay.abortedAtSongTimeMicros
          : std::max<std::int64_t>(
                0, getGameplayTimeMicros(context.jukebox.getTimeMicros()));
  capture.touchSamples.reserve(recordedReplay.touchSamples.size());
  for (const auto &sample : recordedReplay.touchSamples) {
    capture.touchSamples.push_back({.action = modernTouchAction(sample.action),
                                    .fingerId = sample.fingerId,
                                    .songTimeMicros = sample.songTimeMicros,
                                    .x = sample.x,
                                    .y = sample.y});
  }
  capture.laneCoverEvents.reserve(recordedReplay.laneCoverEvents.size());
  for (const auto &event : recordedReplay.laneCoverEvents) {
    capture.laneCoverEvents.push_back({
        .songTimeMicros = event.songTimeMicros,
        .noteStartPositionPercent = event.noteStartPositionPercent,
        .laneCoverEnabled = event.laneCoverEnabled,
        .changeKind = event.changeKind,
        .resetVisibleTimeReference = event.resetVisibleTimeReference,
        .coverState = event.coverState,
    });
  }
  std::string auxiliaryDiagnostic;
  const bool auxiliaryCaptureAvailable =
      replay::normalizeLocalReplayAuxiliaryStreams(
          capture.touchSamples, capture.laneCoverEvents,
          auxiliaryDiagnostic);
  if (!auxiliaryCaptureAvailable) {
    modernReplayCaptureDiagnostic =
        auxiliaryDiagnostic.empty()
            ? "Raw replay auxiliary capture normalization failed."
            : std::move(auxiliaryDiagnostic);
  }
  capture.timeBounds = replay::replayCaptureTimeBounds(
      {.completionSongTimeMicros = completionSongTimeMicros,
       .aborted = recordedReplay.abortedAtSongTimeMicros.has_value()
                      ? std::optional(true) : std::nullopt}, {},
      capture.touchSamples, capture.laneCoverEvents);
  if (!completedModernReplayInput.has_value() &&
      modernReplayInputRecorder != nullptr) {
    std::string diagnostic;
    completedModernReplayInput =
        modernReplayInputRecorder->finish(capture.timeBounds, diagnostic);
    if (!completedModernReplayInput.has_value()) {
      modernReplayCaptureDiagnostic = diagnostic.empty()
                                          ? "Raw replay input capture failed."
                                          : std::move(diagnostic);
    }
    modernReplayInputRecorder.reset();
  }
  if (completedModernReplayInput.has_value()) {
    std::string diagnostic;
    auto normalized = replay::normalizeReplayInput(
        *completedModernReplayInput, capture.timeBounds, diagnostic);
    if (!normalized.has_value()) {
      modernReplayCaptureDiagnostic =
          diagnostic.empty() ? "Raw replay input normalization failed."
                             : std::move(diagnostic);
    }
    completedModernReplayInput = std::move(normalized);
  }
  if (!auxiliaryCaptureAvailable) {
    completedModernReplayInput.reset();
  }
  capture.acceptedInput = completedModernReplayInput;
  if (capture.acceptedInput.has_value()) {
    capture.judgementTimeline = completedJudgementTimeline;
    capture.timeBounds = replay::replayCaptureTimeBounds(
        capture.timeBounds, *capture.acceptedInput, capture.touchSamples,
        capture.laneCoverEvents);
  }
  return capture;
}

void GamePlayScene::recordModernCourseStage(
    const CompletedModernReplayCapture &capture) {
  auto session = options.courseSession;
  if (session == nullptr || session->courseReplayPlayback || chart == nullptr ||
      state == nullptr || !session->validCurrentIndex()) {
    return;
  }
  if (session->modernCourseAttemptId.empty()) {
    session->modernCourseAttemptId = uuid::generateV4();
  }

  const int longNoteMode =
      scoreLongNoteModeForClearLamp(chart->Meta, options.longNoteMode);
  std::string diagnostic;
  auto result = result_persistence::captureModernCourseStageResult(
      static_cast<int>(session->currentIndex), chart->Meta, *state,
      attemptProvenance, longNoteMode, diagnostic);
  if (!result) {
    session->modernCourseDiagnostic =
        diagnostic.empty() ? "Modern course stage result capture failed."
                           : std::move(diagnostic);
    return;
  }

  const int initialLaneCover =
      recordedReplay.laneCoverEvents.empty()
          ? static_cast<int>(std::lround(recordedReplay.initialCoverState
                    ? recordedReplay.initialCoverState->laneCoverPercent
                    : effectiveNoteStartPositionPercent()))
          : recordedReplay.laneCoverEvents.front().noteStartPositionPercent;
  const replay::LocalReplaySetupFacts setupFacts{
      .chart = {.md5 = result->score.chartMd5,
                .sha256 = result->score.chartSha256,
                .keyMode = result->keyMode},
      .longNoteMode =
          result_persistence::replaySetupLongNoteMode(result->score)
              .value_or(-1),
      .hasUndefinedLongNotes = chartContainsUndefinedLongNote(*chart),
      .initialLaneCoverPercent = initialLaneCover,
      .laneCoverEnabled = recordedReplay.laneCoverEvents.empty()
                              ? playfieldLaneCoverEnabled
                              : recordedReplay.laneCoverEvents.front()
                                    .laneCoverEnabled,
      .coverState = recordedReplay.initialCoverState,
  };
  auto setup = replay::captureLocalReplaySetup(
      setupFacts, result->score.provenance, diagnostic);
  if (setup.has_value() &&
      !replay::validateReplaySetup(*setup,
                                  replay::ReplaySetupSource::LocalCapture)
           .valid()) {
    setup.reset();
    diagnostic = "Course BRD setup validation failed.";
  }

  replay::CourseReplayStageCapture replayCapture{
      .timeBounds = capture.timeBounds};
  if (capture.acceptedInput.has_value() && setup.has_value()) {
    replayCapture.playback = replay::ReplayPlaybackData{
        .setup = *setup,
        .input = *capture.acceptedInput,
        .touchSamples = capture.touchSamples,
        .laneCoverEvents = capture.laneCoverEvents,
        .judgementTimeline = capture.judgementTimeline,
    };
    replay::finalizeLocalJudgementTimeline(*replayCapture.playback, replayCapture.timeBounds);
    if (!replay::validateReplayPlayback(
             *replayCapture.playback, replay::ReplaySetupSource::LocalCapture,
             replayCapture.timeBounds)
             .valid()) {
      replayCapture.playback.reset();
      diagnostic = "Course BRD playback validation failed.";
    }
  }
  if (!replayCapture.playback.has_value()) {
    if (!session->modernCourseDiagnostic.empty()) {
      session->modernCourseDiagnostic += "; ";
    }
    session->modernCourseDiagnostic +=
        diagnostic.empty() ? "Course BRD capture was unavailable." : diagnostic;
  }
  std::optional<replay::CourseContinuationState> currentContinuation =
      session->modernCourseContinuation;
  if (!currentContinuation.has_value() && courseStageInitialGauge.has_value()) {
    const auto started = replay::startCourseContinuation(
        {.totalStages = session->entries.size(),
         .initialGauge = *courseStageInitialGauge,
         .constraints = {
             .beatorajaConstraintIds =
                 beatorajaCourseConstraintIdsFromJson(session->constraintJson),
             .longNoteMode = session->longNoteMode,
         }});
    if (started.ready()) {
      currentContinuation = std::move(started.state);
    }
  }

  std::optional<replay::CourseContinuationState> advancedContinuation;
  session->carriedGauge = state->gaugeSnapshot();
  session->carriedCombo = state->combo;
  session->maxCombo = std::max(session->maxCombo, state->maxCombo);
  if (currentContinuation.has_value()) {
    const auto advanced = replay::advanceCourseContinuation(
        *currentContinuation,
        {.stageIndex = session->currentIndex,
         .score = result->score.score,
         .maximumScore = result->score.maxScore,
         .combo = state->combo,
         .maximumCombo = result->score.maxCombo,
         .gauge = state->gaugeSnapshot(),
         .adoptedGauge = result->adoptedGaugeType,
         .restMicrosAfterStage = 0,
         .setup = setup});
    if (advanced.advanced()) {
      advancedContinuation = std::move(advanced.state);
    }
  }

  if (!advancedContinuation.has_value()) {
    replayCapture.playback.reset();
  }
  if (!session->recordModernCourseStage(std::move(*result),
                                        std::move(replayCapture))) {
    session->modernCourseDiagnostic =
        "Modern course stage capture was not contiguous.";
    return;
  }
  if (!advancedContinuation.has_value()) {
    session->modernCourseDiagnostic =
        "Modern course continuation rejected the completed stage.";
    session->modernCourseContinuation.reset();
    return;
  }
  session->adoptModernCourseContinuation(
      std::move(*advancedContinuation));
}

void GamePlayScene::publishPracticeGhost() {
  const auto capturePolicy = resultCapturePolicy();
  if (!capturePolicy.publishPracticeGhost || practiceGhostPublished ||
      !options.practiceGhostCallback) {
    return;
  }

  const ReplayData *completedReplay = practice::completedAttemptForGhost(
      options.practiceSession.get(), recordedReplay, recordedAttemptCompleted);
  if (completedReplay == nullptr) {
    return;
  }
  practiceGhostPublished = true;
  options.practiceGhostCallback(*completedReplay);
}

void GamePlayScene::completePracticeAttempt() {
  if (options.practiceSession == nullptr) {
    return;
  }
  const bool recordReplay = shouldRecordReplay();
  finishReplayRecording();
  recordedAttemptCompleted = recordReplay;
  options.practiceSession->completeAttempt(
      recordReplay ? std::move(recordedReplay) : std::move(analyticsReplay));
  publishPracticeGhost();
}

void GamePlayScene::completePracticeSection(bool realtimeRangeFinalized) {
  if (!realtimeRangeFinalized) {
    finalizePracticeRangeMisses();
  }
  state->isEnding = true;
  completePracticeAttempt();
  if (options.practiceSession->shouldLoop()) {
    reset();
  } else {
    scheduleResultTransition(0);
  }
}

void GamePlayScene::finalizePracticeRangeMisses() {
  const auto range = practiceNoteRange();
  if (!range.has_value() || chart == nullptr || state == nullptr) {
    return;
  }
  const long long finalizationTimeMicros = range->endMicros - 1;
  for (auto *note : finalizePendingPracticeNotes(
           *chart, *range, finalizationTimeMicros, options.longNoteMode)) {
    const long long noteTimeMicros =
        note != nullptr && note->Timeline != nullptr ? note->Timeline->Timing
                                                     : finalizationTimeMicros;
    const JudgeResult miss(Poor, finalizationTimeMicros - noteTimeMicros);
    onJudge(miss, judgeEventClock(finalizationTimeMicros), false, note);
    appendReplayEvent(ReplayEventAction::Miss, note->Lane, note,
                      finalizationTimeMicros, finalizationTimeMicros, miss);
  }
}

void GamePlayScene::finishPractice() {
  if (options.practiceSession == nullptr || resultTransitionScheduled) {
    return;
  }
  options.practiceSession->abandonAttempt();
  if (state != nullptr) {
    state->isEnding = true;
  }
  context.jukebox.stop();
  scheduleResultTransition(0);
}

void GamePlayScene::exitPracticeWithoutSummary() {
  if (options.practiceSession == nullptr) {
    return;
  }
  options.practiceSession->abandonAttempt();
  options.practiceSession.reset();
  context.jukebox.stop();
  defer(
      [this]() {
        if (options.returnScene != nullptr) {
          context.sceneManager->changeScene(options.returnScene, false);
        } else {
          context.sceneManager->changeScene("MainMenu");
        }
        return false;
      },
      0, true);
}

void GamePlayScene::updatePracticeHud(long long chartTimeMicros) {
  if (practiceHudText == nullptr || options.practiceSession == nullptr) {
    return;
  }
  const auto &configuration = options.practiceSession->configuration();
  const auto remaining = std::ranges::count_if(
      preparationPlan.metronome.clicks, [chartTimeMicros](const auto &click) {
        return click.timeMicros > chartTimeMicros;
      });
  std::string text =
      "Loop " + std::to_string(options.practiceSession->loopNumber()) +
      "  |  " + formatPracticeTime(configuration.startMicros) + " - " +
      formatPracticeTime(configuration.endMicros) + "  |  " +
      std::to_string(configuration.playback.percent) + "%";
  if (remaining > 0) {
    text += "  |  Count-in " + std::to_string(remaining);
  }
  practiceHudText->setText(std::move(text));
}

long long GamePlayScene::getAudioOffsetMicros() const {
  return static_cast<long long>(context.settings.audioOffsetMs) * 1000LL;
}

long long GamePlayScene::getStartPositionMicros() const {
  const long long requested =
      static_cast<long long>(std::min<unsigned long long>(
          options.startPosition,
          static_cast<unsigned long long>(std::max(
              0LL, chart != nullptr ? chart->Meta.TotalLength : 0LL))));
  return std::max(0LL, requested);
}

long long GamePlayScene::getAudioSeekPositionMicros() const {
  const long long startPosition = getStartPositionMicros();
  if (options.practiceSession != nullptr) {
    return startPosition;
  }
  const long long leadIn = static_cast<long long>(std::min<unsigned long long>(
      options.practiceLeadInMicros,
      static_cast<unsigned long long>(std::max(0LL, startPosition))));
  return std::max(0LL, startPosition - leadIn);
}

void GamePlayScene::initializeStartPositionState() {
  if (state == nullptr || chart == nullptr) {
    return;
  }

  const long long startPosition = getStartPositionMicros();
  if (startPosition <= 0) {
    return;
  }

  bool foundStartTimeline = false;
  for (size_t measureIndex = 0; measureIndex < chart->Measures.size();
       ++measureIndex) {
    const auto *measure = chart->Measures[measureIndex];
    if (measure == nullptr) {
      continue;
    }

    for (size_t timelineIndex = 0; timelineIndex < measure->TimeLines.size();
         ++timelineIndex) {
      auto *timeline = measure->TimeLines[timelineIndex];
      if (timeline == nullptr) {
        continue;
      }

      if (timeline->Timing <= startPosition) {
        applyTimelineBpm(timeline);
      }

      if (timeline->Timing >= startPosition) {
        state->passedMeasureCount = measureIndex;
        state->passedTimelineCount = timelineIndex;
        foundStartTimeline = true;
        break;
      }

      for (auto *note : timeline->Notes) {
        markPracticeSkippedNote(note, startPosition);
      }
      for (auto *note : timeline->LandmineNotes) {
        markPracticeSkippedNote(note, startPosition);
      }
    }

    if (foundStartTimeline) {
      break;
    }
  }

  if (!foundStartTimeline) {
    state->passedMeasureCount = chart->Measures.size();
    state->passedTimelineCount = 0;
  }
}

void GamePlayScene::applyTimelineBpm(const bms_parser::TimeLine *timeline) {
  if (timeline == nullptr) {
    return;
  }
  if (std::isfinite(timeline->Bpm) && timeline->Bpm > 0.0) {
    currentGameplayBpm = timeline->Bpm;
  }
  if (std::isfinite(timeline->Scroll)) {
    currentGameplayScrollRate = timeline->Scroll;
  }
}

long long
GamePlayScene::getGameplayTimeMicros(long long rawSongTimeMicros) const {
  return gameplay_timing::gameplayTimeFromRawSongTime(rawSongTimeMicros,
                                                      getAudioOffsetMicros());
}

long long GamePlayScene::getInputSongTimeMicros(long long songTimeMicros,
                                                double inputDelay) const {
  return songTimeMicros - static_cast<long long>(inputDelay * 1000000);
}

long long GamePlayScene::getJudgementTimeMicros(long long songTimeMicros,
                                                double inputDelay) const {
  return getInputSongTimeMicros(songTimeMicros, inputDelay);
}

long long GamePlayScene::getVisualOffsetMicros() const {
  return static_cast<long long>(context.settings.visualOffsetMs) * 1000LL;
}

long long GamePlayScene::getVisualTimeMicros(long long songTimeMicros) const {
  return gameplay_timing::visualTimeMicros(songTimeMicros,
                                           getVisualOffsetMicros());
}

long long GamePlayScene::getNoteDisplayTimeMicros(
    long long visualTimeMicros) const {
  return gameplay_timing::noteDisplayTimeMicros(
      visualTimeMicros, context.settings.notesDisplayTimingMilliseconds);
}

double GamePlayScene::noteDisplayBpmAtGameplayTime(
    long long gameplayTimeMicros) const {
  const auto authority = chartVisualTimelineAuthorityAtTime(
      playfieldChartVisualModel,
      getNoteDisplayTimeMicros(getVisualTimeMicros(gameplayTimeMicros)));
  return std::isfinite(authority.bpm) && authority.bpm > 0.0
             ? authority.bpm
             : currentGameplayBpm;
}

PlayfieldJudgeEventClock
GamePlayScene::judgeEventClock(long long songTimeMicros) const {
  return makePlayfieldJudgeEventClock(songTimeMicros,
                                      getVisualOffsetMicros());
}

void GamePlayScene::initializePlayfieldVisualNoteSources() {
  playfieldVisualNoteSources.clear();
  skinGameplayGraphSourceIds.clear();
  if (chart == nullptr) {
    return;
  }
  playfieldVisualNoteSources.reserve(playfieldChartVisualModel.notes.size());
  for (const auto *measure : chart->Measures) {
    if (measure == nullptr) {
      continue;
    }
    for (const auto *timeline : measure->TimeLines) {
      if (timeline == nullptr) {
        continue;
      }
      for (const auto *note : timeline->Notes) {
        if (note != nullptr) {
          playfieldVisualNoteSources.push_back(note);
        }
      }
      for (const auto *note : timeline->InvisibleNotes) {
        if (note != nullptr) {
          playfieldVisualNoteSources.push_back(note);
        }
      }
      for (const auto *note : timeline->LandmineNotes) {
        if (note != nullptr) {
          playfieldVisualNoteSources.push_back(note);
        }
      }
    }
  }
  std::unordered_set<const bms_parser::Note *> seenVisualNotes(
      playfieldVisualNoteSources.begin(), playfieldVisualNoteSources.end());
  for (std::size_t index = 0; index < playfieldVisualNoteSources.size(); ++index) {
    const auto *ln = dynamic_cast<const bms_parser::LongNote *>(playfieldVisualNoteSources[index]);
    if (ln == nullptr) continue;
    const auto *pair = ln->IsTail() ? ln->Head : ln->Tail;
    if (pair != nullptr && seenVisualNotes.insert(pair).second)
      playfieldVisualNoteSources.push_back(pair);
  }
  if (playfieldVisualNoteSources.size() !=
      playfieldChartVisualModel.notes.size()) {
    playfieldVisualNoteSources.clear();
    return;
  }
  skinGameplayGraphSourceIds.reserve(playfieldVisualNoteSources.size());
  for (std::size_t index = 0; index < playfieldVisualNoteSources.size();
       ++index) {
    skinGameplayGraphSourceIds.emplace(playfieldVisualNoteSources[index],
                                       playfieldChartVisualModel.notes[index]
                                           .id);
  }
}

void GamePlayScene::resetSkinGameplayGraph() {
  std::array<SkinJudgeWindow, 5> windows{};
  if (rulesetPolicyBuild.policy.has_value()) {
    const auto &sourceWindows =
        rulesetPolicyBuild.policy->judge.rules()
            .contexts[static_cast<std::size_t>(
                gameplay::JudgeWindowContext::Normal)]
            .windows;
    for (std::size_t index = 0;
         index < windows.size() && index < sourceWindows.size(); ++index) {
      const auto &window = sourceWindows[index];
      windows[index] = {
          .judgement = window.judgement,
          .minimumTimingMillis = -static_cast<int>(window.lateMicros / 1'000),
          .maximumTimingMillis =
              -static_cast<int>(window.earlyMicros / 1'000),
      };
    }
  }
  const long long lastTimelineMicros =
      playfieldChartVisualModel.timelines.empty()
          ? 0
          : std::max(0LL,
                     playfieldChartVisualModel.timelines.back().timeMicros);
  const std::size_t gaugeHistoryCapacity = std::max({
      std::size_t{4096}, playfieldChartVisualModel.notes.size(),
      skinGameplayGaugeHistoryCapacityHint(lastTimelineMicros),
  });
  skinGameplayGraph.reset(
      playfieldChartVisualModel.skinGameplayGraph.judgementNotes,
      playfieldChartVisualModel.skinGameplayGraph.judgementDistributionSeconds,
      windows, gaugeHistoryCapacity);
  updateSkinGameplayGraph(0);
}

void GamePlayScene::updateSkinGameplayGraph(long long gameplayTimeMicros) {
  if (realtimeGameplayAuthorityActive() || state == nullptr ||
      playfieldVisualStateStore == nullptr) {
    return;
  }
  const bool changed = skinGameplayGraph.updateGaugeState(
                           state->gaugeValues, state->gaugeType,
                           state->gaugeRules()) ||
                       skinGameplayGraph.advanceGaugeHistoryTo(
                           gameplayTimeMicros);
  if (changed) {
    playfieldVisualStateStore->applyGameplayGraphState(
        skinGameplayGraph.state());
  }
}

void GamePlayScene::recordSkinGameplayGraphJudge(
    const bms_parser::Note *note, const JudgeResult &judgeResult,
    long long gameplayTimeMicros) {
  if (realtimeGameplayAuthorityActive() || note == nullptr ||
      state == nullptr || playfieldVisualStateStore == nullptr) {
    return;
  }
  const auto source = skinGameplayGraphSourceIds.find(note);
  if (source == skinGameplayGraphSourceIds.end()) {
    return;
  }
  skinGameplayGraph.applyJudge(source->second, judgeResult);
  (void)skinGameplayGraph.updateGaugeState(state->gaugeValues,
                                           state->gaugeType,
                                           state->gaugeRules());
  (void)skinGameplayGraph.advanceGaugeHistoryTo(gameplayTimeMicros);
  playfieldVisualStateStore->applyGameplayGraphState(skinGameplayGraph.state());
}

void GamePlayScene::capturePlayfieldVisualState(
    long long gameplayTimeMicros, long long visualTimeMicros,
    bool startLaneIndicatorsVisible, bool practiceCountInActive,
    bool selectedSkinActive) {
  if (playfieldVisualStateStore == nullptr || state == nullptr) {
    return;
  }
  updateSkinGameplayGraph(gameplayTimeMicros);

  const auto laneCover = gameplayLaneCoverAuthority(
      playfieldLaneCoverPercent, playfieldLaneCoverEnabled);
  const GameplayPlayOptionSelection playOptions =
      gameplayPlayOptionSelection(options);
  std::array<std::string_view, CoursePlaySession::kBeatorajaSkinCourseTitleCount>
      courseTitleViews;
  std::size_t courseTitleCount = 0;
  if (isCoursePlayback()) {
    courseTitleCount =
        std::min(courseTitleViews.size(), options.courseSession->entries.size());
    for (std::size_t index = 0; index < courseTitleCount; ++index) {
      courseTitleViews[index] = options.courseSession->entries[index].meta.Title;
    }
  }
  const auto presentationMetadata = presentationMetadataCache.get(
      playOptions, std::span(courseTitleViews).first(courseTitleCount),
      gameplayPlayOptionLabel);
  const PlayfieldGameplayMode gameplayMode =
      isReplayPlayback()
          ? PlayfieldGameplayMode::Replay
          : ((options.practiceMode || options.practiceSession != nullptr)
                 ? PlayfieldGameplayMode::Practice
                 : PlayfieldGameplayMode::Play);
  const auto timelineAuthority = chartVisualTimelineAuthorityAtTime(
      playfieldChartVisualModel, getNoteDisplayTimeMicros(visualTimeMicros));
  const double currentSpeedMultiplier =
      !courseNoSpeed() && context.settings.constantScroll &&
              gameplayMode != PlayfieldGameplayMode::Practice
          ? 1.0
          : timelineAuthority.speedMultiplier;
  PlayfieldAuthorityUpdate authority{
      .currentBpm = timelineAuthority.bpm,
      .currentScrollRate = timelineAuthority.scrollRate,
      .currentSpeedMultiplier = currentSpeedMultiplier,
      .judgementCounters = state->judgeCount,
      .judgementFastSlowCounters = [&] {
        std::map<Judgement, PlayfieldJudgementFastSlowCount> counters;
        for (const auto &[judgement, value] : state->judgementFastSlowCount) {
          counters.emplace(judgement, PlayfieldJudgementFastSlowCount{
                                        .fast = value.fast, .slow = value.slow});
        }
        return counters;
      }(),
      .comboBreak = state->comboBreak,
      .maximumCombo = state->maxCombo,
      .stageCombo = state->stageCombo,
      .stagePassedNotes = state->stagePassedNotes,
      .bestScore = activePacemakerBest ? activePacemakerBest->score : 0,
      .persistedScore = [&] {
        if (!activePersistedScore) {
          return std::optional<PlayfieldPersistedScoreState>{};
        }
        return std::optional<PlayfieldPersistedScoreState>{
            PlayfieldPersistedScoreState{
                .score = activePersistedScore->score,
                .maxScore = activePersistedScore->maxScore,
                .totalNotes = activePersistedScore->totalNotes,
                .judgementCounts = activePersistedScore->judgementCounts,
                .lastPlayedUnixSeconds =
                    activePersistedScore->lastPlayedUnixSeconds}};
      }(),
      .rivalScore = activeRivalScore,
      .playerScoreHistory =
          PlayfieldPlayerScoreHistoryState{
              .playCount = activePlayerScoreHistory.playCount,
              .clearCount = activePlayerScoreHistory.clearCount,
              .judgementCounts = activePlayerScoreHistory.judgementCounts,
              .playDurationSeconds =
                  activePlayerScoreHistory.playDurationSeconds},
      .bestScoreTarget = activeBestScoreTarget,
      .gaugeType = state->gaugeType,
      .gaugeAutoShift = state->gaugeAutoShift,
      .gaugeAutoShiftLowerBound = options.gaugeAutoShiftLowerBound,
      .currentGauge = state->currentGauge,
      .gaugeRules = state->gaugeRules(),
      .graphGaugeState = state->gaugeSnapshot(),
      .pacemakerTarget = activePacemakerTarget,
      .pacemakerStatus =
          pacemaker::snapshotForState(activePacemakerTarget, *state, currentQuickRetryProjection()),
      .goalPacemakerSelected = pacemaker::normalizeTargetId(options.pacemakerTarget) == pacemaker::kTargetGoal,
      .skinIrTarget = activeSkinIrTarget,
      .player1RandomOption = gameplayRandomOptionIndex(playOptions.option),
      .player2RandomOption = gameplayRandomOptionIndex(playOptions.option2),
      .doublePlayOption = options.doublePlayFlip ? 1 : 0,
      .targetPlayOption = activeTargetPlayOption,
      .songReviewFavorite = playfieldSongReviewFavorite,
      .chartHasDocument = playfieldChartHasDocument,
      .stageFileAvailable = stageFileAvailability.available(),
      .backBmpAvailable = backBmpAvailability.available(),
      .playerName = context.profileManager.activeProfile().displayName,
      .irProviderName =
          gameplaySkinFirstIrProviderName(context.settings.irProviders),
      .irAccountName = context.irAccountNameSnapshot(),
      .modeFilterName = context.settings.skinModeFilterName,
      .sortId = context.settings.skinSortId,
      .difficultyFilterName = context.settings.skinDifficultyFilterName,
      .chartReplicationMode = context.settings.skinChartReplicationMode,
      .skinTargetId = context.settings.skinTargetId,
      .skinTargetList = context.settings.skinTargetList,
      .tableName = options.tableName,
      .tableLevel = options.tableLevel,
      .tableFullName = options.tableLevel + options.tableName,
      .currentFramesPerSecond =
          context.currentFramesPerSecond.load(std::memory_order_acquire),
      .applicationUptimeMillis =
          context.applicationUptimeMillis.load(std::memory_order_acquire),
      .autoPlayMarkVisible =
          options.autoPlay ||
          (options.replayData != nullptr && options.replayData->autoPlay),
      .completionCelebrationEligible =
          gameplayMode != PlayfieldGameplayMode::Practice &&
          !state->assistClearMark && !state->lightAssistClearMark &&
          !clear_policy::assistClearRequired(options.playback),
      .completionFinishEligible = gameplayMode != PlayfieldGameplayMode::Practice,
      .gameplayMode = gameplayMode,
      .loadingState = PlayfieldLoadingState::Loaded,
      .courseMode = isCoursePlayback(),
      .courseStageIndex = isCoursePlayback()
                              ? static_cast<int>(options.courseSession->currentIndex)
                              : -1,
      .courseStageCount = isCoursePlayback()
                              ? static_cast<int>(options.courseSession->entries.size())
                              : 0,
      .startLaneIndicators = startLaneIndicatorsVisible
                                 ? preparationPlan.laneIndicator.lanes
                                 : std::vector<int>{},
      .startLaneIndicatorsVisible = startLaneIndicatorsVisible,
      .laneCoverPercent = laneCover.percent,
      .laneCoverEnabled = laneCover.enabled,
      .liftEnabled = playfieldLiftEnabled,
      .liftRatio = playfieldLiftRatio,
      .hiddenEnabled = playfieldHiddenEnabled,
      .hiddenRatio = playfieldHiddenRatio,
      .failureAnimationActive = state->activeGaugeFailed(),
      .laneCoverAdjustmentHeld = startButtonPressed || selectButtonPressed,
      .resetLaneCoverVisibleTimeReference =
          playfieldLaneCoverResetPending,
      .practiceMenuActive = practiceMenuActive,
      .practiceMenu = [&] {
        if (options.practiceSession == nullptr) {
          return std::optional<practice::SkinMenuState>{};
        }
        return std::optional<practice::SkinMenuState>{
            options.practiceSession->skinMenuState(
                {.lastTimelineMicros =
                     playfieldChartVisualModel.timelines.empty()
                         ? 0
                         : playfieldChartVisualModel.timelines.back().timeMicros,
                 .judgeRank = practice::sourcePracticeJudgeRank(
                     chart->Meta.KeyMode, chart->Meta.Rank,
                     rulesetPolicyBuild.policy->judge.rules().effectiveJudgeRankPercent),
                 .chartTotal = rulesetPolicyBuild.policy->gauge.effectiveTotal,
                 .keyMode = playfieldChartVisualModel.keyCount,
                 .random1P = gameplayRandomOptionIndex(playOptions.option),
                 .random2P = gameplayRandomOptionIndex(playOptions.option2),
                 .doublePlay = options.doublePlayFlip ? 1 : 0,
                 .horizontalInputMode =
                     practiceLegacyInputState(
                         lanePressed, playfieldChartVisualModel.keyCount, chart->Meta.IsPopnFiveKey())
                         .first,
                 .inputTurbo = practiceLegacyInputState(
                                   lanePressed,
                                   playfieldChartVisualModel.keyCount, chart->Meta.IsPopnFiveKey())
                                   .second})};
      }(),
      .originalPracticeTotalNotes = originalPracticeTotalNotes,
  };
  authority.presentationMetadata = presentationMetadata;
  playfieldVisualStateStore->applyAuthorityUpdate(authority);

  if (selectedSkinActive && !realtimeGameplayAuthorityActive()) {
    capturedPlayfieldVisualState.noteSnapshot.reset();
    const std::size_t noteCount =
        std::min(playfieldVisualNoteSources.size(),
                 playfieldChartVisualModel.notes.size());
    std::vector<NotePresentationState> noteStates;
    noteStates.reserve(noteCount);
    for (std::size_t index = 0; index < noteCount; ++index) {
      const auto *source = playfieldVisualNoteSources[index];
      const auto &model = playfieldChartVisualModel.notes[index];
      NotePresentationState noteState{
          .id = model.id,
          .judged = source->IsPlayed,
          .dead = source->IsDead,
          .playedTimeMicros = source->IsPlayed ? source->PlayedTime
                                               : kPlayfieldTimestampOff,
      };
      if (const auto *longNote =
              dynamic_cast<const bms_parser::LongNote *>(source);
          longNote != nullptr) {
        const auto *head = longNote->IsTail() && longNote->Head != nullptr
                               ? longNote->Head
                               : longNote;
        const bool headReachedJudge =
            head->IsPlayed || head->IsDead ||
            (head->Timeline != nullptr &&
             head->Timeline->Timing <=
                 getNoteDisplayTimeMicros(visualTimeMicros));
        const auto laneIt = lanePressed.find(head->Lane);
        const bool laneDown =
            laneIt != lanePressed.end() && laneIt->second;
        noteState.longReactive =
            model.longNoteMode == ChartLongNoteMode::HCN &&
            headReachedJudge && laneDown;
        noteState.longActive = head->IsHolding || noteState.longReactive;
        noteState.longDamaged =
            model.longNoteMode == ChartLongNoteMode::HCN &&
            headReachedJudge && !noteState.longActive;
      }
      noteStates.push_back(noteState);
    }
    playfieldVisualStateStore->setNoteStates(std::move(noteStates));
  }

  PlayfieldFrameClock frameClock =
      {
          .serial = ++playfieldFrameSerial,
          .visualTimeMicros = visualTimeMicros,
          .gameplayTimeMicros = gameplayTimeMicros,
          .replayTouchTimeMicros = gameplayTimeMicros,
          .bgaTimeMicros = gameplayTimeMicros,
          .playTimer =
              {
                  .active = gameplayTimeMicros >= getStartPositionMicros(),
                  .startMicros = getStartPositionMicros(),
                  .elapsedMillisExact = options.practiceSession == nullptr &&
                                        !options.practiceMode,
                  .playtimeMillis = beatorajaPlaytimeMillis(
                      chart, options, playfieldChartVisualModel.staticMetadata.lastEventTimeMicros),
              },
      };
  if (options.practiceSession != nullptr || options.practiceMode) {
    const auto *configuration = options.practiceSession != nullptr
                                    ? &options.practiceSession->configuration()
                                    : nullptr;
    frameClock.playTimer = practiceSkinPlayTimer(
        gameplayTimeMicros,
        configuration != nullptr ? configuration->startMicros
                                 : getStartPositionMicros(),
        configuration != nullptr ? configuration->endMicros
                                 : chart->Meta.PlayLength,
        practiceMenuActive, options.playback.percent);
  }
  if (practiceMenuActive) {
    // The jukebox is stopped in setup and can still retain the previous song's
    // position. Skin animations need their own advancing, scene-relative clock.
    frameClock.skinTimeMicros =
        std::max(0LL, nowMicros() - practiceMenuPresentationStartMicros);
  }
  capturedPlayfieldVisualState =
      selectedSkinActive
          ? playfieldVisualStateStore->captureForPresentation(
                frameClock, realtimeGameplayAuthorityActive()
                    ? std::optional<long long>{getNoteDisplayTimeMicros(visualTimeMicros)}
                    : std::nullopt)
          : playfieldVisualStateStore->capture(frameClock, false);
  if (selectedSkinActive) {
    auto traversal = builtInPresentation->projectionTraversal();
    traversal.hispeed = traversal.baseHispeed *
                         static_cast<float>(currentSpeedMultiplier);
    traversal.rxhs = (traversal.upperBound - traversal.judgeY) *
                      traversal.hispeed;
    capturedPlayfieldProjection = playfieldProjection.project(
        playfieldChartVisualModel, capturedPlayfieldVisualState,
        {.noteDisplayTimeMicros = getNoteDisplayTimeMicros(visualTimeMicros),
         .includeInvisibleNotes =
             capturedPlayfieldVisualState.configuration.showInvisibleNotes,
         .showPastNormalNotes =
             capturedPlayfieldVisualState.configuration.showPastNotes,
         .constantScroll =
             capturedPlayfieldVisualState.configuration.constantScroll &&
             capturedPlayfieldVisualState.authority.gameplayMode !=
                 PlayfieldGameplayMode::Practice,
         .constantDurationMilliseconds =
             capturedPlayfieldVisualState.configuration
                 .visibleTimeDurationMilliseconds,
         .constantFadeInMilliseconds =
             capturedPlayfieldVisualState.configuration.constantFadeInMilliseconds,
         .minimumVisibleNoteTimeMicros =
             practiceCountInActive
                 ? std::optional<long long>{getStartPositionMicros()}
                 : std::nullopt,
         .bpmGuideEnabled =
             capturedPlayfieldVisualState.configuration.bpmGuideEnabled,
         .latePoorTimingMicros =
             builtInPresentation->projectionLatePoorTimingMicros(),
         .pmsPoorDestination = presentation->pmsPoorDestinationGeometry(),
         .buildBuiltInPlan = false,
         .builtInTraversal = std::move(traversal)});
  } else {
    capturedPlayfieldProjection = {
        .frameSerial = capturedPlayfieldVisualState.clock.serial,
        .useParserBackedBuiltInTraversal = true,
    };
  }
  playfieldLaneCoverResetPending = false;
}

std::uint64_t GamePlayScene::selectedSkinResultTransitionDelayMillis(
    long long gameplayTimeMicros) const {
  if (presentation == nullptr) {
    return chart_playback_duration::kGameplayResultTransitionDelayMicros /
           1'000;
  }
  const auto timing = presentation->selectedSkinGameplayTiming();
  if (!timing.has_value()) {
    return chart_playback_duration::kGameplayResultTransitionDelayMicros /
           1'000;
  }
  const long long terminalMicros =
      chart == nullptr
          ? gameplayTimeMicros
          : gameplay::terminalMicrosForGameplayMode(chart->Meta.PlayLength,
                playfieldChartVisualModel.staticMetadata.lastEventTimeMicros,
                options.autoPlay && !isReplayPlayback());
  const long long deadline = skin::gameplaySkinAnimationCompletionDeadlineMicros(
      terminalMicros, *timing);
  const long long remainingChartMicros =
      std::max(0LL, deadline - gameplayTimeMicros);
  const long long remainingRealMicros =
      context.jukebox.playbackRate().realMicrosFromChart(remainingChartMicros);
  // BMSPlayer transitions on strict greater-than checks. Retain one real
  // microsecond past the authored deadline before the deferred scene change.
  return static_cast<std::uint64_t>((remainingRealMicros + 1'000) / 1'000);
}

bool GamePlayScene::canSkipResultDelay() const {
  if (resultTransitionScheduled) return naturalResultDelay;
  if (chart == nullptr || state == nullptr || !state->isPlaying ||
      state->isEnding || state->activeGaugeFailed() ||
      context.jukebox.isPaused() || options.practiceMode ||
      options.practiceSession != nullptr ||
      (isReplayPlayback() && options.replayData->abortedAtSongTimeMicros)) {
    return false;
  }
  const auto terminalMicros = gameplay::terminalMicrosForGameplayMode(
      chart->Meta.PlayLength,
      playfieldChartVisualModel.staticMetadata.lastEventTimeMicros,
      options.autoPlay && !isReplayPlayback());
  if (getGameplayTimeMicros(context.jukebox.getTimeMicros()) < terminalMicros) {
    return false;
  }
  // An early judgement must not bypass an authored tail, and late misses
  // must resolve before Skip can capture the completed score.
  int handledNotes = state->stagePassedNotes;
  if (realtimeGameplayAuthorityActive()) {
    const auto snapshot = realtimeGameplaySession->worker->acquireLatestSnapshot();
    if (!snapshot || realtimeGameplaySession->worker->fault() !=
                         gameplay::RealtimeGameplayFault::None ||
        (snapshot->terminalReason != gameplay::GameplayTerminalReason::None &&
         snapshot->terminalReason != gameplay::GameplayTerminalReason::ChartComplete)) {
      return false;
    }
    handledNotes = snapshot->attempt.stagePassedNotes;
  }
  return handledNotes >= chart->Meta.TotalNotes;
}

void GamePlayScene::skipResultDelay() {
  if (!canSkipResultDelay()) return;
  if (resultTransitionScheduled) {
    // Reuse the captured result; the original timer becomes a harmless no-op.
    defer([this]() { return runResultTransition(); }, 0, true);
  } else {
    // Let update perform the normal terminal routing, worker handoff and
    // course bookkeeping before capturing the result exactly once.
    resultDelaySkipRequested = true;
  }
}

void GamePlayScene::updatePauseButtonAction() {
  const bool skip = canSkipResultDelay();
  if (pauseButton == nullptr || pauseButtonShowsSkip == skip) return;
  pauseButtonShowsSkip = skip;
  resetCoursePauseHold();
  static_cast<TextView *>(pauseButton->getContentView())->setText(
      ui_icons::textForCodepoint(skip ? kIconSkip : kIconPause));
}

bool GamePlayScene::runResultTransition() {
  if (!pendingResultTransition) return true;
  auto transition = std::move(pendingResultTransition);
  pendingResultTransition = {};
  return transition();
}

void GamePlayScene::scheduleResultTransition(std::uint64_t delayMillis) {
  if (resultTransitionScheduled) {
    return;
  }
  resultTransitionScheduled = true;
  persistFloatingLaneCoverSettings();
  persistAutoAdjustedNotesDisplayTiming();
  persistSkinAudioSettings();

  finishReplayRecording();
  const auto capturePolicy = resultCapturePolicy();
  const auto persistenceRoute =
      gameplay_startup::completedAttemptPersistenceRoute(
          capturePolicy.persistScore && capturePolicy.persistReplay,
          isCoursePlayback());
  const auto modernCapture =
      persistenceRoute ==
              gameplay_startup::CompletedAttemptPersistenceRoute::None
          ? std::optional<CompletedModernReplayCapture>{}
          : std::optional<CompletedModernReplayCapture>{
                completeModernReplayCapture()};
  if (persistenceRoute ==
      gameplay_startup::CompletedAttemptPersistenceRoute::ModernChartFile) {
    resultPersistenceAttemptCreationTried = true;
    if (resultPersistenceAttemptId.empty()) {
      resultPersistenceAttemptId = uuid::generateV4();
    }

    const std::int64_t playedAt = nowUnixMillis();
    const int resultLongNoteMode =
        chart != nullptr
            ? scoreLongNoteModeForClearLamp(chart->Meta, options.longNoteMode)
            : 0;
    std::string constructionDiagnostic;
    std::optional<result_persistence::ModernChartResult> result;
    if (chart != nullptr && state != nullptr) {
      result = result_persistence::captureModernChartResult(
          resultPersistenceAttemptId, chart->Meta, *state, attemptProvenance,
          resultLongNoteMode, playedAt, constructionDiagnostic);
    }

    replay::ChartReplayPersistenceOutcome persistenceOutcome{
        .state = replay::ChartReplayPersistenceState::InvalidAttempt,
        .diagnostic = constructionDiagnostic.empty()
                          ? "modern result capture failed"
                          : constructionDiagnostic};
    if (result.has_value()) {
      const replay::ReplayChartIdentity resultIdentity{
          .md5 = result->score.chartMd5,
          .sha256 = result->score.chartSha256,
          .keyMode = result->keyMode,
      };
      const int replayLongNoteMode =
          result_persistence::replaySetupLongNoteMode(result->score)
              .value_or(-1);
      const int initialLaneCover =
          recordedReplay.laneCoverEvents.empty()
              ? static_cast<int>(std::lround(recordedReplay.initialCoverState
                    ? recordedReplay.initialCoverState->laneCoverPercent
                    : effectiveNoteStartPositionPercent()))
              : recordedReplay.laneCoverEvents.front().noteStartPositionPercent;
      const auto timing = beatorajaResultTimingStatistics(
          &recordedReplay, chart->Meta.TotalNotes, chart);
      const replay::ChartReplayCapture capture{
          .result = std::move(*result),
          .setupFacts = {.chart = resultIdentity,
               .longNoteMode = replayLongNoteMode,
               .hasUndefinedLongNotes =
                   chartContainsUndefinedLongNote(*chart),
               .initialLaneCoverPercent = initialLaneCover,
               .laneCoverEnabled = recordedReplay.laneCoverEvents.empty()
                                       ? playfieldLaneCoverEnabled
                                       : recordedReplay.laneCoverEvents.front()
                                             .laneCoverEnabled,
               .coverState = recordedReplay.initialCoverState},
          .acceptedInput = modernCapture->acceptedInput,
          .judgementTimeline = modernCapture->judgementTimeline,
          .touchSamples = modernCapture->touchSamples,
          .laneCoverEvents = modernCapture->laneCoverEvents,
          .timeBounds = modernCapture->timeBounds,
          .averageJudgeMicros =
              timing ? std::optional<std::int64_t>(timing->averageJudgeMicros)
                     : std::nullopt,
          .gaugeEvidence = state->gaugeEvidence,
      };
      auto attempt = replay::captureChartReplayPersistenceAttempt(
          capture, constructionDiagnostic);
      if (attempt.has_value()) {
        auto retainedAttempt =
            std::make_shared<const replay::ChartReplayPersistenceAttempt>(
                std::move(*attempt));
        resultPersistenceOptions.chartAttempt = retainedAttempt;
        if (retainedAttempt->irSnapshot.has_value()) {
          resultPersistenceOptions.irSubmission =
              std::make_shared<const ir::IrSubmission>(
                  retainedAttempt->irSnapshot->submission);
        }
        const std::vector<ir::IrOutboxDraft> automaticDrafts =
            retainedAttempt->irSnapshot
                ? context.irDrivers.buildAutomaticDrafts(
                      context.settings.irProviders,
                      retainedAttempt->irSnapshot->submission)
                : std::vector<ir::IrOutboxDraft>{};
        persistenceOutcome = context.persistModernChart(*retainedAttempt,
                                                        automaticDrafts);
        if (persistenceOutcome.durable() && !automaticDrafts.empty() &&
            context.irSubmissionService) {
          context.irSubmissionService->notifyOutboxChanged();
        }
      } else {
        persistenceOutcome.diagnostic =
            constructionDiagnostic.empty()
                ? "modern chart completion construction failed"
                : constructionDiagnostic;
      }
    }
    resultPersistenceOptions.chartOutcome = persistenceOutcome;
    resultPersistenceOptions.outcome =
        chartResultPersistencePresentation(persistenceOutcome);
    if (!modernReplayCaptureDiagnostic.empty()) {
      SDL_Log("Modern replay capture diagnostic=%s",
              modernReplayCaptureDiagnostic.c_str());
    }
    if (!constructionDiagnostic.empty()) {
      SDL_Log("Modern chart construction diagnostic=%s",
              constructionDiagnostic.c_str());
    }
    SDL_Log("Modern chart persistence state=%s diagnostic=%s",
            chartReplayPersistenceStateName(persistenceOutcome.state),
            persistenceOutcome.diagnostic.c_str());
    if (!persistenceOutcome.saved()) {
      delayMillis = 0;
    }
  } else if (persistenceRoute ==
             gameplay_startup::CompletedAttemptPersistenceRoute::
                 ModernCourseFile) {
      resultPersistenceAttemptCreationTried = true;
    if (modernCapture.has_value()) {
      recordModernCourseStage(*modernCapture);
      }
    if (!modernReplayCaptureDiagnostic.empty()) {
      SDL_Log("Modern course replay capture diagnostic=%s",
              modernReplayCaptureDiagnostic.c_str());
    }
  }

  pendingResultTransition =
      [this, capturePolicy]() {
        const ReplayData *presentationReplay =
            shouldPersistRecordedReplay() ? &recordedReplay : nullptr;
        const ReplayData *retrySource =
            presentationReplay != nullptr
                ? presentationReplay
                : (options.replayData != nullptr ? options.replayData.get()
                                                 : nullptr);
        const ReplayData *analyticsSource =
            practice::selectResultAnalyticsSource(
                capturePolicy.captureAnalytics ? &analyticsReplay : nullptr,
                presentationReplay, retrySource);
        ResultPracticeOptions practiceResultOptions;
        practiceResultOptions.returnScene = options.returnScene;
        if (options.practiceMode || options.practiceSession != nullptr) {
          practiceResultOptions.enabled = true;
          practiceResultOptions.session = options.practiceSession;
          if (options.practiceSession == nullptr) {
            practiceResultOptions.startPosition =
                static_cast<unsigned long long>(getStartPositionMicros());
            practiceResultOptions.gaugeType = options.gaugeType;
          }
          practiceResultOptions.autoKeySound = options.autoKeySound;
          practiceResultOptions.autoPlay = options.autoPlay;
          practiceResultOptions.gaugeAutoShift = options.gaugeAutoShift;
          practiceResultOptions.gaugeAutoShiftLowerBound =
              options.gaugeAutoShiftLowerBound;
          practiceResultOptions.playOption = options.playOption;
          practiceResultOptions.playOptionSeed = options.playOptionSeed;
          practiceResultOptions.playOption2 = options.playOption2;
          practiceResultOptions.playOption2Seed = options.playOption2Seed;
          practiceResultOptions.longNoteMode = options.longNoteMode;
          practiceResultOptions.assistOption = options.assistOption;
          practiceResultOptions.leadInMicros = options.practiceLeadInMicros;
          practiceResultOptions.practiceGhostCallback =
              options.practiceGhostCallback;
        }
        ResultCourseOptions courseResultOptions;
        if (isCoursePlayback()) {
          courseResultOptions.mode = ResultCourseMode::Stage;
          courseResultOptions.session = options.courseSession;
        }
        std::optional<ResultPacemakerData> resultPacemakerOverride;
        if (options.gbattleRecordData != nullptr) {
          resultPacemakerOverride = gbattle::resultPacemakerDataFromRecord(
              *chart, *state, *options.gbattleRecordData);
        }
        const bool replayPacemakerResult =
            !options.autoPlay && !options.practiceMode && isReplayPlayback() &&
            !isCoursePlayback() && options.replayData != nullptr &&
            !options.replayData->autoPlay;
        const std::string resultPacemakerTarget =
            (!options.autoPlay && !options.practiceMode &&
             ((!isReplayPlayback() && !isCoursePlayback()) ||
              replayPacemakerResult))
                ? options.pacemakerTarget
                : pacemaker::kTargetOff;
        if (!resultPacemakerOverride &&
            pacemaker::normalizeTargetId(resultPacemakerTarget) == pacemaker::kTargetGoal &&
            activePacemakerTarget.enabled) {
          // Goal completion may advance the automatic target before ResultScene opens.
          resultPacemakerOverride = ResultPacemakerData{
              .label = activePacemakerTarget.label,
              .targetScore = activePacemakerTarget.finalScore,
              .delta = state->getScore() - activePacemakerTarget.finalScore,
              .usesReplayProgression = activePacemakerTarget.usesReplayProgression};
        }
        const bms_parser::ChartMeta resultMeta = chart->Meta;
        std::unique_ptr<bms_parser::Chart> ownedReusableRetryChart;
        bms_parser::Chart *reusableRetryChart = nullptr;
        if (ownedChart != nullptr) {
          ownedReusableRetryChart = std::move(ownedChart);
          reusableRetryChart = ownedReusableRetryChart.get();
          chart = reusableRetryChart;
        } else {
          reusableRetryChart = chart;
        }
        const long long resultGameplayTimeMicros =
            getGameplayTimeMicros(context.jukebox.getTimeMicros());
        // Live results use finalized attempt facts, just like record recall.
        // The presentation graph can be stale after worker stop. Replay and
        // practice sources may contain future or moved-out events.
        const SkinGameplayGraphState resultGameplayGraph =
            !isReplayPlayback() && options.practiceSession == nullptr &&
                    analyticsSource != nullptr
                ? replay_result::BuildSkinGameplayGraphState(
                      *chart, *analyticsSource, *state)
                : playfieldVisualStateStore
                ->capture({.serial = ++playfieldFrameSerial,
                           .visualTimeMicros =
                               getVisualTimeMicros(resultGameplayTimeMicros),
                           .gameplayTimeMicros = resultGameplayTimeMicros,
                           .replayTouchTimeMicros = resultGameplayTimeMicros,
                           .bgaTimeMicros = resultGameplayTimeMicros,
                           .playTimer = {}}, false)
                .skinGameplayGraph;
        if (isCoursePlayback() && options.courseSession != nullptr) {
          options.courseSession->recordResult(chart->Meta, *state,
                                              resultGameplayGraph);
        }
        context.sceneManager->changeScene(
            std::make_unique<ResultScene>(
                context, resultMeta, *state, attemptProvenance,
                presentationReplay, resultPersistenceOptions, retrySource,
                practiceResultOptions,
                options.autoPlay || (options.replayData != nullptr &&
                                     options.replayData->autoPlay),
                courseResultOptions, resultPacemakerTarget,
                std::move(ownedReusableRetryChart), reusableRetryChart,
                resultPacemakerOverride, analyticsSource,
                resultPersistenceOptions.chartAttempt != nullptr &&
                        resultPersistenceOptions.chartOutcome.has_value() &&
                        resultPersistenceOptions.chartOutcome->durable()
                    ? std::optional<std::string>(
                          resultPersistenceOptions.chartAttempt->result.attemptId)
                    : std::nullopt,
                true,
                ResultTableContext{.tableName = options.tableName,
                                   .tableLevel = options.tableLevel},
                resultGameplayGraph, std::nullopt,
                options.guidedAccessReminderSkipped,
                activeSkinIrTarget && resultPacemakerTarget != pacemaker::kTargetGoal
                    ? std::optional<ResultPacemakerData>{ResultPacemakerData{
                          .label = activeSkinIrTarget->playerName,
                          .targetScore = activeSkinIrTarget->score,
                          .delta = state->getScore() - activeSkinIrTarget->score}}
                    : std::nullopt,
                skinIrPreviousUserRank, replayWatchOptionsForResult(options)),
            false);
        return false;
      };
  defer([this]() { return runResultTransition(); }, delayMillis, true);
}

bool GamePlayScene::finishIfGaugeFailed() {
  if (state == nullptr || state->isEnding || !state->activeGaugeFailed()) {
    return false;
  }
  if (isReplayPlayback() &&
      options.replayData->abortedAtSongTimeMicros.has_value()) {
    return false;
  }

  if (advancingGameplayInBackground) {
    // Freeze scoring at the first failure even though UI/result work must wait
    // for foreground. isEnding cannot be set until that work is performed.
    backgroundGaugeFailurePending = true;
    return true;
  }

  const long long finalGameplayTimeMicros =
      getGameplayTimeMicros(context.jukebox.getTimeMicros());
  if (retryIfTargetsUnreachable()) return true;
  updateSkinGameplayGraph(finalGameplayTimeMicros);

  SDL_Log("Active survival gauge failed");
  state->isEnding = true;
  context.jukebox.stop();
  if (options.practiceSession != nullptr) {
    completePracticeAttempt();
  } else {
    finishReplayRecording();
    recordedAttemptCompleted = options.practiceMode;
    publishPracticeGhost();
  }
  if (isCoursePlayback()) {
    if (!usesModernCourseContinuation()) {
      options.courseSession->carriedGauge = state->gaugeSnapshot();
      options.courseSession->carriedCombo = state->combo;
      options.courseSession->maxCombo =
          std::max(options.courseSession->maxCombo, state->maxCombo);
    }
    options.courseSession->recordResult(chart->Meta, *state);
    if (!options.courseSession->courseReplayPlayback) {
      options.courseSession->recordStageProvenance(
          options.courseSession->currentIndex, attemptProvenance);
    }
    if (shouldRecordReplay()) {
      options.courseSession->recordReplayStage(recordedReplay);
    }
  }
  scheduleResultTransition(0);
  return true;
}

bool GamePlayScene::needsContinuousPresentation() const {
  if (playbackInitializationFailed) return false;
  if (guidedAccessReminderPending) return true;
  if (presentation && presentation->activeMode() == PresentationMode::Skin)
    return true;
  if (practiceMenuActive) return practiceMenuStartRequested;
  if (coursePauseHoldActive || coursePauseHoldRewinding) return true;
  // Course menus do not pause playback. Built-in ordinary pauses use the
  // frozen song clock, but a video may still need to promote a decoded frame.
  return state == nullptr || !context.jukebox.isPaused() ||
         context.jukebox.hasActiveVideoVisuals();
}

void GamePlayScene::update(float dt) {
  updateSkinIrTarget();
  if (guidedAccessReminderPending) {
    if (guidedAccessReminderExiting) return;
    discardGuidedAccessReminderTouches();
    const bool wasConfirming = guidedAccessReminder.confirming();
    if (guidedAccessReminder.update(isGuidedAccessEnabled(),
                                   !guidedAccessReminderBackground, SDL_GetTicks())) {
      if (!options.guidedAccessReminderSkipped) playGuidedAccessChime();
    } else if (wasConfirming && !guidedAccessReminder.confirming()) {
      stopGuidedAccessChime();
    }
    showGuidedAccessReminder();
    if (!guidedAccessReminderBackground &&
        (options.guidedAccessReminderSkipped || guidedAccessReminder.completed())) {
      // Start after lifecycle event dispatch. Only explicit dismissal skips the delay.
      guidedAccessReminderPending = false;
      guidedAccessReminderLayout->setVisible(false);
      if (startPreparedAttempt()) {
        refreshRealtimeTouchLayout();
        setRealtimeGameplayIngressEnabled(true);
      }
    }
    return;
  }
  (void)dt;
  applyPendingBestReplay();
  const bool realtimeAtFrameStart = realtimeGameplayAuthorityActive();
  // Desktop legacy pointers drain on the application owner even when native
  // keyboard/controller authority is active. Mobile raw ingress bypasses it.
  if (inputHandler != nullptr && (!TARGET_OS_IPHONE || !realtimeAtFrameStart)) {
    inputHandler->pumpPendingTouchEvents();
  }
  if (realtimeAtFrameStart) {
    (void)drainRealtimeInputInterruption();
    if (!realtimeGameplaySession->inputInterrupted.load(std::memory_order_acquire)) {
      drainRealtimeInputCommands();
      drainRealtimeStartSelectInputs();
      drainRealtimeTouchSamples();
    }
    if (!realtimeGameplayAuthorityActive()) {
      return;
    }
  }
  drainTouchVisualization();
  if (practiceMenuActive) {
    if ((pauseLayout && pauseLayout->getVisible()) ||
        context.appInBackground.load(std::memory_order_acquire)) {
      // A menu command can pause from inside the touch router's callback.
      // Retire that router here, after the callback has returned.
      clearPracticeMenuInput();
      if (inputHandler != nullptr) inputHandler->cancelInputState();
      return;
    }
    if (practiceMenuTouchInput) practiceMenuTouchInput->advance(nowMicros());
    if (options.practiceSession) {
      const auto input = practiceMenuInput.read(chart->Meta.KeyMode,
          nowMicros() / 1'000, context.settings.skinMusicSelectScrollDurationLow,
          context.settings.skinMusicSelectScrollDurationHigh,
          context.settings.skinMusicSelectAnalogTicksPerScroll,
          chart->Meta.IsPopnFiveKey());
      options.practiceSession->setSkinMenuInputModifiers(input.horizontal, input.turbo);
      for (int tick = 0; tick < std::abs(input.selection); ++tick) {
        options.practiceSession->moveSkinMenuSelection(input.selection > 0);
      }
      if (input.value != 0) {
        (void)options.practiceSession->changeSkinMenuSelection(input.value > 0, false, input.turbo);
      }
      const int analog = practiceMenuInput.extractAnalogValueTicks(
          options.practiceSession->skinMenuState().cursorPosition,
          context.settings.skinMusicSelectAnalogTicksPerScroll);
      for (int tick = 0; tick < std::abs(analog); ++tick) {
        (void)options.practiceSession->changeSkinMenuSelection(analog > 0, true, input.turbo);
      }
    }
    if (startSelectControl) {
      applyStartSelectControlActions(startSelectControl->tick(nowMicros()));
      if (resultTransitionScheduled) return;
    }
    if (startButtonPressed || selectButtonPressed) {
      practiceMenuStartBlockedUntilMicros = std::max(
          practiceMenuStartBlockedUntilMicros, nowMicros() + 1'000'000);
      practiceMenuStartRequested = false;
    }
    const auto keys = chart->Meta.GetKeyLaneIndices();
    const bool firstKeyHeld = !keys.empty() && laneIsPressed(lanePressed, keys.front());
    if (nowMicros() > practiceMenuStartBlockedUntilMicros &&
        (practiceMenuStartRequested || firstKeyHeld)) {
      startPracticeAttemptFromMenu();
    }
    return;
  }
  if (startSelectControl.has_value() && !isReplayPlayback() &&
      !options.autoPlay) {
    applyStartSelectControlActions(startSelectControl->tick(
        nowMicros(), {.noteEnd = state != nullptr && state->isEnding}));
  }
  updatePauseButtonAction();
  updateCoursePauseHoldProgress(nowMicros());
  if (state == nullptr || !state->isPlaying || state->isEnding) {
    if (naturalResultDelay && realtimeAtFrameStart) syncRealtimeGameplaySnapshot();
    return;
  }

  const long long rawSongTimeMicros = context.jukebox.getTimeMicros();
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
  const bool audioShouldPlay = !context.appInBackground.load(std::memory_order_acquire) &&
                               !context.jukebox.isPaused();
  if (audioShouldPlay) recoverInterruptedAudio(false);
  if (iosAudioProgress.shouldCheckOutput(audioShouldPlay, rawSongTimeMicros, SDL_GetTicks()) &&
      IOSApplicationActive())
    context.applicationAudio.recoverStalledGameplayOutput();
#endif
  long long gameplayTimeMicros = getGameplayTimeMicros(rawSongTimeMicros);
  bool practiceSectionComplete = false;
  if (options.practiceSession != nullptr) {
    const auto practiceFrame = gameplay_timing::practiceFrameTiming(
        rawSongTimeMicros, getAudioOffsetMicros(),
        options.practiceSession->configuration().endMicros);
    gameplayTimeMicros = practiceFrame.chartTimeMicros;
    practiceSectionComplete = practiceFrame.sectionComplete;
  }
  updatePracticeHud(gameplayTimeMicros);
  if (realtimeAtFrameStart) {
    syncRealtimeGameplaySnapshot();
    updateRealtimeVisualTimeline(gameplayTimeMicros);
  }
  if (isReplayPlayback()) {
    processReplayEvents(gameplayTimeMicros);
    processReplayLaneCoverEvents(gameplayTimeMicros);
    if (state->isEnding) {
      return;
    }
  }
  if (preparationIndicatorActive(rawSongTimeMicros)) {
    return;
  }
  const auto playtimeMillis = beatorajaPlaytimeMillis(
      chart, options, playfieldChartVisualModel.staticMetadata.lastEventTimeMicros);
  const bool sourcePlaytimeElapsed =
      (resultDelaySkipRequested && canSkipResultDelay()) ||
      (playtimeMillis.has_value() &&
       (realtimeAtFrameStart || options.practiceSession ||
        state->stagePassedNotes >= chart->Meta.TotalNotes ||
        (isReplayPlayback() ? replayEventCursor == options.replayData->events.size()
                            : state->passedMeasureCount == chart->Measures.size())) &&
       skin::beatorajaGameplayStateFinished(gameplayTimeMicros,
                                            *playtimeMillis));
  if (realtimeAtFrameStart) {
    const auto fault = realtimeGameplaySession->worker->fault();
    const auto [terminalReason, allNotesHandled] = [this] {
      auto realtimeSnapshot =
          realtimeGameplaySession->worker->acquireLatestSnapshot();
      return std::pair{
          realtimeSnapshot ? realtimeSnapshot->terminalReason
                           : gameplay::GameplayTerminalReason::None,
          realtimeSnapshot &&
              realtimeSnapshot->attempt.stagePassedNotes >= chart->Meta.TotalNotes};
    }();
    if (fault != gameplay::RealtimeGameplayFault::None) {
      SDL_LogError(SDL_LOG_CATEGORY_INPUT, "Realtime gameplay input fault: %d",
                   static_cast<int>(fault));
      stopRealtimeGameplayAuthority(false);
      if (state != nullptr) {
        state->isEnding = true;
      }
      showPlaybackInitializationFailure(
          i18n::tr("gameplay.input.integrity_failure_notice"));
      return;
    }
    const auto terminalAction = gameplay::classifyRealtimeGameplayTerminal(
        terminalReason, options.practiceSession != nullptr,
        sourcePlaytimeElapsed, allNotesHandled);
    if ((terminalAction == gameplay::RealtimeGameplayTerminalAction::Wait ||
         terminalAction == gameplay::RealtimeGameplayTerminalAction::SurvivalGaugeFailed ||
         terminalAction == gameplay::RealtimeGameplayTerminalAction::CompleteChart) &&
        retryIfTargetsUnreachable()) return;
    if (terminalAction == gameplay::RealtimeGameplayTerminalAction::Wait) {
      return;
    }
    if (terminalAction == gameplay::RealtimeGameplayTerminalAction::Abort) {
      stopRealtimeGameplayAuthority(true);
      abortPlayFromStartSelectControl();
      return;
    }
    if (terminalAction ==
        gameplay::RealtimeGameplayTerminalAction::SurvivalGaugeFailed) {
      stopRealtimeGameplayAuthority(true);
      (void)finishIfGaugeFailed();
      return;
    }
    if (terminalAction ==
        gameplay::RealtimeGameplayTerminalAction::CompletePractice) {
      stopRealtimeGameplayAuthority(true);
      completePracticeSection(true);
      return;
    }
    if (terminalAction ==
        gameplay::RealtimeGameplayTerminalAction::IntegrityFailure) {
      SDL_LogError(SDL_LOG_CATEGORY_INPUT,
                   "Realtime gameplay terminated for integrity reason: %d",
                   static_cast<int>(terminalReason));
      stopRealtimeGameplayAuthority(false);
      if (state != nullptr) {
        state->isEnding = true;
      }
      showPlaybackInitializationFailure(
          i18n::tr("gameplay.input.integrity_failure_notice"));
      return;
    }
    if (resultDelaySkipRequested) {
      stopRealtimeGameplayAuthority(true);
    } else if (!retainRealtimeCompletionFeedback(gameplayTimeMicros)) {
      stopRealtimeGameplayAuthority(false);
      state->isEnding = true;
      showPlaybackInitializationFailure(i18n::tr("gameplay.input.integrity_failure_notice"));
      return;
    }
    state->passedMeasureCount = chart->Measures.size();
    state->passedTimelineCount = 0;
  } else if (finishIfGaugeFailed()) {
    // A background tick can reach both failure and the last timeline. Failure
    // must win before the completion/loop branch; recorded aborts keep their
    // existing exemption inside finishIfGaugeFailed().
    return;
  } else if (!gameplay::shouldCompleteLegacyGameplayState(
                 playtimeMillis.has_value(), sourcePlaytimeElapsed,
                 state->passedMeasureCount == chart->Measures.size())) {
    updateHellChargeGauge(gameplayTimeMicros);
    if (finishIfGaugeFailed()) {
      return;
    }
    checkPassedTimeline(gameplayTimeMicros);
    if (finishIfGaugeFailed()) {
      return;
    }
  }
  if (retryIfTargetsUnreachable()) return;
  if (practiceSectionComplete) {
    completePracticeSection(false);
    return;
  }
  if (isReplayPlayback() &&
      options.replayData->abortedAtSongTimeMicros.has_value()) {
    return;
  }
  if (!realtimeAtFrameStart &&
      !gameplay::shouldCompleteLegacyGameplayState(
          playtimeMillis.has_value(), sourcePlaytimeElapsed,
          state->passedMeasureCount == chart->Measures.size())) {
    return;
  }
  if (options.practiceSession != nullptr) {
    completePracticeSection(false);
    return;
  }

  SDL_Log("Gameplay complete%s", resultDelaySkipRequested ? " (delay skipped)" : "");
  state->isEnding = true;
  finishReplayRecording();
  recordedAttemptCompleted = options.practiceMode;
  publishPracticeGhost();
  if (isCoursePlayback()) {
    if (!usesModernCourseContinuation()) {
      options.courseSession->carriedGauge = state->gaugeSnapshot();
      options.courseSession->carriedCombo = state->combo;
      options.courseSession->maxCombo =
          std::max(options.courseSession->maxCombo, state->maxCombo);
    }
    options.courseSession->recordResult(chart->Meta, *state);
    if (!options.courseSession->courseReplayPlayback) {
      options.courseSession->recordStageProvenance(
          options.courseSession->currentIndex, attemptProvenance);
    }
    if (shouldRecordReplay()) {
      options.courseSession->recordReplayStage(recordedReplay);
    }
  }
  naturalResultDelay = true;
  scheduleResultTransition(resultDelaySkipRequested ? 0 :
      selectedSkinResultTransitionDelayMillis(gameplayTimeMicros));
  updatePauseButtonAction();
}

void GamePlayScene::renderScene() {
  if (playbackInitializationFailed || guidedAccessReminderPending) {
    return;
  }
  RenderContext renderContext(context.uiBatchRenderer);
  RenderContext::UiBatchScope uiBatchScope(renderContext);
  pauseLayout->setSize(rendering::window_width, rendering::window_height);
  const auto safeInsets = rendering::uiSafeAreaInsets();
  if (pauseButton != nullptr) {
    pauseButton->setPositionNoLayout(rendering::window_width - safeInsets.right - 88,
                                    safeInsets.top + 38);
  }
  if (practiceRestartButton != nullptr) {
    practiceRestartButton->setPositionNoLayout(rendering::window_width - safeInsets.right - 88,
                                               safeInsets.top + 98);
  }
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (skinResetLayoutButton != nullptr) {
    const auto safe = gameplaySkinSafeUiBounds();
    skinResetLayoutButton->setPositionNoLayout(
        static_cast<int>(std::max(safe.x, safe.x + safe.width - 250.0)),
        static_cast<int>(safe.y + 38.0));
  }
#endif
  refreshGameplayPresentationGeometry();
  const long long rawSongTimeMicros = practiceMenuActive && options.practiceSession
      ? options.practiceSession->configuration().startMicros + getAudioOffsetMicros()
      : context.jukebox.getTimeMicros();
  const bool startLaneIndicatorsVisible =
      preparationIndicatorActive(rawSongTimeMicros);
  const bool practiceCountIn = practiceCountInActive(rawSongTimeMicros);
  long long gameplayTimeMicros = getGameplayTimeMicros(rawSongTimeMicros);
  if (const auto range = practiceNoteRange();
      range.has_value() && gameplayTimeMicros >= range->endMicros) {
    gameplayTimeMicros = range->endMicros - 1;
  }
  const long long visualTimeMicros = getVisualTimeMicros(gameplayTimeMicros);
  const bool selectedSkinActive =
      presentation != nullptr &&
      presentation->activeMode() == PresentationMode::Skin;
  capturePlayfieldVisualState(gameplayTimeMicros, visualTimeMicros,
                              startLaneIndicatorsVisible, practiceCountIn,
                              selectedSkinActive);
  if (const auto pointer = context.inputDeviceRegistry.pointerPosition()) {
    UiLogicalPoint point;
    if (pointer->normalized) {
      rendering::normalizedToUi(pointer->x, pointer->y, point.x, point.y);
    } else {
      rendering::screenToUi(pointer->x * rendering::widthScale,
                            pointer->y * rendering::heightScale, point.x, point.y);
    }
    presentation->setPointerPosition(point);
  }
  (void)presentation->prepareFrame(capturedPlayfieldVisualState,
                                   capturedPlayfieldProjection);
  const PresentationFrameResult presentationFrame =
      presentation->render(renderContext);
  playCompletionSound(presentationFrame.outcome == PresentationFrameOutcome::Ready &&
                      presentationFrame.submittedMode == PresentationMode::BuiltIn);
  // Skin lane quads are published by rendering, including after viewport or
  // presentation changes. SDL input must see that newly published geometry.
  refreshLegacyTouchLayout();
  refreshPracticeMenuInput();
  // The gameplay presentation can queue ordinary UI text before subsequent
  // direct overlay submissions.
  renderContext.flushUiBatch();
  if (!options.autoPlay && chart != nullptr) {
    float spinScratchRotationDegrees = 0.0F;
    bool commandScratchPressed = false;
    bool virtualControllerReady = false;
    if (practiceMenuTouchInput && practiceMenuTouchInput->router()) {
      const auto &router = *practiceMenuTouchInput->router();
      spinScratchRotationDegrees = router.spinScratchRotationDegrees();
      commandScratchPressed = router.commandScratchPressed();
      virtualControllerReady = true;
    }
    if (realtimeGameplaySession != nullptr) {
      std::lock_guard lock(realtimeGameplaySession->touchRouterMutex);
      if (realtimeGameplaySession->touchRouter != nullptr) {
        spinScratchRotationDegrees =
            realtimeGameplaySession->touchRouter->spinScratchRotationDegrees();
        commandScratchPressed =
            realtimeGameplaySession->touchRouter->commandScratchPressed();
        virtualControllerReady = true;
      }
    }
    if (virtualControllerReady) {
      renderVirtualControllerOverlay(
          virtualControllerBatch,
          currentVirtualControllerLayout(virtualControllerLayoutCache,
                                         virtualControllerConfig,
                                         chart->Meta.KeyMode,
                                         realtimeTouchUiTransform()),
          spinScratchRotationDegrees, lanePressed, startButtonPressed,
          selectButtonPressed, commandScratchPressed);
    }
  }
#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID
  if (!realtimeGameplayAuthorityActive() && !options.autoPlay &&
      gameplay::shouldRetryRealtimeGameplayAuthorityAfterSkinFrame(
          realtimeGameplayAuthorityWaitingForSkinGeometry,
          presentationFrame.outcome == PresentationFrameOutcome::Ready &&
              presentationFrame.submittedMode == PresentationMode::Skin &&
              !presentation->touchLayout().laneRegions.empty())) {
    (void)startRealtimeGameplayAuthority();
  }
#endif
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  context.gameplayBgaCompositeState = {
      .frameSerial = presentationFrame.frameSerial,
      .mode = presentationFrame.bgaCompositeMode,
      .prepared = presentationFrame.preparedBga,
  };
  if (presentationFrame.failure &&
      (presentationFrame.outcome == PresentationFrameOutcome::CriticalFailure ||
       presentationFrame.submittedMode == PresentationMode::BuiltIn) &&
      !presentationFrame.failure->entry.collisionKey.empty()) {
    showPlaybackInitializationFailure(
        gameplaySkinFailureMessage(presentationFrame.failure->diagnostic));
    return;
  }
#endif
  updateSkinResetLayoutVisibility();
  renderCoursePauseHoldRing();
  renderQuickRetryFeedback(renderContext);
  if (laneStateText != nullptr) {
    laneStateText->render(renderContext);
  }
  if (selectedSkinActive && chart != nullptr &&
      !chartImageAvailabilityStarted) {
    chartImageAvailabilityStarted = true;
    const auto decodeImageResource = [](const std::filesystem::path &path,
                                        std::stop_token stop) {
      return imageResourceAvailable(path, stop);
    };
    stageFileAvailability.start(chart->Meta, chart->Meta.StageFile,
                                decodeImageResource);
    backBmpAvailability.start(chart->Meta, chart->Meta.BackBmp,
                              decodeImageResource);
  }
}

bool GamePlayScene::renderViewBeforeScene(const View *view) const {
  return view != pauseLayout && view != pauseButton &&
         view != practiceRestartButton && view != skinResetLayoutButton &&
         view != practiceHudText && view != practiceMenuControls && view != playbackFailureLayout &&
         view != guidedAccessReminderLayout;
}

bool GamePlayScene::handleSkinTextInputEvent(SDL_Event &event) {
  const auto publishTextFocus = makeScopeExit([this] {
    if (realtimeGameplaySession != nullptr) realtimeGameplaySession->publishKeyboardTextFocus();
  });
  auto *coordinator =
      dynamic_cast<PlayfieldPresentationCoordinator *>(presentation);
  if (coordinator == nullptr) {
    return false;
  }
  const auto lifecycleCommit = skin_text_input_lifecycle::route(
      event, coordinator->hasFocusedTextInput(),
      [&] { return coordinator->commitTextInput(nowMicros()); });
  if (lifecycleCommit !=
      skin_text_input_lifecycle::CommitResult::NotRequested) {
    if (lifecycleCommit ==
        skin_text_input_lifecycle::CommitResult::Committed) {
      platform::stopFocusedTextInput();
    }
    // Lifecycle delivery must still reach Scene; a failed bounded queue keeps
    // both editor focus and SDL text mode active for a later commit.
    return false;
  }
  const auto focusAt = [&](UiLogicalPoint point) {
    const bool wasFocused = coordinator->hasFocusedTextInput();
    const bool focused = coordinator->focusTextInput(point, nowMicros());
    if (focused) {
      platform::startFocusedTextInput();
      return true;
    }
    if (wasFocused && coordinator->hasFocusedTextInput()) {
      return true;
    }
    if (wasFocused && !coordinator->hasFocusedTextInput()) {
      platform::stopFocusedTextInput();
    }
    return false;
  };

  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID) {
      return false;
    }
    float uiX = 0.0F;
    float uiY = 0.0F;
    mouseEventToUi(event.button, uiX, uiY);
    return focusAt({.x = uiX, .y = uiY});
  }
  case SDL_EVENT_FINGER_DOWN: {
    float uiX = 0.0F;
    float uiY = 0.0F;
    fingerEventToUi(event.tfinger, uiX, uiY);
    return focusAt({.x = uiX, .y = uiY});
  }
  case SDL_EVENT_TEXT_INPUT:
    if (!coordinator->hasFocusedTextInput()) {
      return false;
    }
    (void)coordinator->appendTextInput(event.text.text);
    return true;
  case SDL_EVENT_TEXT_EDITING:
    return coordinator->hasFocusedTextInput();
  case SDL_EVENT_KEY_DOWN:
    if (!coordinator->hasFocusedTextInput()) {
      return false;
    }
    switch (event.key.key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
      if (coordinator->commitTextInput(nowMicros())) {
        platform::stopFocusedTextInput();
      }
      break;
    case SDLK_BACKSPACE:
      (void)coordinator->backspaceTextInput();
      break;
    case SDLK_ESCAPE:
      coordinator->cancelTextInput();
      platform::stopFocusedTextInput();
      break;
    default:
      break;
    }
    return true;
  case SDL_EVENT_KEY_UP:
    return coordinator->hasFocusedTextInput();
  default:
    return false;
  }
}

bool GamePlayScene::handleCoursePauseButtonEvent(SDL_Event &event) {
  if (event.type == SDL_EVENT_FINGER_CANCELED) {
    if (!coursePauseHoldActive || !coursePauseHoldTouch ||
        event.tfinger.fingerID != coursePauseHoldFinger) {
      return false;
    }
    // The normal release helper updates progress and can finish the hold.
    resetCoursePauseHold();
    return true;
  }
  if (!isCoursePlayback() || canSkipResultDelay() || pauseButton == nullptr ||
      !pauseButton->getVisible()) {
    return false;
  }

  switch (event.type) {
  case SDL_EVENT_MOUSE_BUTTON_DOWN: {
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID) {
      return false;
    }
    float uiX = 0.0f;
    float uiY = 0.0f;
    mouseEventToUi(event.button, uiX, uiY);
    if (!isInsideButton(*pauseButton, uiX, uiY)) {
      return false;
    }
    beginCoursePauseHold(false, -1);
    return true;
  }
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID || !coursePauseHoldActive ||
        coursePauseHoldTouch) {
      return false;
    }
    cancelCoursePauseHold();
    return true;
  }
  case SDL_EVENT_MOUSE_MOTION: {
    if (!coursePauseHoldActive || coursePauseHoldTouch) {
      return false;
    }
    float uiX = 0.0f;
    float uiY = 0.0f;
    mouseMotionToUi(event.motion, uiX, uiY);
    if (!isInsideButton(*pauseButton, uiX, uiY)) {
      cancelCoursePauseHold();
    }
    return true;
  }
  case SDL_EVENT_FINGER_DOWN: {
    float uiX = 0.0f;
    float uiY = 0.0f;
    fingerEventToUi(event.tfinger, uiX, uiY);
    if (!isInsideButton(*pauseButton, uiX, uiY)) {
      return false;
    }
    if (!coursePauseHoldActive) {
      beginCoursePauseHold(true, event.tfinger.fingerID);
    }
    return true;
  }
  case SDL_EVENT_FINGER_UP: {
    if (!coursePauseHoldActive || !coursePauseHoldTouch ||
        event.tfinger.fingerID != coursePauseHoldFinger) {
      return false;
    }
    cancelCoursePauseHold();
    return true;
  }
  case SDL_EVENT_FINGER_MOTION: {
    if (!coursePauseHoldActive || !coursePauseHoldTouch ||
        event.tfinger.fingerID != coursePauseHoldFinger) {
      return false;
    }
    float uiX = 0.0f;
    float uiY = 0.0f;
    fingerEventToUi(event.tfinger, uiX, uiY);
    if (!isInsideButton(*pauseButton, uiX, uiY)) {
      cancelCoursePauseHold();
    }
    return true;
  }
  case SDL_EVENT_WINDOW_MOUSE_LEAVE:
    if (event.type == SDL_EVENT_WINDOW_MOUSE_LEAVE && coursePauseHoldActive &&
        !coursePauseHoldTouch) {
      cancelCoursePauseHold();
      return true;
    }
    break;
  default:
    break;
  }

  return false;
}

void GamePlayScene::beginCoursePauseHold(bool touch, SDL_FingerID fingerId) {
  coursePauseHoldActive = true;
  coursePauseHoldRewinding = false;
  coursePauseHoldTouch = touch;
  coursePauseHoldFinger = fingerId;
  coursePauseHoldStartMicros =
      nowMicros() -
      static_cast<long long>(coursePauseHoldProgress *
                             static_cast<float>(kCoursePauseHoldMicros));
}

void GamePlayScene::cancelCoursePauseHold() {
  if (!coursePauseHoldActive) {
    return;
  }

  updateCoursePauseHoldProgress(nowMicros());
  coursePauseHoldActive = false;
  coursePauseHoldTouch = false;
  coursePauseHoldFinger = -1;
  if (coursePauseHoldProgress <= 0.0f) {
    resetCoursePauseHold();
    return;
  }

  coursePauseHoldRewinding = true;
  coursePauseHoldRewindStartMicros = nowMicros();
  coursePauseHoldRewindStartProgress = coursePauseHoldProgress;
}

void GamePlayScene::resetCoursePauseHold() {
  coursePauseHoldActive = false;
  coursePauseHoldRewinding = false;
  coursePauseHoldTouch = false;
  coursePauseHoldFinger = -1;
  coursePauseHoldStartMicros = 0;
  coursePauseHoldRewindStartMicros = 0;
  coursePauseHoldProgress = 0.0f;
  coursePauseHoldRewindStartProgress = 0.0f;
}

void GamePlayScene::updateCoursePauseHoldProgress(long long currentMicros) {
  if (!isCoursePlayback()) {
    resetCoursePauseHold();
    return;
  }

  if (coursePauseHoldActive) {
    const float progress =
        static_cast<float>(currentMicros - coursePauseHoldStartMicros) /
        static_cast<float>(kCoursePauseHoldMicros);
    coursePauseHoldProgress = std::clamp(progress, 0.0f, 1.0f);
    if (coursePauseHoldProgress >= 1.0f) {
      showPauseMenu(false);
    }
    return;
  }

  if (!coursePauseHoldRewinding) {
    return;
  }

  const float rewindProgress =
      static_cast<float>(currentMicros - coursePauseHoldRewindStartMicros) /
      static_cast<float>(kCoursePauseRewindMicros);
  if (rewindProgress >= 1.0f) {
    resetCoursePauseHold();
    return;
  }
  coursePauseHoldProgress = coursePauseHoldRewindStartProgress *
                            (1.0f - std::clamp(rewindProgress, 0.0f, 1.0f));
}

void GamePlayScene::renderCoursePauseHoldRing() {
  if (!isCoursePlayback() || canSkipResultDelay() || pauseButton == nullptr ||
      !pauseButton->getVisible()) {
    return;
  }

  updateCoursePauseHoldProgress(nowMicros());
  if (pauseButton == nullptr || !pauseButton->getVisible()) {
    return;
  }

  const float cx = static_cast<float>(pauseButton->getX()) +
                   static_cast<float>(pauseButton->getWidth()) * 0.5f;
  const float cy = static_cast<float>(pauseButton->getY()) +
                   static_cast<float>(pauseButton->getHeight()) * 0.5f;
  const float radius = static_cast<float>(std::max(pauseButton->getWidth(),
                                                   pauseButton->getHeight())) *
                           0.5f +
                       8.0f;
  constexpr float thickness = 4.0f;
  const uint32_t baseColor = app_theme::withAlpha(app_theme::textPrimary(), 72).toABGR();
  const uint32_t progressColor = app_theme::amber().toABGR();

  auto &batch = coursePauseRingBatch;
  batch.setSubmitView(rendering::ui_view);
  batch.begin();
  addRingArc(batch, cx, cy, radius, -kPi * 0.5f, kPi * 2.0f, thickness,
             baseColor);
  if (coursePauseHoldProgress > 0.001f) {
    addRingArc(batch, cx, cy, radius, -kPi * 0.5f,
               kPi * 2.0f * std::clamp(coursePauseHoldProgress, 0.0f, 1.0f),
               thickness + 1.0f, progressColor);
  }
  batch.end();
}

void GamePlayScene::cleanupScene() {
  stopCompletionSounds(true);
  stopGuidedAccessChime(true);
  SDL_Log("Cleaning up GamePlayScene");
  cancelGameplaySkinPreparation();
  stopBestReplayLoad();
  stopRealtimeGameplayAuthority(false);
  context.profileGameplayActive.store(false, std::memory_order_release);
  profileGameplayBlockerActive = false;
  context.jukebox.removeOnTick();
  SDL_Log("Stopping input handler");
  if (inputHandler != nullptr) {
    inputHandler->stopListen();
  }
  ownedInputHandler.reset();
  inputHandler = nullptr;
  ownedLaneInputController.reset();
  laneInputController = nullptr;
  ownedPresentationEventFanout.reset();
  presentationEventFanout = nullptr;
  hellChargeGaugeBalanceMicros.clear();
  presentation = nullptr;
  builtInPresentation = nullptr;
  ownedPresentation.reset();
  ownedPlayfieldVisualStateStore.reset();
  playfieldVisualStateStore = nullptr;
  playfieldProjection.reset();
  capturedPlayfieldVisualState = {};
  capturedPlayfieldProjection = {};
  ownedState.reset();
  state = nullptr;
  ownedLaneStateText.reset();
  laneStateText = nullptr;
  ownedChart.reset();
  chart = nullptr;
  playbackFailureLayout = nullptr;
  playbackRetryButton = nullptr;
  playbackFailureMessage = nullptr;
  guidedAccessReminderLayout = nullptr;
  guidedAccessReminderIcon = nullptr;
  guidedAccessReminderTitle = nullptr;
  guidedAccessReminderWhy = nullptr;
  guidedAccessReminderHelp = nullptr;
  guidedAccessReminderDisableHelp = nullptr;
  guidedAccessButtonMarker = nullptr;
  guidedAccessButtonHint = nullptr;
  guidedAccessButtonCheck = nullptr;
  guidedAccessReminderPending = false;
  skinResetLayoutButton = nullptr;
  SDL_Log("Cleaned up GamePlayScene");
}
std::int64_t GamePlayScene::chatteringWindowMicros() const {
  // The worker filters all live sources together. Only filter locally when
  // this scene is judging inputs itself, outside of practice menu navigation.
  return realtimeGameplayAuthorityActive() || practiceMenuActive
      ? 0 : context.settings.chatteringWindowMicros();
}

bms_parser::Note *GamePlayScene::pressLaneAt(int lane, std::int64_t timestampMicros) {
  const auto previous = legacyInputTimestampMicros;
  legacyInputTimestampMicros = timestampMicros;
  auto *note = pressLane(lane, 0.0);
  legacyInputTimestampMicros = previous;
  return note;
}

bms_parser::Note *GamePlayScene::releaseLaneAt(int lane, std::int64_t timestampMicros,
                                              bool backSpin) {
  const auto previous = legacyInputTimestampMicros;
  legacyInputTimestampMicros = timestampMicros;
  auto *note = releaseLane(lane, 0.0, backSpin);
  legacyInputTimestampMicros = previous;
  return note;
}

bms_parser::Note *GamePlayScene::pressLane(int lane, double inputDelay) {
  if (laneInputController == nullptr && !realtimeGameplayAuthorityActive()) {
    return nullptr;
  }
  return pressLane(lane, lane, inputDelay);
}
bms_parser::Note *GamePlayScene::pressLane(int mainLane, int compensateLane,
                                           double inputDelay) {
  if (context.jukebox.isPaused()) {
    return nullptr;
  }
  if (isGamePaused || state == nullptr || !state->isPlaying ||
      (state->isEnding && !naturalResultDelay)) {
    return nullptr;
  }
  if (realtimeGameplayAuthorityActive()) {
    (void)realtimeGameplaySession->prepareLegacyInput(
        gameplay::RealtimeGameplayInputType::Press, mainLane, compensateLane,
        false, static_cast<long long>(inputDelay * 1000000.0),
        legacyInputTimestampMicros);
    return nullptr;
  }
  if (laneInputController == nullptr) {
    return nullptr;
  }
  const long long rawSongTimeMicros = legacyInputTimestampMicros != 0
      ? context.jukebox.audioRuntime().songTimeMicrosAtSteadyMicros(
            legacyInputTimestampMicros).value_or(context.jukebox.getTimeMicros())
      : context.jukebox.getTimeMicros();
  const long long gameplayTimeMicros =
      getGameplayTimeMicros(rawSongTimeMicros);
  const RhythmLaneInputController::InputContext inputContext{
      .songTimeMicros = gameplayTimeMicros,
      .laneBeamTimeMicros = playfieldVisualEventTimeMicros(
          gameplayTimeMicros, getVisualOffsetMicros()),
      .inputDelay = inputDelay,
      .notePriorityMode = context.settings.notePriorityMode,
  };
  const bool preparationInput = naturalResultDelay || gameplay::preparationInputUsesVisualOnlyPath(
      preparationIndicatorActive(rawSongTimeMicros),
      options.practiceSession != nullptr);
  if (preparationInput) {
    const auto result = laneInputController->pressLaneForPreparation(
        mainLane, compensateLane, inputContext);
    updateLaneStateText();
    if (result.keySoundNote != nullptr &&
        result.keySoundNote->Wav != bms_parser::Parser::NoWav &&
        !options.autoKeySound && !isReplayPlayback()) {
      context.jukebox.playKeySound(result.keySoundNote->Wav,
          reinterpret_cast<std::uintptr_t>(result.keySoundNote));
    }
    if (result.hasReplayEvent && !naturalResultDelay) {
      const auto &event = result.replayEvent;
      recordPreparationLaneEvent(event.action, event.lane,
                                 event.songTimeMicros);
    }
    return result.note;
  }
  processLegacyPendingReleases(gameplayTimeMicros);
  const bool lr2 = rulesetPolicyBuild.policy->judge.rules().ruleset ==
                   GameplayRuleset::LR2;
  if (lr2) {
    const auto physical = lanePressed.find(mainLane);
    const bool previousPressed = physical != lanePressed.end() && physical->second;
    if (physical != lanePressed.end()) physical->second = true;
    const auto judgedTime = getJudgementTimeMicros(gameplayTimeMicros, inputDelay);
    if (judgedTime > lastHellChargeGaugeUpdateMicros) {
      updateHellChargeGauge(judgedTime);
    }
    if (physical != lanePressed.end()) physical->second = previousPressed;
  }
  const auto result =
      laneInputController->pressLane(mainLane, compensateLane, inputContext);
  updateLaneStateText();
  if (result.keySoundNote != nullptr &&
      result.keySoundNote->Wav != bms_parser::Parser::NoWav &&
      !options.autoKeySound && !isReplayPlayback()) {
    context.jukebox.playKeySound(result.keySoundNote->Wav,
          reinterpret_cast<std::uintptr_t>(result.keySoundNote));
  }
  for (const auto &transaction : result.transactions) {
    if (transaction.gainNote != nullptr && !options.autoKeySound && !isReplayPlayback())
      context.jukebox.setKeysoundVoiceGain(
          reinterpret_cast<std::uintptr_t>(transaction.gainNote), transaction.keysoundGain);
    if (transaction.hasJudge) {
      const long long eventSongTimeMicros =
          transaction.hasReplayEvent ? transaction.replayEvent.songTimeMicros
                                     : inputContext.songTimeMicros;
      onJudge(transaction.judge, judgeEventClock(eventSongTimeMicros),
              shouldRecordInputTiming(options), transaction.note,
              transaction.hasReplayEvent ? transaction.replayEvent.lane : mainLane);
    } else if (shouldRecordInputTiming(options) &&
               transaction.hasReplayEvent &&
               judgement_indicator::recordsInputTiming(
                   transaction.replayEvent.action, false)) {
      presentationEventFanout->onTimingSample(
          transaction.judge,
          judgeEventClock(transaction.replayEvent.songTimeMicros));
    }
    if (transaction.hasReplayEvent) {
      const auto &event = transaction.replayEvent;
      appendReplayEvent(event.action, event.lane, event.note,
                        event.songTimeMicros, event.judgeTimeMicros,
                        event.judge, !lr2);
    }
  }
  if (lr2) (void)finishIfGaugeFailed();
  return result.note;
}
bms_parser::Note *GamePlayScene::releaseLane(int lane, double inputDelay,
                                             bool isBackSpin) {
  if (isGamePaused || state == nullptr || !state->isPlaying ||
      (state->isEnding && !naturalResultDelay)) {
    return nullptr;
  }
  if (realtimeGameplayAuthorityActive()) {
    (void)realtimeGameplaySession->prepareLegacyInput(
        gameplay::RealtimeGameplayInputType::Release, lane, lane, isBackSpin,
        static_cast<long long>(inputDelay * 1000000.0), legacyInputTimestampMicros);
    return nullptr;
  }
  if (laneInputController == nullptr) {
    return nullptr;
  }
  const long long rawSongTimeMicros = legacyInputTimestampMicros != 0
      ? context.jukebox.audioRuntime().songTimeMicrosAtSteadyMicros(
            legacyInputTimestampMicros).value_or(context.jukebox.getTimeMicros())
      : context.jukebox.getTimeMicros();
  const long long gameplayTimeMicros =
      getGameplayTimeMicros(rawSongTimeMicros);
  const RhythmLaneInputController::InputContext inputContext{
      .songTimeMicros = gameplayTimeMicros,
      .laneBeamTimeMicros = playfieldVisualEventTimeMicros(
          gameplayTimeMicros, getVisualOffsetMicros()),
      .inputDelay = inputDelay,
      .notePriorityMode = context.settings.notePriorityMode,
  };
  const bool preparationInput = naturalResultDelay || gameplay::preparationInputUsesVisualOnlyPath(
      preparationIndicatorActive(rawSongTimeMicros),
      options.practiceSession != nullptr);
  if (preparationInput) {
    const auto result =
        laneInputController->releaseLaneForPreparation(lane, inputContext);
    updateLaneStateText();
    if (result.hasReplayEvent && !naturalResultDelay) {
      const auto &event = result.replayEvent;
      recordPreparationLaneEvent(event.action, event.lane,
                                 event.songTimeMicros);
    }
    return result.note;
  }
  processLegacyPendingReleases(gameplayTimeMicros);
  const bool lr2 = rulesetPolicyBuild.policy->judge.rules().ruleset ==
                   GameplayRuleset::LR2;
  if (lr2) {
    const auto physical = lanePressed.find(lane);
    const bool previousPressed = physical != lanePressed.end() && physical->second;
    if (physical != lanePressed.end()) physical->second = isBackSpin;
    const auto judgedTime = getJudgementTimeMicros(gameplayTimeMicros, inputDelay);
    if (judgedTime > lastHellChargeGaugeUpdateMicros) {
      updateHellChargeGauge(judgedTime);
    }
    if (physical != lanePressed.end()) physical->second = previousPressed;
  }
  const auto result =
      laneInputController->releaseLane(lane, inputContext, isBackSpin);
  updateLaneStateText();
  for (const auto &transaction : result.transactions) {
    if (transaction.gainNote != nullptr && !options.autoKeySound && !isReplayPlayback())
      context.jukebox.setKeysoundVoiceGain(
          reinterpret_cast<std::uintptr_t>(transaction.gainNote), transaction.keysoundGain);
    if (transaction.keySoundNote != nullptr &&
        transaction.keySoundNote->Wav != bms_parser::Parser::NoWav &&
        !options.autoKeySound && !isReplayPlayback()) {
      context.jukebox.playKeySound(transaction.keySoundNote->Wav,
          reinterpret_cast<std::uintptr_t>(transaction.keySoundNote));
    }
    if (transaction.hasJudge) {
      const long long eventSongTimeMicros =
          transaction.hasReplayEvent ? transaction.replayEvent.songTimeMicros
                                     : inputContext.songTimeMicros;
      onJudge(transaction.judge, judgeEventClock(eventSongTimeMicros),
              shouldRecordInputTiming(options), transaction.note,
              transaction.hasReplayEvent ? transaction.replayEvent.lane : lane);
    }
    if (transaction.hasReplayEvent) {
      const auto &event = transaction.replayEvent;
      appendReplayEvent(event.action, event.lane, event.note,
                        event.songTimeMicros, event.judgeTimeMicros,
                        event.judge, !lr2, isBackSpin);
    }
  }
  if (lr2) (void)finishIfGaugeFailed();
  return result.note;
}
void GamePlayScene::processLegacyPendingReleases(long long time) {
  if (laneInputController == nullptr || isReplayPlayback()) return;
  for (const auto &transaction : laneInputController->advancePendingReleases(time)) {
    if (!options.autoKeySound) {
      if (transaction.gainNote != nullptr)
        context.jukebox.setKeysoundVoiceGain(
            reinterpret_cast<std::uintptr_t>(transaction.gainNote), transaction.keysoundGain);
      if (transaction.keySoundNote != nullptr && transaction.keySoundNote->Wav != bms_parser::Parser::NoWav)
        context.jukebox.playKeySound(transaction.keySoundNote->Wav,
            reinterpret_cast<std::uintptr_t>(transaction.keySoundNote));
    }
    onJudge(transaction.judge, judgeEventClock(time), false, transaction.note);
    const auto &event = transaction.replayEvent;
    appendReplayEvent(event.action, event.lane, event.note,
                      event.songTimeMicros, event.judgeTimeMicros, event.judge);
  }
}

void GamePlayScene::checkPassedTimeline(long long time) {
  processLegacyPendingReleases(time);
  const auto &measures = chart->Measures;
  if (state == nullptr || backgroundGaugeFailurePending) {
    return;
  }
  const long long visualEventMicros = getVisualTimeMicros(time);
  const PlayfieldJudgeEventClock eventClock = judgeEventClock(time);
  const long long judgedTime = getJudgementTimeMicros(time);
  const long long poorCutoff = judgedTime - latePoorTiming;
  const bool replayPlayback = isReplayPlayback();
  // A classic LN finishes through JudgeManager's held pair pointer even when
  // its tail was overwritten in the lane. CN/HCN autoplay still follows only
  // active lane slots, so do not synthesize their detached tail events here.
  for (const auto &owned : chart->DetachedNotes) {
    if (backgroundGaugeFailurePending) return;
    auto *tail = dynamic_cast<bms_parser::LongNote *>(owned.get());
    if (tail == nullptr || !tail->IsTail() || !tail->IsHolding || tail->IsPlayed ||
        tail->Timeline == nullptr || tail->Timeline->Timing > judgedTime ||
        !effectiveLongNoteIsClassic(tail, chart, options.longNoteMode)) continue;
    tail->Release(judgedTime);
    if (tail->Wav != bms_parser::Parser::NoWav && !options.autoKeySound &&
        !replayPlayback) {
      context.jukebox.playKeySound(tail->Wav,
          reinterpret_cast<std::uintptr_t>(tail));
    }
    const auto judgeResult = judgeClassicLongNoteRelease(
        rulesetPolicyBuild.policy->judge, chart->Meta, options.longNoteMode,
        tail, judgedTime);
    onJudge(judgeResult, eventClock, false, tail);
    appendReplayEvent(ReplayEventAction::Release, tail->Lane, tail,
                      time, judgedTime, judgeResult, true, false, true);
  }
  for (size_t i = state->passedMeasureCount; i < measures.size(); i++) {
    const bool isFirstMeasure = i == state->passedMeasureCount;
    const auto &measure = measures[i];
    for (size_t j = isFirstMeasure ? state->passedTimelineCount : 0;
         j < measure->TimeLines.size(); j++) {
      if (backgroundGaugeFailurePending) return;
      const auto &timeline = measure->TimeLines[j];
      if (timeline->Timing <= judgedTime) {
        applyTimelineBpm(timeline);
      }
      if (timeline->Timing < poorCutoff) {
        if (isFirstMeasure) {
          state->passedTimelineCount++;
        }
        if (replayPlayback) {
          for (const auto &note : timeline->Notes) {
            if (note != nullptr && note->IsLandmineNote()) {
              expireGimmickNote(note, judgedTime);
            }
          }
          for (const auto &note : timeline->LandmineNotes) {
            expireGimmickNote(note, judgedTime);
          }
          continue;
        }
        // make remaining notes POOR
        for (const auto &note : timeline->Notes) {
          if (backgroundGaugeFailurePending) return;
          if (note == nullptr) {
            continue;
          }
          if (note->IsPlayed) {
            continue;
          }
          if (note->IsLandmineNote()) {
            expireGimmickNote(note, judgedTime);
            continue;
          }
          if (note->IsLongNote()) {
            const auto &longNote = static_cast<bms_parser::LongNote *>(note);
            if (effectiveLongNoteIsCharge(longNote, chart,
                                          options.longNoteMode)) {
              const auto poorResult =
                  JudgeResult(Poor, judgedTime - timeline->Timing);
              if (!longNote->IsTail()) {
                markLongNoteMissed(longNote, judgedTime);
                if (laneInputController != nullptr && !options.autoKeySound) {
                  const auto audio = laneInputController->onMissedNote(longNote, judgedTime);
                  if (audio.gainNote != nullptr)
                    context.jukebox.setKeysoundVoiceGain(
                        reinterpret_cast<std::uintptr_t>(audio.gainNote), audio.keysoundGain);
                }
                onJudge(poorResult, eventClock, false, note);
                appendReplayEvent(ReplayEventAction::Miss, note->Lane, note,
                                  time, judgedTime, poorResult);
                if (backgroundGaugeFailurePending) return;
                if (longNote->Tail != nullptr && !longNote->Tail->IsPlayed) {
                  markLongNoteMissed(longNote->Tail, judgedTime,
                                     !longNoteTailJudgedBeforeTiming(
                                         longNote->Tail, judgedTime));
                  onJudge(poorResult, eventClock, false, longNote->Tail);
                  appendReplayEvent(ReplayEventAction::Miss,
                                    longNote->Tail->Lane, longNote->Tail, time,
                                    judgedTime, poorResult);
                }
                continue;
              }

              markLongNoteMissed(longNote, judgedTime);
              if (longNote->Head != nullptr) {
                longNote->Head->IsHolding = false;
              }
              onJudge(poorResult, eventClock, false, note);
              appendReplayEvent(ReplayEventAction::Miss, note->Lane, note, time,
                                judgedTime, poorResult);
              continue;
            } else if (longNote->IsTail()) {
              if (laneInputController != nullptr) laneInputController->resolveQuickRetryNote(longNote);
              markLongNoteMissed(longNote, judgedTime);
              continue;
            } else {
              markLongNoteMissed(longNote, judgedTime);
              if (longNote->Tail != nullptr && !longNote->Tail->IsPlayed) {
                markLongNoteMissed(longNote->Tail, judgedTime, false);
              }
            }
          }
          const auto poorResult =
              JudgeResult(Poor, judgedTime - timeline->Timing);
          onJudge(poorResult, eventClock, false, note);
          appendReplayEvent(ReplayEventAction::Miss, note->Lane, note, time,
                            judgedTime, poorResult);
        }
        for (const auto &note : timeline->LandmineNotes) {
          if (backgroundGaugeFailurePending) return;
          if (note == nullptr || note->IsDead) {
            continue;
          }
          expireGimmickNote(note, judgedTime);
        }
      } else if (timeline->Timing <= judgedTime) {
        // auto-release long notes
        for (const auto &note : timeline->Notes) {
          if (backgroundGaugeFailurePending) return;
          if (note == nullptr) {
            continue;
          }
          if (note->IsPlayed) {
            continue;
          }
          if (note->IsLandmineNote()) {
            auto *landmine = static_cast<bms_parser::LandmineNote *>(note);
            if (!replayPlayback && laneIsPressed(lanePressed, note->Lane)) {
              detonateLandmine(landmine, time, judgedTime);
            } else {
              expireGimmickNote(landmine, judgedTime);
            }
            continue;
          }
          if (note->IsLongNote()) {
            const auto &longNote = static_cast<bms_parser::LongNote *>(note);
            if (longNote->IsTail()) {
              const bool chargeLongNote = effectiveLongNoteIsCharge(
                  longNote, chart, options.longNoteMode);
              if (!longNote->IsHolding && !(chargeLongNote && options.autoPlay)) {
                continue;
              }
              if (chargeLongNote && !options.autoPlay) {
                continue;
              }
              longNote->Release(judgedTime);
              if (longNote->Wav != bms_parser::Parser::NoWav &&
                  !options.autoKeySound && !replayPlayback) {
                context.jukebox.playKeySound(longNote->Wav,
          reinterpret_cast<std::uintptr_t>(longNote));
              }
              const auto judgeResult =
                  chargeLongNote
                      ? gameplay::normalizeLongNoteReleaseJudge(
                            rulesetPolicyBuild.policy->judge.judgeAt(
                                gameplay::judgeRoleFor(longNote, chart->Meta,
                                    options.longNoteMode),
                                longNote->Timeline->Timing, judgedTime))
                      : judgeClassicLongNoteRelease(
                            rulesetPolicyBuild.policy->judge, chart->Meta,
                            options.longNoteMode, longNote, judgedTime);
              onJudge(judgeResult, eventClock, false, note);
              appendReplayEvent(ReplayEventAction::Release, note->Lane, note,
                                time, judgedTime, judgeResult, true, false, !chargeLongNote);
              if (options.autoPlay) {
                presentationEventFanout->onLaneReleased(note->Lane,
                                                         visualEventMicros);
              }
              continue;
            }
          }
          if (replayPlayback) {
            continue;
          }
          if (options.autoPlay) // NormalNote or LongNote's head
          {
            const JudgeResult judgeResult =
                pressNote(note, judgedTime, nullptr, time);
            presentationEventFanout->onLanePressed(note->Lane, judgeResult,
                                                    visualEventMicros);
            if (!note->IsLongNote()) {
              presentationEventFanout->onLaneReleased(note->Lane,
                                                       visualEventMicros);
            }
          }
        }
        for (const auto &note : timeline->LandmineNotes) {
          if (backgroundGaugeFailurePending) return;
          if (note == nullptr || note->IsDead) {
            continue;
          }
          if (!replayPlayback && laneIsPressed(lanePressed, note->Lane)) {
            detonateLandmine(note, time, judgedTime);
          } else {
            expireGimmickNote(note, judgedTime);
          }
        }
      } else {
        return;
      }
    }
    if (backgroundGaugeFailurePending) return;
    if (state->passedTimelineCount == measure->TimeLines.size() &&
        isFirstMeasure) {
      state->passedMeasureCount++;
      state->passedTimelineCount = 0;
    }
  }
}

void GamePlayScene::buildReplayNoteLookup() {
  replayNoteLookup.clear();
  if (!isReplayPlayback()) {
    return;
  }

  for (const auto &measure : chart->Measures) {
    for (const auto &timeline : measure->TimeLines) {
      for (const auto &note : timeline->Notes) {
        if (note == nullptr) {
          continue;
        }
        replayNoteLookup[replay_note::key(note->Lane, timeline->Timing)] =
            note;
      }
      for (const auto &note : timeline->LandmineNotes) {
        if (note == nullptr) {
          continue;
        }
        replayNoteLookup[replay_note::key(note->Lane, timeline->Timing)] =
            note;
      }
    }
  }
}

bms_parser::Note *
GamePlayScene::findReplayNote(const ReplayEvent &event) const {
  const auto range = practiceNoteRange();
  if (event.noteTimeMicros < 0 ||
      (range.has_value() && !range->contains(event.noteTimeMicros))) {
    return nullptr;
  }
  const auto it =
      replayNoteLookup.find(replay_note::key(event.lane, event.noteTimeMicros));
  return it == replayNoteLookup.end() ? nullptr : it->second;
}

void GamePlayScene::processReplayEvents(long long gameplayTimeMicros) {
  if (!isReplayPlayback() || options.replayData == nullptr) {
    return;
  }

  const auto &events = options.replayData->events;
  while (!backgroundGaugeFailurePending && replayEventCursor < events.size() &&
         events[replayEventCursor].songTimeMicros <= gameplayTimeMicros) {
    if (practiceReplayEventAllowed(events[replayEventCursor])) {
      applyReplayEvent(events[replayEventCursor],
                       getVisualTimeMicros(
                           events[replayEventCursor].songTimeMicros));
    }
    replayEventCursor++;
  }
  if (!advancingGameplayInBackground &&
      options.replayData->abortedAtSongTimeMicros.has_value() &&
      gameplayTimeMicros >= *options.replayData->abortedAtSongTimeMicros) {
    abortPlayFromStartSelectControl();
  }
}

void GamePlayScene::processReplayLaneCoverEvents(long long gameplayTimeMicros) {
  if (!isReplayPlayback() || options.replayData == nullptr) {
    return;
  }

  const auto &events = options.replayData->laneCoverEvents;
  while (replayLaneCoverCursor < events.size() &&
         events[replayLaneCoverCursor].songTimeMicros <= gameplayTimeMicros) {
    if (practiceInputAllowed(events[replayLaneCoverCursor].songTimeMicros)) {
      applyReplayLaneCoverEvent(events[replayLaneCoverCursor]);
    }
    replayLaneCoverCursor++;
  }
}

void GamePlayScene::applyReplayLaneCoverEvent(
    const ReplayLaneCoverEvent &event) {
  if (courseNoSpeed()) {
    return;
  }
  playfieldLaneCoverPercent = event.noteStartPositionPercent;
  playfieldLaneCoverEnabled = event.laneCoverEnabled;
  if (event.coverState) {
    playfieldLaneCoverPercent = event.coverState->laneCoverPercent;
    playfieldLiftEnabled = event.coverState->liftEnabled;
    playfieldLiftRatio = event.coverState->liftRatio;
    playfieldHiddenEnabled = event.coverState->hiddenEnabled;
    playfieldHiddenRatio = event.coverState->hiddenRatio;
  }
  if (event.changeKind == ReplayLaneCoverChangeKind::Enabled) {
    playfieldHispeedState->setLaneCoverEnabled(event.laneCoverEnabled);
  } else if (event.changeKind == ReplayLaneCoverChangeKind::Value) {
    playfieldHispeedState->setLaneCover(playfieldLaneCoverPercent,
                                        noteDisplayBpmAtGameplayTime(
                                            event.songTimeMicros),
                                        event.resetVisibleTimeReference);
  } else if (event.resetVisibleTimeReference) {
    playfieldHispeedState->resetHispeed(noteDisplayBpmAtGameplayTime(event.songTimeMicros));
  }
  playfieldLaneCoverResetPending = false;
  refreshRuntimePresentationConfiguration();
}

void GamePlayScene::applyReplayEvent(const ReplayEvent &event,
                                     long long visualTimeMicros) {
  if (backgroundGaugeFailurePending || state == nullptr ||
      !state->isPlaying || state->isEnding ||
      !practiceReplayEventAllowed(event)) {
    return;
  }

  const JudgeResult recordedJudge(event.judgement, event.diffMicros);
  const PlayfieldJudgeEventClock eventClock{
      .songTimeMicros = event.songTimeMicros,
      .visualTimeMicros = visualTimeMicros,
      .bgaTimeMicros = event.songTimeMicros,
  };
  switch (event.action) {
  case ReplayEventAction::MultiBad:
    if (auto *note = findReplayNote(event);
        note != nullptr && event.judgement != None) {
      note->Play(event.judgeTimeMicros);
      if (auto *longNote = dynamic_cast<bms_parser::LongNote *>(note);
          longNote != nullptr && !longNote->IsTail() &&
          longNote->Tail != nullptr && !longNote->Tail->IsPlayed) {
        longNote->Tail->Play(event.judgeTimeMicros);
      }
      onJudge(recordedJudge, eventClock, true, note, event.lane);
      applyReplayGauge(event);
    }
    break;
  case ReplayEventAction::Press: {
    const bool pressed = event.audioLanePressed.value_or(true);
    if (auto pressedIt = lanePressed.find(event.lane);
        pressedIt != lanePressed.end()) {
      pressedIt->second = pressed;
    }
    updateLaneStateText();

    if (auto *note = findReplayNote(event);
        note != nullptr && event.judgement != None) {
      const auto previousSamples = state->gaugeHistory.size();
      pressNote(note, event.judgeTimeMicros, &recordedJudge,
                event.songTimeMicros, false);
      // A classic head starts a hold without committing a gauge judgment.
      applyReplayGauge(event, state->gaugeHistory.size() != previousSamples);
    }
    if (pressed)
      presentationEventFanout->onLanePressed(event.lane, recordedJudge, visualTimeMicros);
    else
      presentationEventFanout->onLaneReleased(event.lane, visualTimeMicros);
    break;
  }
  case ReplayEventAction::Release: {
    const bool pressed = event.audioLanePressed.value_or(false);
    if (auto pressedIt = lanePressed.find(event.lane);
        pressedIt != lanePressed.end()) {
      pressedIt->second = pressed;
    }
    updateLaneStateText();
    if (!pressed)
      presentationEventFanout->onLaneReleased(event.lane, visualTimeMicros);

    if (auto *note = findReplayNote(event);
        note != nullptr && event.judgement != None) {
      releaseNote(note, event.judgeTimeMicros, &recordedJudge,
                  event.songTimeMicros, false);
      applyReplayGauge(event);
    }
    break;
  }
  case ReplayEventAction::Miss: {
    auto *note = findReplayNote(event);
    markReplayMissedNote(note, event.judgeTimeMicros);
    if (event.judgement != None) {
      onJudge(recordedJudge, eventClock, false, note, event.lane);
      applyReplayGauge(event);
    } else {
      // PMS can resolve an earlier nonvanishing BAD without scoring again.
      ++state->stagePassedNotes;
      playfieldVisualStateStore->observeCompletionProgress(state->stagePassedNotes,
                                                           visualTimeMicros);
    }
    break;
  }
  case ReplayEventAction::Mine:
    if (auto *note = findReplayNote(event); note != nullptr) {
      if (auto *mine = dynamic_cast<bms_parser::LandmineNote *>(note))
        state->applyGaugeDelta(-mine->Damage);
      note->IsPlayed = true;
      expireGimmickNote(note, event.judgeTimeMicros);
    }
    applyReplayGauge(event);
    break;
  case ReplayEventAction::Gauge:
    if (event.judgement == Great || event.judgement == Bad) {
      state->applyGaugeJudgementRate(event.judgement, 0.5f);
    } else {
      state->gaugeHistory.push_back(event.gauge);
    }
    applyReplayGauge(event);
    break;
  }
  if (event.action != ReplayEventAction::MultiBad && !event.continuesJudgementUpdate) {
    (void)finishIfGaugeFailed();
  }
}

void GamePlayScene::applyReplayGauge(const ReplayEvent &event,
                                     bool synchronizeHistory) {
  if (backgroundGaugeFailurePending || !isReplayPlayback() || state == nullptr) {
    return;
  }

  state->gaugeType = event.gaugeType;
  state->currentGauge = event.gauge;
  const int gaugeIndex = gaugeTypeIndex(event.gaugeType);
  if (gaugeIndex >= 0 &&
      gaugeIndex < static_cast<int>(state->gaugeValues.size())) {
    state->gaugeValues[gaugeIndex] = event.gauge;
    if (gaugeIsSurvival(event.gaugeType, state->gaugeProfile) &&
        event.gauge <= 0.0f) {
      state->gaugeSurvivalFailed[gaugeIndex] = true;
    }
  }
  if (synchronizeHistory) {
    if (!state->gaugeHistory.empty()) state->gaugeHistory.back() = event.gauge;
    auto &typedHistory = state->gaugeHistoryFor(event.gaugeType);
    if (!typedHistory.empty())
      typedHistory.back() = event.gauge;
    else
      typedHistory.push_back(event.gauge);
  }
  updateSkinGameplayGraph(event.songTimeMicros);
  updateGaugeStatusText();
}

void GamePlayScene::resetHellChargeGaugeTracking(long long gameplayTimeMicros) {
  hellChargeGaugeBalanceMicros.clear();
  initialHellChargeGaugeUpdateMicros = gameplayTimeMicros;
  lastHellChargeGaugeUpdateMicros = gameplayTimeMicros;
}

void GamePlayScene::updateHellChargeGauge(long long gameplayTimeMicros) {
  if (backgroundGaugeFailurePending) return;
  if (state == nullptr || chart == nullptr || isReplayPlayback()) {
    lastHellChargeGaugeUpdateMicros = gameplayTimeMicros;
    return;
  }

  const long long previousTime = lastHellChargeGaugeUpdateMicros;
  const bool lr2 = rulesetPolicyBuild.policy->judge.rules().ruleset ==
                   GameplayRuleset::LR2;
  if (gameplayTimeMicros < previousTime ||
      (!lr2 && gameplayTimeMicros == previousTime)) {
    return;
  }
  lastHellChargeGaugeUpdateMicros = gameplayTimeMicros;

  if (laneInputController != nullptr && !options.autoKeySound && !options.autoPlay) {
    for (const auto &audio : laneInputController->advanceHellChargeVoices(gameplayTimeMicros))
      context.jukebox.setKeysoundVoiceGain(
          reinterpret_cast<std::uintptr_t>(audio.gainNote), audio.keysoundGain);
  }

  const auto applyGaugeTick = [&](Judgement judgement) {
    state->applyGaugeJudgementRate(judgement, 0.5f);
    updateGaugeStatusText();
    appendReplayEvent(ReplayEventAction::Gauge, -1, nullptr, gameplayTimeMicros,
                      gameplayTimeMicros, JudgeResult(judgement, 0), !lr2);
    return state->isEnding || backgroundGaugeFailurePending;
  };
  std::vector<bms_parser::LongNote *> activeHellChargeNotes;
  for (const auto *measure : chart->Measures) {
    if (measure == nullptr) {
      continue;
    }
    for (const auto *timeline : measure->TimeLines) {
      if (timeline == nullptr) {
        continue;
      }
      for (auto *note : timeline->Notes) {
        if (note == nullptr || !note->IsLongNote()) {
          continue;
        }
        auto *longNote = static_cast<bms_parser::LongNote *>(note);
        if (longNote->IsTail() || longNote->Tail == nullptr ||
            longNote->Timeline == nullptr ||
            longNote->Tail->Timeline == nullptr ||
            !effectiveLongNoteIsHellCharge(longNote, chart,
                                           options.longNoteMode)) {
          continue;
        }

        const auto updateRetryRecovery = makeScopeExit([&] {
          updateQuickRetryHellCharge(longNote, gameplayTimeMicros);
        });
        const long long headTime = longNote->Timeline->Timing;
        const long long tailTime = longNote->Tail->Timeline->Timing;
        const bool tailJudgedBeforeTiming =
            longNote->Tail->IsPlayed && longNote->Tail->PlayedTime < tailTime;
        if (lr2) {
          // The reference clears the passing HCN at its tail before ticking,
          // and starts counting only after its head has been judged.
          if (headTime <= initialHellChargeGaugeUpdateMicros ||
              tailTime <= headTime || gameplayTimeMicros < headTime ||
              gameplayTimeMicros >= tailTime || !longNote->IsPlayed) {
            continue;
          }
          activeHellChargeNotes.push_back(longNote);
          continue;
        }
        if (tailTime <= headTime || gameplayTimeMicros <= headTime ||
            previousTime >= tailTime ||
            (longNote->Tail->IsDead && !tailJudgedBeforeTiming)) {
          continue;
        }

        const long long activeStart = std::max(previousTime, headTime);
        const long long activeEnd = std::min(gameplayTimeMicros, tailTime);
        const long long activeDelta = activeEnd - activeStart;
        if (activeDelta <= 0) {
          continue;
        }

        activeHellChargeNotes.push_back(longNote);
        long long &balance = hellChargeGaugeBalanceMicros[longNote];
        const bool gaining = longNote->IsHolding ||
                             laneIsPressed(lanePressed, longNote->Lane) ||
                             options.autoPlay;
        balance += gaining ? activeDelta : -activeDelta;
        while (balance > kHellChargeGaugeTickMicros) {
          balance -= kHellChargeGaugeTickMicros;
          if (applyGaugeTick(Great)) {
            return;
          }
        }
        while (balance < -kHellChargeGaugeTickMicros) {
          balance += kHellChargeGaugeTickMicros;
          if (applyGaugeTick(Bad)) {
            return;
          }
        }
      }
    }
  }

  if (lr2) {
    std::ranges::sort(activeHellChargeNotes, {},
                       [](const auto *note) { return note->Lane; });
    for (auto *longNote : activeHellChargeNotes) {
      const auto updateRetryRecovery = makeScopeExit([&] {
        updateQuickRetryHellCharge(longNote, gameplayTimeMicros);
      });
      long long &balance = hellChargeGaugeBalanceMicros[longNote];
      const bool gaining =
          laneIsPressed(lanePressed, longNote->Lane) || options.autoPlay ||
          (laneInputController != nullptr &&
           laneInputController->chargeTailJudgedSuccessfully(longNote->Tail));
      const long long delta = gameplayTimeMicros - previousTime;
      balance += gaining ? delta : -delta;
      if (gaining && balance > kHellChargeGaugeTickMicros) {
        balance -= kHellChargeGaugeTickMicros;
        if (applyGaugeTick(Great)) return;
      } else if (!gaining && balance < -kHellChargeGaugeTickMicros) {
        balance += kHellChargeGaugeTickMicros;
        if (applyGaugeTick(Bad)) return;
      }
    }
  }

  for (auto it = hellChargeGaugeBalanceMicros.begin();
       it != hellChargeGaugeBalanceMicros.end();) {
    if (std::find(activeHellChargeNotes.begin(), activeHellChargeNotes.end(),
                  it->first) == activeHellChargeNotes.end()) {
      it = hellChargeGaugeBalanceMicros.erase(it);
    } else {
      ++it;
    }
  }
}

void GamePlayScene::detonateLandmine(bms_parser::LandmineNote *note,
                                     long long songTimeMicros,
                                     long long judgeTimeMicros) {
  if (backgroundGaugeFailurePending || note == nullptr || note->IsDead) {
    return;
  }

  note->IsPlayed = true;
  note->IsDead = true;
  note->PlayedTime = judgeTimeMicros;

  if (note->Wav != bms_parser::Parser::NoWav && !options.autoKeySound &&
      !isReplayPlayback()) {
    context.jukebox.playKeySound(note->Wav,
          reinterpret_cast<std::uintptr_t>(note));
  }

  if (state != nullptr) {
    if (!realtimeGameplayAuthorityActive() && !isReplayPlayback()) {
      // A fresh worker cannot inherit already committed fallback mine state.
      realtimeGameplayAuthorityWaitingForSkinGeometry = false;
    }
    if (!realtimeGameplayAuthorityActive() && !isReplayPlayback() &&
        attemptProvenance.eligibility == ScoreEligibility::Verified) {
      attemptProvenance.eligibility = ScoreEligibility::Modified;
      recordedReplay.provenance = attemptProvenance;
      analyticsReplay.provenance = attemptProvenance;
    }
    state->applyGaugeDelta(-note->Damage);
    updateGaugeStatusText();
  }
  appendReplayEvent(ReplayEventAction::Mine, note->Lane, note, songTimeMicros,
                    judgeTimeMicros, JudgeResult(None, 0));
}

void GamePlayScene::expireGimmickNote(bms_parser::Note *note,
                                      long long judgeTimeMicros) {
  if (note == nullptr || note->IsDead) {
    return;
  }

  note->IsDead = true;
  note->PlayedTime = judgeTimeMicros;
}

void GamePlayScene::onJudge(const JudgeResult &judgeResult,
                            PlayfieldJudgeEventClock clock,
                            bool recordTimingSample,
                            const bms_parser::Note *graphNote, int lane) {
  if (backgroundGaugeFailurePending || state == nullptr || state->isEnding) {
    return;
  }
  if (judgeResult.judgement != None && !realtimeGameplayAuthorityActive()) {
    // Keep one scoring engine once a judgement is committed. A fresh worker
    // would replace these counts without inheriting already judged notes.
    realtimeGameplayAuthorityWaitingForSkinGeometry = false;
  }
  if (gameplay::fallbackJudgementInvalidatesRanking(
          judgeResult.judgement, realtimeGameplayAuthorityActive(),
          isReplayPlayback()) &&
      attemptProvenance.eligibility == ScoreEligibility::Verified) {
    // Defer invalidation until fallback scoring actually occurs: mobile input may
    // obtain its touch layout and start the worker after the first skin frame.
    attemptProvenance.eligibility = ScoreEligibility::Modified;
    recordedReplay.provenance = attemptProvenance;
    analyticsReplay.provenance = attemptProvenance;
  }
  std::optional<bool> replayVanishes;
  if (isReplayPlayback() && judgeResult.judgement == Bad && rulesetPolicyBuild.built())
    replayVanishes = rulesetPolicyBuild.policy->judge.rules().vanishBad;
  if (const auto *longNote = dynamic_cast<const bms_parser::LongNote *>(graphNote)) {
    if (isReplayPlayback() && longNote->IsTail() && longNote->IsPlayed &&
        judgeResult.isNotePlayed()) replayVanishes = true;
    if (laneInputController != nullptr &&
        ((longNote->IsTail() && longNote->IsPlayed) ||
         (longNote->Tail != nullptr && longNote->Tail->IsPlayed)))
      laneInputController->resolveQuickRetryNote(longNote);
    updateQuickRetryHellCharge(longNote->IsTail() ? longNote->Head : longNote, clock.songTimeMicros);
  }
  const int previousCount = state->judgeCount[judgeResult.judgement];
  state->commitJudge(judgeResult, replayVanishes);
  recordSkinGameplayGraphJudge(graphNote, judgeResult, clock.songTimeMicros);
  const int judgementCount = previousCount + 1;
  presentationEventFanout->onLaneJudge(
      graphNote != nullptr ? graphNote->Lane : lane, judgeResult, state->combo,
      state->getScore(), clock, recordTimingSample &&
          shouldRecordInputTiming(options) &&
          !isClassicLongNoteTail(graphNote, chart, options.longNoteMode));
  playfieldVisualStateStore->observeCompletionProgress(state->stagePassedNotes,
                                                       clock.visualTimeMicros);
  const int adjustedNotesDisplayTimingMilliseconds =
      gameplay_timing::nextNotesDisplayTimingMilliseconds(
          context.settings.notesDisplayTimingMilliseconds,
          context.settings.notesDisplayTimingAutoAdjust,
          !isReplayPlayback() && !options.autoPlay, judgeResult.judgement,
          judgeResult.Diff);
  if (adjustedNotesDisplayTimingMilliseconds !=
      context.settings.notesDisplayTimingMilliseconds) {
    context.settings.notesDisplayTimingMilliseconds =
        adjustedNotesDisplayTimingMilliseconds;
    notesDisplayTimingSettingsDirty = true;
    if (!advancingGameplayInBackground) refreshRuntimePresentationConfiguration();
  }
  (void)judgementCount;
  // CurrentRhythmHUD->OnJudge(state);
  // UE_LOG(LogTemp, Warning, TEXT("Judge: %s, Combo: %d, Diff: %lld"),
  // *JudgeResult.ToString(), state->Combo, JudgeResult.Diff);

  updateGaugeStatusText();
  updatePacemakerStatus();
}

void GamePlayScene::appendReplayEvent(ReplayEventAction action, int lane,
                                      const bms_parser::Note *note,
                                      long long songTimeMicros,
                                      long long judgeTimeMicros,
                                      const JudgeResult &judgeResult,
                                      bool checkGaugeFailure, bool releaseByBackspin,
                                      bool releaseByHolding) {
  const auto capturePolicy = resultCapturePolicy();
  if (backgroundGaugeFailurePending || state == nullptr || state->isEnding) {
    return;
  }
  const auto range = practiceNoteRange();
  const bool withinPracticeRange =
      !range.has_value() || (range->contains(songTimeMicros) &&
                             (note == nullptr || range->contains(note)));
  if (withinPracticeRange &&
      (capturePolicy.recordReplay || capturePolicy.captureAnalytics)) {
    ReplayEvent event;
    event.action = action;
    event.lane = lane;
    event.noteTimeMicros = note != nullptr && note->Timeline != nullptr
                               ? note->Timeline->Timing
                               : -1;
    event.songTimeMicros = songTimeMicros;
    event.judgeTimeMicros = judgeTimeMicros;
    event.judgement = judgeResult.judgement;
    event.diffMicros = judgeResult.Diff;
    event.releaseByBackspin = releaseByBackspin;
    event.releaseByHolding = releaseByHolding;
    if (lane >= 0) event.audioLanePressed = laneIsPressed(lanePressed, lane) || releaseByBackspin;
    event.gauge = state->currentGauge;
    event.gaugeType = state->gaugeType;
    event.combo = state->combo;
    event.score = state->getScore();
    const bool representable = replay_note::hasActiveIdentity(note);
    if (capturePolicy.captureAnalytics) {
      analyticsReplay.consumerIdentityCompatible &= representable;
      analyticsReplay.events.push_back(event);
    }
    if (capturePolicy.recordReplay) {
      recordedReplay.consumerIdentityCompatible &= representable;
      recordedReplay.events.push_back(event);
    }
  }
  if (checkGaugeFailure && action != ReplayEventAction::MultiBad) {
    (void)finishIfGaugeFailed();
  }
}

void GamePlayScene::recordPreparationLaneEvent(ReplayEventAction action,
                                               int lane,
                                               long long songTimeMicros) {
  if (!shouldRecordReplay() || state == nullptr || state->isEnding) {
    return;
  }
  recordedReplay.events.push_back({
      .action = action,
      .lane = lane,
      .noteTimeMicros = -1,
      .songTimeMicros = songTimeMicros,
      .judgeTimeMicros = songTimeMicros,
      .judgement = None,
      .gauge = state->currentGauge,
      .gaugeType = state->gaugeType,
      .combo = state->combo,
      .score = state->getScore(),
  });
}

void GamePlayScene::appendReplayLaneCoverEvent(float noteStartPositionPercent,
                                               long long songTimeMicros,
                                               bool resetVisibleTimeReference,
                                               ReplayLaneCoverChangeKind
                                                   changeKind) {
  if (!shouldRecordReplay() || state == nullptr) {
    return;
  }
  if (!practiceInputAllowed(songTimeMicros)) {
    return;
  }

  ReplayLaneCoverEvent event;
  event.songTimeMicros = songTimeMicros;
  event.noteStartPositionPercent = std::clamp(
      static_cast<int>(std::lround(noteStartPositionPercent)), AppSettings::kMinNoteStartPositionPercent,
      AppSettings::kMaxNoteStartPositionPercent);
  event.laneCoverEnabled = playfieldLaneCoverEnabled;
  event.changeKind = changeKind;
  event.resetVisibleTimeReference = resetVisibleTimeReference;
  event.coverState = laneCoverState();
  recordedReplay.laneCoverEvents.push_back(event);
}

bool GamePlayScene::handleTouchInput(SDL_FingerID fingerIndex,
                                     ReplayTouchAction action,
                                     Vector3 normalizedLocation,
                                     std::uint64_t timestampMicros) {
  if (practiceMenuActive) return handlePracticeMenuTouch(fingerIndex, action, normalizedLocation);
  const auto songTimeMicros = timestampMicros != 0
      ? context.jukebox.audioRuntime().songTimeMicrosAtSteadyMicros(
            timestampMicros).value_or(context.jukebox.getTimeMicros())
      : context.jukebox.getTimeMicros();
  const long long gameplayTimeMicros = getGameplayTimeMicros(songTimeMicros);
  return handleTouchInputAtGameplayTime(fingerIndex, action, normalizedLocation,
                                        gameplayTimeMicros);
}

void GamePlayScene::publishTouchPoint(SDL_FingerID finger, ReplayTouchAction action,
                                      Vector3 point, long long gameplayTimeMicros) {
  if (playfieldVisualStateStore != nullptr) {
    playfieldVisualStateStore->setLiveTouchPoint(
        static_cast<long long>(finger), action, point.x, point.y, gameplayTimeMicros);
  }
  appendReplayTouchSample(finger, action, point, gameplayTimeMicros);
}

void GamePlayScene::drainTouchVisualization() {
  touchVisualization.drain([this](std::uint64_t ticket) {
    return realtimeGameplaySession ? realtimeGameplaySession->worker->touchPressResult(ticket)
                                   : gameplay::TouchPress::State::Rejected;
  }, [this](const replay::ReplayTouchSample &sample) {
    publishTouchPoint(static_cast<SDL_FingerID>(sample.fingerId),
                      static_cast<ReplayTouchAction>(sample.action),
                      Vector3(sample.x, sample.y, 0.0F), sample.songTimeMicros);
  });
}

bool GamePlayScene::handleTouchInputAtGameplayTime(
    SDL_FingerID fingerIndex, ReplayTouchAction action,
    Vector3 normalizedLocation, long long gameplayTimeMicros,
    bool allowBuiltInControl, gameplay::TouchPress press) {
  const auto recordPoint = [&] {
    if (context.settings.chatteringPreventionEnabled) {
      touchVisualization.push({modernTouchAction(action), static_cast<std::int64_t>(fingerIndex),
                               gameplayTimeMicros, normalizedLocation.x, normalizedLocation.y}, press);
    } else {
      publishTouchPoint(fingerIndex, action, normalizedLocation, gameplayTimeMicros);
    }
  };
  const bool activeFloatingDrag =
      floatingLaneCoverDragActive && fingerIndex == floatingLaneCoverFinger;
  if (action == ReplayTouchAction::Cancel) {
    // Cancellation closes an existing pointer stream even after gameplay
    // becomes paused, ends, or crosses a practice-input boundary.
    recordPoint();
    if (activeFloatingDrag) cancelLegacyFloatingLaneCoverTouch();
    return !allowBuiltInControl || activeFloatingDrag;
  }
  if (!practiceInputAllowed(gameplayTimeMicros)) {
    return false;
  }
  if (state == nullptr || !state->isPlaying || state->isEnding ||
      context.jukebox.isPaused()) {
    if (activeFloatingDrag && (action == ReplayTouchAction::Up ||
                               action == ReplayTouchAction::Cancel)) {
      floatingLaneCoverDragActive = false;
      floatingLaneCoverDragChanged = false;
      floatingLaneCoverFinger = -1;
      floatingLaneCoverDragOffsetY = 0.0f;
      persistFloatingLaneCoverSettings();
    }
    return activeFloatingDrag;
  }

  // The state store exists before ingress opens. Keep the first Down even
  // when it is drained before the first rendered gameplay frame.
  recordPoint();
  return !allowBuiltInControl ||
         handleFloatingLaneCoverInput(fingerIndex, action,
                                      normalizedLocation, gameplayTimeMicros);
}

bool GamePlayScene::handleFloatingLaneCoverInput(SDL_FingerID fingerIndex,
                                                 ReplayTouchAction action,
                                                 Vector3 normalizedLocation,
                                                 long long songTimeMicros) {
  if (!practiceInputAllowed(songTimeMicros) ||
      builtInPresentation == nullptr || presentation == nullptr ||
      presentation->activeMode() != PresentationMode::BuiltIn) {
    return false;
  }
  if (courseNoSpeed()) {
    return false;
  }

  const float renderX = normalizedLocation.x * rendering::render_width;
  const float renderY = normalizedLocation.y * rendering::render_height;
  const bool activeFinger =
      floatingLaneCoverDragActive && fingerIndex == floatingLaneCoverFinger;

  auto applyDrag = [&]() -> bool {
    const float previous = playfieldLaneCoverPercent;
    const int next = builtInPresentation->dragLaneCoverHandleTo(
        renderX, renderY, floatingLaneCoverDragOffsetY);
    context.settings.presentation().noteStartPositionPercent = next;
    playfieldLaneCoverPercent = next;
    if (next == previous) {
      return false;
    }
    playfieldHispeedState->setLaneCover(next,
                                        noteDisplayBpmAtGameplayTime(
                                            songTimeMicros),
                                        context.settings.hispeedAutoAdjust);
    playfieldLaneCoverResetPending = false;
    refreshRuntimePresentationConfiguration();
    floatingLaneCoverDragChanged = true;
    floatingLaneCoverSettingsDirty = true;
    appendReplayLaneCoverEvent(next, songTimeMicros,
                                context.settings.hispeedAutoAdjust,
                                ReplayLaneCoverChangeKind::Value);
    return true;
  };

  switch (action) {
  case ReplayTouchAction::Down:
    if (const auto grabOffset =
            builtInPresentation->laneCoverHandleGrabOffset(renderX, renderY);
        grabOffset.has_value()) {
      floatingLaneCoverDragActive = true;
      floatingLaneCoverDragChanged = false;
      floatingLaneCoverFinger = fingerIndex;
      floatingLaneCoverDragOffsetY = *grabOffset;
      return true;
    }
    return false;
  case ReplayTouchAction::Move:
    if (!activeFinger) {
      return false;
    }
    (void)applyDrag();
    return true;
  case ReplayTouchAction::Up:
  case ReplayTouchAction::Cancel:
    if (!activeFinger) {
      return false;
    }
    if (action == ReplayTouchAction::Up && floatingLaneCoverDragChanged) {
      (void)applyDrag();
    }
    floatingLaneCoverDragActive = false;
    floatingLaneCoverDragChanged = false;
    floatingLaneCoverFinger = -1;
    floatingLaneCoverDragOffsetY = 0.0f;
    persistFloatingLaneCoverSettings();
    return true;
  }

  return false;
}

void GamePlayScene::cancelLegacyFloatingLaneCoverTouch() {
  if (!floatingLaneCoverDragActive) {
    return;
  }
  floatingLaneCoverDragActive = false;
  floatingLaneCoverDragChanged = false;
  floatingLaneCoverFinger = -1;
  floatingLaneCoverDragOffsetY = 0.0F;
  persistFloatingLaneCoverSettings();
}

void GamePlayScene::persistFloatingLaneCoverSettings() {
  if (courseNoSpeed()) {
    floatingLaneCoverSettingsDirty = false;
    return;
  }
  if (!floatingLaneCoverSettingsDirty) {
    return;
  }
  context.settings.sanitize();
  if (!context.saveSettings()) {
    SDL_Log("Failed to save gameplay control settings");
    return;
  }
  floatingLaneCoverSettingsDirty = false;
}

void GamePlayScene::persistAutoAdjustedNotesDisplayTiming() {
  if (!notesDisplayTimingSettingsDirty) {
    return;
  }
  if (!context.saveSettings()) {
    SDL_Log("Failed to save auto-adjusted notes display timing");
    return;
  }
  notesDisplayTimingSettingsDirty = false;
}

void GamePlayScene::persistSkinAudioSettings() {
  if (!skinAudioSettingsDirty) {
    return;
  }
  if (!context.saveSettings()) {
    SDL_Log("Failed to save gameplay skin audio settings");
    return;
  }
  skinAudioSettingsDirty = false;
}

void GamePlayScene::appendReplayTouchSample(SDL_FingerID fingerIndex,
                                            ReplayTouchAction action,
                                            Vector3 normalizedLocation,
                                            long long songTimeMicros) {
  if (!shouldRecordReplay() || state == nullptr || !state->isPlaying ||
      state->isEnding || context.jukebox.isPaused() ||
      !practiceInputAllowed(songTimeMicros)) {
    return;
  }

  ReplayTouchSample sample;
  sample.action = action;
  sample.fingerId = static_cast<long long>(fingerIndex);
  sample.songTimeMicros = songTimeMicros;
  sample.x = std::clamp(normalizedLocation.x, 0.0f, 1.0f);
  sample.y = std::clamp(normalizedLocation.y, 0.0f, 1.0f);

  const auto lastIt = lastRecordedTouchSamples.find(sample.fingerId);
  if (action == ReplayTouchAction::Move &&
      lastIt != lastRecordedTouchSamples.end()) {
    const ReplayTouchSample &last = lastIt->second;
    const long long deltaMicros = sample.songTimeMicros - last.songTimeMicros;
    const float dx = sample.x - last.x;
    const float dy = sample.y - last.y;
    if (deltaMicros >= 0 && deltaMicros < kReplayTouchMoveMinIntervalMicros &&
        dx * dx + dy * dy <
            kReplayTouchMoveMinDistance * kReplayTouchMoveMinDistance) {
      return;
    }
  }

  recordedReplay.touchSamples.push_back(sample);
  if (action == ReplayTouchAction::Up || action == ReplayTouchAction::Cancel) {
    lastRecordedTouchSamples.erase(sample.fingerId);
  } else {
    lastRecordedTouchSamples[sample.fingerId] = sample;
  }
}

JudgeResult GamePlayScene::pressNote(bms_parser::Note *note,
                                     long long pressedTime,
                                     const JudgeResult *precomputedJudge,
                                     long long songTimeMicros,
                                     bool recordEvent) {
  if (backgroundGaugeFailurePending || !judge.allowsNote(note)) {
    return JudgeResult(None, 0);
  }
  if (note->Wav != bms_parser::Parser::NoWav && !options.autoKeySound &&
      !isReplayPlayback()) {
    context.jukebox.playKeySound(note->Wav,
          reinterpret_cast<std::uintptr_t>(note));
  }
  const long long eventSongTimeMicros =
      songTimeMicros >= 0 ? songTimeMicros : pressedTime;
  const JudgeResult judgeResult =
      precomputedJudge != nullptr
                                      ? *precomputedJudge
                                      : rulesetPolicyBuild.policy->judge.judgeAt(
                gameplay::judgeRoleFor(note, chart->Meta, options.longNoteMode),
                note->Timeline->Timing, pressedTime);
  if (judgeResult.judgement != None) {
    const bool recoverableBad = isReplayPlayback() && judgeResult.judgement == Bad &&
                                rulesetPolicyBuild.built() &&
                                !rulesetPolicyBuild.policy->judge.rules().vanishBad;
    if (judgeResult.isNotePlayed() && !recoverableBad) {
      if (note->IsLongNote()) {
        if (const auto &longNote = static_cast<bms_parser::LongNote *>(note);
            !longNote->IsTail()) {
          longNote->Press(pressedTime);
          if (laneInputController != nullptr &&
              (judgeResult.judgement != Bad || rulesetPolicyBuild.policy->judge.rules().vanishBad)) {
            laneInputController->rememberAcceptedLongHeadJudge(longNote, judgeResult);
          }
          const bool chargeLongNote =
              effectiveLongNoteIsCharge(longNote, chart, options.longNoteMode);
          if (chargeLongNote) {
            onJudge(judgeResult, judgeEventClock(eventSongTimeMicros),
                    shouldRecordInputTiming(options), note);
          } else if (shouldRecordInputTiming(options)) {
            presentationEventFanout->onTimingSample(
                judgeResult, judgeEventClock(eventSongTimeMicros));
          }
          if (recordEvent) {
            appendReplayEvent(ReplayEventAction::Press, note->Lane, note,
                              eventSongTimeMicros,
                              pressedTime, judgeResult);
          }
        }
        return judgeResult;
      }
      note->Press(pressedTime);
    }
    onJudge(judgeResult, judgeEventClock(eventSongTimeMicros),
            shouldRecordInputTiming(options), note);
    if (recordEvent) {
      appendReplayEvent(ReplayEventAction::Press, note->Lane, note,
                        eventSongTimeMicros,
                        pressedTime, judgeResult);
    }
  }
  return judgeResult;
}

JudgeResult GamePlayScene::releaseNote(bms_parser::Note *Note,
                                       long long ReleasedTime,
                                       const JudgeResult *precomputedJudge,
                                       long long songTimeMicros,
                                       bool recordEvent) {
  if (backgroundGaugeFailurePending || !judge.allowsNote(Note) || !Note->IsLongNote()) {
    return JudgeResult(None, 0);
  }
  const auto &LongNote = static_cast<bms_parser::LongNote *>(Note);
  if (!LongNote->IsTail()) {
    return JudgeResult(None, 0);
  }
  if (!LongNote->IsHolding) {
    return JudgeResult(None, 0);
  }
  LongNote->Release(ReleasedTime);
  const long long eventSongTimeMicros =
      songTimeMicros >= 0 ? songTimeMicros : ReleasedTime;
  const auto judgeResult =
      precomputedJudge != nullptr
                               ? *precomputedJudge
                               : rulesetPolicyBuild.policy->judge.judgeAt(
                gameplay::judgeRoleFor(LongNote, chart->Meta,
                                         options.longNoteMode),
                LongNote->Timeline->Timing, ReleasedTime);
  JudgeResult appliedJudge(None, 0);
  const bool chargeLongNote =
      effectiveLongNoteIsCharge(LongNote, chart, options.longNoteMode);
  if (precomputedJudge != nullptr) {
    appliedJudge = *precomputedJudge;
  } else {
    appliedJudge = chargeLongNote
            ? gameplay::normalizeLongNoteReleaseJudge(judgeResult)
            : judgeClassicLongNoteRelease(
                  rulesetPolicyBuild.policy->judge, chart->Meta,
                  options.longNoteMode, LongNote, ReleasedTime);
  }
  onJudge(appliedJudge, judgeEventClock(eventSongTimeMicros),
          shouldRecordInputTiming(options), Note);
  if (recordEvent) {
    appendReplayEvent(ReplayEventAction::Release, Note->Lane, Note,
                      eventSongTimeMicros,
                      ReleasedTime, appliedJudge);
  }
  return appliedJudge;
}

EventHandleResult GamePlayScene::handleEvents(SDL_Event &event) {
  if (event.type == SDL_EVENT_FINGER_CANCELED) {
    // Overflow recovery also retires captures in overlays hidden since Down.
    for (auto *view : views) view->notifyPointerEventConsumed(event);
  }
  std::optional<UiLogicalPoint> observedPointer;
  UiLogicalPoint point;
  if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which != SDL_TOUCH_MOUSEID) {
    rendering::screenToUi(event.motion.x * rendering::widthScale,
                          event.motion.y * rendering::heightScale, point.x, point.y);
    observedPointer = point;
  } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
             event.button.which != SDL_TOUCH_MOUSEID) {
    rendering::screenToUi(event.button.x * rendering::widthScale,
                          event.button.y * rendering::heightScale, point.x, point.y);
    observedPointer = point;
  } else if ((event.type == SDL_EVENT_FINGER_DOWN || event.type == SDL_EVENT_FINGER_MOTION) &&
             event.tfinger.touchID != SDL_MOUSE_TOUCHID) {
    rendering::normalizedToUi(event.tfinger.x, event.tfinger.y, point.x, point.y);
    observedPointer = point;
  }
  if (observedPointer) {
    if (presentation) presentation->setPointerPosition(*observedPointer);
  }

  if (guidedAccessReminderPending) {
    if ((event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) &&
        event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
      guidedAccessReminderBackground = true;
      guidedAccessReminder.interrupt();
      stopGuidedAccessChime();
      if (inputHandler != nullptr) inputHandler->discardPendingTouchEvents();
    }
    if ((event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) &&
        event.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
      guidedAccessReminderBackground = false;
      guidedAccessReminder.interrupt();
      if (inputHandler != nullptr) inputHandler->discardPendingTouchEvents();
    }
    if (!guidedAccessReminderBackground) {
      if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE) {
        returnFromGuidedAccessReminder();
      }
      if (guidedAccessReminderLayout != nullptr) {
        guidedAccessReminderLayout->handleEvents(event);
      }
    }
    return {};
  }
  if (playbackInitializationFailed) {
    Scene::handleEvents(event);
    return {};
  }
  if (handleSkinTextInputEvent(event)) {
    return {};
  }
  if (handleCoursePauseButtonEvent(event)) {
    return {};
  }

  if (practiceMenuActive && !(pauseLayout && pauseLayout->getVisible()) &&
      (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP)) {
    std::optional<practice::SkinMenuDirection> direction;
    switch (event.key.key) {
    case SDLK_UP: direction = practice::SkinMenuDirection::Up; break;
    case SDLK_DOWN: direction = practice::SkinMenuDirection::Down; break;
    case SDLK_LEFT: direction = practice::SkinMenuDirection::Left; break;
    case SDLK_RIGHT: direction = practice::SkinMenuDirection::Right; break;
    default: break;
    }
    if (direction) {
      practiceMenuInput.setDirectionPressed(*direction, event.type == SDL_EVENT_KEY_DOWN);
      return {};
    }
  }

  Scene::handleEvents(event);
  if (event.type == SDL_EVENT_MOUSE_WHEEL && !context.jukebox.isPaused() &&
      !practiceMenuActive && !(pauseLayout && pauseLayout->getVisible())) {
    adjustLaneCoverFromInput(sdl_pointer_event::verticalWheelScrollDelta(event.wheel, 0.5F));
  }
  if (event.type == SDL_EVENT_KEY_DOWN) {
    if (event.key.repeat == 0 && !pauseHandledByInputPipeline &&
        hasActiveKeyboardActionBinding(context.inputProfile,
            makeGameplayInputScopes(presentationKeyMode()), event.key.scancode,
            input::LogicalActionKind::Pause)) {
      togglePauseMenuFromInput();
    }
  }
  return {};
}
void GamePlayScene::updateLaneStateText() {
  if (advancingGameplayInBackground) return;
  if (laneStateText == nullptr) {
    return;
  }
  std::string str;
  for (auto &[lane, pressed] : lanePressed) {
    str += std::to_string(pressed) + "\n";
  }
  laneStateText->setText(str);
}

void GamePlayScene::updateGaugeStatusText() {
  // Gauge authority is captured atomically in PlayfieldAuthorityUpdate.
}
