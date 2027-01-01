#!/usr/bin/env python3
"""Regression contract for retained Gameplay Skins tab initialization."""

from pathlib import Path
import re
import subprocess
import tempfile

try:
    from .gameplay_terminal_scene_extract import extract
    from .support.fixture_compiler import FixtureCompiler
except ImportError:
    from gameplay_terminal_scene_extract import extract
    from support.fixture_compiler import FixtureCompiler
import unittest


ROOT = Path(__file__).resolve().parents[1]


class SettingsGameplaySkinInitializationContracts(unittest.TestCase):
    def test_preview_keeps_every_offered_destination_for_builtin_and_custom_skins(self) -> None:
        source = (ROOT / "src/scene/SettingsSceneLayout.cpp").read_text()
        preview = extract(source, "void SettingsScene::buildPreviewLayout(")
        begin = preview.index("  const int previewPanelPageCount =")
        end = preview.index("  const int panelWidth =", begin)
        policy = preview[begin:end]
        offered = re.findall(r"makePreviewTab\((\d+),", preview)
        fixture = r'''#include <array>
#include <cassert>
int main() {
  constexpr std::array pages{OFFERED_PAGES};
  for (const bool previewHasSelectedSkin : {false, true}) {
    for (const int requested : pages) {
      int previewPanelPage = requested;
      PRODUCTION_POLICY
      assert(previewPanelPage == requested);
      assert(previewPanelPageCount == pages.size());
    }
  }
}
'''.replace("OFFERED_PAGES", ", ".join(offered)).replace("PRODUCTION_POLICY", policy)
        compiler = FixtureCompiler.from_environment()
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source = directory / "preview_navigation.cpp"
            source.write_text(fixture)
            binary = directory / ("preview_navigation" + compiler.executable_suffix)
            compiler.build([source], binary, directory, standard=20)
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_skin_failure_remains_visible_after_live_refresh(self) -> None:
        source = (ROOT / "src/scene/SettingsSceneSkins.cpp").read_text()
        update = extract(source, "void SettingsScene::updateGameplaySkinSettingsLiveUi(")
        begin = update.index("  if (gameplaySkinStatusText != nullptr)")
        end = update.index("  if (gameplaySkinConfigurationDigestText != nullptr)", begin)
        fixture = r'''#include <cassert>
#include <string>
namespace i18n {
struct Text { std::string value; std::string resolve() const { return value; } };
}
namespace skin {
enum class GameplaySkinSettingsState { Ready, Error };
}
enum class AppearancePage { Skin, Manage };
struct Label {
  std::string text;
  void setText(const std::string &value) { text = value; }
  void setLocalizedText(const i18n::Text &value) { text = value.resolve(); }
};
int main() {
  struct Snapshot { skin::GameplaySkinSettingsState state; std::string statusMessage; };
  for (const auto appearancePage : {AppearancePage::Skin, AppearancePage::Manage}) {
    Label status, message;
    Label *gameplaySkinStatusText = &status, *gameplaySkinUiMessageText = &message;
    i18n::Text gameplaySkinUiMessage;
    const Snapshot snapshot{skin::GameplaySkinSettingsState::Error, "Import failed: invalid skin"};
    PRODUCTION_UPDATE
    assert(status.text == snapshot.statusMessage);
  }
}
'''.replace("PRODUCTION_UPDATE", update[begin:end])
        compiler = FixtureCompiler.from_environment()
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source = directory / "skin_error.cpp"
            source.write_text(fixture)
            binary = directory / ("skin_error" + compiler.executable_suffix)
            compiler.build([source], binary, directory, standard=20)
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_opening_search_cancels_binding_capture_before_typing(self) -> None:
        source = (ROOT / "src/scene/SettingsSceneLayout.cpp").read_text()
        start = source.index("searchButton->setOnClickListener([this]")
        callback = extract(source[start:], "[this]")
        fixture = r'''#include <cassert>
#include <optional>
#include <string>
struct Capture {
  bool listening = true;
  bool pendingConflict = true;
  void cancel() { listening = false; pendingConflict = false; }
};
struct Gate { bool pending = true; void reset() { pending = false; } };
struct SettingsScene {
  Capture *inputCaptureController = nullptr;
  std::optional<int> inputCaptureAction = 1;
  Gate inputViewRebuildGate;
  std::string inputLastViewSignature = "binding";
  bool settingsSearchOpen = false, settingsScrollResetRequested = false;
  int lastLayoutWidth = 800;
  void closeAppearanceColorPopup() {}
  void openSearch() { auto click = PRODUCTION_CALLBACK; click(); }
};
int main() {
  Capture capture;
  SettingsScene scene;
  scene.inputCaptureController = &capture;
  scene.openSearch();
  assert(scene.settingsSearchOpen);
  assert(!capture.listening && !capture.pendingConflict);
  assert(!scene.inputCaptureAction && !scene.inputViewRebuildGate.pending);
  assert(scene.inputLastViewSignature.empty());
  SettingsScene withoutController;
  withoutController.openSearch();
  assert(withoutController.settingsSearchOpen);
}
'''.replace("PRODUCTION_CALLBACK", callback)
        compiler = FixtureCompiler.from_environment()
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source = directory / "search_capture.cpp"
            source.write_text(fixture)
            binary = directory / ("search_capture" + compiler.executable_suffix)
            compiler.build([source], binary, directory, standard=20)
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_ios_skin_storage_identity_is_independent_of_language(self) -> None:
        settings = (ROOT / "src/scene/SettingsSceneSkins.cpp").read_text()
        begin = settings.index("  const std::filesystem::path visibleSkinRoot =")
        end = settings.index("  overview->addView", begin)
        storage = settings[begin:end]
        utils = (ROOT / "src/Utils.cpp").read_text()
        relative = extract(utils, "std::filesystem::path Utils::GetStoragePathRelativeToDocuments(")
        utf8 = extract(utils, "std::string Utils::GetStoragePathUtf8RelativeToDocuments(")
        fixture = r'''
#include "i18n/Localization.h"
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <cassert>
#define TARGET_OS_IOS 1
struct Utils {
  static std::filesystem::path GetDocumentsPath(const std::filesystem::path &subpath) {
    return std::filesystem::path("/container/Documents") / subpath;
  }
  static std::filesystem::path GetStoragePathRelativeToDocuments(
      const std::filesystem::path &, const std::filesystem::path &);
  static std::string GetStoragePathUtf8RelativeToDocuments(
      const std::filesystem::path &, const std::filesystem::path &);
};
std::string fspath_to_path_t(const std::filesystem::path &path) { return path.generic_string(); }
std::string path_t_to_utf8(const std::string &path) { return path; }
// RELATIVE_METHODS
struct Roots { std::filesystem::path visiblePackages; };
std::pair<std::filesystem::path, std::string> skinLocation(std::optional<Roots> roots) {
  struct { std::optional<Roots> skinStorageRoots; } context{std::move(roots)};
  // SETTINGS_STORAGE
  return {visibleSkinRoot, visibleSkinFolder};
}
int main() {
  for (const auto language : {i18n::Language::English, i18n::Language::Korean,
                              i18n::Language::Japanese}) {
    i18n::setLanguage(language);
    const std::filesystem::path canonical = "/container/Documents/Skins";
    const auto configured = skinLocation(Roots{canonical});
    assert(configured.first == canonical && configured.second == "Documents/Skins");
    const auto fallback = skinLocation(std::nullopt);
    assert(fallback.first == canonical && fallback.second == "Documents/Skins");
    const auto nested = skinLocation(Roots{canonical / "custom"});
    assert(nested.first == canonical / "custom" && nested.second == "custom");
    const auto external = skinLocation(Roots{"/external/Skins"});
    assert(external.first == "/external/Skins" && external.second == "/external/Skins");
  }
}
'''
        fixture = fixture.replace("// RELATIVE_METHODS", relative + "\n" + utf8)
        fixture = fixture.replace("// SETTINGS_STORAGE", storage)
        compiler = FixtureCompiler.from_environment(shared_headers=True)
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source = directory / "skin_storage.cpp"
            source.write_text(fixture)
            binary = directory / ("skin_storage" + compiler.executable_suffix)
            compiler.build([source, ROOT / "src/i18n/Localization.cpp"], binary,
                           directory, includes=[ROOT / "src"])
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_scratchless_skin_callbacks_keep_mode_and_multiple_tables_independent(self) -> None:
        source = (ROOT / "src/scene/SettingsSceneControls.cpp").read_text()
        controls = extract(source, "void SettingsScene::appendScratchlessModeSettings(")
        mode_callback = extract(controls, "[this, keyMode](const std::string &id)")
        # Exercise the production registration loop, shared refresh and click
        # callbacks. Substitute only the construction of graphical widgets.
        begin = controls.index("struct TableControl {")
        widgets = controls.index("auto *content = new ToggleButtonContent(", begin)
        register = controls.index("controls->push_back(", widgets)
        end = controls.index("if (difficultyTables.empty())", register)
        table_callbacks = (controls[begin:widgets] +
                           "auto *button = table.button; auto *content = &button->content;\n" +
                           controls[register:end])
        fixture = r'''
#include "AppSettings.h"
#include "settings/ScratchlessTables.h"
#include <algorithm>
#include <cassert>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>
struct ToggleButtonContent {
  bool value = false;
  void setChecked(bool next) { value = next; }
  bool checked() const { return value; }
};
struct Button {
  ToggleButtonContent content;
  bool enabled = false, selectedStyle = false;
  std::function<void()> click;
  void setOnClickListener(std::function<void()> listener) { click = std::move(listener); }
  void setEnabled(bool value) { enabled = value; }
  bool checked() const { assert(selectedStyle == content.checked()); return content.checked(); }
};
namespace toggle_button {
void style(Button *button, bool selected) { button->selectedStyle = selected; }
}
struct Table { std::string sourceUrl; Button *button; };
struct SettingsScene {
  struct { AppSettings settings; } context;
  int lastLayoutWidth = 100;
  int saves = 0;
  void persistSettings() { ++saves; }
  std::function<bool(const std::string &)> modeCallback(int keyMode) {
    return MODE_CALLBACK;
  }
  void bindTables(int keyMode, const std::vector<Table> &difficultyTables, bool enabled = true) {
    struct Parent { void addView(Button *) {} } parent;
    auto *scratchlessControls = &parent;
    TABLE_CALLBACKS
  }
};
int main() {
  SettingsScene scene;
  const auto original5 = scene.context.settings.scratchless5K;
  const auto original7 = scene.context.settings.scratchless7K;
  auto mode5 = scene.modeCallback(-5);
  auto mode7 = scene.modeCallback(-7);
  mode5("0");
  mode7("1");
  assert(scene.context.settings.scratchless5K.mode == AppSettings::ScratchlessMode::Disabled);
  assert(scene.context.settings.scratchless7K.mode == AppSettings::ScratchlessMode::Enabled);
  assert(scene.lastLayoutWidth == -1);
  mode5("2");
  assert(scene.context.settings.scratchless7K.mode == AppSettings::ScratchlessMode::Enabled);
  mode7("2");
  assert(scene.context.settings.scratchless5K.mode == AppSettings::ScratchlessMode::SelectedTables);
  assert(scene.context.settings.scratchless7K.mode == AppSettings::ScratchlessMode::SelectedTables);
  Button add7To5, extra5, remove7;
  scene.bindTables(-5, {{original7.tableUrls.front(), &add7To5},
                         {"https://example.com/another.json", &extra5}});
  scene.bindTables(-7, {{original7.tableUrls.front(), &remove7}});
  assert(!add7To5.checked() && !extra5.checked() && remove7.checked());
  add7To5.click();
  extra5.click();
  assert(add7To5.checked() && extra5.checked());
  assert(scene.context.settings.scratchless5K.tableUrls.size() == 3);
  assert(scene.context.settings.scratchless7K.tableUrls == original7.tableUrls);
  remove7.click();
  assert(!remove7.checked() && scene.context.settings.scratchless7K.tableUrls.empty());
  assert(scene.context.settings.scratchless5K.tableUrls.size() == 3);
  add7To5.click();
  assert(!add7To5.checked() && extra5.checked());
  assert(scene.context.settings.scratchless5K.tableUrls ==
         (std::vector<std::string>{original5.tableUrls.front(), "https://example.com/another.json"}));
  assert(scene.saves == 8);

  auto &urls = scene.context.settings.scratchless5K.tableUrls;
  while (urls.size() < 256) urls.push_back("table-" + std::to_string(urls.size()));
  Button existing, pending, other, locked;
  scene.bindTables(-5, {{urls.front(), &existing}, {"pending", &pending}, {"other", &other}});
  scene.bindTables(-5, {{urls.front(), &locked}}, false);
  assert(existing.checked() && existing.enabled && !pending.enabled && !other.enabled);
  assert(locked.checked() && !locked.enabled);
  const auto full = urls;
  pending.click(); // A stale click must still be rejected by the callback.
  assert(urls == full && !pending.checked() && !pending.enabled && scene.saves == 8);
  existing.click();
  assert(urls.size() == 255 && !existing.checked() && pending.enabled && other.enabled);
  pending.click();
  assert(urls.size() == 256 && urls.back() == "pending" && pending.checked() && pending.enabled);
  assert(!existing.enabled && !other.enabled && !other.checked() && scene.saves == 10);
  assert(scene.context.settings.scratchless7K.tableUrls.empty() && remove7.enabled);
}
'''
        fixture = fixture.replace("MODE_CALLBACK", mode_callback).replace("TABLE_CALLBACKS", table_callbacks)
        compiler = FixtureCompiler.from_environment(shared_headers=True)
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source_path = directory / "scratchless_skin_callbacks.cpp"
            source_path.write_text(fixture)
            binary = directory / ("scratchless_skin_callbacks" + compiler.executable_suffix)
            compiler.build([source_path, ROOT / "src/settings/AudioVideoSettings.cpp"], binary,
                           directory, includes=[ROOT / "src"])
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_open_skins_tab_refreshes_table_choices_on_library_changes(self) -> None:
        source = (ROOT / "src/scene/SettingsSceneTables.cpp").read_text()
        refresh = extract(source, "void SettingsScene::refreshTablesIfLibraryChanged()")
        fixture = r'''
#include <cassert>
#include <cstdint>
#include <string>
#include <vector>
enum class SettingsTab { GameplaySkins, DifficultyTables, BmsLibrary, Misc };
struct Repository {
  std::uint64_t revision = 0;
  std::vector<std::string> tables;
  std::uint64_t GetLibraryRevision() { return revision; }
};
struct SettingsScene {
  struct { Repository chartRepository; } context;
  SettingsTab activeTab = SettingsTab::GameplaySkins;
  std::uint64_t observedLibraryRevision = 0;
  int lastLayoutWidth = 800;
  std::vector<std::string> difficultyTables;
  void loadDifficultyTables() { difficultyTables = context.chartRepository.tables; }
  void loadChartEntries() {}
  void refreshChartEntryBackupStatuses() {}
  void refreshTablesIfLibraryChanged();
};
REFRESH_METHOD
int main() {
  SettingsScene scene;
  scene.context.chartRepository.tables = {"new table"};
  scene.context.chartRepository.revision = 1;
  scene.refreshTablesIfLibraryChanged();
  assert(scene.difficultyTables == std::vector<std::string>{"new table"});
  assert(scene.lastLayoutWidth == -1);
  scene.lastLayoutWidth = 800;
  scene.refreshTablesIfLibraryChanged();
  assert(scene.lastLayoutWidth == 800);
  scene.context.chartRepository.tables.clear();
  scene.context.chartRepository.revision = 2;
  scene.refreshTablesIfLibraryChanged();
  assert(scene.difficultyTables.empty() && scene.lastLayoutWidth == -1);
}
'''
        compiler = FixtureCompiler.from_environment(shared_headers=True)
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary)
            source_path = directory / "scratchless_table_refresh.cpp"
            source_path.write_text(fixture.replace("REFRESH_METHOD", refresh))
            binary = directory / ("scratchless_table_refresh" + compiler.executable_suffix)
            compiler.build([source_path], binary, directory)
            result = subprocess.run([str(binary)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)

    def test_retained_gameplay_skins_tab_refreshes_before_first_layout(self) -> None:
        source = (ROOT / "src/scene/SettingsScene.cpp").read_text(encoding="utf-8")
        init = re.search(
            r"void SettingsScene::init\(\) \{(?P<body>[\s\S]*?)\n\}", source
        )
        self.assertIsNotNone(init)
        body = init.group("body")
        self.assertIn(
            "updateGameplaySkinSettingsController();",
            body,
            "The retained Gameplay Skins tab must refresh its controller "
            "before its initial layout.",
        )
        refresh = body.index("updateGameplaySkinSettingsController();")
        first_layout = body.index("ensureLayoutUpToDate();")
        self.assertLess(
            refresh,
            first_layout,
            "The retained Gameplay Skins tab must build from a refreshed "
            "controller snapshot on its first frame.",
        )

    def test_layout_reset_clears_every_retained_gameplay_skin_view(self) -> None:
        source = (ROOT / "src/scene/SettingsSceneLayout.cpp").read_text(
            encoding="utf-8"
        )
        reset = re.search(
            r"void SettingsScene::resetViewState\(\) \{(?P<body>[\s\S]*?)\n\}",
            source,
        )
        self.assertIsNotNone(reset)
        body = reset.group("body")
        for pointer in (
            "gameplaySkinStatusText",
            "gameplaySkinUiMessageText",
            "gameplaySkinConfigurationDigestText",
            "gameplaySkinSafetyOverlayRoot",
            "gameplaySkinBusyOverlayRoot",
            "gameplaySkinBusyOverlayTitleText",
            "gameplaySkinBusyOverlayStatusText",
            "gameplaySkinBusyOverlayStatusScroll",
            "gameplaySkinBusyOverlayActionText",
            "gameplaySkinBusyOverlayCancelButton",
        ):
            self.assertIn(
                f"{pointer} = nullptr;",
                body,
                f"{pointer} must not outlive a deleted settings view tree",
            )

    def test_busy_rebuild_reenables_ordinary_controls_when_idle(self) -> None:
        source = (ROOT / "src/scene/SettingsSceneSkins.cpp").read_text(
            encoding="utf-8"
        )
        self.assertIn(
            "gameplaySkinControlsBuiltDisabled = !ordinaryActionsEnabled;",
            source,
            "the tab must remember when a busy rebuild disables controls",
        )
        self.assertRegex(
            source,
            r"gameplaySkinControlsBuiltDisabled\s*&&\s*"
            r"skin::gameplaySkinSettingsActionAvailability\(snapshot\)"
            r"\.ordinaryActions",
            "returning to an idle snapshot must request one control rebuild",
        )

if __name__ == "__main__":
    unittest.main()
