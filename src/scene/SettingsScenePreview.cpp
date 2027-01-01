#include "../i18n/Localization.h"
#include "SettingsSceneShared.h"
#include "SettingsPreviewBga.h"
#include "SettingsScenePreviewAuthority.h"
#include "../library/ChartLibraryPlatform.h"
#include "../input/InputCaptureController.h"
#include "../input/RhythmInputHandler.h"
#include "../rendering/common.h"
#include "../GameplayKeyMode.h"
#include "play/BMSRenderer.h"
#include "play/JudgementTimingSample.h"
#include "play/GameplayCandidateSelection.h"
#include "play/RealtimeGameplayAuthorityPolicy.h"
#include "play/PlayfieldProjection.h"
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
#include "../ArchiveFile.h"
#include "GameplaySkinSettingsPresentation.h"
#include "play/GameplaySkinSessionFactory.h"
#include "play/PlayfieldPresentationCoordinator.h"
#include "../skin/beatoraja/LuaSkinApplicationAudioBackend.h"
#include "../skin/beatoraja/LuaSkinCurlHttpTransport.h"
#endif
#include "play/BeatorajaHiSpeedChart.h"
#include "play/PlayfieldChartVisualModel.h"
#include "play/PlayfieldVisualState.h"

using namespace settings_scene;

namespace {


PlayfieldPresentationConfig
previewPresentationConfiguration(const AppSettings &settings,
                                 const bms_parser::Chart &chart, int keyMode,
                                 built_in_notes::SharedModeStyles &noteStyles,
                                 judgement_indicator::SharedColorization &indicatorColors) {
  noteStyles = built_in_notes::snapshotModeStyles(
      settings.builtInNotesForKeyMode(keyMode), noteStyles);
  indicatorColors = judgement_indicator::snapshotColorization(
      settings.presentation().judgementIndicatorColorization, indicatorColors);
  const gameplay_hispeed::State hispeed(
      {.mode = gameplay_hispeed::fixModeFromEncoded(
           static_cast<int>(settings.hispeedFixMode)),
       .durationMilliseconds = settings.visibleTimeDurationMilliseconds,
       .hispeed = settings.gameplayHispeed,
       .margin = settings.hispeedMargin,
       .laneCoverPercent = settings.presentation().noteStartPositionPercent,
       .laneCoverEnabled = settings.presentation().laneCoverEnabled},
      gameplay_hispeed::summarizeChartBpm(chart));
  PlayfieldPresentationConfig configuration{
      .visibleTimeDurationMilliseconds =
          settings.visibleTimeDurationMilliseconds,
      .configuredHispeed = hispeed.hispeed(),
      .visibleTimeUseMilliseconds = settings.visibleTimeUseMilliseconds,
      .hispeedFixMode = settings.hispeedFixMode,
      .playAreaWidth = settings.playAreaWidthForKeyMode(keyMode),
      .orientation = settings.activePresentationOrientation(),
      .laneLength = settings.presentation().laneLength,
      .laneAngleDegrees = settings.presentation().laneAngleDegrees,
      .scratchLaneOnRight = settings.presentation().scratchLaneOnRight,
      .hideEmptyScratchLane = previewHidesEmptyScratchLane(settings, keyMode),
      .laneBeamsEnabled = true,
      .laneCoverHispeedFactor = 1.0F,
      .laneCoverEnabled = settings.presentation().laneCoverEnabled,
      .laneBeamLengthPercent = settings.presentation().laneBeamLengthPercent,
      .noteStartPositionPercent = settings.presentation().noteStartPositionPercent,
      .builtInNotes = noteStyles,
      .builtInJudgeLine = settings.builtInJudgeLineForKeyMode(keyMode),
      .builtInLane = settings.builtInLaneForKeyMode(keyMode),
      .laneBeamClockUsesRenderTime = true,
      .showInvisibleNotes = settings.showInvisibleNotes,
      .markProcessedNotes = settings.markProcessedNotes,
      .judgementIndicatorEnabled = settings.presentation().judgementIndicatorEnabled,
      .judgementIndicatorY = settings.presentation().judgementIndicatorY,
      .judgementIndicatorWidthScale =
          settings.presentation().judgementIndicatorWidthScale,
      .judgementIndicatorLineThicknessPercent = settings.presentation().judgementIndicatorLineThicknessPercent,
      .judgementIndicatorEventHeightPercent = settings.presentation().judgementIndicatorEventHeightPercent,
      .judgementIndicatorEventThicknessPercent = settings.presentation().judgementIndicatorEventThicknessPercent,
      .judgementIndicatorColorization = indicatorColors,
      .judgementIndicatorHudMode =
          settings.presentation().judgementIndicatorRenderMode ==
          AppSettings::JudgementIndicatorRenderMode::Hud2D,
      .judgementIndicatorRangeMilliseconds =
          settings.presentation().judgementIndicatorRangeMilliseconds,
      .keybombs = settings.keybombsForKeyMode(keyMode),
      .judgementTextVisibility = settings.presentation().judgementTextVisibility,
      .judgementTextY = settings.presentation().judgementTextY,
      .judgementTimingY = settings.presentation().judgementTimingY,
      .judgementTextSizePercent = settings.presentation().judgementTextSizePercent,
      .judgementTextBold = settings.presentation().judgementTextBold,
      .judgementComboSeparated = settings.presentation().judgementComboSeparated,
      .comboTextY = settings.presentation().comboTextY,
      .comboTextSizePercent = settings.presentation().comboTextSizePercent,
      .comboTextBold = settings.presentation().comboTextBold,
      .judgementTimingSizePercent = settings.presentation().judgementTimingSizePercent,
      .judgementTimingBold = settings.presentation().judgementTimingBold,
      .pacemakerDiffY = settings.presentation().pacemakerDiffY,
      .pacemakerDiffSizePercent = settings.presentation().pacemakerDiffSizePercent,
      .pacemakerDiffBold = settings.presentation().pacemakerDiffBold,
      .pacemakerDisplayMode = pacemaker::displayModeFromId(settings.pacemakerDisplayMode),
      .judgementCounterEnabled = settings.presentation().judgementCounterEnabled,
      .judgementCounterPosition = settings.presentation().judgementCounterPosition,
      .fastSlowCriteria = settings.presentation().judgementTimingFastSlowCriteria,
      .millisecondsCriteria =
          settings.presentation().judgementTimingMillisecondsCriteria,
      .gaugeBarPosition = settings.presentation().gaugeBarPosition,
      .touchVisualizationEnabled = settings.touchVisualizationEnabled,
      .replayGhostRenderingEnabled = false,
  };
  applyPreviewPlayerConfiguration(configuration, settings);
  return configuration;
}

std::vector<const bms_parser::Note *>
previewNoteSources(const bms_parser::Chart &chart) {
  std::vector<const bms_parser::Note *> result;
  for (const auto *measure : chart.Measures) {
    if (measure == nullptr) {
      continue;
    }
    for (const auto *timeline : measure->TimeLines) {
      if (timeline == nullptr) {
        continue;
      }
      for (const auto *note : timeline->Notes) {
        if (note != nullptr) {
          result.push_back(note);
        }
      }
      for (const auto *note : timeline->InvisibleNotes) {
        if (note != nullptr) {
          result.push_back(note);
        }
      }
      for (const auto *note : timeline->LandmineNotes) {
        if (note != nullptr) {
          result.push_back(note);
        }
      }
    }
  }
  return result;
}
} // namespace

