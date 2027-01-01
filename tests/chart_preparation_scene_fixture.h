#pragma once

#include "LongNoteModeUtils.h"
#include "scene/ChartSourceDocument.h"

struct PreparationContext {
  InputProfile inputProfile;
  int chartRepository = 0;
  struct {
    bool scratchlessAllowed = false;
    AppSettings::NotePriorityMode notePriorityMode = AppSettings::NotePriorityMode::Lowest;
  } settings;
};

// The database policy is covered by chart_repository_tests. Inject its result
// at this fixture's application-context boundary, as with input-device lookup.
template <typename Settings>
bool resolvePreparationScratchlessAllowed(const Settings &settings,
                                          const bms_parser::ChartMeta &, int) {
  return settings.scratchlessAllowed;
}

class PreparationSceneBase {
public:
  explicit PreparationSceneBase(PreparationContext &context) : context(context) {}
  PreparationContext &context;
};

StartOptions resolvePreparationInputDevices(StartOptions options, const InputProfile &, int) {
  if (options.practiceSession) {
    applyPracticeConfigurationToStartOptions(options, options.practiceSession->configuration());
  }
  options.inputDeviceCategories = {InputDeviceCategory::Keyboard};
  return options;
}

Judge presentationJudgeForPolicy(const gameplay::GameplayPolicyBuildOutcome &, int);
std::optional<NoteTimeRange> practiceAllowedNoteRange(const StartOptions &);
bool prepareRetryChart(const bms_parser::ChartMeta &, const StartOptions &,
                       std::unique_ptr<bms_parser::Chart> &, StartOptions &,
                       std::atomic_bool &, const play_options::RetryChartLookup & = {});

using PreparationVisualModel = PlayfieldChartVisualModel;
PreparationVisualModel buildPreparationVisualModel(
    const bms_parser::Chart &, int, std::optional<double> = std::nullopt) { return {}; }
struct PreparationVisualStore {
  void resetModel(const PreparationVisualModel &) {}
};
struct PreparationPresentation {
  void updateJudgeTimingWindows(const std::map<Judgement, std::pair<long long, long long>> &) {}
};
struct PreparationLaneController {
  template <typename... Arguments>
  explicit PreparationLaneController(Arguments &&...) {}
};

class PreparedGamePlayScene : public PreparationSceneBase {
public:
  std::unique_ptr<bms_parser::Chart> ownedChart;
  bms_parser::Chart *chart;
  bool scratchlessAllowed = false;
  input::VirtualControllerConfig virtualControllerConfig;
  int presentationKeyMode() const;
  StartOptions options;
  gameplay::GameplayPolicyBuildOutcome rulesetPolicyBuild;
  Judge judge;
  long long latePoorTiming = 0;
  ScoreProvenance attemptProvenance = ScoreProvenance::Legacy();
  PreparationVisualModel playfieldChartVisualModel;
  std::optional<int> originalPracticeTotalNotes;
  PreparationVisualStore *playfieldVisualStateStore = nullptr;
  PreparationPresentation *builtInPresentation = nullptr;
  std::unique_ptr<PreparationLaneController> ownedLaneInputController;
  PreparationLaneController *laneInputController = nullptr;
  std::nullptr_t presentationEventFanout = nullptr;
  std::unordered_map<int, bool> lanePressed;
  std::unique_ptr<RhythmState> ownedState;
  RhythmState *state = nullptr;

  PreparedGamePlayScene(PreparationContext &, bms_parser::Chart *, StartOptions);
  PreparedGamePlayScene(PreparationContext &, std::unique_ptr<bms_parser::Chart>, StartOptions);
  bool preparePracticeAttemptFromMenu(const practice::SkinMenuAttemptPlan &, std::string_view);
  bool prepareBuiltInFallback();
  void resetNotesForSameAttempt();
  void initializePlayfieldVisualNoteSources() {}
  std::optional<NoteTimeRange> practiceNoteRange() const { return practiceAllowedNoteRange(options); }
  void showPlaybackInitializationFailure(std::string_view diagnostic) { require(false, diagnostic); }
};

