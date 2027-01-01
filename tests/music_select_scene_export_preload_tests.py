#!/usr/bin/env python3
import unittest
import subprocess

from tests import music_select_error_flow_contract_tests as scene_fixture

ROOT = scene_fixture.ROOT


def export_preload_fixture(source=None):
    if source is None:
        source = scene_fixture.read_music_select_scene()
    signatures = [
        "void MusicSelectScene::stopPreloadWorker()",
        "void MusicSelectScene::resetFailedLaunch(std::uint64_t generation)",
        "void MusicSelectScene::startPreloadForSelection()",
        "void MusicSelectScene::cancelBrowsingPreload()",
        "void MusicSelectScene::onMemoryPressure()",
        "std::unique_ptr<bms_parser::Chart> MusicSelectScene::takePreloadedChart(",
        "void MusicSelectScene::refreshRepositoryRevisions()",
        "bool MusicSelectScene::beginRecordsExport(",
        "void MusicSelectScene::launchChartReplayExport(",
        "bool MusicSelectScene::canReusePreloadLocked(",
        "bms_parser::ChartMeta MusicSelectScene::autoPlayMetaForSelection(",
        "void MusicSelectScene::launchAutoPlayExport(",
        "void MusicSelectScene::applyRecordsExportResult()",
        "void MusicSelectScene::continueDirectoryRestore()",
        "void MusicSelectScene::tryCompletePendingPreloadLaunch()",
        "void MusicSelectScene::update(float)",
        "void MusicSelectScene::onPause()",
        "void MusicSelectScene::onApplicationBackgroundChanged(bool background)",
    ]
    methods = []
    for signature in signatures:
        start = source.index(signature)
        opening = source.index("{", start)
        methods.append(source[start:opening] + scene_fixture.function_body(source, signature))
    worker_header = (ROOT / "src/scene/ChartPreloadWorker.h").read_text()
    worker_source = (ROOT / "src/scene/ChartPreloadWorker.cpp").read_text()
    fixture = (ROOT / "tests/music_select_scene_export_preload_fixture.cpp").read_text()
    fixture = scene_fixture.bind_preview_gains(fixture, source)
    return (fixture.replace("REPOSITORY_ROOT", ROOT.as_posix()).replace("SCENE_METHODS", "\n".join(methods))
            .replace("WORKER_DECLARATION", worker_header[worker_header.index("class ChartPreloadWorker"):])
            .replace("WORKER_METHODS", worker_source.replace('#include "ChartPreloadWorker.h"', "")))