SettingsScene::~SettingsScene() {
  stopCalibrationAudio();
  previewSkinStop.request_stop();
  context.profileSwitchBlockers.scene = nullptr;
  libraryTask.stopAndWait();
  archiveCacheMaintenance.stopAndWait();
  stopProfileArchiveWork();
  inputProfileReplacementRegistration.reset();
}

void SettingsScene::startLanePreview() {
  activeTab = SettingsTab::Lane;
  previewActive = true;
  if (context.requestImprovedFramePacing) context.requestImprovedFramePacing();
  previewPaused = false;
  previewPanelPage = 0;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  updateGameplaySkinSettingsController();
#endif
  resetPreviewSimulation();
  lastLayoutWidth = -1;
}

void SettingsScene::stopLanePreview() {
  if (calibrationActive) { finishCalibration(false); return; }
  previewActive = false;
  destroyPreviewInputHandler();
  destroyPreviewRenderer();
  lastLayoutWidth = -1;
}

bool SettingsScene::previewSkinReloadReady() const {
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (gameplaySkinSettingsController &&
      !skin::gameplaySkinPreviewCanReload(
          gameplaySkinSettingsController->snapshot(),
          !context.gameplaySkinLifecycle || context.gameplaySkinLifecycle->presentationReady()))
    return false;
#endif
  return true;
}

void SettingsScene::ensurePreviewRenderer() {
  // Profile edits are visible before their prepared activation is published.
  // Keep the current session until the matching activation can be acquired.
  if (!previewSkinReloadReady()) return;
  if (previewRendererDirty) {
    ui::invalidate();
    destroyPreviewRenderer();
    previewRendererDirty = false;
  }
  if (previewChart == nullptr) {
    previewChart = calibrationActive ? makeCalibrationChart(previewKeyMode, calibrationChartOptions)
                                     : makePreviewChart(previewKeyMode);
  }
  if (previewRenderer == nullptr && previewChart != nullptr) {
    ui::invalidate();
    previewChartVisualModel = std::make_unique<PlayfieldChartVisualModel>(
        buildPlayfieldChartVisualModel(*previewChart, 0));
    previewChartVisualModel->scratchlessSinglePlay = previewKeyMode < 0;
    previewVisualStateStore = std::make_unique<PlayfieldVisualStateStore>(
        *previewChartVisualModel);
    previewVisualStateStore->setSceneStartMicros(0);
    previewVisualStateStore->setPlayStartMicros(0);
    previewVisualNoteSources = previewNoteSources(*previewChart);
    if (previewVisualNoteSources.size() !=
        previewChartVisualModel->notes.size()) {
      previewVisualNoteSources.clear();
    }
    Judge previewJudge(previewChart->Meta.Rank);
    auto builtIn = std::make_unique<BMSRenderer>(
        previewChart.get(), previewJudge.timingWindows,
        context.settings.visibleTimeDurationMilliseconds, true);
    previewRenderer = builtIn.get();
    previewProjection = std::make_unique<PlayfieldProjection>();
    previewBga = std::make_unique<PreviewBga>(context.jukebox, context.settings);
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    previewPresentation = std::make_unique<PlayfieldPresentationCoordinator>(
        PlayfieldPresentationCoordinatorDependencies{
            .builtIn = std::move(builtIn), .skin = {}, .bga = *previewBga});
#else
    previewPresentation = std::move(builtIn);
#endif
    syncPreviewPresentationConfiguration();
    previewPresentationEvents =
        std::make_unique<PlayfieldPresentationEventFanout>(
            *previewVisualStateStore, *previewPresentation);
    resetPreviewHudSample();
    capturePreviewVisualState();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
    previewSkinStop = std::stop_source{};
    const auto safe = getSafeAreaInsetsUi();
    const skin::UiLogicalRect bounds{
        .x = static_cast<float>(safe.left), .y = static_cast<float>(safe.top),
        .width = static_cast<float>(rendering::window_width - safe.left - safe.right),
        .height = static_cast<float>(rendering::window_height - safe.top - safe.bottom)};
    previewSkinBounds = {bounds.x, bounds.y, bounds.width, bounds.height};
    const auto projection = projectPreviewFrame();
    auto session = createGameplaySkinSession({
        .acquire = context.acquireGameplaySkinForNextChart,
        .storageRoots = context.skinStorageRoots ? &*context.skinStorageRoots : nullptr,
        .resourcePreparation = context.skinResourcePreparationService.get(),
        .builtinImageReader = archive_file::readFileBounded,
        .liveResourceCounters = context.skinLiveResourceCounters,
        .createHttpTransport = [](std::stop_token stop) {
          return skin::createLuaSkinProductionHttpTransport(stop);
        },
        .audioBackend = skin::createLuaSkinApplicationAudioBackend(
            context.systemAudio(), [this] {
              return context.settings.audioVideo.audio.masterVolume;
            }, {}, context.skinLiveResourceCounters),
        .captureLegacyInputGeneration = [this] {
          return context.inputDeviceRegistry.legacyInputGeneration(
              rendering::render_width, rendering::render_height);
        },
        .configurationWrites = context.skinConfigurationWriteQueue.get(),
        .diagnosticHistory = context.skinDiagnosticHistory.get(),
        .stop = previewSkinStop.get_token(),
        .externalActionsEnabled = false}, {
        .keyMode = previewKeyMode,
        .chartModel = previewChartVisualModel.get(),
        .initialState = previewCapturedVisualState.get(),
        .initialProjection = &projection,
        .safeUiBounds = bounds});
    if (session.disposition == GameplaySkinSessionDisposition::Ready) {
      static_cast<PlayfieldPresentationCoordinator *>(previewPresentation.get())
          ->installSkinSession(std::move(session.session));
    } else if (session.disposition == GameplaySkinSessionDisposition::Failed) {
      previewSkinStop.request_stop();
      previewError = session.failure->diagnostic.message;
    }
#endif
    if (calibrationActive) startCalibrationAudio();
    lastLayoutWidth = -1;
  }
}

