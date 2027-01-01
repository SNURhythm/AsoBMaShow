#include "NewcomerTutorialView.h"

#include "../i18n/Localization.h"
#include "../rendering/ResponsiveUi.h"
#include "../rendering/common.h"
#include "../view/Button.h"
#include "../view/SelectorButtonContent.h"
#include "../view/TextView.h"
#include "../view/AppTheme.h"
#include "../view/ViewVisibility.h"

#include <algorithm>
#include <utility>

namespace {
constexpr std::array<const char *, 5> kLanguages{"en", "ko", "ja", "zh-Hans", "zh-Hant"};
constexpr std::array<const char *, 5> kLanguageNames{"English", "한국어", "日本語", "简体中文", "繁體中文"};

int controlHeight() {
  return rendering::compactMenuCanvasActive ? rendering::compactTouchTarget : 52;
}

TextView *label(int size) {
  auto *text = new TextView(size >= 26 ? app_theme::boldFont : app_theme::font, size);
  text->setThemedColor(app_theme::textPrimary);
  text->setVAlign(TextView::MIDDLE);
  return text;
}

Button *buttonBase() {
  auto *result = new Button();
  result->setHeight(controlHeight())->setFlex(1)->setCornerRadius(app_theme::controlRadius());
  result->setThemedBackgroundColors(app_theme::control, app_theme::controlHover,
                                    app_theme::controlPressed);
  result->setThemedBorderColors(app_theme::hairlineStrong, app_theme::accentBorder,
                                app_theme::accentBorderStrong);
  result->setStyledBorderWidth(1);
  return result;
}

Button *button(const i18n::Text &caption, TextView **textOut = nullptr) {
  auto *result = buttonBase();
  auto *text = label(22);
  text->setAlign(TextView::CENTER);
  text->setLocalizedText(caption);
  result->setContentView(text);
  if (textOut) *textOut = text;
  return result;
}

void place(View *view, float x, float y, float width, float height) {
  view->setPositionType(YGPositionTypeAbsolute);
  view->setPosition(Edge::Left, x);
  view->setPosition(Edge::Top, y);
  view->setSize(std::max(0.0F, width), std::max(0.0F, height));
}
} // namespace

