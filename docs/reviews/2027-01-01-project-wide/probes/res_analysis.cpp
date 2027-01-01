#define main practice_result_model_tests_main
#include "tests/practice_result_model_tests.cpp"
#undef main
#include "scene/PracticeAnalyticsView.h"
#include "rendering/UniformCache.h"
#include "view/TextView.h"

static void printVisible(View &view) {
  if (!view.getVisible()) return;
  if (auto *text = dynamic_cast<TextView *>(&view)) {
    const auto &line = text->getText();
    if (line.find("Mean") != std::string::npos || line.starts_with("Loop") ||
        line.starts_with("Aggregate")) std::cout << line << '\n';
  }
  for (auto *child : view.getChildren()) printVisible(*child);
}

int main() {
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = init.resolution.height = 64;
  if (!bgfx::init(init)) return 1;
  {
    auto chart = makeChart();
    const std::vector<ReplayData> attempts{
        makeAttempt(1, 0, -5'000), makeAttempt(2, 1'000'000, 7'000)};
    PracticeAnalyticsView screen(practice::ResultModel(chart, attempts, 0));
    screen.setAttemptSelection(1);
    printVisible(screen);
    PracticeAnalyticsView photo(practice::ResultModel(chart, attempts, 0));
    photo.setMode(PracticeAnalyticsMode::Histogram);
    photo.setPhotoExportPresentation(true);
    printVisible(photo);
  }
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
}