void SettingsScene::syncPreviewPresentationConfiguration() {
  if (previewChart == nullptr || previewVisualStateStore == nullptr ||
      previewRenderer == nullptr) {
    return;
  }
  auto configuration =
      previewPresentationConfiguration(context.settings, *previewChart, previewKeyMode, previewNoteStyles, previewIndicatorColors);
  if (calibrationActive && calibrationLogicalJudgementLine)
    configuration.logicalJudgementScrollDelta = calibrationLogicalJudgementScrollDelta(
        calibrationVisualOffsetMs, context.settings.notesDisplayTimingMilliseconds,
        previewChart->Meta.Bpm);
  if (appearanceColorPreview) appearanceColorPreview(configuration);
  previewVisualStateStore->setConfiguration(configuration);
  previewPresentation->configure(configuration);
  syncPreviewInputLayout();
}

PlayfieldProjectionResult SettingsScene::projectPreviewFrame() {
  const auto &state = *previewCapturedVisualState;
  return previewProjection->project(*previewChartVisualModel, state,
      {.noteDisplayTimeMicros = calibrationActive
           ? std::optional<long long>(calibrationDisplayTimelineMicros(state.clock.gameplayTimeMicros,
               calibrationVisualOffsetMs, context.settings.notesDisplayTimingMilliseconds)) : std::nullopt,
       .includeInvisibleNotes = state.configuration.showInvisibleNotes,
       .hideNotes = calibrationActive && calibrationNotesHidden,
       .latePoorTimingMicros = previewRenderer->projectionLatePoorTimingMicros(),
       .pmsPoorDestination = previewPresentation->pmsPoorDestinationGeometry(),
       .buildBuiltInPlan = previewPresentation->activeMode() == PresentationMode::BuiltIn,
       .builtInTraversal = previewRenderer->projectionTraversal()});
}

void SettingsScene::renderPreview() {
  if (!previewPresentation || !previewError.empty()) return;
  syncPreviewPresentationConfiguration();
  previewPresentation->refreshGeometry();
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  const auto safe = getSafeAreaInsetsUi();
  const std::array<double, 4> bounds{static_cast<float>(safe.left), static_cast<float>(safe.top),
      static_cast<float>(rendering::window_width - safe.left - safe.right),
      static_cast<float>(rendering::window_height - safe.top - safe.bottom)};
  if (previewSkinBounds != bounds) {
    static_cast<PlayfieldPresentationCoordinator *>(previewPresentation.get())
        ->updateSkinViewportGeometry({bounds[0], bounds[1], bounds[2], bounds[3]});
    previewSkinBounds = bounds;
  }
#endif
  capturePreviewVisualState();
  const auto projection = projectPreviewFrame();
  (void)previewPresentation->prepareFrame(*previewCapturedVisualState, projection);
  RenderContext renderContext(context.uiBatchRenderer);
  RenderContext::UiBatchScope uiBatchScope(renderContext);
  auto result = previewPresentation->render(renderContext);
#if !ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  result.preparedBga = previewBga->prepareVisualFrameAt(
      previewFrameSerial, previewElapsedMicros, {});
#endif
  context.gameplayBgaCompositeState = {
      .frameSerial = previewFrameSerial,
      .mode = result.bgaCompositeMode,
      .prepared = result.preparedBga,
  };
  if (result.failure) {
    previewError = result.failure->diagnostic.message;
    lastLayoutWidth = -1;
  }
  if (!previewPaused && result.outcome == PresentationFrameOutcome::Ready) {
    if (const auto timing = previewPresentation->selectedSkinGameplayTiming())
      previewEndAnimation.observeRenderedFrame(
          previewElapsedMicros, previewChart->Meta.PlayLength, *timing);
  }
  syncPreviewInputLayout();
}

