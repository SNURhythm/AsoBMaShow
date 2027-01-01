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

#include "scene/CourseGameplaySessionBuilder.h"
#include "replay/CourseResultPersistence.h"
#include "replay/CourseReplayAgreement.h"
#include "replay/CourseReplayContext.h"
#include "repositories/SqliteRAII.h"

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

static void check(int secondMode, GameplayRuleset ruleset, std::string constraints) {
  CourseGameplaySessionRequest request;
  request.courseId = 1;
  request.courseName = "Two charts";
  request.courseKey = "course:v1:" + std::string(64, 'b');
  request.constraintJson = constraints;
  request.selections.ruleset = ruleset;
  request.selections.longNoteMode = "LN";
  request.records.resize(2);
  auto session = buildCourseGameplaySession(std::move(request));
  std::cout << (ruleset == GameplayRuleset::LR2 ? "LR2" : "Beatoraja") << " 7/" << secondMode
            << ' ' << constraints;
  for (std::size_t i = 0; i < 2; ++i) {
    PBScene scene;
    auto &meta = scene.chart->Meta;
    meta.KeyMode = i == 0 ? 7 : secondMode;
    meta.PlayLength = 3'000'000;
    meta.TotalLength = 4'000'000;
    if (i == 1) {
      meta.MD5 = std::string(32, 'c');
      meta.SHA256 = std::string(64, 'd');
      meta.BmsPath = "second.bms";
      for (auto *line : scene.chart->Measures.front()->TimeLines) {
        line->Notes.resize(std::max(8, meta.KeyMode));
        line->InvisibleNotes.resize(std::max(8, meta.KeyMode));
        line->LandmineNotes.resize(std::max(8, meta.KeyMode));
      }
    }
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
    std::cout << " profile=" << int(scene.state->gaugeProfile)
              << " stage-replay=" << session->modernCourseReplayStages.back().playback.has_value()
              << " continuation=" << session->modernCourseContinuation.has_value();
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
    const auto agreement = replay::compareCourseReplayToResult(doc, fact);
    // Only the comparison receives this in-memory variant. Persist the original.
    auto resolved = fact;
    resolved.gaugeProfile = doc.playback.stages.front().setup.gaugeProfile;
    const auto normalized = replay::compareCourseReplayToResult(doc, resolved);
    std::cout << " course-profile=" << int(fact.gaugeProfile) << " agrees=" << agreement.agrees()
              << " resolved-agrees=" << normalized.agrees();
  }
  const auto tmp = std::filesystem::current_path() / session->modernCourseAttemptId;
  require(std::filesystem::create_directory(tmp), "create synthetic profile");
  ReplayRepository replays(tmp / "replay.db");
  ScoreRepository scores(tmp / "score.db");
  require(replays.EnsureSchema() && scores.EnsureSchema(), "prepare schemas");
  const auto persisted = replay::CourseResultPersistence(scores, replays).persist(*captured);
  require(persisted.saved(), persisted.diagnostic);
  const auto loaded = replays.LoadModernCourseResultByAttempt(session->modernCourseAttemptId);
  require(loaded.record.has_value(), "reload attempt");
  replay::ParsedCourseReplayFacts facts;
  for (const auto &entry : session->entries)
    facts.stages.push_back(replay::makeParsedCourseReplayStageFacts(
        entry.meta, session->longNoteMode, false));
  const auto reopened = replay::CourseReplayContext(replays).load(session->modernCourseAttemptId, facts);
  require(reopened.resultAvailable(), reopened.diagnostic);
  std::cout << " ready=" << reopened.replayAvailable() << " missing="
            << (reopened.state == replay::CourseReplayContextState::ReplayNotAttached)
            << " reopen-diagnostic=" << reopened.diagnostic;
  const auto count = query(tmp / "score.db", "SELECT count(*) FROM course_scores WHERE score=8 "
      "AND modern_result_id=" + std::to_string(loaded.record->result.resultId) +
      " AND attempt_id='" + session->modernCourseAttemptId + "'");
  const auto references = query(tmp / "replay.db", "SELECT count(*) FROM modern_replay_files");
  std::cout << " saved=" << persisted.saved() << " reloaded=" << loaded.record->result.finalScore
            << " score-rows=" << count << " references=" << references
            << " attached=" << persisted.replayAttached
            << " store-diagnostic=" << persisted.diagnostic;
  std::cout << " EX=" << captured->result.finalScore << " replay=" << captured->replay.has_value()
            << " diagnostic=" << diagnostic;
  std::cout << " results=" << session->modernCourseStageResults.size()
            << " diagnostic=" << session->modernCourseDiagnostic << std::endl;
}

int main(int, char **) {
  for (int mode : {7, 5, 9}) check(mode, GameplayRuleset::Beatoraja, "[]");
  check(9, GameplayRuleset::Beatoraja, R"(["gauge_7k"])");
  check(7, GameplayRuleset::Beatoraja, R"(["ln"])");
  check(7, GameplayRuleset::Beatoraja, R"(["gauge_7k"])");
  check(7, GameplayRuleset::LR2, "[]");
  check(9, GameplayRuleset::LR2, "[]");
  check(7, GameplayRuleset::LR2, R"(["gauge_lr2"])");
}
