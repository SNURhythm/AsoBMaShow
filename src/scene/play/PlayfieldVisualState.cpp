#include "PlayfieldVisualState.h"

#include "TouchVisualizationTiming.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace {

constexpr long long kTouchPointReleaseLingerMicros = 180'000;

bool sameTarget(const pacemaker::Target &left,
                const pacemaker::Target &right) {
  return left.enabled == right.enabled && left.label == right.label &&
         left.finalScore == right.finalScore && left.maxScore == right.maxScore &&
         left.totalNotes == right.totalNotes &&
         left.usesReplayProgression == right.usesReplayProgression &&
         left.scoreAfterNotes == right.scoreAfterNotes;
}

bool sameSnapshot(const pacemaker::Snapshot &left,
                  const pacemaker::Snapshot &right) {
  return left.enabled == right.enabled && left.label == right.label &&
         left.currentScore == right.currentScore &&
         left.targetScore == right.targetScore &&
         left.finalTargetScore == right.finalTargetScore &&
         left.maxScore == right.maxScore && left.delta == right.delta &&
         left.playedNotes == right.playedNotes &&
         left.totalNotes == right.totalNotes &&
         left.usesReplayProgression == right.usesReplayProgression &&
         left.pendingScoreLoss == right.pendingScoreLoss &&
         left.scoreStopped == right.scoreStopped;
}

} // namespace

bool PlayfieldAuthorityUpdate::operator==(
    const PlayfieldAuthorityUpdate &other) const {
  return currentBpm == other.currentBpm &&
         currentScrollRate == other.currentScrollRate &&
         currentSpeedMultiplier == other.currentSpeedMultiplier &&
         judgementCounters == other.judgementCounters &&
         judgementFastSlowCounters == other.judgementFastSlowCounters &&
         comboBreak == other.comboBreak && gaugeType == other.gaugeType &&
         maximumCombo == other.maximumCombo &&
         stageCombo == other.stageCombo &&
         stagePassedNotes == other.stagePassedNotes &&
         bestScore == other.bestScore &&
         persistedScore == other.persistedScore &&
         rivalScore == other.rivalScore &&
         playerScoreHistory == other.playerScoreHistory &&
         sameTarget(bestScoreTarget, other.bestScoreTarget) &&
         gaugeAutoShift == other.gaugeAutoShift &&
         gaugeAutoShiftLowerBound == other.gaugeAutoShiftLowerBound &&
         currentGauge == other.currentGauge && gaugeRules == other.gaugeRules &&
         graphGaugeState == other.graphGaugeState &&
         sameTarget(pacemakerTarget, other.pacemakerTarget) &&
         sameSnapshot(pacemakerStatus, other.pacemakerStatus) &&
         goalPacemakerSelected == other.goalPacemakerSelected &&
         skinIrTarget == other.skinIrTarget &&
         player1RandomOption == other.player1RandomOption &&
         player2RandomOption == other.player2RandomOption &&
         doublePlayOption == other.doublePlayOption &&
         targetPlayOption == other.targetPlayOption &&
         songReviewFavorite == other.songReviewFavorite &&
         chartHasDocument == other.chartHasDocument &&
         stageFileAvailable == other.stageFileAvailable &&
         backBmpAvailable == other.backBmpAvailable &&
         playerName == other.playerName &&
         irProviderName == other.irProviderName &&
         irAccountName == other.irAccountName &&
         ((presentationMetadata && presentationMetadata == other.presentationMetadata) ||
          resolvedPlayOptionLabel() == other.resolvedPlayOptionLabel()) &&
         tableName == other.tableName && tableLevel == other.tableLevel &&
         tableFullName == other.tableFullName &&
         currentFramesPerSecond == other.currentFramesPerSecond &&
         modeFilterName == other.modeFilterName && sortId == other.sortId &&
         difficultyFilterName == other.difficultyFilterName &&
         chartReplicationMode == other.chartReplicationMode &&
         skinTargetId == other.skinTargetId &&
         skinTargetList == other.skinTargetList &&
         applicationUptimeMillis == other.applicationUptimeMillis &&
         autoPlayMarkVisible == other.autoPlayMarkVisible &&
         completionCelebrationEligible == other.completionCelebrationEligible &&
         completionFinishEligible == other.completionFinishEligible &&
         gameplayMode == other.gameplayMode &&
         loadingState == other.loadingState &&
         courseMode == other.courseMode &&
         courseStageIndex == other.courseStageIndex &&
         courseStageCount == other.courseStageCount &&
         ((presentationMetadata && presentationMetadata == other.presentationMetadata) ||
          resolvedCourseStageTitles() == other.resolvedCourseStageTitles()) &&
         startLaneIndicators == other.startLaneIndicators &&
         startLaneIndicatorsVisible == other.startLaneIndicatorsVisible &&
         laneCoverPercent == other.laneCoverPercent &&
         laneCoverEnabled == other.laneCoverEnabled &&
         liftEnabled == other.liftEnabled && liftRatio == other.liftRatio &&
         hiddenEnabled == other.hiddenEnabled &&
         hiddenRatio == other.hiddenRatio &&
         failureAnimationActive == other.failureAnimationActive &&
         laneCoverAdjustmentHeld == other.laneCoverAdjustmentHeld &&
         laneCoverChanged == other.laneCoverChanged &&
         laneCoverChangeKind == other.laneCoverChangeKind &&
         resetLaneCoverVisibleTimeReference ==
             other.resetLaneCoverVisibleTimeReference &&
         practiceMenuActive == other.practiceMenuActive &&
         originalPracticeTotalNotes == other.originalPracticeTotalNotes;
}