void SettingsScene::syncPreviewTouchLayout() {
  if (!previewInputHandler || !previewPresentation) return;
  const auto revision = previewPresentation->touchLayoutRevision();
  if (previewTouchRouter && previewTouchLayoutRevision == revision) return;
  auto layout = previewPresentation->touchLayout();
  if (layout.lanes.empty() && layout.laneRegions.empty()) return;
  previewInputHandler->setTouchLaneOrder(layout.lanes);
  previewTouchLayoutRevision = revision;
  const auto now = static_cast<std::int64_t>(SDL_GetTicks()) * 1000;
  if (previewTouchRouter) {
    (void)previewTouchRouter->updateLayout(std::move(layout), now);
    return;
  }
  previewTouchRouter = std::make_unique<gameplay::RealtimeTouchInputRouter>(0, std::move(layout),
      gameplay::RealtimeTouchInputSink{
          .context = this,
          .emit = [](void *opaque, const gameplay::RealtimeGameplayInput &input) {
            auto &scene = *static_cast<SettingsScene *>(opaque);
            std::optional<int> direction;
            if (input.hasReplayControl) {
              if (input.replayControl.kind == replay::LogicalControlKind::ScratchClockwise) direction = 1;
              else if (input.replayControl.kind == replay::LogicalControlKind::ScratchCounterClockwise) direction = -1;
            }
            (void)scene.previewInputHandler->applyTouchLane(input.lane,
                input.type == gameplay::RealtimeGameplayInputType::Press,
                direction, input.backSpin);
            return true;
          },
          .scratchLongNoteHeld = [](void *opaque, int lane) {
            auto &scene = *static_cast<SettingsScene *>(opaque);
            if (!scene.previewSimulation) return false;
            for (std::size_t index = 0; index < scene.previewVisualNoteSources.size(); ++index) {
              const auto *note = scene.previewVisualNoteSources[index];
              if (note->Lane == lane && dynamic_cast<const bms_parser::LongNote *>(note) &&
                  scene.previewSimulation->noteState(static_cast<gameplay::NoteId>(index)).holding)
                return true;
            }
            return false;
          }});
}

void SettingsScene::syncPreviewAuthority() {
  if (previewVisualStateStore == nullptr || previewChart == nullptr) {
    return;
  }
  if (previewGaugeRules == nullptr) {
    previewGaugeRules = std::make_unique<GameplayGaugeRules>(
        compileGameplayGaugeRules(kDefaultGameplayRuleset,
                                  previewChart->Meta,
                                  GaugeProfile::Standard));
  }
  const auto laneCover = previewLaneCoverAuthority(context.settings);
  const auto target = pacemaker::targetFromGrade(previewChart->Meta, pacemaker::kTargetAAA);
  const int playedNotes = std::clamp(previewPassedNotes, 0, target.totalNotes);
  const int targetScore = pacemaker::targetScoreAtPlayedNotes(target, playedNotes);
  const PlayfieldAuthorityUpdate authority{
      .currentBpm = previewChart->Meta.Bpm,
      .judgementCounters = previewJudgeCount,
      .judgementFastSlowCounters = previewJudgeFastSlowCount,
      .comboBreak = previewComboBreak,
      .maximumCombo = previewMaximumCombo,
      .stageCombo = previewCombo,
      .stagePassedNotes = previewPassedNotes,
      .gaugeType = GaugeType::Normal,
      .gaugeAutoShift = GaugeAutoShiftMode::None,
      .currentGauge = previewSimulation ? previewSimulation->scoreState().currentGauge : 74.0F,
      .gaugeRules = *previewGaugeRules,
      .pacemakerTarget = target,
      .pacemakerStatus = {.enabled = target.enabled, .label = target.label,
                          .currentScore = previewScore, .targetScore = targetScore,
                          .finalTargetScore = target.finalScore,
                          .maxScore = target.maxScore, .delta = previewScore - targetScore,
                          .playedNotes = playedNotes, .totalNotes = target.totalNotes},
      .playerName = context.profileManager.activeProfile().displayName,
      .irProviderName = gameplaySkinFirstIrProviderName(context.settings.irProviders),
      .irAccountName = context.irAccountNameSnapshot(),
      .modeFilterName = context.settings.skinModeFilterName,
      .sortId = context.settings.skinSortId,
      .difficultyFilterName = context.settings.skinDifficultyFilterName,
      .chartReplicationMode = context.settings.skinChartReplicationMode,
      .skinTargetId = context.settings.skinTargetId,
      .skinTargetList = context.settings.skinTargetList,
      .playOptionLabel = i18n::tr("settings.preview.preview.badge"),
      .currentFramesPerSecond =
          context.currentFramesPerSecond.load(std::memory_order_acquire),
      .applicationUptimeMillis =
          context.applicationUptimeMillis.load(std::memory_order_acquire),
      .gameplayMode = PlayfieldGameplayMode::Play,
      .loadingState = PlayfieldLoadingState::Loaded,
      .laneCoverPercent = laneCover.percent,
      .laneCoverEnabled = laneCover.enabled,
      .liftEnabled = context.settings.presentation().liftEnabled,
      .liftRatio = context.settings.presentation().liftRatio,
      .hiddenEnabled = context.settings.presentation().hiddenEnabled,
      .hiddenRatio = context.settings.presentation().hiddenRatio,
  };
  previewVisualStateStore->applyAuthorityUpdate(authority);
  if (previewSimulation)
    previewVisualStateStore->applyGameplayGraphState(previewSimulation->skinGameplayGraphState());
  // Keep the built-in HUD sample available before the first prepared frame.
  if (previewRenderer != nullptr) {
    previewRenderer->setGaugeStatus(authority.gaugeType, authority.gaugeAutoShift,
                                    authority.currentGauge, *previewGaugeRules);
    previewRenderer->setPacemakerTarget(authority.pacemakerTarget);
    previewRenderer->setPacemakerStatus(authority.pacemakerStatus);
  }
}

