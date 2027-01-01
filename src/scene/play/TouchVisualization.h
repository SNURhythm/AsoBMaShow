#pragma once

#include "RealtimeGameplayWorker.h"

#include <deque>
#include <unordered_map>

namespace gameplay {

// On the scene thread, keep drawing and replay recording in the same order
// while the worker decides which lane presses are chatter. UI hit testing
// and gesture routing always receive the original, unfiltered samples.
class TouchVisualization {
  using Sample = replay::ReplayTouchSample;
  using Action = replay::ReplayTouchAction;
  using State = TouchPress::State;

public:
  void push(Sample sample, TouchPress press = {}) {
    pending_.push_back({sample, press});
  }

  // The desktop handler checks scene controls before routing the same
  // sample to a lane. Attach its synchronous routing result before draining.
  void setLegacyPress(std::int64_t finger, TouchPress press) {
    if (!pending_.empty() && pending_.back().press.state == State::None &&
        pending_.back().sample.fingerId == finger &&
        (pending_.back().sample.action == Action::Down || pending_.back().sample.action == Action::Move)) {
      pending_.back().press = press;
    }
  }

  void clear() {
    pending_.clear();
    contacts_.clear();
  }

  template<class Resolve, class Emit>
  void drain(Resolve resolve, Emit emit) {
    while (!pending_.empty()) {
      auto [sample, press] = pending_.front();
      if (press.state == State::Pending) {
        press.state = resolve(press.ticket);
        if (press.state == State::Pending) break;
      }
      pending_.pop_front();
      const auto finger = sample.fingerId;
      if (sample.action == Action::Down) contacts_.erase(finger);
      const auto previous = contacts_.find(finger);
      if (press.state == State::AwaitDirection) {
        // Keep the original Down for an accepted gesture. On drag, leave
        // the marker at the last valid position until we know the direction.
        if (sample.action == Action::Down) {
          contacts_[finger] = {sample, Stage::WaitingForFirstPress};
        } else if (previous != contacts_.end() && previous->second.stage == Stage::Visible) {
          previous->second.stage = Stage::DraggingIntoScratch;
        }
        continue;
      }
      // UIKit can resume a cancelled gesture. Its first move can still be
      // rejected, so cancellation must not reveal a tentative scratch.
      const bool cancelledBeforeDirection = sample.action == Action::Cancel &&
          previous != contacts_.end() && previous->second.stage != Stage::Visible;
      if (press.state == State::Rejected || cancelledBeforeDirection) {
        if (previous != contacts_.end() && previous->second.stage != Stage::WaitingForFirstPress &&
            previous->second.point.action != Action::Cancel) {
          // A drag left a valid lane. Close it at the last visible position,
          // never at the rejected position, which would draw a release trail.
          auto lift = previous->second.point;
          lift.action = cancelledBeforeDirection ? Action::Cancel : Action::Up;
          lift.songTimeMicros = sample.songTimeMicros;
          emit(lift);
        }
        contacts_.erase(finger);
        continue;
      }
      if (previous != contacts_.end() && previous->second.stage != Stage::Visible) {
        if (sample.action == Action::Move && press.state != State::Accepted) continue;
        if (previous->second.stage == Stage::WaitingForFirstPress) emit(previous->second.point);
      }
      if (previous == contacts_.end() && sample.action != Action::Down) {
        if (press.state != State::Accepted) continue;
        // A reversal or a drag can become valid without another physical Down.
        sample.action = Action::Down;
      }
      if (sample.action == Action::Up) {
        contacts_.erase(finger);
      } else {
        contacts_[finger] = {sample, Stage::Visible};
      }
      emit(sample);
    }
  }

private:
  struct Pending {
    Sample sample;
    TouchPress press;
  };
  enum class Stage { WaitingForFirstPress, Visible, DraggingIntoScratch };
  struct Contact {
    Sample point;
    Stage stage;
  };
  std::deque<Pending> pending_;
  std::unordered_map<std::int64_t, Contact> contacts_;
};

} // namespace gameplay
