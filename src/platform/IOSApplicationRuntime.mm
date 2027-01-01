#include "IOSApplicationRuntime.h"
#if TARGET_OS_IPHONE
#include "ApplicationEventQueue.h"
#include "ApplicationThreadHost.h"
#include "../RAII.h"
#include "../audio/IOSGameplayAudioRecovery.h"
#include "../iOSNatives.hpp"
#include "../input/IOSTouchInput.h"
#include "../input/InputLifecycle.h"
#include "../video/MetalDisplayLink.h"

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <deque>

namespace {
struct Runtime {
  platform::ApplicationEventQueue events;
  std::function<void(const SDL_Event &)> discardEvent; // UIKit main only.
  bool inputSuppressed = false, finishInputSuppression = false; // UIKit main only.
  platform::IOSApplicationLifecycle lifecycle;
  std::atomic_bool ingressPaused{false};
  std::atomic_uint64_t completedPumpLifecycleGeneration{0};
  std::chrono::steady_clock::time_point nextViewportPoll; // Main thread only.
  std::mutex viewportMutex;
  IOSWindowSnapshot viewport;
  IOSNormalizedSafeAreaInsets safeArea;
  unsigned geometryTransitions = 0; // UIKit main only; transitions may overlap.
  std::mutex wakeMutex;
  std::condition_variable wake;
  // Work is posted and consumed only by the application owner.
  std::deque<std::function<void()>> work;
};
std::mutex runtimeMutex;
std::shared_ptr<Runtime> runtime;
std::shared_ptr<Runtime> currentRuntime() {
  const std::lock_guard lock(runtimeMutex);
  return runtime;
}
void publishRuntime(std::shared_ptr<Runtime> state) {
  const std::lock_guard lock(runtimeMutex);
  runtime = std::move(state);
}
// Poll callers retain the returned payload until their next poll, just as SDL
// does on its pumping thread. No native pointer escapes the producer's pump.
thread_local platform::OwnedApplicationEvent currentEvent;

bool SDLCALL lifecycleWatch(void *opaque, SDL_Event *event) {
  auto &state = *static_cast<Runtime *>(opaque);
  state.lifecycle.observe(*event);
  return true;
}

void updateViewport(Runtime &state, SDL_Window *window, bool refreshSafeArea = true) {
  IOSWindowSnapshot next;
  next.window = window;
  next.id = SDL_GetWindowID(window);
  SDL_GetWindowSize(window, &next.width, &next.height);
  SDL_GetWindowSizeInPixels(window, &next.pixelWidth, &next.pixelHeight);
  if (const auto mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window))) {
    next.refreshRate = mode->refresh_rate;
  }
  // Window events include safe-area changes with unchanged dimensions.
  // Sample UIKit outside the lock and before publishing the event.
  const auto insets = refreshSafeArea ? GetIOSSafeAreaInsetsNormalized()
                                      : IOSNormalizedSafeAreaInsets{};
  // Event-driven refresh is immediate. The periodic read only repairs missed
  // native notifications, including changes with no SDL window event.
  state.nextViewportPoll = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
  const std::lock_guard lock(state.viewportMutex);
  if (refreshSafeArea) state.safeArea = insets;
  next.generation = state.viewport.generation + 1;
  next.geometryGeneration = state.viewport.geometryGeneration;
  next.geometryChanging = state.viewport.geometryChanging;
  state.viewport = next;
}
}

bool IsIOSMainThread() { return [NSThread isMainThread]; }

void RunIOSMainThread(std::function<void()> operation) {
  if ([NSThread isMainThread]) {
    operation();
    return;
  }
  // Never propagate a C++ exception through dispatch's Objective-C frame.
  __block std::exception_ptr failure;
  dispatch_sync(dispatch_get_main_queue(), ^{
    @autoreleasepool {
      try { operation(); } catch (...) { failure = std::current_exception(); }
    }
  });
  if (failure) std::rethrow_exception(failure);
}