PlayfieldVisualStateStore::PlayfieldVisualStateStore(
    const PlayfieldChartVisualModel &model) {
  resetModel(model);
}

void PlayfieldVisualStateStore::resetModel(
    const PlayfieldChartVisualModel &model) {
  authority_ = {};
  laneOrder_ = model.laneOrder;
  laneIndices_.clear();
  laneIndices_.reserve(laneOrder_.size());
  lanes_.assign(laneOrder_.size(), {});
  for (std::size_t index = 0; index < laneOrder_.size(); ++index) {
    laneIndices_.emplace(laneOrder_[index], index);
  }

  notes_ = std::make_shared<std::vector<NotePresentationState>>();
  notes_->reserve(model.notes.size());
  auto noteIndices =
      std::make_shared<std::unordered_map<ChartVisualId, std::size_t>>();
  noteIndices->reserve(model.notes.size());
  for (const auto &note : model.notes) {
    noteIndices->emplace(note.id, notes_->size());
    notes_->push_back({.id = note.id});
  }
  noteIndices_ = std::move(noteIndices);
  longNoteSources_.clear();
  longNoteLanes_.clear();
  longNoteLanes_.resize(laneOrder_.size());
  std::unordered_map<ChartVisualId, long long> timelineTimes;
  for (const auto &timeline : model.timelines) {
    timelineTimes.emplace(timeline.id, timeline.timeMicros);
  }
  completionFinalTailMicros_.reset();
  for (const auto &note : model.notes) {
    const auto lane = laneIndices_.find(note.lane);
    const auto time = timelineTimes.find(note.timelineId);
    if (!note.inActiveSlot || note.kind != ChartVisualNoteKind::LongHead ||
        lane == laneIndices_.end() || time == timelineTimes.end()) {
      continue;
    }
    // A miss or early release can resolve scoring before this authored tail.
    // Follow active heads so pair-only tails count, but overwritten heads do not.
    if (note.source == ChartVisualNoteSource::Playable) {
      const auto pair = noteIndices_->find(note.pairId);
      if (pair != noteIndices_->end()) {
        const auto &tail = model.notes[pair->second];
        const auto tailTime = timelineTimes.find(tail.timelineId);
        if (tail.kind == ChartVisualNoteKind::LongTail && tailTime != timelineTimes.end()) {
          completionFinalTailMicros_ = completionFinalTailMicros_
              ? std::max(*completionFinalTailMicros_, tailTime->second) : tailTime->second;
        }
      }
    }
    const bool hcn = note.longNoteMode == ChartLongNoteMode::HCN;
    longNoteSources_.emplace(note.id, LongNoteSource{lane->second, time->second, hcn});
    if (hcn) {
      longNoteLanes_[lane->second].hcnReachTimes.insert(time->second);
      longNoteLanes_[lane->second].unheldHcnReachTimes.insert(time->second);
    }
  }
  skinGameplayChartGraph_ =
      std::make_shared<SkinGameplayChartGraphState>(model.skinGameplayGraph);
  SkinGameplayGraphAccumulator initialGraph(
      model.skinGameplayGraph.judgementNotes,
      model.skinGameplayGraph.judgementDistributionSeconds, {}, 0);
  skinGameplayDynamicGraph_ =
      std::make_shared<SkinGameplayDynamicGraphState>(initialGraph.state());
  replayTouchSamples_.reset();
  replayTouchCursor_ = 0;
  lastReplayTouchTimeMicros_ = -1;
  replayTouches_ = {};
  liveTouches_ = {};
  touches_.clear();
  bgaMissTracker_.reset();
  completionTracker_.reset(model.staticMetadata.totalNotes);
  authoritativeCompletionCelebration_.reset();
  judgeSequence_ = 0;
  lastJudge_ = JudgeResult(None, 0);
  lastJudgeVisualMicros_ = kPlayfieldTimestampOff;
  judgementIndicatorSamples_ = {};
  judgementIndicatorSampleCount_ = 0;
  nextJudgementIndicatorSample_ = 0;
  judgementIndicatorAverageBeforeSamples_ = {};
  combo_ = 0;
  score_ = 0;
  fastSlowMicros_ = 0;
  sceneStartMicros_ = kPlayfieldTimestampOff;
  playStartMicros_ = kPlayfieldTimestampOff;
}

