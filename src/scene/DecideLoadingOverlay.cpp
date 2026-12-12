#include "../i18n/Localization.h"
#include "DecideLoadingOverlay.h"

#include "../view/AppTheme.h"
#include "../view/TextView.h"
#include "../view/ImageView.h"

#include <SDL3/SDL.h>
#include <chrono>
#include <cstdio>
#include <vector>

DecideLoadingOverlay::DecideLoadingOverlay(int x, int y, int width, int height,
                                           const ChartMetaRecord &record)
    : BlockingOverlayView(x, y, width, height) {
  setPositionType(YGPositionTypeAbsolute);
  setFlexDirection(FlexDirection::Column);
  setJustifyContent(YGJustifyCenter);
  setAlignItems(YGAlignCenter);
  setPadding(Edge::All, 24);
  setChart(record);
}

void DecideLoadingOverlay::setChart(const ChartMetaRecord &record) {
  skin_.reset();
  launch_ = {};
  setThemedBackgroundColor(app_theme::backdrop);
  titleText_ = record.meta.Title;
  if (!record.meta.SubTitle.empty()) {
    titleText_ += " " + record.meta.SubTitle;
  }
  artistText_ = record.meta.Artist;
  difficultyText_ = record.meta.PlayLevelText;
  if (difficultyText_.empty() && record.meta.PlayLevel > 0) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.0f", record.meta.PlayLevel);
    difficultyText_ = buffer;
  }
  if (!record.meta.StageFile.empty()) {
    stageFileResourcePath_ =
        fspath_to_path_t(record.meta.BmsPath.parent_path() / record.meta.StageFile);
  } else {
    stageFileResourcePath_.clear();
  }
  rebuild();
}

void DecideLoadingOverlay::showSkin(std::unique_ptr<DecideSkin> skin) {
  clearChildren();
  launch_ = {};
  setBackgroundColor(Color(0, 0, 0, 255));
  skin_ = std::move(skin);
  setVisible(true);
}

void DecideLoadingOverlay::dismiss() {
  setVisible(false);
  launch_ = {};
  skin_.reset();
}

void DecideLoadingOverlay::whenReady(std::function<void()> launch) {
  launch_ = std::move(launch);
}

DecideTimeline::Action DecideLoadingOverlay::updateSkin() {
  using Action = DecideTimeline::Action;
  if (!skin_) return Action::Wait;
  const auto action = skin_->advance(static_cast<bool>(launch_));
  if (action == Action::Wait) return action;
  auto launch = std::move(launch_);
  dismiss();
  // The callback may change the current scene. Release input and sound first.
  if (action == Action::Play && launch) launch();
  return action;
}

void DecideLoadingOverlay::renderImpl(RenderContext &context) {
  if (skin_) skin_->render(context);
}

bool DecideLoadingOverlay::handleEventsImpl(SDL_Event &event) {
  if (skin_) skin_->handleEvent(event);
  return false;
}

void DecideLoadingOverlay::rebuild() {
  clearChildren();

  auto *content = new View();
  content->setFlexDirection(FlexDirection::Column);
  content->setWidthPercent(100);
  YGNodeStyleSetMaxWidth(content->getNode(), 720);
  content->setAlignItems(YGAlignCenter);
  content->setJustifyContent(YGJustifyCenter);
  content->setPadding(Edge::All, 32);
  content->setCornerRadius(app_theme::panelRadius());
  content->setThemedBackgroundColor(app_theme::panelStrong);

  if (!stageFileResourcePath_.empty()) {
    auto *stageFrame = new View();
    stageFrame->setWidthPercent(100);
    YGNodeStyleSetMaxWidth(stageFrame->getNode(), 512);
    stageFrame->setMargin(Edge::Bottom, 24);
    auto *stage = new ImageView(0, 0, 512, 288);
    stage->setWidthPercent(100);
    YGNodeStyleSetHeightAuto(stage->getNode());
    YGNodeStyleSetAspectRatio(stage->getNode(), 16.0f / 9.0f);
    const auto stageLoadStarted = std::chrono::steady_clock::now();
    stage->setImageAsyncShared(stageFileResourcePath_);
    if (stage->imageWidth() > 0 || stage->imageHeight() > 0) {
      const auto stageLoadMillis = std::chrono::duration_cast<
                                       std::chrono::milliseconds>(
                                       std::chrono::steady_clock::now() -
                                       stageLoadStarted)
                                       .count();
      if (stageLoadMillis >= 100) {
        SDL_Log("Decide stage image loaded in %lld ms",
                static_cast<long long>(stageLoadMillis));
      }
    }
    stageFrame->addView(stage);
    content->addView(stageFrame);
  }

  auto *title = new TextView(app_theme::boldFont, 36);
  title->setText(titleText_);
  title->setThemedColor(app_theme::textPrimary);
  title->setAlign(TextView::CENTER);
  title->setWrap(true);
  title->setWidthPercent(100);
  title->setOverflow(TextView::TextOverflow::Hidden);
  content->addView(title);

  auto *artist = new TextView(app_theme::font, 20);
  artist->setText(artistText_);
  artist->setThemedColor(app_theme::textSecondary);
  artist->setAlign(TextView::CENTER);
  artist->setWrap(true);
  artist->setWidthPercent(100);
  artist->setOverflow(TextView::TextOverflow::Hidden);
  content->addView(artist);

  auto *row = new View();
  row->setFlexDirection(FlexDirection::Row);
  row->setJustifyContent(YGJustifyCenter);
  row->setAlignItems(YGAlignCenter);
  row->setMargin(Edge::Top, 20);

  if (!difficultyText_.empty()) {
    auto *difficulty = new TextView(app_theme::font, 20);
    difficulty->setText(difficultyText_);
    difficulty->setThemedColor(app_theme::textPrimary);
    difficulty->setMargin(Edge::Right, 12);
    row->addView(difficulty);
  }

  auto *loading = new TextView(app_theme::font, 18);
  loading->setText(i18n::tr("gameplay.loading.loading.progress"));
  loading->setThemedColor(app_theme::textSecondary);
  row->addView(loading);

  content->addView(row);
  addView(content);
}
