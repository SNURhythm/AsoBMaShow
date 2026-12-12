#pragma once

#include "../music_select/MusicSelectInputProcessor.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <utility>

enum class IntroSceneChoice : std::uint8_t {
  Start,
  Settings,
  Tutorial,
  PublicApology,
};

struct IntroSceneNavigationResult {
  bool selectionChanged = false;
  std::optional<IntroSceneChoice> activated;
};

class IntroSceneNavigation final {
public:
  explicit IntroSceneNavigation(MusicSelectKeyLayout layout)
      : processor_({.layout = layout}) {}

  void reset(MusicSelectKeyLayout layout, bool showTutorialReplay) {
    processor_ = MusicSelectInputProcessor({.layout = layout});
    choice_ = IntroSceneChoice::Start;
    showTutorialReplay_ = showTutorialReplay;
    startHeld_ = false;
  }

  void cancelInput(MusicSelectKeyLayout layout) {
    processor_ = MusicSelectInputProcessor({.layout = layout});
    startHeld_ = false;
  }

  [[nodiscard]] IntroSceneNavigationResult
  process(MusicSelectLogicalInput input, std::int64_t nowMillis) {
    IntroSceneNavigationResult result;
    const bool startPressed = input.start && !startHeld_;
    startHeld_ = input.start;
    input.currentBar = MusicSelectInputBarKind::Selectable;
    for (const auto &action : processor_.process(std::move(input), nowMillis)) {
      IntroSceneChoice next = choice_;
      switch (action.kind) {
      case MusicSelectInputActionKind::MoveNext:
        next = static_cast<IntroSceneChoice>(std::min(
            static_cast<int>(IntroSceneChoice::PublicApology), static_cast<int>(choice_) + 1));
        break;
      case MusicSelectInputActionKind::MovePrevious:
        next = static_cast<IntroSceneChoice>(std::max(0, static_cast<int>(choice_) - 1));
        break;
      case MusicSelectInputActionKind::Play:
        result.activated = choice_;
        break;
      default:
        break;
      }
      if (!showTutorialReplay_ && next == IntroSceneChoice::Tutorial) {
        next = choice_ == IntroSceneChoice::Settings
            ? IntroSceneChoice::PublicApology : IntroSceneChoice::Settings;
      }
      if (next != choice_) {
        choice_ = next;
        result.selectionChanged = true;
      }
    }
    if (startPressed) result.activated = choice_;
    return result;
  }

  [[nodiscard]] IntroSceneChoice choice() const noexcept { return choice_; }
  [[nodiscard]] bool showsTutorialReplay() const noexcept { return showTutorialReplay_; }

private:
  MusicSelectInputProcessor processor_;
  IntroSceneChoice choice_ = IntroSceneChoice::Start;
  bool showTutorialReplay_ = true;
  bool startHeld_ = false;
};
