#define ASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS 1
#include <atomic>
#include <cassert>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

struct View {
  inline static std::map<const View *, unsigned> live;
  inline static unsigned serial = 0;
  unsigned generation = ++serial;
  std::string text;
  i18n::Text localizedText;
  View() { live[this] = generation; }
  ~View() { live.erase(this); }
  void setText(const std::string &value) { text = value; localizedText = value; }
  void setLocalizedText(const i18n::Text &value) { localizedText = value; text = value.resolve(); }
  void setEditingText(const std::string &value) { text = value; }
  const std::string &getText() const { return text; }
  float scrollOffset = 0;
  float getScrollOffset() { return scrollOffset; }
  void setScrollOffset(float value) { scrollOffset = value; }
};
using ScrollView = View;
struct TrackedInput {
  View *pointer = nullptr;
  unsigned generation = 0;
  inline static int staleAccesses = 0;
  TrackedInput &operator=(View *value) {
    pointer = value;
    generation = value ? value->generation : 0;
    return *this;
  }
  bool operator==(std::nullptr_t) const { return pointer == nullptr; }
  View *operator->() const {
    const auto found = View::live.find(pointer);
    if (found == View::live.end() || found->second != generation) {
      ++staleAccesses;
      static View rejected;
      return &rejected;
    }
    return pointer;
  }
};
struct Pick { bool succeed; std::string path, bookmark; };
struct Picker {
  std::promise<void> gate;
  std::future<void> released = gate.get_future();
  std::future<Pick> result;
  std::atomic_bool entered = false;
  void request(bool cancelled) {
    result = std::async(std::launch::async, [this, cancelled] {
      entered = true;
      released.wait();
      return Pick{!cancelled, cancelled ? "" : "chosen/sounds", "bookmark"};
    });
    while (!entered) std::this_thread::yield();
  }
  bool active() { return result.valid() && result.wait_for(std::chrono::seconds(0)) != std::future_status::ready; }
  std::optional<Pick> consume() {
    return result.valid() ? std::optional<Pick>(result.get()) : std::nullopt;
  }
  void release() { gate.set_value(); result.wait(); }
};
struct SafeAreaInsets { int top = 0, left = 0, bottom = 0, right = 0; };
SafeAreaInsets getSafeAreaInsetsUi() { return {}; }
namespace rendering { int window_width = 1280, window_height = 720; }
struct SettingsScene {
  struct {
    struct { std::string skinSelectSoundSetPath = "original", skinSelectSoundSetBookmark; } settings;
  } context;
  VIEW_FIELDS
  TrackedInput skinSelectSoundSetInput;
  std::vector<View *> volumeInputs;
  std::vector<View *> views;
  std::unique_ptr<Picker> soundSetFolderPicker = std::make_unique<Picker>();
  bool gameplaySkinControlsBuiltDisabled = false;
  STATUS_FIELD
  int lastLayoutWidth = -1, lastLayoutHeight = -1;
  int lastSafeTop = 0, lastSafeLeft = 0, lastSafeBottom = 0, lastSafeRight = 0;
  int activeTab = 1, lastLaidOutTab = -1;
  bool previewActive = false, lastLaidOutPreviewActive = false;
  bool previewPanelFolded = false;
  bool settingsScrollResetRequested = false;
  float lastLayoutScrollOffset = 0.0F;
  float lastTabRailScrollOffset = 0.0F;
  int previewPanelPage = 0, lastLaidOutPreviewPanelPage = 0;
  View *visibleScroll = nullptr;
  View *visibleTabRail = nullptr;
  int saves = 0;
  void persistSettings() { ++saves; }
  void finishSoundEdit() {
    auto *soundSetInput = skinSelectSoundSetInput.pointer;
    SOUND_EDIT_BODY
  }
  void revealSettingsSearchResult() {} // No search is pending in the picker fixture.
  void initView() {
    visibleTabRail = nullptr;
    rootLayout = new View;
    views.push_back(rootLayout);
    if (previewActive) {
      if (previewPanelFolded) {
        visibleScroll = nullptr;
        return;
      }
      PREVIEW_SCROLL_BINDING
      visibleScroll = previewScroll;
      views.push_back(previewScroll);
    } else {
      TAB_RAIL_SCROLL_BINDING
      visibleTabRail = tabRail;
      views.push_back(tabRail);
      scrollView = new View;
      visibleScroll = scrollView;
      views.push_back(scrollView);
    }
    if (activeTab == 1) {
      auto *input = new View;
      views.push_back(input);
      input->setEditingText(context.settings.skinSelectSoundSetPath);
      skinSelectSoundSetInput = input;
      gameplaySkinUiMessageText = new View;
      views.push_back(gameplaySkinUiMessageText);
    } else if (activeTab == 0) {
      auto *volume = new View;
      views.push_back(volume);
      volumeInputs.push_back(volume);
    }
  }
  void resetViewState();
  std::function<void()> captureLayoutEdit() { return {}; }
  void ensureLayoutUpToDate();
  void applyPendingSoundSetFolderPick();
};
SCENE_METHODS

