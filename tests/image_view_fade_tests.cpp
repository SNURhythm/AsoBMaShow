#include "ArchiveFile.h"
#include <archive.h>
#include <archive_entry.h>
#include "rendering/UniformCache.h"
#include "view/ImageView.h"
#include "ui/PresentationSchedule.h"
#include "support/AllocationFailure.h"

#define MINIZ_NO_ZLIB_COMPATIBLE_NAMES
#include "../third_party/miniz/miniz.h"

#include <bgfx/bgfx.h>

#include <array>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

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
  if (!condition) {
    std::cerr << message << '\n';
    std::exit(1);
  }
}

bool sameColor(const Color &actual, const Color &expected) {
  return actual.r == expected.r && actual.g == expected.g &&
         actual.b == expected.b && actual.a == expected.a;
}

void writeSinglePixelPpm(const std::filesystem::path &path) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << "P6\n1 1\n255\n";
  const char pixel[] = {static_cast<char>(0x33), static_cast<char>(0x66),
                        static_cast<char>(0x99)};
  output.write(pixel, sizeof(pixel));
}

void writePpm(const std::filesystem::path &path, int width, int height) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << "P6\n" << width << ' ' << height << "\n255\n";
  const char pixel[] = {static_cast<char>(0x33), static_cast<char>(0x66),
                        static_cast<char>(0x99)};
  for (int index = 0; index < width * height; ++index) {
    output.write(pixel, sizeof(pixel));
  }
}

void writeArchivedPng(const std::filesystem::path &path) {
  constexpr int width = 4096, height = 2048;
  std::vector<unsigned char> png{137, 80, 78, 71, 13, 10, 26, 10};
  const auto bigEndian = [](std::vector<unsigned char> &bytes, std::uint32_t value) {
    for (int shift : {24, 16, 8, 0}) bytes.push_back((value >> shift) & 255);
  };
  const auto chunk = [&](const char *type, const std::vector<unsigned char> &data) {
    bigEndian(png, static_cast<std::uint32_t>(data.size()));
    const auto start = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    bigEndian(png, static_cast<std::uint32_t>(mz_crc32(0, png.data() + start, data.size() + 4)));
  };
  std::vector<unsigned char> header;
  bigEndian(header, width);
  bigEndian(header, height);
  header.insert(header.end(), {8, 0, 0, 0, 0});
  chunk("IHDR", header);
  std::vector<unsigned char> rows((width + 1) * height, 0x66);
  for (int y = 0; y < height; ++y) rows[y * (width + 1)] = 0;
  mz_ulong size = mz_compressBound(rows.size());
  std::vector<unsigned char> compressed(size);
  require(mz_compress(compressed.data(), &size, rows.data(), rows.size()) == MZ_OK,
          "archived PNG fixture compresses");
  compressed.resize(size);
  chunk("IDAT", compressed);
  chunk("IEND", {});
  auto *zip = archive_write_new();
  require(zip && archive_write_set_format_zip(zip) == ARCHIVE_OK &&
              archive_write_open_filename(zip, path.string().c_str()) == ARCHIVE_OK,
          "artwork ZIP fixture opens");
  auto *entry = archive_entry_new();
  require(entry != nullptr, "artwork ZIP entry allocates");
  archive_entry_set_pathname(entry, "artwork.png");
  archive_entry_set_size(entry, png.size());
  archive_entry_set_filetype(entry, AE_IFREG);
  archive_entry_set_perm(entry, 0644);
  require(archive_write_header(zip, entry) == ARCHIVE_OK &&
              archive_write_data(zip, png.data(), png.size()) == static_cast<la_ssize_t>(png.size()),
          "artwork ZIP fixture is written");
  archive_entry_free(entry);
  archive_write_free(zip);
}

void checkArchivedThumbnailCache(const std::filesystem::path &zip) {
  // An absent member keeps the async decoder from generating a replacement.
  const auto path = archive_file::makeVirtualPath(zip, "missing.png");
  auto cacheKey = path;
  cacheKey += ".asobmashow-thumb256-v1.rgba";
  const auto stored = archive_file::materializeFileBytes(cacheKey, {
      'A', 'S', 'O', 'B', 'T', 'H', 'M', '1', 1, 0, 0, 0, 1, 0, 0, 0, 1, 2, 3, 255});
  require(stored.has_value(), "archived preview fixture is saved");
  const auto previewWidth = [&] {
    ImageView view(0, 0, 32, 32);
    view.setImageAsync(fspath_to_path_t(path), false);
    return view.imageWidth();
  };
  require(previewWidth() == 1, "a complete archived preview appears synchronously");
#ifndef _WIN32
  const auto alias = zip.parent_path() / "unrelated.rgba";
  std::filesystem::create_hard_link(*stored, alias);
  require(previewWidth() == 0, "a hard-linked preview is ignored");
  std::filesystem::remove(*stored);
  std::filesystem::create_symlink(alias, *stored);
  require(previewWidth() == 0, "a symlinked preview is ignored");
  std::filesystem::remove(*stored);
  std::filesystem::rename(alias, *stored);
#endif
  std::ofstream(*stored, std::ios::binary | std::ios::app).put('x');
  require(previewWidth() == 0, "a preview with trailing bytes is ignored");
  std::filesystem::resize_file(*stored, 19);
  require(previewWidth() == 0, "a truncated preview is ignored");
  std::filesystem::remove(*stored);
}

