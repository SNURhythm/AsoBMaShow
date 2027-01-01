// Reuse the existing extracted production scene methods with the repository's
// in-memory terminal-scene fixture. Keep its stand-ins separate from the app.
#define main unused_pb_entry
#define GamePlayScene PBScene
#define ResultScene PBResult
#define IsIOSPad PBIsIOSPad
#define IOSPopRawTouchEvents PBPopTouches
#define ReplayVideoExporter PBExporter
#include "cmake-build-debug/gameplay_terminal_scene_fixture.cpp"
#undef ReplayVideoExporter
#undef IOSPopRawTouchEvents
#undef IsIOSPad
#undef ResultScene
#undef GamePlayScene
#undef main

static void watch(std::string_view test) {
  const bool hazard = test == "hazard";
  const bool mine = test == "mine";
  const bool scratch = test == "scratch";
  const bool hold = test == "hold";
  const bool pms = test.starts_with("pms");
  const bool tail = test == "pms-tail";
  const bool normal = test == "pms-tap";
  const auto ruleset = hazard || scratch ? GameplayRuleset::LR2 : GameplayRuleset::Beatoraja;
  const auto gauge = hazard ? GaugeType::Hazard : GaugeType::Normal;
  PBScene scene;
  auto &chart = *scene.chart;
  auto &meta = chart.Meta;
  meta.KeyMode = pms ? 9 : 7;
  meta.PlayLength = 3'000'000;
  meta.TotalLength = 4'000'000;
  auto *measure = chart.Measures.front();
  auto &lines = measure->TimeLines;
  for (auto *line : lines) {
    line->Notes.resize(pms ? 9 : 8);
    line->InvisibleNotes.resize(pms ? 9 : 8);
    line->LandmineNotes.resize(pms ? 9 : 8);
  }
  auto row = [&](long long t) {
    auto *r = new bms_parser::TimeLine(pms ? 9 : 8, false);
    r->Timing = t;
    lines.push_back(r);
    return r;
  };
  replay::ReplayChartDocument doc;
  doc.timeBounds.completionSongTimeMicros = 8'000'000;
  auto key = [&](int lane, long long t, bool down,
                 replay::LogicalControlKind kind = replay::LogicalControlKind::Lane) {
    doc.playback.input.push_back({.songTimeMicros = t, .control = {.kind = kind, .lane = lane},
                                  .pressed = down});
  };
  long long inspect = 1'600'000;
  int inspectLane = 1;
  if (mine) {
    row(1'000'000)->SetNote(1, new bms_parser::Note(2));
    row(1'350'000)->SetLandmineNote(1, new bms_parser::LandmineNote(30));
    meta.TotalLandmineNotes = 1;
    ++meta.TotalNotes;
    key(1, 1'000'000, true);
    key(1, 1'500'000, false);
  } else if (hazard) {
    row(1'000'000)->SetNote(1, new bms_parser::Note(2));
    row(1'150'000)->SetNote(0, new bms_parser::Note(3));
    meta.TotalNotes += 2;
    key(0, 1'000'000, true);
    key(1, 1'000'000, true);
  } else if (scratch) {
    row(1'000'000)->SetNote(7, new bms_parser::Note(2));
    row(1'250'000)->SetNote(7, new bms_parser::Note(3));
    meta.TotalNotes += 2;
    meta.TotalScratchNotes = 2;
    inspectLane = 7;
    key(-1, 1'000'000, true, replay::LogicalControlKind::ScratchClockwise);
    key(-1, 1'250'000, true, replay::LogicalControlKind::ScratchCounterClockwise);
    key(-1, 1'300'000, false, replay::LogicalControlKind::ScratchClockwise);
    key(-1, 1'900'000, false, replay::LogicalControlKind::ScratchCounterClockwise);
  } else {
    if (normal) {
      row(1'000'000)->SetNote(1, new bms_parser::Note(2));
    } else {
      const auto type = tail ? bms_parser::LongNoteType::ChargeNote : bms_parser::LongNoteType::LongNote;
      auto *head = new bms_parser::LongNote(2, type);
      auto *end = new bms_parser::LongNote(3, type);
      head->Tail = end;
      end->Head = head;
      row(1'000'000)->SetNote(1, head);
      row(1'500'000)->SetNote(1, end);
      meta.TotalLongNotes = 1;
      if (tail) ++meta.TotalNotes;
    }
    ++meta.TotalNotes;
    if (pms && !tail) {
      key(1, 850'000, true);
      key(1, 860'000, false);
    }
    key(1, 1'000'000, true);
    key(1, hold ? 1'900'000 : tail ? 1'250'000 : 1'500'000, false);
  }
  std::ranges::sort(lines, {}, &bms_parser::TimeLine::Timing);
  scene.useProductionJudging = true;
  scene.options.ruleset = ruleset;
  scene.options.gaugeType = gauge;
  scene.options.longNoteMode = 1;
  scene.options.inputDeviceCategories = {InputDeviceCategory::Keyboard};
  scene.rulesetPolicyBuild = gameplay::buildGameplayRulesetPolicy(meta,
      {.ruleset = ruleset, .sourceRank = meta.Rank});
  require(scene.rulesetPolicyBuild.built(), "policy");
  auto &policy = *scene.rulesetPolicyBuild.policy;
  scene.state = std::make_unique<RhythmState>(&chart, false, policy.gauge);
  scene.state->configureGauge(gauge, GaugeAutoShiftMode::None);
  scene.state->isPlaying = true;
  const auto proof = captureScoreProvenanceAtPlayStart(scene.options, meta, policy);
  std::string diagnostic;
  const auto setup = replay::captureLocalReplaySetup(
      {.chart = {meta.MD5, meta.SHA256, meta.KeyMode}, .longNoteMode = 1}, proof, diagnostic);
  require(setup.has_value(), diagnostic);
  doc.playback.setup = *setup;
  require(replay::validateReplayPlayback(doc.playback, replay::ReplaySetupSource::LocalCapture,
                                         doc.timeBounds).valid(), "valid input");
  const auto zero = result_persistence::captureModernChartResult(
      "123e4567-e89b-42d3-a456-426614174000", meta, *scene.state, proof, 1,
      1'700'000'000'123LL, diagnostic);
  require(zero.has_value(), diagnostic);
  const auto derive = replay::ReplayPlaybackMaterializer::materializeForConsumers(doc, *zero, chart);
  require(derive.judgedResult.has_value(), derive.diagnostic);
  const auto replay = replay::ReplayPlaybackMaterializer::materializeForConsumers(
      doc, *derive.judgedResult, chart);
  require(replay.playable() && replay.matched(), replay.diagnostic);
  scene.options.replayData = replay.replayData;
  scene.buildReplayNoteLookup();
  scene.lanePressed[inspectLane] = false;
  auto &s = *scene.state;
  const auto &r = *replay.judgedResult;
  std::cout << test << " events";
  for (const auto &e : replay.replayData->events)
    std::cout << ' ' << e.songTimeMicros << '/' << int(e.action) << '/' << int(e.judgement)
              << '/' << e.audioLanePressed.value_or(false);
  if (pms && !tail) {
    scene.context.jukebox.time = 850'000;
    scene.processReplayEvents(850'000);
    std::cout << " bad-visual-played=" << lines.front()->Notes[1]->IsPlayed;
  }
  scene.context.jukebox.time = inspect;
  scene.processReplayEvents(inspect);
  std::cout << " held=" << scene.lanePressed[inspectLane];
  scene.context.jukebox.time = 8'000'000;
  scene.processReplayEvents(8'000'000);
  const auto hard = gaugeTypeIndex(GaugeType::Hard);
  std::cout << " EX=" << r.score.score << '/' << s.getScore()
            << " bad=" << r.score.bad << '/' << s.judgeCount[Bad]
            << " passed=" << *replay.replayData->resultPassedNotes << '/' << s.stagePassedNotes
            << " history=" << r.adoptedGaugeHistory.size() << '/' << s.gaugeHistoryFor(gauge).size()
            << " first=" << r.adoptedGaugeHistory.at(0) << '/' << s.gaugeHistoryFor(gauge).at(0)
            << " hard=" << replay.finalGaugeState->gaugeValues[hard] << '/' << s.gaugeValues[hard]
            << " ending=" << s.isEnding << std::endl;
}

int main(int, char **) {
  for (auto test : {"pms-head", "pms-tap", "pms-tail", "hold", "scratch", "mine", "hazard"})
    watch(test);
}
