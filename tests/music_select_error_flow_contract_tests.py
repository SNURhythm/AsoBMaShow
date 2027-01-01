#!/usr/bin/env python3
import unittest
import atexit
import os
import subprocess
import tempfile
from pathlib import Path
from functools import lru_cache
from unittest.mock import patch

if __package__:
    from .support.fixture_compiler import FixtureCompiler
else:
    from support.fixture_compiler import FixtureCompiler


ROOT = Path(__file__).resolve().parents[1]


@lru_cache(maxsize=1)
def shared_fixture_workspace():
    # Imported callers share compilation within this process, just like the
    # unittest class. Each execution still gets a fresh working directory.
    directory = tempfile.TemporaryDirectory()
    atexit.register(directory.cleanup)
    return directory.name, {}, {}


def read_music_select_scene():
    return "\n".join((ROOT / path).read_text() for path in (
        "src/scene/MusicSelectScene.cpp", "src/scene/MusicSelectSceneRecords.cpp"))


def function_body(source: str, signature: str) -> str:
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[opening : index + 1]
    raise AssertionError(f"unterminated function: {signature}")


def bind_preview_gains(fixture, source):
    header = (ROOT / "src/audio/PagedPreviewSource.h").read_text()
    gains = header[header.index("struct PagedPreviewGains {"):
                   header.index("enum class PagedPreviewRenderStatus")]
    return (fixture.replace("PREVIEW_GAIN_TYPES", gains)
            .replace("PUBLISH_PREVIEW_GAINS", function_body(
                source, "void MusicSelectScene::publishPreviewGains()")))


class MusicSelectErrorFlowContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (ROOT / "src/scene/MusicSelectSkinErrorScene.cpp").read_text(
            encoding="utf-8"
        )

    def test_settings_from_skin_error_returns_to_intro(self):
        body = function_body(
            self.source, "void MusicSelectSkinErrorScene::openSettings()"
        )
        self.assertIn('SceneReturnTarget::Registered("Intro")', body)
        self.assertNotIn("SceneReturnTarget::Retained", body)
        self.assertNotIn(
            ")), true)",
            body,
            "an error scene returning to Intro must not remain backgrounded",
        )

    def test_skin_error_offers_back_to_intro(self):
        initialization = function_body(
            self.source, "void MusicSelectSkinErrorScene::init()"
        )
        self.assertIn('makeButton(i18n::tr("music_select.skin_error.back.label"))', initialization)
        self.assertIn('changeScene("Intro")', initialization)


class MusicSelectSceneBehaviorTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.fixture_directory = tempfile.TemporaryDirectory()
        cls.fixture_executables = {}
        cls.fixture_objects = {}
        cls.addClassCleanup(cls.clear_fixture_cache)

    @classmethod
    def clear_fixture_cache(cls):
        cls.fixture_directory.cleanup()
        del cls.fixture_directory
        del cls.fixture_executables
        del cls.fixture_objects

    def test_both_selectors_retry_the_same_session_before_initializing(self):
        for name in ("MainMenuScene", "MusicSelectScene"):
            source = (ROOT / f"src/scene/{name}.cpp").read_text()
            body = function_body(source, f"void {name}::init()")
            self.assertRegex(body, r"^\{\s*chartSession_? = openSelectorChartSession\(\*this, context\);\s*if \(!chartSession_?\) return;")
        source = (ROOT / "src/scene/SelectorChartSession.h").read_text()
        self.compile_and_run(r'''
#include <cassert>
#include <optional>
#include <functional>
#include <string>
enum { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT,
       SDL_MESSAGEBOX_ERROR, SDL_ShowMessageBox };
struct SDL_MessageBoxButtonData { int flag, buttonID; const char *text; };
struct SDL_MessageBoxData {
  int flags, numbuttons;
  const SDL_MessageBoxButtonData *buttons;
  const char *title, *message;
};
struct Scene {
  std::function<bool()> pending;
  void defer(std::function<bool()> action, int delay) { assert(!delay); pending = action; }
};
struct ApplicationContext {
  struct Charts {
    int attempts = 0;
    int locked = 1;
    int *scores = nullptr;
    std::optional<int> OpenSession(int *owner) {
      assert(owner == scores);
      if (++attempts <= locked) return {};
      return *owner;
    }
  } chartRepository;
  int scoreRepository = 42;
  struct Manager {
    std::string target;
    void changeScene(std::string name) { target = name; }
  } manager, *sceneManager = &manager;
};
namespace platform {
int answer = -1, prompts = 0;
template <auto Method> bool sdlMain(const SDL_MessageBoxData *box, int *result) {
  ++prompts;
  assert(box->numbuttons == 2 && box->buttons[0].buttonID == 0 && box->buttons[1].buttonID == 1);
  *result = answer;
  return answer != -1;
}
}
std::optional<int> openSelectorChartSession(Scene &scene, ApplicationContext &context) BODY
int main() {
  for (int answer : {-1, 0, 1}) {
    ApplicationContext context;
    auto &charts = context.chartRepository;
    charts.scores = &context.scoreRepository;
    Scene scene;
    platform::answer = answer;
    platform::prompts = 0;
    const auto result = openSelectorChartSession(scene, context);
    assert(platform::prompts == 1 && context.manager.target.empty());
    if (answer == 1) {
      assert(result == 42 && charts.attempts == 2 && !scene.pending);
    } else {
      assert(!result && charts.attempts == 1 && scene.pending);
      assert(!scene.pending() && context.manager.target == "Intro");
    }
  }
}
'''.replace("BODY", function_body(source, "openSelectorChartSession(")))

    def test_kombo_notification_is_consumed_once_and_rechecks_profile(self):
        body = function_body(read_music_select_scene(), "void MusicSelectScene::update(float)")
        self.compile_and_run(r'''
#include <cassert>
#include <string>
#include <functional>
#include <utility>
enum class MusicSelectToolbarControl { Kombo };
struct Menu {
  bool sceneActive_ = true;
  int opens = 0;
  std::function<bool()> pending;
  struct {
    std::string pendingKomboNotificationProfile;
    struct Manager {
      std::string id = "a";
      const auto &activeProfile() const { return *this; }
    } profileManager;
    void refreshAudioTimingProfile() {}
  } context;
  void refreshTaskNotifications() {}
  bool toolbarControlAvailable(MusicSelectToolbarControl) const { return true; }
  void openKombo() { ++opens; sceneActive_ = false; }
  void defer(std::function<bool()> action, int, bool) { pending = action; }
  void update() BODY
  void frame() {
    update();
    if (pending && pending()) pending = {};
  }
};
int main() {
  Menu menu;
  menu.context.pendingKomboNotificationProfile = "a";
  menu.frame();
  menu.sceneActive_ = true;
  menu.frame();
  menu.frame();
  assert(menu.opens == 1 && !menu.pending);
  menu.context.pendingKomboNotificationProfile = "other";
  menu.frame();
  assert(menu.opens == 1 && !menu.pending);
  menu.context.pendingKomboNotificationProfile = "a";
  menu.update();
  menu.context.profileManager.id = "b";
  menu.frame();
  assert(menu.opens == 1 && !menu.pending);
}
'''.replace("BODY", body.split("#if ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS", 1)[0] + "}"))

    def test_download_reuses_shared_dialog_and_disables_unavailable_actions(self):
        source = read_music_select_scene()
        signatures = [
            "bool MusicSelectScene::toolbarControlAvailable(",
            "void MusicSelectScene::refreshToolbarAvailability()",
            "bool MusicSelectScene::canDownloadSelectedChart() const",
            "void MusicSelectScene::openDownload()",
        ]
        methods = []
        for signature in signatures:
            start = source.index(signature)
            opening = source.index("{", start)
            methods.append(source[start:opening] + function_body(source, signature))
        toolbar = (ROOT / "src/scene/MusicSelectToolbarView.h").read_text()
        modal = (ROOT / "src/scene/FindBmsModal.h").read_text()
        records = (ROOT / "src/scene/MusicSelectRecords.h").read_text()
        fixture = (ROOT / "tests/music_select_download_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
            .replace("TOOLBAR_ENUM", "enum class MusicSelectToolbarControl " +
                     function_body(toolbar, "enum class MusicSelectToolbarControl") + ";")
            .replace("MODAL_CALLBACKS", "struct FindBmsModalCallbacks " +
                     function_body(modal, "struct FindBmsModalCallbacks") + ";")
            .replace("RECORDS_TARGET", "std::optional<ChartMetaRecord> musicSelectRecordsTarget(const MusicSelectBar &bar) " +
                     function_body(records, "musicSelectRecordsTarget("))
            .replace("SCENE_METHODS", "\n".join(methods)))

    def test_course_stage_and_result_navigation_preserve_records_owner(self):
        methods = []
        for file, signature in (
            ("src/scene/play/GamePlayScene.cpp", "bool GamePlayScene::startCourseReplayChartAtCurrentIndex()"),
            ("src/scene/play/GamePlayScene.cpp", "bool GamePlayScene::restartCourseFromBeginning()"),
            ("src/scene/ResultScene.cpp", "void ResultScene::startCourseReplayStage("),
            ("src/scene/ResultScene.cpp", "void ResultScene::exitResult()"),
        ):
            source = (ROOT / file).read_text()
            start = source.index(signature)
            opening = source.index("{", start)
            methods.append(source[start:opening] + function_body(source, signature))
        fixture = (ROOT / "tests/course_record_navigation_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("SCENE_METHODS", "\n".join(methods)))

    def test_records_autoplay_audio_failure_cancel_and_retry(self):
        self.run_replay_audio_fixture([4])

    def test_ir_upload_completion_restores_selector_audio(self):
        self.run_replay_audio_fixture([5])

    def test_replay_audio_failure_cancel_and_success_preserve_launch_options(self):
        self.run_replay_audio_fixture(range(4))

    def run_replay_audio_fixture(self, paths):
        source = read_music_select_scene()
        signatures = [
            "void MusicSelectScene::launchCourseReplay(\n    const MusicSelectBar &course",
            "void MusicSelectScene::launchCourseReplay(\n    const ChartMetaRecord &record",
            "void MusicSelectScene::launchSelectedReplay(int slot)",
            "void MusicSelectScene::launchChartReplay(",
            "bool MusicSelectScene::canReusePreloadLocked(",
            "bms_parser::ChartMeta MusicSelectScene::autoPlayMetaForSelection(",
            "void MusicSelectScene::launchAutoPlay(const ChartMetaRecord &record)",
            "bool MusicSelectScene::beginRecordsOperation(",
            "void MusicSelectScene::startRecordsWork(",
            "void MusicSelectScene::finishRecordsLoading()",
            "void MusicSelectScene::uploadRecord(",
            "void MusicSelectScene::onApplicationBackgroundChanged(bool background)",
        ]
        methods = []
        for signature in signatures:
            start = source.index(signature)
            opening = source.index("{", start)
            methods.append(source[start:opening] + function_body(source, signature))
        update = function_body(source, "void MusicSelectScene::update(float)")
        methods.append("void MusicSelectScene::update(float) " + update[:update.index("  tryCompletePendingPreloadLaunch();")] + "}")
        methods = "\n".join(methods)
        fixture = (ROOT / "tests/music_select_scene_replay_audio_fixture.cpp").read_text()
        decide = (ROOT / "src/scene/DecideSkin.cpp").read_text()
        fixture = fixture.replace("REPLAY_DECIDE", function_body(decide, "StartOptions replayDecideOptions("))
        fixture = fixture.replace("COURSE_DECIDE", function_body(decide, "void showCourseReplayDecide("))
        callback = function_body(source, "callbacks.watchAutoPlay =")
        for path in paths:
            with self.subTest(path=path):
                self.compile_and_run(fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                                     .replace("SCENE_METHODS", methods)
                                     .replace("AUTOPLAY_CALLBACK", callback),
                                     [ROOT / "src/scene/ReplayRecordTask.cpp",
                                      ROOT / "tests/support/AllocationFailure.cpp"],
                                     arguments=[str(path)])

    def test_folder_statistics_prioritize_selection_and_survive_navigation(self):
        source = read_music_select_scene()
        method = function_body(source, "void MusicSelectScene::requestFolderStatus(")
        prefix = method[1:method.index("const int longNoteMode")]
        fixture = (ROOT / "tests/music_select_folder_status_fixture.cpp").read_text()
        self.compile_and_run(
            fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                   .replace("SCENE_REQUEST_PREFIX", prefix),
            [ROOT / "src/music_select/MusicSelectFolderStatusLoader.cpp",
             ROOT / "src/music_select/MusicSelectBarManager.cpp"])

    def test_course_audio_failure_blocks_gameplay_and_allows_successful_retry(self):
        self.run_course_audio_fixture("testCourseAudioFailure(false)")

    def test_folder_autoplay_audio_failure_blocks_gameplay_and_allows_successful_retry(self):
        self.run_course_audio_fixture("testCourseAudioFailure(true)")

    def test_cancelled_course_audio_still_blocks_gameplay(self):
        self.run_course_audio_fixture("testCancelledCourseAudio()")

    def test_course_real_worker_cancellation_and_stale_deferred_completion(self):
        self.run_course_audio_fixture("testAsyncCourseLifecycle()")

    def test_folder_autoplay_real_worker_cancellation_and_stale_deferred_completion(self):
        self.run_course_audio_fixture("testAsyncCourseLifecycle(true)")

    def test_course_real_worker_captures_options_and_recovers_from_parse_failure(self):
        self.run_course_audio_fixture("testAsyncCourseOptionsAndParseRetry()")

    def test_decide_uses_only_options_applied_to_the_current_chart(self):
        self.run_course_audio_fixture("testDecideChartOptions()")

    def test_course_deferred_failure_does_not_revive_background_audio(self):
        self.run_course_audio_fixture("testCourseFailureWhileApplicationBackgrounded()")

    def test_course_worker_admission_failure_restores_selector_and_allows_retry(self):
        self.run_course_audio_fixture("testCourseWorkerAdmissionFailure()")

    def run_course_audio_fixture(self, test_name):
        source = read_music_select_scene()
        signatures = [
            "void MusicSelectScene::showDecideOverlay(const ChartMetaRecord &record, bool autoplay, const std::shared_ptr<CoursePlaySession> &course)",
            "void MusicSelectScene::launchCourse(const MusicSelectBar &bar, bool autoplay)",
            "void MusicSelectScene::launchCourseStage(std::shared_ptr<CoursePlaySession> session, const ChartMetaRecord &record, bool reminderSkipped)",
            "void MusicSelectScene::resetFailedLaunch(std::uint64_t generation)",
            "void MusicSelectScene::launchDirectoryAutoplay(const MusicSelectBar &directory)",
            "void MusicSelectScene::onPause()",
            "void MusicSelectScene::onResume()",
        ]
        methods = "\n".join(
            signature + function_body(source, signature.split("(")[0] + "(")
            for signature in signatures)
        fixture = (ROOT / "tests/music_select_scene_course_audio_fixture.cpp").read_text()
        fixture = fixture.replace("MATCH_SELECTED_CHART", function_body(
            (ROOT / "src/PlayOptionUtils.h").read_text(), "inline bool matchesSelectedChart("))
        cleanup = function_body(source, "void MusicSelectScene::cleanupScene()")
        cleanup = cleanup[1:cleanup.index("stopPreloadWorker();")]
        self.compile_and_run(fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                             .replace("CLEANUP_LAUNCH", cleanup)
                             .replace("SCENE_METHODS", methods),
                             [ROOT / "tests/support/AllocationFailure.cpp"],
                             arguments=[test_name])

    def test_runtime_error_keyboard_and_controller_settings_recovery(self):
        self.run_error_recovery_fixture("testSettingsRecovery")

    def test_runtime_error_escape_and_controller_cancel_return_to_intro(self):
        self.run_error_recovery_fixture("testBackRecovery")

    def test_runtime_error_modal_blocks_selector_but_preserves_pointer_recovery(self):
        self.run_error_recovery_fixture("testErrorModalIsolation")

    def test_healthy_settings_still_retains_selector(self):
        self.run_error_recovery_fixture("testHealthySettingsRetainsSelector")

    def run_error_recovery_fixture(self, test_name):
        source = read_music_select_scene()
        events = function_body(source, "EventHandleResult MusicSelectScene::handleEvents(")
        prefix = events[1:events.index("if (selectorInputBlocked())")]
        signatures = [
            "bool MusicSelectScene::selectorInputBlocked() const",
            "void MusicSelectScene::enterError(std::vector<skin::SkinDiagnostic> diagnostics)",
            "void MusicSelectScene::openSettings()",
        ]
        methods = "\n".join(
            signature + function_body(source, signature.split("(")[0] + "(")
            for signature in signatures)
        fixture = (ROOT / "tests/music_select_scene_error_recovery_fixture.cpp").read_text()
        fixture = (fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                   .replace("SCENE_METHODS", methods)
                   .replace("ERROR_EVENT_PREFIX", prefix))
        for enabled in (0, 1):
            with self.subTest(lua_enabled=enabled):
                self.compile_and_run(
                    f"#define ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS {enabled}\n" + fixture,
                    arguments=[test_name])

    def test_uncached_launch_cleanup_cancels_parser_and_audio_without_handoff(self):
        source = read_music_select_scene()
        launch = function_body(source, "void MusicSelectScene::launchSelected(")
        worker = launch[launch.index("if (launchThread_.joinable())"):-1]
        cleanup = function_body(source, "void MusicSelectScene::cleanupScene()")
        cleanup = cleanup[1:cleanup.index("stopPreloadWorker();")]
        fixture = (ROOT / "tests/music_select_scene_launch_cancel_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                             .replace("LAUNCH_WORKER", worker)
                             .replace("CLEANUP_LAUNCH", cleanup)
                             .replace("RESET_FAILED_LAUNCH",
                                      "void MusicSelectScene::resetFailedLaunch(std::uint64_t generation)" +
                                      function_body(source, "void MusicSelectScene::resetFailedLaunch(")),
                             [ROOT / "tests/support/AllocationFailure.cpp"])

    def test_failed_fallback_audio_load_does_not_launch_gameplay(self):
        source = read_music_select_scene()
        launch = function_body(source, "void MusicSelectScene::launchSelected(")
        worker = launch[launch.index("launchThread_ = std::jthread("):]
        start = worker.index("context.jukebox.stop();")
        finish = worker.index("postDeferred(", start)
        fixture = (ROOT / "tests/music_select_scene_launch_audio_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("STAGING_BLOCK", worker[start:finish]))

    def test_recursive_directory_queries_preserve_persisted_folder_metadata(self):
        source = read_music_select_scene()
        method = function_body(source, "bool MusicSelectScene::loadDirectoryChildren(")
        branch = function_body(method, "case skin::MusicSelectBarKind::Folder:")
        fixture = (ROOT / "tests/music_select_scene_directory_metadata_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("SCENE_FOLDER_BRANCH", branch))

    def test_recommended_goal_action_opens_recommendations(self):
        self.run_directory_loading_fixture("testRecommendedGoalAction")

    def test_async_directory_autoplay_completes_without_reloading(self):
        self.run_directory_loading_fixture("testAutoplayCompletion")

    def test_async_directory_pointer_targets_clicked_folder(self):
        self.run_directory_loading_fixture("testPointerTargetsClickedFolder")

    def test_archive_confirmation_targets_clicked_archive_not_centered_row(self):
        self.run_directory_loading_fixture("testArchiveConfirmation")

    def test_solid_archive_folder_loads_asynchronously_without_autoplay(self):
        self.run_directory_loading_fixture("testSolidArchiveDirectory")

    def test_unzip_all_confirmation_opens_prompt_without_playback(self):
        self.run_directory_loading_fixture("testUnzipAllConfirmation")

    def test_cancelled_unzip_all_displays_final_indexing_until_completion(self):
        source = (ROOT / "src/scene/ArchiveUnzipModal.cpp").read_text()
        methods = "\n".join(signature + function_body(source, signature)
                            for signature in ("void ArchiveUnzipModal::update()",
                                              "void ArchiveUnzipModal::cancelOrClose()"))
        fixture = (ROOT / "tests/archive_unzip_modal_indexing_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                            .replace("MODAL_METHODS", methods))

    def test_main_menu_unzip_all_uses_preflight_instead_of_single_start(self):
        source = (ROOT / "src/scene/MainMenuScene.cpp").read_text()
        methods = []
        for signature in (
            "std::optional<ChartMetaRecord> MainMenuScene::selectedRecordSnapshot() const",
            "void MainMenuScene::refreshUnzipButtonForSelection(",
            "void MainMenuScene::startUnzipSelectedArchiveFolder()",
            "void MainMenuScene::startUnzipArchiveFolder(",
        ):
            start = source.index(signature)
            methods.append(source[start:source.index("{", start)] +
                           function_body(source, signature))
        fixture = (ROOT / "tests/main_menu_unzip_all_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                             .replace("SCENE_METHODS", "\n".join(methods)))

    def test_main_menu_path_selection_accounts_for_unzip_all_leading_row(self):
        source = (ROOT / "src/scene/MainMenuScene.cpp").read_text()
        body = function_body(source, "void MainMenuScene::selectChartByPathAfterReload(")
        offset = body[body.index("if (index >= 0"):body.index(
            "if (index >= 0 && index < recyclerView->size())")]
        self.compile_and_run('''
#include <cassert>
#include <optional>
struct LibraryFolderItem {
  enum class Type { SolidArchives, Course };
  Type type = Type::SolidArchives;
  int courseId = 0;
};
int main() {
  LibraryFolderItem activeFolder;
  std::optional<int> temporaryChartFolder;
  struct {
    std::optional<int> leadingRecord = 1;
    int leadingCount() const { return leadingRecord ? 1 : 0; }
  } chartListCache;
  const auto visibleIndex = [&](int index) { OFFSET return index; };
  assert(visibleIndex(0) == 1);
  assert(visibleIndex(4) == 5);
  assert(visibleIndex(-1) == -1);
  chartListCache.leadingRecord.reset();
  assert(visibleIndex(0) == 0);
  activeFolder.type = LibraryFolderItem::Type::Course;
  activeFolder.courseId = 1;
  chartListCache.leadingRecord = 1;
  assert(visibleIndex(0) == 1);
}
'''.replace("OFFSET", offset))

    def test_archive_actions_do_not_enable_song_favorite_events(self):
        source = read_music_select_scene()
        event = function_body(source, "void MusicSelectScene::executeEvent(")
        expression = event.split(".selectedSongHasPath =", 1)[1].split(
            ".rivalCount", 1)[0].strip().rstrip(",")
        self.compile_and_run('''
#include "REPOSITORY_ROOT/src/music_select/MusicSelectTypes.h"
#include <cassert>
int main() {
  const auto eligible = [](const MusicSelectBar *selected) { return EXPRESSION; };
  MusicSelectBar selected;
  selected.chart = ChartMetaRecord{};
  selected.chart->meta.BmsPath = "/songs/archive.7z";
  selected.kind = skin::MusicSelectBarKind::Executable;
  selected.chart->solidArchive = true;
  assert(!eligible(&selected));
  selected.kind = skin::MusicSelectBarKind::Song;
  selected.chart->solidArchive = false;
  assert(eligible(&selected));
  assert(!eligible(nullptr));
}
'''.replace("REPOSITORY_ROOT", ROOT.as_posix()).replace("EXPRESSION", expression))

    def test_empty_category_autoplay_keeps_directory_reloadable(self):
        self.run_directory_loading_fixture("testEmptyCategoryAutoplay")

    def test_async_directory_request_honors_latest_autoplay_intent(self):
        self.run_directory_loading_fixture("testLatestRequestIntent")

    def test_async_restore_preserves_pending_target_across_revisions(self):
        self.run_directory_loading_fixture("testRestoreSurvivesAnotherRevision")

    def test_foreground_resumes_background_directory_restore(self):
        self.run_directory_loading_fixture("testForegroundResumesDirectoryRestore")

    def test_failed_scene_cancels_ready_directory_autoplay(self):
        self.run_directory_loading_fixture("testFailedSceneCancelsReadyAutoplay")

    def test_library_reload_replaces_rows_before_configuring(self):
        source = read_music_select_scene()
        body = function_body(source, "void MusicSelectScene::reloadLibrary(")
        self.assertLess(
            body.index("bars_.refresh("), body.index("bars_.configure("),
            "reload must discard the old provider before configuration can rebuild its index",
        )

    def test_missing_chart_activation_offers_download(self):
        self.run_directory_loading_fixture("testMissingChartActivationOffersDownload")

    def test_personal_goal_directory_restores_after_return(self):
        self.run_directory_loading_fixture("testPersonalGoalDirectoryRestores")

    def test_folder_goal_opens_eager_children(self):
        self.run_directory_loading_fixture("testFolderGoalOpensEagerChildren")

    def test_folder_goal_reopen_keeps_paged_rows(self):
        self.run_directory_loading_fixture("testFolderGoalReopenDoesNotDuplicateProvider")

    def test_folder_goal_directory_restores_after_return(self):
        self.run_directory_loading_fixture("testFolderGoalDirectoryRestores")

    def test_folder_goal_reprojects_table_after_mode_change(self):
        self.run_directory_loading_fixture("testFolderGoalChangesTableMode")

    def run_directory_loading_fixture(self, test_name):
        source = read_music_select_scene()
        signatures = [
            "void MusicSelectScene::openSelected()",
            "void MusicSelectScene::closeDirectory()",
            "void MusicSelectScene::requestDirectoryLoad(",
            "void MusicSelectScene::applyDirectoryLoads()",
            "void MusicSelectScene::cancelDirectoryLoad()",
            "void MusicSelectScene::continueDirectoryRestore()",
            "void MusicSelectScene::suspendDirectoryLoad()",
            "bool MusicSelectScene::restoreGoalDirectory(",
            "void MusicSelectScene::applyFolderGoalSelection(",
            "bool MusicSelectScene::openDirectory(",
            "void MusicSelectScene::launchSelectedDirectoryAutoplay()",
            "void MusicSelectScene::applySkinPointerResult(",
            "void MusicSelectScene::onApplicationBackgroundChanged(",
        ]
        optional_helper = "void MusicSelectScene::launchDirectoryAutoplay("
        if optional_helper in source:
            signatures.append(optional_helper)
        methods = []
        for signature in signatures:
            start = source.index(signature)
            opening = source.index("{", start)
            methods.append(source[start:opening] + function_body(source, signature))
        moved = function_body(source, "void MusicSelectScene::selectedBarMoved()")
        launch = function_body(source, "void MusicSelectScene::launchSelected(")
        methods.append("void MusicSelectScene::launchSelected(bool autoplay, bool practice)" +
                       launch[:launch.index("if (!decideOverlay_ || !decideOverlay_->getVisible())")] + "}")
        guard_start = moved.index("if (directoryRequest_ &&")
        guard_end = moved.index("requestFolderStatus(snapshot);", guard_start)
        reload = function_body(source, "void MusicSelectScene::reloadLibrary(")
        capture = reload[1:reload.index("const std::uint64_t loadedRevision")]
        restore = reload[reload.rindex("if (preserveDirectory)"):]
        restore = "if (preserveDirectory) " + function_body(
            restore, "if (preserveDirectory)")
        fixture = (ROOT / "tests/music_select_scene_directory_loading_fixture.cpp").read_text()
        fixture = (fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                   .replace("SCENE_METHODS", "\n".join(methods))
                   .replace("SELECTED_MOVE_GUARD", moved[guard_start:guard_end])
                   .replace("RELOAD_CAPTURE", capture)
                   .replace("RELOAD_RESTORE", restore))
        try:
            self.compile_and_run(
                fixture, [ROOT / "src/music_select/MusicSelectBarManager.cpp"],
                arguments=[test_name])
        except subprocess.CalledProcessError as error:
            self.fail(error.stderr)

    def test_failed_page_is_visible_and_explicitly_reloads(self):
        self.run_directory_loading_fixture("testFailedPageRecovery")

    def test_search_open_and_restore_use_async_loader(self):
        self.run_directory_loading_fixture("testSearchOpensAsynchronouslyAndRestores")

    def test_search_submission_probes_raw_existence_without_rich_projection(self):
        source = read_music_select_scene()
        fixture = r'''
#include <cassert>
#include <stdexcept>
#include <vector>
#include <string>
struct MusicSelectSearchHistory {
  std::vector<std::string> values;
  static bool acceptsText(const std::string &text) { return !text.empty(); }
  bool remember(std::string text, bool exists, std::size_t) {
    if (exists) values.push_back(text);
    return exists;
  }
  const auto &entries() const { return values; }
};
struct ChartMetaQuery { std::string keyword; int selectedLongNoteMode = 0; };
struct ChartMetaRecord {};
struct Session {
  int richRows = 0, probes = 0;
  bool exists = true, fail = false;
  void QueryChartMeta(const ChartMetaQuery &, std::vector<ChartMetaRecord> &rows) {
    rows.resize(exists ? 4096 : 0); richRows += rows.size();
  }
  bool HasChartMetaMatchingKeyword(const std::string &text) {
    assert(text == "S" || text == "%" || text == "hidden");
    ++probes;
    if (fail) throw std::runtime_error("unavailable");
    return exists;
  }
};
namespace long_note_mode { int valueFromId(int) { return 0; } }
void SDL_Log(const char *, ...) {}
struct MusicSelectScene {
  struct { struct { int selectedLnMode = 0; int skinMusicSelectMaxSearchBarCount = 10; } settings; } context;
  Session session;
  Session *chartSession_ = &session;
  MusicSelectSearchHistory searchHistory_;
  struct Id { std::string value; };
  struct Bars { std::string selected; bool select(Id id) { selected = id.value; return true; } } bars_;
  int reloads = 0;
  i18n::Text status;
  void reloadLibrary(bool) { ++reloads; }
  void selectedBarMoved() {}
  void showDirectoryStatus(i18n::Text message) { status = message; }
  void search(std::string);
};
SCENE_METHODS
int main() {
  MusicSelectScene scene;
  scene.search("S");
  assert(scene.session.richRows == 0 && scene.session.probes == 1);
  assert(scene.bars_.selected == "search:S" && scene.reloads == 1);
  scene.search("hidden");
  assert(scene.bars_.selected == "search:hidden");
  scene.session.exists = false;
  scene.search("%");
  assert(scene.reloads == 2 && scene.searchHistory_.entries().size() == 2);
  scene.session.fail = true;
  scene.search("%");
  assert(!scene.status.empty() && scene.reloads == 2);
  i18n::setLanguage(i18n::Language::Korean);
  assert(scene.status.resolve().starts_with("라이브러리") && scene.reloads == 2);
}
'''
        fixture = fixture.replace("REPOSITORY_ROOT", ROOT.as_posix()).replace(
            "SCENE_METHODS", "void MusicSelectScene::search(std::string text)" +
            function_body(source, "void MusicSelectScene::search("))
        try:
            self.compile_and_run(fixture)
        except subprocess.CalledProcessError as error:
            self.fail(error.stderr)

    def test_sound_services_follow_changed_paths_and_bookmarks(self):
        source = read_music_select_scene()
        signatures = [
            "std::filesystem::path musicSelectSoundSetRoot(const std::string &configured)",
            "MusicSelectSoundRoots openMusicSelectSoundRoots(const std::string &configured, const std::string &bookmark)",
            "void MusicSelectScene::configureSoundServices()",
        ]
        methods = "\n".join(signature + function_body(source, signature.split("(")[0] + "(")
                            for signature in signatures)
        fixture = (ROOT / "tests/music_select_scene_sound_settings_fixture.cpp").read_text()
        fixture = bind_preview_gains(fixture, source)
        fixture = fixture.replace("REPOSITORY_ROOT", ROOT.as_posix()).replace("SCENE_METHODS", methods)
        for ios, android in ((0, 0), (1, 0), (0, 1)):
            self.compile_and_run(f"#define TARGET_OS_IOS {ios}\n#define TARGET_OS_ANDROID {android}\n" +
                                 fixture)

    def test_scene_ranking_cache_evicts_oldest_updates_at_capacity(self):
        self.run_scene_fixture("music_select_scene_ranking_cache_fixture.cpp", [
            "void MusicSelectScene::updateRanking()",
            "void MusicSelectScene::updateRankingsModal()",
            "void MusicSelectScene::closeRankings()",
        ])

    def test_launch_completion_uses_ui_owned_deferred_queue(self):
        header = (ROOT / "src/scene/Scene.h").read_text()
        header = "\n".join(line for line in header.splitlines()
                           if not line.startswith(("#include", "#pragma")))
        scene = read_music_select_scene()
        launch = function_body(scene, "void MusicSelectScene::launchSelected(")
        worker = launch[launch.index("launchThread_ = std::jthread("):]
        submit = "postDeferred(callback)" if "postDeferred(" in worker else "defer(callback, 0, true)"
        self.assertEqual(worker.count("defer("), 0 if "postDeferred(" in worker else 2)
        fixture = (ROOT / "tests/scene_deferred_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("SCENE_HEADER", header)
                             .replace("SUBMIT_CALLBACK", submit))

    def test_direct_destruction_joins_workers_and_cleans_up_once(self):
        source = read_music_select_scene()
        methods = "\n".join(
            signature + function_body(source, signature) for signature in (
                "MusicSelectScene::~MusicSelectScene()",
                "void MusicSelectScene::cleanupScene()",
                "void MusicSelectScene::cancelDirectoryLoad()",
                "void MusicSelectScene::stopPreloadWorker()",
                "void MusicSelectScene::stopInputListening()",
                "void MusicSelectScene::cancelSelectedChartAnalysis()",
                "void MusicSelectScene::cancelSkinPreparation()",
            ))
        base = (ROOT / "src/scene/Scene.h").read_text()
        fixture = (ROOT / "tests/music_select_scene_destruction_fixture.cpp").read_text()
        for marker, signature in (
            ("BASE_CLEANUP", "inline void cleanup()"),
            ("BASE_DESTRUCTOR", "virtual ~Scene()"),
            ("BASE_DESTROY_VIEWS", "void destroyOwnedViews()"),
            ("BASE_CLEAR_POSTED", "void clearPostedDeferred()"),
        ):
            fixture = fixture.replace(marker, function_body(base, signature))
        self.compile_and_run(fixture.replace("SCENE_METHODS", methods)
                             .replace("REPOSITORY_ROOT", ROOT.as_posix()), [
            ROOT / "src/scene/ReplayRecordTask.cpp",
            ROOT / "src/replay/ReplayExportJob.cpp",
        ])

    def test_failed_audio_preload_is_not_published(self):
        source = read_music_select_scene()
        signature = "[this](const ChartMetaRecord &request, std::atomic_bool &cancelled)"
        callback = signature + function_body(source, signature)
        fixture = (ROOT / "tests/music_select_scene_preload_fixture.cpp").read_text()
        fixture = bind_preview_gains(fixture, source)
        self.compile_and_run(fixture.replace("REPOSITORY_ROOT", ROOT.as_posix())
                             .replace("PRELOAD_CALLBACK", callback)
                             .replace("CHART_PREVIEW_BODY", function_body(
                                 source, "bool MusicSelectScene::playChartPreview(")))

    def test_background_audio_resumes_only_for_active_foreground_selector(self):
        source = read_music_select_scene()
        signatures = ["void MusicSelectScene::onPause()",
                      "void MusicSelectScene::onResume()",
                      "void MusicSelectScene::suspendForDecide()",
                      "void MusicSelectScene::resetFailedLaunch(std::uint64_t generation)",
                      "void MusicSelectScene::refreshTaskNotifications()"]
        methods = "\n".join(signature + function_body(source, signature)
                            for signature in signatures)
        background = "void MusicSelectScene::onApplicationBackgroundChanged(bool background)"
        methods += "\n" + background + (function_body(source, background)
                                        if background in source else " {}")
        fixture = (ROOT / "tests/music_select_scene_background_fixture.cpp").read_text()
        for enabled in (0, 1):
            self.compile_and_run(
                f"#define ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS {enabled}\n"
                + fixture.replace("SCENE_METHODS", methods))

    def test_fixture_uses_configured_msvc_and_clang_cl_frontends(self):
        for compiler_id in ("MSVC", "Clang"):
            for launcher in ((), ("C:/Program Files/cache.exe", "--flag")):
                compiler = FixtureCompiler("C:/Program Files/compiler.exe", "MSVC",
                                           compiler_id, launcher)
                command = compiler.compile_command(Path("scene.cpp"), Path("scene.obj"))
                self.assertEqual(command[:len(launcher) + 1],
                                 [*launcher, "C:/Program Files/compiler.exe"])
                self.assertIn("/std:c++20", command)
                self.assertIn("/c", command)
                self.assertIn("/Foscene.obj", command)
                self.assertNotIn("-pthread", command)
                self.assertFalse(any(flag.startswith("/Fe") for flag in command))
                self.assertEqual(compiler.link_command([Path("scene.obj")], Path("scene.exe")),
                                 ["C:/Program Files/compiler.exe", "/nologo", "scene.obj",
                                  "/Fescene.exe"])

    def test_fixture_uses_configured_gnu_frontend(self):
        for encoded, expected in ((None, ()), ("", ()), ("[]", ()), ('[""]', ()),
                                  ('["/cache path/ccache", "--flag", ""]',
                                   ("/cache path/ccache", "--flag", ""))):
            with self.subTest(launcher_environment=encoded), patch.dict(os.environ, {}, clear=True):
                if encoded is not None:
                    os.environ["ASOBMASHOW_TEST_CXX_COMPILER_LAUNCHER"] = encoded
                compiler = FixtureCompiler.from_environment()
                self.assertEqual(compiler.launcher, expected)
                self.assertEqual(compiler.compile_command("scene.cpp", "scene.obj")[:len(expected) + 1],
                                 [*expected, "c++"])
        for encoded in ('"ccache"', "{}", "[null]", "[5]", "invalid json"):
            with self.subTest(invalid_launcher_environment=encoded), patch.dict(os.environ, {
                "ASOBMASHOW_TEST_CXX_COMPILER_LAUNCHER": encoded,
            }):
                with self.assertRaises(ValueError):
                    FixtureCompiler.from_environment()
        for launcher in ((), ("/cache path/ccache", "--flag")):
            compiler = FixtureCompiler("/toolchain/bin/clang++", "GNU", "Clang", launcher)
            command = compiler.compile_command(Path("scene.cpp"), Path("scene.obj"))
            self.assertEqual(command, [*launcher, "/toolchain/bin/clang++", "-std=c++20",
                                       "-pthread", "scene.cpp", "-c", "-o", "scene.obj"])
            self.assertEqual(compiler.link_command([Path("scene.obj")], Path("scene")),
                             ["/toolchain/bin/clang++", "-pthread", "scene.obj", "-o", "scene"])

    def test_pause_joins_preload_before_handoff_and_clears_publication(self):
        self.run_scene_fixture("music_select_scene_pause_fixture.cpp", [
            "void MusicSelectScene::stopPreloadWorker()",
            "void MusicSelectScene::onPause()",
            "void MusicSelectScene::onResume()",
        ], [ROOT / "src/music_select/MusicSelectFolderStatusLoader.cpp"])

    def test_score_revisions_refresh_once_without_a_library_change(self):
        self.run_scene_fixture("music_select_scene_revision_fixture.cpp", [
            "void MusicSelectScene::refreshRepositoryRevisions()",
        ])

    def test_main_menu_defers_pending_refreshes_until_unzip_finishes(self):
        source = (ROOT / "src/scene/MainMenuScene.cpp").read_text()
        signature = "void MainMenuScene::refreshLibraryIfNeeded()"
        method = signature + function_body(source, signature)
        pending = function_body(source, "void MainMenuScene::applyPendingUiUpdates()")
        guard = pending[1:pending.index("if (context.chartLibraryTasks)")]
        self.compile_and_run('''
#include <cassert>
#include <cstdint>
struct ImageView { static void dropAllCache() {} };
struct MainMenuScene {
  bool busy = true, pending = true;
  std::uint64_t libraryRevision = 1;
  struct Repo { std::uint64_t GetLibraryRevision() { return 2; } };
  struct { Repo chartRepository; } context;
  int reloads = 0;
  bool archiveUnzipInProgress() const { return busy; }
  void reloadScoreClearRanks() {}
  void reloadFolderItems(bool) {}
  void reloadChartList(bool) { ++reloads; }
  void refreshLibraryIfNeeded();
  void applyPendingUiUpdates() {
    PENDING_GUARD
    if (pending) {
      ++reloads;
      pending = false;
      libraryRevision = context.chartRepository.GetLibraryRevision();
    }
  }
};
REFRESH_METHOD
int main() {
  MainMenuScene scene;
  for (int frame = 0; frame < 5; ++frame) {
    scene.refreshLibraryIfNeeded();
    scene.applyPendingUiUpdates();
  }
  assert(scene.reloads == 0 && scene.pending);
  scene.busy = false;
  scene.applyPendingUiUpdates();
  scene.refreshLibraryIfNeeded();
  scene.applyPendingUiUpdates();
  assert(scene.reloads == 1 && !scene.pending);
  MainMenuScene revisionOnly;
  revisionOnly.pending = false;
  revisionOnly.busy = false;
  revisionOnly.refreshLibraryIfNeeded();
  revisionOnly.refreshLibraryIfNeeded();
  assert(revisionOnly.reloads == 1);
}
'''.replace("PENDING_GUARD", guard).replace("REFRESH_METHOD", method))

    def test_modal_reset_preserves_nondefault_timing_and_analog_configuration(self):
        source = read_music_select_scene()
        signature = "void MusicSelectScene::resetLogicalInput()"
        body = function_body(source, signature)
        fixture = (ROOT / "tests/music_select_scene_input_reset_fixture.cpp").read_text()
        fixture = fixture.replace("MUSIC_SELECT_INPUT_PROCESSOR_HEADER",
                                  (ROOT / "src/music_select/MusicSelectInputProcessor.h").as_posix())
        dependencies = [ROOT / "src/music_select/MusicSelectInputProcessor.cpp"]
        self.compile_and_run(fixture.replace("SCENE_METHODS", signature + body),
                             dependencies)

    def run_scene_fixture(self, filename, signatures, extra_sources=()):
        source = read_music_select_scene()
        methods = "\n".join(
            signature + function_body(source, signature) for signature in signatures
        )
        fixture = (ROOT / "tests" / filename).read_text()
        self.compile_and_run(fixture.replace("SCENE_METHODS", methods)
                             .replace("REPOSITORY_ROOT", ROOT.as_posix()), extra_sources)

    def test_records_callbacks_dispatch_selected_chart_and_saved_result(self):
        source = read_music_select_scene()
        callbacks = "\n".join(
            f"callbacks.{name} = [this](const ChartMetaRecord &record, "
            "const ModernChartResultRecord &modern) "
            + function_body(source, f"callbacks.{name} =") + ";"
            for name in ("gbattle", "recallModernChart")
        )
        fixture = (ROOT / "tests/music_select_scene_records_fixture.cpp").read_text()
        self.compile_and_run(fixture.replace("SCENE_CALLBACKS", callbacks))

    def test_toolbar_reveal_uses_native_file_action_on_mobile(self):
        signatures = ["OverlayAnchor MusicSelectScene::toolbarControlAnchor(MusicSelectToolbarControl control) const",
                      "OverlayAnchor MusicSelectScene::revealChartAnchor() const",
                      "void MusicSelectScene::ensureToolbarContextMenu()",
                      "void MusicSelectScene::openToolbarMenu(MusicSelectToolbarControl control)",
                      "void MusicSelectScene::revealChart()",
                      "void MusicSelectScene::revealSelectedChartInFileManager()"]
        source = read_music_select_scene()
        overlay = (ROOT / "src/view/OverlayPortal.h").read_text()
        anchors = overlay[overlay.index("struct OverlayAnchor"):overlay.index("struct OverlayPlacement")]
        fixture = r'''#include <algorithm>
#include <cassert>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
ANCHORS
namespace rendering { int window_width = 1000, window_height = 500; }
namespace skin {
enum class MusicSelectBarKind { Song, Folder };
enum class MusicSelectSkinActionKind { Event };
struct Action { MusicSelectSkinActionKind kind; struct { int value; } selector; int arguments[2]; };
}
struct Chart { bool unavailable = false, solidArchive = false;
  struct { std::filesystem::path BmsPath = "/charts/song.bms", Folder; } meta; };
struct Row { skin::MusicSelectBarKind kind = skin::MusicSelectBarKind::Song;
  std::optional<Chart> chart = Chart{}; };
struct Bars {
  std::size_t selectedIndex = 0;
  std::vector<Row> rows{Row{}};
  Bars readView() const { return *this; }
  std::size_t rowCount() const { return rows.size(); }
  const Row &rowAt(std::size_t index) const { return rows.at(index); }
};
struct View {
  int getX() const { return 200; } int getY() const { return 100; }
  int getWidth() const { return 40; } int getHeight() const { return 40; }
};
enum class MusicSelectToolbarControl { ChartMenu, MoreMenu, RevealChart, ChartViewer, ChartRecords, MusicPlayer, Tasks, IrUploads, Settings };
struct Control { MusicSelectToolbarControl control; View *button; };
struct Toolbar : View {
  View icon;
  std::vector<Control> controls() { return {{MusicSelectToolbarControl::ChartMenu, &icon}, {MusicSelectToolbarControl::MoreMenu, &icon}}; }
};
struct OverlayPortal {};
struct ContextMenuView {
  struct Action { std::string id; i18n::Text label; bool enabled = true; };
  struct Callbacks { std::function<void(bool)> onOpenChanged;
                     std::function<void(const std::string &)> onActionSelected; } callbacks;
  bool open = false;
  int width = 0;
  std::vector<Action> actions;
  ContextMenuView(OverlayPortal *, Callbacks value) : callbacks(std::move(value)) {}
  bool isOpen() const { return open; }
  void dismiss() { open = false; if (callbacks.onOpenChanged) callbacks.onOpenChanged(false); }
  void setViewportSize(int, int) {}
  void propagateThemeChange() {}
  void show(OverlayAnchor, std::vector<Action> value, int menuWidth) {
    actions = std::move(value); width = menuWidth; open = true;
    if (callbacks.onOpenChanged) callbacks.onOpenChanged(true);
  }
  void select(int index) {
    assert(open && actions[index].enabled);
    callbacks.onActionSelected(actions[index].id);
    dismiss();
  }
};
namespace platform_open {
struct RevealAnchor { float x, y, width, height; };
int calls = 0;
std::filesystem::path lastPath;
RevealAnchor lastAnchor{};
bool success = true;
bool desktopOpenSupported() { return false; }
bool revealPathInFileManager(const std::filesystem::path &path, const RevealAnchor &anchor,
                             std::string &error) {
  ++calls; lastPath = path; lastAnchor = anchor;
  if (!success) error = "unsupported platform";
  return success;
}
}
std::string fspath_to_utf8(const std::filesystem::path &path) { return path.string(); }
int logs = 0;
template<class... T> void SDL_Log(const char *, T...) { ++logs; }
struct MusicSelectScene {
  bool sceneActive_ = true, failed_ = false, blocked = false;
  int legacyEvents = 0;
  Bars bars_;
  Toolbar toolbar;
  Toolbar *toolbar_ = &toolbar;
  OverlayPortal portal;
  OverlayPortal *modalOverlayPortal_ = &portal;
  std::optional<int> chartSession_ = 0;
  std::unique_ptr<ContextMenuView> revealContextMenu_;
  int folders = 0, resets = 0;
  struct TasksDialog { int notificationCount() const { return 0; } };
  TasksDialog *tasksDialog_ = nullptr;
  bool selectorInputBlocked() const { return blocked || (revealContextMenu_ && revealContextMenu_->isOpen()); }
  bool openSameFolder(bool notify) { assert(notify && !selectorInputBlocked()); ++folders; return true; }
  void resetLogicalInput() { ++resets; }
  void executeEvent(const skin::Action &) { ++legacyEvents; }
  std::vector<std::string> invoked;
  bool allowAction = true;
  bool toolbarControlAvailable(MusicSelectToolbarControl) const { return allowAction; }
  void openSelectedReadme() { assert(!selectorInputBlocked()); invoked.push_back("readme"); }
  void openChartViewer() { assert(!selectorInputBlocked()); invoked.push_back("viewer"); }
  void openChartRecords() { assert(!selectorInputBlocked()); invoked.push_back("records"); }
  void openMusicPlayer() { assert(!selectorInputBlocked()); invoked.push_back("music"); }
  void openTasks() { assert(!selectorInputBlocked()); invoked.push_back("tasks"); }
  void openIrUploads() { assert(!selectorInputBlocked()); invoked.push_back("ir"); }
  void openSettings() { assert(!selectorInputBlocked()); invoked.push_back("settings"); }
  void ensureToolbarContextMenu();
  void openToolbarMenu(MusicSelectToolbarControl control);
  OverlayAnchor toolbarControlAnchor(MusicSelectToolbarControl control) const;
  void revealChart();
  void revealSelectedChartInFileManager();
  OverlayAnchor revealChartAnchor() const;
};
METHOD
int main() {
  MusicSelectScene scene;
  scene.revealSelectedChartInFileManager();
  assert(platform_open::calls == 1 && scene.legacyEvents == 0);
  assert(platform_open::lastPath == "/charts/song.bms");
  assert(platform_open::lastAnchor.x == 0.2f && platform_open::lastAnchor.y == 0.2f);
  assert(platform_open::lastAnchor.width > 0 && platform_open::lastAnchor.height > 0);
  auto &row = scene.bars_.rows[0];
  row.chart->solidArchive = true;
  row.chart->meta.BmsPath = "/charts/package.zip/nested/chart.bms";
  scene.revealSelectedChartInFileManager();
  assert(platform_open::calls == 2 && platform_open::lastPath == row.chart->meta.BmsPath);
  scene.blocked = true; scene.revealSelectedChartInFileManager(); scene.blocked = false;
  scene.sceneActive_ = false; scene.revealSelectedChartInFileManager(); scene.sceneActive_ = true;
  scene.failed_ = true; scene.revealSelectedChartInFileManager(); scene.failed_ = false;
  row.chart->unavailable = true; scene.revealSelectedChartInFileManager(); row.chart->unavailable = false;
  row.chart->meta.BmsPath.clear(); scene.revealSelectedChartInFileManager();
  row.chart.reset(); scene.revealSelectedChartInFileManager();
  row.kind = skin::MusicSelectBarKind::Folder; scene.revealSelectedChartInFileManager();
  scene.bars_.selectedIndex = 1; scene.revealSelectedChartInFileManager();
  assert(platform_open::calls == 2);
  scene.bars_ = Bars{};
  scene.toolbar_ = nullptr;
  platform_open::success = false;
  scene.revealSelectedChartInFileManager();
  assert(platform_open::calls == 3 && logs == 1);
  scene.toolbar_ = &scene.toolbar;
  platform_open::success = true;
  scene.revealChart();
  assert(platform_open::calls == 3 && scene.revealContextMenu_->isOpen());
  const auto &menu = *scene.revealContextMenu_;
  assert(menu.width == 220 && menu.actions.size() == 3);
  assert(menu.actions[0].label.resolve() == "Show Same Folder" && menu.actions[0].enabled);
  assert(menu.actions[1].label.resolve() == "Reveal File" && menu.actions[1].enabled);
  scene.revealChart();
  assert(!menu.isOpen());
  scene.revealChart();
  scene.revealContextMenu_->select(0);
  assert(scene.folders == 1 && platform_open::calls == 3 && !menu.isOpen());
  scene.revealChart();
  scene.revealContextMenu_->select(1);
  assert(scene.folders == 1 && platform_open::calls == 4 && !menu.isOpen());
  scene.chartSession_.reset();
  scene.revealChart();
  assert(!menu.actions[0].enabled && menu.actions[1].enabled);
  scene.revealContextMenu_->dismiss();
  scene.bars_.selectedIndex = 1;
  scene.revealChart();
  assert(!menu.isOpen());
  scene.bars_ = Bars{};
  scene.openToolbarMenu(MusicSelectToolbarControl::ChartMenu);
  assert(menu.actions.size() == 5 && menu.actions[0].label.resolve() == "View chart");
  scene.revealContextMenu_->select(0);
  assert(scene.invoked == std::vector<std::string>{"viewer"});
  scene.openToolbarMenu(MusicSelectToolbarControl::ChartMenu);
  scene.revealContextMenu_->select(1);
  assert(scene.invoked.back() == "records");
  scene.openToolbarMenu(MusicSelectToolbarControl::ChartMenu);
  assert(!menu.actions[2].enabled && menu.actions[3].enabled);
  scene.revealContextMenu_->select(4);
  assert(scene.invoked.back() == "readme" && !menu.isOpen());
  scene.openToolbarMenu(MusicSelectToolbarControl::ChartMenu);
  scene.revealContextMenu_->select(3);
  assert(platform_open::calls == 5 && !menu.isOpen());
  const std::vector<std::string> moreActions{"music", "tasks", "ir", "settings"};
  for (int index = 0; index < 4; ++index) {
    scene.openToolbarMenu(MusicSelectToolbarControl::MoreMenu);
    assert(menu.actions.size() == 4);
    for (const auto &action : menu.actions) {
      assert(action.id != "download" && action.id != "hide");
      assert(!action.label.resolve().empty());
    }
    scene.revealContextMenu_->select(index);
    assert(scene.invoked.back() == moreActions[index] && !menu.isOpen());
  }
  scene.openToolbarMenu(MusicSelectToolbarControl::MoreMenu);
  scene.allowAction = false; // Recheck eligibility if state changes after opening.
  const auto before = scene.invoked.size();
  scene.revealContextMenu_->select(0);
  assert(scene.invoked.size() == before && !menu.isOpen());
}
'''
        self.compile_and_run(fixture.replace("ANCHORS", anchors).replace(
            "METHOD", "\n".join(signature + function_body(source, signature) for signature in signatures)))

    def compile_and_run(self, source, extra_sources=(), arguments=()):
        if hasattr(self, "fixture_directory"):
            self._compile_and_run(source, extra_sources, arguments,
                                  self.fixture_directory.name, self.fixture_executables,
                                  self.fixture_objects)
        else:
            # Other suites invoke this helper without unittest class setup.
            directory, executables, objects = shared_fixture_workspace()
            self._compile_and_run(source, extra_sources, arguments,
                                  directory, executables, objects)

    def _compile_and_run(self, source, extra_sources, arguments,
                         fixture_directory, fixture_executables, fixture_objects=None):
        compiler = FixtureCompiler.from_environment(shared_headers=True)
        extra_sources = (*extra_sources, ROOT / "src/i18n/Localization.cpp")
        key = (source, extra_sources, compiler)
        executable = fixture_executables.get(key)
        if executable is None:
            # Cases from the same fixture share a build, but never process state.
            directory = Path(tempfile.mkdtemp(dir=fixture_directory))
            program = directory / "scene.cpp"
            executable = directory / ("scene" + compiler.executable_suffix)
            program.write_text('#include "' + (ROOT / "src/i18n/Localization.h").as_posix() + '"\n' +
                               '#include "' + (ROOT / "src/ui/PresentationSchedule.h").as_posix() + '"\n' + source)
            objects = []
            if fixture_objects is not None:
                for extra_source in extra_sources:
                    object_key = (compiler, extra_source)
                    extra_object = fixture_objects.get(object_key)
                    if extra_object is None:
                        extra_object = directory / f"shared-{len(fixture_objects)}.obj"
                        subprocess.run(
                            compiler.compile_command(extra_source, extra_object.name),
                            cwd=directory, check=True, capture_output=True, text=True,
                        )
                        fixture_objects[object_key] = extra_object
                    objects.append(extra_object)
                extra_sources = ()
            compiler.build([program, *extra_sources], executable, directory, objects=objects)
            fixture_executables[key] = executable
        # Fixture-created files (e.g. replay slots) remain isolated per case too.
        with tempfile.TemporaryDirectory(dir=fixture_directory) as directory:
            result = subprocess.run([str(executable), *arguments], cwd=directory,
                                    capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