int failures = 0;
void expect(bool condition, const char *message) {
  if (!condition) { ++failures; std::cerr << message << '\n'; }
}
int main() {
  {
    SettingsScene scene;
    scene.ensureLayoutUpToDate();
    scene.visibleTabRail->setScrollOffset(240);
    scene.visibleScroll->setScrollOffset(375);
    scene.activeTab = 2;
    scene.lastLayoutWidth = -1;
    scene.ensureLayoutUpToDate();
    expect(scene.visibleTabRail->getScrollOffset() == 240,
           "switching settings tabs preserves the navigation list scroll");
    expect(scene.visibleScroll->getScrollOffset() == 0,
           "a different settings tab starts its own content at the top");
    scene.visibleTabRail->setScrollOffset(180);
    scene.lastLayoutWidth = -1;
    scene.ensureLayoutUpToDate();
    expect(scene.visibleTabRail->getScrollOffset() == 180,
           "rebuilding the same settings tab preserves navigation scroll");
    scene.previewActive = true;
    scene.lastLayoutWidth = -1;
    scene.ensureLayoutUpToDate();
    scene.previewActive = false;
    scene.lastLayoutWidth = -1;
    scene.ensureLayoutUpToDate();
    expect(scene.visibleTabRail->getScrollOffset() == 180,
           "returning from preview retains the hidden navigation list position");
    scene.resetViewState();
    expect(scene.views.empty() && !scene.tabRailScrollView && !scene.scrollView,
           "teardown must remove both scroll bindings before the scene can be reused");
    scene.ensureLayoutUpToDate();
    expect(scene.tabRailScrollView == scene.visibleTabRail &&
               scene.tabRailScrollView->getScrollOffset() == 180,
           "reopening reads the retained scroll value and binds the new navigation list");
    scene.resetViewState();
  }
  {
    SettingsScene scene;
    scene.previewActive = true;
    scene.previewPanelPage = 1;
    scene.ensureLayoutUpToDate();
    scene.visibleScroll->setScrollOffset(375);
    for (int reload = 0; reload < 3; ++reload) {
      scene.lastLayoutWidth = -1;
      scene.ensureLayoutUpToDate();
      expect(scene.visibleScroll->getScrollOffset() == 375,
             "preview session and catalog reloads preserve the displayed panel scroll");
    }
    scene.previewPanelFolded = true;
    for (int reload = 0; reload < 3; ++reload) {
      scene.lastLayoutWidth = -1;
      scene.ensureLayoutUpToDate();
    }
    scene.previewPanelFolded = false;
    scene.lastLayoutWidth = -1;
    scene.ensureLayoutUpToDate();
    expect(scene.visibleScroll->getScrollOffset() == 375,
           "hiding, rebuilding, and showing the preview panel retains its scroll");
    scene.previewPanelPage = 2;
    scene.lastLayoutWidth = -1;
    scene.ensureLayoutUpToDate();
    expect(scene.visibleScroll->getScrollOffset() == 0,
           "another preview page does not inherit the previous page's scroll");
    scene.visibleScroll->setScrollOffset(250);
    scene.previewActive = false;
    scene.lastLayoutWidth = -1;
    scene.ensureLayoutUpToDate();
    expect(scene.visibleScroll->getScrollOffset() == 0,
           "leaving preview does not apply its panel offset to normal settings");
    scene.resetViewState();
  }
  for (bool sameTab : {false, true}) {
    for (bool cancelled : {false, true}) {
      i18n::setLanguage(i18n::Language::English);
      SettingsScene scene;
      scene.ensureLayoutUpToDate();
      const auto deletedGeneration = scene.skinSelectSoundSetInput.generation;
      scene.soundSetFolderPicker->request(cancelled);
      scene.applyPendingSoundSetFolderPick();
      expect(scene.saves == 0, "active picker must not publish before its gate opens");
      scene.activeTab = sameTab ? 1 : 0;
      scene.lastLayoutWidth = -1;
      scene.ensureLayoutUpToDate();
      if (sameTab) {
        expect(scene.skinSelectSoundSetInput.generation != deletedGeneration,
               "same-tab rebuild must bind a new live input");
      } else {
        expect(scene.skinSelectSoundSetInput == nullptr,
               "real reset must clear the destroyed sound-set view pointer");
      }
      scene.soundSetFolderPicker->release();
      scene.applyPendingSoundSetFolderPick();
      expect(scene.context.settings.skinSelectSoundSetPath == (cancelled ? "original" : "chosen/sounds"),
             "late picker success must persist settings even without the skin tab");
      expect(scene.context.settings.skinSelectSoundSetBookmark == (cancelled ? "" : "bookmark"),
             "late picker must preserve its bookmark without touching dead controls");
      expect(scene.saves == (cancelled ? 0 : 1), "cancellation must not persist changes");
      if (sameTab) {
        expect(scene.skinSelectSoundSetInput->text == (cancelled ? "original" : "chosen/sounds"),
               "late result must update only the rebuilt live control");
      }
      if (!cancelled) {
        const i18n::Text retained = scene.gameplaySkinUiMessage;
        i18n::setLanguage(i18n::Language::Japanese);
        expect(retained.resolve() == "サウンドセットのフォルダーを変更しました: chosen/sounds",
               "sound folder feedback retains its message and raw path after switching language");
        if (sameTab) {
          expect(scene.gameplaySkinUiMessageText->localizedText.resolve() == retained.resolve(),
                 "visible sound folder feedback retains the same descriptor");
          scene.finishSoundEdit();
          expect(scene.saves == 1 && scene.context.settings.skinSelectSoundSetBookmark == "bookmark",
                 "ending an unchanged text edit preserves folder access without saving");
          scene.skinSelectSoundSetInput->setEditingText("manual/path");
          scene.finishSoundEdit();
          expect(scene.saves == 2 && scene.context.settings.skinSelectSoundSetBookmark.empty() &&
                     scene.context.settings.skinSelectSoundSetPath == "manual/path",
                 "a different path is saved once and clears the previous folder access");
        }
      }
      expect(TrackedInput::staleAccesses == 0, "late picker must never dereference a deleted view");
      scene.resetViewState();
      expect(scene.skinSelectSoundSetInput == nullptr, "teardown must invalidate the sound-set view pointer");
      expect(scene.volumeInputs.empty(), "teardown must discard bindings to destroyed volume inputs");
    }
  }
  return failures == 0 ? 0 : 1;
}
