#include "../rendering/ResponsiveUi.h"
#include "../rendering/UiSafeArea.h"
#include "../i18n/Localization.h"
#include "MainMenuPlayOptionsModal.h"
#include "../music_select/MusicSelectEventController.h"
#include "../music_select/MusicSelectInputProcessor.h"
#include "../replay/ReplayOption.h"

#include "../rendering/common.h"
#include "../view/BlockingOverlayView.h"
#include "../view/Button.h"
#include "../view/OverlayPortal.h"
#include "../view/ScrollView.h"
#include "../view/TextView.h"
#include "../view/AppTheme.h"

#include <algorithm>
#include <utility>

namespace {
constexpr const char *kFontPath = app_theme::font;

Color modalPanelBorder() {
  return app_theme::hairlineStrong();
}

Button *makeCloseButton() {
  auto *button = new Button(0, 0, 132, rendering::compactMenuCanvasActive ? rendering::compactTouchTarget : 48);
  auto *text = new TextView(kFontPath, 20);
  text->setLocalizedText(i18n::message("menu.play_options.close.label"));
  text->setAlign(TextView::CENTER);
  text->setVAlign(TextView::MIDDLE);
  text->setThemedColor(
      [] { return app_theme::textOn(app_theme::control()); });
  button->setContentView(text);
  button->setStyledBorderWidth(1);
  button->setCornerRadius(app_theme::controlRadius());
  button->setThemedBackgroundColors(app_theme::control, app_theme::controlHover,
                                    app_theme::controlPressed);
  button->setThemedBorderColors(
      [] { return app_theme::withAlpha(app_theme::hairlineStrong(), 150); },
      [] { return app_theme::withAlpha(app_theme::hairlineStrong(), 190); },
      [] { return app_theme::withAlpha(app_theme::hairlineStrong(), 220); });
  return button;
}
} // namespace

