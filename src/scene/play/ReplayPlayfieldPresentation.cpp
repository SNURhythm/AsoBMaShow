#include "../../GameplayKeyMode.h"
#include "ReplayPlayfieldPresentation.h"

#include "BeatorajaHiSpeedChart.h"
#include "JudgementTimingSample.h"

#include "BuiltInPlayfieldPresentation.h"
#include "../../ReplayGhostUtils.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>

namespace {

PlayfieldProjectionRequest initialProjectionRequest(
    const PlayfieldPresentationConfig &configuration,
    const BMSRenderer &renderer) {
  return {
      .includeInvisibleNotes = configuration.showInvisibleNotes,
      .showPastNormalNotes = configuration.showPastNotes,
      .constantScroll = configuration.constantScroll,
      .constantDurationMilliseconds =
          configuration.visibleTimeDurationMilliseconds,
      .constantFadeInMilliseconds = configuration.constantFadeInMilliseconds,
      .bpmGuideEnabled = configuration.bpmGuideEnabled,
      .latePoorTimingMicros = renderer.projectionLatePoorTimingMicros(),
      .builtInTraversal = renderer.projectionTraversal(),
  };
}

bool isLongNote(const ChartVisualNote &note) noexcept {
  return note.kind == ChartVisualNoteKind::LongHead ||
         note.kind == ChartVisualNoteKind::LongTail;
}

bool isClassicLongNote(const ChartVisualNote &note) noexcept {
  return note.longNoteMode == ChartLongNoteMode::LN;
}

std::array<SkinJudgeWindow, 5> replaySkinJudgeWindows(
    const std::map<Judgement, std::pair<long long, long long>> &windows) {
  constexpr std::array<Judgement, 5> order = {
      PGreat, Great, Good, Bad, Kpoor};
  std::array<SkinJudgeWindow, 5> result{};
  for (std::size_t index = 0; index < order.size(); ++index) {
    const Judgement judgement = order[index];
    const auto found = windows.find(judgement);
    result[index] =
        found == windows.end()
            ? SkinJudgeWindow{.judgement = judgement}
            : SkinJudgeWindow{
                  .judgement = judgement,
                  .minimumTimingMillis =
                      -static_cast<int>(found->second.second / 1000),
                  .maximumTimingMillis =
                      -static_cast<int>(found->second.first / 1000)};
  }
  return result;
}

} // namespace

