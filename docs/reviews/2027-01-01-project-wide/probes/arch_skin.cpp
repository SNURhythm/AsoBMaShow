#include "ArchiveFile.h"
#include "ArchiveRAII.h"
#include "StorageTestSupport.h"
#include "skin/beatoraja/SkinResourceCatalog.h"
#include "skin/package/SkinAliasDetector.h"
#include "skin/package/SkinPathPolicy.h"
#include "view/ImageView.h"
#include <archive_entry.h>
#include <iostream>

namespace fs = std::filesystem;
using namespace skin;
using storage_test::TempDirectory;
using storage_test::require;

void makeZip(const fs::path &zip) {
  auto writer = makeArchiveWriteHandle();
  require(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK &&
      archive_write_open_filename(writer.get(), zip.string().c_str()) == ARCHIVE_OK, "ZIP");
  std::string bmp(58, '\0');
  bmp[0] = 'B'; bmp[1] = 'M'; bmp[2] = 58; bmp[10] = 54; bmp[14] = 40;
  bmp[18] = 1; bmp[22] = 1; bmp[26] = 1; bmp[28] = 24; bmp[54] = char(255);
  auto *entry = archive_entry_new();
  archive_entry_set_pathname(entry, "song/stage.bmp");
  archive_entry_set_filetype(entry, AE_IFREG);
  archive_entry_set_perm(entry, 0644);
  archive_entry_set_size(entry, bmp.size());
  require(archive_write_header(writer.get(), entry) == ARCHIVE_OK &&
          archive_write_data(writer.get(), bmp.data(), bmp.size()) == static_cast<la_ssize_t>(bmp.size()), "member");
  archive_entry_free(entry);
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
}

int main() {
  TempDirectory temp;
  const auto zip = temp.root / "library.zip", path = zip / "song/stage.bmp";
  makeZip(zip);
  temp.write("visible/Images/entry/play.lr2skin", "#INFORMATION,0,Play,test\n");
  auto package = *normalizePackageId("Images").package;
  auto entry = *normalizeEntryPath(package, "entry/play.lr2skin").entry;
  SkinStorageRoots roots{.visiblePackages = temp.root / "visible", .privateRevisions = temp.root / "revisions",
      .privateCatalog = temp.root / "catalog", .profileOverlays = temp.root / "overlays", .liveSources = true};
  auto aliases = createPlatformSkinAliasDetector();
  auto snapshot = SkinTreeSnapshotter(roots, *aliases).snapshot(roots.visiblePackages / "Images", package, {}, {});
  std::string error;
  auto lease = std::move(snapshot.prepared.value()).publish(error);
  require(lease.has_value(), "publish test skin");
  auto files = LuaSkinFileSystem::create({.revision = lease->readView(), .entry = entry, .storageRoots = roots});
  require(files.fileSystem != nullptr, "open test skin");
  ValidatedBeatorajaSkinModel model;
  for (int ref : {100, 101, 102}) model.model.objects.push_back(
      {.id = static_cast<SkinObjectId>(ref), .authoredName = std::to_string(ref),
       .payload = SkinGraphObject{.builtinImageReference = ref}, .critical = false});
  BeatorajaSkinConfiguration config;
  SkinResourcePreparationService service;
  image_decode::DecodedImageCache cache(1024);
  auto key = [](const fs::path &p) { return ImageView::chartImageCacheKey(p); };
  for (int pass = 1; pass <= 2; ++pass) {
    const auto before = cache.get(key(path));
    int perFile = 0, successful = 0, batch = 0;
    size_t limit = 0;
    auto read = [&](const fs::path &where, std::vector<unsigned char> &data, size_t cap, std::string *err, std::stop_token stop) {
      ++perFile;
      if (!archive_file::readFileBounded(where, data, cap, err, stop)) return false;
      ++successful;
      return true;
    };
    // Trace the finite-size branch of the gameplay batch adapter. Missing
    // entries stay absent in the batch so the catalog can decide about retries.
    auto result = service.decodeAndPlan({.revision = lease->clone(), .entry = entry,
        .fileSystem = *files.fileSystem, .model = model, .configuration = config,
        .builtinImagePaths = {{100, path}, {101, path}, {102, zip / "song/banner.bmp"}},
        .builtinImageReader = read,
        .builtinImageBatchReader = [&](const auto &paths, auto &out, size_t cap, std::stop_token stop) {
          limit = cap;
          for (const auto &[ref, where] : paths) {
            ++batch;
            std::vector<unsigned char> bytes;
            std::string err;
            if (read(where, bytes, cap, &err, stop)) out.push_back({.reference = ref, .bytes = std::move(bytes)});
          }
          return true;
        },
        .builtinImageCache = &cache, .builtinImageCacheKey = key});
    require(result.plan.has_value(), "planned skin");
    const auto &images = result.plan->images;
    std::cout << "pass=" << pass << " cache=" << bool(before) << " limit=" << limit << " batch=" << batch
              << " read=" << perFile << " success=" << successful << " misses=" << perFile - successful
              << " images=" << images.size() << " shared_pixels=" << (before && !images.empty() && images[0].pixels.rgba == before->rgba) << '\n';
  }
}
