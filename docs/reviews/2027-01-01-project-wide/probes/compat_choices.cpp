#include "skin/beatoraja/GameplaySkinDocumentLoader.h"
#include "skin/beatoraja/GameplaySkinValidator.h"
#include "skin/beatoraja/SkinResourceCatalog.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinTreeSnapshotter.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace skin;

int main() {
  const auto root = fs::current_path() / "compat_choices";
  if (!fs::create_directory(root)) throw std::runtime_error("use a fresh directory");
  const auto source = root / "source";
  fs::create_directories(source / "art");
  for (const char *name : {"bg-red.bmp", "bg-blue.bmp"}) {
    const unsigned char bmp[] = {
        'B','M',58,0,0,0,0,0,0,0,54,0,0,0,40,0,0,0,1,0,0,0,1,0,0,0,1,0,24,0,
        0,0,0,0,4,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,
        static_cast<unsigned char>(name[3] == 'b' ? 255 : 0),0,
        static_cast<unsigned char>(name[3] == 'r' ? 255 : 0),0};
    std::ofstream(source / "art" / name, std::ios::binary)
        .write(reinterpret_cast<const char *>(bmp), sizeof(bmp));
  }
  std::ofstream(source / "theme.lr2skin") << R"(#INFORMATION,6,Theme,fixture
#CUSTOMOPTION,Mode,920,Day,Night
#CUSTOMFILE,Art,art/*.bmp,bg-red.bmp
#ENDOFHEADER
#IF,920
#SCENETIME,1000
#ELSE
#SCENETIME,2000
#ENDIF
#IMAGE,art/*.bmp
#SRC_IMAGE,0,0,0,0,1,1,1,1,0,0
#DST_IMAGE,0,0,0,0,640,480,0,255,255,255,255,1,0,0,5,0,0
)";
  std::ofstream(source / "theme.json") << R"({
    "type":6,"name":"Theme","w":640,"h":480,"scene":1000,
    "property":[{"name":"Mode","item":[{"name":"Day","op":920},{"name":"Night","op":921}]}],
    "filepath":[{"name":"Art","path":"art/*.bmp","def":"bg-red.bmp"}],
    "source":[{"id":"sheet","path":"art/*.bmp"}],
    "image":[{"id":"tile","src":"sheet","x":0,"y":0,"w":1,"h":1}],
    "destination":[{"id":"tile","dst":[{"time":0,"x":0,"y":0,"w":640,"h":480}]}]
  })";
  for (const std::string pattern : {"*.bmp", "bg-*.bmp"}) {
    std::ofstream(source / (pattern == "*.bmp" ? "theme.luaskin" : "prefix.luaskin"))
        << "local path = 'art/" << pattern << "'\n" << R"(
return {
  type=6, name="Theme", w=640, h=480, scene=1000,
  property={{name="Mode",item={{name="Day",op=920},{name="Night",op=921}}}},
  filepath={{name="Art",path=path,def="bg-red.bmp"}},
  source={{id="sheet",path=skin_config and skin_config.get_path(path) or path}},
  image={{id="tile",src="sheet",x=0,y=0,w=1,h=1}},
  destination={{id="tile",dst={{time=0,x=0,y=0,w=640,h=480}}}}
}
)";
  }
  const SkinStorageRoots roots{.visiblePackages = root / "visible",
                               .privateRevisions = root / "revisions",
                               .privateCatalog = root / "catalog",
                               .profileOverlays = root / "overlays"};
  const auto package = normalizePackageId("SyntheticChoices").package.value();
  auto aliases = createPlatformSkinAliasDetector();
  SkinTreeSnapshotter snapshotter(roots, *aliases);
  auto snapshot = snapshotter.snapshot(source, package, {}, {});
  const auto revision = snapshot.prepared.value().readView();
  SkinResourcePreparationService resources;
  GameplaySkinValidator validator(resources);
  EntryProfileSettings settings;
  settings.options["Mode"] = -1;
  RuntimeSkinConfigurationSelection pinned;
  pinned.orderedOptions.push_back({"Mode", 921});
  for (const auto &[file, format] : std::array{
        std::pair{"theme.lr2skin", GameplaySkinSourceFormat::Lr2},
        std::pair{"theme.json", GameplaySkinSourceFormat::Json},
        std::pair{"theme.luaskin", GameplaySkinSourceFormat::Lua},
        std::pair{"prefix.luaskin", GameplaySkinSourceFormat::Lua}}) {
    const auto entry = normalizeEntryPath(package, file).entry.value();
    const auto validated = validator.validate(revision, entry, &settings, {});
    const auto &metadata = validated.metadata.value();
    std::cout << file << " random=" << metadata.options.at(0).choices.back().value
              << " choices=";
    for (const auto &choice : metadata.files.front().choices) std::cout << choice << ",";
    std::cout << " selectable="
              << (validated.disposition == SkinValidationDisposition::SelectableGameplay);
    auto createFiles = [&] {
      return LuaSkinFileSystem::create({.revision = revision, .entry = entry}).fileSystem;
    };
    auto files = createFiles();
    int unpinnedFirst = 0;
    for (int attempt = 0; attempt < 10; ++attempt) {
      const int mode = attempt == 1 ? 921 : -1;
      auto requested = validated.reconciledSettings.value();
      requested.options["Mode"] = mode;
      auto loaded = GameplaySkinDocumentLoader{}.load({
          .sourceFormat = format, .entry = entry, .documentFileSystem = *files,
          .luaFileSystem = format == GameplaySkinSourceFormat::Lua ? createFiles() : nullptr,
          .desiredSettings = &requested, .pinnedRuntimeSelection = attempt < 2 ? &pinned : nullptr,
          .loadConfiguredLua = [](auto &, const auto &, auto &, const auto &load) {
            return load();
          }});
      if (!loaded.document) {
        for (const auto &d : loaded.diagnostics) std::cout << " diagnostic=" << d.code;
        continue;
      }
      const auto &doc = *loaded.document;
      if (attempt >= 2) {
        unpinnedFirst += doc.configuration.orderedOptions.at(0).value == 920;
        continue;
      }
      std::cout << " saved=" << doc.reconciledSettings.options.at("Mode")
                << " runtime=" << doc.configuration.orderedOptions.at(0).value
                << " scene=" << doc.model.model.timing.sceneMillis;
      if (format == GameplaySkinSourceFormat::Lua && mode == -1) {
        const auto &path = std::get<SkinImageResource>(doc.model.model.resources.front()).virtualPath;
        std::cout << " path=" << path << " bytes="
                  << files->readLuaPath(path, 256).bytes.size();
      }
    }
    std::cout << " unpinned_first=" << unpinnedFirst << "/8\n";
  }
}
