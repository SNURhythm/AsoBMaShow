"""Exercise the production rotation edit boundary without a graphics device."""
from pathlib import Path
import subprocess
import tempfile
import unittest

from gameplay_terminal_scene_extract import extract
from support.fixture_compiler import FixtureCompiler


class SettingsRotationEditTests(unittest.TestCase):
    def test_rotation_commits_scroll_content_before_switching_orientation(self):
        root = Path(__file__).resolve().parents[1]
        scene = (root / "src/scene/SettingsScene.cpp").read_text()
        methods = extract(scene, "void finishSelectedSettingsEdit(")
        methods += "\n" + extract(scene, "void SettingsScene::onPresentationOrientationWillChange()")
        methods += "\n" + extract((root / "src/scene/SettingsSceneControls.cpp").read_text(),
                                   "void SettingsScene::closeAppearanceColorPopup()")
        methods += "\n" + extract((root / "src/view/ScrollView.cpp").read_text(),
                                   "void ScrollView::setContentView(View *view)")
        methods += "\n" + extract(scene, "std::function<void()> SettingsScene::captureLayoutEdit()")
        text_input = (root / "src/view/TextInputBox.cpp").read_text()
        for signature in ("void TextInputBox::endEditing()",
                          "std::optional<TextInputBox::EditingDraft> TextInputBox::takeDraftForRebuild()",
                          "bool TextInputBox::detachNativeTextEditor(",
                          "void TextInputBox::finishEditing(bool submit)",
                          "void TextInputBox::notifyEditingFinished()"):
            methods += "\n" + extract(text_input, signature)
        methods = ("namespace platform {\n" + extract(
            (root / "src/platform/SDLMainThread.h").read_text(),
            "inline void stopFocusedTextInput()") + "\n}\n" + methods)
        fixture = r'''
#include "ui/PresentationSchedule.h"
#include <array>
#include <cstdlib>
#include <utility>
namespace platform {
inline bool isMainThread() { return true; }
template <typename F> decltype(auto) onMain(F &&operation) {
  return std::forward<F>(operation)();
}
}
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>
struct SDL_Window {};
SDL_Window *SDL_GetKeyboardFocus() { return nullptr; }
bool SDL_StopTextInput(SDL_Window *) { return true; }
struct View {
  struct EventDispatchLifetime {
    explicit EventDispatchLifetime(View &) {}
    bool alive() const { return true; }
  };
  virtual ~View() = default;
  std::vector<View *> children;
  auto &getChildren() { return children; }
};
struct ScrollView : View {
  std::unique_ptr<View> contentView;
  void setContentView(View *view);
  PRODUCTION_CONTENT_ACCESSOR
  void refreshContentLayout() {}
};
enum class IOSNativeTextEditorEvent { Submitted, Finished };
struct NativeState { std::string text; size_t selectionStart, selectionEnd; };
struct Delivery { IOSNativeTextEditorEvent event; NativeState state; };
std::optional<Delivery> pending;
std::optional<Delivery> HideIOSNativeTextEditor(void *, bool capture) {
  if (!capture) std::abort();
  return std::exchange(pending, std::nullopt);
}
struct TextInputBox : View {
  bool isSelected = true;
  bool finishing_ = false;
  bool nativeTextEditorVisible = false;
  int changes = 0;
  std::string draft = "37";
  size_t cursor = 1, anchor = 2;
  struct Draft { std::string text; size_t cursor, anchor; };
  using EditingDraft = Draft;
  Draft editingDraft() const { return {draft, cursor, anchor}; }
  std::optional<EditingDraft> takeDraftForRebuild();
  bool detachNativeTextEditor(bool &submit);
  void restoreEditingDraft(const Draft &value) {
    isSelected = true;
    draft = value.text;
    cursor = value.cursor;
    anchor = value.anchor;
  }
  std::vector<std::function<void(const std::string &)>> onEditingFinishedCallbacks;
  std::vector<std::function<void(const std::string &)>> onSubmitCallbacks;
  bool getSelected() const { return isSelected; }
  std::string getText() const { return draft; }
  std::string displayedText() const { return draft; }
  void refreshDisplay(bool notify) { changes += notify; }
  bool syncNativeTextEditorState(const NativeState &state, bool &selectionChanged) {
    selectionChanged = cursor != state.selectionEnd || anchor != state.selectionStart;
    cursor = state.selectionEnd;
    anchor = state.selectionStart;
    return std::exchange(draft, state.text) != state.text;
  }
  void commitComposition() {}
  void onUnselected() { isSelected = false; }
  void endEditing();
  void finishEditing(bool submit = false);
  void notifyEditingFinished();
};
struct OverlayPortal {
  bool dismissed = false;
  void dismiss(int *) { dismissed = true; }
};
struct SettingsScene {
  std::vector<View *> views;
  std::unique_ptr<int> appearanceColorPopup = std::make_unique<int>(1);
  std::function<void(int)> appearanceColorApply = [](int) {};
  std::function<void(int)> appearanceColorPreview = [](int) {};
  int previewRestores = 0;
  void syncPreviewPresentationConfiguration() { ++previewRestores; }
  OverlayPortal *overlayPortal = nullptr;
  void closeAppearanceColorPopup();
  void onPresentationOrientationWillChange();
  std::function<void()> captureLayoutEdit();
  struct Context {
    struct Profile {
      std::string id = "player";
      Profile &activeProfile() { return *this; }
    } profileManager;
    struct Settings {
      bool bluetooth = false, visibleTimeUseMilliseconds = false;
      bool bluetoothAudioTimingActive() const { return bluetooth; }
    } settings;
  } context;
  std::string layoutEditProfile = "player";
  int lastLayoutWidth = 1024;
  bool layoutEditBluetooth = false, layoutEditMilliseconds = false;
  TextInputBox *visibleTimeInput{}, *bgaBrightnessInput{}, *bgaBlurInput{},
      *noteStartPositionInput{}, *prepMetronomeMaxDurationInput{}, *offsetInput{},
      *visualOffsetInput{}, *tableUrlInput{}, *profileCreateNameInput{},
      *irServerOriginInput{}, *irApiKeyInput{};
  struct Volume { TextInputBox *input; int member; };
  std::vector<Volume> volumeInputs;
};
#define TARGET_OS_IOS 1
PRODUCTION_METHODS
int main() {
  for (bool submitted : {false, true}) {
    SettingsScene scene;
    TextInputBox old, replacement;
    old.nativeTextEditorVisible = true;
    replacement.isSelected = false;
    scene.tableUrlInput = &old;
    int saves = 0, submissions = 0;
    old.onEditingFinishedCallbacks.push_back([&](const auto &) { ++saves; });
    old.onSubmitCallbacks.push_back([&](const auto &text) { submissions += text == "new"; });
    pending = Delivery{submitted ? IOSNativeTextEditorEvent::Submitted
                                 : IOSNativeTextEditorEvent::Finished, {"new", 0, 2}};
    const auto restore = scene.captureLayoutEdit();
    if (pending || old.nativeTextEditorVisible || old.changes != 1) return 20;
    if (submissions != submitted || saves != submitted || bool(restore) == submitted) return 21;
    scene.tableUrlInput = &replacement;
    if (restore) restore();
    if (!submitted && (!replacement.isSelected || replacement.draft != "new" ||
                       replacement.cursor != 2 || replacement.anchor != 0)) return 22;
  }
  for (bool newRoute : {false, true}) {
    SettingsScene scene;
    scene.context.settings.bluetooth = newRoute;
    for (auto field : {&scene.visibleTimeInput, &scene.bgaBrightnessInput,
                       &scene.offsetInput, &scene.visualOffsetInput}) {
      TextInputBox old, replacement;
      old.draft = "600";
      replacement.isSelected = false;
      replacement.cursor = replacement.anchor = 0;
      *field = &old;
      const auto restore = scene.captureLayoutEdit();
      *field = &replacement;
      const bool routeSpecific = field == &scene.offsetInput || field == &scene.visualOffsetInput;
      if (restore) restore();
      if (replacement.isSelected != (!newRoute || !routeSpecific)) return 10;
      if (replacement.isSelected && (replacement.draft != "600" ||
          replacement.cursor != 1 || replacement.anchor != 2)) return 11;
      *field = nullptr;
    }
    TextInputBox old, other, replacement;
    replacement.isSelected = other.isSelected = false;
    old.draft = "49";
    scene.volumeInputs = {{&old, 3}};
    const auto restore = scene.captureLayoutEdit();
    scene.volumeInputs = {{&other, 1}, {&replacement, 3}};
    if (!restore) return 12;
    restore();
    if (!replacement.isSelected || replacement.draft != "49" || other.isSelected) return 13;
    scene.volumeInputs.clear();
    scene.visibleTimeInput = &old;
    scene.context.settings.visibleTimeUseMilliseconds = true;
    if (scene.captureLayoutEdit()) return 14;
    scene.context.settings.visibleTimeUseMilliseconds = false;
    scene.context.profileManager.id = "new player";
    if (scene.captureLayoutEdit()) return 15;
  }
  // Dynamically constructed numeric editors lack a stable destination in
  // a new view tree. Resolve them against the original field before deletion.
  for (bool newRoute : {false, true}) {
    SettingsScene scene;
    ScrollView scroll;
    scroll.setContentView(new View());
    scene.views.push_back(&scroll);
    TextInputBox input;
    scroll.getContentView()->children.push_back(&input);
    int commits = 0;
    input.onSubmitCallbacks.push_back([](const std::string &) { std::abort(); });
    input.onEditingFinishedCallbacks.push_back([&](const std::string &value) {
      if (value == "37") ++commits;
    });
    scene.lastLayoutWidth = -1; // An unrelated action changed the selection.
    if (scene.captureLayoutEdit() || commits || !input.getSelected()) return 16;
    scene.lastLayoutWidth = newRoute ? -1 : 1024;
    scene.context.settings.bluetooth = newRoute;
    scene.context.profileManager.id = "other";
    if (scene.captureLayoutEdit() || commits || !input.getSelected()) return 17;
    scene.context.profileManager.id = "player";
    if (scene.captureLayoutEdit() || commits != 1 || input.getSelected()) return 18;
    if (scene.captureLayoutEdit() || commits != 1 || !scene.appearanceColorPopup) return 19;
  }
  // Cover a plain child, settings scroll content, and nested preview content.
  for (int scrollDepth = 0; scrollDepth <= 2; ++scrollDepth) {
    View root;
    ScrollView emptyScroll, settingsScroll;
    TextInputBox input;
    root.children.push_back(&emptyScroll);
    View *container = &root;
    if (scrollDepth > 0) {
      root.children.push_back(&settingsScroll);
      settingsScroll.setContentView(new View());
      container = settingsScroll.getContentView();
    }
    ScrollView previewScroll;
    if (scrollDepth > 1) {
      container->children.push_back(&previewScroll);
      previewScroll.setContentView(new View());
      container = previewScroll.getContentView();
    }
    container->children.push_back(&input);
    SettingsScene scene{{&root}};
    OverlayPortal portal;
    scene.overlayPortal = &portal;
    int orientation = 0;
    int commits = 0;
    std::array<int, 2> storedValues{10, 20};
    input.onEditingFinishedCallbacks.push_back([&](const std::string &value) {
      storedValues[orientation] = std::stoi(value);
      ++commits;
    });
    scene.onPresentationOrientationWillChange();
    if (scene.appearanceColorPopup || scene.appearanceColorApply || scene.appearanceColorPreview ||
        scene.previewRestores != 1 || !portal.dismissed) {
      std::cerr << "Rotation must discard the color draft before changing orientation";
      return 1;
    }
    orientation = 1;
    scene.onPresentationOrientationWillChange();
    if (storedValues[0] != 37 || storedValues[1] != 20 || commits != 1 ||
        input.getSelected()) {
      std::cerr << "Unfinished edit was not committed to its original orientation"
                << " at scroll depth " << scrollDepth << '\n';
      return 1;
    }
  }
}
'''.replace("PRODUCTION_METHODS", methods).replace(
            "PRODUCTION_CONTENT_ACCESSOR",
            extract((root / "src/view/ScrollView.h").read_text(),
                    "View *getContentView() const"))
        compiler = FixtureCompiler.from_environment()
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "settings_rotation.cpp"
            executable = Path(directory) / ("settings_rotation" + compiler.executable_suffix)
            source.write_text(fixture)
            compiler.build([str(source)], executable, directory, standard=20, includes=[str(root / "src")])
            result = subprocess.run([str(executable)], cwd=directory,
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
