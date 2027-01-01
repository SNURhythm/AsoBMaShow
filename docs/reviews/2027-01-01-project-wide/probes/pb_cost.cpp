#include "CourseConstraintUtils.h"
#include "PlayOptionUtils.h"
#include "replay/CourseReplayConsumer.h"
#include "replay/CourseResultPersistence.h"
#include "replay/ReplaySetupProvenance.h"
#include "scene/play/GamePlayStartOptions.h"
#include "scene/play/GameplaySimulation.h"
#include "scene/play/PlayfieldVisualState.h"
#include "scene/play/ReplayKeysoundSchedule.h"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

int main(int, char **) {
  using namespace replay;
  std::atomic_bool cancelled = false;
  std::string error;
  const auto now = std::filesystem::current_path() / "stage.bms";
  if (std::filesystem::exists(now)) return 1;
  {
    std::ofstream file(now);
    file << "#TITLE Stage\n#RANK 2\n#TOTAL 400\n#BPM 150\n#WAV01 synth.wav\n";
    for (int bar = 1; bar <= 125; ++bar)
      file << '#' << std::setfill('0') << std::setw(3) << bar << "11:01010101010101010101010101010101\n";
  }
  auto chart = play_options::parseChart(now, cancelled);
  if (!chart || chart->Meta.TotalNotes != 2000) return 2;
  auto &meta = chart->Meta;
  StartOptions start{.longNoteMode = 1,
                     .inputDeviceCategories = {InputDeviceCategory::Keyboard, InputDeviceCategory::Touch}};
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
      {.judge = policy.policy->judge, .gaugeRules = policy.policy->gauge,
       .attempt = {.replayCapacity = 8000, .automaticResultCapacity = 8000, .gaugeHistoryCapacity = 8000}});
  const auto end = meta.PlayLength + 5'000'000;
  ReplayCourseDocument document;
  document.playback.stages.push_back({.setup = *setup});
  auto &stream = document.playback.stages.front();
  document.playback.restMicrosAfterStage.push_back(0);
  document.timeBounds.push_back({.completionSongTimeMicros = end});
  for (const auto *measure : chart->Measures) {
    for (const auto *line : measure->TimeLines) {
      if (line->Notes.empty() || line->Notes[0] == nullptr) continue;
      const auto t = line->Timing;
      live.applyPressAt(0, 0, {.songTimeMicros = t});
      live.applyReleaseAt(0, {.songTimeMicros = t + 40'000});
      stream.input.push_back({.songTimeMicros = t, .control = {.lane = 0}, .pressed = true});
      stream.input.push_back({.songTimeMicros = t + 40'000, .control = {.lane = 0}, .pressed = false});
    }
  }
  for (int i = 0; i < 25000; ++i) {
    const auto action = i == 0 ? replay::ReplayTouchAction::Down
                               : i == 24999 ? replay::ReplayTouchAction::Up : replay::ReplayTouchAction::Move;
    for (int finger = 0; finger < 4; ++finger) {
      stream.touchSamples.push_back({.action = action, .fingerId = finger + 1,
          .songTimeMicros = 8'000LL * i, .x = 0.2f * (finger + 1), .y = 0.25f + (i % 20) * 0.003f});
    }
  }
  if (!validateReplayPlayback(stream, ReplaySetupSource::LocalCapture, document.timeBounds.front()).valid())
    return 3;
  live.advanceTo(end, end);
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
      .entryFacts = {{.totalNotes = meta.TotalNotes, .playLengthMicros = meta.PlayLength}},
      .playedAtUnixMillis = 1'700'000'000'123LL}, error);
  if (!saved) throw std::runtime_error(error);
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
  const auto loaded = replays.LoadModernCourseResultByAttempt(saved->attemptId);
  if (!loaded.record) throw std::runtime_error(loaded.diagnostic);
  auto consumer = makeRuntimeCourseReplayConsumer(replays);
  auto outcome = consumer.load(*loaded.record, {now}, cancelled);
  if (!outcome.ready()) throw std::runtime_error(outcome.diagnostic);
  auto session = makeCourseReplayLaunchSession(std::move(outcome), CourseReplayLaunchMode::RetrySame);
  const auto *data = session->courseRetrySameStageSetup(0);
  if (!data || data->staleResult || data->events.empty() || data->audioUpdates.empty()) return 4;
  const auto option = makeCourseRetrySameStageStartOptions(session, *data);
  const auto &audio = data->audioUpdates;
  const auto full = resolveReplayKeysounds(definition, data->events, {}, {}, start.ruleset, audio);
  const auto single = resolveReplayKeysounds(definition, data->events, {}, {}, start.ruleset,
                                              std::span(audio).first(1));
  const auto same = std::ranges::equal(full, single, [](const auto &a, const auto &b) {
    return a.songTimeMicros == b.songTimeMicros && a.wav == b.wav && a.voiceId == b.voiceId &&
        a.setVoiceGain == b.setVoiceGain && a.gain == b.gain;
  });
  auto bytes = [](const auto &values) { return values.size() * sizeof(values.front()); };
  PlayfieldVisualStateStore disabled;
  disabled.setConfiguration({.touchVisualizationEnabled = false});
  disabled.setReplayTouchSamples(data->touchSamples);
  const auto frame = disabled.captureForPresentation({.replayTouchTimeMicros = 100'000'000});
  std::cout << "display=" << frame.configuration.touchVisualizationEnabled
            << " positions=" << frame.touches.size()
            << " sorted=" << std::ranges::is_sorted(data->touchSamples, {}, &::ReplayTouchSample::songTimeMicros)
            << '\n';
  std::cout << "score=" << data->finalScore << " edges=" << stream.input.size()
            << " audio=" << audio.size() << " no-op="
            << std::ranges::count_if(audio, [](const auto &a) { return a.lane < 0; })
            << " used=" << bytes(audio) << " reserved=" << audio.capacity() * sizeof(audio.front())
            << " sounds=" << full.size() << " same=" << same << '\n'
            << "retry events=" << data->events.size() << '/' << bytes(data->events)
            << " touches=" << data->touchSamples.size() << '/' << bytes(data->touchSamples)
            << " total=" << bytes(audio) + bytes(data->events) + bytes(data->touchSamples)
            << " option-has-replay=" << bool(option.replayData) << '\n';
}
