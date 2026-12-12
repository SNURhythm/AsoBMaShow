#include "platform/ApplicationEventQueue.h"
#include "platform/IOSApplicationLifecycle.h"
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <utility>

SNAPSHOT_TYPES
RUNTIME_DEFINITIONS

void require(bool value, const char *message) {
  if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
bool touchEnabled = true;
void RunIOSMainThread(std::function<void()> operation) { operation(); }
void SetIOSGameplayTouchInputEnabled(bool enabled) { touchEnabled = enabled; }
void ShowIOSReplayExportProgress(std::function<void()>) {}
void HideIOSReplayExportProgress() {}
SDL_WindowID SDLCALL SDL_GetWindowID(SDL_Window *) { return 1; }
bool SDLCALL SDL_GetWindowSize(SDL_Window *, int *w, int *h) { *w = 800; *h = 600; return true; }
bool SDLCALL SDL_GetWindowSizeInPixels(SDL_Window *window, int *w, int *h) { return SDL_GetWindowSize(window, w, h); }
SDL_DisplayID SDLCALL SDL_GetDisplayForWindow(SDL_Window *) { return 1; }
const SDL_DisplayMode *SDLCALL SDL_GetCurrentDisplayMode(SDL_DisplayID) { return nullptr; }
IOSNormalizedSafeAreaInsets nativeSafeArea;
int safeAreaQueries = 0;
bool mainThread = true;
namespace platform {
bool isMainThread() { return mainThread; }
IOSNormalizedSafeAreaInsets onMain(IOSNormalizedSafeAreaInsets (*)()) {
  std::cerr << "gameplay safe-area read dispatched to UIKit\n";
  std::exit(1);
}
}
IOSNormalizedSafeAreaInsets ReadUIKitSafeAreaInsets() {
  ++safeAreaQueries;
  return nativeSafeArea;
}
bool ReadIOSPublishedSafeArea(IOSNormalizedSafeAreaInsets &insets);
SAFE_AREA_GETTER

std::deque<SDL_Event> nativeEvents;
std::function<void()> beforeNativePoll;
bool SDLCALL SDL_PollEvent(SDL_Event *event) {
  if (auto operation = std::exchange(beforeNativePoll, {})) operation();
  if (nativeEvents.empty()) return false;
  *event = nativeEvents.front();
  nativeEvents.pop_front();
  return true;
}

bool PollIOSApplicationEvent(SDL_Event *, platform::ApplicationEventQueue::FrameBatch * = nullptr);
RUNTIME_METHODS

void pump() {
  const auto state = currentRuntime();
  SDL_Window *window = nullptr;
  PRODUCER_PUMP
}
void send(Uint32 type) {
  SDL_Event event{};
  event.type = type;
  currentRuntime()->lifecycle.observe(event);
  nativeEvents.push_back(event);
}

void testKeyboardRefillDuringFrame() {
  for (const auto key : {SDL_SCANCODE_S, SDL_SCANCODE_D}) {
    send(SDL_EVENT_KEY_DOWN);
    nativeEvents.back().key.scancode = key;
  }
  pump();
  SDL_Event event{};
  platform::ApplicationEventQueue::FrameBatch frame;
  for (const auto key : {SDL_SCANCODE_S, SDL_SCANCODE_D}) {
    require(PollIOSApplicationEvent(&event, &frame) && event.type == SDL_EVENT_KEY_DOWN &&
            event.key.scancode == key, "lost key in initial chord");
    // Main can publish more events each time the render owner handles one.
    send(SDL_EVENT_KEY_UP);
    nativeEvents.back().key.scancode = key;
    pump();
  }
  require(!PollIOSApplicationEvent(&event, &frame), "new arrivals extended the current frame");
  platform::ApplicationEventQueue::FrameBatch next;
  for (const auto key : {SDL_SCANCODE_S, SDL_SCANCODE_D}) {
    require(PollIOSApplicationEvent(&event, &next) && event.type == SDL_EVENT_KEY_UP &&
            event.key.scancode == key, "next frame lost or reordered key releases");
  }
  require(!PollIOSApplicationEvent(&event, &next) && !currentRuntime()->events.takeOverflow(),
          "refill duplicated events or triggered overflow");
}

int main() {
  IOSNormalizedSafeAreaInsets insets;
  require(!ReadIOSPublishedSafeArea(insets), "safe area reported before bootstrap");
  const auto state = std::make_shared<Runtime>();
  nativeSafeArea.top = 0.125f;
  updateViewport(*state, nullptr);
  publishRuntime(state);
  pump();
  testKeyboardRefillDuringFrame();
  mainThread = false;
  require(GetIOSSafeAreaInsetsNormalized().top == 0.125f && safeAreaQueries == 1,
          "quiet pump must retain the safe area sampled at bootstrap");
  mainThread = true;
  nativeSafeArea.top = 0.0f;
  nativeSafeArea.left = 0.25f;
  send(SDL_EVENT_WINDOW_SAFE_AREA_CHANGED);
  pump();
  SDL_Event event{};
  mainThread = false;
  insets = GetIOSSafeAreaInsetsNormalized();
  require(PollIOSApplicationEvent(&event) && event.type == SDL_EVENT_WINDOW_SAFE_AREA_CHANGED &&
          insets.top == 0.0f && insets.left == 0.25f &&
          safeAreaQueries == 2, "safe area change at the same window size must reach the owner");
  mainThread = true;
  int discarded = 0;
  state->discardEvent = [&](const SDL_Event &event) {
    if (event.type == SDL_EVENT_KEY_DOWN) ++discarded;
  };
  send(SDL_EVENT_KEY_DOWN);
  send(SDL_EVENT_GAMEPAD_REMOVED);
  pump();
  std::stop_source stop;
  BeginIOSReplayExport(stop);
  require(discarded == 1, "iOS export start replayed buffered input");
  require(!touchEnabled, "iOS export start retained realtime touch ingress");
  send(SDL_EVENT_KEY_DOWN);
  send(SDL_EVENT_LOW_MEMORY);
  pump();
  require(discarded == 2, "iOS export admitted input while owner was occupied");
  send(SDL_EVENT_KEY_DOWN);
  beforeNativePoll = [&] {
    EndIOSReplayExport();
    ResumeIOSGameplayTouchInput(state->lifecycle.presentation().generation);
    require(!touchEnabled, "iOS touch ingress reopened before the export tail drained");
  };
  pump();
  require(discarded == 3, "iOS export completion admitted its native input tail");
  bool device = false, lowMemory = false;
  while (PollIOSApplicationEvent(&event)) {
    require(event.type != SDL_EVENT_KEY_DOWN, "iOS export replayed user input");
    device |= event.type == SDL_EVENT_GAMEPAD_REMOVED;
    lowMemory |= event.type == SDL_EVENT_LOW_MEMORY;
  }
  require(device && lowMemory, "iOS export lost retained system/device state");
  const auto oldGeneration = state->lifecycle.presentation().generation;
  send(SDL_EVENT_WILL_ENTER_BACKGROUND);
  send(SDL_EVENT_DID_ENTER_FOREGROUND);
  pump();
  require(state->completedPumpLifecycleGeneration.load() != oldGeneration,
          "iOS producer did not publish the new lifecycle generation");
  ResumeIOSGameplayTouchInput(oldGeneration);
  require(!touchEnabled, "stale iOS owner acknowledgement reopened ingress");
  ResumeIOSGameplayTouchInput(state->lifecycle.presentation().generation);
  require(touchEnabled, "iOS input did not resume after tail drain and lifecycle acknowledgement");
  send(SDL_EVENT_KEY_DOWN);
  pump();
  bool fresh = false;
  while (PollIOSApplicationEvent(&event)) fresh |= event.type == SDL_EVENT_KEY_DOWN;
  require(fresh && discarded == 3, "iOS input admission remained suppressed after export");

  send(SDL_EVENT_KEY_DOWN);
  pump();
  SetIOSApplicationInputSuppressed(true);
  send(SDL_EVENT_KEY_DOWN);
  send(SDL_EVENT_DID_ENTER_BACKGROUND);
  pump();
  send(SDL_EVENT_KEY_DOWN);
  send(SDL_EVENT_QUIT);
  beforeNativePoll = [] { SetIOSApplicationInputSuppressed(false); };
  pump();
  bool background = false, quit = false;
  while (PollIOSApplicationEvent(&event)) {
    require(event.type != SDL_EVENT_KEY_DOWN, "startup recovery replayed buffered or tail input");
    background |= event.type == SDL_EVENT_DID_ENTER_BACKGROUND;
    quit |= event.type == SDL_EVENT_QUIT;
  }
  require(discarded == 6 && background && quit && !state->inputSuppressed,
          "startup input suppression preserves lifecycle/quit and reopens after its native batch");
}
