#include "CourseConstraintUtils.h"
#include "PlayOptionUtils.h"
#include "replay/CourseReplayConsumer.h"
#include "replay/CourseResultPersistence.h"
#include "replay/ReplaySetupProvenance.h"
#include "scene/play/GamePlayStartOptions.h"
#include "scene/play/GameplaySimulation.h"

#include <fstream>
#include <iostream>
#include <stdexcept>

int main(int, char **) {
  using namespace replay;
  std::atomic_bool cancelled = false;
  std::string error;
  const auto old = std::filesystem::current_path() / "before.bms";
  const auto now = std::filesystem::current_path() / "moved.bms";
  if (std::filesystem::exists(old) || std::filesystem::exists(now)) return 1;
  std::ofstream(old) << "#TITLE Stage\n#RANK 2\n#TOTAL 200\n#BPM 120\n#00111:01\n";
  auto chart = play_options::parseChart(old, cancelled);
  if (!chart || chart->Meta.TotalNotes != 1) return 2;
  auto &meta = chart->Meta;
  StartOptions start{.longNoteMode = 1, .inputDeviceCategories = {InputDeviceCategory::Keyboard}};
  start.ruleset = GameplayRuleset::LR2;
  start.gaugeProfile = GaugeProfile::CourseLR2;
  auto policy = gameplay::buildGameplayRulesetPolicy(meta,
      {.ruleset = start.ruleset, .gaugeProfile = start.gaugeProfile, .sourceRank = meta.Rank});
  if (!policy.built()) throw std::runtime_error(policy.diagnostic);
  const auto proof = captureScoreProvenanceAtPlayStart(start, meta, *policy.policy);
  const auto setup = captureLocalReplaySetup(
      {.chart = {meta.MD5, meta.SHA256, meta.KeyMode}, .longNoteMode = 1}, proof, error);
  if (!setup) throw std::runtime_error(error);
  auto definition = gameplay::buildGameplayDefinition(*chart, 1);
  gameplay::GameplaySimulation live(definition,
      {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge});
  live.applyPressAt(0, 0, {.songTimeMicros = 2'000'000});
  live.applyReleaseAt(0, {.songTimeMicros = 2'010'000});
  live.advanceTo(7'000'000, 7'000'000);
  RhythmState state(chart.get(), false, start.ruleset);
  static_cast<GameplayScoreState &>(state) = live.scoreState();
  auto stage = result_persistence::captureModernCourseStageResult(0, meta, state, proof, 0, error);
  if (!stage) throw std::runtime_error(error);
  auto saved = result_persistence::captureModernCourseResult({
      .attemptId = "123e4567-e89b-42d3-a456-426614174000",
      .courseKey = "course:v1:" + std::string(64, 'a'), .legacyCourseId = 42,
      .courseName = "Test", .constraintJson = R"(["gauge_lr2"])", .requestedPlayOption = "NORMAL",
      .assistOption = "OFF", .initialGaugeType = proof.gaugeType, .gaugeProfile = proof.gaugeProfile,
      .gaugeAutoShift = proof.gaugeAutoShift, .gaugeAutoShiftLowerBound = proof.gaugeAutoShiftLowerBound,
      .longNoteMode = 1, .clearType = stage->score.clearType, .stages = {*stage},
      .entryFacts = {{.totalNotes = 1, .playLengthMicros = meta.PlayLength}},
      .playedAtUnixMillis = 1'700'000'000'123LL}, error);
  if (!saved) throw std::runtime_error(error);
  ReplayCourseDocument document;
  document.playback.stages.push_back({.setup = *setup, .input = {
      {.songTimeMicros = 2'000'000, .control = {.lane = 0}, .pressed = true},
      {.songTimeMicros = 2'010'000, .control = {.lane = 0}, .pressed = false}}});
  document.playback.restMicrosAfterStage.push_back(0);
  document.timeBounds.push_back({.completionSongTimeMicros = 7'000'000});
  const auto attempt = captureCourseReplayAttempt({
      .result = *saved,
      .stages = {{.playback = document.playback.stages.front(), .timeBounds = document.timeBounds.front()}},
      .constraints = {.beatorajaConstraintIds = beatorajaCourseConstraintIdsFromJson(saved->constraintJson),
                      .longNoteMode = saved->longNoteMode}}, error);
  if (!attempt || !attempt->replay) throw std::runtime_error(error);
  const auto dir = std::filesystem::current_path() / "synthetic";
  if (!std::filesystem::create_directory(dir)) return 5;
  ReplayRepository replays(dir / "replay.db");
  ScoreRepository scores(dir / "score.db");
  if (!replays.EnsureSchema() || !scores.EnsureSchema()) return 6;
  const auto stored = CourseResultPersistence(scores, replays).persist(*attempt);
  if (!stored.saved() || !stored.replayAttached) throw std::runtime_error(stored.diagnostic);
  std::filesystem::rename(old, now);
  const auto loaded = replays.LoadModernCourseResultByAttempt(saved->attemptId);
  if (!loaded.record) throw std::runtime_error(loaded.diagnostic);
  auto consumer = makeRuntimeCourseReplayConsumer(replays);
  auto outcome = consumer.load(*loaded.record, {now}, cancelled);
  if (!outcome.ready()) throw std::runtime_error(outcome.diagnostic);
  auto session = makeCourseReplayLaunchSession(std::move(outcome), CourseReplayLaunchMode::Watch);
  const auto first = session->takePreparedCourseChart(0);
  const auto replay = session->currentCourseReplayStageReplay();
  if (!first || !replay || session->takePreparedCourseChart(0)) return 3;
  std::cout << "first=" << first->Meta.BmsPath.filename()
            << " stale=" << replay->staleResult << " replay=" << replay->chartMeta.BmsPath.filename()
            << " selected=" << bool(play_options::prepareReplayChart(now, *replay, cancelled))
            << " restart=" << bool(play_options::prepareReplayChart(replay->chartMeta.BmsPath, *replay, cancelled))
            << '\n';
  std::ofstream(old) << "#TITLE Other\n#RANK 2\n#TOTAL 200\n#BPM 120\n#00112:01\n";
  auto other = play_options::prepareReplayChart(replay->chartMeta.BmsPath, *replay, cancelled);
  if (!other) return 4;
  const auto options = makeCourseReplayStageStartOptions(session, replay);
  std::cout << "replacement-policy=" << buildGameplayRulesetPolicyAtPlayStart(
      options, *other, AppSettings::NotePriorityMode::Lowest).built() << '\n';
}
