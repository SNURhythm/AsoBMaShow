#include "scene/play/VirtualControllerLayout.h"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>
using namespace gameplay;
using Phase = RealtimeTouchPhase;
using Edge = RealtimeGameplayInputType;
using Control = replay::LogicalControlKind;
using Mode = input::VirtualControllerScratchMode;

RealtimeTouchLayout deck(int width, Mode mode, bool drag) {
  input::VirtualControllerConfig config{.enabled = true, .scratchMode = mode, .centerY = 0.5F,
                                        .touchCompensation = 0.F};
  auto layout = makeVirtualControllerLayout(config, 7, {0, 0, float(width), 900});
  return {.revision = 1, .laneRegions = makeVirtualControllerTouchRegions(
      layout, {.renderWidth = width, .renderHeight = 900, .uiScaleX = 1, .uiScaleY = 1}),
      .keyMode = 7, .dragMode = drag};
}
RealtimeTouchPoint center(const RealtimeTouchLaneRegion &region) {
  return {(region.bottomLeft.x + region.topRight.x) / 2, (region.bottomLeft.y + region.topRight.y) / 2};
}
struct Trial {
  int ticks = 0;
  int time = 0;
  std::vector<RealtimeGameplayInput> events;
  RealtimeTouchInputRouter router;
  explicit Trial(const RealtimeTouchLayout &layout) : router(1, layout, {
    .context = this,
    .emit = [](void *p, auto &edge) {
      static_cast<Trial *>(p)->events.push_back(edge);
      return true;
    },
    .emitAnalogScratchTicks = [](void *p, auto, int ticks, auto) {
      static_cast<Trial *>(p)->ticks += ticks;
    }
  }) {}
  RealtimeTouchRoutingDisposition sample(int id, Phase phase, RealtimeTouchPoint point) {
    time += 10000;
    return router.consumeForPublication({id, phase, point.x, point.y, time});
  }
  void print() {
    for (auto &event : events)
      std::cout << ' ' << (event.type == Edge::Press ? '+' : '-') << event.lane << '@' << event.steadyTimestampMicros / 1000;
    std::cout << '\n';
  }
};
int main() {
  for (bool slide : {false, true}) {
    const auto layout = deck(1600, Mode::Flick, true);
    Trial f(layout);
    auto key = [&](int lane) { return center(*std::ranges::find(layout.laneRegions, lane, &RealtimeTouchLaneRegion::lane)); };
    f.sample(1, Phase::Down, key(0));
    f.sample(2, Phase::Down, key(1));
    if (slide) f.sample(3, Phase::Down, key(2));
    auto result = f.sample(3, slide ? Phase::Move : Phase::Down, key(0));
    const bool recover = realtimeTouchRoutingRequiresRecovery(result);
    if (recover) f.router.cancelAll(50000);
    std::cout << "collision slide=" << slide << " recover=" << recover;
    f.print();
  }
  for (bool drag : {false, true}) {
    auto layout = deck(1600, Mode::Flick, drag);
    auto circle = std::ranges::find(layout.laneRegions, true, &RealtimeTouchLaneRegion::scratch)->circle.value();
    for (int sign : {-1, 1}) {
      Trial f(layout);
      auto p = circle.center;
      f.sample(1, Phase::Down, p);
      for (int i = 0; i < 4; ++i) {
        p.y += sign * 0.10F * circle.radiusY;
        f.sample(1, Phase::Move, p);
      }
      f.sample(1, Phase::Up, p);
      std::cout << "flick drag=" << drag << " dy sign=" << sign;
      f.print();
    }
  }
  for (int width : {900, 1600}) {
    auto layout = deck(width, Mode::Spin, false);
    auto circle = std::ranges::find(layout.laneRegions, true, &RealtimeTouchLaneRegion::scratch)->circle.value();
    for (int degrees : {0, 90}) {
      Trial f(layout);
      auto at = [&](int angle) {
        float radians = angle * std::numbers::pi_v<float> / 180;
        return RealtimeTouchPoint{circle.center.x + .75F * circle.radiusX * std::cos(radians),
                                  circle.center.y + .75F * circle.radiusY * std::sin(radians)};
      };
      f.sample(1, Phase::Down, at(degrees));
      f.sample(1, Phase::Move, at(degrees + 4));
      std::cout << "spin width=" << width << " from=" << degrees
                << " measured=" << f.router.spinScratchRotationDegrees() << " ticks=" << f.ticks;
      f.print();
    }
  }
  for (bool other : {false, true}) {
    auto layout = deck(1600, Mode::Flick, true);
    Trial f(layout);
    auto button = [&](Control kind) {
      return center(*std::ranges::find_if(layout.laneRegions, [kind](auto &region) {
        return region.replayControl && region.replayControl->kind == kind;
      }));
    };
    auto start = button(Control::Start);
    f.sample(1, Phase::Down, start);
    f.sample(1, Phase::Move, {.02F, .02F});
    auto back = f.sample(1, Phase::Move, other ? button(Control::Select) : start);
    std::cout << "return other=" << other << " accepted=" << (back == RealtimeTouchRoutingDisposition::Accepted);
    f.print();
  }
}
