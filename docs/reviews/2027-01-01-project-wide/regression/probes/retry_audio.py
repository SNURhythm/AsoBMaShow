"""Test the two load sequences from live_retry.py using the application's Jukebox."""
from review_probe import ROOT, run_probe


MAIN = r"""
int main() {
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 64;
  init.resolution.height = 64;
  require(bgfx::init(init), "initialize headless renderer");
  for (const bool reload : {false, true}) {
    for (const bool missing : {false, true}) {
      TemporaryArchivedVisualFixture fixture;
      const auto path = fixture.directory / "hit.wav";
      { std::ofstream(path, std::ios::binary) << shortWave(64, 1000); }
      Stopwatch stopwatch;
      auto control = std::make_shared<BackendControl>();
      Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
      jukebox.setDecodedAssetCache(std::make_shared<audio::DecodedAssetCache>());
      jukebox.setVisualsEnabled(false);
      bms_parser::Chart chart;
      chart.Meta.Folder = fixture.directory;
      chart.Meta.BmsPath = fixture.directory / "live.bms";
      chart.ReferencedWavTable = {{1, "hit.wav"}};
      std::atomic_bool cancelled{false};
      require(jukebox.loadChart(chart, true, cancelled).success, "initial load");
      auto usable = [&]() {
        auto handle = jukebox.resolveRealtimeKeySound(1);
        return handle && handle->valid();
      };
      require(usable(), "live chart has a playable sound");
      if (missing) std::filesystem::rename(path, fixture.directory / "moved.wav");
      require(jukebox.stop().success, "leaving results");
      const bool ready = !reload || jukebox.loadChart(chart, true, cancelled).success;
      if (ready) {
        require(jukebox.stop().success, "starting gameplay");
        std::string error;
        require(jukebox.setPlaybackRate({}, error), "set normal rate");
        jukebox.schedule(chart, true, cancelled, std::nullopt, nullptr, false);
      }
      std::cout << "reload=" << reload << " missing=" << missing
                << " ready=" << ready << " playable=" << usable() << std::endl;
    }
  }
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
}
"""
unit = "tests/jukebox_restore_tests.cpp"
fixture = (ROOT / unit).read_text().split("int main(int argc, char **argv) {")[0]
run_probe("jukebox_restore_tests", unit, fixture + MAIN)
