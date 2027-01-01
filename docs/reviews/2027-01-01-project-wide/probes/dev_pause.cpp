#include "input/RealtimePhysicalInputRouter.h"
#include "scene/play/StartSelectControl.h"
#include <SDL3/SDL_scancode.h>
#include <iostream>
using namespace input;
using Action = gameplay::StartSelectControlActionKind;
using Edge = RealtimePhysicalInputTransitionType;
using Control = replay::LogicalControlKind;

struct Trial {
  gameplay::StartSelectControl controls{{.keyMode = 7}};
  int speed = 0, exit = 0, cover = 0;
  RealtimePhysicalInputRouter router{makeDefaultInputProfile(), makeGameplayInputScopes(7),
    [this](const RealtimePhysicalInputTransition &edge) {
      if (edge.type == Edge::Command || !edge.hasReplayControl) return true;
      const auto kind = edge.replayControl.kind;
      if (!edge.replayOnly || kind == Control::Start || kind == Control::Select) {
        record(controls.apply(edge.replayControl, edge.type == Edge::Press, edge.steadyTimestampMicros));
      }
      return true;
    }};
  Trial() { router.setGameplayEnabled(true, 1); }
  void record(const std::vector<gameplay::StartSelectControlAction> &actions) {
    for (auto &action : actions) {
      if (action.kind == Action::AdjustHispeed) speed += action.delta;
      if (action.kind == Action::Exit) ++exit;
      if (action.kind == Action::AdjustLaneCover) cover += action.delta;
    }
  }
  void key(int code, bool down, std::uint64_t time) {
    router.consume({{"keyboard", DeviceClass::Keyboard, ControlKind::Key, code},
                    down ? 1. : 0., down ? 1.F : 0.F, time}, time);
  }
};

int main() {
  for (bool pause : {false, true}) {
    Trial speed;
    speed.key(SDL_SCANCODE_Q, true, 100000);
    if (pause) speed.router.setGameplayEnabled(false, 150000);
    speed.key(SDL_SCANCODE_Q, false, 200000);
    if (pause) speed.router.setGameplayEnabled(true, 250000);
    speed.key(SDL_SCANCODE_S, true, 300000);
    Trial chord;
    chord.key(SDL_SCANCODE_Q, true, 100000);
    chord.key(SDL_SCANCODE_W, true, 110000);
    if (pause) chord.router.setGameplayEnabled(false, 150000);
    chord.key(SDL_SCANCODE_Q, false, 200000);
    chord.key(SDL_SCANCODE_W, false, 210000);
    chord.record(chord.controls.tick(1200000));
    Trial scratch;
    scratch.key(SDL_SCANCODE_RSHIFT, true, 100000);
    if (pause) scratch.router.setGameplayEnabled(false, 150000);
    scratch.key(SDL_SCANCODE_RSHIFT, false, 200000);
    scratch.key(SDL_SCANCODE_LSHIFT, true, 210000);
    if (pause) scratch.router.setGameplayEnabled(true, 250000);
    scratch.key(SDL_SCANCODE_LSHIFT, false, 300000);
    scratch.key(SDL_SCANCODE_Q, true, 410000);
    scratch.record(scratch.controls.tick(500000));
    scratch.record(scratch.controls.tick(750000));
    std::cout << "pause=" << pause << " speed delta=" << speed.speed
              << " exit=" << chord.exit << " cover delta=" << scratch.cover << '\n';
  }
}
