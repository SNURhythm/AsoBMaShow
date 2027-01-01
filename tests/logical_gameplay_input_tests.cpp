#include "input/LogicalGameplayInputAdapter.h"
#include "input/RealtimePhysicalInputRouter.h"
#include "input/AndroidRealtimeInputGate.h"
#include "input/InputBindingResolver.h"
#include "input/InputNormalizer.h"
#include "input/InputProfile.h"
#include "scene/play/RhythmState.h"
#include "scene/play/StartSelectControl.h"

#include <SDL3/SDL_scancode.h>

#include <algorithm>
#include <limits>
#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

namespace {

static_assert(!std::is_move_constructible_v<LogicalGameplayInputPipeline>);
static_assert(!std::is_copy_constructible_v<LogicalGameplayInputPipeline>);

struct ControlCall {
  enum class Kind { Press, Release } kind = Kind::Press;
  int lane = 0;
  bool backSpin = false;
  auto operator<=>(const ControlCall &) const = default;
};

class RecordingControl final : public IRhythmControl {
public:
  std::int64_t chatteringWindowMicros() const override { return windowMicros; }
  std::int64_t windowMicros = 0;
  bms_parser::Note *pressLane(int mainLane, int compensateLane,
                              double inputDelay) override {
    (void)compensateLane;
    (void)inputDelay;
    calls.push_back({.kind = ControlCall::Kind::Press, .lane = mainLane});
    return nullptr;
  }

  bms_parser::Note *pressLane(int lane, double inputDelay) override {
    (void)inputDelay;
    calls.push_back({.kind = ControlCall::Kind::Press, .lane = lane});
    return nullptr;
  }

  bms_parser::Note *releaseLane(int lane, double inputDelay,
                                bool isBackSpin) override {
    (void)inputDelay;
    calls.push_back({.kind = ControlCall::Kind::Release,
                     .lane = lane,
                     .backSpin = isBackSpin});
    return nullptr;
  }

  std::vector<ControlCall> calls;
  bms_parser::Note *pressLaneAt(int lane, std::int64_t timestamp) override {
    timestamps.push_back(timestamp);
    return pressLane(lane, 0.0);
  }
  bms_parser::Note *releaseLaneAt(int lane, std::int64_t timestamp,
                                  bool backSpin) override {
    timestamps.push_back(timestamp);
    return releaseLane(lane, 0.0, backSpin);
  }
  std::vector<std::int64_t> timestamps;
};

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

input::LogicalInputTransition transition(input::InputScope scope,
                                         input::LogicalActionKind kind,
                                         bool pressed, int lane = 0,
                                         float value = 1.0F) {
  return {.scope = scope,
          .action = {.kind = kind, .lane = lane},
          .pressed = pressed,
          .value = value};
}

void testLaneTransitionsPreserveDpLaneNumbers() {
  RecordingControl control;
  std::vector<input::LogicalInputTransition> commands;
  LogicalGameplayInputAdapter adapter(
      control, [&](const auto &value) { commands.push_back(value); });

  const std::vector transitions = {
      transition({1, 14}, input::LogicalActionKind::Lane, true, 0),
      transition({2, 14}, input::LogicalActionKind::Lane, true, 15),
      transition({1, 14}, input::LogicalActionKind::Lane, false, 0, 0.0F),
      transition({2, 14}, input::LogicalActionKind::Lane, false, 15, 0.0F),
  };
  adapter.apply(transitions);

  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 0},
                  {.kind = ControlCall::Kind::Press, .lane = 15},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 0,
                   .backSpin = false},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 15,
                   .backSpin = false},
              },
          "lane transitions preserve the full DP 0-15 lane space");
  require(commands.empty(), "lane transitions never leak to commands");
}

void testGameplayScopesEnableBothPlayersOnlyForDp() {
  require(makeGameplayInputScopes(7) ==
              std::vector<input::InputScope>{{.player = 1, .keyMode = 7}},
          "single-player modes activate only player one");
  require(makeGameplayInputScopes(14) ==
              std::vector<input::InputScope>{{.player = 1, .keyMode = 14},
                                             {.player = 2, .keyMode = 14}},
          "double-play modes activate both existing player scopes");
}

void testDenseDoublePlayActivatesSecondPlayerBindings() {
  InputProfile profile;
  profile.bindings.push_back({.id = "24k-double-p2-first", .scope = {2, 48},
      .action = {input::LogicalActionKind::Lane, 26},
      .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                  .kind = input::ControlKind::Key, .index = SDL_SCANCODE_Q}});
  profile.bindings.push_back({.id = "24k-double-p2-last", .scope = {2, 48},
      .action = {input::LogicalActionKind::Lane, 51},
      .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                  .kind = input::ControlKind::Key, .index = SDL_SCANCODE_P}});
  input_profile::addMissingGameplayCommandBindings(profile);
  const auto scopes = makeGameplayInputScopes(48);
  require(!hasActiveKeyboardActionBinding(profile, scopes, SDL_SCANCODE_Q,
              input::LogicalActionKind::Start),
          "24K Double command defaults preserve player two's occupied keys");
  RecordingControl notes;
  std::vector<LogicalGameplayInputAdapter::AppliedTransition> applied;
  LogicalGameplayInputPipeline pipeline(notes, profile, scopes, {}, {},
      [&](const auto &edge) { applied.push_back(edge); });
  pipeline.consumeDirectKeyboard(SDL_SCANCODE_Q, true);
  pipeline.consumeDirectKeyboard(SDL_SCANCODE_P, true);
  pipeline.consumeDirectKeyboard(SDL_SCANCODE_Q, false);
  pipeline.consumeDirectKeyboard(SDL_SCANCODE_P, false);
  require(notes.calls == std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Press, .lane = 26},
              {.kind = ControlCall::Kind::Press, .lane = 51},
              {.kind = ControlCall::Kind::Release, .lane = 26},
              {.kind = ControlCall::Kind::Release, .lane = 51}},
          "24K Double player two bindings reach the dense chart lane boundaries");
  require(applied.size() == 4, "24K Double records each boundary key edge");
  for (std::size_t index = 0; index < applied.size(); ++index) {
    require(applied[index].hasReplayControl &&
                replay::physicalChartLaneForLogicalControl(48, applied[index].control) ==
                    std::optional<int>{index % 2 == 0 ? 26 : 51},
            "24K Double replay controls roundtrip the original physical channels");
  }
}

void testDenseDoublePlayCommandKeysUsePhysicalPlayerHalves() {
  constexpr std::array deltas{
      -1, 1, -1, 1, -1, -1, 1, -1, 1, -1, 1, -1,
      -1, 1, -1, 1, -1, -1, 1, -1, 1, -1, 1, -1};
  for (const int player : {1, 2}) {
    for (int position = 0; position < 24; ++position) {
      for (const auto modifier : {input::LogicalActionKind::Start,
                                  input::LogicalActionKind::Select}) {
        const int physicalLane = (player - 1) * 26 + position;
        InputProfile profile;
        profile.bindings.push_back({.id = "modifier", .scope = {player, 48},
            .action = {modifier},
            .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                        .kind = input::ControlKind::Key, .index = SDL_SCANCODE_Q}});
        profile.bindings.push_back({.id = "note", .scope = {player, 48},
            .action = {input::LogicalActionKind::Lane, physicalLane},
            .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                        .kind = input::ControlKind::Key, .index = SDL_SCANCODE_D}});
        RecordingControl notes;
        gameplay::StartSelectControl commands({.keyMode = 48});
        std::vector<gameplay::StartSelectControlAction> actions;
        std::vector<LogicalGameplayInputAdapter::AppliedTransition> recorded;
        LogicalGameplayInputPipeline pipeline(notes, profile, makeGameplayInputScopes(48), {}, {},
            [&](const auto &edge) {
              require(edge.hasReplayControl, "48K command keys retain replay controls");
              recorded.push_back(edge);
              const auto next = commands.apply(edge.control, edge.pressed, edge.source.timestampMicros);
              actions.insert(actions.end(), next.begin(), next.end());
            });
        pipeline.consumeDirectKeyboard(SDL_SCANCODE_Q, true);
        pipeline.consumeDirectKeyboard(SDL_SCANCODE_D, true);
        const std::vector<gameplay::StartSelectControlAction> expected{{
            .kind = modifier == input::LogicalActionKind::Start
                        ? gameplay::StartSelectControlActionKind::AdjustHispeed
                        : gameplay::StartSelectControlActionKind::AdjustDuration,
            .delta = deltas[position]}};
        require(actions == expected,
                "all 24 keys on both 48K sides use matching Start/Select adjustments");
        require(commands.tick(recorded.back().source.timestampMicros + 100'000).empty(),
                "48K note keys never become held lane-cover controls");
        require(replay::physicalChartLaneForLogicalControl(48, recorded.back().control) ==
                    std::optional<int>{physicalLane},
                "48K command normalization preserves the original replay lane encoding");
        pipeline.consumeDirectKeyboard(SDL_SCANCODE_D, false);
        pipeline.consumeDirectKeyboard(SDL_SCANCODE_Q, false);
        require(actions == expected, "48K command key releases emit no adjustments");

        gameplay::StartSelectControl playback({.keyMode = 48});
        std::vector<gameplay::StartSelectControlAction> replayActions;
        for (const auto &edge : recorded) {
          const auto next = playback.apply(edge.control, edge.pressed, edge.source.timestampMicros);
          replayActions.insert(replayActions.end(), next.begin(), next.end());
        }
        require(replayActions == expected, "replayed 48K command keys match live adjustments");
      }
    }
  }
}

void testScratchReversalAndLateReleaseOrdering() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});

  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, true),
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 true),
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, false, 0,
                 0.0F),
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 false, 0, 0.0F),
  });

  require(
      control.calls ==
          std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release,
               .lane = 7,
               .backSpin = false},
          },
      "scratch reversal releases the old direction before the new press, "
      "ignores its late release, and normally releases the active side");
}

void testScratchReversalFallsBackToOlderHeldDirection() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});

  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, true),
  });
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 true),
  });
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 false, 0, 0.0F),
  });
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, false, 0,
                 0.0F),
  });

  require(
      control.calls ==
          std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release,
               .lane = 7,
               .backSpin = false},
          },
      "releasing the newest scratch direction reactivates the older held "
      "direction before its final release");
}

void testSecondPlayerScratchUsesLaneFifteen() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});
  adapter.apply(std::vector{
      transition({2, 14}, input::LogicalActionKind::ScratchCounterClockwise,
                 true),
      transition({2, 14}, input::LogicalActionKind::ScratchCounterClockwise,
                 false, 0, 0.0F),
  });
  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 15},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 15,
                   .backSpin = false},
              },
          "player two scratch maps to the existing DP scratch lane");
}

void testResolverOrderedScratchReversalUsesBackspinRelease() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, true),
  });
  control.calls.clear();
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, false, 0,
                 0.0F),
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 true),
  });
  require(
      control.calls ==
          std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7},
          },
      "resolver release-first batches preserve scratch reversal semantics");
}