void SettingsScene::capturePreviewVisualState() {
  if (previewVisualStateStore == nullptr ||
      previewChartVisualModel == nullptr) {
    return;
  }
  syncPreviewAuthority();
  const std::size_t noteCount =
      std::min(previewVisualNoteSources.size(),
               previewChartVisualModel->notes.size());
  std::vector<NotePresentationState> noteStates;
  noteStates.reserve(noteCount);
  for (std::size_t index = 0; index < noteCount; ++index) {
    const auto &runtime = previewSimulation->noteState(static_cast<gameplay::NoteId>(index));
    NotePresentationState noteState{
        .id = previewChartVisualModel->notes[index].id,
        .judged = runtime.played,
        .dead = runtime.dead,
        .playedTimeMicros = runtime.played ? runtime.playedTimeMicros
                                          : kPlayfieldTimestampOff,
        .longActive = runtime.holding,
    };
    noteStates.push_back(noteState);
  }
  previewVisualStateStore->setNoteStates(std::move(noteStates));
  // Effects share the unshifted event clock. Only projection moves the notes.
  const auto clock = previewFrameClock(++previewFrameSerial, previewElapsedMicros,
                                       previewChart->Meta.PlayLength);
  if (previewCapturedVisualState == nullptr) {
    previewCapturedVisualState = std::make_unique<PlayfieldVisualState>(
        previewVisualStateStore->capture(clock));
  } else {
    *previewCapturedVisualState = previewVisualStateStore->capture(clock);
  }
  if (calibrationActive && calibrationFeedbackHidden) {
    // Mask only the presentation copy: scoring, target selection and calibration
    // retain the actual judgements, and unchecking restores the stored feedback.
    auto &state = *previewCapturedVisualState;
    state.configuration.judgementTextVisibility = {
        .pgreat = false, .great = false, .good = false, .bad = false,
        .poor = false, .kpoor = false, .combo = false};
    state.configuration.fastSlowCriteria = AppSettings::JudgementTimingDisplayCriteria::Off;
    state.configuration.millisecondsCriteria = AppSettings::JudgementTimingDisplayCriteria::Off;
    state.configuration.judgementIndicatorEnabled = false;
    state.configuration.judgementCounterEnabled = false;
    state.lastJudge = JudgeResult(None, 0);
    state.lastJudgeVisualMicros = kPlayfieldTimestampOff;
    state.fastSlowMicros = 0;
    state.judgementIndicatorSampleCount = 0;
    state.judgementIndicatorAverageBeforeSamples = {};
    for (auto &lane : state.lanes) {
      const bool hasPress = lane.pressMicros != kPlayfieldTimestampOff;
      lane.lastPressedJudge = JudgeResult(hasPress ? PGreat : None, 0);
      lane.beatorajaJudgeValue = hasPress ? 1 : 0;
      lane.lastJudgement = {};
      // Input effects stay enabled/disabled by their existing configuration.
      // Empty presses get the same neutral effect; automatic misses add none.
      lane.keybomb = {hasPress ? PGreat : None, lane.pressMicros};
      lane.bombMicros = lane.pressMicros;
    }
  }
}

void SettingsScene::destroyPreviewRenderer() {
  stopCalibrationAudio();
  destroyPreviewInputHandler();
  previewPresentationEvents.reset();
  previewSkinStop.request_stop();
  previewRenderer = nullptr;
  previewPresentation.reset();
  previewBga.reset();
  previewProjection.reset();
  previewError.clear();
  previewCapturedVisualState.reset();
  previewGaugeRules.reset();
  previewSimulation.reset();
  previewDefinition.reset();
  previewAutoPlayEvents.clear();
  previewAutoPlayNextEvent = 0;
  previewVisualStateStore.reset();
  previewNoteStyles.reset();
  previewChartVisualModel.reset();
  previewVisualNoteSources.clear();
  previewFrameSerial = 0;
  previewChart.reset();
  previewElapsedMicros = 0;
  previewEndAnimation = {};
}

void SettingsScene::ensurePreviewInputHandler() {
  if (!previewActive || previewAutoPlay || appearanceColorPopup) {
    return;
  }
  ensurePreviewRenderer();
  if (!previewError.empty() || previewChart == nullptr || previewRenderer == nullptr ||
      previewPresentationEvents == nullptr) {
    return;
  }
  if (previewInputHandler == nullptr) {
    previewInputHandler = std::make_unique<RhythmInputHandler>(
        this, previewChart->Meta, context.inputDeviceRegistry,
        context.inputProfile,
        makeGameplayInputScopes(previewKeyMode),
        LogicalGameplayInputAdapter::CommandCallback{},
        context.settings.playAreaWidthForKeyMode(previewKeyMode),
        LogicalGameplayRegistryPolicy{.acceptKeyboardFromRegistry = false});
    previewInputHandler->discardPendingTouchEvents();
    previewInputHandler->setTouchEventCallback(
        [this](SDL_FingerID finger, ReplayTouchAction action, Vector3 position,
               std::uint64_t) {
          if (!previewPresentation) return false;
          if (!previewTouchRouter) return true;
          const auto phase = action == ReplayTouchAction::Down ? gameplay::RealtimeTouchPhase::Down
              : (action == ReplayTouchAction::Up || action == ReplayTouchAction::Cancel)
                  ? gameplay::RealtimeTouchPhase::Up
              : gameplay::RealtimeTouchPhase::Move;
          if (rendering::render_width <= 0 || rendering::render_height <= 0) return true;
          (void)previewTouchRouter->consume({.fingerId = static_cast<std::int64_t>(finger), .phase = phase,
              .normalizedX = (position.x * rendering::window_width * rendering::ui_scale_x +
                             rendering::ui_offset_x) / rendering::render_width,
              .normalizedY = (position.y * rendering::window_height * rendering::ui_scale_y +
                             rendering::ui_offset_y) / rendering::render_height,
              .steadyTimestampMicros = static_cast<std::int64_t>(SDL_GetTicks()) * 1000});
          return true;
        });
    previewInputHandler->startListenSDL();
  }
  syncPreviewInputLayout();
}

void SettingsScene::destroyPreviewInputHandler() {
  cancelPreviewLaneCoverDrag();
  if (previewTouchRouter) {
    (void)previewTouchRouter->cancelAll(static_cast<std::int64_t>(SDL_GetTicks()) * 1000);
    previewTouchRouter.reset();
  }
  previewTouchLayoutRevision = 0;
  if (previewInputHandler != nullptr) {
    previewInputHandler->stopListen();
    previewInputHandler.reset();
  }
  if (previewSimulation && previewDefinition) {
    for (const auto &lane : previewDefinition->lanes()) {
      if (previewSimulation->lanePressed(lane.lane))
        consumePreviewTransactions(previewSimulation->releaseLane(
            lane.lane, {.songTimeMicros = previewElapsedMicros,
                         .laneBeamTimeMicros = previewElapsedMicros}).transactions);
    }
  }
}