struct PreparedViewerFixture {
  struct { bms_parser::ChartMeta meta; } record;
  struct Status { void setText(std::string_view) {} };
  Status *statusText = nullptr;
  struct {
    struct { std::string selectedLnMode = "HCN"; } settings;
  } context;
  struct Canvas {
    void clearGhostReplay() {}
    void setChart(bms_parser::Chart *) {}
    void setGhostReplay(const ReplayData &) {}
  };
  Canvas *canvasView = nullptr;
  static constexpr int kNoGhostReplayId = -1;
  int loadedGhostReplayId = kNoGhostReplayId;
  int authoredLongNoteMode = 0;
  int viewerLongNoteMode = 0;
  int replayLongNoteMode = 0;
  bool viewerDoublePlayFlip = false;
  std::optional<ScoreProvenance> viewerReplayProvenance;
  std::optional<unsigned int> randomSeed = 1;
  std::optional<std::string> randomPrng;
  std::vector<int> selectedRandomValues;
  std::vector<chart_source::RandomOption> randomOptions;
  std::unique_ptr<bms_parser::Chart> chart;
  std::vector<unsigned char> chartSourceBytes;
  std::vector<std::vector<int>> practiceRefreshes;
  void loadPracticeConfiguration(bool = true, std::string = {}) {
    practiceRefreshes.push_back(selectedRandomValues);
  }
  void retainLoadedListenResourcesForChartChange() {}
  void updatePracticeGhostReplayButton() {}
  void updateGhostControls() {}
  void refreshHeaderText() {}
  void refreshOptionsDrawer() {}
  void updateSelectionText() {}
  void rebuildRandomDrawer() {}
  void hideGhostModal() {}
  void clearGhostReplay();
  void rememberGhostSetup(const ReplayData &, int);
  bool applyGhostReplayData(const ReplayData &, int, const std::string &);
  bool applyPreparedGhostReplayData(const ReplayData &, std::unique_ptr<bms_parser::Chart>,
                                   int, int, const std::string &);
  void setViewerPlayOptions(const std::optional<std::string> &, const std::optional<long long> &,
                            const std::optional<std::string> &, const std::optional<long long> &);
  void parseAndRefresh(std::optional<std::vector<int>>);
  void setRandomValue(size_t, int);
  std::optional<std::string> viewerPlayOption = "NORMAL";
  std::optional<long long> viewerPlayOptionSeed = 123;
  std::optional<std::string> viewerPlayOption2;
  std::optional<long long> viewerPlayOption2Seed;
  std::optional<std::string> viewerLaneOrderSummary;
  bool applyViewerPlayOptions(bms_parser::Chart &, const char *);
  std::unique_ptr<bms_parser::Chart> freshLaunchChart(bool autoPlay);
};

