#include "PracticeSession.h"

#include <utility>

namespace practice {

Session::Session(Configuration configuration)
    : configuration_(std::move(configuration)) {}

void Session::beginAttempt() { attemptActive_ = true; }

void Session::completeAttempt(ReplayData replay) {
  if (!attemptActive_) {
    return;
  }
  completedAttempts_.push_back(std::move(replay));
  attemptActive_ = false;
}

void Session::abandonAttempt() {
  if (!attemptActive_) {
    return;
  }
  ++abandonedAttemptCount_;
  attemptActive_ = false;
}

bool Session::shouldLoop() const { return configuration_.loop; }

int Session::loopNumber() const {
  return static_cast<int>(completedAttempts_.size()) + 1;
}

const std::vector<ReplayData> &Session::completedAttempts() const {
  return completedAttempts_;
}

std::size_t Session::abandonedAttemptCount() const {
  return abandonedAttemptCount_;
}

const Configuration &Session::configuration() const {
  if (skinMenuAttemptConfiguration_.has_value()) {
    return *skinMenuAttemptConfiguration_;
  }
  return skinMenu_.has_value() ? skinMenu_->configuration() : configuration_;
}

void Session::configureSkinMenu(SkinMenuInputs inputs) {
  skinMenuAttemptConfiguration_.reset();
  if (skinMenu_.has_value()) {
    skinMenu_->refreshInputs(std::move(inputs));
  } else {
    skinMenu_.emplace(configuration_, std::move(inputs));
  }
  skinMenu_->setItemScrollPosition(skinItemScrollPosition_);
}

void Session::setSkinMenuInputModifiers(bool horizontal, bool turbo) noexcept {
  // Beatoraja stops reading menu controls on entering READY. Keep the last
  // setup highlights, including through input cancellation and section loops.
  if (skinMenu_ && !skinMenuAttemptConfiguration_) {
    skinMenu_->setInputModifiers(horizontal, turbo);
  }
}

std::optional<SkinMenuAttemptPlan>
Session::skinMenuAttemptPlan() const noexcept {
  if (!skinMenu_) return std::nullopt;
  auto plan = practice::skinMenuAttemptPlan(skinMenu_->property());
  // The skin controls frequency only. Preserve the practice preset's mode.
  plan.playback.mode = skinMenu_->configuration().playback.mode;
  return plan;
}

std::optional<SkinMenuAttemptPlan> Session::beginSkinMenuAttempt() {
  auto attempt = skinMenuAttemptPlan();
  if (attempt.has_value()) {
    beginSkinMenuAttempt(*attempt);
  }
  return attempt;
}

void Session::beginSkinMenuAttempt(const SkinMenuAttemptPlan &attempt) {
  Configuration configuration = skinMenu_.has_value()
                                  ? skinMenu_->configuration()
                                  : configuration_;
  configuration.startMicros = attempt.startMicros;
  configuration.endMicros = attempt.endMicros;
  configuration.gaugeType = attempt.gaugeType;
  configuration.startingGaugePercent = attempt.startingGaugePercent;
  configuration.playback = attempt.playback;
  skinMenuAttemptConfiguration_ = std::move(configuration);
  skinMenuAttemptActivated_ = true;
}

bool Session::hasActivatedSkinMenuAttempt() const noexcept {
  return skinMenuAttemptActivated_;
}

void Session::setSkinItemScrollPosition(float position) noexcept {
  skinItemScrollPosition_ = position;
  if (skinMenu_.has_value()) {
    skinMenu_->setItemScrollPosition(position);
  }
}

void Session::setSkinVisibleItemCount(int count) noexcept {
  if (skinMenu_.has_value()) {
    skinMenu_->setVisibleItemCount(count);
  }
}

bool Session::changeSkinMenuVisibleItem(std::size_t index, bool increment) {
  return skinMenu_.has_value() &&
         skinMenu_->changeVisibleItem(index, increment);
}

void Session::moveSkinMenuSelection(bool forward) {
  if (skinMenu_) skinMenu_->moveSelection(forward);
}

bool Session::changeSkinMenuSelection(bool increment, bool analog, bool turbo) {
  return skinMenu_ && skinMenu_->changeSelection(increment, analog, turbo);
}

SkinMenuState Session::skinMenuState() const {
  return skinMenu_.has_value() ? skinMenu_->skinMenuState() : SkinMenuState{};
}

SkinMenuState Session::skinMenuState(const SkinMenuInputs &inputs) const {
  return skinMenu_.has_value()
             ? skinMenu_->skinMenuState()
             : buildSkinMenuState(configuration_, inputs,
                                  skinItemScrollPosition_);
}

Session Session::freshForRetry() const {
  Session result(configuration_);
  result.skinMenuAttemptActivated_ = skinMenuAttemptActivated_;
  if (skinMenuAttemptActivated_) {
    result.skinMenu_ = skinMenu_;
    result.skinItemScrollPosition_ = skinItemScrollPosition_;
  }
  return result;
}

const ReplayData *
completedAttemptForGhost(const Session *session,
                         const ReplayData &sessionlessAttempt,
                         bool attemptCompleted) noexcept {
  if (!attemptCompleted) {
    return nullptr;
  }
  if (session != nullptr) {
    return session->completedAttempts().empty()
               ? nullptr
               : &session->completedAttempts().back();
  }
  return sessionlessAttempt.events.empty() ? nullptr : &sessionlessAttempt;
}

} // namespace practice