void testCommandsNeverReachRhythmControl() {
  RecordingControl control;
  std::vector<input::LogicalInputTransition> commands;
  LogicalGameplayInputAdapter adapter(
      control, [&](const auto &value) { commands.push_back(value); });
  const std::vector transitions = {
      transition({1, 7}, input::LogicalActionKind::Start, true),
      transition({1, 7}, input::LogicalActionKind::Pause, true),
      transition({1, 7}, input::LogicalActionKind::LaneCoverIncrease, false, 0,
                 0.0F),
  };
  adapter.apply(transitions);
  require(control.calls.empty(), "commands never invoke lane control");
  require(commands.size() == transitions.size(),
          "every command transition is forwarded");
  for (std::size_t index = 0; index < transitions.size(); ++index) {
    require(commands[index].scope == transitions[index].scope &&
                commands[index].action == transitions[index].action &&
                commands[index].pressed == transitions[index].pressed &&
                commands[index].value == transitions[index].value,
            "commands are forwarded unchanged and in source order");
  }
}

void testAppliedObserverSeesOneCanonicalReplayStream() {
  RecordingControl control;
  std::vector<LogicalGameplayInputAdapter::AppliedTransition> applied;
  LogicalGameplayInputAdapter adapter(
      control, {}, [&](const auto &value) { applied.push_back(value); });

  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::Lane, true, 2),
      transition({1, 7}, input::LogicalActionKind::Lane, true, 2),
      transition({1, 7}, input::LogicalActionKind::Lane, false, 2, 0.0F),
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, true),
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 true),
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, false, 0,
                 0.0F),
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 false, 0, 0.0F),
      transition({1, 7}, input::LogicalActionKind::Start, true),
      transition({1, 7}, input::LogicalActionKind::Start, false, 0, 0.0F),
      transition({1, 7}, input::LogicalActionKind::Select, true),
      transition({1, 7}, input::LogicalActionKind::Select, false, 0, 0.0F),
      transition({1, 7}, input::LogicalActionKind::Pause, true),
  });

  require(applied.size() == 10,
          "observer sees effective lane, scratch, Start, and Select only");
  require(applied[0].control ==
                  replay::LogicalControl{.kind =
                                             replay::LogicalControlKind::Lane,
                                         .player = 1,
                                         .lane = 2} &&
              applied[0].pressed && !applied[0].replayOnly,
          "lane observer uses the canonical replay control");
  require(applied[2].control.kind ==
                  replay::LogicalControlKind::ScratchClockwise &&
              applied[2].pressed &&
              applied[3].control.kind ==
                  replay::LogicalControlKind::ScratchClockwise &&
              !applied[3].pressed &&
              applied[4].control.kind ==
                  replay::LogicalControlKind::ScratchCounterClockwise &&
              applied[4].pressed,
          "scratch reversal is an ordered release and press in replay space");
  require(applied[6].control.kind == replay::LogicalControlKind::Start &&
              applied[6].pressed &&
              applied[7].control.kind == replay::LogicalControlKind::Start &&
              !applied[7].pressed &&
              applied[8].control.kind == replay::LogicalControlKind::Select &&
              applied[8].pressed &&
              applied[9].control.kind == replay::LogicalControlKind::Select &&
              !applied[9].pressed,
          "Start and Select share the replay observer boundary");
}

void testResetReleasesOnlyHeldLogicalLanes() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::Lane, true, 3),
      transition({2, 14}, input::LogicalActionKind::ScratchClockwise, true),
  });
  control.calls.clear();
  adapter.reset();
  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Release,
                   .lane = 3,
                   .backSpin = false},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 15,
                   .backSpin = false},
              },
          "reset releases held lanes and scratch without backspin");
  control.calls.clear();
  adapter.reset();
  require(control.calls.empty(), "reset is idempotent");
}

input::PhysicalInputEvent keyEvent(SDL_Scancode scancode, bool pressed) {
  return {.control = {.deviceId = "keyboard",
                      .deviceClass = input::DeviceClass::Keyboard,
                      .kind = input::ControlKind::Key,
                      .index = static_cast<int>(scancode),
                      .direction = input::ControlDirection::Any},
          .rawValue = pressed ? 1.0 : 0.0,
          .normalizedValue = pressed ? 1.0F : 0.0F};
}

input::PhysicalInputEvent controlEvent(const input::PhysicalControl &control,
                                       bool pressed) {
  return {.control = control,
          .rawValue = pressed ? 1.0 : 0.0,
          .normalizedValue = pressed ? 1.0F : 0.0F};
}

void testLegacyPipelinePreservesSourceEventAge() {
  RecordingControl control;
  LogicalGameplayInputPipeline pipeline(control, makeDefaultInputProfile(),
                                         makeGameplayInputScopes(7));
  auto press = keyEvent(SDL_SCANCODE_S, true);
  const auto now = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  press.timestampMicros = now - 100000;
  auto release = keyEvent(SDL_SCANCODE_S, false);
  release.timestampMicros = now - 50000;
  pipeline.consumeRegistryEvent(press);
  pipeline.consumeRegistryEvent(release);
  require(control.timestamps == std::vector<std::int64_t>{now - 100000, now - 50000},
          "legacy press and release retain source age after delayed dispatch");
}

void testLegacyChatteringSkipsBothEdgesAndResets() {
  RecordingControl control;
  control.windowMicros = 12'000;
  std::vector<std::uint64_t> replayTimes;
  LogicalGameplayInputAdapter adapter(control, {}, [&](const auto &applied) {
    replayTimes.push_back(applied.source.timestampMicros);
  });
  const auto tap = [&](std::uint64_t at) {
    auto key = transition({1, 7}, input::LogicalActionKind::Lane, true, 1);
    key.timestampMicros = at;
    adapter.apply(std::span(&key, 1));
    key.pressed = false;
    key.timestampMicros = at + 1;
    adapter.apply(std::span(&key, 1));
  };
  tap(100'000);
  tap(111'998);
  tap(112'000);
  adapter.reset();
  tap(112'002);
  require(control.timestamps == std::vector<std::int64_t>{
              100'000, 100'001, 112'000, 112'001, 112'002, 112'003} &&
              std::ranges::equal(control.timestamps, replayTimes),
          "fallback gameplay and replay omit a bounce and start fresh after reset");
  auto touch = transition({1, 7}, input::LogicalActionKind::Lane, true, 1);
  touch.timestampMicros = 113'000;
  (void)adapter.applyTouch(touch);
  require(adapter.touchPressRejected(), "touch visualization sees a rejected tap even with no note");
  touch.pressed = false;
  (void)adapter.applyTouch(touch);
  touch.pressed = true;
  touch.timestampMicros = 124'002;
  (void)adapter.applyTouch(touch);
  require(!adapter.touchPressRejected(), "a valid empty-lane press is still visible");
}

void testLegacyChatteringFollowsActiveScratchDirection() {
  using Action = input::LogicalActionKind;
  RecordingControl control;
  control.windowMicros = 20'000;
  std::vector<replay::InputTransition> raw;
  LogicalGameplayInputAdapter adapter(control, {}, [&](const auto &applied) {
    raw.push_back({static_cast<std::int64_t>(applied.source.timestampMicros),
                   applied.control, applied.pressed, applied.replayOnly});
  });
  const auto edge = [&](Action action, bool down, std::uint64_t time) {
    auto value = transition({1, 7}, action, down);
    value.timestampMicros = time;
    adapter.apply(std::span(&value, 1));
  };
  edge(Action::ScratchClockwise, true, 100'000);
  edge(Action::ScratchCounterClockwise, true, 101'000);
  edge(Action::ScratchClockwise, false, 102'000);
  edge(Action::ScratchCounterClockwise, false, 103'000);
  edge(Action::ScratchCounterClockwise, true, 104'000);
  edge(Action::ScratchCounterClockwise, false, 105'000);
  edge(Action::ScratchClockwise, true, 106'000);
  edge(Action::ScratchClockwise, false, 107'000);
  const replay::LogicalControl cw{.kind = replay::LogicalControlKind::ScratchClockwise};
  const replay::LogicalControl ccw{.kind = replay::LogicalControlKind::ScratchCounterClockwise};
  require(raw == std::vector<replay::InputTransition>{
              {100'000, cw, true}, {101'000, cw, false}, {101'000, ccw, true},
              {103'000, ccw, false}, {106'000, cw, true}, {107'000, cw, false}} &&
              control.calls.size() == 6 && control.calls[1].backSpin && !control.calls.back().backSpin,
          "the current scratch direction determines which repeat is chatter after a reversal");
}

void testLegacyScratchAndReplayKeepTheTriggerTimestamp() {
  RecordingControl control;
  std::vector<std::uint64_t> replayTimes;
  LogicalGameplayInputAdapter adapter(control, {}, [&](const auto &applied) {
    replayTimes.push_back(applied.source.timestampMicros);
  });
  auto clockwise = transition({1, 7}, input::LogicalActionKind::ScratchClockwise, true);
  clockwise.timestampMicros = 111111;
  auto reverse = transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise, true);
  reverse.timestampMicros = 222222;
  adapter.apply(std::vector{clockwise, reverse});
  require(control.timestamps == std::vector<std::int64_t>{111111, 222222, 222222},
          "scratch reversal release and press use the same source timestamp");
  require(replayTimes == std::vector<std::uint64_t>{111111, 222222, 222222},
          "replay captures the input timestamp rather than main-thread dispatch time");
}

void testDefaultProfileRoutesThroughResolverAndAdapter() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});
  const InputProfile profile = makeDefaultInputProfile();
  InputBindingResolver resolver(
      profile, makeGameplayInputScopes(7),
      {.onTransitions =
           [&](std::span<const input::LogicalInputTransition> transitions) {
             adapter.apply(transitions);
           }});

  resolver.consume(keyEvent(SDL_SCANCODE_S, true));
  resolver.consume(keyEvent(SDL_SCANCODE_S, false));
  resolver.consume(keyEvent(SDL_SCANCODE_LSHIFT, true));
  resolver.disconnectDevice("keyboard");

  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 0},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 0,
                   .backSpin = false},
                  {.kind = ControlCall::Kind::Press, .lane = 7},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 7,
                   .backSpin = false},
              },
          "current 7K defaults and disconnect releases pass through the new "
          "resolver-adapter path");
}

void testSparseModeKeyboardInputKeepsOriginalChannels() {
  const auto profile = makeDefaultInputProfile();
  for (int keys : {4, 6}) {
    RecordingControl control;
    LogicalGameplayInputAdapter adapter(control, {});
    InputBindingResolver resolver(profile, makeGameplayInputScopes(keys),
        {.onTransitions = [&](std::span<const input::LogicalInputTransition> transitions) {
          adapter.apply(transitions);
        }});
    const std::vector<int> lanes = keys == 4 ? std::vector<int>{0, 1, 3, 4}
                                           : std::vector<int>{0, 1, 2, 4, 5, 6};
    const std::vector<SDL_Scancode> scans = keys == 4
        ? std::vector<SDL_Scancode>{SDL_SCANCODE_D, SDL_SCANCODE_F, SDL_SCANCODE_J, SDL_SCANCODE_K}
        : std::vector<SDL_Scancode>{SDL_SCANCODE_S, SDL_SCANCODE_D, SDL_SCANCODE_F,
                                    SDL_SCANCODE_J, SDL_SCANCODE_K, SDL_SCANCODE_L};
    std::vector<ControlCall> expected;
    for (std::size_t index = 0; index < lanes.size(); ++index) {
      resolver.consume(keyEvent(scans[index], true));
      resolver.consume(keyEvent(scans[index], false));
      expected.push_back({.kind = ControlCall::Kind::Press, .lane = lanes[index]});
      expected.push_back({.kind = ControlCall::Kind::Release, .lane = lanes[index], .backSpin = false});
    }
    resolver.consume(keyEvent(SDL_SCANCODE_LSHIFT, true));
    resolver.consume(keyEvent(SDL_SCANCODE_LSHIFT, false));
    require(control.calls == expected, "4K and 6K keyboard input preserves sparse channels without scratch");
  }
}

void testDirectKeyboardPolicyDoesNotReplayQueuedRegistryTap() {
  RecordingControl control;
  const InputProfile profile = makeDefaultInputProfile();
  LogicalGameplayInputPipeline pipeline(control, profile,
                                        makeGameplayInputScopes(7), {},
                                        {.acceptKeyboardFromRegistry = false});

  pipeline.consumeDirectKeyboard(SDL_SCANCODE_S, true);
  pipeline.consumeDirectKeyboard(SDL_SCANCODE_S, false);
  pipeline.consumeRegistryEvent(keyEvent(SDL_SCANCODE_S, true));
  pipeline.consumeRegistryEvent(keyEvent(SDL_SCANCODE_S, false));

  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 0},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 0,
                   .backSpin = false},
              },
          "a gated direct keyboard tap is not replayed by the registry queue");
}

void testDirectKeyboardPolicyRejectsViewConsumedRegistryKeys() {
  RecordingControl control;
  LogicalGameplayInputPipeline pipeline(control, makeDefaultInputProfile(),
                                        makeGameplayInputScopes(7), {},
                                        {.acceptKeyboardFromRegistry = false});

  pipeline.consumeRegistryEvent(keyEvent(SDL_SCANCODE_S, true));
  pipeline.consumeRegistryEvent(keyEvent(SDL_SCANCODE_S, false));

  require(control.calls.empty(),
          "a keyboard event consumed by the settings UI never reaches the "
          "preview through the registry");
}

void testDirectKeyboardPolicyStillAcceptsRegistryControllers() {
  RecordingControl control;
  const InputProfile profile{
      .bindings = {
          {.id = "preview-controller",
           .scope = {1, 7},
           .action = {input::LogicalActionKind::Lane, 2},
           .control = {.deviceId = "pad:preview",
                       .deviceClass = input::DeviceClass::GameController,
                       .kind = input::ControlKind::Button,
                       .index = 3,
                       .direction = input::ControlDirection::Any}}}};
  LogicalGameplayInputPipeline pipeline(control, profile,
                                        makeGameplayInputScopes(7), {},
                                        {.acceptKeyboardFromRegistry = false});
  const input::PhysicalControl button{
      .deviceId = "pad:preview",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 3,
      .direction = input::ControlDirection::Any};

  pipeline.consumeRegistryEvent(
      {.control = button, .rawValue = 1.0, .normalizedValue = 1.0F});
  pipeline.consumeRegistryEvent(
      {.control = button, .rawValue = 0.0, .normalizedValue = 0.0F});

  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 2},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 2,
                   .backSpin = false},
              },
          "excluding registry keyboard events retains controller input");
}

