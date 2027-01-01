import re
import subprocess
import unittest

from tests import music_select_error_flow_contract_tests as fixture_tools


ROOT = fixture_tools.ROOT


class SettingsSoundSetLifecycleTests(unittest.TestCase):
    def test_late_picker_publication_after_real_layout_reset(self):
        layout = (ROOT / "src/scene/SettingsSceneLayout.cpp").read_text()
        skins = (ROOT / "src/scene/SettingsSceneSkins.cpp").read_text()
        scene = (ROOT / "src/scene/SettingsScene.cpp").read_text()
        cleanup = fixture_tools.function_body(scene, "void SettingsScene::cleanupScene()")
        self.assertIn("resetViewState();", cleanup,
                      "registered scene cleanup must invalidate the same controls as a rebuild")
        reset = fixture_tools.function_body(layout, "void SettingsScene::resetViewState()")
        pointers = sorted(set(re.findall(r"^  (\w+) = nullptr;", reset, re.MULTILINE)) -
                          {"skinSelectSoundSetInput"})
        methods = "\n".join(signature + fixture_tools.function_body(source, signature)
                            for source, signature in (
                                (layout, "void SettingsScene::resetViewState()"),
                                (layout, "void SettingsScene::ensureLayoutUpToDate()"),
                                (skins, "void SettingsScene::applyPendingSoundSetFolderPick()")))
        fixture = (ROOT / "tests/settings_sound_set_lifecycle_fixture.cpp").read_text()
        field = re.search(r"^  [^\n]+ gameplaySkinUiMessage;", (ROOT / "src/scene/SettingsScene.h").read_text(), re.M).group(0)
        fixture = fixture.replace("STATUS_FIELD", field)
        fixture = fixture.replace("SOUND_EDIT_BODY", fixture_tools.function_body(
            skins, "[this, soundSetInput]"))
        preview_scroll = re.search(
            r"  auto \*previewScroll = new ScrollView\(\);\n(.*?)(?=  previewScroll->)",
            layout, re.S).group(0)
        fixture = fixture.replace("PREVIEW_SCROLL_BINDING", preview_scroll)
        tab_rail_scroll = re.search(
            r"  auto \*tabRail = new ScrollView\(\);\n(.*?)(?=  tabRail->)",
            layout, re.S).group(0)
        fixture = fixture.replace("TAB_RAIL_SCROLL_BINDING", tab_rail_scroll)
        fixture = (fixture.replace("VIEW_FIELDS", "\n".join(
            f"View *{name} = nullptr;" for name in pointers))
                   .replace("SCENE_METHODS", methods))
        try:
            fixture_tools.MusicSelectSceneBehaviorTests().compile_and_run(fixture)
        except subprocess.CalledProcessError as error:
            self.fail(error.stderr)


if __name__ == "__main__":
    unittest.main()