void testViewerBranchChanges() {
  const auto makeViewer = [](std::string_view source, std::vector<int> values) {
    PreparedViewerFixture viewer;
    viewer.record.meta.BmsPath = "cached-branch.bms";
    viewer.chartSourceBytes.assign(source.begin(), source.end());
    viewer.parseAndRefresh(std::move(values));
    require(viewer.chart != nullptr, "Viewer branches use the cached source bytes");
    return viewer;
  };
  auto viewer = makeViewer(
      "#BPM 120\n#RANDOM 3\n#IF 1\n#LNMODE 1\n#00051:0101\n#00019:01\n#ENDIF\n"
      "#IF 2\n#LNMODE 2\n#00051:0101\n#00012:01\n#ENDIF\n"
      "#IF 3\n#00051:0101\n#00012:01\n#ENDIF\n#ENDRANDOM\n", {1});
  const auto *first = viewer.chart.get();
  const auto source = viewer.chartSourceBytes;
  viewer.record.meta = first->Meta;
  viewer.viewerPlayOption = play_options::makeLaneAssignOption(
      play_options::defaultLaneAssignNotation(first->Meta));
  const auto originalOrder = viewer.viewerLaneOrderSummary;
  viewer.setRandomValue(0, 2);
  require(viewer.chart.get() == first && viewer.chartSourceBytes == source &&
              viewer.viewerLaneOrderSummary == originalOrder &&
              viewer.selectedRandomValues == std::vector{1} &&
              viewer.randomOptions.at(0).selectedValue == 1 &&
              viewer.practiceRefreshes.size() == 1,
          "Rejected 7K to 5K lane assignment keeps the current branch and controls");
  viewer.viewerPlayOption.reset();
  viewer.setRandomValue(0, 3);
  require(viewer.authoredLongNoteMode == 0 && viewer.viewerLongNoteMode == 3 &&
              viewer.chart->Meta.TotalNotes == 3 && viewer.chart->Meta.LnMode == 3,
          "Unspecified branch follows HCN for both viewer and practice");
  viewer.setRandomValue(0, 1);
  require(viewer.authoredLongNoteMode == 1 && viewer.viewerLongNoteMode == 1 &&
              viewer.chart->Meta.TotalNotes == 2 && viewer.context.settings.selectedLnMode == "HCN",
          "Fixed LN branch leaves the user's HCN preference untouched");

  auto independent = makeViewer(
      "#BPM 120\n#RANDOM 2\n#IF 1\n#00011:01\n#ENDIF\n#IF 2\n#00012:01\n#ENDIF\n#ENDRANDOM\n"
      "#RANDOM 2\n#IF 1\n#00111:01\n#ENDIF\n#IF 2\n#00112:01\n#ENDIF\n#ENDRANDOM\n",
      {1, 2});
  independent.setRandomValue(0, 2);
  require(independent.practiceRefreshes == std::vector<std::vector<int>>{{1, 2}, {2, 2}},
          "A changed RANDOM prepares only the final branch and keeps independent values");

  auto sides = makeViewer(
      "#BPM 120\n#RANDOM 2\n#IF 1\n#00011:01\n#00029:0001\n#ENDIF\n"
      "#IF 2\n#00011:01\n#00019:0001\n#ENDIF\n#ENDRANDOM\n", {1});
  sides.viewerPlayOption = "MIRROR";
  sides.viewerPlayOption2 = "MIRROR";
  sides.setRandomValue(0, 2);
  require(!sides.chart->Meta.IsDP && sides.viewerPlayOption2 == "MIRROR",
          "SP leaves the dormant second-player option intact");
  sides.setRandomValue(0, 1);
  std::vector<int> lanes;
  for (const auto *timeline : sides.chart->Measures.front()->TimeLines)
    for (const auto *note : timeline->Notes)
      if (note) lanes.push_back(note->Lane);
  require(sides.chart->Meta.IsDP && lanes == std::vector{6, 8},
          "DP restores MIRROR independently to both sides");
  sides.viewerPlayOption2 = "RANDOM";
  sides.viewerPlayOption2Seed = 54321;
  sides.setRandomValue(0, 2);
  sides.setRandomValue(0, 1);
  require(sides.viewerPlayOption == "MIRROR" && sides.viewerPlayOption2 == "RANDOM" &&
              sides.viewerPlayOption2Seed == 54321,
          "An independent second-player option and seed survive SP");
}

std::unique_ptr<bms_parser::Chart> parsePreparationFixture(const std::filesystem::path &path) {
  std::atomic_bool cancelled = false;
  auto chart = play_options::parseChart(path, cancelled, "preparation fixture");
  require(chart && !cancelled, "COR05 bounded undefined-LN fixture parses");
  return chart;
}