void testDirectionalScratchDisconnectFallsBackThenResets() {
  RecordingControl control;
  const auto clockwiseControl =
      input::PhysicalControl{.deviceId = "pad:clockwise",
                             .deviceClass = input::DeviceClass::GameController,
                             .kind = input::ControlKind::Button,
                             .index = 1,
                             .direction = input::ControlDirection::Any};
  const auto counterClockwiseControl =
      input::PhysicalControl{.deviceId = "pad:counter-clockwise",
                             .deviceClass = input::DeviceClass::GameController,
                             .kind = input::ControlKind::Button,
                             .index = 2,
                             .direction = input::ControlDirection::Any};
  const InputProfile profile{
      .bindings = {
          {.id = "clockwise",
           .scope = {1, 7},
           .action = {input::LogicalActionKind::ScratchClockwise},
           .control = clockwiseControl},
          {.id = "counter-clockwise",
           .scope = {1, 7},
           .action = {input::LogicalActionKind::ScratchCounterClockwise},
           .control = counterClockwiseControl}}};
  LogicalGameplayInputPipeline pipeline(control, profile,
                                        makeGameplayInputScopes(7));
  pipeline.consumeRegistryEvent(controlEvent(clockwiseControl, true));
  pipeline.consumeRegistryEvent(controlEvent(counterClockwiseControl, true));
  control.calls.clear();
  pipeline.disconnectDevice("pad:counter-clockwise");
  require(
      control.calls ==
          std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7}},
      "disconnecting the newest scratch direction reactivates the older "
      "device hold");
  pipeline.reset();
  require(
      control.calls ==
          std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release,
               .lane = 7,
               .backSpin = false}},
      "pipeline reset releases the final effective scratch hold once");
}

void testDirectionalScratchResetClearsBothDirectionsAtomically() {
  const auto runReset = [](bool clockwisePressedFirst) {
    RecordingControl control;
    const input::PhysicalControl clockwiseControl{
        .deviceId = "pad:reset",
        .deviceClass = input::DeviceClass::GameController,
        .kind = input::ControlKind::Button,
        .index = 1,
        .direction = input::ControlDirection::Any};
    const input::PhysicalControl counterClockwiseControl{
        .deviceId = "pad:reset",
        .deviceClass = input::DeviceClass::GameController,
        .kind = input::ControlKind::Button,
        .index = 2,
        .direction = input::ControlDirection::Any};
    const InputProfile profile{
        .bindings = {
            {.id = "clockwise",
             .scope = {1, 7},
             .action = {input::LogicalActionKind::ScratchClockwise},
             .control = clockwiseControl},
            {.id = "counter-clockwise",
             .scope = {1, 7},
             .action = {input::LogicalActionKind::ScratchCounterClockwise},
             .control = counterClockwiseControl}}};
    LogicalGameplayInputPipeline pipeline(control, profile,
                                          makeGameplayInputScopes(7));

    const auto &first =
        clockwisePressedFirst ? clockwiseControl : counterClockwiseControl;
    const auto &second =
        clockwisePressedFirst ? counterClockwiseControl : clockwiseControl;
    pipeline.consumeRegistryEvent(controlEvent(first, true));
    pipeline.consumeRegistryEvent(controlEvent(second, true));
    control.calls.clear();

    pipeline.reset();
    const auto resetCalls = control.calls;
    control.calls.clear();
    pipeline.reset();
    require(control.calls.empty(), "an atomic scratch reset is idempotent");
    return resetCalls;
  };

  const std::vector expected{ControlCall{
      .kind = ControlCall::Kind::Release, .lane = 7, .backSpin = false}};
  require(runReset(true) == expected,
          "reset atomically clears clockwise then counter-clockwise holds");
  require(runReset(false) == expected,
          "reset atomically clears counter-clockwise then clockwise holds");
}

void testSameDeviceScratchDisconnectClearsBothDirectionsAtomically() {
  RecordingControl control;
  const input::PhysicalControl clockwiseControl{
      .deviceId = "pad:shared",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 1,
      .direction = input::ControlDirection::Any};
  const input::PhysicalControl counterClockwiseControl{
      .deviceId = "pad:shared",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 2,
      .direction = input::ControlDirection::Any};
  const InputProfile profile{
      .bindings = {
          {.id = "clockwise",
           .scope = {1, 7},
           .action = {input::LogicalActionKind::ScratchClockwise},
           .control = clockwiseControl},
          {.id = "counter-clockwise",
           .scope = {1, 7},
           .action = {input::LogicalActionKind::ScratchCounterClockwise},
           .control = counterClockwiseControl}}};
  LogicalGameplayInputPipeline pipeline(control, profile,
                                        makeGameplayInputScopes(7));

  pipeline.consumeRegistryEvent(controlEvent(counterClockwiseControl, true));
  pipeline.consumeRegistryEvent(controlEvent(clockwiseControl, true));
  control.calls.clear();
  pipeline.disconnectDevice("pad:shared");

  require(control.calls ==
              std::vector<ControlCall>{{.kind = ControlCall::Kind::Release,
                                        .lane = 7,
                                        .backSpin = false}},
          "same-device disconnect clears both scratch directions without a "
          "synthetic opposite press");
  control.calls.clear();
  pipeline.disconnectDevice("pad:shared");
  require(control.calls.empty(),
          "same-device scratch disconnect is idempotent");
}

void testScratchDisconnectPreservesIndependentDirectionReferences() {
  RecordingControl control;
  const input::PhysicalControl sharedClockwiseControl{
      .deviceId = "pad:shared",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 1,
      .direction = input::ControlDirection::Any};
  const input::PhysicalControl survivingClockwiseControl{
      .deviceId = "pad:survivor",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 3,
      .direction = input::ControlDirection::Any};
  const input::PhysicalControl sharedCounterClockwiseControl{
      .deviceId = "pad:shared",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 2,
      .direction = input::ControlDirection::Any};
  const InputProfile profile{
      .bindings = {
          {.id = "clockwise-shared",
           .scope = {1, 7},
           .action = {input::LogicalActionKind::ScratchClockwise},
           .control = sharedClockwiseControl},
          {.id = "clockwise-survivor",
           .scope = {1, 7},
           .action = {input::LogicalActionKind::ScratchClockwise},
           .control = survivingClockwiseControl},
          {.id = "counter-clockwise-shared",
           .scope = {1, 7},
           .action = {input::LogicalActionKind::ScratchCounterClockwise},
           .control = sharedCounterClockwiseControl}}};
  LogicalGameplayInputPipeline pipeline(control, profile,
                                        makeGameplayInputScopes(7));

  pipeline.consumeRegistryEvent(controlEvent(sharedClockwiseControl, true));
  pipeline.consumeRegistryEvent(controlEvent(survivingClockwiseControl, true));
  pipeline.consumeRegistryEvent(
      controlEvent(sharedCounterClockwiseControl, true));
  control.calls.clear();
  pipeline.disconnectDevice("pad:shared");

  require(
      control.calls ==
          std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7}},
      "disconnect falls back to an independently referenced scratch direction");
  pipeline.disconnectDevice("pad:survivor");
  require(
      control.calls ==
          std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release,
               .lane = 7,
               .backSpin = false}},
      "the independently referenced scratch direction releases with its "
      "final device");
}

