#define main existing_sdl_test_main
#include "tests/sdl_display_backend_tests.cpp"
#undef main

#include <cstdio>

int main() {
  for (bool vsync : {true, false}) {
    auto adapter = std::make_shared<FakeSDLAdapter>();
    RendererSpy renderer;
    std::uint32_t flags = 0;
    auto backend = makeBackend(adapter, renderer, flags);
    FramePacer pacer;
    display::DisplaySettingsManager manager(backend, pacer, {});
    adapter->setWindowMaximized(true);
    auto candidate = manager.captureEffectiveSettings();
    const auto before = adapter->state;
    if (vsync) candidate.vsync = true;
    else candidate.msaaSamples = 4;
    auto preview = manager.beginPreview(candidate, std::chrono::steady_clock::now());
    auto applied = manager.confirmPreview();
    auto after = adapter->state;
    std::printf("vsync=%d msaa=%d preview=%d applied=%d before=%dx%d max=%d after=%dx%d max=%d sizeCalls=%d positionCalls=%d\n",
                vsync, candidate.msaaSamples, preview.status == display::ApplyStatus::PreviewPending,
                applied.status == display::ApplyStatus::Applied, before.width, before.height, before.maximized,
                after.width, after.height, after.maximized, adapter->sizeCalls, adapter->positionCalls);
  }
  for (bool add : {true, false}) {
    auto adapter = std::make_shared<FakeSDLAdapter>();
    RendererSpy renderer;
    std::uint32_t flags = 0;
    auto backend = makeBackend(adapter, renderer, flags);
    FramePacer pacer;
    const auto second = adapter->bounds.back();
    if (add) adapter->bounds.pop_back();
    display::DisplaySettingsManager manager(backend, pacer, {});
    if (add) adapter->bounds.push_back(second);
    else adapter->bounds.pop_back();
    auto now = std::chrono::steady_clock::now();
    manager.tick(now);
    VideoSettings target{.displayIndex = 1, .width = 2560, .height = 1440};
    auto status = manager.beginPreview(target, now);
    std::printf("add=%d native=%zu manager=%zu unsupported=%d failedRolledBack=%d\n", add,
                backend.capabilities().displays.size(), manager.capabilities().displays.size(),
                status.status == display::ApplyStatus::Unsupported,
                status.status == display::ApplyStatus::FailedRolledBack);
  }
}
