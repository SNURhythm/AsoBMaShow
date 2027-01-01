#include "bms_parser.hpp"
#include "ChartPlayability.h"
#include "scene/play/RealtimeGameplayWorker.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <thread>

using namespace gameplay;
using namespace bms_parser;
using namespace std::chrono_literals;
using Clock = std::atomic<std::int64_t>;

static TimeLine *add(Measure *m, long long time, Note *n) {
  auto *r = new TimeLine(8, false);
  r->Timing = time;
  m->TimeLines.push_back(r);
  r->SetNote(1, n);
  return r;
}

static void practiceBoundary(GameplayRuleset ruleset, bool outsideInput) {
  Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = 2;
  chart.Meta.LnMode = 3;
  chart.Meta.HasTotal = true;
  chart.Meta.Total = 40;
  auto *m = new Measure();
  chart.Measures.push_back(m);
  auto *head = new LongNote(1, LongNoteType::HellChargeNote);
  auto *tail = new LongNote(2, LongNoteType::HellChargeNote);
  head->Tail = tail;
  tail->Head = head;
  add(m, 1'000'000, head);
  add(m, 2'000'000, tail);
  constexpr long long end = 1'200'000;
  Clock time{1'000'000};
  RealtimeGameplayWorkerConfig config{
      .simulation = {.judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(ruleset, 2)),
                     .allowedNoteRange = GameplayTimeRange{500'000, end}},
      .clock = {.context = &time, .mapSteadyToSong = [](void *, std::int64_t t) {
                  return std::optional<std::int64_t>(t);
                }, .currentSongTime = [](void *ctx) -> std::optional<std::int64_t> {
                  return static_cast<Clock *>(ctx)->load();
                }},
      .inputTriggeredKeysounds = false,
      .practiceCompletionSongTimeMicros = end};
  auto worker = std::make_unique<RealtimeGameplayWorker>(buildGameplayDefinition(chart, 3), config);
  const auto press = [&](int lane, long long stamp) {
    if (!worker->enqueueInput({.type = RealtimeGameplayInputType::Press, .lane = lane,
                                .compensateLane = lane, .steadyTimestampMicros = stamp}))
      throw std::runtime_error("press");
  };
  press(1, 1'000'000);
  if (!worker->start()) throw std::runtime_error("start");
  for (int i = 0; i < 2000 && worker->acquireLatestSnapshot()->attempt.score == 0; ++i)
    std::this_thread::sleep_for(1ms);
  if (!worker->suspend()) throw std::runtime_error("suspend");
  time.store(end - 1);
  press(3, end - 1);
  if (!worker->resume()) throw std::runtime_error("resume before end");
  for (int i = 0; i < 2000 && !worker->acquireLatestSnapshot()->lanePressed.at(3); ++i)
    std::this_thread::sleep_for(1ms);
  if (!worker->acquireLatestSnapshot()->lanePressed.at(3) || !worker->suspend())
    throw std::runtime_error("boundary");
  time.store(end + 1);
  if (outsideInput) press(2, end + 1);
  if (!worker->resume()) throw std::runtime_error("resume");
  for (int i = 0; i < 2000 &&
        worker->acquireLatestSnapshot()->terminalReason == GameplayTerminalReason::None; ++i)
    std::this_thread::sleep_for(1ms);
  worker->stop();
  const auto result = worker->acquireLatestSnapshot();
  if (!result || result->terminalReason != GameplayTerminalReason::PracticeComplete)
    throw std::runtime_error("not complete");
  std::cout << gameplayRulesetLabel(ruleset) << " outside=" << outsideInput
            << " EX=" << result->attempt.score << " gauge=" << result->attempt.gauge;
  for (const auto &event : worker->copyReplayEventsWhileQuiescent())
    if (event.action == GameplayReplayAction::Gauge) std::cout << " tick=" << event.songTimeMicros;
  std::cout << '\n';
}

static void prefix(std::size_t n) {
  Chart chart;
  chart.Meta.KeyMode = 7;
  chart.Meta.TotalNotes = n + 1;
  auto *m = new Measure();
  chart.Measures.push_back(m);
  for (std::size_t i = 0; i < n; ++i) add(m, 50'000 * i, new Note(1));
  const long long start = 50'000 * n + 1'000'000;
  add(m, start + 50'000, new Note(2));
  const auto definition = buildGameplayDefinition(chart, 1);
  for (auto ruleset : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    GameplaySimulation simulation(definition, {
        .judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(ruleset, 2)),
        .allowedNoteRange = GameplayTimeRange{start, start + 1'000'000}});
    simulation.advanceTo(start, start);
    const auto scan = simulation.lastAdvanceStats().notesExamined;
    const auto id = simulation.previewPressSoundNote(1, 1, {.songTimeMicros = start + 50'000});
    if (id != n) throw std::runtime_error("preview");
    const auto search = simulation.lastSearchStats().notesExamined;
    simulation.pressLane(1, {.songTimeMicros = start + 50'000});
    std::cout << gameplayRulesetLabel(ruleset) << " prefix=" << n << " advance=" << scan
              << " preview=" << search << " press=" << simulation.lastSearchStats().notesExamined
              << " EX=" << simulation.snapshot().score << '\n';
  }
  const auto judge = CompiledGameplayJudge::from(compileGameplayJudgeRules(GameplayRuleset::LR2, 2));
  std::size_t lookups = 0;
  std::vector<NoteId> copy(definition.chronologicalNotes().begin(), definition.chronologicalNotes().end());
  std::ranges::stable_sort(copy, {}, [&](NoteId id) {
    ++lookups;
    const auto &note = definition.note(id);
    return note.timingMicros + judge.automaticPoorLateMicros(
        note.scratchLane ? NoteJudgeRole::Scratch : NoteJudgeRole::Normal);
  });
  if (!std::ranges::equal(copy, definition.chronologicalNotes())) throw std::runtime_error("order");
  std::cout << "late POOR sort projection calls=" << lookups << '\n';
  std::vector<double> timings;
  for (int run = 0; run < 11; ++run) {
    const auto t = std::chrono::steady_clock::now();
    auto rows = chart_playability::noteIdentities(chart);
    const auto micros = std::chrono::duration<double, std::micro>(
        std::chrono::steady_clock::now() - t).count();
    if (rows.notes.size() != n + 1) throw std::runtime_error("identities");
    timings.push_back(micros);
  }
  std::ranges::sort(timings);
  std::cout << "identities=" << n + 1 << " median_us=" << timings[5] << '\n';
}

int main() {
  for (auto rule : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    practiceBoundary(rule, false);
    practiceBoundary(rule, true);
  }
  for (std::size_t count : {100, 1'000, 10'000, 50'000}) prefix(count);
}