void testDefaultDpProfileActivatesSecondPlayerScope() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});
  const InputProfile profile = makeDefaultInputProfile();
  InputBindingResolver resolver(
      profile, makeGameplayInputScopes(14),
      {.onTransitions =
           [&](std::span<const input::LogicalInputTransition> transitions) {
             adapter.apply(transitions);
           }});
  resolver.consume(keyEvent(SDL_SCANCODE_M, true));
  resolver.consume(keyEvent(SDL_SCANCODE_M, false));
  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 8},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 8,
                   .backSpin = false},
              },
          "14K player-two defaults remain lanes 8-15 through active scopes");
}

void testLegacyKeyboardCallbacksPreservePhysicalScancodes() {
  require(InputNormalizer::normalizeScancode(SDL_SCANCODE_S, ScanCode) ==
              SDL_SCANCODE_S,
          "legacy SDL scan-code callbacks stay physical-layout based");
  require(InputNormalizer::normalizeScancode(-1, ScanCode) ==
              SDL_SCANCODE_UNKNOWN,
          "invalid legacy scan codes fail closed");
}

void testLaneAndDirectionalScratchShareOneEffectiveLaneHold() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::Lane, true, 7),
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, true),
      transition({1, 7}, input::LogicalActionKind::Lane, false, 7, 0.0F),
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, false, 0,
                 0.0F),
  });
  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 7},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 7,
                   .backSpin = false},
              },
          "digital and directional scratch bindings reference one lane hold");
}

void testSameLaneAcrossScopesUsesReferenceSemantics() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});
  adapter.apply(std::vector{
      transition({1, 14}, input::LogicalActionKind::Lane, true, 3),
      transition({2, 14}, input::LogicalActionKind::Lane, true, 3),
      transition({1, 14}, input::LogicalActionKind::Lane, false, 3, 0.0F),
  });
  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 3},
              },
          "releasing one logical scope preserves another scope's lane hold");
  adapter.apply(std::vector{
      transition({2, 14}, input::LogicalActionKind::Lane, false, 3, 0.0F),
  });
  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 3},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 3,
                   .backSpin = false},
              },
          "logical scopes sharing a lane release only after the final hold");
}

void testTouchAndHardwareShareOneLaneOwnershipBoundary() {
  RecordingControl control;
  std::vector<LogicalGameplayInputAdapter::AppliedTransition> applied;
  LogicalGameplayInputPipeline pipeline(
      control, makeDefaultInputProfile(), makeGameplayInputScopes(7), {}, {},
      [&](const auto &value) { applied.push_back(value); });
  const auto touchDown =
      transition({1, 7}, input::LogicalActionKind::Lane, true, 0);
  const auto touchUp =
      transition({1, 7}, input::LogicalActionKind::Lane, false, 0, 0.0F);

  pipeline.consumeDirectKeyboard(SDL_SCANCODE_S, true);
  (void)pipeline.consumeTouchTransition(touchDown);
  (void)pipeline.consumeTouchTransition(touchUp);
  pipeline.consumeDirectKeyboard(SDL_SCANCODE_S, false);

  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 0},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 0,
                   .backSpin = false}},
          "touch release cannot end an overlapping hardware lane hold");
  require(applied.size() == 2 && applied.front().pressed &&
              !applied.back().pressed,
          "overlapping touch and hardware owners emit one replay edge pair");

  control.calls.clear();
  applied.clear();
  (void)pipeline.consumeTouchTransition(touchDown);
  pipeline.consumeDirectKeyboard(SDL_SCANCODE_S, true);
  pipeline.consumeDirectKeyboard(SDL_SCANCODE_S, false);
  (void)pipeline.consumeTouchTransition(touchUp);

  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 0},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 0,
                   .backSpin = false}},
          "hardware release cannot end an overlapping touch lane hold");
  require(applied.size() == 2 && applied.front().pressed &&
              !applied.back().pressed,
          "touch-first overlap still emits one replay edge pair");
}

void testTouchScratchAndDigitalScratchShareOneOwnershipBoundary() {
  RecordingControl control;
  std::vector<LogicalGameplayInputAdapter::AppliedTransition> applied;
  LogicalGameplayInputAdapter adapter(
      control, {}, [&](const auto &value) { applied.push_back(value); });
  const auto digitalDown =
      transition({1, 7}, input::LogicalActionKind::Lane, true, 7);
  const auto digitalUp =
      transition({1, 7}, input::LogicalActionKind::Lane, false, 7, 0.0F);
  const auto touchDown = transition(
      {1, 7}, input::LogicalActionKind::ScratchClockwise, true);
  const auto touchUp = transition(
      {1, 7}, input::LogicalActionKind::ScratchClockwise, false, 0, 0.0F);

  adapter.apply(std::span(&digitalDown, 1));
  (void)adapter.applyTouch(touchDown);
  (void)adapter.applyTouch(touchUp);
  adapter.apply(std::span(&digitalUp, 1));

  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 7},
                  {.kind = ControlCall::Kind::Release,
                   .lane = 7,
                   .backSpin = false}},
          "touch scratch release preserves an overlapping digital hold");
  require(applied.size() == 2 && applied.front().pressed &&
              !applied.back().pressed &&
              applied.front().control.kind ==
                  replay::LogicalControlKind::ScratchClockwise &&
              applied.back().control == applied.front().control,
          "overlapping scratch owners emit one canonical replay edge pair");
}

void testScratchReversalKeepsAnOverlappingDigitalHoldCoherent() {
  RecordingControl control;
  LogicalGameplayInputAdapter adapter(control, {});
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::Lane, true, 7),
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, true),
  });
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::ScratchClockwise, false, 0,
                 0.0F),
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 true),
  });
  adapter.apply(std::vector{
      transition({1, 7}, input::LogicalActionKind::Lane, false, 7, 0.0F),
      transition({1, 7}, input::LogicalActionKind::ScratchCounterClockwise,
                 false, 0, 0.0F),
  });
  require(
      control.calls ==
          std::vector<ControlCall>{
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release, .lane = 7, .backSpin = true},
              {.kind = ControlCall::Kind::Press, .lane = 7},
              {.kind = ControlCall::Kind::Release,
               .lane = 7,
               .backSpin = false},
          },
      "scratch reversal remains ordered while a digital scratch hold overlaps");
}

