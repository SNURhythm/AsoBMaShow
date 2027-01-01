#include "AppSettingsStore.h"
#include "music_select/MusicSelectEventController.h"
#include "settings/AppearanceSections.h"
#include <fstream>
#include <iostream>
#include <stdexcept>

int main() {
  using Mode = AppSettings::PresentationOrientation;
  AppSettings original;
  for (auto orientation : player_settings::kPresentationOrientations) {
    original.setActivePresentationOrientation(orientation);
    for (int mode : built_in_notes::kModes) {
      original.setPlayAreaWidthForKeyMode(mode, 11);
      std::cout << player_settings::presentationOrientationName(orientation)
                << " mode=" << mode << " width=" << original.playAreaWidthForKeyMode(mode) << '\n';
    }
  }
  auto &portrait = original.presentation(Mode::Portrait);
  auto &landscape = original.presentation(Mode::Landscape);
  portrait.skin.follow5K1S = false;
  landscape.skin.follow5K1S = true;
  landscape.playAreaWidth5K = 10;
  landscape.playAreaWidthScratchless5K = 6;
  settings_edit::copyAppearanceSection(portrait, landscape,
      settings_edit::AppearanceSection::Lane, -5, Mode::Portrait);
  std::cout << "5K copy=" << original.playAreaWidthForKeyMode(-5) << '\n';
  original.setActivePresentationOrientation(Mode::Landscape);
  std::cout << "5K source=" << original.playAreaWidthForKeyMode(-5) << '\n';

  original.bgaEnabled = false;
  original.bgaDisplayMode = AppSettings::BgaDisplayMode::Stretch;
  auto &urls = original.scratchless7K.tableUrls;
  urls.clear();
  for (int i = 0; i < 257; ++i) urls.push_back("table" + std::to_string(i));
  std::string error;
  if (!AppSettingsStore::Save("opt.json", original, error)) throw std::runtime_error(error);
  auto loaded = AppSettingsStore::Load("opt.json");
  if (loaded.status != AppSettingsLoadStatus::Loaded) throw std::runtime_error("설정 읽기 실패");
  auto &saved = loaded.settings;
  std::cout << "saved URLs=" << saved.scratchless7K.tableUrls.size() << " diagnostics="
            << loaded.diagnostics.size() << '\n';
  const auto show = [&] {
    std::cout << "BGA=" << saved.bgaEnabled << " display=" << int(saved.bgaDisplayMode)
              << " #72=" << saved.skinBgaMode << " #73=" << saved.skinBgaExpandMode << '\n';
  };
  show();
  MusicSelectEventContext skin{.settings = saved};
  for (int id : {72, 73}) (void)MusicSelectEventController::execute(skin, id, {}, 1, 0);
  show();
  std::ofstream("invalid.json") << R"({"schemaVersion":8,"autoSaveReplay":[10.75,-5,4294967297,13]})";
  auto invalid = AppSettingsStore::Load("invalid.json");
  std::cout << "autoSaveReplay=";
  for (const auto value : invalid.settings.autoSaveReplay) std::cout << ' ' << value;
  std::cout << " diagnostics=" << invalid.diagnostics.size() << '\n';
}
