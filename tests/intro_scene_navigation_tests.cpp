#include "scene/IntroSceneNavigation.h"

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace {

void require(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

std::size_t assignedLane(MusicSelectKeyLayout layout,
                         MusicSelectAssignedKey key) {
  const std::size_t count = layout == MusicSelectKeyLayout::Beat14K ? 18 : 9;
  for (std::size_t lane = 0; lane < count; ++lane) {
    if (musicSelectKeyAssigned(layout, lane, key)) return lane;
  }
  std::cerr << "required intro navigation lane is not assigned\n";
  std::exit(1);
}

MusicSelectLogicalInput logicalInput(MusicSelectKeyLayout layout) {
  const std::size_t count = layout == MusicSelectKeyLayout::Beat14K ? 18 : 9;
  MusicSelectLogicalInput input;
  input.keys.resize(count);
  input.changed.resize(count);
  input.analog.resize(count);
  input.analogDelta.resize(count);
  return input;
}

void testKeyboardNavigationAndEnterActivateSettings() {
  IntroSceneNavigation navigation(MusicSelectKeyLayout::Beat7K);
  auto down = logicalInput(MusicSelectKeyLayout::Beat7K);
  down.controlHeld.insert(MusicSelectControlKey::Down);
  const auto moved = navigation.process(down, 1'000);
  require(moved.selectionChanged &&
              navigation.choice() == IntroSceneChoice::Settings &&
              !moved.activated,
          "Down selects Settings without activating it");

  auto enter = logicalInput(MusicSelectKeyLayout::Beat7K);
  enter.controlPressed.insert(MusicSelectControlKey::Enter);
  const auto activated = navigation.process(enter, 1'001);
  require(activated.activated &&
              *activated.activated == IntroSceneChoice::Settings,
          "Enter activates the keyboard-selected Settings button");
}

void testFirstVisitHasOneTourEntryAndKeepsNoticeReachable() {
  constexpr auto layout = MusicSelectKeyLayout::Beat7K;
  IntroSceneNavigation navigation(layout);
  navigation.reset(layout, false);
  int time = 0;
  auto press = [&](MusicSelectControlKey key) {
    auto input = logicalInput(layout);
    input.controlHeld.insert(key);
    input.controlPressed.insert(key);
    const auto result = navigation.process(input, ++time);
    time += 1000;
    (void)navigation.process(logicalInput(layout), time);
    return result;
  };
  require(!navigation.showsTutorialReplay() &&
              press(MusicSelectControlKey::Enter).activated == IntroSceneChoice::Start,
          "Get started is the sole entry to the initial tour");
  press(MusicSelectControlKey::Down);
  press(MusicSelectControlKey::Down);
  require(press(MusicSelectControlKey::Enter).activated == IntroSceneChoice::PublicApology,
          "the notice follows Settings on first visit");
  navigation.cancelInput(layout);
  press(MusicSelectControlKey::Up);
  require(navigation.choice() == IntroSceneChoice::Settings,
          "returning from the notice must also skip the hidden replay action");
  navigation.reset(layout, true);
  press(MusicSelectControlKey::Down);
  press(MusicSelectControlKey::Down);
  require(navigation.showsTutorialReplay() && navigation.choice() == IntroSceneChoice::Tutorial,
          "returning players can replay the tour");
}

void testConfiguredNavigationAndStartArePointerIndependent() {
  constexpr auto layout = MusicSelectKeyLayout::Beat7K;
  IntroSceneNavigation navigation(layout);
  auto configuredDown = logicalInput(layout);
  const auto lane = assignedLane(layout, MusicSelectAssignedKey::Up);
  configuredDown.keys[lane] = true;
  configuredDown.changed[lane] = true;
  const auto moved = navigation.process(configuredDown, 2'000);
  require(moved.selectionChanged &&
              navigation.choice() == IntroSceneChoice::Settings,
          "the configured selector navigation key reaches Settings");

  auto start = logicalInput(layout);
  start.start = true;
  const auto firstStart = navigation.process(start, 2'001);
  const auto heldStart = navigation.process(start, 2'002);
  require(firstStart.activated &&
              *firstStart.activated == IntroSceneChoice::Settings &&
              !heldStart.activated,
          "configured Start activates once on its pressed edge");
}

} // namespace

int main() {
  {
    IntroSceneNavigation navigation(MusicSelectKeyLayout::Beat7K);
    auto down = logicalInput(MusicSelectKeyLayout::Beat7K);
    down.controlHeld.insert(MusicSelectControlKey::Down);
    (void)navigation.process(down, 1000);
    (void)navigation.process(logicalInput(MusicSelectKeyLayout::Beat7K), 2000);
    (void)navigation.process(down, 2001);
    require(navigation.choice() == IntroSceneChoice::Tutorial,
            "keyboard navigation must reach the replayable tutorial button");
    (void)navigation.process(logicalInput(MusicSelectKeyLayout::Beat7K), 3000);
    (void)navigation.process(down, 3001);
    require(static_cast<int>(navigation.choice()) == 3,
            "keyboard navigation must reach the public apology after Tutorial");
    auto enter = logicalInput(MusicSelectKeyLayout::Beat7K);
    enter.controlPressed.insert(MusicSelectControlKey::Enter);
    const auto opened = navigation.process(enter, 3002);
    require(opened.activated && static_cast<int>(*opened.activated) == 3,
            "Enter must activate the public apology action");
    (void)navigation.process(down, 4000);
    require(static_cast<int>(navigation.choice()) == 3,
            "navigation must stop at the last start-screen action");
  }
  testKeyboardNavigationAndEnterActivateSettings();
  testFirstVisitHasOneTourEntryAndKeepsNoticeReachable();
  testConfiguredNavigationAndStartArePointerIndependent();
  return 0;
}