void PlayfieldVisualStateStore::setConfiguration(
    const PlayfieldPresentationConfig &configuration) {
  configuration_ = configuration;
}

void PlayfieldVisualStateStore::applyAuthorityUpdate(
    const PlayfieldAuthorityUpdate &update) {
  authority_ = update;
}

void PlayfieldVisualStateStore::applyGameplayGraphState(
    const SkinGameplayDynamicGraphState &state) {
  skinGameplayDynamicGraph_ =
      std::make_shared<SkinGameplayDynamicGraphState>(state);
}

void PlayfieldVisualStateStore::setNoteState(NotePresentationState state) {
  if (!noteIndices_) {
    return;
  }
  const auto it = noteIndices_->find(state.id);
  if (it == noteIndices_->end()) {
    return;
  }
  if ((*notes_)[it->second] == state) {
    return;
  }
  detachNoteSnapshot();
  updateLongNoteActivity((*notes_)[it->second], state);
  (*notes_)[it->second] = state;
}

void PlayfieldVisualStateStore::updateLongNoteActivity(
    const NotePresentationState &before, const NotePresentationState &after) {
  const auto found = longNoteSources_.find(after.id);
  if (found == longNoteSources_.end()) {
    return;
  }
  const auto &source = found->second;
  auto &lane = longNoteLanes_[source.laneIndex];
  if (before.longActive) --lane.holding;
  if (after.longActive) ++lane.holding;
  if (!source.hcn) {
    return;
  }
  const auto reachTime = [&](const NotePresentationState &state) {
    return state.judged || state.dead
        ? std::numeric_limits<long long>::min() : source.timeMicros;
  };
  const auto previousTime = reachTime(before);
  const auto nextTime = reachTime(after);
  if (previousTime != nextTime) {
    lane.hcnReachTimes.erase(lane.hcnReachTimes.find(previousTime));
    lane.hcnReachTimes.insert(nextTime);
  }
  if (previousTime != nextTime || before.longActive != after.longActive) {
    if (!before.longActive) {
      lane.unheldHcnReachTimes.erase(lane.unheldHcnReachTimes.find(previousTime));
    }
    if (!after.longActive) {
      lane.unheldHcnReachTimes.insert(nextTime);
    }
  }
}