class MusicSelectExportPreloadTests(unittest.TestCase):
    def test_pending_preload_keeps_chart_owned_when_launch_setup_throws(self):
        fixture = export_preload_fixture()
        fixture = fixture[:fixture.index("int main() {")] + r'''
int main() {
  caseName = "pending-preload/setup-failure";
  MusicSelectScene scene;
  SceneManager manager;
  scene.context.sceneManager = &manager;
  scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
  const std::weak_ptr<int> lifetime = scene.preloadedChart_->lifetime;
  scene.preloadedPath_ = scene.preloadedChart_->Meta.BmsPath;
  scene.pendingLaunch_ = MusicSelectScene::PendingPreloadLaunch{ChartMetaRecord{}, false, false};
  scene.launching_ = true;
  // The first read prepares chart modifiers; the next read builds StartOptions
  // after the chart has left the preload cache.
  main_menu_profile::Selections::callsUntilFailure = 2;
  bool threw = false;
  try {
    scene.tryCompletePendingPreloadLaunch();
  } catch (const std::bad_alloc &) {
    threw = true;
  }
  expect(threw && main_menu_profile::Selections::callsUntilFailure == 0,
         "failure must occur after reusable chart preparation");
  expect(!scene.preloadedChart_ && scene.preloadedPath_.empty(),
         "prepared chart must have left the cache");
  expect(manager.launches == 0 && !manager.gameplay,
         "failed setup must not hand a chart to gameplay");
  expect(lifetime.expired(), "failed setup must release the prepared chart");
  return failures == 0 ? 0 : 1;
}
'''
        self.run_fixture(fixture)

    def test_real_published_batch_stops_at_pause_and_rejects_inactive_launch(self):
        source = scene_fixture.read_music_select_scene()
        fixture = export_preload_fixture(source)
        fixture = fixture.replace(
            "void consumeActions() { ++inputConsumptions; if (actionHandoff) actionHandoff(); }",
            "void consumeActions();")
        fixture = fixture.replace("void launchSelected(bool, bool) {}",
                                  "void launchSelected(bool, bool);")
        methods = []
        for signature in ("void MusicSelectScene::consumeActions()",
                          "void MusicSelectScene::launchSelected(bool autoplay, bool practice)",
                          "void MusicSelectScene::onResume()"):
            method = signature + scene_fixture.function_body(source, signature)
            if "consumeActions" in signature:
                method = "#define ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS 1\n" + method + "\n#undef ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS\n"
            methods.append(method)
        fixture = fixture[:fixture.index("int main() {")] + "\n".join(methods) + r'''
void runPendingStartCases() {
  using namespace std::chrono_literals;
  for (int completion : {0, 1, 2}) {
    MusicSelectScene scene;
    SceneManager manager;
    scene.context.sceneManager = &manager;
    manager.pause = [&] { scene.onPause(); };
    Preview preview;
    scene.previewAudio_ = &preview;
    std::binary_semaphore entered{0}, finish{0}, retired{0};
    std::atomic_int parses = 0;
    ChartPreloadWorker worker(5s);
    scene.preloadWorker_ = &worker;
    worker.configure([&](const ChartMetaRecord &record, std::atomic_bool &) {
      ++parses;
      entered.release();
      finish.acquire();
      if (completion != 1) {
        std::lock_guard lock(scene.preloadMutex_);
        scene.preloadedChart_ = std::make_unique<bms_parser::Chart>(bms_parser::Chart{record.meta});
      }
      retired.release();
    });
    scene.startPreloadForSelection();
    scene.launchSelected(false, false);
    expect(entered.try_acquire_for(1s), "Start bypasses the five-second browsing debounce");
    const int copies = MetadataCopyCounter::copies;
    for (int frame = 0; frame < 120; ++frame) scene.tryCompletePendingPreloadLaunch();
    expect(scene.pendingLaunch_ && copies == MetadataCopyCounter::copies,
           "waiting 120 frames must not copy pending metadata");
    if (completion == 1) {
      scene.bars_.rows.front().kind = skin::MusicSelectBarKind::Folder;
      scene.bars_.rows.front().chart.reset();
    }
    if (completion == 2) ++scene.context.chartRepository.revision;
    finish.release();
    expect(retired.try_acquire_for(2s), "preload finishes");
    worker.stop();
    scene.tryCompletePendingPreloadLaunch();
    expect(parses == 1 && !scene.pendingLaunch_ && !scene.launchThread_.joinable(),
           "completed preload neither reparses nor launches another row");
    expect(manager.launches == (completion == 0 ? 1 : 0),
           "only the original unchanged chart can launch");
    if (completion != 0) {
      expect(!scene.launching_ && scene.overlayDismissals == 1 && !preview.suppressed,
             "failure during restore or revision change must dismiss Decide and resume music");
    }
  }
}

void runVolumeCases() {
  for (int channel : {17, 18, 19}) {
    for (int mode : {0, 1, 2, 3, 4, 5}) {
      caseName = "volume/" + std::to_string(channel) + "/" + std::to_string(mode);
      MusicSelectScene scene;
      SceneManager manager;
      PublishedActions published;
      scene.context.sceneManager = &manager;
      scene.skinSession_ = &published;
      auto volume = [&](double value) {
        return skin::Action{skin::MusicSelectSkinActionKind::FloatWriter, channel, value};
      };
      auto channelValue = [&](const Context::AudioSettings &settings) {
        return channel == 17 ? settings.masterVolume :
               channel == 18 ? settings.keysoundVolume : settings.bgmVolume;
      };
      const double accepted = mode == 2 ? 1.0 : 0.25;
      const int commits = mode == 2 ? 0 : 1;
      const auto expectPreviewGains = [&] {
        const auto gains = scene.previewGains_->load(std::memory_order_relaxed);
        const auto &audio = scene.context.settings.audioVideo.audio;
        expect(gains.bgm == audio.masterVolume * audio.bgmVolume &&
                   gains.keysound == audio.masterVolume * audio.keysoundVolume,
               "live preview must receive both final channel gains including master volume");
      };
      manager.pause = [&] {
        expect(scene.sceneActive_, "audio commit must precede actual pause");
        expectPreviewGains();
        expect(scene.context.audioDeviceManager.applied.size() == commits &&
                   scene.context.savedAudio.size() == commits,
               "accepted volume must apply and save before pause");
        if (commits && !scene.context.audioDeviceManager.applied.empty() &&
            !scene.context.savedAudio.empty()) {
          const auto &applied = scene.context.audioDeviceManager.applied.back();
          const auto &saved = scene.context.savedAudio.back();
          expect(channelValue(applied) == accepted && channelValue(saved) == accepted,
                 "runtime and persistence must receive final coalesced channel value");
          expect(applied.masterVolume == saved.masterVolume &&
                     applied.keysoundVolume == saved.keysoundVolume &&
                     applied.bgmVolume == saved.bgmVolume,
                 "all applied channels must match saved channels");
          expect(applied.masterVolume == (channel == 17 || mode == 5 ? accepted : 1.0) &&
                     applied.keysoundVolume == (channel == 18 || mode == 5 ? accepted : 1.0) &&
                     applied.bgmVolume == (channel == 19 || mode == 5 ? accepted : 1.0),
                 "commit must preserve untouched channels and coalesce mixed writers");
        }
        scene.context.audioEvents.push_back("pause");
        scene.onPause();
      };
      scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
      scene.preloadedPath_ = scene.preloadedChart_->Meta.BmsPath;
      if (mode == 3) published.actions.push_back(volume(0.5));
      if (mode == 5) {
        for (int mixedChannel : {17, 18, 19}) {
          published.actions.push_back(
              {skin::MusicSelectSkinActionKind::FloatWriter, mixedChannel, accepted});
        }
      }
      published.actions.push_back(volume(accepted));
      if (mode == 3) published.actions.push_back(volume(accepted));
      if (mode != 4) published.actions.push_back(skin::Action{});
      if (mode == 1) {
        published.actions.push_back(volume(0.75));
        published.actions.push_back(skin::Action{});
      }
      scene.consumeActions();
      const bool workerStarted = scene.launchThread_.joinable();
      if (workerStarted) scene.launchThread_.join();
      expect(!workerStarted && scene.context.jukebox.stops == 0 &&
                 scene.context.jukebox.loads == 0,
             "batch must not start audio staging or launch worker after pause");
      expect(channelValue(scene.context.settings.audioVideo.audio) == accepted,
             "trailing write must not mutate settings");
      expectPreviewGains();
      std::vector<std::string> expected;
      if (commits) expected = {"apply", "save"};
      if (mode != 4) expected.push_back("pause");
      expect(scene.context.audioEvents == expected,
             "commit must coalesce before pause with no post-pause apply/save");
      expect(manager.launches == (mode == 4 ? 0 : 1) &&
                 scene.eventsDispatched == (mode == 4 ? 0 : 1),
             "batch must perform exactly one requested handoff");
      if (mode != 4) scene.onResume();
      scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
      scene.preloadedPath_ = scene.preloadedChart_->Meta.BmsPath;
      published.actions = {volume(accepted), skin::Action{}};
      scene.consumeActions();
      expected.push_back("pause");
      expect(scene.context.audioEvents == expected && !scene.sceneActive_ &&
                 manager.launches == (mode == 4 ? 1 : 2) &&
                 !scene.launchThread_.joinable(),
             "resume must permit fresh launch without replay or redundant audio commit");
    }
  }
}

void runRandomSelectCase(bool autoplay, bool practice, const char *randomId,
                         bool customDecide = false) {
  MusicSelectScene scene;
  SceneManager manager;
  scene.context.sceneManager = &manager;
  manager.pause = [&] { scene.onPause(); };
  scene.bars_.rows[0].id = {randomId};
  scene.bars_.rows[0].chart.reset();
  scene.launchSelected(autoplay, practice);
  expect(manager.launches == 0 && scene.bars_.randomResolutions == 1,
         "unavailable random candidate does not launch");
  scene.bars_.randomSong = Bar{};
  scene.context.settings.skinDoublePlayOption = 1;
  Preview sounds;
  scene.systemSound_ = &sounds;
  if (customDecide) scene.context.settings.skin.selectedSkinEntries.emplace(6, 1);
  scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
  scene.preloadedPath_ = scene.preloadedChart_->Meta.BmsPath;
  scene.launchSelected(autoplay, practice);
  expect(manager.launches == 1 && scene.bars_.randomResolutions == 2 &&
         !scene.launchThread_.joinable(),
         "random select resolves once and launches the chosen ready chart");
  expect(manager.gameplay && !manager.gameplay->doublePlayFlip,
         "a cached single-play chart ignores saved DP flip");
  expect(sounds.decideSounds == (customDecide ? 0 : 1),
         "only built-in Decide plays the selection sound before handoff");
  expect(scene.bars_.rows[0].id.value == randomId &&
         !scene.bars_.rows[0].chart,
         "random launch leaves the selector on its executable row");
}

int main() {
  for (const auto id : {"action:random-select", "action:random-select-no-play",
                        "action:random-select-failed"}) {
    runRandomSelectCase(false, false, id);
    runRandomSelectCase(true, false, id);
    runRandomSelectCase(false, true, id);
  }
  runRandomSelectCase(false, false, "action:random-select", true);
  runVolumeCases();
  runPendingStartCases();
  {
    MusicSelectScene loading;
    PublishedActions batch;
    loading.skinSession_ = &batch;
    loading.context.settings.skin.selectedSkinEntries.emplace(6, 1);
    batch.actions = {skin::Action{}, {skin::MusicSelectSkinActionKind::FloatWriter, 17, 0.5},
                     skin::Action{}};
    loading.consumeActions();
    if (loading.launchThread_.joinable()) loading.launchThread_.join();
    expect(loading.launching_ && loading.eventsDispatched == 1 && batch.actions.empty() &&
               loading.context.settings.audioVideo.audio.masterVolume == 1.0 &&
               loading.context.savedAudio.empty(),
           "asynchronous Play must stop the same batch before trailing writes or navigation");
  }
  MusicSelectScene scene;
  SceneManager manager;
  scene.context.sceneManager = &manager;
  manager.pause = [&] { scene.onPause(); };
  PublishedActions published;
  scene.skinSession_ = &published;
  expect(scene.recordsExportJob_.tryBegin(), "fixture reserves exporter ownership");
  published.actions = {skin::Action{}};
  scene.consumeActions();
  expect(scene.eventsDispatched == 0 && published.actions.empty(),
         "published skin navigation is discarded while an export owns shared resources");
  scene.recordsExportJob_.reset();
  Modal records;
  records.visible = true;
  scene.recordsModal_ = &records;
  published.actions = {skin::Action{}};
  scene.consumeActions();
  expect(scene.eventsDispatched == 0 && published.actions.empty(),
         "published skin navigation cannot bypass a visible Records modal");
  scene.recordsModal_ = nullptr;
  scene.launching_ = true;
  published.actions = {{skin::MusicSelectSkinActionKind::FloatWriter, 17, 0.5}, skin::Action{}};
  scene.consumeActions();
  expect(scene.eventsDispatched == 0 && published.actions.empty() &&
             scene.context.settings.audioVideo.audio.masterVolume == 1.0 &&
             scene.context.savedAudio.empty(),
         "a pending Decide handoff discards trailing selector actions and settings writes");
  scene.launching_ = false;
  scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
  scene.preloadedPath_ = scene.preloadedChart_->Meta.BmsPath;
  published.actions = {skin::Action{}, skin::Action{}};
  scene.consumeActions();
  const bool workerStarted = scene.launchThread_.joinable();
  if (workerStarted) scene.launchThread_.join();
  expect(manager.launches == 1 && scene.eventsDispatched == 1,
         "real published batch must stop dispatch immediately after synchronous pause");
  expect(!workerStarted && scene.context.jukebox.stops == 0 && scene.context.jukebox.loads == 0,
         "second Play must not stage shared audio or start a launch worker after handoff");
  scene.launchSelected(false, false);
  const bool inactiveWorker = scene.launchThread_.joinable();
  if (inactiveWorker) scene.launchThread_.join();
  expect(!inactiveWorker && scene.context.jukebox.stops == 0,
         "direct launch entry must reject inactive ownership");
  scene.onResume();
  scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
  scene.preloadedPath_ = scene.preloadedChart_->Meta.BmsPath;
  published.actions = {skin::Action{}};
  scene.consumeActions();
  expect(manager.launches == 2 && !scene.sceneActive_ && !scene.launchThread_.joinable(),
         "legitimate resume permits a fresh ready-chart launch");
  return failures == 0 ? 0 : 1;
}
'''
        self.run_fixture(fixture)

    def test_pending_handoff_stops_same_tick_hash_restore_and_shared_audio(self):
        fixture = export_preload_fixture()
        fixture = fixture[:fixture.index("int main() {")] + r'''
int main() {
  MusicSelectScene scene;
  SceneManager manager;
  scene.context.sceneManager = &manager;
  manager.pause = [&] { scene.onPause(); };
  ChartPreloadWorker worker(std::chrono::milliseconds(0));
  scene.preloadWorker_ = &worker;
  std::atomic_int audioLoads = 0;
  worker.configure([&](const ChartMetaRecord &, std::atomic_bool &) { ++audioLoads; });
  scene.context.settings.skinDoublePlayOption = 1;
  scene.preloadedChart_ = std::make_unique<bms_parser::Chart>();
  scene.preloadedPath_ = scene.preloadedChart_->Meta.BmsPath;
  scene.pendingLaunch_ = MusicSelectScene::PendingPreloadLaunch{ChartMetaRecord{}, true, false};
  scene.launching_ = true;
  scene.hashDirectoryOpen = true;
  ++scene.context.scoreRepository.revision;
  scene.update(0);
  expect(manager.gameplay != nullptr, "pending preload must enter gameplay");
  expect(manager.gameplay && !manager.gameplay->doublePlayFlip,
         "a pending single-play launch ignores saved DP flip");
  expect(scene.directoryPublications == 0, "handoff must stop synchronous Hash restore/publication");
  expect(scene.inputConsumptions == 0, "handoff must stop input consumption");
  expect(scene.preloadedPath_.empty(), "same-tick revision must not queue shared audio after handoff");
  scene.bars_.rows.front().kind = skin::MusicSelectBarKind::Song;
  scene.startPreloadForSelection();
  worker.stop();
  expect(scene.preloadedPath_.empty(), "paused selector must not restart shared-audio staging");
  expect(audioLoads == 0, "no shared Jukebox load after handoff");
  scene.sceneActive_ = true;
  scene.update(0);
  expect(scene.directoryPublications > 0 && scene.inputConsumptions > 0,
         "active update must restore Hash directory and consume input");
  scene.stopPreloadWorker();
  scene.context.appInBackground = true;
  scene.startPreloadForSelection();
  expect(scene.preloadedPath_.empty(), "background selector must not restart shared audio");
  return failures == 0 ? 0 : 1;
}
'''
        self.run_fixture(fixture)

    def test_input_handoff_also_stops_remaining_update_work(self):
        fixture = export_preload_fixture()
        fixture = fixture[:fixture.index("int main() {")] + r'''
int main() {
  for (bool logical : {false, true}) {
    MusicSelectScene scene;
    auto &handoff = logical ? scene.logicalHandoff : scene.actionHandoff;
    handoff = [&] { scene.onPause(); };
    scene.update(0);
    expect(scene.inputConsumptions == (logical ? 1 : 2), "input handoff must stop further input consumption");
    expect(scene.directoryPublications == 0, "input handoff must stop remaining publication");
  }
  return failures == 0 ? 0 : 1;
}
'''
        self.run_fixture(fixture)

    def test_exports_exclusively_own_visuals_and_invalidate_reusable_preload(self):
        self.run_fixture(export_preload_fixture())

    def run_fixture(self, fixture):
        try:
            scene_fixture.MusicSelectSceneBehaviorTests().compile_and_run(fixture, [ROOT / "src/replay/ReplayExportJob.cpp", ROOT / "src/scene/ReplayRecordTask.cpp", ROOT / "tests/support/AllocationFailure.cpp"])
        except subprocess.CalledProcessError as error:
            self.fail(error.stderr)


if __name__ == "__main__":
    unittest.main()
