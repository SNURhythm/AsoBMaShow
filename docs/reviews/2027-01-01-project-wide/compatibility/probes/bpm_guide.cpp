// Replay the same BRD under two in-memory interpretations of first-beat BPM.
// No byte in the fixture or generated parser changes between the two reads.
#include "PlayOptionUtils.h"
#include "replay/ReplayPlaybackMaterializer.h"
#include "replay/ReplaySetupProvenance.h"
#include "scene/play/GamePlayStartOptions.h"
#include "scene/play/GameplaySimulation.h"
#include "scene/play/RhythmState.h"
#include <fstream>
#include <iostream>
#include <stdexcept>

static void check(bool variable, const std::string &option) {
  const auto path = std::filesystem::current_path() / (variable ? "change.bms" : "constant.bms");
  std::ofstream(path) << "#TITLE Guide\n#RANK 2\n#TOTAL 200\n#LNMODE 1\n#WAV01 tick.wav\n#00003:78\n"
                      << "#00111:0101\n#00211:0101\n#00311:01\n"
                      << (variable ? "#00203:B4\n" : "");
  std::atomic_bool cancelled{false};
  auto chart = play_options::parseChart(path, cancelled, "guide");
  if (!chart || chart->Meta.TotalNotes != 5 || chart->Meta.MinBpm != 0 ||
      chart->Meta.MaxBpm != (variable ? 180 : 120))
    throw std::runtime_error("unexpected initial BPM range");
  auto &meta = chart->Meta;
  const auto low = meta.MinBpm;
  const auto high = meta.MaxBpm;
  const auto hash = meta.SHA256;
  StartOptions start;
  start.ruleset = GameplayRuleset::LR2;
  start.longNoteMode = 1;
  start.inputDeviceCategories = {InputDeviceCategory::Keyboard};
  start.assistOption = option;
  const auto rules = buildGameplayRulesetPolicyAtPlayStart(
      start, *chart, AppSettings::NotePriorityMode::Lowest);
  if (!rules.built()) throw std::runtime_error(rules.diagnostic);
  const auto proof = captureScoreProvenanceAtPlayStart(start, meta, *rules.policy);
  const auto definition = gameplay::buildGameplayDefinition(*chart, 1);
  const auto mark = clear_policy::assistClearMarkRequired(option, low, high, start.playback);
  gameplay::GameplaySimulation sim(
      definition, {.judge = rules.policy->judge, .gaugeRules = rules.policy->gauge,
                   .attempt = {.lightAssistClearMark = mark == AssistClearMark::LightAssistedEasy}});
  std::string diagnostic;
  auto setup = replay::captureLocalReplaySetup(
      {.chart = {meta.MD5, meta.SHA256, meta.KeyMode}, .longNoteMode = 1}, proof, diagnostic);
  if (!setup) throw std::runtime_error(diagnostic);
  replay::ReplayChartDocument doc;
  doc.playback.setup = *setup;
  doc.timeBounds.completionSongTimeMicros = 14'000'000;
  // Leave a miss at the end to measure the normal gauge lamp without a full combo.
  for (size_t i = 0; i < 4; ++i) {
    const auto t = definition.note(definition.chronologicalNotes()[i]).timingMicros;
    sim.applyPressAt(0, 0, {.songTimeMicros = t});
    sim.applyReleaseAt(0, {.songTimeMicros = t + 10'000});
    doc.playback.input.push_back({.songTimeMicros = t, .control = {.lane = 0}, .pressed = true});
    doc.playback.input.push_back({.songTimeMicros = t + 10'000, .control = {.lane = 0}});
  }
  sim.advanceTo(14'000'000, 14'000'000);
  RhythmState state(chart.get(), false, start.ruleset);
  static_cast<GameplayScoreState &>(state) = sim.scoreState();
  const auto saved = result_persistence::captureModernChartResult(
      "123e4567-e89b-42d3-a456-426614174000", meta, state, proof, 1, 1'700'000'000'123LL, diagnostic);
  if (!saved) throw std::runtime_error(diagnostic);
  const replay::BeatorajaReplayCodec codec;
  const auto raw = codec.encodeChart(doc, saved->playedAtUnixMillis, diagnostic);
  if (!raw) throw std::runtime_error(diagnostic);
  auto read = codec.decode(*raw, {.stageKeyModes = {meta.KeyMode}});
  if (!read.chart || *read.chart != doc) throw std::runtime_error(read.diagnostic);
  const auto interpret = [&] {
    auto o = replay::ReplayPlaybackMaterializer::materializeForConsumers(*read.chart, *saved, *chart);
    if (!o.playable() || !o.judgedResult) throw std::runtime_error(o.diagnostic);
    return o;
  };
  const auto original = interpret();
  meta.MinBpm = 120;
  const auto changed = interpret();
  const auto next = captureScoreProvenanceAtPlayStart(start, meta, *rules.policy);
  meta.MinBpm = low;
  const auto preserved = interpret();
  const auto eligibility = [](const ScoreProvenance &p) {
    return p.eligibility == ScoreEligibility::Verified ? "verified" :
           p.eligibility == ScoreEligibility::Modified ? "modified" : "other";
  };
  std::cout << "BPM " << low << "-" << high << " -> 120-" << high << " option=" << option
            << " EX=" << saved->score.score << "->" << changed.judgedResult->score.score
            << " lamp=" << saved->score.clearType << "->" << changed.judgedResult->score.clearType
            << " eligibility=" << eligibility(proof) << "->" << eligibility(next)
            << " exact=" << original.matched() << "/" << changed.matched() << "/" << preserved.matched()
            << std::endl;
  const bool drift = !variable && option == assist_options::kBpmGuide;
  if (!original.matched() || !preserved.matched() || changed.matched() == drift ||
      (proof.eligibility != next.eligibility) != drift ||
      hash != meta.SHA256 || *read.chart != doc ||
      result_persistence::modernResultFingerprint(*saved) != saved->resultFingerprint)
    throw std::runtime_error("review timing and assist behavior");
}

int main() {
  for (const bool variable : {false, true})
    for (const auto *option : {assist_options::kOff, assist_options::kBpmGuide, assist_options::kDragBpmGuide})
      check(variable, option);
}
