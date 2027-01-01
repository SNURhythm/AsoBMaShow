#include "rendering/UniformCache.h"
#include "rendering/ResponsiveUi.h"
#include "rendering/common.h"
#include "scene/NewcomerTutorialView.h"
#include "view/IconText.h"
#include "view/TextView.h"
#include "view/Button.h"

#include <bgfx/bgfx.h>

#include <iostream>
#include <string>
#include <vector>

namespace rendering {
bgfx::VertexLayout PosTexCoord0Vertex::ms_decl;
bgfx::VertexLayout PosColorVertex::ms_decl;
bgfx::VertexLayout PosTexVertex::ms_decl;
int window_width = design_width;
int window_height = design_height;
int render_width = design_width;
int render_height = design_height;
float widthScale = 1.0F;
float heightScale = 1.0F;
float ui_scale_x = 1.0F;
float ui_scale_y = 1.0F;
int ui_offset_x = 0;
int ui_offset_y = 0;
int ui_view_width = design_width;
int ui_view_height = design_height;
} // namespace rendering


namespace {
void require(bool condition, const char *message) {
  if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}

const std::string &caption(NewcomerTutorialView &tour, const char *name) {
  auto *control = tour.findViewByName(name);
  if (auto *button = dynamic_cast<Button *>(control)) control = button->getContentView();
  const auto *text = dynamic_cast<TextView *>(control);
  require(text != nullptr, "expected tutorial caption");
  return text->getText();
}

void testLanguagePrecedesTourAndCompletionRequiresSave() {
  bool savesSucceed = false;
  std::string preference;
  bool completed = false;
  NewcomerTutorialView tour({
      .saveLanguage = [&](const std::string &value) {
        if (!savesSucceed) return false;
        preference = value;
        i18n::setLanguage(i18n::resolveLanguage(value, {}));
        return true;
      },
      .complete = [&] { completed = savesSucceed; return completed; }});
  require(tour.step() == NewcomerTutorialStep::Language, "language must come first");
  tour.chooseLanguage("ko");
  tour.advance();
  require(tour.step() == NewcomerTutorialStep::Language, "failed language save keeps chooser open");
  savesSucceed = true;
  tour.chooseLanguage("ko");
  require(caption(tour, "tutorialBody") == i18n::tr("tutorial.language.body"),
          "selecting a language updates the instructions before advancing");
  require(!tour.findViewByName("tutorialBack")->getVisible() &&
              caption(tour, "tutorialSkip") == i18n::tr("tutorial.controls.skip"),
          "language chooser offers Skip tour without an inactive Back button");
  for (const auto code : {"en", "ko", "ja", "zh-Hans", "zh-Hant"}) {
    auto *choice = dynamic_cast<Button *>(tour.findViewByName(std::string("tutorialLanguage:") + code));
    require(choice && choice->isSelected() == (preference == code),
            "the selected language reflects the saved preference");
    auto *check = choice->getContentView()->findViewByName("selectorButtonIcon");
    require(check && check->getVisible() == choice->isSelected(),
            "only the current language has a checkmark");
  }
  tour.advance();
  require(preference == "ko" && tour.step() == NewcomerTutorialStep::Folder,
          "chosen language must be saved before explaining how to add songs");
  require(tour.findViewByName("tutorialBack")->getVisible(), "Back returns after language selection");
  const auto firstProgress = caption(tour, "tutorialProgress");
  tour.advance();
  require(tour.step() == NewcomerTutorialStep::Tables, "explain difficulty tables after adding songs");
  tour.back();
  require(tour.step() == NewcomerTutorialStep::Folder && caption(tour, "tutorialProgress") == firstProgress,
          "Back revisits the same tip and progress");
  tour.advance();
  tour.advance();
  require(tour.step() == NewcomerTutorialStep::Download, "the download tip follows difficulty tables");
  const auto downloadProgress = caption(tour, "tutorialProgress");
  tour.back();
  tour.advance();
  require(tour.step() == NewcomerTutorialStep::Download &&
              caption(tour, "tutorialProgress") == downloadProgress,
          "the download step keeps its number after going back");
  tour.advance();
  require(tour.step() == NewcomerTutorialStep::PlayOptions, "explain play options last");
  savesSucceed = false;
  tour.advance();
  require(tour.getVisible() && !completed, "failed completion save keeps tutorial retryable");
  savesSucceed = true;
  tour.advance();
  require(!tour.getVisible() && completed, "Finish persists completion and dismisses tutorial");
}

void testFailedLanguageWriteAndRetry() {
  i18n::setLanguage(i18n::Language::Korean);
  std::string saved = "ko";
  int attempts = 0;
  NewcomerTutorialView tour({
      .saveLanguage = [&](const std::string &requested) {
        if (++attempts == 1) return false;
        saved = requested;
        i18n::setLanguage(i18n::resolveLanguage(saved, {}));
        return true;
      }}, {.languagePreference = saved});
  const auto selected = [&](const char *id) {
    return dynamic_cast<Button *>(tour.findViewByName(std::string("tutorialLanguage:") + id))->isSelected();
  };
  tour.chooseLanguage("ja");
  require(attempts == 1 && saved == "ko" && selected("ko") && !selected("ja") &&
              i18n::language() == i18n::Language::Korean &&
              caption(tour, "tutorialBody") == i18n::tr("tutorial.language.body"),
          "a failed selection keeps the saved checkmark and instructions");
  tour.advance();
  require(attempts == 2 && saved == "ja" && i18n::language() == i18n::Language::Japanese,
          "Start retries the pending language choice");
  tour.back();
  require(selected("ja") && caption(tour, "tutorialBody") == i18n::tr("tutorial.language.body"),
          "a successful retry updates the checkmark and instructions together");
  tour.advance();
  require(attempts == 2, "returning to a saved language does not write it again");
}

void testRepeatedTourPreservesLanguagePreference() {
  for (const std::string original : {"system", "ko"}) {
    i18n::setLanguage(i18n::Language::Korean);
    std::string saved = original;
    int writes = 0, completions = 0;
    NewcomerTutorialView tour({
        .saveLanguage = [&](const std::string &requested) { ++writes; saved = requested; return true; },
        .complete = [&] { ++completions; return true; }}, {.languagePreference = original});
    if (original == "system") {
      i18n::setLanguage(i18n::Language::Japanese);
      tour.propagateLanguageChange();
      auto *japanese = dynamic_cast<Button *>(tour.findViewByName("tutorialLanguage:ja"));
      require(japanese && japanese->isSelected() && writes == 0 &&
                  caption(tour, "tutorialBody") == i18n::tr("tutorial.language.body"),
              "an external language change refreshes controls without saving a preference");
    }
    tour.skip();
    require(saved == original && writes == 1 && completions == 1,
            "Skip preserves System separately from an explicit language");
    require(i18n::resolveLanguage(saved, {"ja"}) ==
                (original == "system" ? i18n::Language::Japanese : i18n::Language::Korean),
            "only System follows a new device language on restart");
  }
  for (bool skip : {false, true}) {
    int writes = 0, completions = 0;
    NewcomerTutorialView tour({
        .saveLanguage = [&](const std::string &) { return ++writes == 1; },
        .complete = [&] { ++completions; return true; }});
    tour.chooseLanguage("ja");
    if (skip) tour.skip();
    else tour.advance();
    require(writes == 1 && completions == (skip ? 1 : 0),
            "Start and Skip each reuse a successfully persisted language choice");
  }
}

void testChineseLanguageChoicesAndInitialSelection() {
  for (const auto preference : {"zh-Hans", "zh-Hant"}) {
    i18n::setLanguage(i18n::resolveLanguage(preference, {}));
    std::string saved;
    NewcomerTutorialView tour({
        .saveLanguage = [&](const std::string &value) {
          saved = value;
          i18n::setLanguage(i18n::resolveLanguage(value, {}));
          return true;
        }}, {.languagePreference = preference});
    tour.advance();
    require(saved == preference, "onboarding preserves an explicit Chinese variant");
    tour.back();
    for (const auto key : {SDLK_4, SDLK_5}) {
      SDL_Event event{};
      event.type = SDL_EVENT_KEY_DOWN;
      event.key.key = key;
      tour.handleEvents(event);
      require(saved == (key == SDLK_4 ? "zh-Hans" : "zh-Hant"),
              "Chinese keyboard choices persist their distinct language codes");
    }
  }
}

void testSkipAndInputBlocking() {
  bool completed = false;
  std::string saved;
  NewcomerTutorialView tour({
      .saveLanguage = [&](const std::string &value) { saved = value; return true; },
      .complete = [&] { completed = true; return true; }});
  tour.updateLayout(1280, 720);
  SDL_Event event{};
  event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  event.button.button = SDL_BUTTON_LEFT;
  event.button.x = 4;
  event.button.y = 4;
  require(!tour.handleEvents(event), "tutorial must block clicks through the backdrop");
  tour.chooseLanguage("ja");
  tour.skip();
  require(completed && !tour.getVisible() && saved == "ja", "Skip keeps the selected language");
  require(tour.handleEvents(event), "dismissed tutorial releases input");
}

void testTranslatedTipsFitAndLeaveTargetsVisible() {
  for (const auto language : {i18n::Language::English, i18n::Language::Korean,
                              i18n::Language::Japanese, i18n::Language::SimplifiedChinese,
                              i18n::Language::TraditionalChinese}) {
    i18n::setLanguage(language);
    for (const auto width : {1920, 1280, 960, 800, 390}) {
      const bool phone = width == 960;
      const int height = width == 390 ? 844 : phone ? 540 : 720;
      rendering::window_width = width;
      rendering::window_height = height;
      rendering::compactMenuCanvasActive = phone;
      View target(20, 100, 200, 580);
      View dock(0, height - 96, width - 280, 96);
      View download(width - 280, height - 96, 280, 96);
      const bool tables = width != 1280;
      NewcomerTutorialView tour({
          .saveLanguage = [](const std::string &) { return true; },
          .complete = [] { return true; },
          .target = [&](NewcomerTutorialStep tip) {
            if (tip == NewcomerTutorialStep::Download) return &download;
            return phone && tip == NewcomerTutorialStep::PlayOptions ? &dock : &target;
          }},
          {.importChoices = phone, .showTables = tables});
      // Portrait coverage exercises the language chooser without a spotlight.
      const int total = tables ? 4 : 3;
      for (int step = 0; step <= (width == 390 ? 0 : total); ++step) {
        tour.updateLayout(width, height);
        if (step > 0) {
          const auto suffix = std::to_string(step) + " / " + std::to_string(total);
          require(caption(tour, "tutorialProgress").ends_with(suffix),
                  "progress counts only the displayed tips in every language");
          require(caption(tour, "tutorialNext") == i18n::tr(
                      step == total ? "tutorial.controls.finish" : "tutorial.controls.next"),
                  "Done appears only on the final tip");
        }
        if (step == 1) {
          const auto &body = caption(tour, "tutorialBody");
          require(body.contains(i18n::tr("menu.add_bms.label")) &&
                      (phone ? body.contains(i18n::tr("menu.import_folder.label")) &&
                                   body.contains(i18n::tr("menu.import_archive.label"))
                             : body.contains(i18n::tr("menu.all_songs.label"))),
                  "the first tip uses the actual localized controls for this build");
        }
        const auto *panel = tour.getChildren().back();
        require(panel->getX() >= 0 && panel->getY() >= 0 &&
                    panel->getX() + panel->getWidth() <= width &&
                    panel->getY() + panel->getHeight() <= height,
                "tutorial card must remain inside the viewport");
        if (step == total - 1) {
          const auto &body = caption(tour, "tutorialBody");
          require(tour.step() == NewcomerTutorialStep::Download &&
                      body.contains(i18n::tr("menu.find_bms.label")) &&
                      body.contains(i18n::tr("menu.selector.play.label")) && body.contains("GingerRush"),
                  "download tip names the localized action and its source even without cached tables");
          require(panel->getX() + panel->getWidth() <= download.getX() ||
                      panel->getY() + panel->getHeight() <= download.getY(),
                  "the download button remains visible beside the tip");
        } else if (phone && step == total) {
          require(panel->getY() + panel->getHeight() <= dock.getY(),
                  "the final tip must fit above the phone's play options dock");
        } else {
          require(step == 0 || panel->getX() >= target.getX() + target.getWidth() ||
                      panel->getX() + panel->getWidth() <= target.getX(),
                  "tutorial card must not cover the highlighted control");
        }
        const auto checkText = [&](auto &&self, View *parent) -> void {
          for (auto *child : parent->getChildren()) {
            if (!child->getVisible()) continue;
            if (const auto *text = dynamic_cast<TextView *>(child)) {
              if (text->textureWidth() > text->getWidth() ||
                  text->textureHeight() > text->getHeight()) {
                std::cerr << "Overflow at width " << width << ": " << text->getText()
                          << " texture " << text->textureWidth() << "x" << text->textureHeight()
                          << " view " << text->getWidth() << "x" << text->getHeight() << "\n";
              }
              require(text->textureWidth() <= text->getWidth() &&
                          text->textureHeight() <= text->getHeight(),
                      "translated tutorial text must wrap within its view");
              require(text->getY() + text->getHeight() <= parent->getY() + parent->getHeight(),
                      "wrapped text must fit its allocated space without covering controls");
            }
            self(self, child);
          }
        };
        checkText(checkText, tour.getChildren().back());
        tour.advance();
      }
    }
  }
  rendering::compactMenuCanvasActive = false;
}

void testSpotlightDoesNotActivateTheUnderlyingButton() {
  rendering::window_width = 1280;
  rendering::window_height = 720;
  View root(0, 0, 1280, 720);
  auto *target = new Button(20, 100, 200, 60);
  target->setPositionType(YGPositionTypeAbsolute);
  int clicks = 0;
  target->setOnClickListener([&] { ++clicks; });
  root.addView(target);
  auto *tour = new NewcomerTutorialView({
      .saveLanguage = [](const std::string &) { return true; },
      .complete = [] { return true; },
      .target = [&](NewcomerTutorialStep) { return target; }});
  root.addView(tour);
  SDL_Event enter{};
  enter.type = SDL_EVENT_KEY_DOWN;
  enter.key.key = SDLK_RETURN;
  require(!root.handleEvents(enter) && tour->step() == NewcomerTutorialStep::Folder,
          "Enter advances the tour while consuming the input");
  tour->updateLayout(1280, 720);
  SDL_Event click{};
  click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  click.button.button = SDL_BUTTON_LEFT;
  click.button.x = target->getX() + 10;
  click.button.y = target->getY() + 10;
  root.handleEvents(click);
  click.type = SDL_EVENT_MOUSE_BUTTON_UP;
  root.handleEvents(click);
  require(clicks == 0, "even the clear spotlight must block folder actions");
  tour->skip();
  click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
  root.handleEvents(click);
  click.type = SDL_EVENT_MOUSE_BUTTON_UP;
  root.handleEvents(click);
  require(clicks == 1, "normal control interaction resumes after the tour");
}
} // namespace

int main() {
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 64;
  init.resolution.height = 64;
  if (!bgfx::init(init)) return 1;
  testLanguagePrecedesTourAndCompletionRequiresSave();
  testFailedLanguageWriteAndRetry();
  testRepeatedTourPreservesLanguagePreference();
  testChineseLanguageChoicesAndInitialSelection();
  testSkipAndInputBlocking();
  testTranslatedTipsFitAndLeaveTargetsVisible();
  testSpotlightDoesNotActivateTheUnderlyingButton();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
  return 0;
}
