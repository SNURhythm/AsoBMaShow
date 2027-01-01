// Run with GFX_ROOT set to the checkout from an empty temporary directory (macOS).
#include "skin/beatoraja/SkinMovieCatalog.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace skin;
namespace fs = std::filesystem;

struct Device final : SkinMovieDevice {
  fs::path folder;
  std::optional<SkinMovieLoadResult> load(const fs::path &path, const SkinMovieLoadLimits &limits,
                                        std::stop_token) override {
    folder = path.parent_path();
    return SkinMovieLoadResult{.handle={1}, .width=40, .height=20, .durationMillis=1000,
        .decodedBytes=skinMovieDecodedLayout(40, 20, limits).value().residentBytes};
  }
  void destroy(SkinMoviePlayerHandle) noexcept override {}
  bool ownsCurrentThread() const noexcept override { return true; }
  void beginFrame() noexcept override {}
  SkinMovieFramePreparationResult prepareFrame(SkinMoviePlayerHandle,
      const SkinMovieCommand &, const PlaySkinViewport &) override { return {}; }
  void discardFrame() noexcept override {}
  void commitFrame() noexcept override {}
  void submitPrepared(std::size_t) noexcept override {}
};

int main() {
  if (!std::getenv("GFX_ROOT")) return 1;
  const auto root = fs::current_path() / "gfx-movies";
  if (!fs::create_directory(root)) throw std::runtime_error("use an empty directory");
  if (setenv("TMPDIR", root.c_str(), 1) || !fs::equivalent(root, fs::temp_directory_path())) return 2;
  const auto source = root / "visible/Mixed";
  fs::create_directories(source / "entry/art");
  std::ofstream(source / "entry/play.luaskin") << "return {}\n";
  std::ofstream(source / "entry/art/stage.mp4") << "mock movie";
  fs::copy_file(fs::path(std::getenv("GFX_ROOT")) /
      "tests/fixtures/beatoraja_skin/resources/fixture.png", source / "entry/art/stage.png");
  const auto package = *normalizePackageId("Mixed").package;
  const auto entry = *normalizeEntryPath(package, "entry/play.luaskin").entry;
  SkinStorageRoots roots{.visiblePackages=root/"visible", .privateRevisions=root/"private",
      .privateCatalog=root/"catalog", .profileOverlays=root/"overlays", .liveSources=true};
  auto aliases = createPlatformSkinAliasDetector();
  auto snapshot = SkinTreeSnapshotter(roots, *aliases).snapshot(source, package, {}, {});
  std::string error;
  auto lease = std::move(snapshot.prepared.value()).publish(error);
  if (!lease) throw std::runtime_error(error);
  auto files = LuaSkinFileSystem::create({.revision=lease->readView(), .entry=entry, .storageRoots=roots});
  if (!files.fileSystem) return 3;
  BeatorajaSkinConfiguration config;
  ValidatedBeatorajaSkinModel model;
  model.model.resources.emplace_back(SkinImageResource{
      .id=1, .authoredName="stage", .virtualPath="art/stage.mp4"});
  model.model.objects.push_back({.id=1, .authoredName="stage",
      .payload=SkinImageObject{.orderedStates={{.resource=1, .frames={{.w=40, .h=20}}}}}});
  auto device = std::make_shared<Device>();
  auto movies = [&] { return SkinMovieCatalog::prepare({
      .fileSystem=*files.fileSystem, .model=model, .configuration=config, .device=device}); };
  if (!movies().catalog || !fs::equivalent(device->folder.parent_path(), root)) return 4;
  const auto name = device->folder.filename().string();
  const auto split = name.rfind('-') + 1;
  const auto collision = root / (name.substr(0, split) + std::to_string(std::stoull(name.substr(split)) + 1));
  if (!fs::create_directory(collision)) return 5;
  std::ofstream(collision / "test-only-marker") << "synthetic";
  auto result = movies();
  std::cout << "second movie catalog=" << bool(result.catalog)
            << " marker remaining=" << fs::exists(collision / "test-only-marker") << '\n';
  std::get<SkinImageResource>(model.model.resources.front()).virtualPath = "art/*";
  SkinResourcePreparationService service;
  std::srand(42);
  int counts[2][2]{};
  for (int i = 0; i < 64; ++i) {
    auto image = service.decodeAndPlan({.revision=lease->clone(), .entry=entry,
      .fileSystem=*files.fileSystem, .model=model, .configuration=config});
    auto movie = movies();
    if (!image.plan || !movie.catalog) return 6;
    ++counts[!image.plan->images.empty()][movie.catalog->movieCount() > 0];
  }
  std::cout << "none=" << counts[0][0] << " image=" << counts[1][0]
            << " movie=" << counts[0][1] << " both=" << counts[1][1] << '\n';
}
