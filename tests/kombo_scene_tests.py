"""Run kombo UI callbacks through the production Scene deferred queue."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from gameplay_terminal_scene_extract import extract
from support.fixture_compiler import FixtureCompiler


class KomboSceneTests(unittest.TestCase):
    def test_first_routine_offers_reminders_only_after_success(self):
        root = Path(__file__).resolve().parents[1]
        scene = (root / "src/scene/KomboScene.cpp").read_text()
        methods = "\n".join(extract(scene, signature) for signature in (
            "void KomboScene::saveRoutine(", "bool KomboScene::saveReminders(",
            "void KomboScene::reminderPrompt("))
        fixture = (root / "tests/kombo_reminder_prompt_fixture.cpp").read_text()
        fixture = fixture.replace("PRODUCTION_METHODS", methods)
        with tempfile.TemporaryDirectory(prefix="asobmashow-reminder-prompt-") as directory:
            source = Path(directory) / "prompt.cpp"
            binary = Path(directory) / "prompt"
            source.write_text(fixture)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [source, root / "src/kombo/KomboModel.cpp"], binary, source.parent,
                includes=(root / "src",))
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_assignment_shortcuts_open_requested_folder_and_clear_filters(self):
        root = Path(__file__).resolve().parents[1]
        main = extract((root / "src/scene/MainMenuScene.cpp").read_text(),
                       "void MainMenuScene::openKomboAssignment(")
        custom = extract((root / "src/scene/MusicSelectScene.cpp").read_text(),
                         "void MusicSelectScene::openKomboAssignment(")
        recap = extract((root / "src/scene/KomboScene.cpp").read_text(),
                        "void KomboScene::openRecap(")
        fixture = (root / "tests/kombo_navigation_fixture.cpp").read_text()
        fixture = fixture.replace("EXCLUSIVE_ACTION", extract(
            (root / "src/scene/Scene.h").read_text(), "void deferExclusiveAction("))
        fixture = fixture.replace("MAIN_NAVIGATION", main).replace("CUSTOM_NAVIGATION", custom).replace("RECAP_NAVIGATION", recap)
        with tempfile.TemporaryDirectory(prefix="asobmashow-kombo-navigation-") as directory:
            source = Path(directory) / "navigation.cpp"
            binary = Path(directory) / "navigation"
            source.write_text(fixture)
            FixtureCompiler.from_environment(shared_headers=True).build([source], binary, source.parent,
                                                                       includes=(root / "src",))
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_level_summary_groups_tables_in_selection_order(self):
        root = Path(__file__).resolve().parents[1]
        helper = extract((root / "src/scene/KomboScene.cpp").read_text(), "std::string levelsText(")
        fixture = r'''#include "kombo/KomboModel.h"
#include "kombo/LevelRangeText.h"
#include <algorithm>
#include <cassert>
#include <charconv>
#include <optional>
HELPER
int tableReads = 0, levelReads = 0;
struct TestSession {
  struct Table { int id; std::string sourceUrl; };
  struct Level { std::string level; };
  std::vector<Table> SelectDifficultyTables() { ++tableReads; return {{17,"new-generation"}}; }
  std::vector<Level> SelectDifficultyLevels(int id) {
    assert(id == 17); ++levelReads; return {{"10"},{"11"},{"11+"},{"12"},{"EX"}};
  }
};
struct TestRepository {
  bool available = true;
  TestSession session;
  TestSession *OpenSession() { return available ? &session : nullptr; }
};
struct KomboScene {
  struct { TestRepository chartRepository; } context;
  std::optional<std::map<std::string,int>> levelTableIds_;
  std::map<std::string,std::map<std::string,int>> levelOrder_;
  std::string assignmentLevelsText(const kombo::Assignment &);
};
SCENE_LEVELS
int main() {
  const std::map<std::string, std::map<std::string, int>> order{
      {"satellite", {{"0",0},{"1",1},{"2",2},{"3",3},{"4",4},{"5",5},{"6",6},{"EX",7}}},
      {"stella", {{"0",0},{"1",1}}}, {"table", {{"0",0},{"1",1},{"2",2},{"3",3}}},
      {"first", {{"0",0}}}, {"second", {{"1",0}}},
      {"new-generation", {{"10",0},{"11",1},{"11+",2},{"12",3},{"EX",4}}}};
  kombo::Assignment a;
  assert(levelsText(a, order).empty());
  a.levels = {{"satellite", "0", "Satellite · sl0"}, {"stella", "0", "Stella · st0"},
              {"satellite", "1", "Satellite · sl1"}, {"satellite", "2", "Satellite · sl2"},
              {"stella", "1", "Stella · st1"}};
  assert(levelsText(a, order) == "Satellite · sl0~sl2 / Stella · st0~st1");
  a.levels = {{"first", "0", "Shared · x0"}, {"second", "1", "Shared · x1"}};
  assert(levelsText(a, order) == "Shared · x0 / Shared · x1");
  a.levels = {{"legacy", "2", ""}, {"legacy", "3", "Custom label"},
              {"table", "1", "Name · with dot · lv1"}, {"table", "2", "Name · with dot · lv2"}};
  assert(levelsText(a, order) == "2, Custom label / Name · with dot · lv1~lv2");
  a.levels = {{"satellite", "3", "Satellite · sl3"}, {"satellite", "1", "Satellite · sl1"},
              {"satellite", "0", "Satellite · sl0"}, {"satellite", "2", "Satellite · sl2"},
              {"satellite", "5", "Satellite · sl5"}, {"satellite", "EX", "Satellite · slEX"}};
  assert(levelsText(a, order) == "Satellite · sl0~sl3, sl5, slEX");
  a.levels = {{"table", "0", "Table · sl0"}, {"table", "1", "Table · st1"},
              {"table", "2", "Table · sl2"}, {"table", "3", "Table · Special"}};
  assert(levelsText(a, order) == "Table · sl0~Special");
  a.levels = {{"new-generation", "11+", "New Generation · 11+"},
              {"new-generation", "11", "New Generation · 11"}};
  assert(levelsText(a, order) == "New Generation · 11~11+");
  KomboScene scene;
  assert(scene.assignmentLevelsText(a) == "New Generation · 11~11+");
  assert(scene.assignmentLevelsText(a) == "New Generation · 11~11+");
  assert(tableReads == 1 && levelReads == 1);
  a.levels = {{"new-generation", "11", "New Generation · 11"},
              {"new-generation", "12", "New Generation · 12"}};
  assert(levelsText(a, order) == "New Generation · 11, 12");
  a.levels.push_back({"new-generation", "11+", "New Generation · 11+"});
  assert(levelsText(a, order) == "New Generation · 11~12");
  a.levels.push_back({"new-generation", "EX", "New Generation · EX"});
  assert(levelsText(a, order) == "New Generation · 11~EX");
  assert(levelsText(a, {}) == "New Generation · 11, 12, 11+, EX"); // No inferred adjacency without metadata.
  scene.context.chartRepository.available = false;
  scene.levelOrder_.clear();
  assert(scene.assignmentLevelsText(a) == "New Generation · 11, 12, 11+, EX");
}
'''.replace("HELPER", helper)
        fixture = fixture.replace("SCENE_LEVELS", extract(
            (root / "src/scene/KomboScene.cpp").read_text(), "std::string KomboScene::assignmentLevelsText("))
        with tempfile.TemporaryDirectory(prefix="asobmashow-kombo-levels-") as directory:
            source = Path(directory) / "levels.cpp"
            binary = Path(directory) / "levels"
            source.write_text(fixture)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [source], binary, source.parent, includes=(root / "src",))
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_form_error_decoration_and_custom_rate_visibility(self):
        root = Path(__file__).resolve().parents[1]
        source = (root / "src/scene/KomboScene.cpp").read_text()
        error = extract(source, "TextView *fieldError(")
        visibility = extract(source, "const auto showCustomRate =") + ";"
        fixture = r'''#include <cassert>
#include <string>
#include <vector>
enum { YGDisplayNone, YGDisplayFlex };
namespace app_theme { int coral() { return 1; } }
namespace i18n { std::string tr(const std::string &key) { return key; } }
struct View {
  std::string name;
  int border = 0, color = 0, display = YGDisplayFlex;
  bool visible = true;
  std::vector<View *> children;
  void setName(const std::string &n) { name = n; }
  View *setBorderWidth(int width) { border = width; return this; }
  View *setThemedBorderColor(int (*provider)()) { color = provider(); return this; }
  void setDisplay(int next) { display = next; }
  void setVisible(bool next) { visible = next; }
};
struct TextView : View {
  std::string text;
  void setThemedColor(int (*provider)()) { color = provider(); }
};
TextView *label(View *parent, const std::string &text, int) {
  auto *view = new TextView(); view->text = text; parent->children.push_back(view); return view;
}
ERROR_HELPER
int main() {
  View parent, control;
  parent.children.push_back(&control);
  assert(fieldError(&parent, &control, "") == nullptr && control.border == 0);
  auto *error = fieldError(&parent, &control, "invalid input");
  assert(control.border == 2 && control.color == 1);
  assert(parent.children.back() == error && error->color == 1 && error->text == "invalid input");
  View rateGroup; auto *customRate = &rateGroup;
  VISIBILITY
  showCustomRate(false);
  assert(!rateGroup.visible && rateGroup.display == YGDisplayNone);
  showCustomRate(true);
  assert(rateGroup.visible && rateGroup.display == YGDisplayFlex);
  showCustomRate(false);
  assert(!rateGroup.visible && rateGroup.display == YGDisplayNone);
  delete error;
}
'''.replace("ERROR_HELPER", error).replace("VISIBILITY", visibility)
        with tempfile.TemporaryDirectory(prefix="asobmashow-kombo-fields-") as directory:
            source = Path(directory) / "fields.cpp"
            binary = Path(directory) / "fields"
            source.write_text(fixture)
            FixtureCompiler.from_environment(shared_headers=True).build([source], binary, source.parent)
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_result_drawer_retry_capture_and_dismissal(self):
        root = Path(__file__).resolve().parents[1]
        source = (root / "src/scene/ResultScene.cpp").read_text()
        methods = "\n".join(extract(source, signature) for signature in (
            "bool ResultScene::resultModalOpen() const",
            "long long ResultScene::resultTimerMicros()",
            "void ResultScene::prepareGoalAchievement()",
            "void ResultScene::prepareKomboProgress()",
            "void ResultScene::updateKomboProgress()",
            "bool ResultScene::komboOwnsInput() const",
            "void ResultScene::dismissKomboProgress(",
            "bool ResultScene::handleKomboProgressEvent("))
        capture = extract(source, ".captureLegacyInputGeneration = [this]")
        capture = capture[capture.index("[this]"):]
        browser = extract(source, ".openBrowser = [this]")
        browser = browser[browser.index("[this]"):]
        fixture = (root / "tests/kombo_result_input_fixture.cpp").read_text().replace("PRODUCTION_METHODS", methods)
        fixture = fixture.replace("CAPTURE_INPUT", capture).replace("OPEN_BROWSER", browser)
        with tempfile.TemporaryDirectory(prefix="asobmashow-kombo-result-") as directory:
            source = Path(directory) / "result.cpp"
            binary = Path(directory) / "result"
            source.write_text(fixture)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [source, root / "src/kombo/KomboModel.cpp"], binary, source.parent,
                includes=(root / "src",))
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_sounds_coexist_with_loaded_skin_audio(self):
        root = Path(__file__).resolve().parents[1]
        sounds = (root / "src/kombo/KomboSounds.h").read_text()
        sounds = sounds[sounds.index("namespace kombo {"):]
        fixture = (root / "tests/kombo_sound_fixture.cpp").read_text().replace("SOUNDS", sounds)
        with tempfile.TemporaryDirectory(prefix="asobmashow-kombo-sounds-") as directory:
            source = Path(directory) / "sounds.cpp"
            binary = Path(directory) / "sounds"
            source.write_text(fixture)
            FixtureCompiler.from_environment(shared_headers=True).build([source], binary, source.parent)
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_adjustment_rechecks_day_inside_transaction(self):
        root = Path(__file__).resolve().parents[1]
        repository = (root / "src/repositories/ScoreRepositoryKombo.cpp").read_text()
        for name, parameter, operation in (
                ("AdjustKomboAssignment", "const kombo::Assignment &", "adjustAssignment"),
                ("ResetKomboExtraChallenge", "const std::string &", "resetExtraChallenge")):
            method = extract(repository, "bool ScoreRepository::" + name + "(")
            fixture = (root / "tests/kombo_adjust_transaction_fixture.cpp").read_text()
            fixture = fixture.replace("AdjustKomboAssignment", name).replace("adjustAssignment", operation)
            fixture = fixture.replace("const kombo::Assignment &", parameter)
            if operation == "resetExtraChallenge":
                fixture = fixture.replace("const Assignment &", "const std::string &")
            fixture = fixture.replace("PRODUCTION_METHOD", method)
            with tempfile.TemporaryDirectory(prefix="asobmashow-kombo-midnight-") as directory:
                source = Path(directory) / "midnight.cpp"
                binary = Path(directory) / "midnight"
                source.write_text(fixture)
                FixtureCompiler.from_environment(shared_headers=True).build([source], binary, source.parent)
                subprocess.run([str(binary)], check=True, timeout=5)

    def test_rebuild_keeps_scroll_animation_and_ordered_level_range(self):
        root = Path(__file__).resolve().parents[1]
        scene = (root / "src/scene/KomboScene.cpp").read_text()
        fixture = (root / "tests/kombo_rebuild_fixture.cpp").read_text()
        fixture = fixture.replace("BUILD", extract(scene, "void KomboScene::build("))
        fixture = fixture.replace("METER", extract(scene, "void meter("))
        fixture = fixture.replace("RANGE_PICKER", extract(scene, "void KomboScene::levelRangePicker("))
        with tempfile.TemporaryDirectory(prefix="asobmashow-kombo-rebuild-") as directory:
            source = Path(directory) / "rebuild.cpp"
            binary = Path(directory) / "rebuild"
            source.write_text(fixture)
            FixtureCompiler.from_environment(shared_headers=True).build(
                [source], binary, source.parent, includes=(root / "src",))
            subprocess.run([str(binary)], check=True, timeout=5)

    def test_actions_complete_once_and_allow_the_next_action(self):
        root = Path(__file__).resolve().parents[1]
        scene = (root / "src/scene/Scene.h").read_text()
        kombo = (root / "src/scene/KomboScene.cpp").read_text()
        methods = "\n".join(extract(scene, signature) for signature in (
            "void defer(", "void handleDeferred()"))
        later = extract(kombo, "void KomboScene::later(")
        navigation = extract(kombo, "[open = openAssignment_")
        fixture = r'''
#include <cassert>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>
using Uint64 = std::uint64_t;
Uint64 SDL_GetTicks() { return 100; }
namespace ui { void invalidate() {} }
class KomboScene {
 public:
  struct { Uint64 currentFrame = 0; } context;
  std::map<Uint64, std::pair<Uint64, std::vector<std::function<bool()>>>> deferred;
  std::mutex postedDeferredMutex_;
  std::vector<std::function<bool()>> postedDeferred_;
  bool isDead = false;
  int builds = 0;
  bool embeddedTab_ = true;
  std::function<void(const std::string &)> openAssignment_;
  void queueNavigation() { const std::string id="assignment"; defer(NAVIGATION, 0, true); }
  void build() { ++builds; }
  void later(std::function<void()>);
  METHODS
};
LATER
int main() {
 KomboScene scene;
 int first = 0, second = 0;
 scene.later([&] { ++first; });
 scene.handleDeferred();
 assert(first == 0);
 ++scene.context.currentFrame;
 scene.handleDeferred();
 assert(first == 1 && scene.builds == 1);
 scene.later([&] { ++second; });
 ++scene.context.currentFrame;
 scene.handleDeferred();
 scene.handleDeferred();
 assert(first == 1 && second == 1 && scene.builds == 2);
 assert(scene.deferred.empty());
 int opened = 0;
 scene.openAssignment_ = [&](const std::string &id) { assert(id=="assignment"); ++opened; };
 scene.queueNavigation();
 ++scene.context.currentFrame;
 scene.handleDeferred();
 scene.handleDeferred(); // Re-entering the embedded tab must not repeat navigation.
 assert(opened == 1 && scene.deferred.empty());
 auto *standalone = new KomboScene;
 standalone->embeddedTab_ = false;
 standalone->openAssignment_ = [&](const std::string &) { ++opened; delete standalone; standalone=nullptr; };
 standalone->queueNavigation();
 ++standalone->context.currentFrame;
 standalone->handleDeferred();
 assert(standalone == nullptr && opened == 2);
}
'''.replace("METHODS", methods).replace("LATER", later).replace("NAVIGATION", navigation)
        with tempfile.TemporaryDirectory(prefix="asobmashow-kombo-ui-") as directory:
            source = Path(directory) / "kombo.cpp"
            binary = Path(directory) / "kombo"
            source.write_text(fixture)
            FixtureCompiler.from_environment(shared_headers=True).build([source], binary, source.parent)
            subprocess.run([str(binary)], check=True, timeout=5)


if __name__ == "__main__":
    unittest.main()
