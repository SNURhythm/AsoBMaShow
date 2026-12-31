#pragma once

#include "../rendering/Color.h"
#include "../i18n/Localization.h"
#include "View.h"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class Button;
class OverlayPortal;
class ScrollView;
class TextView;

class DropdownView : public View {
public:
  static constexpr float kDefaultWidth = 160.0f;

  struct Option {
    std::string id;
    i18n::Text label;
    bool available = true;
    std::optional<Color> leadingColor;
  };

  struct State {
    i18n::Text label;
    std::string selectedId;
    std::vector<Option> options;
    bool open = false;
    bool enabled = true;
    // Zero lets the menu fit its content up to the safe viewport bounds.
    int maxVisibleItems = 0;
    float menuWidth = 0.0f;
  };

  struct Callbacks {
    std::function<void(bool)> onOpenChanged;
    std::function<void(const std::string &)> onOptionSelected;
    std::function<bool(const std::string &)> onOptionSelectedResult;
  };

  explicit DropdownView(Callbacks callbacks, OverlayPortal *portal = nullptr);
  ~DropdownView() override;

  void refresh(const State &state);
  void focusTrigger();
  // A positive width fixes the trigger allocation; the popup can remain wider.
  void setTriggerWidth(float width);
  void onLayout() override;
  // A modal containing a scroll viewport can forward presses outside that viewport.
  void dismissOnOutsidePress(const SDL_Event &event);

private:
  struct OptionButton {
    Button *button = nullptr;
    View *indicator = nullptr;
    TextView *text = nullptr;
    std::string id;
    bool available = true;
    std::optional<Color> leadingColor;
  };

  Callbacks callbacks;
  OverlayPortal *overlayPortal = nullptr;
  State current;
  Button *triggerButton = nullptr;
  View *triggerIndicator = nullptr;
  TextView *triggerText = nullptr;
  TextView *triggerIcon = nullptr;
  ScrollView *menuScroll = nullptr;
  View *menuContent = nullptr;
  std::vector<OptionButton> optionButtons;
  std::optional<State> pendingRefresh;
  std::shared_ptr<bool> lifetimeToken = std::make_shared<bool>(true);
  bool placementUpdating = false;
  bool deferredSelectionRevealScheduled = false;
  bool menuOwnedByPortal = false;
  bool dispatchingOptionCallback = false;
  bool deferredRefreshScheduled = false;
  bool deferredOptionViewClearScheduled = false;
  float lastTriggerHeight = 0.0f;
  float resolvedWidth = kDefaultWidth;
  float triggerWidth = 0.0f;
  mutable std::optional<float> cachedPreferredWidth;
  mutable std::uint64_t preferredWidthLanguageRevision = 0;

  void buildView();
  void applyRefresh(State state);
  void rebuildOptions();
  void clearOptionViews();
  void refreshVisualState();
  void refreshWidths();
  void refreshDensity();
  void setOpen(bool open);
  void updateMenuPlacement();
  void scheduleDeferredRefresh();
  void scheduleOptionViewClear();
  void scheduleSelectionReveal();
  [[nodiscard]] float preferredWidth() const;
  [[nodiscard]] std::string selectedLabel() const;
  [[nodiscard]] std::optional<Color> selectedLeadingColor() const;
  [[nodiscard]] bool optionsMatch(const std::vector<Option> &options) const;
  [[nodiscard]] bool refreshRequiresOptionRebuild(const State &state) const;
  [[nodiscard]] bool pointInsideOpenArea(float uiX, float uiY) const;
  [[nodiscard]] static bool optionSelectable(const State &state,
                                             const Option &option) {
    return state.enabled && option.available;
  }
  static bool refreshIndicator(View *indicator,
                               const std::optional<Color> &color);
  bool handleEventsImpl(SDL_Event &event) override;
  void onMove(int newX, int newY) override;
  void onThemeChanged() override;
  void onLanguageChanged() override;
};