void SettingsScene::syncPreviewInputLayout() {
  if (previewInputHandler == nullptr || previewChart == nullptr ||
      previewRenderer == nullptr) {
    return;
  }
  previewInputHandler->setPlayAreaWidth(
      context.settings.playAreaWidthForKeyMode(previewKeyMode));
  if (previewPresentation) {
    syncPreviewTouchLayout();
  } else {
    previewInputHandler->setTouchLaneOrder(previewRenderer->touchLayout().lanes);
  }
}

bool SettingsScene::handlePreviewLaneCoverEvent(SDL_Event &event, bool capturedOnly) {
  if (!previewActive || !previewRenderer || !previewPresentation ||
      previewPresentation->activeMode() != PresentationMode::BuiltIn ||
      (capturedOnly && !previewLaneCoverFinger)) return false;

  ReplayTouchAction action;
  SDL_FingerID finger = 0;
  bool mouse = false;
  float x = 0, y = 0;
  switch (event.type) {
  case SDL_EVENT_FINGER_DOWN:
  case SDL_EVENT_FINGER_MOTION:
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_CANCELED:
    if (event.tfinger.touchID == SDL_MOUSE_TOUCHID) return false;
    action = event.type == SDL_EVENT_FINGER_DOWN ? ReplayTouchAction::Down
        : event.type == SDL_EVENT_FINGER_MOTION ? ReplayTouchAction::Move
        : event.type == SDL_EVENT_FINGER_CANCELED ? ReplayTouchAction::Cancel
        : ReplayTouchAction::Up;
    finger = event.tfinger.fingerID;
    x = event.tfinger.x * rendering::render_width;
    y = event.tfinger.y * rendering::render_height;
    break;
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP:
    if (event.button.button != SDL_BUTTON_LEFT || event.button.which == SDL_TOUCH_MOUSEID)
      return false;
    mouse = true;
    action = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? ReplayTouchAction::Down : ReplayTouchAction::Up;
    x = event.button.x * rendering::widthScale;
    y = event.button.y * rendering::heightScale;
    break;
  case SDL_EVENT_MOUSE_MOTION:
    if (event.motion.which == SDL_TOUCH_MOUSEID) return false;
    mouse = true;
    action = ReplayTouchAction::Move;
    x = event.motion.x * rendering::widthScale;
    y = event.motion.y * rendering::heightScale;
    break;
  default:
    return false;
  }

  if (action == ReplayTouchAction::Down && !previewLaneCoverFinger) {
    if (const auto grab = previewRenderer->laneCoverHandleGrabOffset(x, y)) {
      previewLaneCoverFinger = finger;
      previewLaneCoverMouse = mouse;
      previewLaneCoverGrabOffset = *grab;
      previewLaneCoverChanged = false;
      return true;
    }
    return false;
  }
  if (!previewLaneCoverFinger || *previewLaneCoverFinger != finger || previewLaneCoverMouse != mouse)
    return false;

  if (action == ReplayTouchAction::Move || (action == ReplayTouchAction::Up && previewLaneCoverChanged)) {
    const int next = previewRenderer->dragLaneCoverHandleTo(x, y, previewLaneCoverGrabOffset);
    if (context.settings.presentation().noteStartPositionPercent != next) {
      context.settings.presentation().noteStartPositionPercent = next;
      previewLaneCoverChanged = true;
      syncPreviewPresentationConfiguration();
      ui::invalidate();
    }
  }
  if (action == ReplayTouchAction::Up || action == ReplayTouchAction::Cancel)
    cancelPreviewLaneCoverDrag();
  return true;
}

void SettingsScene::cancelPreviewLaneCoverDrag() {
  previewLaneCoverFinger.reset();
  previewLaneCoverGrabOffset = 0;
  if (previewLaneCoverChanged) {
    previewLaneCoverChanged = false;
    persistSettings();
    // Refresh the scroll settings' numeric cover field after the gesture ends.
    lastLayoutWidth = -1;
  }
}

void SettingsScene::forwardPreviewInputEvent(SDL_Event &event) {
  if (previewPresentation && (event.type == SDL_EVENT_FINGER_DOWN ||
                              event.type == SDL_EVENT_MOUSE_BUTTON_DOWN)) {
    // A resize can arrive before the next render publishes its geometry.
    previewPresentation->refreshGeometry();
    syncPreviewInputLayout();
  }
  if (handlePreviewLaneCoverEvent(event)) return;
  if (previewInputHandler == nullptr) {
    return;
  }
  switch (event.type) {
  case SDL_EVENT_KEY_DOWN:
    previewInputHandler->onKeyDown(event.key.scancode, ScanCode);
    break;
  case SDL_EVENT_KEY_UP:
    previewInputHandler->onKeyUp(event.key.scancode, ScanCode);
    break;
  case SDL_EVENT_FINGER_DOWN:
  case SDL_EVENT_FINGER_UP:
  case SDL_EVENT_FINGER_CANCELED:
  case SDL_EVENT_FINGER_MOTION: {
    float uiNormX = 0.0f;
    float uiNormY = 0.0f;
    rendering::normalizedToUiNormalized(event.tfinger.x, event.tfinger.y,
                                        uiNormX, uiNormY);
    const Vector3 location(uiNormX, uiNormY, 0.0f);
    if (event.type == SDL_EVENT_FINGER_DOWN) {
      previewInputHandler->onFingerDown(event.tfinger.fingerID, location);
    } else if (event.type == SDL_EVENT_FINGER_UP) {
      previewInputHandler->onFingerUp(event.tfinger.fingerID, location);
    } else if (event.type == SDL_EVENT_FINGER_CANCELED) {
      static_cast<IInputHandler &>(*previewInputHandler)
          .onFingerCancel(event.tfinger.fingerID, location);
    } else {
      previewInputHandler->onFingerMove(event.tfinger.fingerID, location);
    }
    break;
  }
  case SDL_EVENT_MOUSE_BUTTON_DOWN:
  case SDL_EVENT_MOUSE_BUTTON_UP: {
    if (event.button.button != SDL_BUTTON_LEFT ||
        event.button.which == SDL_TOUCH_MOUSEID) {
      return;
    }
    float uiNormX = 0.0f;
    float uiNormY = 0.0f;
    rendering::screenToUiNormalized(
        static_cast<float>(event.button.x) * rendering::widthScale,
        static_cast<float>(event.button.y) * rendering::heightScale, uiNormX,
        uiNormY);
    const Vector3 location(uiNormX, uiNormY, 0.0f);
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
      previewInputHandler->onFingerDown(0, location);
    } else {
      previewInputHandler->onFingerUp(0, location);
    }
    break;
  }
  case SDL_EVENT_MOUSE_MOTION: {
    float uiNormX = 0.0f;
    float uiNormY = 0.0f;
    rendering::screenToUiNormalized(
        static_cast<float>(event.motion.x) * rendering::widthScale,
        static_cast<float>(event.motion.y) * rendering::heightScale, uiNormX,
        uiNormY);
    previewInputHandler->onFingerMove(0, Vector3(uiNormX, uiNormY, 0.0f));
    break;
  }
  default:
    break;
  }
}