int RunIOSApplication(SDL_Window *window, std::function<int()> application) {
  NSCAssert([NSThread isMainThread], @"Application bootstrap must own UIKit");
  InitializeIOSNativeMusicControls();
  audio::observeIOSGameplayAudioInterruptions();
  auto state = std::make_shared<Runtime>();
  updateViewport(*state, window);
  auto *center = [NSNotificationCenter defaultCenter];
  auto *nativeWindow = (__bridge UIWindow *)SDL_GetPointerProperty(
      SDL_GetWindowProperties(window), SDL_PROP_WINDOW_UIKIT_WINDOW_POINTER, nullptr);
  const auto geometryChanged = [state](bool starting) {
    if (starting) ++state->geometryTransitions;
    else if (state->geometryTransitions) --state->geometryTransitions;
    const std::lock_guard lock(state->viewportMutex);
    ++state->viewport.geometryGeneration;
    state->viewport.geometryChanging = state->geometryTransitions != 0;
  };
  id willTransition = [center addObserverForName:@"SDLUIKitWindowWillTransition"
      object:nativeWindow queue:nil usingBlock:^(NSNotification *) { geometryChanged(true); }];
  id didTransition = [center addObserverForName:@"SDLUIKitWindowDidTransition"
      object:nativeWindow queue:nil usingBlock:^(NSNotification *) { geometryChanged(false); }];
  auto removeGeometryObservers = makeScopeExit([&] {
    [center removeObserver:willTransition];
    [center removeObserver:didTransition];
  });
  if (!SDL_AddEventWatch(lifecycleWatch, state.get())) return EXIT_FAILURE;
  publishRuntime(state);
  auto cleanup = makeScopeExit([&] {
    SDL_RemoveEventWatch(lifecycleWatch, state.get());
    SetIOSGameplayTouchInputEnabled(false);
    publishRuntime(nullptr);
  });
  return platform::runApplicationThread([application = std::move(application)] {
    @autoreleasepool {
      pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
      pthread_setname_np("AsoBMaShow application/render");
      return application();
    }
  }, [&] {
    @autoreleasepool {
      // Capture before polling: a lifecycle watch can advance during the pump,
      // before its queued events and viewport have reached the owner.
      const auto pumpGeneration = state->lifecycle.presentation().generation;
      state->events.beginProducerBatch();
      SDL_Event event{};
      while (SDL_PollEvent(&event)) {
        if (input::isBackgroundLifecycleEvent(event) || event.type == SDL_EVENT_TERMINATING ||
            event.type == SDL_EVENT_QUIT) {
          state->ingressPaused.store(true, std::memory_order_release);
          SetIOSGameplayTouchInputEnabled(false);
        }
        // Publish geometry and safe area once before forwarding each event,
        // including window events that also resume foreground input.
        if (input::isForegroundLifecycleEvent(event) ||
            (event.type >= SDL_EVENT_WINDOW_FIRST && event.type <= SDL_EVENT_WINDOW_LAST) ||
            (event.type >= SDL_EVENT_DISPLAY_FIRST && event.type <= SDL_EVENT_DISPLAY_LAST))
          updateViewport(*state, window);
        if (!state->events.push(event, state->inputSuppressed, state->discardEvent)) {
          state->ingressPaused.store(true, std::memory_order_release);
          SetIOSGameplayTouchInputEnabled(false);
        }
        state->wake.notify_one();
      }
      if (std::chrono::steady_clock::now() >= state->nextViewportPoll)
        updateViewport(*state, window, false);
      state->events.endProducerBatch();
      if (state->finishInputSuppression) {
        state->inputSuppressed = false;
        state->finishInputSuppression = false;
      }
      state->completedPumpLifecycleGeneration.store(pumpGeneration, std::memory_order_release);
      WaitIOSMainRunLoopForMicros(1000);
    }
  }, [](std::exception_ptr failure) {
    try { std::rethrow_exception(failure); }
    catch (const std::exception &error) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "iOS application worker failed: %s", error.what());
    } catch (...) {
      SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "iOS application worker failed");
    }
  });
}

void SetIOSApplicationEventDiscardHandler(std::function<void(const SDL_Event &)> handler) {
  RunIOSMainThread([handler = std::move(handler)]() mutable {
    if (const auto state = currentRuntime()) state->discardEvent = std::move(handler);
  });
}

void SetIOSApplicationInputSuppressed(bool suppressed) {
  RunIOSMainThread([suppressed] {
    if (const auto state = currentRuntime()) {
      state->events.discardUserInput(state->discardEvent);
      if (suppressed) state->inputSuppressed = true;
      state->finishInputSuppression = !suppressed;
    }
  });
}

bool PollIOSApplicationEvent(SDL_Event *event, platform::ApplicationEventQueue::FrameBatch *batch) {
  auto state = currentRuntime();
  if (!state) return SDL_PollEvent(event);
  if (!state->events.poll(currentEvent, batch)) return false;
  if (event) *event = currentEvent.event();
  return true;
}

