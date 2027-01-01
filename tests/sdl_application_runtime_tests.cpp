#include "platform/SDLMainThread.h"
#include "platform/ApplicationEventQueue.h"
#include "platform/SDLApplicationRuntime.h"
#include "platform/ApplicationThreadHost.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

std::atomic_int viewportReads{0};
std::atomic_bool interceptViewportRead{false}, viewportReadEntered{false}, releaseViewportRead{false};
std::atomic_bool interceptExportTail{false}, releaseExportTail{false};
bool runtimeTestPollEvent(SDL_Event *event) {
  const bool result = SDL_PollEvent(event);
  if (result && event->type == SDL_EVENT_KEY_DOWN && event->key.scancode == SDL_SCANCODE_F13 &&
      interceptExportTail.exchange(false)) {
    // Hold a native event while SDL services the owner's work-completion
    // request. It still belongs to the export's producer batch afterward.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!releaseExportTail.load() && std::chrono::steady_clock::now() < deadline) {
      SDL_PumpEvents();
      SDL_Delay(1);
    }
    if (!releaseExportTail.load()) std::abort();
  }
  return result;
}
constexpr int orderedViewportWidth = 853;
bool runtimeTestGetWindowSize(SDL_Window *window, int *width, int *height) {
  ++viewportReads;
  const bool result = SDL_GetWindowSize(window, width, height);
  if (result && *width == orderedViewportWidth && interceptViewportRead.exchange(false)) {
    viewportReadEntered = true;
    while (!releaseViewportRead.load()) SDL_Delay(1);
  }
  return result;
}
namespace {
void require(bool value, const char *message) {
  if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
bool failWithSdlError() { return SDL_SetError("main-thread diagnostic"); }
void testMainDispatch() {
  const auto main = std::this_thread::get_id();
  const int result = platform::runApplicationThread([&] {
    require(!platform::isMainThread(), "worker incorrectly claims SDL main ownership");
    require(platform::onMain([&] { return std::this_thread::get_id() == main; }),
            "platform operation did not run on SDL main");
    require(platform::onMain([] { return std::string("owned result"); }) == "owned result",
            "main return value lost");
    bool caught = false;
    try { platform::onMain([] { throw std::runtime_error("callback failure"); }); }
    catch (const std::runtime_error &error) { caught = std::string(error.what()) == "callback failure"; }
    require(caught, "main exception not propagated to worker");
    SDL_ClearError();
    require(!platform::sdlMain<failWithSdlError>() &&
            std::string(SDL_GetError()) == "main-thread diagnostic", "SDL error not copied to caller");
    return 17;
  }, [] { SDL_PumpEvents(); SDL_Delay(1); }, [](auto) { require(false, "unexpected worker exception"); });
  require(result == 17, "worker return value lost");
}
void testEventWaitHonorsDeadlineAndWakesOnQueuedInput(SDL_Window *window) {
  using namespace std::chrono_literals;
  require(platform::runSDLApplication(window, [] {
    platform::onMain([] {});
    SDL_Event event{};
    while (platform::pollApplicationEvent(&event)) {}
    const auto enqueue = [](int code) {
      platform::onMain([code] {
        SDL_Event input{};
        input.type = SDL_EVENT_USER;
        input.user.code = code;
        SDL_PushEvent(&input);
      });
      platform::onMain([] {});
    };
    enqueue(41);
    platform::ApplicationEventQueue::FrameBatch frame;
    require(platform::pollApplicationEvent(&event, &frame) && event.user.code == 41, "frame lost initial backlog");
    enqueue(42);
    require(!platform::pollApplicationEvent(&event, &frame), "new arrivals extended a frame");
    platform::ApplicationEventQueue::FrameBatch next;
    require(platform::pollApplicationEvent(&event, &next) && event.user.code == 42,
            "next batch missed or reordered deferred input");
    const auto idle = std::chrono::steady_clock::now();
    require(!platform::waitApplicationEvent(&event, 80), "idle wait returned an event");
    require(std::chrono::steady_clock::now() - idle >= 70ms, "idle wait was capped to a gameplay slice");
    std::thread producer([] {
      std::this_thread::sleep_for(20ms);
      SDL_Event foreground{};
      foreground.type = SDL_EVENT_DID_ENTER_FOREGROUND;
      SDL_PushEvent(&foreground);
    });
    const auto start = std::chrono::steady_clock::now();
    const bool ready = platform::waitApplicationEvent(&event, 2000);
    producer.join();
    require(ready && event.type == SDL_EVENT_DID_ENTER_FOREGROUND &&
            std::chrono::steady_clock::now() - start < 1s, "resume did not wake the background wait");
    return 0;
  }) == 0, "event wait worker failed");
}

void testFrameDeadlineInterruptsWithoutConsumingInput(SDL_Window *window) {
  using namespace std::chrono_literals;
  using Clock = std::chrono::steady_clock;
  require(platform::runSDLApplication(window, [] {
    std::atomic_bool pause = false;
    const auto requested = [&] { return pause.load(); };
    const auto push = [](Uint32 type) {
      SDL_Event event{};
      event.type = type;
      SDL_PushEvent(&event);
    };
    for (int cause = 0; cause < 3; ++cause) {
      const auto start = Clock::now();
      std::thread signal([&] {
        std::this_thread::sleep_for(20ms);
        if (cause == 0) {
          pause = true;
          push(SDL_EVENT_USER);
        } else if (cause == 1) {
          platform::setApplicationSurfaceAvailable(false);
        } else {
          push(SDL_EVENT_QUIT);
        }
      });
      const bool deadline = platform::waitForApplicationFrame(start + 1s, requested);
      signal.join();
      require(!deadline && Clock::now() - start < 800ms, "frame cap delayed pause or quit");
      if (cause == 2) break;
      pause = false;
      platform::setApplicationSurfaceAvailable(true);
      const auto resumed = Clock::now();
      std::thread ordinary([&] {
        std::this_thread::sleep_for(5ms);
        push(SDL_EVENT_USER);
        push(SDL_EVENT_KEY_DOWN);
      });
      const bool elapsed = platform::waitForApplicationFrame(resumed + 50ms, requested);
      ordinary.join();
      require(elapsed && Clock::now() - resumed >= 45ms, "ordinary events bypassed the cap");
      platform::onMain([] {});
      SDL_Event event{};
      bool key = false;
      while (platform::pollApplicationEvent(&event)) key |= event.type == SDL_EVENT_KEY_DOWN;
      require(key, "frame wait consumed queued input");
    }
    return 0;
  }) == 0, "frame wait worker failed");
}

void testRuntimeKeepsMainAliveAndOwnsPayloads(SDL_Window *window) {
  const auto main = std::this_thread::get_id();
  const auto result = platform::runSDLApplication(window, [&] {
    require(std::this_thread::get_id() != main, "runtime kept application on main");
    SDL_Event event{};
    while (platform::pollApplicationEvent(&event)) {}
    std::string source = "한글 across threads";
    platform::onMain([&] {
      SDL_SetWindowSize(window, 731, 419);
      SDL_Event text{}; text.type = SDL_EVENT_TEXT_INPUT; text.text.text = source.c_str();
      require(SDL_PushEvent(&text), "could not queue text");
    });
    bool found = false;
    for (int i = 0; i < 100 && !found; ++i) {
      if (platform::waitApplicationEvent(&event, 10) && event.type == SDL_EVENT_TEXT_INPUT) found = true;
    }
    require(found, "runtime did not hand off text");
    platform::onMain([&] { source.assign(4096, 'x'); });
    require(std::string(event.text.text) == "한글 across threads", "main pump invalidated owned payload");
    const auto viewport = platform::getWindowSnapshot(window);
    require(viewport && viewport->width == 731 && viewport->height == 419,
            "worker did not receive resized viewport");
    std::atomic_bool mainDuringStall{false};
    require(SDL_RunOnMainThread([](void *value) {
      static_cast<std::atomic_bool *>(value)->store(true);
    }, &mainDuringStall, false), "could not post stall callback");
    const auto reads = viewportReads.load();
    const auto start = std::chrono::steady_clock::now();
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
    const auto elapsed = std::chrono::steady_clock::now() - start;
    require(viewportReads.load() - reads <= 2 + elapsed / std::chrono::milliseconds(250),
            "idle pumps repeatedly read the viewport");
    require(mainDuringStall.load(), "render stall stopped main servicing");
    platform::onMain([] {
      SDL_Event background{}; background.type = SDL_EVENT_DID_ENTER_BACKGROUND;
      SDL_PushEvent(&background);
    });
    for (int i = 0; i < 100 && platform::applicationActive(); ++i) SDL_Delay(1);
    require(!platform::applicationActive(), "lifecycle state waited for owner consumption");
    platform::onMain([] {
      for (auto type : {SDL_EVENT_WINDOW_FOCUS_GAINED, SDL_EVENT_WINDOW_SHOWN,
                        SDL_EVENT_WILL_ENTER_FOREGROUND}) {
        SDL_Event event{}; event.type = type;
        SDL_PushEvent(&event);
        require(!platform::applicationActive() && !platform::applicationCanPresent(),
                "window event reopened a suspended application");
      }
    });
    platform::onMain([] {
      SDL_Event foreground{}; foreground.type = SDL_EVENT_DID_ENTER_FOREGROUND;
      SDL_PushEvent(&foreground);
    });
    for (int i = 0; i < 100 && !platform::applicationActive(); ++i) SDL_Delay(1);
    require(platform::applicationActive(), "foreground state not restored");
    while (platform::pollApplicationEvent(&event)) {}
    std::atomic_int discardedKeys{0};
    platform::setApplicationEventDiscardHandler([&](const SDL_Event &discarded) {
      require(SDL_IsMainThread(), "discard callback escaped the pump thread");
      if (discarded.type == SDL_EVENT_KEY_DOWN) ++discardedKeys;
    });
    platform::onMain([] {
      SDL_Event key{}; key.type = SDL_EVENT_KEY_DOWN;
      for (int i = 0; i < 400; ++i) SDL_PushEvent(&key);
      SDL_Event quit{}; quit.type = SDL_EVENT_QUIT; SDL_PushEvent(&quit);
    });
    bool overflow = false;
    for (int i = 0; i < 100 && !overflow; ++i) {
      overflow = platform::takeApplicationOverflow();
      if (!overflow) SDL_Delay(1);
    }
    require(overflow, "queue pressure did not invalidate buffered input");
    // Wait for the pump's next cycle so it has forwarded the entire flood,
    // including quit, before the owner completes recovery.
    platform::onMain([] {});
    bool cancelled = false, quit = false;
    while (platform::pollApplicationEvent(&event)) {
      cancelled |= event.type == SDL_EVENT_WINDOW_FOCUS_LOST;
      quit |= event.type == SDL_EVENT_QUIT;
      require(event.type != SDL_EVENT_KEY_DOWN, "pressure replayed stale key");
    }
    require(!cancelled && quit, "pressure invented focus loss or lost quit");
    require(discardedKeys == 400, "discarded input was not acknowledged exactly once");
    platform::setApplicationEventDiscardHandler({});
    platform::onMain([] {
      SDL_Event key{}; key.type = SDL_EVENT_KEY_DOWN;
      for (int i = 0; i < 400; ++i) SDL_PushEvent(&key);
    });
    platform::onMain([] {});
    require(discardedKeys == 400, "unregistered discard callback was invoked");
    return 29;
  });
  require(result == 29, "runtime lost application result");
  require(!platform::getWindowSnapshot(window), "runtime published dead window state");
}
void testResizePublishesViewportBeforeEvent(SDL_Window *window) {
  const int result = platform::runSDLApplication(window, [&] {
    SDL_Event event{};
    while (platform::pollApplicationEvent(&event)) {}
    viewportReadEntered = releaseViewportRead = false;
    interceptViewportRead = true;
    require(SDL_RunOnMainThread([](void *opaque) {
      SDL_SetWindowSize(static_cast<SDL_Window *>(opaque), orderedViewportWidth, 431);
    }, window, false), "could not request resize");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!viewportReadEntered.load() && std::chrono::steady_clock::now() < deadline) SDL_Delay(1);
    require(viewportReadEntered.load(), "viewport publication barrier was not reached");
    bool sawResize = false;
    const auto checkEvent = [&] {
      if (event.type != SDL_EVENT_WINDOW_RESIZED || event.window.data1 != orderedViewportWidth) return;
      int width = 0, height = 0;
      platform::windowSize(window, &width, &height);
      require(width == orderedViewportWidth && height == 431,
              "resize event became visible before matching viewport snapshot");
      sawResize = true;
    };
    while (platform::pollApplicationEvent(&event)) checkEvent();
    releaseViewportRead = true;
    while (!sawResize && std::chrono::steady_clock::now() < deadline) {
      if (platform::waitApplicationEvent(&event, 10)) checkEvent();
    }
    require(sawResize, "resize notification was lost");
    return 0;
  });
  require(result == 0, "resize publication worker failed");
}

void testStartupInputSuppression(SDL_Window *window) {
  const int result = platform::runSDLApplication(window, [&] {
    SDL_Event event{};
    while (platform::pollApplicationEvent(&event)) {}
    platform::setApplicationInputSuppressed(true);
    platform::onMain([] {
      SDL_Event key{}; key.type = SDL_EVENT_KEY_DOWN; SDL_PushEvent(&key);
      SDL_Event device{}; device.type = SDL_EVENT_JOYSTICK_ADDED; SDL_PushEvent(&device);
      SDL_Event quit{}; quit.type = SDL_EVENT_QUIT; SDL_PushEvent(&quit);
    });
    platform::onMain([] {});
    platform::setApplicationInputSuppressed(false);
    platform::onMain([] {});
    bool device = false, quit = false;
    while (platform::pollApplicationEvent(&event)) {
      require(event.type != SDL_EVENT_KEY_DOWN, "startup replayed suppressed user input");
      device |= event.type == SDL_EVENT_JOYSTICK_ADDED;
      quit |= event.type == SDL_EVENT_QUIT;
    }
    require(device && quit, "startup suppression lost device or quit state");
    return 0;
  });
  require(result == 0, "startup input suppression failed");
}
void testOwnerWorkKeepsNativeCancellationAlive(SDL_Window *window) {
  const auto result = platform::runSDLApplication(window, [&] {
    require(platform::isApplicationThread(), "application owner identity missing");
    bool ran = false;
    std::stop_source stop;
    platform::postApplicationWork([&] {
      require(platform::isApplicationThread() && !SDL_IsMainThread(),
              "renderer work must stay on the application owner");
      platform::onMain([] {
        SDL_Event focus{}; focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        SDL_PushEvent(&focus);
      });
      require(!platform::applicationActive() && !stop.stop_requested(),
              "desktop focus loss must hide progress without cancelling export");
      platform::onMain([&] {
        require(!platform::isApplicationThread(), "SDL main must not claim renderer ownership");
        SDL_Event background{}; background.type = SDL_EVENT_WILL_ENTER_BACKGROUND;
        SDL_PushEvent(&background);
      });
      require(stop.stop_requested(), "native background did not cancel occupied owner");
      ran = true;
    }, stop);
    require(!ran, "renderer work must defer to a safe scene boundary");
    require(platform::pollApplicationWork(), "owner did not report suppressed input history");
    require(ran, "queued renderer work was not dispatched");
    require(!platform::pollApplicationWork(), "empty owner work spuriously reset scene input");
    platform::onMain([] {
      SDL_Event foreground{}; foreground.type = SDL_EVENT_DID_ENTER_FOREGROUND;
      SDL_PushEvent(&foreground);
    });
    std::stop_source surfaceStop;
    platform::postApplicationWork([&] {
      platform::onMain([] { platform::setApplicationSurfaceAvailable(false); });
      require(surfaceStop.stop_requested() && platform::applicationActive() &&
              !platform::applicationCanPresent(),
              "surface loss must cancel export without inventing application background");
      platform::onMain([] { platform::setApplicationSurfaceAvailable(true); });
      require(platform::applicationActive(), "surface recreation did not restore presentation");
    }, surfaceStop);
    platform::pollApplicationWork();
    std::stop_source next;
    platform::postApplicationWork([&] {
      require(!next.stop_requested(), "old lifecycle cancellation leaked into next export");
      platform::onMain([] {
        SDL_Event quit{}; quit.type = SDL_EVENT_QUIT; SDL_PushEvent(&quit);
      });
      require(next.stop_requested(), "quit did not cancel occupied renderer owner");
      platform::onMain([] {
        SDL_Event event{}; event.type = SDL_EVENT_WINDOW_SHOWN; SDL_PushEvent(&event);
        event.type = SDL_EVENT_DID_ENTER_FOREGROUND; SDL_PushEvent(&event);
      });
      require(!platform::applicationActive() && !platform::applicationCanPresent(),
              "window or foreground event reopened a terminating application");
    }, next);
    platform::pollApplicationWork();
    return 0;
  });
  require(result == 0 && !platform::isApplicationThread(), "owner work runtime cleanup failed");
}

void testRuntimeServicesUnwinding(SDL_Window *window) {
  bool cleanupRan = false;
  const auto result = platform::runSDLApplication(window, [&]() -> int {
    struct Cleanup {
      bool &done;
      ~Cleanup() { platform::onMain([&] { done = SDL_IsMainThread(); }); }
    } cleanup{cleanupRan};
    throw std::runtime_error("expected worker failure");
  });
  require(result == EXIT_FAILURE && cleanupRan, "runtime joined before main-thread cleanup");
}

void testOwnerWorkDiscardsInputAtBothBoundaries(SDL_Window *window, bool throws) {
  const auto result = platform::runSDLApplication(window, [&] {
    SDL_Event event{};
    while (platform::pollApplicationEvent(&event)) {}
    std::atomic_int discarded{0};
    platform::setApplicationEventDiscardHandler([&](const SDL_Event &event) {
      require(SDL_IsMainThread(), "export discard acknowledgement escaped SDL main");
      if (event.type == SDL_EVENT_KEY_DOWN) ++discarded;
    });
    platform::onMain([] {
      SDL_Event key{}; key.type = SDL_EVENT_KEY_DOWN; key.key.scancode = SDL_SCANCODE_A;
      SDL_PushEvent(&key);
      SDL_Event device{}; device.type = SDL_EVENT_GAMEPAD_REMOVED; device.gdevice.which = 42;
      SDL_PushEvent(&device);
    });
    platform::onMain([] {});
    std::stop_source stop;
    platform::postApplicationWork([&] {
      require(discarded == 1, "export start did not retire already-buffered input");
      platform::onMain([] {
        SDL_Event key{}; key.type = SDL_EVENT_KEY_DOWN; key.key.scancode = SDL_SCANCODE_B;
        SDL_PushEvent(&key);
        SDL_Event lowMemory{}; lowMemory.type = SDL_EVENT_LOW_MEMORY; SDL_PushEvent(&lowMemory);
      });
      platform::onMain([] {});
      require(discarded == 2, "input was admitted while export occupied the owner");
      releaseExportTail = false;
      interceptExportTail = true;
      platform::onMain([] {
        SDL_Event key{}; key.type = SDL_EVENT_KEY_DOWN; key.key.scancode = SDL_SCANCODE_F13;
        SDL_PushEvent(&key);
      });
      if (throws) throw std::runtime_error("export failure");
      stop.request_stop();
    }, stop);
    bool caught = false;
    try { platform::pollApplicationWork(); }
    catch (const std::runtime_error &) { caught = true; }
    releaseExportTail = true;
    require(caught == throws, "export exception changed while suppressing input");
    platform::onMain([] {});
    require(discarded == 3, "export completion admitted its pending SDL input tail");
    bool device = false, lowMemory = false;
    while (platform::pollApplicationEvent(&event)) {
      require(event.type != SDL_EVENT_KEY_DOWN, "export replayed suppressed input");
      device |= event.type == SDL_EVENT_GAMEPAD_REMOVED && event.gdevice.which == 42;
      lowMemory |= event.type == SDL_EVENT_LOW_MEMORY;
    }
    require(device && lowMemory, "export suppression lost system/device state");
    platform::onMain([] {
      SDL_Event key{}; key.type = SDL_EVENT_KEY_DOWN; key.key.scancode = SDL_SCANCODE_C;
      SDL_PushEvent(&key);
    });
    platform::onMain([] {});
    bool freshInput = false;
    while (platform::pollApplicationEvent(&event))
      freshInput |= event.type == SDL_EVENT_KEY_DOWN && event.key.scancode == SDL_SCANCODE_C;
    require(freshInput && discarded == 3, "input admission did not resume after the export batch");
    platform::setApplicationEventDiscardHandler({});
    return 0;
  });
  require(result == 0, "export input suppression worker failed");
}

}
int main() {
  SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "dummy");
  require(SDL_Init(SDL_INIT_VIDEO), SDL_GetError());
  testMainDispatch();
  auto *window = SDL_CreateWindow("runtime test", 320, 200, SDL_WINDOW_HIDDEN);
  require(window, SDL_GetError());
  testEventWaitHonorsDeadlineAndWakesOnQueuedInput(window);
  testRuntimeKeepsMainAliveAndOwnsPayloads(window);
  testResizePublishesViewportBeforeEvent(window);
  testStartupInputSuppression(window);
  testOwnerWorkKeepsNativeCancellationAlive(window);
  testOwnerWorkDiscardsInputAtBothBoundaries(window, false);
  testOwnerWorkDiscardsInputAtBothBoundaries(window, true);
  testRuntimeServicesUnwinding(window);
  testFrameDeadlineInterruptsWithoutConsumingInput(window);
  SDL_DestroyWindow(window);
  SDL_Quit();
  std::cout << "SDL application runtime tests passed\n";
}