void SettingsScene::resetPreviewHudSample() {
  previewJudgeCount.clear();
  for (int i = 0; i < JudgementCount; ++i) {
    previewJudgeCount[static_cast<Judgement>(i)] = 0;
  }
  previewCombo = 0;
  previewScore = 0;
  previewComboBreak = 0;
  previewMaximumCombo = 0;
  previewPassedNotes = 0;
  previewJudgeFastSlowCount.clear();

  if (previewRenderer == nullptr) {
    return;
  }
  previewRenderer->setJudgementCounters(previewJudgeCount, previewComboBreak);
  previewGaugeRules = std::make_unique<GameplayGaugeRules>(
      compileGameplayGaugeRules(kDefaultGameplayRuleset,
                                previewChart->Meta,
                                GaugeProfile::Standard));
  previewSimulation.reset();
  previewDefinition = std::make_unique<gameplay::GameplayDefinition>(
      gameplay::buildGameplayDefinition(*previewChart, 0));
  previewAutoPlayEvents = previewAutoPlay
      ? settings_scene::makePreviewAutoPlayEvents(*previewDefinition, previewRandomTiming,
                                                  previewAutoPlayRandom)
      : std::vector<settings_scene::PreviewAutoPlayEvent>{};
  previewAutoPlayNextEvent = 0;
  // Dense generated charts need the same admission sizing as normal gameplay.
  const auto capacities = gameplay::realtimeGameplayCapacities(
      previewDefinition->noteCount(), previewDefinition->metadata().finalTimelineTimeMicros);
  previewSimulation = std::make_unique<gameplay::GameplaySimulation>(
      *previewDefinition, gameplay::GameplaySimulationConfig{
          .judge = gameplay::CompiledGameplayJudge::from(gameplay::compileGameplayJudgeRules(
              kDefaultGameplayRuleset, previewChart->Meta.Rank, 100, 100,
              CourseJudgementConstraint::None, candidateSelectionForNotePriority(context.settings.notePriorityMode),
              previewChart->Meta.KeyMode)),
          .gaugeRules = *previewGaugeRules,
          .notePriorityMode = context.settings.notePriorityMode,
          .attempt = {.startingGaugePercent = 74,
                      .replayCapacity = capacities.replayEvents,
                      .automaticResultCapacity = capacities.automaticResults,
                      .gaugeHistoryCapacity = capacities.gaugeHistory}});
  previewRenderer->setGaugeStatus(GaugeType::Normal,
                                  GaugeAutoShiftMode::None, 74.0f,
                                  *previewGaugeRules);
  syncPreviewAuthority();
  if (previewPresentationEvents != nullptr && !calibrationActive) {
    const PlayfieldJudgeEventClock clock =
        makePlayfieldJudgeEventClock(0, 0, 0);
    previewPresentationEvents->onJudge(JudgeResult(Great, 50000),
                                       previewCombo, previewScore, clock,
                                       false);
  }
}

void SettingsScene::publishPreviewJudgement(
    const JudgeResult &judgeResult, long long sourceSongTimeMicros, int lane) {
  if (previewRenderer == nullptr) {
    return;
  }
  if (!previewSimulation || judgeResult.judgement == None) return;
  const auto &score = previewSimulation->scoreState();
  previewCombo = score.stageCombo;
  previewScore = score.getScore();
  previewComboBreak = score.comboBreak;
  previewMaximumCombo = score.maxCombo;
  previewPassedNotes = score.stagePassedNotes;
  previewJudgeCount = score.judgeCount;
  for (const auto &[judgement, count] : score.judgementFastSlowCount)
    previewJudgeFastSlowCount[judgement] = {.fast = count.fast, .slow = count.slow};
  syncPreviewAuthority();
  if (previewPresentationEvents != nullptr) {
    const PlayfieldJudgeEventClock clock =
        makePlayfieldJudgeEventClock(sourceSongTimeMicros, 0, 0);
    previewPresentationEvents->onLaneJudge(lane, judgeResult, previewCombo,
                                       previewScore, clock, false);
  }
  previewRenderer->setJudgementCounter(
      judgeResult.judgement, previewJudgeCount[judgeResult.judgement],
      previewComboBreak);
}