void PlayfieldVisualStateStore::setNoteStates(
    std::vector<NotePresentationState> states) {
  for (auto &state : states) {
    setNoteState(std::move(state));
  }
}

void PlayfieldVisualStateStore::setSceneStartMicros(long long value) noexcept {
  sceneStartMicros_ = value;
}

void PlayfieldVisualStateStore::setPlayStartMicros(long long value) noexcept {
  playStartMicros_ = value;
}

void PlayfieldVisualStateStore::setReplayTouchSamples(
    std::vector<ReplayTouchSample> samples) {
  setReplayTouchTimeline(makeReplayTouchTimeline(std::move(samples)));
}

void PlayfieldVisualStateStore::setReplayTouchTimeline(
    ReplayTouchTimeline samples) {
  replayTouchSamples_ = std::move(samples);
  replayTouchCursor_ = 0;
  lastReplayTouchTimeMicros_ = -1;
  replayTouches_ = {};
  touches_.clear();
}

void PlayfieldVisualStateStore::applyTouchSample(
    TouchLifecycle &lifecycle, const ReplayTouchSample &sample) {
  PresentationTouchPoint point{
      .fingerId = sample.fingerId,
      .action = sample.action,
      .normalizedX = std::clamp(sample.x, 0.0F, 1.0F),
      .normalizedY = std::clamp(sample.y, 0.0F, 1.0F),
      .songTimeMicros = sample.songTimeMicros,
  };

  switch (sample.action) {
  case ReplayTouchAction::Move:
    if (!lifecycle.active.contains(sample.fingerId) &&
        !lifecycle.cancelled.contains(sample.fingerId)) {
      return;
    }
    [[fallthrough]];
  case ReplayTouchAction::Down:
    lifecycle.cancelled.erase(sample.fingerId);
    lifecycle.active[sample.fingerId] = point;
    break;
  case ReplayTouchAction::Up:
  case ReplayTouchAction::Cancel:
    if (sample.action == ReplayTouchAction::Cancel) {
      lifecycle.cancelled.insert(sample.fingerId);
    } else {
      lifecycle.cancelled.erase(sample.fingerId);
    }
    lifecycle.active.erase(sample.fingerId);
    lifecycle.released.push_back(point);
    break;
  }
}

void PlayfieldVisualStateStore::pruneReleasedTouches(
    TouchLifecycle &lifecycle, long long currentTimeMicros) {
  lifecycle.released.erase(
      std::remove_if(
          lifecycle.released.begin(), lifecycle.released.end(),
          [currentTimeMicros](const PresentationTouchPoint &point) {
            return touch_visualization_timing::shouldPruneReleasedTouch(
                true, point.songTimeMicros, currentTimeMicros,
                kTouchPointReleaseLingerMicros);
          }),
      lifecycle.released.end());
}

void PlayfieldVisualStateStore::advanceReplayTouches(
    long long replayTouchTimeMicros) const {
  if (replayTouchTimeMicros < lastReplayTouchTimeMicros_) {
    replayTouchCursor_ = 0;
    replayTouches_ = {};
  }
  lastReplayTouchTimeMicros_ = replayTouchTimeMicros;

  while (replayTouchSamples_ && replayTouchCursor_ < replayTouchSamples_->size() &&
         (*replayTouchSamples_)[replayTouchCursor_].songTimeMicros <=
             replayTouchTimeMicros) {
    applyTouchSample(replayTouches_, (*replayTouchSamples_)[replayTouchCursor_]);
    ++replayTouchCursor_;
  }
}

