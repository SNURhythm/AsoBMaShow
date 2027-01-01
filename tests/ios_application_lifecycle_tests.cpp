#include "platform/IOSApplicationLifecycle.h"
#include <cstdlib>
#include <iostream>
#include <vector>

namespace {
void require(bool value, const char *message) {
  if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
void send(platform::IOSApplicationLifecycle &state, Uint32 type) {
  SDL_Event event{};
  event.type = type;
  state.observe(event);
}
void testPermissionAndBackgroundCancellation() {
  platform::IOSApplicationLifecycle state;
  std::stop_source exportStop;
  state.beginExport(exportStop);
  const auto before = state.presentation();
  send(state, SDL_EVENT_WINDOW_MINIMIZED);
  send(state, SDL_EVENT_WINDOW_FOCUS_LOST);
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  require(!state.presentation().active && !exportStop.stop_requested(),
          "permission alert must stop presentation without cancelling export");
  send(state, SDL_EVENT_WILL_ENTER_FOREGROUND);
  send(state, SDL_EVENT_WINDOW_FOCUS_GAINED);
  require(!state.presentation().active, "foreground transition is not yet active");
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(state.presentation().active && !exportStop.stop_requested(),
          "granting permission must let the original export continue");
  require(state.presentation().generation != before.generation,
          "short inactive pulse must invalidate a prepared frame");
  send(state, SDL_EVENT_DID_ENTER_BACKGROUND);
  require(exportStop.stop_requested(), "actual background must cancel occupied owner");
  state.endExport();
  std::stop_source pending;
  state.beginExport(pending);
  require(pending.stop_requested(), "work starting after background must be cancelled");
  state.endExport();
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  std::stop_source next;
  state.beginExport(next);
  require(!next.stop_requested(), "background cancellation must not poison next export");
  send(state, SDL_EVENT_TERMINATING);
  require(next.stop_requested(), "termination must cancel occupied owner");
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(!state.presentation().active, "termination must not reopen presentation");
}
void testSceneResumeFollowsActivationEvenWhenNativeEventsArriveTogether() {
  for (const bool grouped : {false, true}) {
    platform::IOSApplicationLifecycle lifecycle;
    input::ApplicationSuspension owner;
    const auto sequence = {SDL_EVENT_WILL_ENTER_BACKGROUND, SDL_EVENT_DID_ENTER_BACKGROUND,
                           SDL_EVENT_WILL_ENTER_FOREGROUND, SDL_EVENT_WINDOW_FOCUS_GAINED,
                           SDL_EVENT_DID_ENTER_FOREGROUND, SDL_EVENT_WINDOW_SHOWN};
    if (grouped) for (auto type : sequence) send(lifecycle, type);
    bool background = false;
    int stops = 0, resumes = 0;
    for (auto type : sequence) {
      if (!grouped) send(lifecycle, type);
      SDL_Event event{};
      event.type = type;
      owner.observe(event);
      if (input::isBackgroundLifecycleEvent(event) && !background) {
        background = true;
        ++stops;
      }
      if (background && owner.acceptsForeground(event) && lifecycle.presentation().active) {
        require(type == SDL_EVENT_DID_ENTER_FOREGROUND, "resumed before the activation event");
        background = false;
        ++resumes;
      }
    }
    require(stops == 1 && resumes == 1 && !background, "scene should suspend and resume exactly once");
  }
}

void testExportStartingDuringPermissionInterruption() {
  platform::IOSApplicationLifecycle state;
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  std::stop_source stop;
  state.beginExport(stop);
  require(!stop.stop_requested(), "temporary inactivity must not cancel pending export");
  send(state, SDL_EVENT_QUIT);
  require(stop.stop_requested(), "quit must cancel pending export");
}
void testGameplayMetalEligibility() {
  platform::IOSApplicationLifecycle state;
  platform::IOSSceneMetalPolicy gameplay;
  require(!gameplay.allows(state.presentation()), "menus must use ordinary presentation");
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(!gameplay.allows(state.presentation()), "foreground return in menus must not attach");
  gameplay.setSceneActive(true, state.presentation());
  require(gameplay.allows(state.presentation()), "fresh gameplay may begin the display handoff");
  gameplay.displayStalled();
  require(gameplay.allows(state.presentation()), "one display stall permits automatic recovery");
  gameplay.setSceneActive(true, state.presentation());
  gameplay.displayStalled();
  gameplay.setSceneActive(true, state.presentation());
  require(!gameplay.allows(state.presentation()), "repeated display loss keeps this song on timers");
  gameplay.requestRecovery(state.presentation());
  require(gameplay.allows(state.presentation()), "explicit retry restores display-link eligibility");
  gameplay.displayStalled();
  require(gameplay.allows(state.presentation()), "retry gets its own automatic recovery");
  gameplay.displayStalled();
  gameplay.setSceneActive(false, state.presentation());
  gameplay.setSceneActive(true, state.presentation());
  require(gameplay.allows(state.presentation()), "display loss does not carry into the next song");
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  require(!gameplay.allows(state.presentation()), "inactive gameplay must release the link");
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(state.presentation().active && !gameplay.allows(state.presentation()),
          "interrupted gameplay resumes with ordinary presentation");
  gameplay.setSceneActive(true, state.presentation());
  require(!gameplay.allows(state.presentation()), "same gameplay must not rearm after interruption");
  gameplay.requestRecovery(state.presentation());
  require(gameplay.allows(state.presentation()), "explicit resume or retry may rearm active gameplay");
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  gameplay.requestRecovery(state.presentation());
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(!gameplay.allows(state.presentation()), "inactive recovery request must not arm a later return");
  gameplay.setSceneActive(false, state.presentation());
  gameplay.requestRecovery(state.presentation());
  require(!gameplay.allows(state.presentation()), "leaving gameplay must release the link");
  gameplay.setSceneActive(true, state.presentation());
  require(gameplay.allows(state.presentation()), "a new gameplay session may attach again");
  // A brief inactive pulse may begin and end between render-owner iterations.
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(!gameplay.allows(state.presentation()), "missed inactive pulse must still retire eligibility");
  gameplay.setSceneActive(false, state.presentation());
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  gameplay.setSceneActive(true, state.presentation());
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(!gameplay.allows(state.presentation()), "gameplay entered while inactive must stay ordinary");
}
void testInterruptedFrameRetiresBeforeFreshDraws() {
  platform::IOSApplicationLifecycle state;
  platform::IOSPreparedFrame frame;
  std::vector<int> queued, presented;
  const auto submit = [&](bool discard) {
    require(state.presentation().active, "frame disposition touched GPU while inactive");
    if (!discard) presented.insert(presented.end(), queued.begin(), queued.end());
    queued.clear();
  };
  frame.begin(state.presentation());
  queued.push_back(1);
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  require(!frame.finish(state.presentation(), submit) && frame.pending(),
          "interrupted draws must remain pending until safe to retire");
  require(!frame.retire(state.presentation(), submit) && queued.size() == 1,
          "inactive loop must not submit even a discarded frame");
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(frame.retire(state.presentation(), submit) && queued.empty(),
          "resume must retire all old draws before scene or resource changes");
  frame.begin(state.presentation());
  queued.push_back(2);
  require(frame.finish(state.presentation(), submit), "fresh frame should present");
  require(presented == std::vector<int>{2}, "stale draws leaked into foreground frame");
  frame.begin(state.presentation());
  queued.push_back(3);
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(!frame.finish(state.presentation(), submit) && !frame.pending() && queued.empty(),
          "inactive pulse during preparation must discard even after immediate reactivation");
  require(presented == std::vector<int>{2}, "short inactive pulse presented stale draws");
  send(state, SDL_EVENT_WILL_ENTER_BACKGROUND);
  frame.begin(state.presentation());
  queued.push_back(4);
  send(state, SDL_EVENT_DID_ENTER_FOREGROUND);
  require(!frame.finish(state.presentation(), submit) && queued.empty(),
          "preparation beginning inactive must never be presented");
}
}
int main() {
  testPermissionAndBackgroundCancellation();
  testSceneResumeFollowsActivationEvenWhenNativeEventsArriveTogether();
  testExportStartingDuringPermissionInterruption();
  testGameplayMetalEligibility();
  testInterruptedFrameRetiresBeforeFreshDraws();
  std::cout << "iOS application lifecycle tests passed\n";
}