std::unique_ptr<MainMenuPlayOptionsModal>
MainMenuPlayOptionsModal::Create(View *parent,
                                 PlayOptionsPanelCallbacks callbacks,
                                 OverlayPortal *overlayPortal) {
  if (parent == nullptr) return nullptr;

  const float availablePanelWidth =
      std::max(300.0f, static_cast<float>(rendering::window_width) - 48.0f);
  const float panelWidth = std::min(760.0f, availablePanelWidth);
  constexpr float kPanelPadding = 18.0f;
  constexpr float kScrollRightPadding = 18.0f;
  const float contentWidth = panelWidth - kPanelPadding * 2.0f;
  const float optionWidth = std::max(0.0f, contentWidth - kScrollRightPadding);
  const float availablePanelHeight =
      std::max(240.0f, static_cast<float>(rendering::window_height) - 72.0f);
  const float panelHeight = std::min(820.0f, availablePanelHeight);

  auto modal = std::unique_ptr<MainMenuPlayOptionsModal>(
      new MainMenuPlayOptionsModal());
  auto *root = new BlockingOverlayView(0, 0, rendering::window_width,
                                       rendering::window_height);
  root->setPositionType(YGPositionTypeAbsolute);
  root->setPosition(Edge::Left, 0);
  root->setPosition(Edge::Top, 0);
  root->setZIndex(1000);
  root->setVisible(false);
  root->addNavigationExtension([raw = modal.get()](const MusicSelectInputAction &action, View *) {
    return raw->handleShortcut(action);
  });
  root->addNavigationExtension([raw = modal.get()](NavigationAction action, int, View *) {
    // Held chords own the deck. A repeated key must not also move the
    // cursor or press the focused control between two adjustment ticks.
    if (raw->heldPanel_) return true;
    if (action != NavigationAction::Options) return false;
    raw->hide();
    return true;
  });
  root->setFlexDirection(FlexDirection::Column);
  root->setAlignItems(YGAlignCenter);
  root->setJustifyContent(YGJustifyCenter);
  root->setThemedBackgroundColor(app_theme::scrim);

  auto *panel = new View();
  panel->setName("playOptionsModalPanel");
  panel->setWidth(panelWidth)
      ->setHeight(panelHeight)
      ->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setGap(0)
      ->setPadding(Edge::All, 0)
      ->setThemedBackgroundColor(app_theme::panelStrong)
      ->setCornerRadius(app_theme::panelRadius())
      ->setThemedBorderColor(modalPanelBorder)
      ->setBorderWidth(1);

  const auto addRule = [](View *region, Edge edge) {
    auto *rule = new View();
    rule->setPositionType(YGPositionTypeAbsolute);
    rule->setPosition(Edge::Left, 0)->setPosition(edge, 0);
    rule->setWidthPercent(100)->setHeight(1);
    rule->setThemedBackgroundColor(app_theme::hairline);
    region->addView(rule);
  };
  auto *header = new View();
  header->setHeight(64)->setFlexShrink(0);
  header->setPadding(Edge::Left, kPanelPadding);
  header->setPadding(Edge::Right, kPanelPadding);
  header->setJustifyContent(YGJustifyCenter);
  auto *title = new TextView(app_theme::boldFont, 26, TextView::FontWeight::Bold);
  modal->title_ = title;
  title->setAutoFitText(true);
  title->setLocalizedText(i18n::message("menu.play_options.play_options.label"));
  title->setThemedColor(app_theme::textPrimary);
  title->setHeight(36);
  header->addView(title);
  addRule(header, Edge::Bottom);
  panel->addView(header);

  auto *scrollView = new ScrollView(0, 0, static_cast<int>(contentWidth), 1);
  scrollView->setName("playOptionsModalScroll");
  scrollView->setWidth(contentWidth);
  scrollView->setFlex(1.0f);
  scrollView->setMinHeight(0);
  scrollView->setMargin(Edge::Left, kPanelPadding);
  scrollView->setMargin(Edge::Right, kPanelPadding);
  scrollView->setContentPadding(Edge::Top, 12);
  scrollView->setContentPadding(Edge::Bottom, 12);
  scrollView->setContentPadding(Edge::Right, kScrollRightPadding);

  auto *optionsContent = new View();
  optionsContent->setFlexDirection(FlexDirection::Column);
  optionsContent->setAlignItems(YGAlignStretch);
  optionsContent->setGap(12);
  optionsContent->setWidth(optionWidth);

  const std::size_t columns = !rendering::compactMenuCanvasActive && optionWidth >= 620.0f ? 4U : 2U;
  auto *options = new PlayOptionsPanelView(
      std::move(callbacks),
      {.width = optionWidth,
       .playOptionColumns = static_cast<int>(columns),
       .showGauge = true,
       .showLaneOrder = false,
       .showPacemaker = true},
      overlayPortal);
  optionsContent->addView(options);
  scrollView->setContentView(optionsContent);
  panel->addView(scrollView);

  auto *footer = new View();
  footer->setName("playOptionsModalFooter");
  footer->setFlexDirection(FlexDirection::Row);
  footer->setJustifyContent(YGJustifyFlexEnd);
  footer->setAlignItems(YGAlignCenter);
  footer->setHeight(rendering::compactMenuCanvasActive ? 82 : 72)->setFlexShrink(0);
  footer->setPadding(Edge::Left, kPanelPadding);
  footer->setPadding(Edge::Right, kPanelPadding);
  addRule(footer, Edge::Top);
  auto *close = makeCloseButton();
  close->setName("playOptionsModalClose");
  close->setOnClickListener([raw = modal.get()] { raw->hide(); });
  close->setBackAction();
  footer->addView(close);
  panel->addView(footer);

  root->addView(panel);
  parent->addView(root);
  modal->root_ = root;
  modal->scroll_ = scrollView;
  modal->panel_ = options;
  return modal;
}

void MainMenuPlayOptionsModal::refresh(const PlayOptionsPanelState &state) {
  assistLocked_ = state.assistOptionLocked;
  speedLocked_ = state.scrollSpeedLocked;
  doublePlayLocked_ = state.doublePlayLocked;
  if (panel_ != nullptr) panel_->refresh(state);
}

void MainMenuPlayOptionsModal::bindSelectorSettings(
    AppSettings &settings, std::function<void(const MusicSelectInputAction &)> changed) {
  settings_ = &settings;
  settingChanged_ = std::move(changed);
}