void PlayfieldVisualStateStore::captureTouches(
    long long replayTouchTimeMicros) const {
  advanceReplayTouches(replayTouchTimeMicros);
  pruneReleasedTouches(replayTouches_, replayTouchTimeMicros);
  pruneReleasedTouches(liveTouches_, replayTouchTimeMicros);

  touches_.clear();
  const auto append = [this](const TouchLifecycle &lifecycle) {
    touches_.insert(touches_.end(), lifecycle.released.begin(),
                    lifecycle.released.end());
    for (const auto &[fingerId, point] : lifecycle.active) {
      (void)fingerId;
      touches_.push_back(point);
    }
  };
  append(replayTouches_);
  append(liveTouches_);
  std::sort(touches_.begin(), touches_.end(),
            [](const PresentationTouchPoint &left,
               const PresentationTouchPoint &right) {
              if (left.fingerId != right.fingerId) {
                return left.fingerId < right.fingerId;
              }
              if (left.songTimeMicros != right.songTimeMicros) {
                return left.songTimeMicros < right.songTimeMicros;
              }
              return static_cast<int>(left.action) <
                     static_cast<int>(right.action);
            });
}

void PlayfieldVisualStateStore::setLiveTouchPoint(
    long long fingerId, ReplayTouchAction action, float x, float y,
    long long songTimeMicros) {
  applyTouchSample(liveTouches_, {.action = action,
                                  .fingerId = fingerId,
                                  .songTimeMicros = songTimeMicros,
                                  .x = x,
                                  .y = y});
}

void PlayfieldVisualStateStore::clearLiveTouchPoints() {
  liveTouches_ = {};
  touches_.clear();
}

PlayfieldVisualState
PlayfieldVisualStateStore::capture(PlayfieldFrameClock clock,
                                   bool includeNotes) const {
  if (configuration_.touchVisualizationEnabled) {
    captureTouches(clock.replayTouchTimeMicros);
  } else {
    touches_.clear();
    // Live releases still expire while hidden. Replay input catches up
    // from the last visible cursor on demand, including after a rewind.
    pruneReleasedTouches(liveTouches_, clock.replayTouchTimeMicros);
  }
  auto completion = authoritativeCompletionCelebration_.value_or(completionTracker_.state());
  if (authority_.failureAnimationActive ||
      (!authority_.completionCelebrationEligible && !authority_.completionFinishEligible)) {
    completion = {};
  } else if (!authority_.completionCelebrationEligible &&
             completion.achievement != completion_celebration::Achievement::None) {
    completion.achievement = completion_celebration::Achievement::Finish;
  }
  if (completion.achievement == completion_celebration::Achievement::Finish &&
      completionFinalTailMicros_) {
    // Gate presentation only, including worker events and assisted downgrades.
    // A future start lets the normal animation clock wait without another judge
    // event; once reached, its age starts at zero instead of skipping the effect.
    const auto tailVisualMicros = clock.visualTimeMicros +
        (*completionFinalTailMicros_ - clock.gameplayTimeMicros);
    completion.startMicros = std::max(completion.startMicros, tailVisualMicros);
  }
  PlayfieldVisualState result{
      .clock = clock,
      .configuration = configuration_,
      .authority = authority_,
      .lanes = lanes_,
      .notes = includeNotes && notes_ ? *notes_
                                      : std::vector<NotePresentationState>{},
      .touches = touches_,
      .skinGameplayGraph =
          {.chart = skinGameplayChartGraph_,
           .dynamic = skinGameplayDynamicGraph_},
      .lastJudge = lastJudge_,
      .lastJudgeVisualMicros = lastJudgeVisualMicros_,
      .bgaMiss = bgaMissTracker_.snapshot(),
      .completionCelebration = completion,
      .combo = combo_,
      .score = score_,
      .fastSlowMicros = fastSlowMicros_,
      .sceneStartMicros = sceneStartMicros_,
      .playStartMicros = playStartMicros_,
  };

  result.judgementIndicatorSampleCount = judgementIndicatorSampleCount_;
  result.judgementIndicatorAverageBeforeSamples = judgementIndicatorAverageBeforeSamples_;
  const std::size_t firstSample =
      judgementIndicatorSampleCount_ ==
              judgement_indicator::kRecentTimingSampleCapacity
          ? nextJudgementIndicatorSample_
          : 0;
  for (std::size_t index = 0; index < judgementIndicatorSampleCount_;
       ++index) {
    result.judgementIndicatorSamples[index] =
        judgementIndicatorSamples_[
            (firstSample + index) %
            judgement_indicator::kRecentTimingSampleCapacity];
  }
  return result;
}

