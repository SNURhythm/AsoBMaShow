// Run in a fresh directory with GFX_ROOT set to the checkout.
#include "view/TextView.h"
#include "rendering/UniformCache.h"
#include <iostream>
#include <cstdlib>
#include <filesystem>

struct Label : TextView {
  using TextView::TextView;
  void report() {
    const auto draw = resolvedTextRect();
    std::cout << "content=" << getContentWidth() << 'x' << getContentHeight()
              << " wrap=" << currentWrapWidth << " draw=" << draw.w << 'x' << draw.h
              << " x=" << draw.x << '\n';
  }
  void measureAtContentWidth() { updateTextMetrics(false, getContentWidth()); }
  void compareStrike(const std::string &sample) {
    setText(sample);
    setWrap(true);
    setStrikethrough(true);
    for (int width = 80; width <= 320; ++width) {
      updateTextMetrics(false, width);
      int w=0, h=0;
      auto *surface = renderFallbackTextSurface(width * 2, w, h);
      if (!surface) continue;
      SDL_DestroySurface(surface);
      if ((h + 1) / 2 != rect.h) {
        std::cout << "strike " << sample << " width=" << width << " metrics=" << rect.w
                  << 'x' << rect.h << " raster/2=" << (w+1)/2 << 'x' << (h+1)/2 << '\n';
        break;
      }
    }
  }
};

int main() {
  if (!std::getenv("GFX_ROOT")) return 1;
  const auto font = (std::filesystem::path(std::getenv("GFX_ROOT")) /
      "assets/fonts/roboto-condensed-regular.ttf").string();
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = init.resolution.height = 64;
  if (!bgfx::init(init)) return 2;
  for (bool fixed : {true, false}) {
    View::beginLayoutBatch();
    View parent;
    parent.setWidth(360)->setHeight(300)->setFlexDirection(FlexDirection::Column)
          ->setAlignItems(YGAlignCenter);
    auto *label = new Label(font, 20);
    label->setDeferredTextureMaterialization(true);
    label->setText("The result could not be saved. Please check your profile.");
    label->setAlign(TextView::CENTER);
    label->setWrap(true);
    label->setWidthPercent(100);
    if (fixed) label->setHeight(58);
    parent.addView(label);
    View::endLayoutBatch();
    std::cout << (fixed ? "fixed\n" : "automatic\n");
    label->report();
    parent.setWidth(300);
    label->report();
    label->measureAtContentWidth();
    label->report();
  }
  {
    Label sample(font, 28);
    sample.setDeferredTextureMaterialization(true);
    sample.compareStrike("LIGHT ASSIST EASY or above");
    sample.compareStrike("88.00% EX or above");
    sample.compareStrike("HARD CLEAR");
  }
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
}
