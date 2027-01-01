#include "platform/SDLApplicationRuntime.h"
#include "platform/ApplicationEventQueue.h"
#include "platform/IOSApplicationLifecycle.h"
#include "video/SDLDisplayBackend.h"
#include "video/FramePacer.h"

#include "storage/StorageRecoveryPresentation.h"
#include <atomic>
#include <chrono>
#include <cstdio>

using Clock = std::chrono::steady_clock;

static double milliseconds(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

static SDL_Event event(Uint32 type) {
  SDL_Event e{};
  e.type = type;
  return e;
}

static int queueDrain(bool bounded) {
  platform::ApplicationEventQueue queue;
  auto e = event(SDL_EVENT_KEY_DOWN);
  queue.push(e);
  platform::OwnedApplicationEvent owned;
  platform::ApplicationEventQueue::FrameBatch batch;
  int n = 0;
  while (queue.poll(owned, bounded ? &batch : nullptr)) {
    ++n;
    if (n < 10000) queue.push(e);
  }
  return n;
}

static void pressure() {
  platform::ApplicationEventQueue q;
  platform::OwnedApplicationEvent out;
  q.push(event(SDL_EVENT_WINDOW_FOCUS_LOST));
  if (!q.poll(out) || out.event().type != SDL_EVENT_WINDOW_FOCUS_LOST) return;
  q.beginProducerBatch();
  for (int i = 0; i < 256; ++i) q.push(event(SDL_EVENT_KEY_UP));
  q.push(event(SDL_EVENT_WINDOW_FOCUS_GAINED));
  q.push(event(SDL_EVENT_DID_ENTER_FOREGROUND));
  q.endProducerBatch();
  int gained = 0, foreground = 0;
  while (q.poll(out)) {
    gained += out.event().type == SDL_EVENT_WINDOW_FOCUS_GAINED;
    foreground += out.event().type == SDL_EVENT_DID_ENTER_FOREGROUND;
  }
  std::printf("overflow=%d gained=%d foreground=%d\n", q.takeOverflow(), gained, foreground);
}

static void serviceDelay() {
  using namespace std::chrono_literals;
  for (const auto cap : {1U, 5U, 60U}) {
    FramePacer pacer;
    pacer.setCap(cap);
    const auto afterSubmit = Clock::time_point{};
    pacer.framePresented(afterSubmit);
    auto remaining = std::chrono::duration<double, std::milli>(pacer.remaining(afterSubmit + 1ms));
    std::printf("cap=%u remainingAt1ms=%.3f ms\n", cap, remaining.count());
  }
}

static int runtime(SDL_Window *window) {
  auto testTick = [&](bool mobile) {
    display::SDLDisplayBackend backend(window, mobile, [] { return 0U; }, {});
    FramePacer pacer;
    display::DisplaySettingsManager display(backend, pacer, {});
    auto start = Clock::now();
    auto generation = platform::getWindowSnapshot(window)->generation;
    for (int i = 0; i < 100; ++i) {
      (void)display.tick(Clock::now());
    }
    auto pumps = platform::getWindowSnapshot(window)->generation - generation;
    std::printf("fixedMobile=%d ticks=100 elapsed=%.3f ms pumps=%llu\n",
                mobile, milliseconds(start), static_cast<unsigned long long>(pumps));
  };
  testTick(false);
  testTick(true);
  SDL_Event e{};
  while (platform::pollApplicationEvent(&e)) {}
  int idle = 0;
  auto start = Clock::now();
  for (int i = 0; i < 10; ++i)
    if (!platform::waitApplicationEvent(&e, 1000)) ++idle;
  std::printf("wait(1000) idle=%d elapsed=%.3f ms\n", idle, milliseconds(start));
  for (auto type : {SDL_EVENT_DID_ENTER_BACKGROUND, SDL_EVENT_WINDOW_FOCUS_GAINED,
                    SDL_EVENT_DID_ENTER_FOREGROUND, SDL_EVENT_QUIT, SDL_EVENT_WINDOW_SHOWN}) {
    auto pushed = event(type);
    if (!SDL_PushEvent(&pushed)) return 3;
    bool stopped = false;
    std::stop_source stop;
    platform::postApplicationWork([&] { stopped = stop.stop_requested(); }, stop);
    platform::pollApplicationWork();
    std::printf("event=%x active=%d canPresent=%d stopped=%d\n", type,
                platform::applicationActive(), platform::applicationCanPresent(), stopped);
  }
  return 0;
}

static void interruptedResume() {
  platform::IOSApplicationLifecycle ios;
  for (auto type : {SDL_EVENT_WILL_ENTER_BACKGROUND, SDL_EVENT_DID_ENTER_BACKGROUND,
                    SDL_EVENT_WILL_ENTER_FOREGROUND, SDL_EVENT_WINDOW_FOCUS_GAINED,
                    SDL_EVENT_DID_ENTER_FOREGROUND}) {
    const auto e = event(type);
    ios.observe(e);
    std::printf("ios type=%x foregroundEvent=%d active=%d\n", type,
                input::isForegroundLifecycleEvent(e), ios.presentation().active);
  }
}

static void emptyStartup() {
  std::atomic_bool started{};
  int shown = 0, before = 0;
  const bool ok = storage_management::RunStorageRecoveryPresentation(
      [&](auto) { started = true; return true; }, [&](const auto &progress) {
        if (!started.load()) ++before;
        if (progress.phase == storage_management::StorageRecoveryPhase::CheckingFolders &&
            progress.completedOperations == 0) ++shown;
      });
  std::printf("noopRecovery=%d checkingFrames=%d beforeWorker=%d\n", ok, shown, before);
}

int main() {
  serviceDelay();
  interruptedResume();
  emptyStartup();
  pressure();
  std::printf("drained unbounded=%d batched=%d\n", queueDrain(false), queueDrain(true));
  if (!SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE) ||
      !SDL_Init(SDL_INIT_VIDEO)) {
    std::fprintf(stderr, "%s\n", SDL_GetError());
    return 1;
  }
  for (bool requireVulkan : {true, false}) {
    auto flags = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS |
                 SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_RESIZABLE;
    if (requireVulkan) flags |= SDL_WINDOW_VULKAN;
    SDL_Window *candidate = SDL_CreateWindow("window", 1280, 720, flags);
    std::printf("requireVulkan=%d created=%d error=%s\n", requireVulkan, candidate != nullptr,
                candidate ? "" : SDL_GetError());
    if (candidate) SDL_DestroyWindow(candidate);
  }
  SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
  SDL_Window *window = SDL_CreateWindow("audit", 800, 600, SDL_WINDOW_HIDDEN);
  if (!window) {
    std::fprintf(stderr, "%s\n", SDL_GetError());
    return 2;
  }
  const auto status = platform::runSDLApplication(window, [=] { return runtime(window); });
  SDL_DestroyWindow(window);
  SDL_Quit();
  return status;
}
