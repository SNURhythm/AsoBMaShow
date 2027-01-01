// Run in an empty temporary directory with GFX_ROOT set to the checkout.
#include "skin/beatoraja/SkinResourceCatalog.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace skin;
namespace fs = std::filesystem;

static ValidatedBeatorajaSkinModel fontModel(std::string path, unsigned styles = 1) {
  ValidatedBeatorajaSkinModel model;
  SkinFontResource font{.id=1, .authoredName="face", .virtualPath=path};
  if (path.ends_with(".fnt"))
    font.bitmap = SkinBitmapFontResource{.id=1, .virtualPath=path};
  model.model.resources.emplace_back(font);
  for (unsigned i = 1; i <= styles; ++i)
    model.model.objects.push_back({.id=i, .authoredName="label" + std::to_string(i),
        .payload=SkinTextObject{.font=1, .literal="AV", .pointSize=int(15 + i)}, .critical=true});
  return model;
}

static void report(const char *label, const SkinResourcePlanResult &r) {
  std::cout << label << " plan=" << bool(r.plan) << " cancelled=" << r.cancelled
            << " atlases=" << (r.plan ? r.plan->atlases.size() : 0);
  for (const auto &d : r.diagnostics) std::cout << ' ' << d.code;
  std::cout << '\n';
}

