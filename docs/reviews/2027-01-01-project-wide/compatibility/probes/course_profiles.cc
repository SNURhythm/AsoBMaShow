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

#include "PlayOptionUtils.h"
#include "ReplayResultStateBuilder.h"
#include "scene/CourseGameplaySessionBuilder.h"
#include "replay/CourseResultPersistence.h"
#include "replay/CourseReplayAgreement.h"
#include "replay/CourseReplayConsumer.h"
#include "repositories/SqliteRAII.h"
#include <fstream>

static int query(const std::filesystem::path &path, const std::string &sql) {
  sqlite3 *raw = nullptr;
  require(sqlite3_open_v2(path.string().c_str(), &raw, SQLITE_OPEN_READONLY, nullptr) == SQLITE_OK,
          "open synthetic database");
  SqliteConnectionHandle db(raw);
  SqliteStatementHandle stmt;
  require(prepareSqliteStatement(db.get(), sql, stmt) == SQLITE_OK, "prepare query");
  require(sqlite3_step(stmt.get()) == SQLITE_ROW, "read query");
  return sqlite3_column_int(stmt.get(), 0);
}

namespace fs = std::filesystem;

struct Pair {
  int first, second;
  GameplayRuleset rules;
  const char *constraints;
  bool named = false;
};

static void capture(const Pair &pair, const std::vector<fs::path> &paths, bool candidate) {
  auto ruleset = pair.rules;
  std::string constraints = pair.constraints;
  CourseGameplaySessionRequest request;
  request.courseId = 1;
  request.courseName = "Two charts";
  request.courseKey = "course:v1:" + std::string(64, 'b');
  request.constraintJson = constraints;
  request.selections.ruleset = ruleset;
  request.selections.longNoteMode = "LN";
  request.records.resize(2);
  auto session = buildCourseGameplaySession(std::move(request));
  std::atomic_bool cancelled{false};
  for (int i = 0; i < 2; ++i) {
    const int keys = i ? pair.second : pair.first;
    std::ofstream(paths[i]) << "#TITLE Probe " << i << "\n#BPM 120\n#RANK 2\n#TOTAL 200\n"
                            << "#LNMODE 1\n#WAV01 a.wav\n#00111:0101\n"
                            << (keys == 7 ? "#00138:01\n" : "");
    auto parsed = play_options::parseChart(paths[i], cancelled, "course profile");
    require(parsed && parsed->Meta.KeyMode == keys && parsed->Meta.TotalNotes == 2, "key mode");
    PBScene scene;
    scene.chart = parsed.get();
    auto &meta = scene.chart->Meta;
    scene.state = std::make_unique<RhythmState>(scene.chart, false);
    scene.state->isPlaying = true;
    session->currentIndex = i;
    session->entries[i].meta = meta;
    auto &start = scene.options;
    start.courseSession = session;
    start.ruleset = session->ruleset;
    start.gaugeType = session->gaugeType;
    start.gaugeProfile = session->gaugeProfile;
    start.longNoteMode = session->longNoteMode;
    start.inputDeviceCategories = {InputDeviceCategory::Keyboard};
    auto policy = buildGameplayRulesetPolicyAtPlayStart(start, *scene.chart,
        AppSettings::NotePriorityMode::Lowest);
    require(policy.built(), policy.diagnostic);
    const auto &rules = *policy.policy;
    scene.attemptProvenance = captureScoreProvenanceAtPlayStart(start, meta, rules);
    auto def = gameplay::buildGameplayDefinition(*scene.chart, 1);
    gameplay::GameplaySimulation sim(def,
        {.judge = rules.judge, .gaugeRules = rules.gauge,
         .attempt = {.initialGaugeType = start.gaugeType,
                     .gaugeProfile = start.gaugeProfile,
                     .carriedGauge = session->carriedGauge, .carriedCombo = session->carriedCombo,
                     .carriedMaxCombo = session->maxCombo}});
    scene.courseStageInitialGauge = sim.scoreState().gaugeSnapshot();
    PBScene::CompletedModernReplayCapture capture;
    capture.acceptedInput.emplace();
    capture.timeBounds.completionSongTimeMicros = 8'000'000;
    for (const auto t : {2'000'000LL, 3'000'000LL}) {
      sim.applyPressAt(0, 0, {.songTimeMicros = t});
      sim.applyReleaseAt(0, {.songTimeMicros = t + 20'000});
      capture.acceptedInput->push_back({.songTimeMicros = t, .control = {.lane = 0}, .pressed = true});
      capture.acceptedInput->push_back({.songTimeMicros = t + 20'000, .control = {.lane = 0}});
    }
    sim.advanceTo(8'000'000, 8'000'000);
    static_cast<GameplayScoreState &>(*scene.state) = sim.scoreState();
    require(scene.state->getScore() == 4, "all notes hit");
    scene.recordModernCourseStage(capture);
    require(session->modernCourseStageResults.size() == i + 1, session->modernCourseDiagnostic);
    if (i == 0) require(session->recordRestMicrosAfterCurrentStage(1'000'000), "stage rest");
  }
  std::string diagnostic;
  auto result = result_persistence::captureModernCourseResult({
      .attemptId = session->modernCourseAttemptId, .courseKey = session->courseKey,
      .legacyCourseId = session->courseId, .courseName = session->courseName,
      .constraintJson = session->constraintJson, .requestedPlayOption = session->requestedPlayOption,
      .initialGaugeType = session->gaugeType, .gaugeProfile = session->gaugeProfile,
      .gaugeAutoShift = session->gaugeAutoShift,
      .gaugeAutoShiftLowerBound = session->gaugeAutoShiftLowerBound,
      .longNoteMode = session->longNoteMode,
      .clearType = session->modernCourseStageResults.back().score.clearType,
      .stages = session->modernCourseStageResults,
      .entryFacts = {{.totalNotes = 2, .playLengthMicros = 3'000'000},
                     {.totalNotes = 2, .playLengthMicros = 3'000'000}},
      .playedAtUnixMillis = 1'700'000'000'123LL}, diagnostic);
  require(result.has_value(), diagnostic);
  const auto captured = replay::captureCourseReplayAttempt({
      .result = *result, .stages = session->modernCourseReplayStages,
      .constraints = {.beatorajaConstraintIds = beatorajaCourseConstraintIdsFromJson(constraints),
                      .longNoteMode = session->longNoteMode}}, diagnostic);
  require(captured.has_value(), diagnostic);
  if (captured->replay) {
    const auto &doc = *captured->replay;
    const auto &fact = captured->result;
    require(replay::compareCourseReplayToResult(doc, fact).agrees() == (candidate || pair.named),
            "shared setup comparison");
    auto wrong = doc;
    wrong.playback.stages[1].setup.gaugeProfile = GaugeProfile::Course24Keys;
    require(!replay::compareCourseReplayToResult(wrong, fact).agrees(), "stage must agree");
    auto explicitOther = fact;
    explicitOther.gaugeProfile = GaugeProfile::Course24Keys;
    require(!replay::compareCourseReplayToResult(doc, explicitOther).agrees(), "explicit constraint");
    if (!pair.named) {
      auto otherConstraint = fact;
      otherConstraint.constraintJson = R"(["gauge_24k"])";
      require(!replay::compareCourseReplayToResult(doc, otherConstraint).agrees(), "constraint JSON");
    }
  }
  ReplayRepository replays("replay.db");
  ScoreRepository scores("score.db");
  require(replays.EnsureSchema() && scores.EnsureSchema(), "prepare schemas");
  const auto persisted = replay::CourseResultPersistence(scores, replays).persist(*captured);
  require(persisted.saved(), persisted.diagnostic);
  if (persisted.replayAttached != (candidate || pair.named))
    throw std::runtime_error("attach: " + persisted.diagnostic + " " + session->modernCourseDiagnostic);
  std::ofstream("attempt.txt") << session->modernCourseAttemptId << '\n' << result->resultFingerprint;
}

static void inspect(const Pair &pair, const std::vector<fs::path> &paths, bool attached, bool readable) {
  std::string attempt, fingerprint;
  std::ifstream("attempt.txt") >> attempt >> fingerprint;
  require(!attempt.empty() && !fingerprint.empty(), "attempt id and fingerprint");
  ReplayRepository replays("replay.db");
  require(replays.EnsureSchema(), "reopen synthetic profile");
  auto before = replays.LoadModernCourseResultByAttempt(attempt);
  require(before.record && before.record->result.resultFingerprint == fingerprint &&
          before.record->result.finalScore == 8, "saved course facts");
  std::atomic_bool cancelled{false};
  auto watch = replay::makeRuntimeCourseReplayConsumer(replays).load(*before.record, paths, cancelled);
  const auto diagnostic = watch.diagnostic;
  require(watch.ready() == readable, "unexpected replay availability");
  std::cout << gameplayRulesetId(pair.rules) << " " << pair.first << "/" << pair.second << " "
            << pair.constraints << " attached=" << attached << " ready=" << watch.ready()
            << " saved=" << before.record->result.finalScore;
  if (watch.ready()) {
    const auto &progress = *watch.continuation;
    std::cout << " judged=" << progress.score << " combo=" << progress.combo
              << " stale=" << watch.replayData->staleResult
              << " requested=" << int(before.record->result.gaugeProfile)
              << " session=" << int(watch.replayData->gaugeProfile);
    require(progress.complete() && progress.score == 8 && progress.combo == 4 &&
            progress.restMicrosAfterStage == std::vector<std::int64_t>{1'000'000, 0}, "course carry");
    require(!watch.replayData->staleResult, "unexpected difference in rejudged course");
    int wrongExport = 0;
    for (size_t i = 0; i < watch.charts.size(); ++i) {
      auto &stage = watch.replayData->stages[i].replay;
      const auto &actual = watch.materializedStages[i].initialGaugeState;
      // Same inputs as the exporter's per-stage initial gauge calculation.
      auto shared = replay_result::BuildInitialGaugeState(
          *watch.charts[i], stage, watch.replayData->gaugeProfile, i ? &actual : nullptr);
      auto individual = replay_result::BuildInitialGaugeState(
          *watch.charts[i], stage, actual.gaugeProfile, i ? &actual : nullptr);
      wrongExport += shared.gaugeProfile != actual.gaugeProfile;
      require(individual.gaugeProfile == actual.gaugeProfile &&
              individual.currentGauge == actual.currentGauge, "stage export profile");
    }
    std::cout << " export-shared-drift=" << wrongExport << " export-stage-drift=0";
    const auto data = watch.replayData;
    auto session = replay::makeCourseReplayLaunchSession(std::move(watch), replay::CourseReplayLaunchMode::Watch);
    auto retry = replay::makeCourseReplayLaunchSession(
        replay::makeRuntimeCourseReplayConsumer(replays).load(*before.record, paths, cancelled),
        replay::CourseReplayLaunchMode::RetrySame);
    require(session && retry && session->courseReplayPlayback && !retry->courseReplayPlayback,
            "launch sessions");
    for (size_t i = 0; i < data->stages.size(); ++i) {
      const auto &stage = data->stages[i].replay;
      const auto expected = before.record->result.stages[i].score.provenance.gaugeProfile;
      session->currentIndex = retry->currentIndex = i;
      const auto play = makeCourseReplayStageStartOptions(session, std::make_shared<ReplayData>(stage));
      const auto again = makeCourseRetrySameStageStartOptions(retry, stage);
      require(play.gaugeProfile == expected && again.gaugeProfile == expected &&
              play.replayData && !again.replayData, "stage launch options");
    }
    std::cout << " watch-retry-options=ok";
  } else {
    require(!readable && watch.context.state == (attached
                ? replay::CourseReplayContextState::SharedFactsMismatch
                : replay::CourseReplayContextState::ReplayNotAttached), "replay unavailable reason");
  }
  if (!diagnostic.empty()) std::cout << " [" << diagnostic << "]";
  std::cout << std::endl;
  const auto after = replays.LoadModernCourseResultByAttempt(attempt);
  require(after.record == before.record, "read changed stored result or reference");
  require(query("score.db", "SELECT count(*) FROM course_scores WHERE score=8") == 1 &&
          query("replay.db", "SELECT count(*) FROM modern_replay_files") == int(attached),
          "score or reference count changed");
}

int main(int argc, char **argv) {
  if (argc != 3) return 2;
  const bool candidateWriter = std::string_view(argv[1]) == "candidate";
  const bool candidateReader = std::string_view(argv[2]) == "candidate";
  const auto root = fs::current_path();
  using enum GameplayRuleset;
  int index = 0;
  for (const auto &pair : std::vector<Pair>{
           {7, 7, Beatoraja, "[]"}, {7, 5, Beatoraja, "[]"}, {7, 9, Beatoraja, "[]"},
           {5, 7, Beatoraja, "[]"}, {9, 7, Beatoraja, "[]"}, {7, 7, Beatoraja, R"(["ln"])"},
           {7, 9, Beatoraja, R"(["gauge_7k"])", true}, {7, 7, Beatoraja, R"(["gauge_7k"])", true},
           {7, 7, LR2, "[]"}, {7, 9, LR2, "[]"}, {7, 7, LR2, R"(["gauge_lr2"])", true}}) {
    const auto tmp = root / std::to_string(index++);
    const bool writing = candidateReader == candidateWriter;
    if (writing) require(fs::create_directory(tmp), "fresh synthetic profile");
    fs::current_path(tmp);
    const std::vector<fs::path> paths{tmp / (pair.first == 9 ? "first.pms" : "first.bms"),
                                      tmp / (pair.second == 9 ? "second.pms" : "second.bms")};
    if (writing) capture(pair, paths, candidateWriter);
    inspect(pair, paths, pair.named || candidateWriter, pair.named || (candidateWriter && candidateReader));
    fs::current_path(root);
  }
}