NewcomerTutorialView::NewcomerTutorialView(NewcomerTutorialCallbacks callbacks,
                                          NewcomerTutorialOptions options)
    : callbacks_(std::move(callbacks)), importChoices_(options.importChoices) {
  View::LayoutBatchScope batch;
  // Keep tip numbers stable if the library changes during the tour.
  if (options.showTables) steps_.push_back(NewcomerTutorialStep::Tables);
  steps_.push_back(NewcomerTutorialStep::Download);
  steps_.push_back(NewcomerTutorialStep::PlayOptions);
  savedLanguage_ = i18n::isLanguagePreference(options.languagePreference)
                       ? options.languagePreference : "system";
  requestedLanguage_ = savedLanguage_;
  setPositionType(YGPositionTypeAbsolute);
  setPosition(Edge::Left, 0);
  setPosition(Edge::Top, 0);
  setZIndex(2000);
  for (auto *&scrim : scrims_) {
    scrim = new View();
    scrim->setThemedBackgroundColor(app_theme::scrim);
    addView(scrim);
  }
  highlight_ = new View();
  highlight_->setThemedBorderColor(app_theme::cyan);
  highlight_->setBorderWidth(3)->setCornerRadius(app_theme::controlRadius());
  addView(highlight_);

  panel_ = new View();
  panel_->setFlexDirection(FlexDirection::Column)
      ->setPadding(Edge::All, 24)->setGap(12)
      ->setThemedBackgroundColor(app_theme::panelStrong)
      ->setThemedBorderColor(app_theme::accentBorderStrong)
      ->setBorderWidth(1)->setCornerRadius(app_theme::panelRadius());
  progress_ = label(18);
  progress_->setName("tutorialProgress");
  progress_->setHeight(32)->setFlexShrink(0);
  progress_->setThemedColor(app_theme::textSecondary);
  panel_->addView(progress_);
  title_ = label(30);
  title_->setWrap(true);
  title_->setFlexShrink(0);
  panel_->addView(title_);
  body_ = label(22);
  body_->setName("tutorialBody");
  body_->setWrap(true);
  body_->setVAlign(TextView::TOP);
  // Keep the text intrinsically measured: a flex-sized text node can have
  // both dimensions resolved without Yoga calling its wrapping measure hook.
  auto *bodySpace = new View();
  bodySpace->setFlex(1)->setFlexDirection(FlexDirection::Column);
  body_->setFlexShrink(0);
  bodySpace->addView(body_);
  panel_->addView(bodySpace);

  languages_ = new View();
  languages_->setFlexDirection(FlexDirection::Column)->setGap(8)->setFlexShrink(0);
  View *languageRow = nullptr;
  for (std::size_t i = 0; i < kLanguages.size(); ++i) {
    if (i == 0 || i == 3) {
      languageRow = new View();
      languageRow->setFlexDirection(FlexDirection::Row)->setGap(8)->setHeight(controlHeight());
      languages_->addView(languageRow);
    }
    auto &choice = languageButtons_[i];
    choice.button = buttonBase();
    choice.button->setName(std::string("tutorialLanguage:") + kLanguages[i]);
    auto *content = selector_button::makeContent(
        kLanguageNames[i], 22, &choice.caption, ui_icons::kCheck);
    content->setGap(5);
    auto *check = static_cast<TextView *>(content->findViewByName("selectorButtonIcon"));
    check->setThemedColor(app_theme::onAction);
    choice.check = check;
    choice.button->setContentView(content);
    choice.button->setOnClickListener([this, i] { chooseLanguage(kLanguages[i]); });
    languageRow->addView(choice.button);
  }
  panel_->addView(languages_);
  status_ = label(18);
  status_->setHeight(46);
  status_->setThemedColor(app_theme::coral);
  status_->setWrap(true);
  panel_->addView(status_);

  auto *footer = new View();
  footer->setFlexDirection(FlexDirection::Row)->setHeight(controlHeight())
      ->setFlexShrink(0)->setGap(10);
  auto *skipButton = button(i18n::message("tutorial.controls.skip"));
  skipButton->setName("tutorialSkip");
  skipButton->setOnClickListener([this] { skip(); });
  skipButton->setBackAction();
  footer->addView(skipButton);
  back_ = button(i18n::message("tutorial.controls.back"));
  back_->setName("tutorialBack");
  back_->setOnClickListener([this] { back(); });
  footer->addView(back_);
  auto *next = button(i18n::message("tutorial.controls.next"), &nextText_);
  next->setName("tutorialNext");
  next->setThemedBackgroundColors(app_theme::primaryAction,
                                  app_theme::primaryActionHover,
                                  app_theme::primaryActionPressed);
  nextText_->setThemedColor([] { return app_theme::textOn(app_theme::primaryAction()); });
  next->setOnClickListener([this] { advance(); });
  next->setDefaultFocus();
  footer->addView(next);
  panel_->addView(footer);
  addView(panel_);
  refresh();
}

bool NewcomerTutorialView::saveLanguage() {
  const bool alreadySaved = languageSaved_ && requestedLanguage_ == savedLanguage_;
  saveFailed_ = !alreadySaved && callbacks_.saveLanguage &&
                !callbacks_.saveLanguage(requestedLanguage_);
  if (!saveFailed_) {
    savedLanguage_ = requestedLanguage_;
    languageSaved_ = true;
  }
  refresh();
  return !saveFailed_;
}

void NewcomerTutorialView::chooseLanguage(const std::string &language) {
  if (std::find(kLanguages.begin(), kLanguages.end(), language) == kLanguages.end()) return;
  requestedLanguage_ = language;
  saveLanguage();
}

void NewcomerTutorialView::changeStep(std::size_t index) {
  index_ = index;
  saveFailed_ = false;
  if (callbacks_.stepChanged) callbacks_.stepChanged(step());
  refresh();
}

void NewcomerTutorialView::advance() {
  if (!getVisible()) return;
  if (step() == NewcomerTutorialStep::Language && !saveLanguage()) return;
  if (index_ + 1 == steps_.size()) {
    finish();
    return;
  }
  changeStep(index_ + 1);
}