int main() {
  if (!std::getenv("GFX_ROOT")) return 1;
  const fs::path repo = std::getenv("GFX_ROOT");
  const fs::path fixtures = repo / "tests/fixtures/beatoraja_skin/resources";
  const auto root = fs::current_path() / "gfx-fonts";
  if (!fs::create_directory(root)) throw std::runtime_error("use an empty directory");
  const auto source = root / "visible/Sample";
  const auto fonts = source / "entry/fonts";
  fs::create_directories(fonts);
  std::ofstream(source / "entry/play.luaskin") << "return {}\n";
  fs::copy_file(fixtures / "bitmap-font/fixture.fnt", fonts / "fixture.fnt");
  fs::copy_file(fixtures / "bitmap-font/page.png", fonts / "page.png");
  fs::copy_file(fixtures / "fixture.ttf", fonts / "fixture.ttf");
  fs::copy_file(repo / "assets/fonts/notosanscjkjp.ttf", fonts / "large.ttf");
  std::ifstream input(fonts / "fixture.fnt");
  std::string descriptor((std::istreambuf_iterator<char>(input)), {});
  descriptor.replace(descriptor.rfind("page.png"), 8, "second.png");
  std::ofstream(fonts / "two.fnt") << descriptor;
  std::ofstream(fonts / "second.png").put('X');
  fs::resize_file(fonts / "second.png", 8 * 1024 * 1024);
  fs::create_directory(source / "entry/Images");
  fs::copy_file(fixtures / "fixture.png", source / "entry/Images/A.PNG");
  std::ofstream(source / "entry/broken.png") << "invalid";
  const auto package = *normalizePackageId("Sample").package;
  const auto entry = *normalizeEntryPath(package, "entry/play.luaskin").entry;
  SkinStorageRoots roots{.visiblePackages=root/"visible", .privateRevisions=root/"private",
      .privateCatalog=root/"catalog", .profileOverlays=root/"overlays", .liveSources=true};
  auto aliases = createPlatformSkinAliasDetector();
  auto snapshot = SkinTreeSnapshotter(roots, *aliases).snapshot(source, package, {}, {});
  std::string error;
  auto lease = std::move(snapshot.prepared.value()).publish(error);
  if (!lease) throw std::runtime_error(error);
  auto files = LuaSkinFileSystem::create({.revision=lease->readView(), .entry=entry, .storageRoots=roots});
  if (!files.fileSystem) return 2;
  BeatorajaSkinConfiguration config;
  auto run = [&](auto &service, const auto &model, std::stop_token stop = {}) {
    return service.decodeAndPlan({.revision=lease->clone(), .entry=entry,
        .fileSystem=*files.fileSystem, .model=model, .configuration=config, .stop=stop});
  };
  {
    std::stop_source stop;
    std::weak_ptr<std::vector<unsigned char>> buffer;
    std::atomic_bool finished = false;
    SkinResourcePreparationService service([&](std::span<const std::byte>, std::stop_token) {
      image_decode::DecodedImageData image{.width=40, .height=20,
        .rgba=std::make_shared<std::vector<unsigned char>>(3200)};
      if (finished.load()) return image;
      buffer = image.rgba;
      stop.request_stop();
      finished = true;
      return image;
    }, 1);
    report("bitmap stop", run(service, fontModel("fonts/two.fnt"), stop.get_token()));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    if (!finished) return 3;
    std::cout << "retained=" << !buffer.expired();
    service.shutdown();
    std::cout << " after shutdown=" << !buffer.expired() << '\n';
  }
  {
    SkinResourcePreparationService service;
    auto imageModel = [](std::string path) {
      ValidatedBeatorajaSkinModel m;
      m.model.resources.emplace_back(SkinImageResource{
        .id=1, .authoredName="decor", .virtualPath=path});
      m.model.objects.push_back({.id=1, .authoredName="decoration",
        .payload=SkinImageObject{.orderedStates={{.resource=1, .frames={{.w=40, .h=20}}}}}});
      return m;
    };
    for (auto path : {"Images/*.png", "Images/*.PNG", "Images/A.PNG"}) {
      auto r = run(service, imageModel(path));
      report(path, r);
      if (r.plan) std::cout << "images=" << r.plan->images.size() << '\n';
    }
    std::weak_ptr<std::vector<unsigned char>> cached;
    {
      SkinResourcePreparationService local;
      {
        auto r = run(local, imageModel("Images/A.PNG"));
        cached = r.plan->images.at(0).pixels.rgba;
      }
      local.decodeCache().dropAll();
      local.dropTextAtlasCache();
      std::cout << "decoded bytes=" << local.decodeCache().decodedBytes()
                << " retained=" << !cached.expired();
      auto next = run(local, imageModel("Images/A.PNG"));
      std::cout << " same ptr=" << (next.plan->images.at(0).pixels.rgba == cached.lock());
    }
    std::cout << " after destruction=" << !cached.expired() << '\n';
    auto m = imageModel("broken.png");
    m.model.resources.emplace_back(SkinImageResource{
        .id=2, .authoredName="notes", .virtualPath="broken.png"});
    SkinNoteObject note;
    note.lanes.emplace_back().visuals[SkinNoteVisualKind::Normal] =
        SkinSpriteFrames{.resource=2, .frames={{.w=40, .h=20}}};
    m.model.objects.push_back({.id=2, .authoredName="lane", .payload=note, .critical=true});
    for (int pass = 0; pass < 2; ++pass) {
      const auto validation = service.validateResources({.revision=lease->readView(), .entry=entry,
        .fileSystem=*files.fileSystem, .model=m, .configuration=config});
      std::cout << "validation=" << validation.valid << '\n';
      auto r = run(service, m);
      report(pass ? "notes first" : "decoration first", r);
      if (r.plan) std::cout << "images=" << r.plan->images.size() << '\n';
      std::swap(m.model.resources.front(), m.model.resources.back());
    }
  }
  for (auto [font, file] : {std::pair{"fonts/fixture.fnt", "page.png"},
                             std::pair{"fonts/fixture.ttf", "fixture.ttf"}}) {
    SkinResourcePreparationService service;
    auto model = fontModel(font);
    report(file, run(service, model));
    std::ofstream(fonts / file, std::ios::binary | std::ios::trunc) << "invalid";
    report("changed, warm", run(service, model));
    service.decodeCache().dropAll();
    service.dropTextAtlasCache();
    report("changed, cold", run(service, model));
  }
  {
    SkinResourcePreparationService service;
    auto model = fontModel("fonts/large.ttf", 9);
    std::cout << "nine styles, input bytes=" << 9 * fs::file_size(fonts / "large.ttf") << '\n';
    report("first", run(service, model));
    report("second", run(service, model));
    service.dropTextAtlasCache();
    report("after clear", run(service, model));
    service.dropTextAtlasCache();
    for (auto &object : model.model.objects) object.critical = false;
    report("optional first", run(service, model));
    report("optional second", run(service, model));
  }
}
