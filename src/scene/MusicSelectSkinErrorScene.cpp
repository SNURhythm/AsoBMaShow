#include "../i18n/Localization.h"
#include "MusicSelectSkinErrorScene.h"

#include "SceneManager.h"
#include "SettingsScene.h"
#include "../music_select/MusicSelectLaunchPolicy.h"
#include "../rendering/common.h"
#include "../view/Button.h"
#include "../view/TextView.h"
#include "../view/AppTheme.h"

#include <memory>
#include <utility>

namespace {
constexpr const char *kFontPath = app_theme::font;

TextView *makeText(std::string value, int size,
                   View::ThemeColorProvider color) {
  auto *result = new TextView(size >= 26 ? app_theme::boldFont : kFontPath, size);
  result->setText(std::move(value));
  result->setThemedColor(std::move(color));
  result->setWrap(true);
  result->setVAlign(TextView::MIDDLE);
  return result;
}

Button *makeButton(std::string label) {
  auto *result = new Button();
  result->setWidth(180)->setHeight(56)->setCornerRadius(
      app_theme::controlRadius());
  result->setThemedBackgroundColors(app_theme::control, app_theme::controlHover,
                                    app_theme::controlPressed);
  result->setThemedBorderColors(app_theme::hairlineStrong,
                                app_theme::accentBorder,
                                app_theme::accentBorderStrong);
  result->setStyledBorderWidth(1);
  auto *labelView = makeText(std::move(label), 21, app_theme::textPrimary);
  labelView->setAlign(TextView::CENTER);
  result->setContentView(labelView);
  return result;
}
} // namespace

MusicSelectSkinErrorScene::MusicSelectSkinErrorScene(
    ApplicationContext &context, std::string selectedSkinPath,
    std::vector<skin::SkinDiagnostic> diagnostics)
    : Scene(context), selectedSkinPath_(std::move(selectedSkinPath)),
      diagnostics_(std::move(diagnostics)) {}

void MusicSelectSkinErrorScene::init() {
  rootLayout_ =
      new View(0, 0, rendering::window_width, rendering::window_height);
  rootLayout_->setFlexDirection(FlexDirection::Column)
      ->setAlignItems(YGAlignStretch)
      ->setJustifyContent(YGJustifyCenter)
      ->setGap(12)
      ->setPadding(Edge::All, 32)
      ->setThemedBackgroundColor(app_theme::mainMenuBackdrop);
  addView(rootLayout_);

  auto *title = makeText(i18n::tr("music_select.skin_error.music_select_skin_failed.label"), 38, app_theme::coral);
  title->setHeight(58);
  rootLayout_->addView(title);
  if (!selectedSkinPath_.empty()) {
    auto *path = makeText(i18n::tr("music_select.skin_error.selected_skin.prefix") + selectedSkinPath_, 20,
                          app_theme::textSecondary);
    path->setHeight(44);
    rootLayout_->addView(path);
  }
  if (diagnostics_.empty()) {
    auto *reason = makeText(i18n::tr("music_select.skin_error.no_diagnostic_reported.message"), 20,
                            app_theme::textSecondary);
    reason->setHeight(46);
    rootLayout_->addView(reason);
  } else {
    for (std::size_t index = 0; index < diagnostics_.size(); ++index) {
      const auto &diagnostic = diagnostics_[index];
      auto *reasonView = makeText(
          musicSelectSkinFailureReason(index, diagnostic), 19,
                                  app_theme::textPrimary);
      reasonView->setMinHeight(42);
      rootLayout_->addView(reasonView);
    }
  }

  auto *actions = new View();
  actions->setHeight(64)
      ->setFlexDirection(FlexDirection::Row)
      ->setAlignItems(YGAlignCenter)
      ->setGap(12);
  auto *back = makeButton(i18n::tr("music_select.skin_error.back.label"));
  back->setBackAction();
  back->setOnClickListener(
      [this] { context.sceneManager->changeScene("Intro"); });
  actions->addView(back);
  auto *settings = makeButton(i18n::tr("music_select.skin_error.settings.label"));
  settings->setOnClickListener([this] { openSettings(); });
  settings->setDefaultFocus();
  actions->addView(settings);
  rootLayout_->addView(actions);
  rootLayout_->applyYogaLayout();
  layoutWidth_ = rendering::window_width;
  layoutHeight_ = rendering::window_height;
}

void MusicSelectSkinErrorScene::openSettings() {
  context.sceneManager->changeScene(std::make_unique<SettingsScene>(
      context, SettingsDestination::Profile,
      SceneReturnTarget::Registered("Intro")));
}

void MusicSelectSkinErrorScene::update(float) {
  if (rootLayout_ != nullptr &&
      (layoutWidth_ != rendering::window_width ||
       layoutHeight_ != rendering::window_height)) {
    layoutWidth_ = rendering::window_width;
    layoutHeight_ = rendering::window_height;
    rootLayout_->setSize(layoutWidth_, layoutHeight_);
    rootLayout_->applyYogaLayout();
  }
}

void MusicSelectSkinErrorScene::renderScene() {}

void MusicSelectSkinErrorScene::cleanupScene() {
  rootLayout_ = nullptr;
  layoutWidth_ = -1;
  layoutHeight_ = -1;
}