void testViewerGhostPreparation() {
  AbortTemporaryDirectory temporary;
  PreparedViewerFixture::Canvas canvas;
  PreparedViewerFixture viewer;
  viewer.canvasView = &canvas;
  const auto path = temporary.path / "ghost.bms";
  std::ofstream(path) << "#BPM 120\n#00011:01\n#00029:0001\n";
  viewer.record.meta = parsePreparationFixture(path)->Meta;
  ReplayData replay;
  replay.chartMeta = viewer.record.meta;
  replay.playOption2 = "MIRROR";
  const auto lanes = [](const bms_parser::Chart &chart) {
    std::vector<int> result;
    for (const auto *timeline : chart.Measures.front()->TimeLines)
      for (const auto *note : timeline->Notes)
        if (note) result.push_back(note->Lane);
    return result;
  };
  for (const bool flip : {true, false}) {
    replay.provenance.doublePlayFlip = flip;
    auto prepared = parsePreparationFixture(path);
    std::atomic_bool cancelled = false;
    require(play_options::applyReplayChartSetup(*prepared, replay, cancelled),
            "Saved DP setup applies");
    const std::vector<int> expected = flip ? std::vector{14, 6} : std::vector{0, 8};
    require(viewer.applyPreparedGhostReplayData(replay, std::move(prepared), 0, 1, "ghost") &&
                viewer.viewerDoublePlayFlip == flip && lanes(*viewer.chart) == expected,
            "The prepared ghost retains its original side assignment");
    auto launched = viewer.freshLaunchChart(true);
    require(launched && lanes(*launched) == expected,
            "Autoplay applies FLIP once before the second player's MIRROR");
  }

  std::ofstream(path) << "#BPM 120\n#00051:0101\n#00012:01\n";
  require(!viewer.freshLaunchChart(true), "A file replacement cannot inherit the viewed ghost");
  viewer.chart = parsePreparationFixture(path);
  viewer.record.meta = viewer.chart->Meta;
  replay.chartMeta = viewer.record.meta;
  replay.playOption2.reset();
  replay.events.push_back({.lane = 0, .songTimeMicros = 42});
  for (const int mode : {3, 1}) {
    replay.chartMeta.LnMode = mode;
    require(viewer.applyGhostReplayData(replay, 1, "ghost"),
            "A practice ghost can be reopened");
    viewer.clearGhostReplay();
    require(viewer.authoredLongNoteMode == 0 && viewer.viewerLongNoteMode == mode &&
                viewer.chart->Meta.LnMode == mode && viewer.chart->Meta.TotalNotes == (mode == 3 ? 3 : 2) &&
                replay.events.size() == 1 && replay.events[0].songTimeMicros == 42,
            "Removing the ghost keeps the recorded LN counts and original events");
  }
  const std::string source = "\xef\xbb\xbf#00012:01\n#BPM 120\n#00111:01\n";
  std::ofstream(path) << source;
  viewer.chart.reset();
  viewer.record.meta = parsePreparationFixture(path)->Meta;
  viewer.chartSourceBytes.assign(source.begin(), source.end());
  for (const bool revised : {false, true}) {
    viewer.record.meta.UsesRevisedBmsHeaders = revised;
    viewer.parseAndRefresh(std::nullopt);
    auto launched = viewer.freshLaunchChart(true);
    require(viewer.chart && launched && viewer.chart->Meta.TotalNotes == (revised ? 2 : 1) &&
                launched->Meta.TotalNotes == viewer.chart->Meta.TotalNotes &&
                launched->Meta.SHA256 == viewer.record.meta.SHA256,
            "The cached viewer and autoplay agree on the saved BOM decoding mode");
    viewer.chart.reset();
  }
}

