import argparse
from pathlib import Path


def extract(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise ValueError(f"Unterminated production method: {signature}")


def runtime_android_branches(source):
    lines = []
    branches = []
    for line in source.splitlines():
        directive = line.strip()
        if directive.startswith(("#if ", "#ifdef ", "#ifndef ")):
            android = directive == "#if TARGET_OS_ANDROID"
            mobile = directive == "#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID"
            branches.append(android or mobile)
            lines.append("if (fixtureAndroid) {" if android else
                         "if (fixtureAndroid || fixtureIos) {" if mobile else line)
        elif directive == "#else" and branches and branches[-1]:
            lines.append("} else {")
        elif directive == "#endif":
            lines.append("}" if branches.pop() else line)
        else:
            lines.append(line)
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    source = (args.root / "src/scene/play/GamePlayScene.cpp").read_text()
    signatures = [
        "bool GamePlayScene::canSkipResultDelay() const",
        "void GamePlayScene::skipResultDelay()",
        "bool GamePlayScene::runResultTransition()",
        "void GamePlayScene::onInputQueueOverflow()",
        "void GamePlayScene::onApplicationBackgroundChanged(",
        "bool GamePlayScene::continuesAudioInBackground() const",
        "void GamePlayScene::updateWhileBackgrounded()",
        "void GamePlayScene::returnFromGuidedAccessReminder()",
        "void GamePlayScene::showPauseMenu(",
        "void GamePlayScene::closePauseMenu()",
        "bool GamePlayScene::drainRealtimeInputInterruption()",
        "void GamePlayScene::togglePauseMenuFromInput()",
        "void GamePlayScene::restartCurrentPattern()",
        "void GamePlayScene::startPracticeAttemptFromMenu()",
        "void GamePlayScene::clearPracticeMenuInput()",
        "void GamePlayScene::consumePracticeMenuLaneInput(",
        "bool GamePlayScene::retryIfTargetsUnreachable()",
        "void GamePlayScene::playQuickRetryFeedback()",
        "void GamePlayScene::playCompletionSound(",
        "void GamePlayScene::update(float dt)",
        "void GamePlayScene::transferRealtimeGameplayResult(",
        "void GamePlayScene::completePracticeSection(",
        "void GamePlayScene::finalizePracticeRangeMisses()",
        "void GamePlayScene::completePracticeAttempt()",
        "void GamePlayScene::finishReplayRecording()",
        "void GamePlayScene::abortPlayFromStartSelectControl()",
        "void GamePlayScene::consumeStartSelectInput(",
        "void GamePlayScene::drainRealtimeStartSelectInputs()",
        "GamePlayScene::CompletedModernReplayCapture\nGamePlayScene::completeModernReplayCapture()",
        "void GamePlayScene::processReplayEvents(",
        "void GamePlayScene::recordModernCourseStage(",
        "void GamePlayScene::finishPractice()",
        "void GamePlayScene::appendReplayEvent(",
        "bool GamePlayScene::finishIfGaugeFailed()",
        "practice::ResultCapturePolicy GamePlayScene::resultCapturePolicy() const",
        "void GamePlayScene::applyReplayEvent(",
        "void GamePlayScene::applyReplayGauge(",
        "void GamePlayScene::buildReplayNoteLookup()",
        "bms_parser::Note *\nGamePlayScene::findReplayNote(",
        "JudgeResult GamePlayScene::pressNote(",
        "JudgeResult GamePlayScene::releaseNote(",
        "void GamePlayScene::expireGimmickNote(",
        "void GamePlayScene::detonateLandmine(",
        "void GamePlayScene::processLegacyPendingReleases(",
    ]
    fixture = (args.root / "tests/gameplay_terminal_scene_fixture.cpp").read_text()
    helpers = [
        "bool laneIsPressed(",
        "std::pair<bool, bool> practiceLegacyInputState(",
        "bool hasReachedFirstPlayableNote(",
        "replay::ReplayTouchAction modernTouchAction(",
        "bool longNoteTailJudgedBeforeTiming(",
        "void markReplayMissedNote(",
        "void markLongNoteMissed(",
        "bool shouldRecordInputTiming(",
        "bool isClassicLongNoteTail(",
        "JudgeResult judgeClassicLongNoteRelease(",
        "ReplayEventAction\nreplayActionFromRealtime(",
        "std::vector<bms_parser::Note *>\nbuildRealtimeGameplayNoteLookup(",
    ]
    methods = "\n\n".join(extract(source, signature) for signature in helpers) + "\n"
    methods += "\n\n".join(
        extract(source, signature).replace("SDL_GetTicks()", "reminderTicks").replace("TARGET_OS_ANDROID", "fixtureAndroid")
        if signature == "void GamePlayScene::update(float dt)" else
        runtime_android_branches(extract(source, signature))
        if signature == "void GamePlayScene::onApplicationBackgroundChanged(" else extract(source, signature)
        for signature in signatures)
    methods += "\n" + extract(source, "quick_retry::Projection GamePlayScene::currentQuickRetryProjection() const")
    methods += "\n" + extract(source, "int GamePlayScene::presentationKeyMode() const")
    methods += "\n" + extract(source, "void GamePlayScene::resetHellChargeGaugeTracking(")
    methods += "\n" + extract(source, "void GamePlayScene::updateHellChargeGauge(").replace(
        "GamePlayScene::updateHellChargeGauge(", "GamePlayScene::updateHellChargeGaugeForTest(", 1)
    methods += "\n" + extract(source, "void GamePlayScene::onJudge(").replace(
        "GamePlayScene::onJudge(", "GamePlayScene::onJudgeFromProduction(", 1)
    methods += "\n" + extract(source, "void GamePlayScene::checkPassedTimeline(").replace(
        "GamePlayScene::checkPassedTimeline(", "GamePlayScene::checkPassedTimelineFromProduction(", 1)
    native_reminder_pump = extract(source, "void GamePlayScene::discardGuidedAccessReminderTouches()")
    # Exercise the native iPad queue on the host without enabling iOS-only reset setup.
    methods += "\n" + native_reminder_pump.replace(
        "#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR", "#if 1", 1)
    ingress = extract(source, "void GamePlayScene::setRealtimeGameplayIngressEnabled(bool enabled)")
    ingress = ingress.replace("setRealtimeGameplayIngressEnabled(",
                              "setRealtimeGameplayIngressEnabledFromProduction(", 1)
    # This scene fixture covers lifecycle/UI cancellation and physical input.
    # Native touch layout publication remains covered by router/worker fixtures.
    ingress = ingress.replace(
        "#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR || TARGET_OS_ANDROID\n"
        "  session.touchIngressDesired = enabled;",
        "#if 0\n  session.touchIngressDesired = enabled;", 1)
    ingress = runtime_android_branches(ingress)
    methods += "\n" + ingress
    interruption = extract(source, "  void interruptInput(const input::InputInterruption &interruption)")
    methods += "\n" + interruption.replace("  void interruptInput(", "void FixtureRealtimeSession::interruptInput(", 1)
    reset_boundary = extract(source, "bool GamePlayScene::reset()")
    reset_boundary = reset_boundary[reset_boundary.index("{") + 1:
                                    reset_boundary.index("  ownedState.reset();")]
    reset_boundary = reset_boundary.replace("#if TARGET_OS_IPHONE || TARGET_IPHONE_SIMULATOR", "#if 1", 1)
    methods += "\nvoid GamePlayScene::resetAttemptBoundaryForTest() {\n" + reset_boundary + "\n}\n"
    sync_method = extract(source, "void GamePlayScene::syncRealtimeGameplaySnapshot()")
    methods += "\n" + sync_method.replace("syncRealtimeGameplaySnapshot()",
                                           "syncRealtimeGameplaySnapshotFromWorker()", 1)
    methods += "\n" + extract(source, "bool GamePlayScene::retainRealtimeCompletionFeedback(").replace(
        "retainRealtimeCompletionFeedback(", "retainRealtimeCompletionFeedbackFromWorker(", 1)
    stop_method = extract(source, "void GamePlayScene::stopRealtimeGameplayAuthority(")
    methods += "\n" + stop_method.replace("stopRealtimeGameplayAuthority(",
                                           "stopRealtimeGameplayAuthorityFromWorker(", 1)
    result_source = (args.root / "src/scene/ResultScene.cpp").read_text()
    result_method = extract(result_source, "void ResultScene::continueCourse()")
    result_prefix = result_method[:result_method.index("  std::atomic_bool parseCancelled")]
    result_prefix += '  require(false, "unfinished course stage advanced to parsing");\n}'
    result_util_source = (args.root / "src/ResultPresentationUtils.h").read_text()
    result_helpers = "namespace result_presentation {\n" + "\n\n".join(
        extract(result_util_source, signature) for signature in [
            "inline bms_parser::ChartMeta courseResultMeta(",
            "inline bool isFullComboCourseResult(",
        ]) + "\n}\n"
    result_helpers += "\n\n".join(extract(result_source, signature) for signature in [
        "std::int64_t nowUnixMillis()",
        "void applyModernCoursePersistencePresentation(",
        "int totalNotesForCourse(",
        "long long totalPlayLengthForCourse(",
        "bms_parser::ChartMeta\ncourseResultMetaForSession(",
        "int courseResultClearTypeForSession(",
    ])
    result_persist = extract(result_source, "bool ResultScene::persistModernCourseResult()")
    preparation_methods = "\n\n".join(extract(source, signature) for signature in [
        "Judge presentationJudgeForPolicy(",
        "std::optional<NoteTimeRange>\npracticeAllowedNoteRange(",
        "bool prepareRetryChart(",
        "int GamePlayScene::presentationKeyMode() const",
        "GamePlayScene::GamePlayScene(ApplicationContext &context,\n                             bms_parser::Chart *chart",
        "GamePlayScene::GamePlayScene(ApplicationContext &context,\n                             std::unique_ptr<bms_parser::Chart> chart",
        "bool GamePlayScene::preparePracticeAttemptFromMenu(",
    ])
    fallback_source = extract(source, "bool GamePlayScene::enterPracticeMenu()")
    fallback_start = fallback_source.index('    if (!applyPracticePlayOptions(')
    fallback_end = fallback_source.rindex('\n  practiceMenuActive = true;')
    fallback_body = fallback_source[fallback_start:fallback_end].rsplit('\n  }', 1)[0]
    state_start = fallback_source.index('  ownedState = std::make_unique<RhythmState>')
    state_end = fallback_source.index('  practiceMenuActive = true;')
    preparation_methods += '\nbool PreparedGamePlayScene::prepareBuiltInFallback() {\n'
    preparation_methods += fallback_source[state_start:state_end] + fallback_body + '\n}\n'
    reset_source = extract(source, "bool GamePlayScene::reset()")
    reset_start = reset_source.index('  for (const auto &measure : chart->Measures)')
    reset_end = reset_source.index('  context.jukebox.stop();', reset_start)
    preparation_methods += '\nvoid PreparedGamePlayScene::resetNotesForSameAttempt() {\n'
    preparation_methods += reset_source[reset_start:reset_end] + '\n}\n'
    preparation_methods = (preparation_methods
        .replace('GamePlayScene::GamePlayScene', 'PreparedGamePlayScene::PreparedGamePlayScene')
        .replace('GamePlayScene::presentationKeyMode', 'PreparedGamePlayScene::presentationKeyMode')
        .replace('gameplay::scratchlessAllowed', 'resolvePreparationScratchlessAllowed')
        .replace('GamePlayScene::preparePracticeAttemptFromMenu', 'PreparedGamePlayScene::preparePracticeAttemptFromMenu')
        .replace('ApplicationContext', 'PreparationContext')
        .replace(': Scene(context)', ': PreparationSceneBase(context)')
        .replace('resolvePlayStartInputDevices', 'resolvePreparationInputDevices')
        .replace('buildPlayfieldChartVisualModel', 'buildPreparationVisualModel')
        .replace('RhythmLaneInputController', 'PreparationLaneController'))
    viewer_source = (args.root / "src/scene/ChartViewerScene.cpp").read_text()
    preparation_methods += '\n' + '\n\n'.join(extract(viewer_source, signature) for signature in [
        'std::optional<std::string>\nstoredPlayOption(',
        'bool isLaneOrderSummaryOption(',
        'bool ChartViewerScene::applyViewerPlayOptions(',
        'void ChartViewerScene::parseAndRefresh(',
        'void ChartViewerScene::setRandomValue(',
        'void ChartViewerScene::setViewerPlayOptions(',
        'void ChartViewerScene::rememberGhostSetup(',
        'bool ChartViewerScene::applyGhostReplayData(',
        'bool ChartViewerScene::applyPreparedGhostReplayData(',
        'void ChartViewerScene::clearGhostReplay(',
    ]).replace('ChartViewerScene::', 'PreparedViewerFixture::')
    viewer_start = viewer_source.index('        std::atomic_bool parseCancelled = false;',
                                        viewer_source.index('chart_viewer.preparing_auto_play.progress'))
    viewer_end = viewer_source.index('        context.jukebox.stop();', viewer_start)
    viewer_prefix = viewer_source[viewer_start:viewer_end].replace(
        '        std::unique_ptr<bms_parser::Chart> practiceChart;', '')
    preparation_methods += '''
std::unique_ptr<bms_parser::Chart> PreparedViewerFixture::freshLaunchChart(bool autoPlay) {
  const auto chartRandomSeed = record.meta.RandomSeed;
  const auto chartRandomPrng = record.meta.RandomPrng;
  const auto chartRandomValues = play_options::randomValuesOrNull(record.meta.RandomValues);
  std::unique_ptr<bms_parser::Chart> practiceChart;
  const bool failed = [&]() {
''' + viewer_prefix + '''
    return false;
  }();
  return failed ? nullptr : std::move(practiceChart);
}
'''
    selector_source = (args.root / "src/scene/MusicSelectScene.cpp").read_text()
    flip_methods = extract(selector_source, 'bool MusicSelectScene::canReusePreloadLocked(') + '\n'
    flip_methods += extract(selector_source, 'std::unique_ptr<bms_parser::Chart> MusicSelectScene::takePreloadedChart(')
    flip_methods = (flip_methods.replace('MusicSelectScene::', 'PreparedSelectorFixture::')
                   .replace('ChartMetaRecord', 'PreparationChartRecord'))
    flip_methods += '\n' + extract(result_source, 'void ResultScene::startModernCourseRetrySame()').replace(
        'ResultScene::', 'RetrySameResultFixture::')
    restored_continue = extract(result_source, 'void ResultScene::continueCourse()')
    launch_start = restored_continue.index('  context.sceneManager->changeScene(')
    restored_continue = restored_continue[:launch_start] + '''
  launchedChart = std::move(nextChart);
  launchedOptions = std::move(nextOptions);
}
'''
    flip_methods += '\n' + restored_continue.replace('ResultScene::', 'RetrySameResultFixture::')
    selected_start = selector_source.index('        auto chart = play_options::parseChart(record.meta, cancelled,')
    selected_end = selector_source.index('        context.jukebox.stop();', selected_start)
    selected_prefix = selector_source[selected_start:selected_end].replace('auto chart =', 'chart =', 1)
    flip_methods += '''
std::unique_ptr<bms_parser::Chart> PreparedSelectorFixture::prepareSelected(const PreparationChartRecord &record) {
  std::atomic_bool cancelled = false;
  bool failed = false;
  const auto resetLaunching = [&]() { failed = true; };
  const auto selections = main_menu_profile::Selections::fromSettings(context.settings);
  const auto player2PlayOption = replay::beatorajaReplayOptionName(context.settings.skinPlayer2RandomOption);
  const bool doublePlayFlip = context.settings.skinDoublePlayOption == 1;
  std::unique_ptr<bms_parser::Chart> chart;
  [&]() {
''' + selected_prefix + '''
    lastPlayInfo = playInfo;
    lastLnMode = lnMode;
  }();
  return failed ? nullptr : std::move(chart);
}
'''
    course_start = selector_source.index('        auto chart = play_options::parseChart(session->currentMeta()->BmsPath,')
    course_end = selector_source.index('        context.jukebox.stop();', course_start)
    course_prefix = selector_source[course_start:course_end].replace('auto chart =', 'chart =', 1)
    flip_methods += '''
std::unique_ptr<bms_parser::Chart> PreparedSelectorFixture::prepareCourse(const std::shared_ptr<CoursePlaySession> &session) {
  std::atomic_bool cancelled = false;
  bool failed = false;
  const auto resetLaunching = [&]() { failed = true; };
  std::unique_ptr<bms_parser::Chart> chart;
  [&]() {
''' + course_prefix + '''
    lastPlayInfo = playInfo;
    lastLnMode = session->longNoteMode;
  }();
  return failed ? nullptr : std::move(chart);
}
'''
    for course_source, signature, condition in [
        (result_source, 'void ResultScene::continueCourse()', 'fromResult'),
        (source, 'bool GamePlayScene::startCourseChartAtCurrentIndex(', '!fromResult'),
    ]:
        course_method = extract(course_source, signature)
        start = course_method.index('  std::atomic_bool parseCancelled = false;')
        end = course_method.index('  StartOptions nextOptions =', start)
        prefix = course_method[start:end].replace(
            'std::unique_ptr<bms_parser::Chart> nextChart =', 'nextChart =')
        prefix = prefix.replace('return;', 'return false;')
        if condition == 'fromResult':
            flip_methods += '''
std::unique_ptr<bms_parser::Chart> prepareNextDpCourse(
    const std::shared_ptr<CoursePlaySession> &session, const StartOptions &options, bool fromResult) {
  const auto *nextMeta = session->currentMeta();
  const auto showCourseResult = []() {};
  const auto showRetryFailure = [](bool) {};
  struct { bool courseTransitionStarted; } state{};
  auto *local = &state;
  struct { CourseMediaFixture jukebox; } context;
  const bool restarting = false;
  const auto resetCourseForRestart = [](CoursePlaySession *) {};
  std::unique_ptr<bms_parser::Chart> nextChart;
  const bool ready = [&]() {
'''
        flip_methods += '\nif (' + condition + ') {\n' + prefix + '\n}\n'
    flip_methods += '\nreturn true;\n}();\nreturn ready ? std::move(nextChart) : nullptr;\n}\n'
    menu_source = (args.root / "src/scene/MainMenuScene.cpp").read_text()
    menu_start = menu_source.index('        applyCourseConstraintsToChart(*preparedChart, session->constraints);')
    menu_end = menu_source.index('        context.jukebox.stop();', menu_start)
    flip_methods += '''
void prepareMainMenuDpCourse(bms_parser::Chart &chart, const std::shared_ptr<CoursePlaySession> &session) {
  auto *preparedChart = &chart;
  const auto selectedLongNoteMode = session->longNoteMode;
''' + menu_source[menu_start:menu_end] + '\n}\n'
    retry_method = extract(result_source, 'void ResultScene::startRetry(bool samePattern)')
    retry_start = retry_method.index('        if (reuseCurrentPattern) {\n          options.playOption')
    flip_start = retry_method.rfind('        if (!reuseCurrentPattern', 0, retry_start)
    if flip_start >= 0:
        retry_start = flip_start
    retry_end = retry_method.index('        context.jukebox.stop();', retry_start)
    option_lines = '\n'.join(line for line in retry_method.splitlines()
                             if 'options.doublePlayFlip = ' in line or
                                'options.guidedAccessReminderSkipped = ' in line)
    flip_methods += '''
bool prepareResultDpRetry(bms_parser::Chart &chart, const ReplayData &retrySource,
    const ScoreProvenance &provenance, bool samePattern, bool reuseCurrentPattern,
    bool sessionBackedPracticeRetry, StartOptions &options, bool skipped) {
  struct {
    ScoreProvenance attemptProvenance;
    bool guidedAccessReminderSkipped;
  } fixture{provenance, skipped};
  const auto *local = &fixture;
  auto *retryChart = &chart;
''' + option_lines + '\n' + retry_method[retry_start:retry_end].replace('return true;', 'return false;') + '\nreturn true;\n}\n'
    # Exercise source selection, lane preparation and audio together, omitting
    # practice-only and presentation settings and the final scene switch.
    retry_source = retry_method[retry_method.index('  ReplayData retrySource;'):
                                retry_method.index('  if (local->practiceOptions.enabled)')]
    before_defer = retry_method[:retry_method.index('  defer(')]
    stop_before = '  context.jukebox.stop();' if '  context.jukebox.stop();' in before_defer else ''
    parse_start = retry_method.index('        std::atomic_bool parseCancelled = false;')
    parse_end = retry_method.index('        StartOptions options;', parse_start)
    launch = retry_method.index('        if (ownedRetryChart != nullptr)', retry_end)
    flip_methods += '''
bool SavedRetryFixture::prepare(bool samePattern) {
  auto *local = &result;
  const auto retryPracticeSession = nullptr;
''' + retry_source + stop_before + '''
  return ![&]() {
''' + retry_method[parse_start:parse_end] + option_lines + '\n' + retry_method[retry_start:launch] + '''
    launched = std::move(ownedRetryChart);
    return false;
  }();
}
'''
    export_source = (args.root / "src/ReplayVideoExporter.cpp").read_text()
    export_method = extract(export_source, "ReplayVideoExportResult\nReplayVideoExporter::Export(")
    export_prefix = export_method[:export_method.index("  reportReplayExportProgress")]
    export_prefix += '  ++context.resourceStarts;\n  return {.success = true};\n}'
    course_export = extract(export_source, "ReplayVideoExportResult exportCourseReplayImpl(")
    course_export_prefix = course_export[:course_export.index("  GameplaySkinSessionStopOwner")]
    course_export_prefix += '  ++context.resourceStarts;\n  return {.success = true};\n}'
    args.output.write_text(fixture.replace("SCENE_METHODS", methods)
                          .replace("RESULT_CONTINUE_PREFIX", result_prefix)
                          .replace("RESULT_PERSIST_HELPERS", result_helpers)
                          .replace("RESULT_PERSIST_METHOD", result_persist)
                          .replace("PREPARATION_IMPLEMENTATIONS", preparation_methods)
                          .replace("FLIP_IMPLEMENTATIONS", flip_methods)
                          .replace("EXPORT_PREFIXES", export_prefix + "\n" + course_export_prefix))


if __name__ == "__main__":
    main()