void SettingsScene::consumePreviewTransactions(
    std::span<const gameplay::GameplayInputResult> transactions) {
  for (const auto &transaction : transactions) {
    if (transaction.hasLaneVisual && previewPresentationEvents) {
      // Native MIDI/gyroscope input does not pass through SDL event invalidation.
      ui::invalidate();
      const auto &event = transaction.laneVisual;
      if (event.action == gameplay::LaneVisualAction::Press)
        previewPresentationEvents->onLanePressed(event.lane, event.judge, event.visualTimeMicros);
      else
        previewPresentationEvents->onLaneReleased(event.lane, event.visualTimeMicros);
    }
    const auto effectTime = transaction.hasReplayEvent
        ? transaction.replayEvent.songTimeMicros : previewElapsedMicros;
    if (transaction.hasJudge)
      publishPreviewJudgement(transaction.judge, effectTime,
          transaction.hasReplayEvent ? transaction.replayEvent.lane : -1);
    const auto *timingNote =
        previewDefinition && transaction.noteId < previewDefinition->noteCount()
            ? &previewDefinition->note(transaction.noteId) : nullptr;
    const bool sampleInputTiming = transaction.hasReplayEvent &&
        judgement_indicator::recordsInputTiming(
            transaction.replayEvent.action,
            timingNote != nullptr &&
                timingNote->kind == gameplay::NoteKind::LongTail &&
                timingNote->longNoteRule == gameplay::LongNoteRule::Classic);
    if (sampleInputTiming && previewPresentationEvents) {
      previewPresentationEvents->onTimingSample(
          transaction.judge,
          makePlayfieldJudgeEventClock(effectTime, 0, 0));
    }
  }
}

void SettingsScene::advancePreviewPlayback(float dt) {
  if (previewPaused) return;
  if (calibrationActive) { updateCalibration(); return; }
  previewElapsedMicros +=
      static_cast<long long>(std::max(0.0f, dt) * 1000000.0f);
  advancePreviewSimulation();
  const bool skinEnding = previewPresentation &&
                          previewPresentation->selectedSkinGameplayTiming().has_value();
  if (skinEnding ? previewEndAnimation.complete
                 : previewElapsedMicros >= kPreviewLoopMicros) {
    resetPreviewSimulation();
  }
}

void SettingsScene::advancePreviewSimulation() {
  if (!previewSimulation) return;
  while (previewAutoPlay && previewAutoPlayNextEvent < previewAutoPlayEvents.size() &&
         previewAutoPlayEvents[previewAutoPlayNextEvent].timeMicros <= previewElapsedMicros) {
    const auto &event = previewAutoPlayEvents[previewAutoPlayNextEvent++];
    consumePreviewTransactions(previewSimulation->advanceTo(
        event.timeMicros, event.timeMicros).transactions);
    const gameplay::GameplayInputContext clock{
        .songTimeMicros = event.timeMicros, .laneBeamTimeMicros = event.timeMicros};
    const auto result = event.press ? previewSimulation->pressLane(event.lane, clock)
                                    : previewSimulation->releaseLane(event.lane, clock, event.backSpin);
    consumePreviewTransactions(result.transactions);
  }
  consumePreviewTransactions(previewSimulation->advanceTo(
      previewElapsedMicros, previewElapsedMicros).transactions);
}

std::int64_t SettingsScene::chatteringWindowMicros() const {
  return context.settings.chatteringWindowMicros();
}

bms_parser::Note *SettingsScene::pressLane(int lane, double inputDelay) {
  return pressLane(lane, lane, inputDelay);
}

bms_parser::Note *SettingsScene::pressLane(int mainLane, int compensateLane,
                                          double inputDelay) {
  if (!previewActive || (calibrationActive && previewPaused) || previewAutoPlay || !previewSimulation) return nullptr;
  const auto inputTime = previewInputTimeMicros(inputDelay);
  const auto result = previewSimulation->pressLane(mainLane, compensateLane,
      {.songTimeMicros = inputTime,
       .laneBeamTimeMicros = previewElapsedMicros,
       .inputDelayMicros = calibrationActive ? 0 : static_cast<std::int64_t>(inputDelay * 1'000'000)});
  consumePreviewTransactions(result.transactions);
  if (calibrationActive && result.soundNoteId != gameplay::kInvalidNoteId) playCalibrationKeysound();
  if (calibrationActive && result.hasJudge && result.judge.isNotePlayed() &&
      result.noteId < previewDefinition->noteCount())
    recordCalibrationTap(inputTime - calibrationAudioOffsetMs * 1000LL,
                         previewDefinition->note(result.noteId).timingMicros);
  return result.noteId < previewVisualNoteSources.size()
      ? const_cast<bms_parser::Note *>(previewVisualNoteSources[result.noteId]) : nullptr;
}

bms_parser::Note *SettingsScene::releaseLane(int lane, double inputDelay,
                                            bool isBackSpin) {
  if (!previewActive || (calibrationActive && previewPaused) || previewAutoPlay || !previewSimulation) return nullptr;
  const auto inputTime = previewInputTimeMicros(inputDelay);
  const auto result = previewSimulation->releaseLane(lane,
      {.songTimeMicros = inputTime,
       .laneBeamTimeMicros = previewElapsedMicros,
       .inputDelayMicros = calibrationActive ? 0 : static_cast<std::int64_t>(inputDelay * 1'000'000)}, isBackSpin);
  consumePreviewTransactions(result.transactions);
  return result.noteId < previewVisualNoteSources.size()
      ? const_cast<bms_parser::Note *>(previewVisualNoteSources[result.noteId]) : nullptr;
}

void SettingsScene::resetPreviewSimulation() {
  // A skin session owns its timers and script state. Coordinator::reset tears
  // it down, so restarting requires a fresh session of the selected skin.
  previewRendererDirty = true;
  ensurePreviewRenderer();
}

void SettingsScene::onInputQueueOverflow() {
  Scene::onInputQueueOverflow();
  if (appearanceColorPopup) appearanceColorPopup->cancelPointerInput();
  if (inputCaptureController) inputCaptureController->resetInputState();
  if (previewTouchRouter) {
    (void)previewTouchRouter->cancelAll(static_cast<std::int64_t>(SDL_GetTicks()) * 1000);
  }
  if (previewInputHandler) previewInputHandler->cancelInputState();
}