void requirePreparedPolicy(const PreparedGamePlayScene &scene, int expectedNotes) {
  require(scene.rulesetPolicyBuild.built(), scene.rulesetPolicyBuild.diagnostic);
  require(scene.chart->Meta.TotalNotes == expectedNotes,
          "COR05 actual preparation normalizes effective note counts before play");
  require(scene.rulesetPolicyBuild.policy->gauge.totalNotes == expectedNotes,
          "COR05 actual constructor/practice policy uses the prepared effective note count");
  require(scene.attemptProvenance.stages.size() == 1 &&
              scene.attemptProvenance.stages[0].totalNotes == expectedNotes,
          "COR05 actual constructor/practice provenance agrees with fixed gauge rules");
  bms_parser::ChartMeta expectedMeta = scene.chart->Meta;
  expectedMeta.TotalNotes = expectedNotes;
  const auto expectedRules = compileGameplayGaugeRules(
      scene.options.ruleset, expectedMeta, scene.options.gaugeProfile);
  RhythmState actual(scene.chart, false, scene.rulesetPolicyBuild.policy->gauge);
  RhythmState expected(scene.chart, false, expectedRules);
  actual.configureGauge(GaugeType::Normal, GaugeAutoShiftMode::None);
  expected.configureGauge(GaugeType::Normal, GaugeAutoShiftMode::None);
  for (const auto judgement : {PGreat, Bad, Great, Good}) {
    actual.commitJudge(JudgeResult(judgement, 0));
    expected.commitJudge(JudgeResult(judgement, 0));
    require(actual.currentGauge == expected.currentGauge &&
                actual.gaugeSnapshot().gaugeValues == expected.gaugeSnapshot().gaugeValues &&
                actual.getScore() == expected.getScore(),
            "COR05 identical judgments have identical gauge and score effects");
  }
}