void NewcomerTutorialView::back() {
  if (!getVisible() || index_ == 0) return;
  changeStep(index_ - 1);
}

void NewcomerTutorialView::finish() {
  saveFailed_ = callbacks_.complete && !callbacks_.complete();
  if (!saveFailed_) {
    setVisible(false);
    if (callbacks_.stepChanged) callbacks_.stepChanged(step());
  } else {
    refresh();
  }
}

void NewcomerTutorialView::skip() {
  if (!getVisible()) return;
  if (step() == NewcomerTutorialStep::Language && !saveLanguage()) return;
  finish();
}

void NewcomerTutorialView::onLanguageChanged() {
  BlockingOverlayView::onLanguageChanged();
  if (step() == NewcomerTutorialStep::Language) refresh();
}

void NewcomerTutorialView::refresh() {
  View::LayoutBatchScope batch;
  const bool language = step() == NewcomerTutorialStep::Language;
  const bool last = index_ + 1 == steps_.size();
  progress_->setLocalizedText(language ? i18n::message("tutorial.welcome.title")
      : i18n::message("tutorial.progress.label",
                      {{"step", std::to_string(index_)}, {"total", std::to_string(steps_.size() - 1)}}));
  switch (step()) {
  case NewcomerTutorialStep::Language:
    title_->setText("Language · 언어 · 言語 · 语言");
    body_->setLocalizedText(i18n::message("tutorial.language.body"));
    break;
  case NewcomerTutorialStep::Folder:
    title_->setLocalizedText(i18n::message("tutorial.folder.title"));
    body_->setLocalizedText(importChoices_
        ? i18n::message("tutorial.folder.copy_body", {
              {"add", i18n::message("menu.add_bms.label")},
              {"folder", i18n::message("menu.import_folder.label")},
              {"archive", i18n::message("menu.import_archive.label")},
              {"copy", i18n::message("menu.manage_files.copy.label")}})
        : i18n::message("tutorial.folder.body", {
              {"add", i18n::message("menu.add_bms.label")},
              {"songs", i18n::message("menu.all_songs.label")}}));
    break;
  case NewcomerTutorialStep::Tables:
    title_->setLocalizedText(i18n::message("tutorial.tables.title"));
    body_->setLocalizedText(i18n::message("tutorial.tables.body"));
    break;
  case NewcomerTutorialStep::Download:
    title_->setLocalizedText(i18n::message("tutorial.download.title"));
    body_->setLocalizedText(i18n::message("tutorial.download.body", {
        {"download", i18n::message("menu.find_bms.label")},
        {"play", i18n::message("menu.selector.play.label")}}));
    break;
  case NewcomerTutorialStep::PlayOptions:
    title_->setLocalizedText(i18n::message("tutorial.options.title"));
    body_->setLocalizedText(i18n::message("tutorial.options.body"));
    break;
  }
  view_visibility::setLayoutVisible(languages_, language);
  for (std::size_t i = 0; i < kLanguages.size(); ++i) {
    const bool selected = savedLanguage_ == "system"
                              ? i18n::languageForLocale(kLanguages[i]) == i18n::language()
                              : savedLanguage_ == kLanguages[i];
    auto &choice = languageButtons_[i];
    choice.button->setSelected(selected);
    view_visibility::setLayoutVisible(choice.check, selected);
    choice.caption->setThemedColor(selected ? app_theme::onAction : app_theme::textPrimary);
    choice.button->setThemedBackgroundColors(
        selected ? app_theme::primaryAction : app_theme::control,
        selected ? app_theme::primaryActionHover : app_theme::controlHover,
        selected ? app_theme::primaryActionPressed : app_theme::controlPressed);
    choice.button->setThemedBorderColors(
        selected ? app_theme::accentBorderStrong : app_theme::hairlineStrong,
        app_theme::accentBorder, app_theme::accentBorderStrong);
  }
  view_visibility::setLayoutVisible(back_, !language);
  nextText_->setLocalizedText(i18n::message(language ? "tutorial.controls.begin"
      : last ? "tutorial.controls.finish" : "tutorial.controls.next"));
  view_visibility::setLayoutVisible(status_, saveFailed_);
  status_->setLocalizedText(i18n::message("tutorial.save.error"));
  // Refresh the controls without re-entering our own language callback.
  panel_->propagateLanguageChange();
  // Tips can switch sides and change width. Measure the new copy at the
  // new width even when it matched the previous tip's bounds at the old one.
  YGNodeMarkDirty(title_->getNode());
  YGNodeMarkDirty(body_->getNode());
  updateLayout(rendering::window_width, rendering::window_height);
}