bool WaitIOSApplicationEvent(SDL_Event *event, int timeoutMs) {
  auto state = currentRuntime();
  if (!state) return SDL_WaitEventTimeout(event, timeoutMs);
  if (PollIOSApplicationEvent(event)) return true;
  std::unique_lock lock(state->wakeMutex);
  // Main never locks wakeMutex. A missed notification can delay at most one
  // short slice, while retaining background audio and shutdown responsiveness.
  state->wake.wait_for(lock, std::chrono::milliseconds(std::min(timeoutMs, 16)));
  return PollIOSApplicationEvent(event);
}

bool IOSApplicationActive() {
  return GetIOSPresentationState().active;
}

platform::IOSPresentationState GetIOSPresentationState() {
  const auto state = currentRuntime();
  return state ? state->lifecycle.presentation() : platform::IOSPresentationState{};
}

std::optional<IOSWindowSnapshot> GetIOSWindowSnapshot(SDL_Window *window) {
  const auto state = currentRuntime();
  if (!state) return std::nullopt;
  const std::lock_guard lock(state->viewportMutex);
  if (window != state->viewport.window) return std::nullopt;
  return state->viewport;
}

bool ReadIOSPublishedSafeArea(IOSNormalizedSafeAreaInsets &insets) {
  const auto state = currentRuntime();
  if (!state) return false;
  const std::lock_guard lock(state->viewportMutex);
  insets = state->safeArea;
  return true;
}

std::uint64_t GetIOSCompletedPumpLifecycleGeneration() {
  const auto state = currentRuntime();
  return state ? state->completedPumpLifecycleGeneration.load(std::memory_order_acquire) : 0;
}

void ResumeIOSGameplayTouchInput(std::uint64_t expectedGeneration) {
  const auto state = currentRuntime();
  if (!state || !state->ingressPaused.load(std::memory_order_acquire)) return;
  RunIOSMainThread([expectedGeneration] {
    const auto state = currentRuntime();
    if (!state) return;
    const auto presentation = state->lifecycle.presentation();
    if (presentation.active && presentation.generation == expectedGeneration &&
        !state->lifecycle.exporting() && !state->inputSuppressed) {
      SetIOSGameplayTouchInputEnabled(true);
      state->ingressPaused.store(false, std::memory_order_release);
    }
  });
}
bool TakeIOSApplicationOverflow() {
  const auto state = currentRuntime();
  return state && state->events.takeOverflow();
}

void PostIOSApplicationWork(std::function<void()> work) {
  const auto state = currentRuntime();
  if (!state || IsIOSMainThread()) throw std::logic_error("Missing iOS application owner");
  state->work.push_back(std::move(work));
}

bool PollIOSApplicationWork() {
  const auto state = currentRuntime();
  if (!state) return false;
  if (state->work.empty()) return false;
  // One job per safe scene-loop boundary. Destruction invalidates pending jobs.
  auto work = std::move(state->work.front());
  state->work.pop_front();
  // Export and other owner work can run nested run loops. Do not let them
  // receive scene-loop drawables or compete with export's renderer ownership.
  video::MetalDisplayLink::pauseCurrent();
  work();
  return true;
}

void BeginIOSReplayExport(std::stop_source stop) {
  RunIOSMainThread([stop] {
    const auto state = currentRuntime();
    if (!state) return;
    state->lifecycle.beginExport(stop);
    state->inputSuppressed = true;
    state->finishInputSuppression = false;
    state->events.discardUserInput(state->discardEvent);
    state->ingressPaused.store(true, std::memory_order_release);
    SetIOSGameplayTouchInputEnabled(false);
    ShowIOSReplayExportProgress([stop]() mutable { stop.request_stop(); });
  });
}

void UpdateIOSReplayExport(double fraction, const std::string &message) {
  RunIOSMainThread([&] { SetIOSReplayExportProgress(fraction, message); });
}

void EndIOSReplayExport() {
  RunIOSMainThread([] {
    HideIOSReplayExportProgress();
    const auto state = currentRuntime();
    if (state) {
      state->lifecycle.endExport();
      // Resume admission only after the SDL batch containing this request has
      // drained; remaining events still belong to the export interval.
      state->finishInputSuppression = true;
    }
  });
  // Reopen input only after the scene loop has consumed pending lifecycle state.
}
#endif
