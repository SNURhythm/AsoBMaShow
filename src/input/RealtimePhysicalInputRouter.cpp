#include "RealtimePhysicalInputRouter.h"

#include <algorithm>
#include <utility>

namespace input {

std::map<int, RealtimePhysicalInputRouter::TrackedLaneState>
RealtimePhysicalInputRouter::makeTrackedLanes(
    const InputProfile &profile, const std::vector<InputScope> &activeScopes) {
  std::map<int, TrackedLaneState> tracked;
  for (const auto &binding : profile.bindings) {
    if (std::ranges::find(activeScopes, binding.scope) == activeScopes.end()) {
      continue;
    }
    int lane = -1;
    if (binding.action.kind == LogicalActionKind::Lane) {
      lane = binding.action.lane;
    } else if (binding.action.kind == LogicalActionKind::ScratchClockwise ||
               binding.action.kind ==
                   LogicalActionKind::ScratchCounterClockwise) {
      lane = LogicalGameplayInputAdapter::physicalScratchLane(binding.scope);
    }
    if (lane >= 0) {
      tracked.try_emplace(lane);
    }
  }
  return tracked;
}

RealtimePhysicalInputRouter::RealtimePhysicalInputRouter(
    const InputProfile &profile, std::vector<InputScope> activeScopes,
    Sink sink)
    : sink_(std::move(sink)),
      trackedLanes_(makeTrackedLanes(profile, activeScopes)),
      pipeline_(*this, profile, std::move(activeScopes),
                [this](const LogicalInputTransition &transition) {
                  emitCommand(transition);
                }, {},
                [this](const auto &transition) { emitApplied(transition); }) {}

void RealtimePhysicalInputRouter::consume(
    const PhysicalInputEvent &event, std::int64_t steadyTimestampMicros) {
  const std::lock_guard lock(mutex_);
  currentTimestampMicros_ = steadyTimestampMicros;
  (void)pipeline_.consumeRegistryEvent(event);
}

void RealtimePhysicalInputRouter::disconnectDevice(
    std::string_view deviceId, std::int64_t steadyTimestampMicros) {
  const std::lock_guard lock(mutex_);
  currentTimestampMicros_ = steadyTimestampMicros;
  pipeline_.disconnectDevice(deviceId);
}

void RealtimePhysicalInputRouter::cancelInputs(std::int64_t steadyTimestampMicros) {
  const std::lock_guard lock(mutex_);
  currentTimestampMicros_ = steadyTimestampMicros;
  // Resolve held ownership into ordinary replay-aware releases. Disabling
  // delivery alone intentionally retains published lanes for explicit pauses.
  pipeline_.reset();
  pendingTransitions_.clear();
}

void RealtimePhysicalInputRouter::setGameplayEnabled(
    bool enabled, std::int64_t steadyTimestampMicros) {
  const std::lock_guard lock(mutex_);
  if (gameplayEnabled_ == enabled) {
    return;
  }
  currentTimestampMicros_ = steadyTimestampMicros;
  if (!enabled) {
    // Unlike held note lanes, modifiers end at the pause boundary. Their
    // physical ups may arrive much later, even after gameplay has resumed.
    for (const auto &control : publishedModifiers_) {
      if (control) {
        (void)emitReplayOnly(RealtimePhysicalInputTransitionType::Release, *control);
      }
    }
    gameplayEnabled_ = false;
    return;
  }
  gameplayEnabled_ = true;
  for (auto &[lane, state] : trackedLanes_) {
    if (state.desiredPressed != state.publishedPressed) {
      const auto &replayControl = state.desiredPressed
                                      ? state.desiredReplayControl
                                      : state.publishedReplayControl;
      (void)emit(state.desiredPressed
                     ? RealtimePhysicalInputTransitionType::Press
                     : RealtimePhysicalInputTransitionType::Release,
                 lane, false, replayControl);
      continue;
    }
    if (!state.desiredPressed ||
        state.desiredReplayControl == state.publishedReplayControl) {
      continue;
    }
    if (state.publishedReplayControl) {
      if (!emitReplayOnly(RealtimePhysicalInputTransitionType::Release,
                          *state.publishedReplayControl)) continue;
      state.publishedReplayControl.reset();
    }
    if (state.desiredReplayControl &&
        emitReplayOnly(RealtimePhysicalInputTransitionType::Press,
                       *state.desiredReplayControl)) {
      state.publishedReplayControl = state.desiredReplayControl;
    }
  }
}

bms_parser::Note *RealtimePhysicalInputRouter::pressLane(
    int mainLane, int compensateLane, double inputDelay) {
  (void)compensateLane;
  (void)inputDelay;
  prepare(RealtimePhysicalInputTransitionType::Press, mainLane);
  return nullptr;
}

bms_parser::Note *RealtimePhysicalInputRouter::pressLane(int lane,
                                                         double inputDelay) {
  (void)inputDelay;
  prepare(RealtimePhysicalInputTransitionType::Press, lane);
  return nullptr;
}

bms_parser::Note *RealtimePhysicalInputRouter::releaseLane(
    int lane, double inputDelay, bool isBackSpin) {
  (void)inputDelay;
  prepare(RealtimePhysicalInputTransitionType::Release, lane, isBackSpin);
  return nullptr;
}

void RealtimePhysicalInputRouter::prepare(
    RealtimePhysicalInputTransitionType type, int lane, bool backSpin) {
  pendingTransitions_.push_back(
      {.type = type, .lane = lane, .backSpin = backSpin});
}

void RealtimePhysicalInputRouter::emitApplied(
    const LogicalGameplayInputAdapter::AppliedTransition &applied) {
  const auto pending = std::ranges::find(
      pendingTransitions_, applied.physicalLane,
      &RealtimePhysicalInputTransition::lane);
  if (applied.replayOnly || pending == pendingTransitions_.end()) {
    bool published = false;
    if (applied.hasReplayControl) {
      published = emitReplayOnly(
          applied.pressed ? RealtimePhysicalInputTransitionType::Press
                          : RealtimePhysicalInputTransitionType::Release,
          applied.control);
    }
    if (applied.pressed) {
      const auto tracked = trackedLanes_.find(applied.physicalLane);
      if (tracked != trackedLanes_.end()) {
        tracked->second.desiredReplayControl =
          applied.hasReplayControl
              ? std::optional<replay::LogicalControl>(applied.control)
              : std::nullopt;
        if (gameplayEnabled_ && published) {
          tracked->second.publishedReplayControl = applied.control;
        }
      }
    }
    return;
  }
  auto physical = std::move(*pending);
  pendingTransitions_.erase(pending);
  (void)emit(physical.type, physical.lane, physical.backSpin,
             applied.hasReplayControl
                 ? std::optional<replay::LogicalControl>(applied.control)
                 : std::nullopt);
}

bool RealtimePhysicalInputRouter::emit(
    RealtimePhysicalInputTransitionType type, int lane, bool backSpin,
    std::optional<replay::LogicalControl> replayControl) {
  const auto trackedEntry = trackedLanes_.find(lane);
  TrackedLaneState *tracked = trackedEntry != trackedLanes_.end()
                                  ? &trackedEntry->second
                                  : nullptr;
  if (tracked != nullptr) {
    tracked->desiredPressed =
        type == RealtimePhysicalInputTransitionType::Press;
    tracked->desiredReplayControl = replayControl;
  }
  if (!gameplayEnabled_ || !sink_) {
    return true;
  }
  if (tracked != nullptr &&
      tracked->desiredPressed == tracked->publishedPressed) {
    return true;
  }
  const bool published = sink_({.type = type,
                                .lane = lane,
                                .backSpin = backSpin,
                                .hasReplayControl = replayControl.has_value(),
                                .replayControl = replayControl.value_or(
                                    replay::LogicalControl{}),
                                .steadyTimestampMicros =
                                    currentTimestampMicros_});
  if (published && tracked != nullptr) {
    tracked->publishedPressed = tracked->desiredPressed;
    tracked->publishedReplayControl = replayControl;
  }
  return published;
}

bool RealtimePhysicalInputRouter::emitReplayOnly(
    RealtimePhysicalInputTransitionType type,
    replay::LogicalControl replayControl) {
  if (!gameplayEnabled_ || !sink_) {
    return true;
  }
  std::optional<replay::LogicalControl> *modifier = nullptr;
  const bool pressed = type == RealtimePhysicalInputTransitionType::Press;
  if (replayControl.kind == replay::LogicalControlKind::Start ||
      replayControl.kind == replay::LogicalControlKind::Select) {
    const auto index = (replayControl.player == 2 ? 2U : 0U) +
        (replayControl.kind == replay::LogicalControlKind::Select ? 1U : 0U);
    modifier = &publishedModifiers_[index];
    if (modifier->has_value() == pressed) return true;
  }
  const bool published = sink_({.type = type,
                                .lane = -1,
                                .hasReplayControl = true,
                                .replayControl = replayControl,
                                .replayOnly = true,
                                .steadyTimestampMicros = currentTimestampMicros_});
  if (published && modifier) {
    if (pressed) *modifier = replayControl;
    else modifier->reset();
  }
  return published;
}

void RealtimePhysicalInputRouter::emitCommand(
    const LogicalInputTransition &transition) {
  if (!sink_) {
    return;
  }
  (void)sink_({.type = RealtimePhysicalInputTransitionType::Command,
               .command = transition,
               .steadyTimestampMicros = currentTimestampMicros_});
}

} // namespace input