PlayfieldVisualState PlayfieldVisualStateStore::captureForPresentation(
    PlayfieldFrameClock clock,
    std::optional<long long> realtimeNoteDisplayMicros) const {
  PlayfieldVisualState result = capture(clock, false);
  result.noteSnapshot = notes_;
  result.noteSnapshotIndices = noteIndices_;
  if (realtimeNoteDisplayMicros) {
    auto &activity = result.realtimeLongNoteLanes.emplace();
    activity.reserve(laneOrder_.size());
    for (std::size_t index = 0; index < laneOrder_.size(); ++index) {
      const auto &lane = longNoteLanes_[index];
      const bool pressed = lanes_[index].pressed;
      const bool reactive = pressed && !lane.hcnReachTimes.empty() &&
          *lane.hcnReachTimes.begin() <= *realtimeNoteDisplayMicros;
      const bool damaged = !pressed && !lane.unheldHcnReachTimes.empty() &&
          *lane.unheldHcnReachTimes.begin() <= *realtimeNoteDisplayMicros;
      activity.push_back({laneOrder_[index], pressed,
                          lane.holding != 0 || reactive, damaged, reactive});
    }
  }
  return result;
}

void PlayfieldVisualStateStore::detachNoteSnapshot() {
  if (!notes_) {
    notes_ = std::make_shared<std::vector<NotePresentationState>>();
    return;
  }
  if (notes_.use_count() != 1) {
    notes_ = std::make_shared<std::vector<NotePresentationState>>(*notes_);
  }
}

void PlayfieldVisualStateStore::onLanePressed(int lane, JudgeResult judge,
                                               long long eventMicros) {
  const auto it = laneIndices_.find(lane);
  if (it == laneIndices_.end()) {
    return;
  }
  auto &state = lanes_[it->second];
  state.pressed = true;
  state.lastPressedJudge = judge;
  // JudgeManager.updateMicro uses `judge == 0 ? 1 : judge * 2 +
  // (mfast > 0 ? 0 : 1)` and does not overwrite the stored lane value for
  // Kpoor.  Aso's Diff is negative for fast, the inverse of upstream mfast.
  if (judge.judgement == PGreat) {
    state.beatorajaJudgeValue = 1;
  } else if (judge.judgement != None && judge.judgement != Kpoor) {
    state.beatorajaJudgeValue = static_cast<int>(judge.judgement) * 2 +
                                (judge.Diff < 0 ? 0 : 1);
  }
  state.pressMicros = eventMicros;
  if (judge.judgement != None) {
    state.bombMicros = eventMicros;
    state.keybomb = {judge.judgement, eventMicros};
  }
}

void PlayfieldVisualStateStore::onLaneReleased(int lane,
                                                long long eventMicros) {
  const auto it = laneIndices_.find(lane);
  if (it == laneIndices_.end()) {
    return;
  }
  auto &state = lanes_[it->second];
  state.pressed = false;
  state.releaseMicros = eventMicros;
}

void PlayfieldVisualStateStore::onLaneJudge(
    int lane, JudgeResult judge, int combo, int score,
    PlayfieldJudgeEventClock clock, bool recordTimingSample) {
  onJudge(judge, combo, score, clock, recordTimingSample);
  const auto found = laneIndices_.find(lane);
  if (judge.judgement == None || found == laneIndices_.end()) return;
  lanes_[found->second].keybomb = {judge.judgement, clock.visualTimeMicros};
  lanes_[found->second].lastJudgement = {
      .judgement = judge.judgement,
      .combo = combo,
      .fastSlowMicros = fastSlowMicros_,
      .visualMicros = clock.visualTimeMicros,
      .sequence = ++judgeSequence_};
}

