#include "skin/beatoraja/GameplaySkinBuiltinCatalog.h"
#include "skin/beatoraja/Lr2GameplaySkinDecoder.h"
#include "skin/beatoraja/LuaSkinTableDecoder.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinTreeSnapshotter.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace skin;

template <class F> double medianMillis(F decode) {
  std::array<double, 11> elapsed{};
  decode();
  for (double &sample : elapsed) {
    const auto start = std::chrono::steady_clock::now();
    decode();
    sample = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - start).count();
  }
  std::ranges::sort(elapsed);
  return elapsed[5];
}

int main() {
  const auto builtins = gameplaySkinBuiltinCatalog();
  const BeatorajaSkinHeader header{.type = 6, .width = 1280, .height = 720};
  for (const int count : {120, 480, 960, 1920}) {
    std::vector<Lr2SkinCommand> commands{
        {.name = "SRC_IMAGE", .fields = {"0","110","0","0","1","1","1","1","0","0"}}};
    for (int i = 0; i < count; ++i) {
      commands.push_back({.name = "DST_IMAGE", .fields =
          {"0",std::to_string(i * 16),std::to_string(i % 640),"24","320","240",
           "0","255","255","255","255","1","0","0","5","0","0"}});
    }
    const double ms = medianMillis([&] {
      auto result = Lr2GameplaySkinDecoder{}.decode(header, commands, nullptr, builtins);
      if (!result.model || !result.diagnostics.empty()) throw std::runtime_error("LR2 decode");
      const auto &frames = result.model->destinations.at(0).presentation.frames;
      if (frames.size() != count || frames.back().timeMillis != (count - 1) * 16)
        throw std::runtime_error("LR2 frame order");
    });
    std::cout << "LR2 keys=" << count << " ms=" << ms << std::endl;
  }
  const auto root = fs::current_path() / "compat_scaling";
  if (!fs::create_directory(root)) throw std::runtime_error("use a fresh directory");
  const SkinStorageRoots roots{.visiblePackages = root / "visible",
                               .privateRevisions = root / "revisions",
                               .privateCatalog = root / "catalog",
                               .profileOverlays = root / "overlays"};
  auto aliases = createPlatformSkinAliasDetector();
  SkinTreeSnapshotter snapshotter(roots, *aliases);
  const auto package = normalizePackageId("SyntheticScaling").package.value();
  const auto entry = normalizeEntryPath(package, "main.luaskin").entry.value();
  for (const int count : {120, 480, 960, 1920}) {
    auto source = root / std::to_string(count);
    fs::create_directory(source);
    std::ofstream(source / "main.luaskin") << "local n = " << count << R"(
local images, places = {}, {}
for i = 1, n do
  local id = string.format("sprite-%05d", i)
  images[i] = {id=id,src="sheet",x=(i-1)%32,y=math.floor((i-1)/32),w=1,h=1}
  places[i] = {id=id,dst={{time=0,x=(i-1)%80*16,y=math.floor((i-1)/80)*16,w=16,h=16}}}
end
return {type=6,w=1280,h=720,name="Synthetic",scene=3000,
  source={{id="sheet",path="sheet.bmp"}},image=images,destination=places}
)";
    auto snapshot = snapshotter.snapshot(source, package, {}, {});
    auto files = LuaSkinFileSystem::create({.revision = snapshot.prepared.value().readView(),
                                            .entry = entry});
    auto created = LuaSkinRuntime::create({.purpose = LuaRuntimePurpose::Gameplay,
                                           .fileSystem = std::move(files.fileSystem)});
    auto &runtime = *created.runtime;
    if (!runtime.loadHeader().value) throw std::runtime_error("header");
    auto configured = runtime.loadConfigured({});
    auto &value = configured.value.value();
    const double ms = medianMillis([&] {
      auto decoded = LuaSkinTableDecoder{}.decodeGameplay(value, {.runtime=runtime, .builtins=builtins});
      if (!decoded.model || decoded.model->destinations.size() != count) {
        for (const auto &d : decoded.diagnostics) std::cout << d.code << " " << d.message << std::endl;
        throw std::runtime_error("Lua decode");
      }
    });
    std::cout << "Lua pairs=" << count << " ms=" << ms << std::endl;
  }
}