ReplayPlayfieldPresentation::ReplayPlayfieldPresentation(
    std::unique_ptr<PlayfieldChartVisualModel> chartModel,
    std::unique_ptr<PlayfieldVisualStateStore> state,
    std::unique_ptr<PlayfieldProjection> projection,
    std::unique_ptr<PlayfieldPresentationCoordinator> coordinator,
    BMSRenderer *builtIn, PlayfieldAuthorityUpdate authority,
    PlayfieldPresentationConfig configuration, gameplay_hispeed::State hispeed,
    std::optional<skin::RuntimeSkinConfigurationSelection>
        runtimeSkinConfigurationSelection,
    std::array<SkinJudgeWindow, 5> judgeWindows,
    std::size_t gaugeHistoryCapacity, bool replayAutoPlay)
    : chartModel_(std::move(chartModel)), state_(std::move(state)),
      projection_(std::move(projection)), coordinator_(std::move(coordinator)),
      builtIn_(builtIn), authority_(std::move(authority)),
      configuration_(std::move(configuration)), hispeed_(std::move(hispeed)),
      runtimeSkinConfigurationSelection_(
          std::move(runtimeSkinConfigurationSelection)),
      replayAutoPlay_(replayAutoPlay) {
  if (coordinator_ == nullptr || builtIn_ == nullptr) {
    throw std::invalid_argument(
        "ReplayPlayfieldPresentation requires a coordinator and BMSRenderer");
  }
  skinGameplayGraph_.reset(
      chartModel_->skinGameplayGraph.judgementNotes,
      chartModel_->skinGameplayGraph.judgementDistributionSeconds, judgeWindows,
      gaugeHistoryCapacity);
  initializeReplayGraphGaugeState();
  state_->applyGameplayGraphState(skinGameplayGraph_.state());
  skinGameplayGraphDirty_ = false;
  timelineTimeById_.reserve(chartModel_->timelines.size());
  for (const auto &timeline : chartModel_->timelines) {
    timelineTimeById_.emplace(timeline.id, timeline.timeMicros);
  }
  notesById_.reserve(chartModel_->notes.size());
  if (configuration_.pacemakerDisplayMode == pacemaker::DisplayMode::ScoreMinus)
    scoreProjectionCache_.reset(chartModel_->notes.size());
  replayNotesByTimeLaneAndSource_.reserve(chartModel_->notes.size());
  for (const auto &note : chartModel_->notes) {
    notesById_.emplace(note.id, &note);
    noteStates_.emplace(note.id, NotePresentationState{.id = note.id});
    // Retain partner identities for visual links, but lane/time replay events
    // and automatic adapter traversal can address active slots only.
    if (!note.inActiveSlot) continue;
    lanePressed_.try_emplace(note.lane, false);
    if (const auto timelineTime = timelineTimeById_.find(note.timelineId);
        timelineTime != timelineTimeById_.end()) {
      // Match GamePlayScene::buildReplayNoteLookup(): the final parser note
      // for an identical replay key replaces an earlier one. Keeping this
      // per lane/source rather than per timeline preserves earlier lanes when
      // a later same-time row has no corresponding note.
      replayNotesByTimeLaneAndSource_.insert_or_assign(
          ReplayNoteLookupKey{.timeMicros = timelineTime->second,
                              .lane = note.lane,
                              .source = note.source},
          &note);
    }
    if (note.kind == ChartVisualNoteKind::LongHead &&
        note.longNoteMode == ChartLongNoteMode::HCN) {
      if (const auto timeline = timelineTimeById_.find(note.timelineId);
          timeline != timelineTimeById_.end()) {
        hcnPairs_.push_back({.headId = note.id,
                             .tailId = note.pairId,
                             .lane = note.lane,
                             .headTimeMicros = timeline->second});
      }
    }
    if (note.kind == ChartVisualNoteKind::LongTail &&
        note.source == ChartVisualNoteSource::Playable &&
        isClassicLongNote(note)) {
      classicLongTailIds_.push_back(note.id);
    }
  }
  std::sort(classicLongTailIds_.begin(), classicLongTailIds_.end(),
            [this](ChartVisualId leftId, ChartVisualId rightId) {
              const auto *left = notesById_.at(leftId);
              const auto *right = notesById_.at(rightId);
              const long long leftTime =
                  timelineTimeById_.at(left->timelineId);
              const long long rightTime =
                  timelineTimeById_.at(right->timelineId);
              return leftTime == rightTime ? left->lane < right->lane
                                           : leftTime < rightTime;
            });
  events_ = std::make_unique<PlayfieldPresentationEventFanout>(*state_,
                                                                 *coordinator_);
}

ReplayPlayfieldPresentation::~ReplayPlayfieldPresentation() {
#if defined(ASOBMASHOW_REPLAY_PLAYFIELD_PRESENTATION_TESTING)
  if (destructionObserverForTesting_) {
    destructionObserverForTesting_();
  }
#endif
}

std::optional<skin::SkinGameplayTiming>
ReplayPlayfieldPresentation::selectedSkinGameplayTiming() const {
  return coordinator_->selectedSkinGameplayTiming();
}

std::optional<skin::RuntimeSkinConfigurationSelection>
ReplayPlayfieldPresentation::runtimeSkinConfigurationSelection() const {
  return runtimeSkinConfigurationSelection_;
}