void testActualChartPreparationOrdering(std::string_view pathToTest) {
  if (pathToTest == "viewer") {
    testViewerBranchChanges();
    testViewerGhostPreparation();
  }
  AbortTemporaryDirectory temporary;
  const auto path = temporary.path / "undefined-ln.bms";
  {
    std::ofstream file(path);
    file << "#PLAYER 1\n#TITLE Preparation\n#BPM 120\n#TOTAL 120\n"
            "#LNOBJ ZZ\n#00011:0100ZZ00\n#00012:00000001\n"
            "#RANDOM 2\n#IF 1\n#00013:00000000\n#ENDIF\n"
            "#IF 2\n#00014:00000000\n#ENDIF\n#ENDRANDOM\n";
  }
  PreparationContext context;
  for (const int selectedMode : {2, 3}) {
    StartOptions options;
    options.longNoteMode = selectedMode;
    if (pathToTest == "constructors") {
      auto borrowed = parsePreparationFixture(path);
      PreparedGamePlayScene raw(context, borrowed.get(), options);
      requirePreparedPolicy(raw, 3);
      PreparedGamePlayScene owned(context, parsePreparationFixture(path), options);
      requirePreparedPolicy(owned, 3);
      PreparedGamePlayScene reused(context, borrowed.get(), options);
      reused.resetNotesForSameAttempt();
      requirePreparedPolicy(reused, 3);
    }
    for (const std::string option : {"NORMAL", "MIRROR", "RANDOM"}) {
      options.playOption = option;
      options.playOptionSeed = 123;
      if (pathToTest == "in-game-retry") {
        auto initial = parsePreparationFixture(path);
        applyEffectiveLongNoteModeToChart(*initial, selectedMode);
        PreparedGamePlayScene pausedAttempt(context, initial.get(), options);
        pausedAttempt.options.guidedAccessReminderSkipped = true;
        pausedAttempt.attemptProvenance.assistOption = assist_options::kAssisted;
        pausedAttempt.attemptProvenance.eligibility = ScoreEligibility::Modified;
        std::unique_ptr<bms_parser::Chart> retry;
        StartOptions retryOptions;
        std::atomic_bool cancelled = false;
        require(prepareRetryChart(initial->Meta, pausedAttempt.options, retry,
                                  retryOptions, cancelled),
                "COR05 actual in-game retry helper prepares a new pattern");
        require(retryOptions.guidedAccessReminderSkipped,
                "in-game new-pattern retry retains the session reminder choice");
        PreparedGamePlayScene scene(context, std::move(retry), retryOptions);
        requirePreparedPolicy(scene, 3);
        require(scene.attemptProvenance.assistOption == assist_options::kOff &&
                    scene.attemptProvenance.eligibility == ScoreEligibility::Verified,
                "Retry with a new pattern starts a verified attempt without the old pause penalty");
        scene.resetNotesForSameAttempt();
        requirePreparedPolicy(scene, 3);
      }
      if (pathToTest == "retry") {
        auto initial = parsePreparationFixture(path);
        applyEffectiveLongNoteModeToChart(*initial, selectedMode);
        ReplayData retry;
        retry.chartMeta = initial->Meta;
        retry.randomSeed = initial->Meta.RandomSeed;
        retry.randomPrng = initial->Meta.RandomPrng;
        retry.randomValues = initial->Meta.RandomValues;
        retry.playOption = option;
        retry.playOptionSeed = 123;
        for (const bool samePattern : {false, true}) {
          std::atomic_bool cancelled = false;
          auto chart = play_options::parseChartForRetry(retry, retry.chartMeta, cancelled, samePattern);
          require(chart && chart->Meta.TotalNotes == 3,
                  "COR05 fresh retry helper returns effective CN/HCN counts, not only LnMode");
          if (samePattern) {
            require(chart->Meta.RandomValues == retry.randomValues && chart->Meta.RandomSeed == retry.randomSeed,
                    "COR05 same-pattern reparse preserves the chart random branch and seed");
          }
          std::optional<std::string> applied;
          std::optional<long long> seed;
          require(play_options::applyPlayOptionModifier(*chart, option, 123, 0, applied, seed),
                  "COR05 actual retry lane modifier succeeds");
          require(chart->Meta.TotalNotes == 3,
                  "COR05 lane modifiers cannot revert an effective CN/HCN count");
          PreparedGamePlayScene scene(context, std::move(chart), options);
          requirePreparedPolicy(scene, 3);
        }
      }
      if (pathToTest == "practice" || pathToTest == "skin-practice") {
        auto source = parsePreparationFixture(path);
        applyEffectiveLongNoteModeToChart(*source, selectedMode);
        PreparedGamePlayScene scene(context, std::move(source), options);
        const auto &timelines = scene.chart->Measures.back()->TimeLines;
        long long tailTime = 0;
        for (const auto *measure : scene.chart->Measures) {
          for (const auto *timeline : measure->TimeLines) {
            for (auto *note : timeline->Notes) {
              if (note && note->IsLongNote() && static_cast<bms_parser::LongNote *>(note)->IsTail()) {
                tailTime = timeline->Timing;
              }
            }
          }
        }
        require(tailTime > 0 && !timelines.empty(), "COR05 fixture identifies bounded LN tail timing");
        const practice::SkinMenuAttemptPlan attempt{
            .startMicros = 0, .endMicros = tailTime + 1,
            .gaugeType = GaugeType::Normal, .judgeRank = 100, .total = 120,
            .random1P = option == "NORMAL" ? 0 : option == "MIRROR" ? 1 : 2};
        require(scene.preparePracticeAttemptFromMenu(attempt, "fixture practice"),
                "COR05 actual skin practice range and option preparation succeeds");
        requirePreparedPolicy(scene, 2);
        if (pathToTest == "skin-practice") {
          continue;
        }
        PreparedGamePlayScene fallback(context, parsePreparationFixture(path), options);
        require(fallback.prepareBuiltInFallback(), "COR05 actual built-in fallback preparation succeeds");
        requirePreparedPolicy(fallback, 3);
      }
      if (pathToTest == "viewer") {
        for (const bool autoPlay : {false, true}) {
          PreparedViewerFixture viewer;
          viewer.record.meta = parsePreparationFixture(path)->Meta;
          viewer.viewerPlayOption = option;
          auto chart = viewer.freshLaunchChart(autoPlay);
          require(chart != nullptr, "COR05 actual viewer fresh parse/option path succeeds");
          options.autoPlay = autoPlay;
          PreparedGamePlayScene scene(context, std::move(chart), options);
          requirePreparedPolicy(scene, 3);
          if (!autoPlay) {
            require(scene.prepareBuiltInFallback(), "COR05 viewer manual practice uses actual fallback");
            requirePreparedPolicy(scene, 3);
          }
        }
      }
    }
  }
  std::cout << "COR05 " << pathToTest << " actual preparation tests passed\n";
}
