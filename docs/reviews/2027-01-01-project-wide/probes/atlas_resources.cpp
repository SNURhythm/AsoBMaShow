// Run in an empty temporary directory with GFX_ROOT pointing to the checkout.
#include "skin/beatoraja/SkinTextAtlas.h"
#include "skin/beatoraja/NumericGlyphAtlas.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include "skin/package/SkinTreeSnapshotter.h"
#include "tests/support/AllocationFailure.cpp"

#include <SDL3_ttf/SDL_ttf.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace skin;

static void paint(const fs::path &repo) {
  const auto path = repo / "tests/fixtures/color-font/color-emoji.ttf";
  std::ifstream input(path, std::ios::binary);
  SkinTextAtlasFontBytes face;
  face.encoded.resize(fs::file_size(path));
  if (!input.read(reinterpret_cast<char *>(face.encoded.data()), face.encoded.size()))
    throw std::runtime_error("font");
  if (!TTF_Init()) throw std::runtime_error("ttf");
  auto *font = TTF_OpenFontIO(SDL_IOFromConstMem(face.encoded.data(), face.encoded.size()), true, 32);
  if (!font) throw std::runtime_error("open");
  for (const char *run : {"\U0001f642", "\U0001f642\ufe0f"}) {
    int w = 0, h = 0;
    if (!TTF_GetStringSize(font, run, 0, &w, &h)) throw std::runtime_error("layout");
    std::cout << "SDL width=" << w << std::endl;
  }
  TTF_CloseFont(font);
  TTF_Quit();
  for (int opacity : {0, 67, 102, 120, 128, 137, 254, 255}) {
    SkinTextAtlasKey key{.font = 1, .pointSize = 32,
        .outlineRgba = {255, 255, 255, static_cast<unsigned char>(opacity)},
        .outlineWidth = 2, .fallbackChainDigest = "1:0"};
    auto result = buildSkinTextAtlas(1, key, {face}, {U'\U0001f642', U'\ufe0f'},
        {{U'\U0001f642', U'\ufe0f'}});
    if (!result.atlas) throw std::runtime_error(result.error);
    auto &atlas = *result.atlas;
    const auto &glyph = atlas.glyphs.at(U'\U0001f642');
    const auto &selector = atlas.glyphs.at(U'\ufe0f');
    std::size_t black = 0, visible = 0;
    auto &bytes = *atlas.pixels.rgba;
    for (std::size_t i = 0; i < bytes.size(); i += 4) {
      if (bytes[i + 3] == 0) continue;
      ++visible;
      black += bytes[i] == 0 && bytes[i + 1] == 0 && bytes[i + 2] == 0;
    }
    std::cout << "outline=" << opacity << " visible=" << visible << " black=" << black
              << " advance=" << glyph.advance << "+" << selector.advance
              << " kerning=" << atlas.kerning.at({U'\U0001f642', U'\ufe0f'}) << std::endl;
  }
  ScalableGlyphCacheAccessor cache;
  cache.find = [](char32_t c) {
    return SkinPreparedGlyphBitmap{.codepoint = c, .advance = 4, .width = 5, .height = 5,
        .padding = 2, .contentWidth = 1, .contentHeight = 1, .opaquePixels = 1, .alpha = {128}};
  };
  for (const unsigned char opacity : {0, 255}) {
    SkinTextAtlasKey key{.font = 1, .pointSize = 16, .outlineRgba = {255, 255, 255, opacity},
                         .outlineWidth = 1, .fallbackChainDigest = "1:0"};
    auto result = buildSkinTextAtlas(1, key, {face}, {U'.'}, {}, SkinSafetyPolicy{},
        SkinResourcePolicy::maximumScalableFontPaintBlendOperations, {}, {}, &cache);
    if (!result.atlas) throw std::runtime_error(result.error);
    auto &atlas = *result.atlas;
    const auto region = atlas.glyphs.at(U'.').region;
    std::cout << "outline=" << int(opacity);
    for (int x : {1, 2}) {
      std::cout << (x == 1 ? " neighbor" : " center");
      const auto start = ((region.y + 2) * atlas.pixels.width + region.x + x) * 4;
      for (int c = 0; c < 4; ++c) std::cout << " " << int(atlas.pixels.rgba->at(start + c));
    }
    std::cout << std::endl;
  }
}

static void digits() {
  for (int cells : {24, 26}) {
    for (int rows : {1, 32, 128}) {
      NumericGlyphAtlasRequest request;
      request.kind = cells == 24 ? NumericGlyphAtlasKind::Number : NumericGlyphAtlasKind::Float;
      request.format.integerDigits = 4;
      request.source.resource = 1;
      request.source.cycleMillis = 1000;
      for (int row = 0; row < rows; ++row)
        for (int x = 0; x < cells; ++x)
          request.source.frames.push_back({.x = x * 8, .y = row * 12, .w = 8, .h = 12});
      std::size_t bytes, allocations, retained;
      {
        test_support::AllocationSizeObserver watch;
        auto result = partitionNumericGlyphAtlas(request);
        const auto &set = result.atlas.value().digits;
        if (!set.negative || set.positive.frames.size() != set.negative->frames.size())
          throw std::runtime_error("negative set");
        retained = (set.positive.frames.size() + set.negative->frames.size()) * sizeof(SkinSourceRect);
        bytes = watch.totalBytes();
        allocations = watch.count();
      }
      std::cout << "columns=" << cells << " rows=" << rows << " allocations=" << allocations
                << " bytes=" << bytes << " retained=" << retained << std::endl;
    }
  }
}

