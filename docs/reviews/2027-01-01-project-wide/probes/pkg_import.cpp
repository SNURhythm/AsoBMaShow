#include "skin/package/SkinArchiveImporter.h"
#include "skin/package/SkinPathPolicy.h"
#include "scene/GameplaySkinSettingsPresentation.h"
#include <archive.h>
#include <archive_entry.h>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace skin;

struct Stats final : SkinImportIoObserver {
  mutable int copied = 0, hashed = 0, finished = 0, started = 0;
  mutable int callbacks = 0, startCopy = -1, lastHash = -1;
  void reached(SkinImportIoOperation op, const fs::path &) const override {
    if (op == SkinImportIoOperation::OwnedArchiveCopyChunk) ++copied;
    if (op == SkinImportIoOperation::OwnedArchiveHashChunk) { ++hashed; lastHash = callbacks; }
    if (op == SkinImportIoOperation::BeforeVisibleFile) {
      if (started++ == 0) startCopy = callbacks;
    }
    if (op == SkinImportIoOperation::AfterVisibleFileWritten) ++finished;
  }
};

int main() {
  auto root = fs::current_path() / "pkg-import-fixture";
  if (!fs::create_directory(root)) return 1;
  auto roots = deriveSkinStorageRoots(root / "Documents/Skins", root / "private");
  roots.liveSources = true;
  fs::create_directories(roots.visiblePackages);
  fs::create_directory(root / "Pack");
  auto zip = root / "Pack.zip";
  auto *writer = archive_write_new();
  if (!writer || archive_write_set_format_zip(writer) != ARCHIVE_OK ||
      archive_write_zip_set_compression_store(writer) != ARCHIVE_OK ||
      archive_write_open_filename(writer, zip.string().c_str()) != ARCHIVE_OK) return 2;
  for (const auto &[name,data] : std::vector<std::pair<std::string,std::string>>{
           {"play.luaskin", "return {type=0,name='Test',w=1280,h=720}"},
           {"README.txt", "Test skin"},
           {"notes.txt", std::string(1024*1024,'x')}}) {
    std::ofstream(root / "Pack" / name, std::ios::binary) << data;
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry,name.c_str());
    archive_entry_set_filetype(entry,AE_IFREG);
    archive_entry_set_perm(entry,0644);
    archive_entry_set_size(entry,data.size());
    if (archive_write_header(writer,entry) != ARCHIVE_OK ||
        archive_write_data(writer,data.data(),data.size()) != data.size() ||
        archive_write_finish_entry(writer) != ARCHIVE_OK) return 3;
    archive_entry_free(entry);
  }
  if (archive_write_close(writer) != ARCHIVE_OK || archive_write_free(writer) != ARCHIVE_OK) return 4;
  std::cout << "zip bytes=" << fs::file_size(zip) << '\n';
  auto aliases = createPlatformSkinAliasDetector();
  const auto package = *normalizePackageId("Pack").package;
  for (bool fromZip : {true,false}) {
    auto stats = std::make_shared<Stats>();
    SkinArchiveImporter importer(roots,*aliases,stats);
    std::vector<SkinProgress> progress;
    auto notify = [&](const SkinProgress &p) { ++stats->callbacks; progress.push_back(p); };
    auto result = fromZip ? importer.prepareArchive(zip,package,{},notify)
                          : importer.prepareFolder(root / "Pack",package,{},notify);
    if (!result.prepared) {
      for (const auto &d : result.diagnostics) std::cerr << d.code << '\n';
      return 5;
    }
    std::cout << (fromZip ? "archive" : "folder") << " entries=" << result.prepared->entries().size()
              << " files=" << result.prepared->candidateRevision().fileCount
              << " copy chunks=" << stats->copied << " hash chunks=" << stats->hashed
              << " callbacks=" << stats->callbacks << " before first staged file=" << stats->startCopy
              << " before last hash=" << stats->lastHash << '\n';
    bool first=true;
    for (const auto &p : progress) {
      if (first || p.completedBytes == p.totalBytes)
        std::cout << "event=" << gameplaySkinPackageProgressDisplayText(p) << '\n';
      first=false;
    }
    const auto staged=result.prepared->visibleStagingRoot();
    result.prepared.reset();
    std::cout << "discarded=" << !fs::exists(staged) << '\n';
  }
  std::stop_source stop;
  auto stats = std::make_shared<Stats>();
  SkinArchiveImporter importer(roots,*aliases,stats);
  auto cancelled=importer.prepareArchive(zip,package,stop.get_token(),[&](const SkinProgress &p) {
    if (p.phase==SkinProgressPhase::Copying) stop.request_stop();
  });
  std::cout << "copy cancellation=" << cancelled.cancelled << " prepared=" << bool(cancelled.prepared) << '\n';
}
