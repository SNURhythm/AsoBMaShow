#pragma once

#include "../view/BlockingOverlayView.h"
#include "../repositories/ChartRepository.h"
#include "../path.h"

#include "DecideTimeline.h"

#include <functional>
#include <memory>
#include <string>

struct StartOptions;

// The overlay owns the skin for the entire loading interval, including
// frames before a chart has been parsed. Only the UI thread calls it.
class DecideSkin {
public:
  virtual ~DecideSkin() = default;
  virtual void prepared(const bms_parser::Chart &, const StartOptions &) = 0;
  virtual DecideTimeline::Action advance(bool ready) = 0;
  virtual void render(RenderContext &) = 0;
  virtual void handleEvent(SDL_Event &) = 0;
  virtual void backgroundChanged(bool) = 0;
  virtual void resetInput() = 0;
};

// Full-screen loading ("decide") overlay shown the moment a chart starts, so
// the user sees a transition immediately instead of an unresponsive selector
// while the chart parse + jukebox load runs off the UI thread.
//
// It is a blocking overlay: it consumes every input event, so the underlying
// MusicSelect/MainMenu scene cannot scroll or change selection while loading.
// A custom skin replaces all built-in content, including the stage image.
class DecideLoadingOverlay : public BlockingOverlayView {
public:
  DecideLoadingOverlay(int x, int y, int width, int height,
                       const ChartMetaRecord &record);

  // Sets the chart metadata to display. Safe to call before first render.
  void setChart(const ChartMetaRecord &record);

  void showSkin(std::unique_ptr<DecideSkin> skin);
  void dismiss();
  [[nodiscard]] DecideSkin *skin() const { return skin_.get(); }
  [[nodiscard]] bool ready() const { return static_cast<bool>(launch_); }
  void whenReady(std::function<void()> launch);
  [[nodiscard]] DecideTimeline::Action updateSkin();

  [[nodiscard]] const std::string &titleText() const { return titleText_; }
  [[nodiscard]] const std::string &artistText() const { return artistText_; }
  [[nodiscard]] const std::string &difficultyText() const {
    return difficultyText_;
  }

private:
  bool requiresUiBatchBoundary() const noexcept override { return skin_ != nullptr; }
  void renderImpl(RenderContext &context) override;
  bool handleEventsImpl(SDL_Event &event) override;
  std::unique_ptr<DecideSkin> skin_;
  std::function<void()> launch_;
  void rebuild();
  std::string titleText_;
  std::string artistText_;
  std::string difficultyText_;
  path_t stageFileResourcePath_;
};
