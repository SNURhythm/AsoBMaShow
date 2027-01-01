#include "view/TextInputBox.h"
#include "library/ChartReadme.h"
#include "scene/SettingsSearch.h"
#include "scene/NewcomerTutorialView.h"
#include "view/CheckboxButtonContent.h"
#include "view/Button.h"
#include "i18n/Localization.h"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

int main() {
  if (!std::getenv("GFX_ROOT")) return 1;
  std::cout << std::unitbuf;
  namespace fs = std::filesystem;
  if (!fs::create_directory("lang")) return 2;
  std::ofstream("lang/artist.txt") << "음악";
  std::ofstream("lang/chart.bms") << "합성";
  const auto list = [] {
    auto files = chart_readme::list("lang/chart.bms");
    std::cout << "문서 " << files.paths.size() << " 오류 "
              << (files.error == chart_readme::Error::Unavailable) << ' '
              << files.detail << '\n';
  };
  list();
  fs::create_symlink("gone.wav", "lang/old.wav");
  list();
  fs::remove("lang/old.wav");
  list();

  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 64;
  init.resolution.height = 64;
  if (!bgfx::init(init)) return 3;
  struct Shutdown { ~Shutdown() { bgfx::shutdown(); } } shutdown;
  const fs::path root = std::getenv("GFX_ROOT");
  fs::create_directory_symlink(root / "assets", "assets");
  for (const std::string query : {"オーディオ カウントイン", "オーディオ　カウントイン",
                                 "オーディオ", "オーディオ", "Ａｕｄｉｏ", "Audio"}) {
    i18n::setLanguage(i18n::Language::Japanese);
    auto results = settings_search::search(query, [](std::string_view id) {
      return i18n::message(id.data()).resolve();
    });
    std::cout << "검색 [" << query << "] " << results.size() << '\n';
  }
  i18n::setLanguage(i18n::Language::English);
  const char *clubKey = "music_player.club_beat.label";
  CheckboxButtonContent check(i18n::tr(clubKey), 17, 16);
  i18n::setLanguage(i18n::Language::Korean);
  check.propagateLanguageChange();
  check.setChecked(true);
  std::cout << "버튼 [" << check.labelView()->getText() << "] 현재 번역 ["
            << i18n::tr(clubKey) << "]\n";

  int saves = 0;
  bool allow = false;
  NewcomerTutorialView tutorial({
      .saveLanguage = [&](const auto &code) {
        ++saves;
        if (allow) i18n::setLanguage(i18n::resolveLanguage(code, {}));
        return allow;
      }});
  tutorial.chooseLanguage("ja");
  auto selected = [&](const char *code) {
    return dynamic_cast<Button *>(tutorial.findViewByName(std::string("tutorialLanguage:") + code))->isSelected();
  };
  std::cout << "실패 후 선택 " << selected("ko") << ' ' << selected("ja")
            << " 적용된 한국어 " << (i18n::language() == i18n::Language::Korean) << '\n';
  saves = 0;
  allow = true;
  tutorial.chooseLanguage("ja");
  tutorial.advance();
  std::cout << "선택 후 시작 저장 " << saves << '\n';
  TextInputBox box((root / "assets/fonts/notosanscjkjp.ttf").string(), 18);
  box.setDeferredTextureMaterialization(true);
  box.setSize(700, 40);
  box.applyYogaLayout();
  box.onSelected();
  auto key = [&](SDL_Keycode k, SDL_Keymod m = 0) {
    SDL_Event e{};
    e.type = SDL_EVENT_KEY_DOWN;
    e.key.key = k;
    e.key.mod = m;
    box.handleEvents(e);
  };
  for (const std::string s : {"a b", "a ab", "ab c", "ab cd", "가 나", "가　나다", "가", "が", "が", "👨‍👩‍👦"}) {
    box.setEditingText(s);
    key(SDLK_BACKSPACE);
    std::cout << '[' << s << "] 한 글자 [" << box.getText() << ']';
    box.setEditingText(s);
    key(SDLK_BACKSPACE, SDL_KMOD_CTRL);
    std::cout << " 뒤에서 한 단어 [" << box.getText() << ']';
    box.setEditingText(s);
    key(SDLK_HOME);
    key(SDLK_DELETE, SDL_KMOD_CTRL);
    std::cout << " 앞에서 한 단어 [" << box.getText() << "]\n";
  }
  int finishes = 0;
  box.onEditingFinished([&](const auto &) { ++finishes; });
  key(SDLK_RETURN);
  std::cout << "엔터 " << finishes << ' ' << box.getSelected() << '\n';
  box.endEditing();
  std::cout << "종료 " << finishes << ' ' << box.getSelected() << '\n';
  for (const std::string s : {"AVAVAVAVAVAVAVAVAV", "iiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiiii", "가나다라마바사"}) {
    box.onSelected();
    box.setEditingText(s + "z");
    SDL_Event e{};
    e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    e.button.button = SDL_BUTTON_LEFT;
    e.button.which = 1;
    e.button.x = 12 + box.measureTextWidth(s);
    e.button.y = 20;
    box.handleEvents(e);
    e = {};
    e.type = SDL_EVENT_TEXT_INPUT;
    e.text.text = "|";
    box.handleEvents(e);
    std::cout << '[' << s << "] 끝 클릭 [" << box.getText() << "]\n";
    box.endEditing();
  }
}
