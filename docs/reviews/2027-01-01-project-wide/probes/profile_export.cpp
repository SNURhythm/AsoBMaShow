#include "ProfileArchive.h"
#include "AppSettingsStore.h"
#include "input/InputProfileStore.h"
#include "yoga/lib/nlohmann/json.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace fs = std::filesystem;
int main() {
  auto root = fs::current_path() / "app";
  if (!fs::create_directory(root)) return 1;
  PlayerProfileManager manager(root);
  if (!manager.Initialize().ok()) return 2;
  auto inactive = manager.createProfile("Inactive");
  if (!inactive.ok()) return 3;
  const auto id = inactive.profile->id;
  const auto paths = manager.pathsFor(id);
  auto settings = nlohmann::json::parse(std::ifstream(paths.settingsJson));
  auto input = nlohmann::json::parse(std::ifstream(paths.inputJson));
  ProfileArchiveService service(manager);
  for (std::string kind : {"current", "older-settings", "older-input", "both", "current-again"}) {
    settings["schemaVersion"] = AppSettingsStore::kCurrentSchemaVersion -
                                int(kind=="older-settings" || kind=="both");
    input["schemaVersion"] = InputProfile::kSchemaVersion - int(kind=="older-input" || kind=="both");
    std::ofstream(paths.settingsJson) << settings;
    std::ofstream(paths.inputJson) << input;
    auto valid = manager.validateProfile(id);
    const auto destination=fs::current_path()/(kind+".asobprofile");
    if(fs::exists(destination)) return 4;
    auto result = service.Export(id, destination);
    std::cout<<kind<<" valid="<<valid.ok()<<" success="<<result.ok()<<" output="
             <<fs::exists(destination)<<" "<<result.message<<std::endl;
  }
}
