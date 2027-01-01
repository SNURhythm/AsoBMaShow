#include "scene/play/GameplaySkinPracticeClock.h"
#include "skin/SkinStoragePaths.h"
#include "skin/beatoraja/LuaSkinFileSystem.h"
#include "skin/beatoraja/PlaySkinStateBridge.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinTreeSnapshotter.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace skin;

int main() {
  // Run inside a fresh temporary working directory.
  const fs::path root = fs::current_path() / "compat_bridge";
  if (!fs::create_directory(root)) throw std::runtime_error("use a fresh directory");
  const SkinStorageRoots roots{.visiblePackages = root / "visible",
                               .privateRevisions = root / "revisions",
                               .privateCatalog = root / "catalog",
                               .profileOverlays = root / "overlays"};
  const auto package = normalizePackageId("SyntheticBridge").package.value();
  const auto entry = normalizeEntryPath(package, "main.luaskin").entry.value();
  fs::create_directory(root / "source");
  std::ofstream(root / "source/main.luaskin") << R"lua(
local s = require("main_state")
return {
  type = 0, name = "SyntheticBridge", w = 1280, h = 720,
  times = function()
    return string.format("time=%d play_ms=%d press_ms=%d menu_ms=%d",
      s.time(), s.timer_elapsed_ms(41), s.timer_elapsed_ms(101), s.timer_elapsed_ms(900))
  end,
  band = function()
    for id = 230, 240 do if s.option(id) then return id end end
    return -1
  end,
}
)lua";
  auto aliases = createPlatformSkinAliasDetector();
  SkinTreeSnapshotter snapshotter(roots, *aliases);
  auto snapshot = snapshotter.snapshot(root / "source", package, {}, {});
  auto fileSystem = LuaSkinFileSystem::create({
      .revision = snapshot.prepared.value().readView(), .entry = entry,
      .storageRoots = roots, .profileId = *makeSkinProfileId("44444444-4444-4444-8444-444444444444")});
  auto created = LuaSkinRuntime::create({.purpose = LuaRuntimePurpose::Gameplay,
                                         .fileSystem = std::move(fileSystem.fileSystem)});
  auto &runtime = *created.runtime;
  if (!runtime.loadHeader().value) throw std::runtime_error("header");
  auto table = runtime.loadConfigured({});
  auto times = table.value.value().callbackNamed("times").value();
  auto band = table.value.value().callbackNamed("band").value();
  table.value.reset();
  if (!runtime.enterRenderPhase().ok) throw std::runtime_error("render");
  PlayfieldChartVisualModel chart;
  chart.keyCount = 7;
  chart.laneOrder = {7, 0, 1, 2, 3, 4, 5, 6};
  ValidatedBeatorajaSkinModel model;
  BeatorajaSkinConfiguration configuration;
  const auto mutations = makePinnedSkinEventMutationTableV1();
  PlaySkinStateBridge bridge({.chartModel = chart, .model = &model,
                              .configuration = configuration, .runtime = &runtime,
                              .mutationTable = mutations});
  PlayfieldVisualState state;
  state.realtimeLongNoteLanes.emplace();
  state.lanes.resize(8);
  state.authority.currentBpm = 120.0;
  state.authority.gameplayMode = PlayfieldGameplayMode::Practice;
  state.authority.practiceMenu = practice::SkinMenuState{};
  state.authority.practiceMenu->frequencyPercent = 200;
  auto begin = [&] {
    ++state.clock.serial;
    bridge.beginFrame(state, {.frameSerial = state.clock.serial});
    if (!runtime.beginFrame(state.clock.serial).ok) throw std::runtime_error("frame");
  };
  auto end = [&] {
    bridge.discardFrame();
  };
  for (const long long elapsed : {0LL, 250'000LL, 2'000'000LL}) {
    state.authority.practiceMenuActive = true;
    state.sceneStartMicros = 0;
    state.clock.visualTimeMicros = state.clock.gameplayTimeMicros = 180'000'000;
    state.clock.skinTimeMicros = elapsed;
    state.clock.playTimer = practiceSkinPlayTimer(180'000'000, 0, 30'000'000, true);
    begin();
    std::cout << "menu skin=" << skinStateClockMicros(state) << " "
              << std::get<std::string>(runtime.invoke(times, {}).value.value()) << "\n";
    end();
  }
  state.authority.practiceMenuActive = false;
  state.sceneStartMicros = 6'000'000;
  state.clock.skinTimeMicros.reset();
  state.clock.visualTimeMicros = state.clock.gameplayTimeMicros = 8'000'000;
  state.clock.playTimer = practiceSkinPlayTimer(8'000'000, 6'000'000, 30'000'000, false, 200);
  state.lanes[1] = {.pressed = true, .pressMicros = 7'000'000};
  begin();
  std::cout << "play skin=" << skinStateClockMicros(state)
            << " start=" << bridge.timerProperty({41}) << " press=" << bridge.timerProperty({101})
            << " " << std::get<std::string>(runtime.invoke(times, {}).value.value()) << "\n";
  end();
  state.authority.gaugeType = GaugeType::Normal;
  state.authority.gaugeRules.compiled = true;
  state.authority.gaugeRules.gauges[gaugeTypeIndex(GaugeType::Normal)] =
      {.initial = 20.0F, .minimum = 2.0F, .maximum = 100.0F, .clearBorder = 80.0F};
  for (const float value : {29.99F, 30.0F, 30.01F, 59.99F, 60.0F, 60.01F, 100.0F}) {
    state.authority.currentGauge = value;
    begin();
    std::cout << "gauge=" << value << " band="
              << std::get<std::int64_t>(runtime.invoke(band, {}).value.value()) << "\n";
    end();
  }
  for (const int count : {1'000, 5'000, 20'000}) {
    chart.notes.assign(count, ChartVisualNote{.kind = ChartVisualNoteKind::Normal});
    for (const bool firstLong : {false, true}) {
      if (firstLong) {
        chart.notes.front().kind = ChartVisualNoteKind::LongHead;
        chart.notes.back().kind = ChartVisualNoteKind::LongTail;
      }
      chart.staticMetadata.hasAnyLongNote = firstLong;
      ++state.clock.serial;
      bridge.beginFrame(state, {.frameSerial = state.clock.serial});
      std::array<double, 21> elapsed{};
      int hits = 0;
      for (double &sample : elapsed) {
        auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 100; ++i) {
          hits += bridge.booleanProperty({173}).value;
        }
        sample = std::chrono::duration<double, std::micro>(
            std::chrono::steady_clock::now() - start).count() / 100;
      }
      std::ranges::sort(elapsed);
      std::cout << "notes=" << count << " hits=" << hits << " median_us=" << elapsed[10] << "\n";
      bridge.discardFrame();
    }
  }
  state.authority.gameplayMode = PlayfieldGameplayMode::Play;
  state.authority.practiceMenu.reset();
  for (const bool automatic : {false, true}) {
    state.authority.autoPlayMarkVisible = automatic;
    begin();
    std::cout << "autoPlayMarkVisible=" << automatic
              << " autoplay_off=" << bridge.booleanProperty({32}).value
              << " autoplay_on=" << bridge.booleanProperty({33}).value
              << " named_on=" << bridge.booleanProperty({std::string{"autoplay_on"}}).value
              << "\n";
    end();
  }
  state.authority.autoPlayMarkVisible = false;
  state.authority.stagePassedNotes = 5;
  state.authority.judgementCounters = {
      {PGreat, 1}, {Great, 1}, {Good, 1}, {Bad, 1}, {Poor, 1}, {Kpoor, 1}};
  begin();
  for (int i = 0; i < 6; ++i) {
    const auto flag = bridge.booleanProperty({2241 + i});
    std::cout << "selector=" << 2241 + i
              << " count=" << bridge.integerProperty({i == 5 ? 420 : 110 + i}, {}).value
              << " flag=" << flag.value << " supported=" << flag.supported
              << " inverse=" << bridge.booleanProperty({-2241 - i}).value << "\n";
  }
  end();
  for (const bool fromTable : {false, true}) {
    state.authority.tableName = fromTable ? "FixtureTable" : "";
    state.authority.tableLevel = fromTable ? "Lv7" : "";
    state.authority.tableFullName = state.authority.tableLevel + state.authority.tableName;
    begin();
    std::cout << "table_song=" << bridge.booleanProperty({1008}).value
              << " named=" << bridge.booleanProperty({std::string{"table_song"}}).value
              << " name=" << bridge.stringProperty({1001}).value
              << " level=" << bridge.stringProperty({1002}).value
              << " full=" << bridge.stringProperty({1003}).value << "\n";
    end();
  }
}