void testSavedCommandBindingsRespectRebindingAndRemoval() {
  for (const auto [action, defaultKey, reboundKey] : {
           std::tuple{input::LogicalActionKind::Start, SDL_SCANCODE_Q, SDL_SCANCODE_E},
           std::tuple{input::LogicalActionKind::Select, SDL_SCANCODE_W, SDL_SCANCODE_R},
           std::tuple{input::LogicalActionKind::Pause, SDL_SCANCODE_ESCAPE, SDL_SCANCODE_P}}) {
    auto profile = makeDefaultInputProfile();
    const auto scopes = makeGameplayInputScopes(7);
    require(hasActiveKeyboardActionBinding(profile, scopes, defaultKey, action),
            "Start, Select, and Pause defaults are real profile bindings");
    for (auto &binding : profile.bindings) {
      if (binding.scope == input::InputScope{1, 7} && binding.action.kind == action) {
        binding.control.index = reboundKey;
      }
    }
    std::vector<input::RealtimePhysicalInputTransition> edges;
    input::RealtimePhysicalInputRouter router(profile, scopes, [&](const auto &edge) {
      edges.push_back(edge);
      return true;
    });
    router.setGameplayEnabled(true, 0);
    router.consume(keyEvent(defaultKey, true), 100'000);
    require(edges.empty(), "rebound command stops responding to its old default key");
    router.consume(keyEvent(reboundKey, true), 110'000);
    require(std::ranges::count_if(edges, [&](const auto &edge) {
              return edge.type == input::RealtimePhysicalInputTransitionType::Command &&
                     edge.command.action.kind == action && edge.command.pressed;
            }) == 1,
            "rebound command responds through the configured input pipeline");
    std::erase_if(profile.bindings, [&](const auto &binding) {
      return binding.scope == input::InputScope{1, 7} && binding.action.kind == action;
    });
    edges.clear();
    input::RealtimePhysicalInputRouter cleared(profile, scopes, [&](const auto &edge) {
      edges.push_back(edge);
      return true;
    });
    cleared.setGameplayEnabled(true, 0);
    cleared.consume(keyEvent(defaultKey, true), 120'000);
    cleared.consume(keyEvent(reboundKey, true), 130'000);
    require(edges.empty(), "cleared command stays unbound without a hidden fallback");
  }
}

void testDefaultPauseRunsInTheOrderedLogicalPipeline() {
  RecordingControl control;
  const auto scopes = makeGameplayInputScopes(7);
  const InputProfile profile = makeDefaultInputProfile();
  std::vector<input::LogicalInputTransition> commands;
  std::size_t controlCallsAtPause = 0;
  LogicalGameplayInputPipeline pipeline(
      control, profile, scopes, [&](const auto &command) {
        commands.push_back(command);
        if (command.pressed &&
            command.action.kind == input::LogicalActionKind::Pause) {
          controlCallsAtPause = control.calls.size();
        }
      });

  pipeline.consumeRegistryEvent(keyEvent(SDL_SCANCODE_S, true));
  pipeline.consumeRegistryEvent(keyEvent(SDL_SCANCODE_ESCAPE, true));

  require(control.calls ==
                  std::vector<ControlCall>{
                      {.kind = ControlCall::Kind::Press, .lane = 0}} &&
              commands.size() == 1 && commands.front().pressed &&
              commands.front().action.kind == input::LogicalActionKind::Pause &&
              controlCallsAtPause == 1,
          "the lane edge is applied before the queued Escape pause binding");
}

void testCoverShortcutsRespectCustomBindings() {
  const auto scopes = makeGameplayInputScopes(14);
  auto profile = makeDefaultInputProfile();
  require(hasActiveKeyboardActionBinding(profile, scopes, SDL_SCANCODE_Q, input::LogicalActionKind::Start) &&
              hasActiveKeyboardActionBinding(profile, scopes, SDL_SCANCODE_W, input::LogicalActionKind::Select) &&
              hasActiveKeyboardActionBinding(profile, scopes, SDL_SCANCODE_UP, input::LogicalActionKind::LaneCoverDecrease) &&
              hasActiveKeyboardActionBinding(profile, scopes, SDL_SCANCODE_DOWN, input::LogicalActionKind::LaneCoverIncrease),
          "saved defaults provide START, SELECT, and cover arrows once for DP");
  InputProfile custom;
  custom.bindings.push_back({.id = "custom-q", .scope = {2, 14},
      .action = {input::LogicalActionKind::Lane, 8},
      .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                  .kind = input::ControlKind::Key, .index = SDL_SCANCODE_Q}});
  custom.bindings.push_back({.id = "custom-select", .scope = {1, 14},
      .action = {input::LogicalActionKind::Select, 0},
      .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                  .kind = input::ControlKind::Key, .index = SDL_SCANCODE_E}});
  input_profile::addMissingGameplayCommandBindings(custom);
  const auto &merged = custom;
  require(!hasActiveKeyboardActionBinding(merged, scopes, SDL_SCANCODE_Q, input::LogicalActionKind::Start) &&
              !hasActiveKeyboardActionBinding(merged, scopes, SDL_SCANCODE_W, input::LogicalActionKind::Select),
          "cover defaults never steal another player's key or duplicate a rebound command");
}

void testScratchlessStartSelectScratchCommands() {
  for (const int mode : {-5, -7, 4, 6, 8, 9, 24, 48}) {
    for (const auto modifier : {SDL_SCANCODE_Q, SDL_SCANCODE_W}) {
      for (const auto scratch : {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT}) {
        const auto scopes = makeGameplayInputScopes(mode);
        auto profile = makeDefaultInputProfile();
        if (mode == 9 || mode == 24 || mode == 48) {
          profile.bindings.push_back({.id = "dense-command-scratch", .scope = {1, mode},
              .action = {scratch == SDL_SCANCODE_LSHIFT
                             ? input::LogicalActionKind::ScratchCounterClockwise
                             : input::LogicalActionKind::ScratchClockwise},
              .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                          .kind = input::ControlKind::Key, .index = scratch}});
        }
        gameplay::StartSelectControl commands({.keyMode = std::abs(mode)});
        input::RealtimePhysicalInputRouter router(profile, scopes, [&](const auto &edge) {
          if (edge.type == input::RealtimePhysicalInputTransitionType::Command) {
            if (const auto control = scratchCommandControl(edge.command)) {
              (void)commands.apply(*control, edge.command.pressed, edge.steadyTimestampMicros);
            }
          }
          if (mode > 0 && edge.type != input::RealtimePhysicalInputTransitionType::Command) {
            require(edge.replayOnly && !replay::isDirectionalScratchControl(edge.replayControl.kind),
                    "command scratches never press note lanes or enter replays");
          }
          if (edge.hasReplayControl) {
            (void)commands.apply(edge.replayControl,
                edge.type == input::RealtimePhysicalInputTransitionType::Press,
                edge.steadyTimestampMicros);
          }
          return true;
        });
        router.setGameplayEnabled(true, 0);
        router.consume(keyEvent(modifier, true), 100'000);
        router.consume(keyEvent(scratch, true), 110'000);
        const auto actions = commands.tick(120'000);
        require(actions.size() == 1 &&
                    actions[0].kind == (modifier == SDL_SCANCODE_Q
                        ? gameplay::StartSelectControlActionKind::AdjustLaneCover
                        : gameplay::StartSelectControlActionKind::AdjustDuration) &&
                    actions[0].delta == (scratch == SDL_SCANCODE_LSHIFT ? -1 : 1),
                "scratchless Start/Select plus either scratch direction adjusts cover/duration");
        router.consume(keyEvent(scratch, false), 130'000);
        require(commands.tick(200'000).empty(),
                "releasing scratch stops scratchless command repeats");
      }
    }
  }
}

void testScratchlessScratchFallbackRespectsCustomBindings() {
  for (const int mode : {-5, -7, 4, 6, 8}) {
    InputProfile saved;
    saved.bindings.push_back({.id = "occupied-shift", .scope = {1, mode},
        .action = {input::LogicalActionKind::Lane, 0},
        .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                    .kind = input::ControlKind::Key, .index = SDL_SCANCODE_LSHIFT}});
    saved.bindings.push_back({.id = "custom-scratch", .scope = {1, mode},
        .action = {input::LogicalActionKind::ScratchClockwise},
        .control = {.deviceId = "pad", .deviceClass = input::DeviceClass::GameController,
                    .kind = input::ControlKind::Button, .index = 0}});
    const auto scopes = makeGameplayInputScopes(mode);
    input_profile::addMissingGameplayCommandBindings(saved);
    const auto &profile = saved;
    require(!hasActiveKeyboardActionBinding(profile, scopes, SDL_SCANCODE_LSHIFT,
                input::LogicalActionKind::ScratchCounterClockwise) &&
            !hasActiveKeyboardActionBinding(profile, scopes, SDL_SCANCODE_RSHIFT,
                input::LogicalActionKind::ScratchClockwise),
            "scratchless scratch fallbacks yield to occupied keys and custom controller actions");

  }
}

void testCommandScratchPreservesDenseKeysAndHeldDirection() {
  for (const int mode : {8, 9, 24, 48, 130}) {
    RecordingControl notes;
    gameplay::StartSelectControl commands({.keyMode = mode});
    (void)commands.apply({.kind = replay::LogicalControlKind::Start}, true, 100'000);
    LogicalGameplayInputAdapter adapter(notes, [&](const auto &edge) {
      if (const auto control = scratchCommandControl(edge)) {
        (void)commands.apply(*control, edge.pressed, edge.timestampMicros);
      }
    });
    adapter.apply(std::vector{
        transition({1, mode}, input::LogicalActionKind::Lane, true, 7),
        transition({1, mode}, input::LogicalActionKind::ScratchClockwise, true),
        transition({1, mode}, input::LogicalActionKind::ScratchCounterClockwise, true),
        transition({1, mode}, input::LogicalActionKind::ScratchCounterClockwise, false),
    });
    const auto actions = commands.tick(200'000);
    require(actions.size() == 1 && actions[0].delta == 1,
            "releasing the newest command scratch restores the older held direction");
    adapter.apply(std::vector{
        transition({1, mode}, input::LogicalActionKind::ScratchClockwise, false),
        transition({1, mode}, input::LogicalActionKind::Lane, false, 7),
    });
    require(notes.calls == std::vector<ControlCall>{
                {.kind = ControlCall::Kind::Press, .lane = 7},
                {.kind = ControlCall::Kind::Release, .lane = 7}},
            "command scratch never presses or releases the overlapping key lane");
    require(commands.tick(300'000).empty(), "command scratch releases stop repeats");
  }
}

void testIndependentScratchlessGameplayBindings() {
  for (const int mode : {5, 7}) {
    auto profile = makeDefaultInputProfile();
    const auto canonicalKey = mode == 5 ? SDL_SCANCODE_D : SDL_SCANCODE_S;
    for (auto &binding : profile.bindings) {
      if (binding.scope == input::InputScope{1, -mode} &&
          binding.action.kind == input::LogicalActionKind::Lane && binding.action.lane == 0) {
        binding.control.index = SDL_SCANCODE_A;
      }
    }
    std::vector<input::RealtimePhysicalInputTransition> output;
    input::RealtimePhysicalInputRouter router(
        profile, makeGameplayInputScopes(-mode), [&](const auto &transition) {
          output.push_back(transition);
          return true;
        });
    router.setGameplayEnabled(true, 0);
    router.consume(keyEvent(canonicalKey, true), 10);
    require(output.empty(), "original-mode binding cannot trigger scratchless play");
    router.consume(keyEvent(SDL_SCANCODE_A, true), 20);
    router.consume(keyEvent(SDL_SCANCODE_A, false), 30);
    require(output.size() == 2 && output[0].lane == 0 && output[1].lane == 0 &&
                output[0].hasReplayControl && output[1].hasReplayControl &&
                output[0].replayControl.kind == replay::LogicalControlKind::Lane &&
                output[0].replayControl.lane == 0 && output[0].replayControl.player == 1,
            "scratchless custom bindings route physical edges with canonical replay controls");

    RecordingControl control;
    LogicalGameplayInputPipeline pipeline(control, profile, makeGameplayInputScopes(-mode));
    pipeline.consumeDirectKeyboard(SDL_SCANCODE_A, true);
    pipeline.setBindings(profile, makeGameplayInputScopes(mode));
    require(control.calls.size() == 2 && control.calls.back().kind == ControlCall::Kind::Release,
            "switching mode for a new attempt releases held scratchless keys");
    pipeline.consumeDirectKeyboard(SDL_SCANCODE_A, true);
    require(control.calls.size() == 2, "new attempt rejects previous scope bindings");
    pipeline.consumeDirectKeyboard(canonicalKey, true);
    require(control.calls.size() == 3 && control.calls.back().lane == 0,
            "new attempt uses original-mode bindings after scratch is added");
  }
}

void testAndroidExternalInputLifecycleWithoutRenderPump() {
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      makeDefaultInputProfile(), makeGameplayInputScopes(7),
      [&](const auto &edge) { output.push_back(edge); return true; });
  input::AndroidRealtimeInputGate gate(router);
  const auto down = keyEvent(SDL_SCANCODE_D, true);
  const auto up = keyEvent(SDL_SCANCODE_D, false);
  gate.consume(down, 1);
  require(output.empty(), "stopped Android ingress drops input");
  gate.setEnabled(true, 2);
  require(output.empty(), "enabling does not replay stopped input");
  gate.consume(down, 3);
  gate.consume(down, 4);
  require(output.size() == 1 && output[0].steadyTimestampMicros == 3,
          "producer ingress delivers one edge with native time without a render pump");
  gate.setFocused(false, 5);
  require(output.size() == 2 && output.back().type == input::RealtimePhysicalInputTransitionType::Release,
          "focus loss immediately cancels a held key");
  gate.consume(down, 6);
  gate.setFocused(true, 7);
  require(output.size() == 2, "unfocused input does not replay on focus gain");
  gate.consume(down, 8);
  gate.setKeyboardTextFocused(true, 9);
  require(output.size() == 4, "text focus releases held keyboard ownership");
  gate.consume(down, 10);
  gate.setKeyboardTextFocused(false, 11);
  require(output.size() == 4, "text entry cannot become a gameplay press");
  gate.consume(down, 12);
  gate.disconnectDevice("keyboard", 13);
  require(output.size() == 6, "device disconnect releases before rendering");
  gate.consume(down, 14);
  gate.setEnabled(false, 15);
  require(output.size() == 8, "background or pause releases active devices");
  gate.consume(down, 16);
  gate.consume(up, 17);
  gate.setEnabled(true, 18);
  require(output.size() == 8, "background input never survives resume");
  gate.consume(down, 19);
  gate.consume(up, 20);
  require(output.size() == 10, "fresh foreground input still works");
}

void testAndroidPausedCommandsRemainUsableWithoutResurrectingLanes() {
  InputProfile profile;
  for (const auto &[scancode, kind] : {
      std::pair{SDL_SCANCODE_D, input::LogicalActionKind::Lane},
      std::pair{SDL_SCANCODE_P, input::LogicalActionKind::Pause},
      std::pair{SDL_SCANCODE_R, input::LogicalActionKind::Retry}}) {
    profile.bindings.push_back({.id = std::to_string(scancode), .scope = {1, 7},
        .action = {.kind = kind, .lane = 0},
        .control = {.deviceId = "keyboard", .deviceClass = input::DeviceClass::Keyboard,
                    .kind = input::ControlKind::Key, .index = scancode}});
  }
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(profile, makeGameplayInputScopes(7),
      [&](const auto &edge) { output.push_back(edge); return true; });
  input::AndroidRealtimeInputGate gate(router);
  gate.setEnabled(true, 1);
  gate.setEnabled(false, 2);
  gate.consume(keyEvent(SDL_SCANCODE_D, true), 3);
  gate.consume(keyEvent(SDL_SCANCODE_P, true), 4);
  gate.consume(keyEvent(SDL_SCANCODE_R, true), 5);
  require(output.size() == 2 &&
              output[0].type == input::RealtimePhysicalInputTransitionType::Command &&
              output[0].command.action.kind == input::LogicalActionKind::Pause &&
              output[1].command.action.kind == input::LogicalActionKind::Retry,
          "paused Android input still emits Pause and Retry commands");
  gate.setFocused(false, 6);
  const auto afterBackground = output.size();
  gate.consume(keyEvent(SDL_SCANCODE_P, true), 7);
  gate.setFocused(true, 9);
  gate.consume(keyEvent(SDL_SCANCODE_P, true), 8);
  require(output.size() == afterBackground,
          "background while paused clears commands and rejects delayed background input");
  gate.consume(keyEvent(SDL_SCANCODE_P, true), 10);
  require(output.size() == afterBackground + 1 && output.back().command.pressed,
          "foreground while paused restores command input without a window-focus event");
  gate.setEnabled(true, 11);
  for (const auto &edge : output) {
    require(edge.type == input::RealtimePhysicalInputTransitionType::Command,
            "paused lane presses never resurrect on resume");
  }
  const auto before = output.size();
  gate.setFocused(false, 12);
  gate.consume(keyEvent(SDL_SCANCODE_P, true), 13);
  gate.setFocused(true, 15);
  gate.consume(keyEvent(SDL_SCANCODE_D, true), 14);
  require(output.size() == before, "unfocused commands and delayed pre-resume edges are ignored");
}

void testAndroidExternalDevicesCancelWithoutDeviceSnapshot() {
  for (const auto deviceClass : {input::DeviceClass::GameController,
                                input::DeviceClass::Joystick, input::DeviceClass::Midi}) {
    InputProfile profile;
    const input::PhysicalControl control{
        .deviceId = "newly-connected", .deviceClass = deviceClass,
        .kind = deviceClass == input::DeviceClass::Midi
                    ? input::ControlKind::MidiNote : input::ControlKind::Button,
        .index = 60};
    profile.bindings.push_back({.id = "external", .scope = {1, 7},
        .action = {.kind = input::LogicalActionKind::Lane, .lane = 0}, .control = control});
    std::vector<input::RealtimePhysicalInputTransition> output;
    input::RealtimePhysicalInputRouter router(profile, makeGameplayInputScopes(7),
        [&](const auto &edge) { output.push_back(edge); return true; });
    input::AndroidRealtimeInputGate gate(router);
    gate.setEnabled(true, 1);
    gate.setKeyboardTextFocused(true, 2);
    gate.consume({.control = control, .rawValue = 127, .normalizedValue = 1.0F}, 3);
    require(output.size() == 1, "text focus does not block external non-keyboard devices");
    gate.setFocused(false, 4);
    require(output.size() == 2 && output.back().type == input::RealtimePhysicalInputTransitionType::Release,
            "focus loss cancels each external source without a rendered device snapshot");
    gate.consume({.control = control, .rawValue = 127, .normalizedValue = 1.0F}, 5);
    gate.setFocused(true, 6);
    require(output.size() == 2, "unfocused controller and MIDI input is discarded");
  }
}

void testRealtimePhysicalInputPreservesNativeTimestamp() {
  InputProfile profile;
  profile.bindings.push_back(
      {.id = "native-key-lane",
       .scope = {.player = 1, .keyMode = 7},
       .action = {.kind = input::LogicalActionKind::Lane, .lane = 3},
       .control = {.deviceId = "keyboard",
                   .deviceClass = input::DeviceClass::Keyboard,
                   .kind = input::ControlKind::Key,
                   .index = SDL_SCANCODE_F}});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(7),
      [&](const auto &transition) {
        output.push_back(transition);
        return true;
      });
  router.setGameplayEnabled(true, 9000);

  input::PhysicalInputEvent down{
      .control = {.deviceId = "keyboard",
                  .deviceClass = input::DeviceClass::Keyboard,
                  .kind = input::ControlKind::Key,
                  .index = SDL_SCANCODE_F},
      .rawValue = 1.0,
      .normalizedValue = 1.0F};
  input::PhysicalInputEvent up = down;
  up.rawValue = 0.0;
  up.normalizedValue = 0.0F;
  router.consume(down, 1234567);
  router.consume(up, 1234999);

  require(output.size() == 2 &&
              output[0].type ==
                  input::RealtimePhysicalInputTransitionType::Press &&
              output[0].lane == 3 &&
              output[0].hasReplayControl &&
              output[0].replayControl ==
                  replay::LogicalControl{.kind =
                                             replay::LogicalControlKind::Lane,
                                         .player = 1,
                                         .lane = 3} &&
              output[0].steadyTimestampMicros == 1234567 &&
              output[1].type ==
                  input::RealtimePhysicalInputTransitionType::Release &&
              output[1].lane == 3 &&
              output[1].hasReplayControl &&
              output[1].replayControl == output[0].replayControl &&
              output[1].steadyTimestampMicros == 1234999,
          "native physical edges reach realtime lanes with their source "
          "timestamps");
}

void testNonStockKeyModesCaptureBmsChannelReplayControls() {
  struct Case {
    int keyMode;
    int physicalLane;
  };
  for (const auto [keyMode, lane] :
       {Case{4, 4}, Case{6, 6}, Case{8, 7}}) {
    InputProfile profile;
    profile.bindings.push_back(
        {.id = "custom-key-lane",
         .scope = {.player = 1, .keyMode = keyMode},
         .action = {.kind = input::LogicalActionKind::Lane, .lane = lane},
         .control = {.deviceId = "keyboard",
                     .deviceClass = input::DeviceClass::Keyboard,
                     .kind = input::ControlKind::Key,
                     .index = SDL_SCANCODE_D}});
    std::vector<input::RealtimePhysicalInputTransition> output;
    input::RealtimePhysicalInputRouter router(
        profile, makeGameplayInputScopes(keyMode),
        [&](const auto &transition) {
          output.push_back(transition);
          return true;
        });
    router.setGameplayEnabled(true, 9000);

    const auto down = keyEvent(SDL_SCANCODE_D, true);
    const auto up = keyEvent(SDL_SCANCODE_D, false);
    router.consume(down, 1234567);
    router.consume(up, 1234999);

    require(output.size() == 2 && output[0].lane == lane &&
                output[1].lane == lane && output[0].hasReplayControl &&
                output[1].hasReplayControl &&
                output[0].replayControl == replay::LogicalControl{
                    .kind = replay::LogicalControlKind::Lane,
                    .player = 1,
                    .lane = lane} &&
                output[1].replayControl == output[0].replayControl,
            "non-stock key modes capture their exact BMS channel lane in "
            "BRD metadata");
  }
}

void testArbitraryLaneInputDoesNotDependOnBrdControls() {
  struct Case {
    int keyMode;
    int physicalLane;
  };
  for (const auto [keyMode, lane] :
       {Case{1, 0}, Case{17, 31}, Case{65, 129}, Case{128, 1024}}) {
    InputProfile profile;
    profile.bindings.push_back(
        {.id = "custom-key-lane",
         .scope = {.player = 1, .keyMode = keyMode},
         .action = {.kind = input::LogicalActionKind::Lane, .lane = lane},
         .control = {.deviceId = "keyboard",
                     .deviceClass = input::DeviceClass::Keyboard,
                     .kind = input::ControlKind::Key,
                     .index = SDL_SCANCODE_D}});
    std::vector<input::RealtimePhysicalInputTransition> output;
    input::RealtimePhysicalInputRouter router(
        profile, makeGameplayInputScopes(keyMode),
        [&](const auto &transition) {
          output.push_back(transition);
          return true;
        });
    router.setGameplayEnabled(true, 9000);

    router.consume(keyEvent(SDL_SCANCODE_D, true), 1234567);
    router.consume(keyEvent(SDL_SCANCODE_D, false), 1234999);

    require(output.size() == 2 && output[0].lane == lane &&
                output[1].lane == lane && !output[0].hasReplayControl &&
                !output[1].hasReplayControl,
            "arbitrary physical lanes reach gameplay without requiring BRD "
            "control metadata");
  }
}

void testPhysicalTouchLaneDoesNotDependOnBrdControls() {
  RecordingControl control;
  std::vector<LogicalGameplayInputAdapter::AppliedTransition> applied;
  LogicalGameplayInputPipeline pipeline(
      control, makeDefaultInputProfile(), makeGameplayInputScopes(4), {}, {},
      [&](const auto &transition) { applied.push_back(transition); });

  (void)pipeline.consumePhysicalTouchLane(
      {.player = 1, .keyMode = 4}, 4, true, std::nullopt, 123000);
  (void)pipeline.consumePhysicalTouchLane(
      {.player = 1, .keyMode = 4}, 4, false, std::nullopt, 143000);

  require(control.calls ==
              std::vector<ControlCall>{
                  {.kind = ControlCall::Kind::Press, .lane = 4},
                  {.kind = ControlCall::Kind::Release, .lane = 4}},
          "physical touch lanes reach gameplay without a BRD layout");
  require(control.timestamps == std::vector<std::int64_t>{123000, 143000} &&
              applied.size() == 2 && applied[0].source.timestampMicros == 123000 &&
              applied[1].source.timestampMicros == 143000,
          "delayed touch press/release preserve ingress interval for judging and replay");
  require(applied.size() == 2 && applied[0].physicalLane == 4 &&
              applied[1].physicalLane == 4 &&
              applied[0].hasReplayControl && applied[1].hasReplayControl &&
              applied[0].control == replay::LogicalControl{
                  .kind = replay::LogicalControlKind::Lane,
                  .player = 1,
                  .lane = 4} &&
              applied[1].control == applied[0].control,
          "physical touch lanes preserve non-stock BRD channel metadata");
}

void testRealtimeScratchReversalCarriesCanonicalDirections() {
  InputProfile profile;
  const input::PhysicalControl clockwise{
      .deviceId = "pad:scratch",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 1};
  const input::PhysicalControl counterClockwise{
      .deviceId = "pad:scratch",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 2};
  profile.bindings.push_back({.id = "scratch-cw",
                              .scope = {1, 7},
                              .action = {input::LogicalActionKind::
                                             ScratchClockwise},
                              .control = clockwise});
  profile.bindings.push_back({.id = "scratch-ccw",
                              .scope = {1, 7},
                              .action = {input::LogicalActionKind::
                                             ScratchCounterClockwise},
                              .control = counterClockwise});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(7),
      [&](const auto &value) {
        output.push_back(value);
        return true;
      });
  router.setGameplayEnabled(true, 50);
  router.consume(controlEvent(clockwise, true), 100);
  router.consume(controlEvent(counterClockwise, true), 200);
  router.consume(controlEvent(clockwise, false), 250);
  router.consume(controlEvent(counterClockwise, false), 300);

  require(output.size() == 4 &&
              output[0].type ==
                  input::RealtimePhysicalInputTransitionType::Press &&
              output[0].replayControl.kind ==
                  replay::LogicalControlKind::ScratchClockwise &&
              output[1].type ==
                  input::RealtimePhysicalInputTransitionType::Release &&
              output[1].backSpin &&
              output[1].replayControl.kind ==
                  replay::LogicalControlKind::ScratchClockwise &&
              output[2].type ==
                  input::RealtimePhysicalInputTransitionType::Press &&
              output[2].replayControl.kind ==
                  replay::LogicalControlKind::ScratchCounterClockwise &&
              output[3].type ==
                  input::RealtimePhysicalInputTransitionType::Release &&
              output[3].replayControl.kind ==
                  replay::LogicalControlKind::ScratchCounterClockwise,
          "realtime scratch reversal keeps the exact ordered logical sides");
}

void testRealtimeStartProducesCommandAndReplayEdge() {
  InputProfile profile;
  const input::PhysicalControl start{
      .deviceId = "pad:start",
      .deviceClass = input::DeviceClass::GameController,
      .kind = input::ControlKind::Button,
      .index = 7};
  profile.bindings.push_back({.id = "start",
                              .scope = {1, 7},
                              .action = {input::LogicalActionKind::Start},
                              .control = start});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(7),
      [&](const auto &value) {
        output.push_back(value);
        return true;
      });
  router.setGameplayEnabled(true, 50);
  router.consume(controlEvent(start, true), 100);
  router.consume(controlEvent(start, false), 200);

  require(output.size() == 4 &&
              output[0].type ==
                  input::RealtimePhysicalInputTransitionType::Command &&
              output[1].replayOnly && output[1].hasReplayControl &&
              output[1].replayControl.kind ==
                  replay::LogicalControlKind::Start &&
              output[1].type ==
                  input::RealtimePhysicalInputTransitionType::Press &&
              output[2].type ==
                  input::RealtimePhysicalInputTransitionType::Command &&
              output[3].replayOnly &&
              output[3].replayControl.kind ==
                  replay::LogicalControlKind::Start &&
              output[3].type ==
                  input::RealtimePhysicalInputTransitionType::Release,
          "Start remains a UI command and also enters the raw replay stream");
}

void testRealtimePhysicalInputCancellationRetiresHeldLane() {
  InputProfile profile;
  profile.bindings.push_back(
      {.id = "cancelled-keyboard-lane",
       .scope = {.player = 1, .keyMode = 7},
       .action = {.kind = input::LogicalActionKind::Lane, .lane = 5},
       .control = {.deviceId = "keyboard",
                   .deviceClass = input::DeviceClass::Keyboard,
                   .kind = input::ControlKind::Key,
                   .index = SDL_SCANCODE_D}});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(7),
      [&](const auto &transition) {
        output.push_back(transition);
        return true;
      });
  router.setGameplayEnabled(true, 100);
  router.consume(keyEvent(SDL_SCANCODE_D, true), 200);
  router.cancelInputs(300);
  router.cancelInputs(350);
  router.consume(keyEvent(SDL_SCANCODE_D, false), 400);
  require(output.size() == 2 &&
              output[0].type == input::RealtimePhysicalInputTransitionType::Press &&
              output[1].type == input::RealtimePhysicalInputTransitionType::Release &&
              output[1].lane == 5 && output[1].steadyTimestampMicros == 300 &&
              output[1].hasReplayControl,
          "input cancellation releases held ownership once with its own replay timestamp");
  router.consume(keyEvent(SDL_SCANCODE_D, true), 500);
  require(output.size() == 3 &&
              output.back().type == input::RealtimePhysicalInputTransitionType::Press &&
              output.back().steadyTimestampMicros == 500,
          "input cancellation permits a fresh press without pausing gameplay");
}

void testPauseRetiresModifiersAndSynchronizesScratch() {
  using Edge = input::RealtimePhysicalInputTransitionType;
  using Kind = replay::LogicalControlKind;
  for (const bool disconnect : {false, true}) {
    gameplay::StartSelectControl controls({.keyMode = 7});
    std::vector<input::RealtimePhysicalInputTransition> edges;
    input::RealtimePhysicalInputRouter router(
        makeDefaultInputProfile(), makeGameplayInputScopes(7),
        [&](const auto &edge) {
          if (edge.type != Edge::Command) {
            edges.push_back(edge);
            if (gameplay::tracksStartSelectInput(edge.replayControl.kind, edge.replayOnly)) {
              (void)controls.apply(edge.replayControl, edge.type == Edge::Press,
                                   edge.steadyTimestampMicros);
            }
          }
          return true;
        });
    router.setGameplayEnabled(true, 1);
    router.consume(keyEvent(SDL_SCANCODE_Q, true), 100'000);
    router.consume(keyEvent(SDL_SCANCODE_W, true), 110'000);
    router.setGameplayEnabled(false, 150'000);
    require(edges.size() == 4 && edges[2].type == Edge::Release &&
                edges[3].type == Edge::Release && edges[2].replayOnly &&
                edges[3].replayOnly && edges[2].steadyTimestampMicros == 150'000 &&
                edges[0].replayControl == edges[2].replayControl &&
                edges[1].replayControl == edges[3].replayControl,
            "pausing closes each published Start/Select replay press");
    controls.cancelModifiers();
    require(controls.apply({.kind = Kind::Start}, true, 170'000).empty(),
            "pause also disarms the double Start timer");
    controls.cancelModifiers();
    if (disconnect) router.disconnectDevice("keyboard", 200'000);
    else router.consume(keyEvent(SDL_SCANCODE_Q, false), 200'000);
    require(controls.tick(1'200'000).empty(), "a paused chord never exits");
    router.setGameplayEnabled(true, 1'300'000);
    router.consume(keyEvent(SDL_SCANCODE_W, false), 1'400'000);
    require(edges.size() == 4, "a late release after pause is not duplicated");
    router.consume(keyEvent(SDL_SCANCODE_Q, true), 1'500'000);
    router.consume(keyEvent(SDL_SCANCODE_Q, false), 1'510'000);
    require(edges.size() == 6, "fresh Start works after resume");
  }

  for (const auto first : {SDL_SCANCODE_LSHIFT, SDL_SCANCODE_RSHIFT}) {
    const auto second = first == SDL_SCANCODE_RSHIFT ? SDL_SCANCODE_LSHIFT : SDL_SCANCODE_RSHIFT;
    gameplay::StartSelectControl controls({.keyMode = 7});
    std::vector<input::RealtimePhysicalInputTransition> edges;
    input::RealtimePhysicalInputRouter router(
        makeDefaultInputProfile(), makeGameplayInputScopes(7),
        [&](const auto &edge) {
          if (edge.type != Edge::Command) {
            edges.push_back(edge);
            if (gameplay::tracksStartSelectInput(edge.replayControl.kind, edge.replayOnly)) {
              (void)controls.apply(edge.replayControl, edge.type == Edge::Press,
                                   edge.steadyTimestampMicros);
            }
          }
          return true;
        });
    router.setGameplayEnabled(true, 1);
    router.consume(keyEvent(first, true), 100'000);
    router.setGameplayEnabled(false, 150'000);
    router.consume(keyEvent(first, false), 200'000);
    router.consume(keyEvent(second, true), 210'000);
    router.setGameplayEnabled(true, 250'000);
    router.setGameplayEnabled(false, 260'000);
    router.setGameplayEnabled(true, 270'000);
    require(edges.size() == 3 && edges[1].replayOnly && edges[2].replayOnly &&
                edges[1].type == Edge::Release && edges[2].type == Edge::Press &&
                edges[1].replayControl.kind != edges[2].replayControl.kind,
            "scratch handoff on resume is published once without a new lane hit");
    router.consume(keyEvent(second, false), 300'000);
    for (const auto kind : {Kind::Start, Kind::Select}) {
      (void)controls.apply({.kind = kind}, true, 410'000);
      require(controls.tick(500'000).empty() && controls.tick(750'000).empty(),
              "released scratch never repeats after pause");
      (void)controls.apply({.kind = kind}, false, 790'000);
    }
  }
}

void testRealtimePhysicalInputPauseDefersReleasedLaneUntilResume() {
  InputProfile profile;
  profile.bindings.push_back(
      {.id = "native-controller-lane",
       .scope = {.player = 1, .keyMode = 7},
       .action = {.kind = input::LogicalActionKind::Lane, .lane = 5},
       .control = {.deviceId = "pad:one",
                   .deviceClass = input::DeviceClass::GameController,
                   .kind = input::ControlKind::Button,
                   .index = SDL_GAMEPAD_BUTTON_SOUTH}});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(7),
      [&](const auto &transition) {
        output.push_back(transition);
        return true;
      });
  router.setGameplayEnabled(true, 100);
  router.consume(
      {.control = {.deviceId = "pad:one",
                   .deviceClass = input::DeviceClass::GameController,
                   .kind = input::ControlKind::Button,
                   .index = SDL_GAMEPAD_BUTTON_SOUTH},
       .rawValue = 1.0,
       .normalizedValue = 1.0F},
      200);
  router.setGameplayEnabled(false, 300);
  router.consume(
      {.control = {.deviceId = "pad:one",
                   .deviceClass = input::DeviceClass::GameController,
                   .kind = input::ControlKind::Button,
                   .index = SDL_GAMEPAD_BUTTON_SOUTH},
       .rawValue = 0.0,
       .normalizedValue = 0.0F},
      400);
  router.setGameplayEnabled(true, 500);

  require(output.size() == 2 &&
              output[0].type ==
                  input::RealtimePhysicalInputTransitionType::Press &&
              output[1].type ==
                  input::RealtimePhysicalInputTransitionType::Release &&
              output[1].lane == 5 &&
              output[1].steadyTimestampMicros == 500,
          "a release received while paused is deferred until resume");
}

void testArbitraryPhysicalLaneReleaseWhilePausedReconcilesOnResume() {
  InputProfile profile;
  profile.bindings.push_back(
      {.id = "custom-lane-above-legacy-capacity",
       .scope = {.player = 1, .keyMode = 130},
       .action = {.kind = input::LogicalActionKind::Lane, .lane = 129},
       .control = {.deviceId = "keyboard",
                   .deviceClass = input::DeviceClass::Keyboard,
                   .kind = input::ControlKind::Key,
                   .index = SDL_SCANCODE_D}});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(130),
      [&](const auto &transition) {
        output.push_back(transition);
        return true;
      });
  router.setGameplayEnabled(true, 100);
  router.consume(keyEvent(SDL_SCANCODE_D, true), 200);
  router.setGameplayEnabled(false, 300);
  router.consume(keyEvent(SDL_SCANCODE_D, false), 400);
  router.setGameplayEnabled(true, 500);

  require(output.size() == 2 &&
              output.front().type ==
                  input::RealtimePhysicalInputTransitionType::Press &&
              output.back().type ==
                  input::RealtimePhysicalInputTransitionType::Release &&
              output.back().lane == 129 &&
              output.back().steadyTimestampMicros == 500,
          "arbitrary physical lane state reconciles across pause and resume");
}

void testExtremeImportedLaneUsesSparsePauseState() {
  constexpr int kExtremeLane = std::numeric_limits<int>::max();
  InputProfile profile;
  profile.bindings.push_back(
      {.id = "extreme-imported-lane",
       .scope = {.player = 1, .keyMode = 7},
       .action = {.kind = input::LogicalActionKind::Lane,
                  .lane = kExtremeLane},
       .control = {.deviceId = "keyboard",
                   .deviceClass = input::DeviceClass::Keyboard,
                   .kind = input::ControlKind::Key,
                   .index = SDL_SCANCODE_D}});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(7),
      [&](const auto &transition) {
        output.push_back(transition);
        return true;
      });
  router.setGameplayEnabled(true, 100);
  router.consume(keyEvent(SDL_SCANCODE_D, true), 200);
  router.setGameplayEnabled(false, 300);
  router.consume(keyEvent(SDL_SCANCODE_D, false), 400);
  router.setGameplayEnabled(true, 500);

  require(output.size() == 2 && output.front().lane == kExtremeLane &&
              output.back().lane == kExtremeLane &&
              output.back().type ==
                  input::RealtimePhysicalInputTransitionType::Release &&
              output.back().steadyTimestampMicros == 500,
          "extreme imported lanes reconcile without allocating by lane value");
}

void testRealtimePhysicalInputHeldThroughPauseStaysPressed() {
  InputProfile profile;
  profile.bindings.push_back(
      {.id = "native-controller-held-lane",
       .scope = {.player = 1, .keyMode = 7},
       .action = {.kind = input::LogicalActionKind::Lane, .lane = 5},
       .control = {.deviceId = "pad:one",
                   .deviceClass = input::DeviceClass::GameController,
                   .kind = input::ControlKind::Button,
                   .index = SDL_GAMEPAD_BUTTON_SOUTH}});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(7),
      [&](const auto &transition) {
        output.push_back(transition);
        return true;
      });
  router.setGameplayEnabled(true, 100);
  router.consume(
      {.control = {.deviceId = "pad:one",
                   .deviceClass = input::DeviceClass::GameController,
                   .kind = input::ControlKind::Button,
                   .index = SDL_GAMEPAD_BUTTON_SOUTH},
       .rawValue = 1.0,
       .normalizedValue = 1.0F},
      200);
  router.setGameplayEnabled(false, 300);
  router.setGameplayEnabled(true, 400);
  require(output.size() == 1 &&
              output.front().type ==
                  input::RealtimePhysicalInputTransitionType::Press,
          "pausing and resuming does not synthesize a held-lane release");

  router.consume(
      {.control = {.deviceId = "pad:one",
                   .deviceClass = input::DeviceClass::GameController,
                   .kind = input::ControlKind::Button,
                   .index = SDL_GAMEPAD_BUTTON_SOUTH},
       .rawValue = 0.0,
       .normalizedValue = 0.0F},
      500);
  require(output.size() == 2 &&
              output.back().type ==
                  input::RealtimePhysicalInputTransitionType::Release &&
              output.back().steadyTimestampMicros == 500,
          "a key held through pause releases normally after resume");
}

void testRealtimePhysicalInputDisconnectReleasesHeldLane() {
  InputProfile profile;
  profile.bindings.push_back(
      {.id = "native-midi-lane",
       .scope = {.player = 1, .keyMode = 7},
       .action = {.kind = input::LogicalActionKind::Lane, .lane = 2},
       .control = {.deviceId = "midi:one",
                   .deviceClass = input::DeviceClass::Midi,
                   .kind = input::ControlKind::MidiNote,
                   .index = 60}});
  std::vector<input::RealtimePhysicalInputTransition> output;
  input::RealtimePhysicalInputRouter router(
      profile, makeGameplayInputScopes(7),
      [&](const auto &transition) {
        output.push_back(transition);
        return true;
      });
  router.setGameplayEnabled(true, 100);
  router.consume(
      {.control = {.deviceId = "midi:one",
                   .deviceClass = input::DeviceClass::Midi,
                   .kind = input::ControlKind::MidiNote,
                   .index = 60},
       .rawValue = 127.0,
       .normalizedValue = 1.0F},
      200);
  router.disconnectDevice("midi:one", 250);

  require(output.size() == 2 &&
              output[0].type ==
                  input::RealtimePhysicalInputTransitionType::Press &&
              output[1].type ==
                  input::RealtimePhysicalInputTransitionType::Release &&
              output[1].lane == 2 &&
              output[1].steadyTimestampMicros == 250,
          "native disconnect releases held realtime lanes immediately");
}

void testPlaybackClearPolicyCapsEverySuccessfulClearPath() {
  const audio::PlaybackRate assistedRate{75};
  require(clear_policy::assistClearRequired(assistedRate),
          "non-neutral playback requires the assisted clear mark");
  require(!clear_policy::assistClearRequired(audio::PlaybackRate{100}),
          "neutral playback preserves the selected gauge clear mark");
  require(clear_policy::capRankForPlayback(kClearTypeHardClearRank,
                                           audio::PlaybackRate{100}) ==
              kClearTypeHardClearRank,
          "neutral playback leaves hard clears unchanged");
  require(
      clear_policy::capRankForPlayback(kClearTypeHardClearRank, assistedRate) ==
          kClearTypeLightAssistedEasyClearRank,
      "altered-playback hard clears cap at Light Assist Easy");
  require(
      clear_policy::capRankForPlayback(kClearTypeFullComboRank, assistedRate) ==
          kClearTypeLightAssistedEasyClearRank,
      "altered-playback full combos cannot bypass the light-assist cap");
  require(clear_policy::capRankForPlayback(
              kClearTypeFailedRank, assistedRate) == kClearTypeFailedRank,
          "the assisted clear cap never promotes a failed attempt");
  require(clear_policy::fullComboRankForPlayback(kClearTypeHardClearRank, true,
                                                 assistedRate) ==
              kClearTypeLightAssistedEasyClearRank,
          "altered-playback full-combo derivation stays light-assisted");
  require(clear_policy::fullComboRankForPlayback(kClearTypeHardClearRank, true,
                                                 audio::PlaybackRate{100}) ==
              kClearTypeFullComboRank,
          "neutral full-combo derivation remains unchanged");
  require(clear_policy::fullComboRankForPlayback(
              kClearTypeFailedRank, true, assistedRate) == kClearTypeFailedRank,
          "full-combo derivation never promotes a failed attempt");
}

} // namespace

int main() {
  testLegacyChatteringFollowsActiveScratchDirection();
  testLegacyChatteringSkipsBothEdgesAndResets();
  testLegacyPipelinePreservesSourceEventAge();
  testLegacyScratchAndReplayKeepTheTriggerTimestamp();
  testLaneTransitionsPreserveDpLaneNumbers();
  testGameplayScopesEnableBothPlayersOnlyForDp();
  testDenseDoublePlayActivatesSecondPlayerBindings();
  testDenseDoublePlayCommandKeysUsePhysicalPlayerHalves();
  testScratchReversalAndLateReleaseOrdering();
  testScratchReversalFallsBackToOlderHeldDirection();
  testSecondPlayerScratchUsesLaneFifteen();
  testResolverOrderedScratchReversalUsesBackspinRelease();
  testCommandsNeverReachRhythmControl();
  testAppliedObserverSeesOneCanonicalReplayStream();
  testResetReleasesOnlyHeldLogicalLanes();
  testDefaultProfileRoutesThroughResolverAndAdapter();
  testSparseModeKeyboardInputKeepsOriginalChannels();
  testDirectKeyboardPolicyDoesNotReplayQueuedRegistryTap();
  testDirectKeyboardPolicyRejectsViewConsumedRegistryKeys();
  testDirectKeyboardPolicyStillAcceptsRegistryControllers();
  testDirectionalScratchDisconnectFallsBackThenResets();
  testSameDeviceScratchDisconnectClearsBothDirectionsAtomically();
  testDirectionalScratchResetClearsBothDirectionsAtomically();
  testScratchDisconnectPreservesIndependentDirectionReferences();
  testDefaultDpProfileActivatesSecondPlayerScope();
  testLegacyKeyboardCallbacksPreservePhysicalScancodes();
  testLaneAndDirectionalScratchShareOneEffectiveLaneHold();
  testSameLaneAcrossScopesUsesReferenceSemantics();
  testTouchAndHardwareShareOneLaneOwnershipBoundary();
  testTouchScratchAndDigitalScratchShareOneOwnershipBoundary();
  testScratchReversalKeepsAnOverlappingDigitalHoldCoherent();
  testSavedCommandBindingsRespectRebindingAndRemoval();
  testDefaultPauseRunsInTheOrderedLogicalPipeline();
  testCoverShortcutsRespectCustomBindings();
  testIndependentScratchlessGameplayBindings();
  testScratchlessStartSelectScratchCommands();
  testScratchlessScratchFallbackRespectsCustomBindings();
  testCommandScratchPreservesDenseKeysAndHeldDirection();
  testAndroidExternalInputLifecycleWithoutRenderPump();
  testAndroidExternalDevicesCancelWithoutDeviceSnapshot();
  testAndroidPausedCommandsRemainUsableWithoutResurrectingLanes();
  testRealtimePhysicalInputPreservesNativeTimestamp();
  testNonStockKeyModesCaptureBmsChannelReplayControls();
  testArbitraryLaneInputDoesNotDependOnBrdControls();
  testPhysicalTouchLaneDoesNotDependOnBrdControls();
  testRealtimeScratchReversalCarriesCanonicalDirections();
  testRealtimeStartProducesCommandAndReplayEdge();
  testRealtimePhysicalInputCancellationRetiresHeldLane();
  testPauseRetiresModifiersAndSynchronizesScratch();
  testRealtimePhysicalInputPauseDefersReleasedLaneUntilResume();
  testArbitraryPhysicalLaneReleaseWhilePausedReconcilesOnResume();
  testExtremeImportedLaneUsesSparsePauseState();
  testRealtimePhysicalInputHeldThroughPauseStaysPressed();
  testRealtimePhysicalInputDisconnectReleasesHeldLane();
  testPlaybackClearPolicyCapsEverySuccessfulClearPath();
  return 0;
}