#ifndef _WIN32
bool writeAll(int descriptor, const char *data, std::size_t size) {
  while (size > 0) {
    const ssize_t written = write(descriptor, data, size);
    if (written <= 0) {
      return false;
    }
    data += written;
    size -= static_cast<std::size_t>(written);
  }
  return true;
}

bool writePpm(int descriptor, int width, int height) {
  const std::string header =
      "P6\n" + std::to_string(width) + ' ' + std::to_string(height) +
      "\n255\n";
  if (!writeAll(descriptor, header.data(), header.size())) {
    return false;
  }
  const std::vector<char> row(static_cast<std::size_t>(width) * 3U,
                              static_cast<char>(0x66));
  for (int y = 0; y < height; ++y) {
    if (!writeAll(descriptor, row.data(), row.size())) {
      return false;
    }
  }
  return true;
}
#endif
} // namespace

int main() {
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 64;
  init.resolution.height = 64;
  require(bgfx::init(init), "headless bgfx initializes for image fade state");

  {
    const auto root = std::filesystem::temp_directory_path() /
        ("asobmashow-case-artwork-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root / "Artwork");
    writeSinglePixelPpm(root / "Artwork" / "Jacket.PPM");
    require(imageResourceAvailable(root / "artwork" / "jacket.ppm"),
            "chart artwork availability resolves mismatched directory and filename casing");
    std::filesystem::remove_all(root);
  }

  {
    ImageView image(0, 0, 64, 64);
    auto revision = ui::revisions();
    image.clearAmbientGlow();
    image.clearFade();
    image.clearScrimColor();
    image.setContentMode(ImageView::ContentMode::Stretch);
    require(ui::revisions() == revision, "empty image appearance setters remain idle");
    image.setContentMode(ImageView::ContentMode::Contain);
    require(ui::revisions() != revision, "content mode changes wake presentation");
    image.setFade(ImageFadeDirection::LeftToRight, 0.5f);
    revision = ui::revisions();
    image.setFade(ImageFadeDirection::LeftToRight, 0.5f);
    require(ui::revisions() == revision, "equal image fade remains idle");
    image.setScrimColor(Color(20, 30, 40, 50));
    revision = ui::revisions();
    image.setThemedScrimColor([] { return Color(20, 30, 40, 50); });
    require(ui::revisions() == revision, "equal themed image color remains idle");
    ArtworkGlow glow{.intensity = 0.5f, .spread = 20};
    image.setAmbientGlow(glow);
    require(ui::revisions() != revision, "new glow wakes presentation");
    revision = ui::revisions();
    image.setAmbientGlow(glow);
    require(ui::revisions() == revision, "equal audio glow remains idle");
    glow.spectrum[2] = 0.5f;
    image.setAmbientGlow(glow);
    require(ui::revisions() != revision, "changed glow spectrum wakes presentation");
    image.clearAmbientGlow();
    revision = ui::revisions();
    image.clearAmbientGlow();
    require(ui::revisions() == revision, "settled glow does not perpetually invalidate");
  }

  {
    const auto root = std::filesystem::temp_directory_path() /
        ("asobms-archived-artwork-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(root);
    const auto zip = root / "artwork.zip";
    writeArchivedPng(zip);
    const auto path = archive_file::makeVirtualPath(zip, "artwork.png");
    {
      test_support::AllocationSizeObserver allocations;
      require(imageResourceAvailable(path), "large archived artwork remains available");
      require(allocations.largest() <= 2048U * 1024U * 4U,
              "archived artwork availability retains the 2048-pixel decode target");
    }
    {
      ImageView thumbnail(0, 0, 64, 32);
      test_support::AllocationSizeObserver allocations;
      require(thumbnail.setImage(fspath_to_path_t(path)), "archived thumbnail loads");
      require(thumbnail.imageWidth() == 64 && thumbnail.imageHeight() == 32,
              "archived output respects the requested thumbnail dimensions");
      require(allocations.largest() < 1024U * 1024U,
              "thumbnail decode retains only a bounded intermediate for cache generation");
    }
    ImageView artwork(0, 0, 1, 1);
    bool ready = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!ready && std::chrono::steady_clock::now() < deadline) {
      ready = artwork.setImageAsyncShared(fspath_to_path_t(path), true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(ready && artwork.imageWidth() == 2048 && artwork.imageHeight() == 1024,
            "archived shared artwork keeps its full requested resolution");
    checkArchivedThumbnailCache(zip);
    ImageView::dropAllCache();
    std::filesystem::remove_all(root);
  }

  {
    const auto fixtureRoot = std::filesystem::temp_directory_path() /
        ("asobmashow-shared-artwork-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(fixtureRoot);
    const auto source = fixtureRoot / "artwork.pgm";
    {
      std::ofstream output(source, std::ios::binary);
      // Cross the shared-image dimension bound without making the 1-pixel
      // thumbnail cache-isolation check resize a full-screen source.
      output << "P5\n4096 16\n255\n";
      const std::string row(4096, char(0x66));
      for (int index = 0; index < 16; ++index) output.write(row.data(), row.size());
    }
    const path_t imagePath = fspath_to_path_t(source);
    ImageView::dropAllCache();
    struct LayoutImageView : ImageView {
      using ImageView::ImageView;
      using ImageView::onLayout;
    };
    LayoutImageView artwork(0, 0, 1, 1);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool ready = false;
    while (!ready && std::chrono::steady_clock::now() < deadline) {
      ready = artwork.setImageAsyncShared(imagePath, true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(ready, "large shared artwork is downsampled, not rejected");
    require(artwork.imageWidth() == 2048 && artwork.imageHeight() == 8,
            "shared artwork request bounds the actual decoded dimensions");
    const auto shared = ImageView::findChartImage(imagePath);
    require(shared && shared->width == 2048 && shared->height == 8 &&
                shared->byteSize() == 64U * 1024U,
            "shared chart cache retains 64 KiB rather than 256 KiB");
    ImageView thumbnail(0, 0, 1, 1);
    ready = false;
    const auto thumbnailDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!ready && std::chrono::steady_clock::now() < thumbnailDeadline) {
      ready = thumbnail.setImageAsync(imagePath, true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(ready, "one-pixel thumbnail finishes loading within the test deadline");
    require(thumbnail.imageWidth() == 1 && thumbnail.imageHeight() == 1,
            "shared artwork does not collide with a one-pixel thumbnail cache key");
    const auto thumbnailRevision = ui::revisions().visual;
    require(thumbnail.setImageAsync(imagePath, true) &&
                ui::revisions().visual == thumbnailRevision,
            "rebinding ready thumbnail does not recreate its texture");
    artwork.onLayout();
    require(artwork.imageWidth() == 2048 && artwork.imageHeight() == 8,
            "layout does not replace shared artwork with a display-sized thumbnail");
    ImageView reused(0, 0, 1, 1);
    require(reused.setImageAsyncShared(imagePath, true) &&
                reused.imageWidth() == 2048 && reused.imageHeight() == 8,
            "shared artwork reuses its bounded cache entry");
    const auto artworkRevision = ui::revisions().visual;
    require(reused.setImageAsyncShared(imagePath, true) &&
                ui::revisions().visual == artworkRevision,
            "rebinding ready shared artwork does not recreate its texture");
    ImageView rebound(0, 0, 1, 1);
    require(rebound.setImageAsync(imagePath, true) && rebound.imageWidth() == 1,
            "rebind fixture begins with a different decoded cache key");
    require(rebound.setImageAsyncShared(imagePath, true) &&
                rebound.imageWidth() == 2048 && rebound.imageHeight() == 8,
            "changing to an already cached key replaces the previous texture");
    ImageView::dropAllCache();
    std::filesystem::remove_all(fixtureRoot);
  }

  {
    const auto source = std::filesystem::temp_directory_path() /
        ("asobmashow-large-encoded-artwork-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".ppm");
    writeSinglePixelPpm(source);
    std::filesystem::resize_file(source, 32U * 1024U * 1024U + 1U);
    require(imageResourceAvailable(source),
            "selected chart availability accepts a source larger than the thumbnail limit");
    const path_t imagePath = fspath_to_path_t(source);
    ImageView::dropAllCache();
    ImageView artwork(0, 0, 1, 1);
    bool ready = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!ready && std::chrono::steady_clock::now() < deadline) {
      ready = artwork.setImageAsyncShared(imagePath, true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(ready && artwork.imageWidth() == 1 && artwork.imageHeight() == 1,
            "selected chart artwork accepts an encoded source larger than 32 MiB");
    ImageView thumbnail(0, 0, 1, 1);
    thumbnail.setImageAsync(imagePath, true);
    const auto thumbnailDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (ImageView::pendingAsyncDecodeCountForTesting(imagePath) != 0 &&
           std::chrono::steady_clock::now() < thumbnailDeadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(ImageView::pendingAsyncDecodeCountForTesting(imagePath) == 0,
            "library thumbnail request completes within the test deadline");
    require(!thumbnail.setImageAsync(imagePath, true),
            "library thumbnails retain their encoded source limit after shared chart loading");
    require(thumbnail.imageWidth() == 0,
            "a library thumbnail does not inherit an unrestricted chart decode");
    ImageView::dropAllCache();
    std::filesystem::remove(source);
  }

  {
    ImageView image(0, 0, 100, 50);
    require(!image.fade().has_value(), "image starts without a fade");
    require(!image.scrimColor().has_value(),
            "image starts without a readability scrim");

    image.setScrimColor(Color(3, 4, 5, 96));
    require(image.scrimColor().has_value() &&
                sameColor(*image.scrimColor(), Color(3, 4, 5, 96)),
            "image stores a fixed scrim independently of fade state");

    bool useLightScrim = false;
    image.setThemedScrimColor([&useLightScrim] {
      return useLightScrim ? Color(255, 255, 255, 168)
                           : Color(5, 10, 18, 144);
    });
    require(image.scrimColor().has_value() &&
                sameColor(*image.scrimColor(), Color(5, 10, 18, 144)),
            "themed scrim evaluates immediately");
    useLightScrim = true;
    image.propagateThemeChange();
    require(image.scrimColor().has_value() &&
                sameColor(*image.scrimColor(),
                          Color(255, 255, 255, 168)),
            "themed scrim reevaluates during theme propagation");

    image.setFade(ImageFadeDirection::RightToLeft, 2.0F);
    require(image.fade().has_value() &&
                image.fade()->direction == ImageFadeDirection::RightToLeft &&
                image.fade()->strength == 1.0F,
            "image stores direction and clamps high fade strength");

    image.setFade(ImageFadeDirection::TopToBottom, 0.25F);
    require(image.fade().has_value() &&
                image.fade()->direction == ImageFadeDirection::TopToBottom &&
                image.fade()->strength == 0.25F,
            "setting fade replaces direction and strength");

    image.clearFade();
    require(!image.fade().has_value(), "clear fade restores normal rendering");

    image.clearScrimColor();
    require(!image.scrimColor().has_value(),
            "clearing scrim restores untreated image color");
  }

  {
    const std::filesystem::path sourcePath =
        "/definitely-missing/asobmashow-jacket-performance.png";
    int sourcePathNormalizations = 0;
    archive_file::setCachePathNormalizer(
        [&sourcePathNormalizations,
         sourcePath](std::filesystem::path &normalized) {
          if (normalized == sourcePath) {
            ++sourcePathNormalizations;
          }
        });
    ImageView::dropAllCache();

    ImageView image(0, 0, 100, 50);
    image.setImageAsync(fspath_to_path_t(sourcePath), true);
    const int sourceNormalizationsAfterBinding = sourcePathNormalizations;
    RenderContext renderContext;
    image.render(renderContext);
    image.render(renderContext);
    image.render(renderContext);

    archive_file::setCachePathNormalizer({});
    require(sourceNormalizationsAfterBinding == 0,
            "normal async jacket binding skips source filesystem identity");
    require(sourcePathNormalizations == 0,
            "normal async jacket polling remains source-metadata-free");
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-evicted-ticket-" +
         std::to_string(std::chrono::steady_clock::now()
                            .time_since_epoch()
                            .count()));
    std::filesystem::create_directories(fixtureRoot);
    const std::filesystem::path artworkPath = fixtureRoot / "artwork.ppm";
    const path_t imagePath = fspath_to_path_t(artworkPath);
    writeSinglePixelPpm(artworkPath);
    ImageView::dropAllCache();
    ImageView image(0, 0, 8, 8);
    image.setImageAsync(imagePath, true);

    ImageView::evictDecodedImageCache();
    const auto reloadDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (image.imageWidth() == 0 &&
           std::chrono::steady_clock::now() < reloadDeadline) {
      image.setImageAsync(imagePath, true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(image.imageWidth() == 1 && image.imageHeight() == 1,
            "memory eviction lets a live image replace its stale ticket");
    std::filesystem::remove_all(fixtureRoot);
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-failed-ticket-" +
         std::to_string(std::chrono::steady_clock::now()
                            .time_since_epoch()
                            .count()));
    std::filesystem::create_directories(fixtureRoot);
    const std::filesystem::path artworkPath = fixtureRoot / "artwork.ppm";
    const path_t imagePath = fspath_to_path_t(artworkPath);
    ImageView::dropAllCache();
    ImageView image(0, 0, 8, 8);
    image.setImageAsync(imagePath, true);

    const auto failureDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (ImageView::pendingAsyncDecodeCountForTesting(imagePath) != 0 &&
           std::chrono::steady_clock::now() < failureDeadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(ImageView::pendingAsyncDecodeCountForTesting(imagePath) == 0,
            "missing image decode reaches a terminal failure");

    writeSinglePixelPpm(artworkPath);
    const auto retryDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (image.imageWidth() == 0 &&
           std::chrono::steady_clock::now() < retryDeadline) {
      image.setImageAsync(imagePath, true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(image.imageWidth() == 1 && image.imageHeight() == 1,
            "a failed async decode can retry when its source becomes ready");
    writePpm(artworkPath, 2, 1);
    ImageView::dropCache(imagePath);
    ImageView replacement(0, 0, 8, 8);
    bool replacementReady = false;
    const auto replacementDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!replacementReady && std::chrono::steady_clock::now() < replacementDeadline) {
      replacementReady = replacement.setImageAsync(imagePath, true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(replacementReady && replacement.imageWidth() == 2,
            "another consumer repopulates the dropped key with changed image data");
    require(image.setImageAsync(imagePath, true) && image.imageWidth() == 2,
            "rebinding a replaced cache entry uploads its new pixels");
    ImageView::dropAllCache();
    std::filesystem::remove_all(fixtureRoot);
  }

#ifndef _WIN32
  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-persisted-file-thumbnail-" +
         std::to_string(getpid()) + "-" +
         std::to_string(std::chrono::steady_clock::now()
                            .time_since_epoch()
                            .count()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);
    const std::filesystem::path artworkPath = fixtureRoot / "jacket.ppm";
    writePpm(artworkPath, 512, 256);

    ImageView::dropAllCache();
    ImageView firstLoad(0, 0, 256, 128);
    firstLoad.setImageAsync(artworkPath.string(), false);
    const auto firstLoadDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (firstLoad.imageWidth() == 0 &&
           std::chrono::steady_clock::now() < firstLoadDeadline) {
      firstLoad.setImageAsync(artworkPath.string(), false);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(firstLoad.imageWidth() > 0,
            "ordinary artwork finishes its initial decode");

    ImageView::dropAllCache();
    ImageView coldReload(0, 0, 256, 128);
    coldReload.setImageAsync(artworkPath.string(), false);
    const bool restoredThumbnailImmediately = coldReload.imageWidth() != 0;

    const auto refreshDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (coldReload.imageWidth() != 256 &&
           std::chrono::steady_clock::now() < refreshDeadline) {
      coldReload.setImageAsync(artworkPath.string(), false);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(coldReload.imageWidth() == 256 && coldReload.imageHeight() == 128,
            "ordinary artwork is downsampled to its rendered dimensions");

    ImageView::dropAllCache();
    std::filesystem::remove_all(fixtureRoot);
    require(!restoredThumbnailImmediately,
            "ordinary jacket or banner does not restore a disk preview");
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-resize-refresh-" + std::to_string(getpid()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);
    const std::filesystem::path artworkPath = fixtureRoot / "jacket.ppm";
    writePpm(artworkPath, 512, 256);

    ImageView::dropAllCache();
    ImageView artwork(0, 0, 64, 32);
    artwork.setImageAsync(artworkPath.string(), true);
    const auto initialDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (artwork.imageWidth() != 64 &&
           std::chrono::steady_clock::now() < initialDeadline) {
      artwork.setImageAsync(artworkPath.string(), true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(artwork.imageWidth() == 64 && artwork.imageHeight() == 32,
            "artwork initially decodes for its compact layout");

    std::filesystem::remove(artworkPath);
    require(mkfifo(artworkPath.c_str(), 0600) == 0,
            "resize refresh fixture creates a named pipe");
    {
      View::LayoutBatchScope layoutBatch;
      artwork.setWidth(256);
      artwork.setHeight(128);
    }

    int writer = -1;
    const auto readerDeadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    while (writer < 0 && std::chrono::steady_clock::now() < readerDeadline) {
      writer = open(artworkPath.c_str(), O_WRONLY | O_NONBLOCK);
      if (writer < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    require(writer >= 0,
            "enlarging a bound image starts a higher-resolution decode");
    const int writerFlags = fcntl(writer, F_GETFL);
    require(writerFlags >= 0 &&
                fcntl(writer, F_SETFL, writerFlags & ~O_NONBLOCK) == 0,
            "resize refresh fixture enables blocking writes");
    require(writePpm(writer, 512, 256),
            "resize refresh worker receives a complete image");
    close(writer);

    const auto refreshDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (artwork.imageWidth() != 256 &&
           std::chrono::steady_clock::now() < refreshDeadline) {
      artwork.setImageAsync(artworkPath.string(), true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(artwork.imageWidth() == 256 && artwork.imageHeight() == 128,
            "enlarged artwork replaces its compact decoded texture");

    ImageView::dropAllCache();
    std::filesystem::remove_all(fixtureRoot);
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-independent-list-artwork-" +
         std::to_string(getpid()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);
    const std::filesystem::path blockedPath = fixtureRoot / "blocked.ppm";
    const std::filesystem::path readyPath = fixtureRoot / "ready.ppm";
    require(mkfifo(blockedPath.c_str(), 0600) == 0,
            "blocked list artwork fixture creates a named pipe");
    writeSinglePixelPpm(readyPath);

    ImageView::dropAllCache();
    ImageView blockedArtwork(0, 0, 8, 8);
    blockedArtwork.setImageAsync(blockedPath.string(), false);

    int writer = -1;
    const auto readerDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (writer < 0 && std::chrono::steady_clock::now() < readerDeadline) {
      writer = open(blockedPath.c_str(), O_WRONLY | O_NONBLOCK);
      if (writer < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    require(writer >= 0,
            "one list artwork decode starts reading the blocked fixture");

    ImageView readyArtwork(0, 0, 8, 8);
    readyArtwork.setImageAsync(readyPath.string(), false);
    const auto readyDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (readyArtwork.imageWidth() == 0 &&
           std::chrono::steady_clock::now() < readyDeadline) {
      readyArtwork.setImageAsync(readyPath.string(), false);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const bool loadedBeforeBlockedArtworkReleased =
        readyArtwork.imageWidth() == 1 && readyArtwork.imageHeight() == 1;

    close(writer);
    std::filesystem::remove_all(fixtureRoot);
    require(loadedBeforeBlockedArtworkReleased,
            "each list jacket or banner is drawn as soon as it loads");
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-newly-visible-first-" +
         std::to_string(getpid()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);

    std::array<std::filesystem::path, 2> activePaths;
    std::array<std::unique_ptr<ImageView>, 2> activeArtwork;
    std::array<int, 2> activeWriters = {-1, -1};
    ImageView::dropAllCache();
    for (std::size_t index = 0; index < activePaths.size(); ++index) {
      activePaths[index] =
          fixtureRoot / ("active-" + std::to_string(index) + ".ppm");
      require(mkfifo(activePaths[index].c_str(), 0600) == 0,
              "active background artwork fixture creates a named pipe");
      activeArtwork[index] = std::make_unique<ImageView>(0, 0, 8, 8);
      activeArtwork[index]->setImageAsync(activePaths[index].string(), false);
    }

    for (std::size_t index = 0; index < activePaths.size(); ++index) {
      const auto readerDeadline =
          std::chrono::steady_clock::now() + std::chrono::seconds(2);
      while (activeWriters[index] < 0 &&
             std::chrono::steady_clock::now() < readerDeadline) {
        activeWriters[index] =
            open(activePaths[index].c_str(), O_WRONLY | O_NONBLOCK);
        if (activeWriters[index] < 0) {
          std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
      }
      require(activeWriters[index] >= 0,
              "all background artwork workers start their active reads");
    }

    const std::filesystem::path stalePath = fixtureRoot / "stale.ppm";
    const std::filesystem::path newlyVisiblePath =
        fixtureRoot / "newly-visible.ppm";
    require(mkfifo(stalePath.c_str(), 0600) == 0,
            "stale queued artwork fixture creates a named pipe");
    writeSinglePixelPpm(newlyVisiblePath);

    ImageView staleArtwork(0, 0, 8, 8);
    ImageView newlyVisibleArtwork(0, 0, 8, 8);
    staleArtwork.setImageAsync(stalePath.string(), false);
    newlyVisibleArtwork.setImageAsync(newlyVisiblePath.string(), true);

    const char ppm[] = "P6\n1 1\n255\n\x33\x66\x99";
    require(write(activeWriters[0], ppm, sizeof(ppm) - 1) ==
                static_cast<ssize_t>(sizeof(ppm) - 1),
            "one active worker receives a complete image");
    close(activeWriters[0]);
    activeWriters[0] = -1;

    const auto newlyVisibleDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (newlyVisibleArtwork.imageWidth() == 0 &&
           std::chrono::steady_clock::now() < newlyVisibleDeadline) {
      newlyVisibleArtwork.setImageAsync(newlyVisiblePath.string(), false);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const bool newlyVisibleLoadedBeforeStaleQueueBlocked =
        newlyVisibleArtwork.imageWidth() == 1 &&
        newlyVisibleArtwork.imageHeight() == 1;

    ImageView::dropAllCache();
    int staleWriter = -1;
    const auto staleReaderDeadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    while (staleWriter < 0 &&
           std::chrono::steady_clock::now() < staleReaderDeadline) {
      staleWriter = open(stalePath.c_str(), O_WRONLY | O_NONBLOCK);
      if (staleWriter < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    if (staleWriter >= 0) {
      (void)write(staleWriter, ppm, sizeof(ppm) - 1);
      close(staleWriter);
    }
    for (int &writer : activeWriters) {
      if (writer >= 0) {
        (void)write(writer, ppm, sizeof(ppm) - 1);
        close(writer);
        writer = -1;
      }
    }
    const auto drainDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (ImageView::pendingAsyncDecodeCountForTesting(stalePath.string()) !=
               0 &&
           std::chrono::steady_clock::now() < drainDeadline) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    std::filesystem::remove_all(fixtureRoot);
    require(newlyVisibleLoadedBeforeStaleQueueBlocked,
            "newly visible list artwork bypasses stale queued work");
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-visible-folder-priority-" +
         std::to_string(getpid()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);

    std::array<std::filesystem::path, 5> visiblePaths;
    std::array<std::unique_ptr<ImageView>, 5> visibleArtwork;
    std::array<int, 5> writers = {-1, -1, -1, -1, -1};
    ImageView::dropAllCache();
    for (std::size_t index = 0; index < visiblePaths.size(); ++index) {
      visiblePaths[index] =
          fixtureRoot / ("visible-" + std::to_string(index) + ".ppm");
      require(mkfifo(visiblePaths[index].c_str(), 0600) == 0,
              "folder-priority fixture creates a named pipe");
      visibleArtwork[index] = std::make_unique<ImageView>(0, 0, 8, 8);
      visibleArtwork[index]->setImageAsync(visiblePaths[index].string(), true);
    }

    const auto readersDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(1);
    std::size_t openedCount = 0;
    while (openedCount < writers.size() &&
           std::chrono::steady_clock::now() < readersDeadline) {
      openedCount = 0;
      for (std::size_t index = 0; index < writers.size(); ++index) {
        if (writers[index] < 0) {
          writers[index] =
              open(visiblePaths[index].c_str(), O_WRONLY | O_NONBLOCK);
        }
        if (writers[index] >= 0) {
          ++openedCount;
        }
      }
      if (openedCount < writers.size()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }

    ImageView::dropAllCache();
    const char ppm[] = "P6\n1 1\n255\n\x33\x66\x99";
    for (int &writer : writers) {
      if (writer >= 0) {
        (void)write(writer, ppm, sizeof(ppm) - 1);
        close(writer);
        writer = -1;
      }
    }
    const auto drainDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    bool pending = true;
    while (pending && std::chrono::steady_clock::now() < drainDeadline) {
      pending = false;
      for (const auto &path : visiblePaths) {
        pending = pending ||
                  ImageView::pendingAsyncDecodeCountForTesting(path.string()) !=
                      0;
      }
      if (pending) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    std::filesystem::remove_all(fixtureRoot);
    require(openedCount == 2,
            "priority artwork obeys the hard two-worker decode limit");
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-priority-" + std::to_string(getpid()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);
    const std::filesystem::path blockedPath = fixtureRoot / "blocked.ppm";
    const std::filesystem::path priorityPath = fixtureRoot / "priority.ppm";
    require(mkfifo(blockedPath.c_str(), 0600) == 0,
            "blocked image fixture creates a named pipe");
    writeSinglePixelPpm(priorityPath);

    ImageView::dropAllCache();
    ImageView backgroundImage(0, 0, 8, 8);
    backgroundImage.setImageAsync(blockedPath.string(), false);

    int writer = -1;
    const auto readerDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (writer < 0 && std::chrono::steady_clock::now() < readerDeadline) {
      writer = open(blockedPath.c_str(), O_WRONLY | O_NONBLOCK);
      if (writer < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    require(writer >= 0, "background image decode starts reading the fixture");

    ImageView priorityImage(0, 0, 8, 8);
    priorityImage.setImageAsync(priorityPath.string(), true);
    const auto priorityDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (priorityImage.imageWidth() == 0 &&
           std::chrono::steady_clock::now() < priorityDeadline) {
      priorityImage.setImageAsync(priorityPath.string(), true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const bool priorityLoadedBeforeBackgroundReleased =
        priorityImage.imageWidth() == 1 && priorityImage.imageHeight() == 1;

    close(writer);
    std::filesystem::remove_all(fixtureRoot);
    require(priorityLoadedBeforeBackgroundReleased,
            "priority jacket decode bypasses a blocked background image");
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-priority-dedup-" + std::to_string(getpid()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);
    const std::filesystem::path blockedPath = fixtureRoot / "same.ppm";
    require(mkfifo(blockedPath.c_str(), 0600) == 0,
            "priority dedup fixture creates a named pipe");

    ImageView::dropAllCache();
    ImageView listArtwork(0, 0, 8, 8);
    listArtwork.setImageAsync(blockedPath.string(), false);
    int writer = -1;
    const auto readerDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (writer < 0 && std::chrono::steady_clock::now() < readerDeadline) {
      writer = open(blockedPath.c_str(), O_WRONLY | O_NONBLOCK);
      if (writer < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    require(writer >= 0, "normal list decode starts reading the fixture");

    ImageView selectedArtwork(0, 0, 8, 8);
    selectedArtwork.setImageAsync(blockedPath.string(), true);
    const std::size_t pending =
        ImageView::pendingAsyncDecodeCountForTesting(blockedPath.string());

    close(writer);
    std::filesystem::remove_all(fixtureRoot);
    require(pending == 1,
            "priority selection reuses an ordinary in-flight decode");
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-cancelled-fifo-" + std::to_string(getpid()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);
    const std::array<std::filesystem::path, 2> blockedPaths = {
        fixtureRoot / "never-0.ppm", fixtureRoot / "never-1.ppm"};
    for (const auto &blockedPath : blockedPaths) {
      require(mkfifo(blockedPath.c_str(), 0600) == 0,
              "cancelled FIFO fixture creates a named pipe");
    }
    const std::filesystem::path readyPath = fixtureRoot / "ready.ppm";
    writeSinglePixelPpm(readyPath);
    ImageView::dropAllCache();
    std::array<std::unique_ptr<ImageView>, 2> blockedImages;
    std::array<int, 2> writers = {-1, -1};
    for (std::size_t index = 0; index < blockedPaths.size(); ++index) {
      blockedImages[index] = std::make_unique<ImageView>(0, 0, 8, 8);
      blockedImages[index]->setImageAsync(blockedPaths[index].string(), true);
    }
    const auto readerDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((writers[0] < 0 || writers[1] < 0) &&
           std::chrono::steady_clock::now() < readerDeadline) {
      for (std::size_t index = 0; index < blockedPaths.size(); ++index) {
        if (writers[index] < 0) {
          writers[index] = open(blockedPaths[index].c_str(), O_WRONLY | O_NONBLOCK);
        }
      }
      if (writers[0] < 0 || writers[1] < 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    require(writers[0] >= 0 && writers[1] >= 0,
            "cancelled FIFO decodes occupy both workers");
    for (auto &image : blockedImages) image->freeImage();
    ImageView ready(0, 0, 8, 8);
    ready.setImageAsync(readyPath.string(), true);
    const auto cancelledDeadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (ready.imageWidth() == 0 &&
           std::chrono::steady_clock::now() < cancelledDeadline) {
      ready.setImageAsync(readyPath.string(), true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const bool workersReturnedBeforeWriterClose = ready.imageWidth() == 1;
    for (int writer : writers) close(writer);
    std::filesystem::remove_all(fixtureRoot);
    require(workersReturnedBeforeWriterClose,
            "cancelling never-producing FIFOs returns both workers promptly");
  }

  {
    const std::filesystem::path fixtureRoot =
        std::filesystem::temp_directory_path() /
        ("asobmashow-image-empty-fifo-" + std::to_string(getpid()));
    std::filesystem::remove_all(fixtureRoot);
    std::filesystem::create_directories(fixtureRoot);
    const std::array<std::filesystem::path, 2> emptyPaths = {
        fixtureRoot / "empty-0.ppm", fixtureRoot / "empty-1.ppm"};
    for (const auto &emptyPath : emptyPaths) {
      require(mkfifo(emptyPath.c_str(), 0600) == 0,
              "empty FIFO fixture creates a named pipe");
    }
    const std::filesystem::path readyPath = fixtureRoot / "ready.ppm";
    writeSinglePixelPpm(readyPath);

    ImageView::dropAllCache();
    std::array<std::unique_ptr<ImageView>, 2> emptyImages;
    std::array<int, 2> writers = {-1, -1};
    for (std::size_t index = 0; index < emptyPaths.size(); ++index) {
      emptyImages[index] = std::make_unique<ImageView>(0, 0, 8, 8);
      emptyImages[index]->setImageAsync(emptyPaths[index].string(), true);
    }
    const auto writerDeadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while ((writers[0] < 0 || writers[1] < 0) &&
           std::chrono::steady_clock::now() < writerDeadline) {
      for (std::size_t index = 0; index < emptyPaths.size(); ++index) {
        if (writers[index] < 0) {
          writers[index] =
              open(emptyPaths[index].c_str(), O_WRONLY | O_NONBLOCK);
        }
      }
      if (writers[0] < 0 || writers[1] < 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    require(writers[0] >= 0 && writers[1] >= 0,
            "empty FIFO writers attach to both decode workers");
    for (int &writer : writers) {
      if (writer >= 0) {
        close(writer);
        writer = -1;
      }
    }

    ImageView ready(0, 0, 8, 8);
    ready.setImageAsync(readyPath.string(), true);
    const auto readyDeadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    while (ready.imageWidth() == 0 &&
           std::chrono::steady_clock::now() < readyDeadline) {
      ready.setImageAsync(readyPath.string(), true);
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    const bool workersReturnedAfterEmptyWriterDisconnect =
        ready.imageWidth() == 1 && ready.imageHeight() == 1;
    std::filesystem::remove_all(fixtureRoot);
    require(workersReturnedAfterEmptyWriterDisconnect,
            "an immediately disconnected empty FIFO writer releases both image workers");
  }
#endif

  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
  return 0;
}