void NewcomerTutorialView::updateLayout(int width, int height) {
  if (!getVisible() || width <= 0 || height <= 0) return;
  View::LayoutBatchScope batch;
  setSize(width, height);
  View *target = step() == NewcomerTutorialStep::Language || !callbacks_.target
                     ? nullptr : callbacks_.target(step());
  const bool spotlight = target && target->getVisible() && target->getWidth() > 0 && target->getHeight() > 0;
  float left = 0, top = 0, right = 0, bottom = 0;
  if (spotlight) {
    left = std::clamp(static_cast<float>(target->getX() - 8), 0.0F, static_cast<float>(width));
    top = std::clamp(static_cast<float>(target->getY() - 8), 0.0F, static_cast<float>(height));
    right = std::clamp(static_cast<float>(target->getX() + target->getWidth() + 8), left, static_cast<float>(width));
    bottom = std::clamp(static_cast<float>(target->getY() + target->getHeight() + 8), top, static_cast<float>(height));
  }
  highlight_->setVisible(spotlight);
  place(highlight_, left, top, right - left, bottom - top);
  place(scrims_[0], 0, 0, width, top);
  place(scrims_[1], 0, top, left, bottom - top);
  place(scrims_[2], right, top, width - right, bottom - top);
  place(scrims_[3], 0, bottom, width, height - bottom);

  float panelWidth = std::min(580.0F, std::max(0.0F, width - 40.0F));
  if (spotlight) {
    const float sideWidth = std::max(left - 40, width - right - 40);
    if (sideWidth >= 340) panelWidth = std::min(panelWidth, sideWidth);
  }
  const float desiredHeight = step() == NewcomerTutorialStep::Language
      ? (panelWidth < 440 ? 640.0F : 500.0F)
      : (panelWidth < 440 ? 500.0F : 400.0F);
  float panelHeight = std::min(desiredHeight + (saveFailed_ ? 46 : 0), std::max(0.0F, height - 40.0F));
  // A full-width dock leaves less vertical space for the tip on short phones.
  if (spotlight && std::max(left, width - right) < panelWidth + 40) {
    const float space = std::max(top, height - bottom) - 40;
    if (space >= 340 && panelWidth >= 440 && !saveFailed_) panelHeight = std::min(panelHeight, space);
  }
  const bool shortPanel = height < 540 || panelHeight < 380;
  panel_->setPadding(Edge::All, shortPanel ? 16 : 24)->setGap(shortPanel ? 8 : 12);
  float x = (width - panelWidth) / 2;
  float y = (height - panelHeight) / 2;
  if (spotlight) {
    if (right + 20 + panelWidth <= width - 20) x = right + 20;
    else if (left - 20 - panelWidth >= 20) x = left - 20 - panelWidth;
    else if (bottom + 20 + panelHeight <= height - 20) y = bottom + 20;
    else if (top - 20 - panelHeight >= 20) y = top - 20 - panelHeight;
  }
  place(panel_, x, y, panelWidth, panelHeight);
}

bool NewcomerTutorialView::handleEventsImpl(SDL_Event &event) {
  if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
    switch (event.key.key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
    case SDLK_RIGHT: advance(); break;
    case SDLK_LEFT: back(); break;
    case SDLK_ESCAPE: skip(); break;
    case SDLK_1: case SDLK_2: case SDLK_3: case SDLK_4: case SDLK_5:
      if (step() == NewcomerTutorialStep::Language)
        chooseLanguage(kLanguages[event.key.key - SDLK_1]);
      break;
    default: break;
    }
  }
  return false;
}
