// Replace the test driver's main when linking visual_catch_up_tests.
// Pass the absolute path of the timestamp-coded clip produced by
// tests/skin_movie_clock_tests.py --prepare-only DIR, copied to marker.mp4.
#define main existingVideoTests
#include "visual_catch_up_tests.cpp"
#undef main
#include "StorageVideoTestSupport.h"

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = init.resolution.height = 64;
  if (!bgfx::init(init)) return 3;
  rendering::PosTexCoord0Vertex::init();
  const std::filesystem::path clip(argv[1]);
  for (bool miss : {true,false}) {
    Stopwatch stopwatch;
    Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>());
    fixture::Session session(false);
    bms_parser::Chart chart;
    chart.Meta.Folder = clip.parent_path();
    chart.ReferencedBmpTable.emplace(1, clip.filename().string());
    appendEvent(chart, 0, miss ? -1 : 1, -1);
    if (miss) chart.Measures[0]->TimeLines[0]->BgaPoor = bms_parser::BgaPoorSequence{{1}};
    std::atomic_bool cancelled = false;
    jukebox.loadVisuals(chart, cancelled);
    fixture::awaitWorkers(1);
    if (miss) {
      int ready = 0;
      int pending = 0;
      for (int i = 1; i <= 100; ++i) {
        auto frame = jukebox.prepareVisualFrameAt(i, i*4000, {.active=true,.startedBgaMicros=1});
        require(frame.miss && frame.miss->mediaKind == GameplayBgaMediaKind::Video,
                "miss surface not found");
        ready += frame.miss->contentIdentity != 0;
        pending += jukebox.updateFullscreenVideoReadiness(frame) == Jukebox::FullscreenVideoReadiness::Pending;
        jukebox.finalizePrepared(frame);
        bgfx::frame();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      const auto events = fixture::events();
      auto count = [&](auto boundary) {
        return std::ranges::count_if(events, [&](const auto &e){return e.boundary == boundary;});
      };
      std::cout << "miss ready=" << ready << " pending=" << pending
                << " decoded=" << count(fixture::Boundary::Frame)
                << " uploads=" << count(fixture::Boundary::Upload) << '\n';
    } else {
      jukebox.seekVisualsToSongTime(0);
      const auto player = seekEvents().front().player;
      expectUpload(player,0,0,[&]{ jukebox.render(); });
      auto cursor = fixture::events().size();
      int steps = 0;
      for (; steps < 20; ++steps) {
        jukebox.seekVisualsToSongTime(900'000);
        jukebox.render();
        bgfx::frame();
        auto events = fixture::events();
        int last = -1;
        for (; cursor < events.size(); ++cursor) {
          if (events[cursor].boundary == fixture::Boundary::Upload) last = events[cursor].micros;
        }
        std::cout << "forward step=" << steps+1 << " us=" << last << '\n';
        if (last == 900'000) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(3));
      }
      std::cout << "forward seek count incl. startup=" << seekEvents().size() << '\n';
      std::cout << "before disable active=" << jukebox.hasActiveVisuals() << '\n';
      jukebox.setVisualsEnabled(false);
      jukebox.setVisualsEnabled(true);
      jukebox.seekVisualsToSongTime(950'000);
      std::cout << "after enable active=" << jukebox.hasActiveVisuals() << '\n';
      jukebox.seekVisualsToSongTime(50'000);
      std::cout << "after rewind active=" << jukebox.hasActiveVisuals() << '\n';
    }
  }
  {
    storage_test::TempDirectory temp;
    const auto rotated = temp.root / "rotated.mp4";
    storage_test::makeVideo(rotated, {.h264=true,.sampleAspectRatio={4,3},.rotation=90});
    const auto geometry = storage_test::inspectVideo(rotated);
    Stopwatch stopwatch;
    Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>());
    fixture::Session session(false);
    bms_parser::Chart chart;
    chart.Meta.Folder = temp.root;
    chart.ReferencedBmpTable.emplace(1, rotated.filename().string());
    appendEvent(chart, 0, 1, -1);
    std::atomic_bool cancelled = false;
    jukebox.loadVisuals(chart, cancelled);
    fixture::awaitWorkers(1);
    auto frame = jukebox.prepareVisualFrameAt(1, 0, {});
    require(frame.base.has_value(), "no rendered surface");
    std::cout << "coded=" << geometry.width << 'x' << geometry.height
              << " SAR=" << geometry.sampleAspectRatio.num << '/' << geometry.sampleAspectRatio.den
              << " rotation=" << geometry.rotation
              << " BGA=" << frame.base->sourceWidth << 'x' << frame.base->sourceHeight << '\n';
    jukebox.finalizePrepared(frame);
  }
  rendering::ShaderManager::getInstance().release();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
}