struct CountingDevice : SkinTextureDevice {
  std::uint16_t count = 0;
  bgfx::TextureHandle create(const image_decode::DecodedImageData &) override { return {++count}; }
  void destroy(bgfx::TextureHandle) noexcept override {}
  bool ownsCurrentThread() const noexcept override { return true; }
};

static void characters() {
  const auto root = fs::current_path() / "atlas_resources";
  if (!fs::create_directory(root)) throw std::runtime_error("fresh directory required");
  const auto source = root / "source";
  fs::create_directory(source);
  std::ofstream(source / "main.luaskin") << "return {type=4, name='Fixture', w=640, h=480}\n";
  constexpr unsigned side = 512;
  std::vector<unsigned char> bmp(54 + side * side * 3, 0);
  auto put = [&](int offset, unsigned value) {
    for (int i = 0; i < 4; ++i) bmp[offset + i] = static_cast<unsigned char>(value >> (i * 8));
  };
  bmp[0] = 'B'; bmp[1] = 'M';
  put(2, bmp.size()); put(10, 54); put(14, 40); put(18, side); put(22, side);
  bmp[26] = 1; bmp[28] = 24;
  for (int i = 0; i < 8; ++i) {
    std::fill(bmp.begin() + 54, bmp.end(), static_cast<unsigned char>(24 * (i + 1)));
    bmp[54] = 0;
    std::ofstream(source / (std::to_string(i) + ".bmp"), std::ios::binary)
        .write(reinterpret_cast<const char *>(bmp.data()), bmp.size());
  }
  for (bool full : {false, true}) {
    std::ofstream chp(source / (full ? "full.chp" : "simple.chp"));
    chp << "#CharBMP\t0.bmp\n#SelectCG\t6.bmp\n#Size\t40\t20\n#00\t0\t0\t10\t10\n#Pattern\t1\t00\n";
    if (full)
      chp << "#CharBMP2P\t1.bmp\n#CharTex\t2.bmp\n#CharTex2P\t3.bmp\n#CharFace\t4.bmp\n"
             "#CharFace2P\t5.bmp\n#SelectCG2P\t7.bmp\n#Texture\t1\t00\n"
             "#CharFaceUpperSize\t0\t0\t10\t10\n#CharFaceAllSize\t0\t0\t20\t20\n";
  }
  SkinStorageRoots roots{.visiblePackages=root/"visible", .privateRevisions=root/"private",
                         .privateCatalog=root/"catalog", .profileOverlays=root/"overlays"};
  const auto package = normalizePackageId("SyntheticAtlas").package.value();
  const auto entry = normalizeEntryPath(package, "main.luaskin").entry.value();
  auto aliases = createPlatformSkinAliasDetector();
  auto snapshot = SkinTreeSnapshotter(roots, *aliases).snapshot(source, package, {}, {});
  std::string error;
  auto lease = std::move(snapshot.prepared.value()).publish(error);
  if (!lease) throw std::runtime_error(error);
  auto files = LuaSkinFileSystem::create({.revision=lease->readView(), .entry=entry, .storageRoots=roots});
  BeatorajaSkinConfiguration config;
  SkinResourcePreparationService service;
  for (const char *name : {"simple.chp", "full.chp"}) {
    ValidatedBeatorajaSkinModel model;
    model.model.header.type = 4;
    model.model.resources.push_back(SkinImageResource{.id=1, .authoredName="chara", .virtualPath=name});
    model.model.objects.push_back({.id=1, .authoredName="select",
        .payload=SkinPmCharaObject{.source=1, .sourceName="chara", .sourcePath=name, .color=1, .type=5}});
    model.model.destinations.push_back({.object=1,
        .presentation={.frames={{.x=0, .y=0, .width=512, .height=512}}}});
    auto result = service.decodeAndPlan({.revision=lease->clone(), .entry=entry,
        .fileSystem=*files.fileSystem, .model=model, .configuration=config});
    if (!result.plan) throw std::runtime_error("plan");
    auto &plan = *result.plan;
    const auto &frame = plan.pomyuCharas.at(0).animations.at(0).frames.at(0);
    std::size_t unused = 0;
    for (const auto &image : plan.images) {
      if (image.regions.empty()) ++unused;
      if (image.id == frame.resource && image.pixels.rgba->at(0) != 168)
        throw std::runtime_error("select image");
    }
    std::cout << name << " bytes=" << plan.decodedBytes << " images=" << plan.images.size()
              << " unused=" << unused;
    auto device = std::make_shared<CountingDevice>();
    auto upload = SkinResourceCatalog::upload(std::move(plan), device);
    if (!upload.catalog) throw std::runtime_error("upload");
    std::cout << " created=" << device->count << std::endl;
  }
}

int main() {
  if (!std::getenv("GFX_ROOT")) return 1;
  paint(std::getenv("GFX_ROOT"));
  digits();
  characters();
}