void PlayfieldVisualStateStore::onTimingSample(
    JudgeResult judge, PlayfieldJudgeEventClock clock) {
  if (judge.judgement == None) {
    return;
  }
  if (judgementIndicatorSampleCount_ == judgementIndicatorSamples_.size()) {
    const auto &evicted = judgementIndicatorSamples_[nextJudgementIndicatorSample_];
    if (evicted.judge.judgement != Kpoor) {
      judgementIndicatorAverageBeforeSamples_.add(
          evicted.judge.Diff, evicted.visualTimeMicros);
    }
  }
  judgementIndicatorSamples_[nextJudgementIndicatorSample_] = {
      .judge = judge,
      .visualTimeMicros = clock.visualTimeMicros,
  };
  nextJudgementIndicatorSample_ =
      (nextJudgementIndicatorSample_ + 1) %
      judgement_indicator::kRecentTimingSampleCapacity;
  judgementIndicatorSampleCount_ = std::min(
      judgementIndicatorSampleCount_ + 1,
      judgement_indicator::kRecentTimingSampleCapacity);
}

void PlayfieldVisualStateStore::onJudge(JudgeResult judge, int combo,
                                        int score,
                                        PlayfieldJudgeEventClock clock,
                                        bool recordTimingSample) {
  bgaMissTracker_.onJudge(judge, combo, clock);
  if (judge.judgement == None) {
    return;
  }
  lastJudge_ = judge;
  lastJudgeVisualMicros_ = clock.visualTimeMicros;
  completionTracker_.observe(judge.judgement, combo, clock.visualTimeMicros,
                              authority_.gaugeRules.ruleset == GameplayRuleset::Beatoraja);
  if (recordTimingSample) {
    onTimingSample(judge, clock);
  }
  combo_ = combo;
  score_ = score;
  fastSlowMicros_ = static_cast<int>(std::clamp(
      judge.Diff,
      static_cast<long long>(std::numeric_limits<int>::min()),
      static_cast<long long>(std::numeric_limits<int>::max())));
}

PlayfieldPresentationEventFanout::PlayfieldPresentationEventFanout(
    PlayfieldVisualStateStore &state,
    IPlayfieldPresentationEvents &presentation)
    : state_(state), presentation_(&presentation) {}

void PlayfieldPresentationEventFanout::setPresentationSink(
    IPlayfieldPresentationEvents &presentation) noexcept {
  presentation_ = &presentation;
}

void PlayfieldPresentationEventFanout::onLanePressed(int lane,
                                                      JudgeResult judge,
                                                      long long eventMicros) {
  state_.onLanePressed(lane, judge, eventMicros);
  presentation_->onLanePressed(lane, judge, eventMicros);
}

void PlayfieldPresentationEventFanout::onLaneReleased(int lane,
                                                       long long eventMicros) {
  state_.onLaneReleased(lane, eventMicros);
  presentation_->onLaneReleased(lane, eventMicros);
}

void PlayfieldPresentationEventFanout::onTimingSample(
    JudgeResult judge, PlayfieldJudgeEventClock clock) {
  state_.onTimingSample(judge, clock);
  presentation_->onTimingSample(judge, clock);
}

void PlayfieldPresentationEventFanout::onJudge(
    JudgeResult judge, int combo, int score, PlayfieldJudgeEventClock clock,
    bool recordTimingSample) {
  state_.onJudge(judge, combo, score, clock, recordTimingSample);
  presentation_->onJudge(judge, combo, score, clock, recordTimingSample);
}

void PlayfieldPresentationEventFanout::onLaneJudge(
    int lane, JudgeResult judge, int combo, int score,
    PlayfieldJudgeEventClock clock, bool recordTimingSample) {
  state_.onLaneJudge(lane, judge, combo, score, clock, recordTimingSample);
  presentation_->onLaneJudge(lane, judge, combo, score, clock, recordTimingSample);
}