// Options without a dedicated control use the same settings and cycles as
// the skinned selector. Show the result in the heading until the next chord.
void MainMenuPlayOptionsModal::applySelectorSetting(const MusicSelectInputAction &action) {
  using A = MusicSelectInputActionKind;
  auto &settings = *settings_;
  const auto showSwitch = [this](std::string label, bool enabled) {
    title_->setText(label + (enabled ? "   ON" : "   OFF"));
  };
  if (action.kind == A::Event) {
    switch (action.value) {
    case 43:
    case 54: if (doublePlayLocked_) return; break;
    case 55: if (speedLocked_) return; break;
    case 72:
    case 74:
    case 75: break;
    default: return;
    }
    MusicSelectEventContext context{.settings = settings, .hasSelectedPlayConfig = true};
    auto result = MusicSelectEventController::execute(
        context, action.value, {}, action.argument1, action.argument2);
    if (!result.settingsChanged) return;
    switch (action.value) {
    case 43:
      title_->setText("2P   " + std::string(
          replay::beatorajaReplayOptionName(settings.skinPlayer2RandomOption).value_or("NORMAL")));
      break;
    case 54:
      // Battle has no native gameplay equivalent. Keep the two playable states.
      if (settings.skinDoublePlayOption > 1) settings.skinDoublePlayOption = 0;
      title_->setText(settings.skinDoublePlayOption ? "DP   FLIP" : "DP   NORMAL");
      break;
    case 55: {
      constexpr std::array modes{"OFF", "START", "MAX", "MAIN", "MIN"};
      title_->setText(std::string("HS-FIX   ") + modes[static_cast<int>(settings.hispeedFixMode)]);
      break;
    }
    case 72: {
      constexpr std::array modes{"ON", "AUTO", "OFF"};
      title_->setText(std::string("BGA   ") + modes[settings.skinBgaMode]);
      break;
    }
    case 74:
      title_->setText("TIMING   " + std::to_string(settings.notesDisplayTimingMilliseconds) + " ms");
      break;
    case 75: showSwitch("AUTO TIMING", settings.notesDisplayTimingAutoAdjust); break;
    }
  } else {
    if (assistLocked_ || !MusicSelectEventController::toggle(settings, action.kind)) return;
    switch (action.kind) {
    case A::ToggleCustomJudge: showSwitch("CUSTOM JUDGE", settings.customJudge); break;
    case A::ToggleConstant: showSwitch("CONSTANT", settings.scrollMode == 1); break;
    case A::ToggleShowJudgeArea: showSwitch("JUDGE AREA", settings.showJudgeArea); break;
    case A::ToggleLegacyNote: showSwitch("LEGACY NOTE", settings.longNoteModifierMode == 1); break;
    case A::ToggleMarkProcessedNote: showSwitch("MARK NOTE", settings.markProcessedNotes); break;
    case A::ToggleNoMine: showSwitch("NO MINE", settings.mineMode == 1); break;
    default: break;
    }
  }
  if (settingChanged_) settingChanged_(action);
}

bool MainMenuPlayOptionsModal::handleShortcut(const MusicSelectInputAction &action) {
  using A = MusicSelectInputActionKind;
  if (action.kind == A::SetPanel) {
    if (!action.value && !heldPanel_) return false;
    if (!heldPanel_) temporary_ = !root_->getVisible();
    heldPanel_ = action.value;
    title_->setLocalizedText(i18n::message("menu.play_options.play_options.label"));
    if (!heldPanel_) {
      if (temporary_) hide();
    } else {
      show(heldPanel_ == 1 ? PlayOptionsSection::Gauge :
           heldPanel_ == 2 ? PlayOptionsSection::Assist : PlayOptionsSection::Speed);
    }
    return true;
  }
  if (!heldPanel_ && !(action.kind == A::Event && action.value == 308)) return false;
  if (panel_->handleShortcut(action)) {
    title_->setLocalizedText(i18n::message("menu.play_options.play_options.label"));
  } else if (settings_) applySelectorSetting(action);
  return true;
}

void MainMenuPlayOptionsModal::show(PlayOptionsSection section) {
  if (root_ == nullptr) return;
  resize(rendering::window_width, rendering::window_height);
  root_->setVisible(true);
  root_->applyYogaLayout();
  panel_->scrollToSection(*scroll_, section);
  if (heldPanel_) panel_->focusSection(section);
}

void MainMenuPlayOptionsModal::hide() {
  if (root_ == nullptr) return;
  heldPanel_ = 0;
  temporary_ = false;
  if (panel_ != nullptr) panel_->closeDropdowns();
  root_->setVisible(false);
}

void MainMenuPlayOptionsModal::resize(int width, int height) {
  if (root_ == nullptr) return;
  root_->setSize(width, height);
  View::LayoutBatchScope layoutBatch;
  const auto safe = rendering::uiSafeAreaInsets();
  root_->setPadding(Edge::Top, safe.top)->setPadding(Edge::Bottom, safe.bottom);
  root_->setPadding(Edge::Left, safe.left)->setPadding(Edge::Right, safe.right);
  const float panelWidth = std::max(240.0f, std::min(760.0f, float(width - safe.left - safe.right - 24)));
  const float panelHeight = std::max(200.0f, std::min(820.0f, float(height - safe.top - safe.bottom - 24)));
  root_->findViewByName("playOptionsModalPanel")->setWidth(panelWidth)->setHeight(panelHeight);
  scroll_->setWidth(panelWidth - 36);
  scroll_->getContentView()->setWidth(panelWidth - 54);
  panel_->setWidth(panelWidth - 54);
  const bool compact = rendering::compactMenuCanvasActive;
  root_->findViewByName("playOptionsModalFooter")->setHeight(compact ? 82 : 72);
  root_->findViewByName("playOptionsModalClose")->setHeight(compact ? rendering::compactTouchTarget : 48);
  scroll_->refreshContentLayout();
}