ReplayPlayfieldPresentationCreateResult ReplayPlayfieldPresentation::create(
    ReplayPlayfieldPresentationCreateInfo creation) {
  // The exporter supplies the chart after applying its replay-compatible long
  // note mode, so the chart metadata is the one immutable model authority.
  auto model = std::make_unique<PlayfieldChartVisualModel>(
      buildPlayfieldChartVisualModel(
          creation.chart, creation.chart.Meta.LnMode,
          creation.skinInput.initialState != nullptr &&
                  creation.skinInput.initialState->authority.gaugeRules.compiled
              ? std::optional<double>(creation.skinInput.initialState->authority
                                          .gaugeRules.effectiveTotal)
              : std::nullopt));
  auto state = std::make_unique<PlayfieldVisualStateStore>(*model);
  const auto graphJudgeWindows =
      replaySkinJudgeWindows(creation.timingWindows);
  const auto lastGraphTime =
      model->timelines.empty()
          ? 0LL
          : std::max(0LL, model->timelines.back().timeMicros);
  const std::size_t graphGaugeHistoryCapacity = std::max({
      std::size_t{4096},
      creation.replayData != nullptr ? creation.replayData->events.size() : 0,
      static_cast<std::size_t>(lastGraphTime / 500'000) + 2});
  state->setConfiguration(creation.configuration);
  ReplayTouchTimeline touches;
  if (creation.configuration.touchVisualizationEnabled) {
    if (creation.replayTouchSamples.empty() && creation.replayData) {
      touches = makeReplayTouchTimeline(creation.replayData->touchSamples);
    } else {
      touches = makeReplayTouchTimeline(std::move(creation.replayTouchSamples));
    }
  }
  state->setReplayTouchTimeline(touches);
  if (creation.skinInput.initialState != nullptr) {
    state->setSceneStartMicros(creation.skinInput.initialState->sceneStartMicros);
    state->setPlayStartMicros(creation.skinInput.initialState->playStartMicros);
    state->applyAuthorityUpdate(creation.skinInput.initialState->authority);
  }

  auto builtIn = createBuiltInPlayfieldPresentation({
      .chart = creation.chart,
      .timingWindows = std::move(creation.timingWindows),
      .visibleTimeDurationMilliseconds =
          creation.configuration.visibleTimeDurationMilliseconds,
      .renderHud = true,
      .playbackRate = creation.playback,
      .replayData = creation.replayData,
      .replayGhostsEnabled = creation.configuration.replayGhostRenderingEnabled,
      .replayTouches = std::move(touches),
  });
  auto *renderer = dynamic_cast<BMSRenderer *>(builtIn.get());
  if (renderer == nullptr) {
    throw std::logic_error("built-in replay presentation is not BMSRenderer");
  }
  builtIn->configure(creation.configuration);

  const PlayfieldFrameClock initialClock =
      creation.skinInput.initialState != nullptr
          ? creation.skinInput.initialState->clock
          : PlayfieldFrameClock{};
  const PlayfieldVisualState initialState =
      state->captureForPresentation(initialClock);
  auto projection = std::make_unique<PlayfieldProjection>();
  const PlayfieldProjectionResult initialProjection = projection->project(
      *model, initialState, initialProjectionRequest(creation.configuration,
                                                     *renderer));

  creation.skinInput.keyMode = creation.configuration.presentationKeyMode != 0
      ? creation.configuration.presentationKeyMode
      : gameplay::presentationKeyMode(creation.chart,
          creation.settings.scratchlessForKeyMode(creation.chart.Meta.KeyMode).mode ==
              AppSettings::ScratchlessMode::Enabled);
  creation.skinInput.chartModel = model.get();
  creation.skinInput.initialState = &initialState;
  creation.skinInput.initialProjection = &initialProjection;

#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  GameplaySkinSessionResult session = createGameplaySkinSession(
      std::move(creation.skinServices), creation.skinInput);
  if (session.disposition == GameplaySkinSessionDisposition::Failed) {
    if (session.failure && creation.recordFailure) {
      creation.recordFailure(*session.failure);
    }
    return {.presentation = {}, .failure = std::move(session.failure)};
  }
#else
  (void)creation.skinServices;
#endif

  std::optional<skin::RuntimeSkinConfigurationSelection>
      runtimeSkinConfigurationSelection;
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  runtimeSkinConfigurationSelection = std::move(session.runtimeSelection);
#endif

  auto coordinator = std::make_unique<PlayfieldPresentationCoordinator>(
      PlayfieldPresentationCoordinatorDependencies{
          .builtIn = std::move(builtIn),
          .skin = {},
          .bga = creation.bga,
          .persistViewport = {},
          .recordFailure = std::move(creation.recordFailure),
          .replayGhostEvents =
              creation.configuration.replayGhostRenderingEnabled && creation.replayData
                  ? replay_ghost::buildReplayGhostEvents(*creation.replayData,
                                                         *model)
                  : std::vector<ReplayGhostEvent>{},
      });
#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS
  if (session.disposition == GameplaySkinSessionDisposition::Ready) {
    coordinator->installSkinSession(std::move(session.session));
  }
#endif
  coordinator->configure(creation.configuration);

  return {.presentation = std::unique_ptr<ReplayPlayfieldPresentation>(
              new ReplayPlayfieldPresentation(
                  std::move(model), std::move(state), std::move(projection),
                  std::move(coordinator), renderer, initialState.authority,
                  creation.configuration,
                  gameplay_hispeed::State(
                      {.mode = gameplay_hispeed::fixModeFromEncoded(
                           static_cast<int>(creation.settings.hispeedFixMode)),
                       .durationMilliseconds =
                           creation.settings.visibleTimeDurationMilliseconds,
                       .hispeed = creation.settings.gameplayHispeed,
                       .margin = creation.settings.hispeedMargin,
                       .laneCoverPercent =
                           creation.configuration.noteStartPositionPercent,
                       .laneCoverEnabled = creation.configuration.laneCoverEnabled},
                      gameplay_hispeed::summarizeChartBpm(creation.chart)),
                  std::move(runtimeSkinConfigurationSelection),
                  graphJudgeWindows, graphGaugeHistoryCapacity,
                  creation.replayData != nullptr && creation.replayData->autoPlay)),
          .failure = std::nullopt};
}

void ReplayPlayfieldPresentation::applyLaneCoverTransition(
    const ReplayLaneCoverTransition &transition, double bpm) {
  if (transition.changeKind == ReplayLaneCoverChangeKind::Enabled) {
    hispeed_.setLaneCoverEnabled(transition.enabled);
  } else if (transition.changeKind == ReplayLaneCoverChangeKind::Value) {
    hispeed_.setLaneCover(transition.percent, bpm,
                          transition.resetVisibleTimeReference);
  } else if (transition.resetVisibleTimeReference) {
    hispeed_.resetHispeed(bpm);
  }
  configuration_.configuredHispeed = hispeed_.hispeed();
  configuration_.noteStartPositionPercent = transition.percent;
  configuration_.laneCoverEnabled = transition.enabled;
  if (transition.coverState) {
    configuration_.liftEnabled = transition.coverState->liftEnabled;
    configuration_.liftRatio = transition.coverState->liftRatio;
    configuration_.hiddenEnabled = transition.coverState->hiddenEnabled;
    configuration_.hiddenRatio = transition.coverState->hiddenRatio;
  }
  state_->setConfiguration(configuration_);
  coordinator_->configure(configuration_);
}

void ReplayPlayfieldPresentation::applyAuthorityUpdate(
    const PlayfieldAuthorityUpdate &authority) {
  authority_ = authority;
  if (authority_.laneCoverChanged) {
    applyLaneCoverTransition(
        {.percent = authority_.laneCoverPercent,
         .enabled = authority_.laneCoverEnabled,
         .changeKind = authority_.laneCoverChangeKind,
         .resetVisibleTimeReference =
             authority_.resetLaneCoverVisibleTimeReference,
         .coverState = authority_.laneCoverState()},
        authority_.currentBpm);
  }
  authority_.stageCombo = stageCombo_;
  authority_.stagePassedNotes = stagePassedNotes_;
  state_->applyAuthorityUpdate(authority_);
  skinGameplayGraphDirty_ =
      skinGameplayGraph_.setGauge(authority_.gaugeType,
                                  authority_.gaugeRules) ||
      skinGameplayGraphDirty_;
  initializeReplayGraphGaugeState();
}

void ReplayPlayfieldPresentation::initializeReplayGraphGaugeState() {
  if (replayGraphGaugeState_.has_value() || !authority_.gaugeRules.compiled) {
    return;
  }
  replayGraphGaugeState_.emplace(
      GameplayScoreConfig{.gaugeRules = authority_.gaugeRules,
                          .keyMode = chartModel_->keyCount});
  replayGraphGaugeState_->configureBoundedGaugeHistory(0);
  if (authority_.graphGaugeState.has_value()) {
    replayGraphGaugeState_->restoreGaugeState(*authority_.graphGaugeState);
  } else {
    replayGraphGaugeState_->configureGauge(
        authority_.gaugeType, authority_.gaugeAutoShift,
        authority_.gaugeRules.resolvedProfile,
        authority_.gaugeAutoShiftLowerBound);
    const int index = gaugeTypeIndex(authority_.gaugeType);
    replayGraphGaugeState_->gaugeType = authority_.gaugeType;
    replayGraphGaugeState_->currentGauge = authority_.currentGauge;
    if (index >= 0 &&
        static_cast<std::size_t>(index) <
            replayGraphGaugeState_->gaugeValues.size()) {
      replayGraphGaugeState_->gaugeValues[static_cast<std::size_t>(index)] =
          authority_.currentGauge;
    }
  }
  skinGameplayGraphDirty_ =
      skinGameplayGraph_.updateGaugeState(
          replayGraphGaugeState_->gaugeValues,
          replayGraphGaugeState_->gaugeType, authority_.gaugeRules) ||
      skinGameplayGraphDirty_;
}

const ChartVisualNote *
ReplayPlayfieldPresentation::replayNote(const ReplayEvent &event) const {
  if (event.noteTimeMicros < 0) {
    return nullptr;
  }
  const ChartVisualNoteSource expectedSource =
      event.action == ReplayEventAction::Mine ? ChartVisualNoteSource::Mine
                                               : ChartVisualNoteSource::Playable;
  const auto note = replayNotesByTimeLaneAndSource_.find(
      {.timeMicros = event.noteTimeMicros,
       .lane = event.lane,
       .source = expectedSource});
  return note == replayNotesByTimeLaneAndSource_.end() ? nullptr
                                                        : note->second;
}

NotePresentationState *
ReplayPlayfieldPresentation::noteState(ChartVisualId id) noexcept {
  const auto it = noteStates_.find(id);
  return it == noteStates_.end() ? nullptr : &it->second;
}

void ReplayPlayfieldPresentation::publishNoteState(ChartVisualId id) {
  if (const auto *current = noteState(id); current != nullptr) {
    state_->setNoteState(*current);
  }
}

void ReplayPlayfieldPresentation::setReplayGauge(
    const ReplayEvent &event, const ChartVisualNote *resolvedNote) {
  initializeReplayGraphGaugeState();
  advanceGameplayGraphTo(event.songTimeMicros);
  if (replayGraphGaugeState_.has_value()) {
    if (event.action == ReplayEventAction::Mine && resolvedNote != nullptr) {
      replayGraphGaugeState_->applyGaugeDelta(
          -static_cast<float>(resolvedNote->mineDamage));
    } else if (event.action == ReplayEventAction::Gauge &&
               (event.judgement == Great || event.judgement == Bad)) {
      replayGraphGaugeState_->applyGaugeJudgementRate(event.judgement, 0.5F);
    } else if (event.action != ReplayEventAction::Gauge &&
               event.judgement != None) {
      replayGraphGaugeState_->applyGaugeJudgement(event.judgement);
    }
    replayGraphGaugeState_->gaugeType = event.gaugeType;
    replayGraphGaugeState_->currentGauge = event.gauge;
    const int index = gaugeTypeIndex(event.gaugeType);
    if (index >= 0 &&
        static_cast<std::size_t>(index) <
            replayGraphGaugeState_->gaugeValues.size()) {
      replayGraphGaugeState_->gaugeValues[static_cast<std::size_t>(index)] =
          event.gauge;
      if (gaugeIsSurvival(event.gaugeType,
                          replayGraphGaugeState_->gaugeProfile) &&
          event.gauge <= 0.0F) {
        replayGraphGaugeState_
            ->gaugeSurvivalFailed[static_cast<std::size_t>(index)] = true;
      }
    }
    skinGameplayGraphDirty_ =
        skinGameplayGraph_.updateGaugeState(
            replayGraphGaugeState_->gaugeValues, event.gaugeType,
            authority_.gaugeRules) ||
        skinGameplayGraphDirty_;
  }
  authority_.gaugeType = event.gaugeType;
  authority_.currentGauge = event.gauge;
  state_->applyAuthorityUpdate(authority_);
}

void ReplayPlayfieldPresentation::advanceGameplayGraphTo(
    long long gameplayTimeMicros) {
  skinGameplayGraphDirty_ =
      skinGameplayGraph_.advanceGaugeHistoryTo(gameplayTimeMicros) ||
      skinGameplayGraphDirty_;
}

void ReplayPlayfieldPresentation::publishGameplayGraphState() {
  if (!skinGameplayGraphDirty_) {
    return;
  }
  state_->applyGameplayGraphState(skinGameplayGraph_.state());
  skinGameplayGraphDirty_ = false;
}

void ReplayPlayfieldPresentation::updateLongVisualState(
    const ChartVisualNote &note) {
  if (!isLongNote(note)) {
    return;
  }
  const auto *self = noteState(note.id);
  const auto *paired = noteState(note.pairId);
  const bool active = (self != nullptr && self->longActive) ||
                      (paired != nullptr && paired->longActive);
  if (auto *current = noteState(note.id); current != nullptr) {
    current->longActive = active;
    publishNoteState(note.id);
  }
  if (auto *pairedState = noteState(note.pairId); pairedState != nullptr) {
    pairedState->longActive = active;
    publishNoteState(note.pairId);
  }
}

void ReplayPlayfieldPresentation::setHcnHolding(const ChartVisualNote &note,
                                                bool holding) {
  if (note.longNoteMode != ChartLongNoteMode::HCN || !isLongNote(note)) {
    return;
  }
  const ChartVisualId headId =
      note.kind == ChartVisualNoteKind::LongHead ? note.id : note.pairId;
  if (auto pair = std::ranges::find(hcnPairs_, headId,
                                    &HcnPairPlaybackState::headId);
      pair != hcnPairs_.end()) {
    pair->holding = holding;
  }
}

void ReplayPlayfieldPresentation::clearHcnHoldingOnLane(int lane) {
  for (auto &pair : hcnPairs_) {
    if (pair.lane == lane) {
      pair.holding = false;
    }
  }
}

void ReplayPlayfieldPresentation::updateHcnVisualStates(
    long long visualTimeMicros) {
  for (const auto &pair : hcnPairs_) {
    auto *headState = noteState(pair.headId);
    auto *tailState = noteState(pair.tailId);
    if (headState == nullptr || tailState == nullptr) {
      continue;
    }
    const bool headReachedJudge = headState->judged || headState->dead ||
                                  pair.headTimeMicros <= visualTimeMicros;
    const auto lane = lanePressed_.find(pair.lane);
    const bool laneDown = lane != lanePressed_.end() && lane->second;
    const bool reactive = headReachedJudge && laneDown;
    const bool active = pair.holding || reactive;
    const bool damaged = headReachedJudge && !active;
    for (auto *endpoint : {headState, tailState}) {
      endpoint->longReactive = reactive;
      endpoint->longActive = active;
      endpoint->longDamaged = damaged;
      publishNoteState(endpoint->id);
    }
  }
}

void ReplayPlayfieldPresentation::markReplayMissedNote(
    const ChartVisualNote &note, long long judgedTimeMicros) {
  auto *current = noteState(note.id);
  if (current == nullptr) {
    return;
  }
  current->judged = true;
  current->playedTimeMicros = judgedTimeMicros;
  if (!isLongNote(note)) {
    current->dead = true;
    publishNoteState(note.id);
    return;
  }

  // This is the visual equivalent of the export reducer's
  // longNoteTailJudgedBeforeTiming()/markReplayMissedNote().  A tail missed
  // before its authored time stays non-dead; both endpoints lose holding.
  const bool tailJudgedBeforeTiming =
      note.kind == ChartVisualNoteKind::LongTail &&
      judgedTimeMicros < timelineTimeById_.at(note.timelineId);
  current->dead = !tailJudgedBeforeTiming;
  current->longActive = false;
  setHcnHolding(note, false);
  publishNoteState(note.id);
  if (auto *paired = noteState(note.pairId); paired != nullptr) {
    paired->longActive = false;
    publishNoteState(note.pairId);
  }
}

bool ReplayPlayfieldPresentation::applyReplayEvent(
    const ReplayEvent &event, const PlayfieldJudgeEventClock &clock,
    bool recordTimingSample) {
  const JudgeResult recordedJudge(event.judgement, event.diffMicros);
  const ChartVisualNote *resolvedGraphNote = replayNote(event);
  const bool sampleInputTiming = recordTimingSample && !replayAutoPlay_ &&
      judgement_indicator::recordsInputTiming(
          event.action, resolvedGraphNote != nullptr &&
              resolvedGraphNote->kind == ChartVisualNoteKind::LongTail &&
              isClassicLongNote(*resolvedGraphNote));
  const int keyMode = chartModel_->keyCount;
  const bool beatoraja = authority_.gaugeRules.ruleset == GameplayRuleset::Beatoraja;
  const bool pms = beatoraja && (keyMode == 9 || keyMode == 18);
  const bool vanishes = recordedJudge.isNotePlayed() &&
      !(pms && event.judgement == Bad && event.action == ReplayEventAction::Press);
  if (configuration_.pacemakerDisplayMode == pacemaker::DisplayMode::ScoreMinus &&
      resolvedGraphNote != nullptr && isClassicLongNote(*resolvedGraphNote) &&
      isLongNote(*resolvedGraphNote)) {
    const auto *head = resolvedGraphNote->kind == ChartVisualNoteKind::LongHead
                           ? resolvedGraphNote : notesById_.at(resolvedGraphNote->pairId);
    const auto index = static_cast<int>(head - chartModel_->notes.data());
    if (event.action == ReplayEventAction::Press && vanishes && head == resolvedGraphNote)
      scoreProjectionCache_.setClassic(index, event.judgement);
    else if (event.action == ReplayEventAction::Miss || event.action == ReplayEventAction::MultiBad ||
             (event.action == ReplayEventAction::Release && event.judgement != None))
      scoreProjectionCache_.resolveClassic(index);
  }
  const auto applyHud = [&]() -> bool {
    if (event.judgement == None) {
      if (event.action == ReplayEventAction::Miss) ++stagePassedNotes_;
      state_->observeCompletionProgress(stagePassedNotes_, clock.visualTimeMicros);
      return false;
    }
    if (vanishes) ++stagePassedNotes_;
    if (recordedJudge.isComboBreak() ||
        (event.judgement == Kpoor && beatoraja &&
         (keyMode == 5 || keyMode == 10 || pms))) {
      stageCombo_ = 0;
    } else if (event.judgement != Kpoor) {
      ++stageCombo_;
    }
    progressiveMaximumCombo_ =
        std::max(progressiveMaximumCombo_, event.combo);
    if (resolvedGraphNote != nullptr) {
      skinGameplayGraph_.applyJudge(resolvedGraphNote->id, recordedJudge);
      skinGameplayGraphDirty_ = true;
    }
    events_->onLaneJudge(event.lane, recordedJudge, event.combo, event.score,
                         clock, sampleInputTiming);
    state_->observeCompletionProgress(stagePassedNotes_, clock.visualTimeMicros);
    setReplayGauge(event, resolvedGraphNote);
    return true;
  };

  switch (event.action) {
  case ReplayEventAction::MultiBad: {
    if (const auto *note = replayNote(event); note != nullptr) {
      if (auto *current = noteState(note->id); current != nullptr) {
        current->judged = true;
        current->playedTimeMicros = event.judgeTimeMicros;
        publishNoteState(note->id);
      }
      if (note->kind == ChartVisualNoteKind::LongHead && isClassicLongNote(*note)) {
        if (auto *tail = noteState(note->pairId);
            tail != nullptr && !tail->judged) {
          tail->judged = true;
          tail->playedTimeMicros = event.judgeTimeMicros;
          publishNoteState(note->pairId);
        }
      }
    }
    return applyHud();
  }
  case ReplayEventAction::Press: {
    const bool pressed = event.audioLanePressed.value_or(true);
    lanePressed_[event.lane] = pressed;
    bool suppressHudForLongNoteHead = false;
    if (const auto *note = replayNote(event); note != nullptr) {
      if (isLongNote(*note)) {
        suppressHudForLongNoteHead =
            note->kind == ChartVisualNoteKind::LongHead &&
            vanishes && isClassicLongNote(*note);
        if (vanishes &&
            note->kind == ChartVisualNoteKind::LongHead) {
          if (auto *current = noteState(note->id); current != nullptr) {
            current->judged = true;
            current->playedTimeMicros = event.judgeTimeMicros;
            current->longActive = true;
            setHcnHolding(*note, true);
            publishNoteState(note->id);
            updateLongVisualState(*note);
          }
        }
      } else if (vanishes) {
        if (auto *current = noteState(note->id); current != nullptr) {
          current->judged = true;
          current->playedTimeMicros = event.judgeTimeMicros;
          publishNoteState(note->id);
        }
      }
    }
    const bool appliedHud = !suppressHudForLongNoteHead && applyHud();
    if (suppressHudForLongNoteHead && sampleInputTiming) {
      events_->onTimingSample(recordedJudge, clock);
    }
    if (pressed)
      events_->onLanePressed(event.lane, recordedJudge, clock.visualTimeMicros);
    else
      events_->onLaneReleased(event.lane, clock.visualTimeMicros);
    return appliedHud;
  }
  case ReplayEventAction::Release: {
    const bool pressed = event.audioLanePressed.value_or(false);
    lanePressed_[event.lane] = pressed;
    if (!pressed) clearHcnHoldingOnLane(event.lane);
    if (const auto *note = replayNote(event);
        note != nullptr && isLongNote(*note) && event.judgement != None &&
        note->kind == ChartVisualNoteKind::LongTail) {
      if (auto *current = noteState(note->id);
          current != nullptr && current->longActive) {
        current->judged = true;
        current->playedTimeMicros = event.judgeTimeMicros;
        current->longActive = false;
        publishNoteState(note->id);
        if (auto *paired = noteState(note->pairId); paired != nullptr) {
          paired->longActive = false;
          publishNoteState(note->pairId);
        }
      }
    }
    const bool appliedHud = applyHud();
    if (!pressed) events_->onLaneReleased(event.lane, clock.visualTimeMicros);
    return appliedHud;
  }
  case ReplayEventAction::Miss:
    if (const auto *note = replayNote(event); note != nullptr) {
      markReplayMissedNote(*note, event.judgeTimeMicros);
    }
    return applyHud();
  case ReplayEventAction::Mine:
    if (const auto *note = replayNote(event); note != nullptr) {
      if (auto *current = noteState(note->id); current != nullptr) {
        current->judged = true;
        current->dead = true;
        current->playedTimeMicros = event.judgeTimeMicros;
        publishNoteState(note->id);
      }
    }
    setReplayGauge(event, resolvedGraphNote);
    return false;
  case ReplayEventAction::Gauge:
    setReplayGauge(event, resolvedGraphNote);
    return false;
  }
  return false;
}

void ReplayPlayfieldPresentation::releaseDueClassicLongNoteTails(
    long long gameplayTimeMicros) {
  while (classicLongTailCursor_ < classicLongTailIds_.size()) {
    const ChartVisualId tailId = classicLongTailIds_[classicLongTailCursor_];
    const auto *note = notesById_.at(tailId);
    const long long timelineTime = timelineTimeById_.at(note->timelineId);
    if (timelineTime > gameplayTimeMicros) {
      break;
    }
    if (auto *tail = noteState(tailId);
        tail != nullptr && !tail->judged && tail->longActive) {
      // This is the visual-state equivalent of LongNote::Release() in the
      // legacy exporter: the tail is played at its authored time and both
      // endpoints stop holding without an extra replay judgement.
      tail->judged = true;
      tail->playedTimeMicros = timelineTime;
      tail->longActive = false;
      publishNoteState(tailId);
      if (auto *head = noteState(note->pairId); head != nullptr) {
        head->longActive = false;
        publishNoteState(note->pairId);
      }
    }
    ++classicLongTailCursor_;
  }
}

PresentationFrameResult ReplayPlayfieldPresentation::renderFrame(
    RenderContext &context, PlayfieldFrameClock clock,
    const PlayfieldProjectionRequest &request) {
  builtIn_->applyLaneCoverState(authority_.laneCoverState());
  state_->applyAuthorityUpdate(authority_);
  advanceGameplayGraphTo(clock.gameplayTimeMicros);
  publishGameplayGraphState();
  updateHcnVisualStates(clock.visualTimeMicros);
  PlayfieldVisualState state = state_->captureForPresentation(clock);
  PlayfieldProjectionRequest effectiveRequest = request;
  effectiveRequest.bpmGuideEnabled =
      effectiveRequest.bpmGuideEnabled || configuration_.bpmGuideEnabled;
  effectiveRequest.showPastNormalNotes =
      effectiveRequest.showPastNormalNotes || configuration_.showPastNotes;
  effectiveRequest.constantScroll = configuration_.constantScroll;
  effectiveRequest.constantDurationMilliseconds =
      configuration_.visibleTimeDurationMilliseconds;
  effectiveRequest.constantFadeInMilliseconds =
      configuration_.constantFadeInMilliseconds;
  // A selected skin consumes generic DTOs only. BMSRenderer's compatibility
  // plan remains necessary for built-in replay frames because parser note
  // state is intentionally immutable in this adapter.
  effectiveRequest.buildBuiltInPlan =
      coordinator_->activeMode() != PresentationMode::Skin;
  if (!effectiveRequest.builtInTraversal) {
    effectiveRequest.builtInTraversal = builtIn_->projectionTraversal();
  }
  if (effectiveRequest.latePoorTimingMicros == 0) {
    effectiveRequest.latePoorTimingMicros =
        builtIn_->projectionLatePoorTimingMicros();
  }
  if (!effectiveRequest.pmsPoorDestination) {
    effectiveRequest.pmsPoorDestination =
        coordinator_->pmsPoorDestinationGeometry();
  }
  const PlayfieldProjectionResult projection =
      projection_->project(*chartModel_, state, effectiveRequest);
#if defined(ASOBMASHOW_REPLAY_PLAYFIELD_PRESENTATION_TESTING)
  lastFrameBuiltBuiltInPlanForTesting_ = !projection.builtInPlan.entries.empty();
  lastProjectionForTesting_ = projection;
#endif
  (void)coordinator_->prepareFrame(state, projection);
  return coordinator_->render(context);
}

BMSRenderer &ReplayPlayfieldPresentation::builtInRenderer() noexcept {
  return *builtIn_;
}

#if defined(ASOBMASHOW_REPLAY_PLAYFIELD_PRESENTATION_TESTING)
PlayfieldVisualState ReplayPlayfieldPresentation::captureVisualStateForTesting(
    PlayfieldFrameClock clock) {
  advanceGameplayGraphTo(clock.gameplayTimeMicros);
  publishGameplayGraphState();
  updateHcnVisualStates(clock.visualTimeMicros);
  return state_->capture(clock);
}
#endif
