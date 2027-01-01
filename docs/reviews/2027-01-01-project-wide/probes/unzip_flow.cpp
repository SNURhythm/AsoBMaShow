// Run with "python3 probes/run.py unzip_flow" from the review directory.
#include "ArchiveRAII.h"
#include "StorageTestSupport.h"
#include "library/ArchiveUnzipRecovery.h"
#include "rendering/UniformCache.h"
#include "rendering/common.h"
#include "scene/ArchiveUnzipModal.h"
#include "sqlite3.h"
#include "view/TextView.h"

#include <archive_entry.h>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <thread>

namespace {
using namespace std::chrono_literals;
using storage_test::require;
namespace fs = std::filesystem;
std::atomic_int queries, rows, upserts;

int trace(unsigned type, void *, void *statement, void *) {
  const auto *sql = sqlite3_sql(static_cast<sqlite3_stmt *>(statement));
  if (sql && type == SQLITE_TRACE_STMT &&
      std::string_view(sql).starts_with("INSERT INTO chart_meta (")) ++upserts;
  if (sql && std::string_view(sql).starts_with(
        "SELECT archive_path, output_folder, archive_key, delete_original FROM archive_unzip_recovery")) {
    if (type == SQLITE_TRACE_STMT) ++queries;
    if (type == SQLITE_TRACE_ROW) ++rows;
  }
  return 0;
}
int installTrace(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_STMT | SQLITE_TRACE_ROW, trace, nullptr);
}

struct Fixture {
  storage_test::TempDirectory dir;
  ChartRepository repository{dir.root / "library.db"};
  Fixture() {
    archive_file::setArchiveIndexCacheDirectory(dir.root / "cache");
    auto session = repository.OpenSession();
    require(session && session->EnsureSchema(), "database");
  }

  ChartMetaRecord makeSong(std::string name = "song", int charts = 1) const {
    auto path = dir.root / (name + ".zip");
    auto writer = makeArchiveWriteHandle();
    require(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK, "zip");
    require(archive_write_open_filename(writer.get(), path.c_str()) == ARCHIVE_OK, "open");
    for (int n = 0; n < charts; ++n) {
      auto entry = std::unique_ptr<archive_entry, decltype(&archive_entry_free)>(
          archive_entry_new(), archive_entry_free);
      auto file = "pack/" + std::to_string(n) + ".bms";
      auto data = "#TITLE " + name + "-" + std::to_string(n) + "\n#BPM 120\n#00111:01\n";
      archive_entry_set_pathname(entry.get(), file.c_str());
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_perm(entry.get(), 0644);
      archive_entry_set_size(entry.get(), data.size());
      require(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK, "entry");
      require(archive_write_data(writer.get(), data.data(), data.size()) ==
              static_cast<la_ssize_t>(data.size()), "write");
      require(archive_write_finish_entry(writer.get()) == ARCHIVE_OK, "finish");
    }
    require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
    ChartMetaRecord record;
    record.solidArchive = true;
    record.meta.BmsPath = path;
    return record;
  }
};

void batch(int count) {
  Fixture fixture;
  auto session = fixture.repository.OpenSession();
  auto batch = session->BeginScanBatch();
  for (int n = 0; n < count; ++n) {
    auto record = fixture.makeSong("song" + std::to_string(n));
    require(batch && batch->UpsertSolidArchive({.path = record.meta.BmsPath}), "register");
  }
  require(batch->Commit(), "commit");
  batch.reset();
  queries = rows = 0;
  auto result = ArchiveUnzipOperation::RunAll(fixture.repository, false, {});
  require(result.success && result.scanCommitted && result.succeededCount == count, "extract");
  std::cout << "batch n=" << count << " queries=" << queries << " journal rows=" << rows << '\n';
}

void progressAndWindow() {
  Fixture fixture;
  auto record = fixture.makeSong();
  for (int n = 0; n < 2; ++n) {
    double previous = 0;
    std::string stage;
    auto result = ArchiveUnzipOperation::Run(record, fixture.repository, {},
        [&](const archive_file::UnzipProgress &value) {
          if (value.fraction < previous)
            std::cout << stage << " " << previous << " -> " << value.message << " " << value.fraction << '\n';
          previous = value.fraction;
          stage = value.message;
        });
    require(result.success, "single");
  }
  i18n::setLanguage(i18n::Language::English);
  rendering::render_width = rendering::window_width = 1920;
  rendering::render_height = rendering::window_height = 1080;
  struct Counter : View {
    using View::View;
    int layouts = 0;
    void onLayout() override { ++layouts; }
  };
  Counter parent(0, 0, rendering::window_width, rendering::window_height);
  int changed = 0;
  auto modal = ArchiveUnzipModal::Create(&parent, fixture.repository, {
      .libraryChanged = [&] { ++changed; },
      .finished = [](const auto &r) {
        std::cout << "reused=" << r.reusedCompletedFolder << " db changed=" << r.libraryChanged << '\n';
      }});
  upserts = 0;
  const auto before = fixture.repository.GetLibraryRevision();
  require(modal->start(record), "modal");
  auto deadline = std::chrono::steady_clock::now() + 20s;
  while (modal->inProgress() && std::chrono::steady_clock::now() < deadline) {
    modal->update();
    bgfx::frame();
    std::this_thread::sleep_for(1ms);
  }
  require(!modal->inProgress(), "modal timeout");
  std::cout << "upserts=" << upserts << " revision delta="
            << fixture.repository.GetLibraryRevision() - before << " ";
  std::cout << "reloads=" << changed << " modal";
  for (auto *view : modal->root()->getChildren().front()->getChildren())
    if (auto *text = dynamic_cast<TextView *>(view)) std::cout << " | " << text->getText();
  std::cout << '\n';
  auto *track = modal->root()->getChildren().front()->getChildren()[2];
  auto *fill = track->getChildren().front();
  std::cout << "100% before resize: track=" << track->getWidth() << " fill=" << fill->getWidth();
  rendering::window_width = 480;
  parent.setSize(480, rendering::window_height);
  modal->resize(480, rendering::window_height);
  std::cout << " after: track=" << track->getWidth() << " fill=" << fill->getWidth() << std::endl;
  modal->hide();
  parent.layouts = 0;
  for (int n = 0; n < 100; ++n) {
    modal->resize(480, rendering::window_height);
    modal->update();
  }
  std::cout << "100 hidden resizes, root layouts=" << parent.layouts << std::endl;
  fs::rename(fixture.dir.root / "song/pack/0.bms", fixture.dir.root / "moved.bms");
  const auto moved = ArchiveUnzipOperation::Run(record, fixture.repository, {});
  std::cout << "moved chart: success=" << moved.success << " reused=" << moved.reusedCompletedFolder
            << " suggested=" << moved.chartPath.filename() << " exists=" << fs::exists(moved.chartPath)
            << " indexed=" << fixture.repository.OpenSession()->CountAllChartMeta() << std::endl;
}

void retry() {
  Fixture fixture;
  auto record = fixture.makeSong("retry", 16);
  std::stop_source stop;
  auto first = ArchiveUnzipOperation::Run(record, fixture.repository, stop.get_token(),
      [&](const auto &progress) {
        if (progress.current && progress.current < progress.total && progress.message == "Unzipping archive")
          stop.request_stop();
      });
  require(first.cancelled && !first.success, "cancel");
  auto session = fixture.repository.OpenSession();
  auto pending = session->LoadUnzipRecovery();
  require(pending && pending->size() == 1, "pending");
  auto retry = ArchiveUnzipOperation::Run(record, fixture.repository, {});
  require(retry.success, "retry");
  std::cout << "cancelled folder=" << pending->front().outputFolder.filename()
            << " retried folder=" << retry.outputFolder.filename()
            << " charts=" << session->CountAllChartMeta() << '\n';
  const auto partial = pending->front().outputFolder;
  const auto before = std::distance(fs::recursive_directory_iterator(partial),
                                    fs::recursive_directory_iterator());
  int checks = 0;
  const auto recovery = archive_unzip_recovery::recover(*session, {}, {}, [&] {
    ++checks;
    const auto now = fs::exists(partial)
        ? std::distance(fs::recursive_directory_iterator(partial),
                        fs::recursive_directory_iterator()) : 0;
    std::cout << "checkpoint " << checks << " entries (incl. marker)=" << now << '\n';
    return true;
  });
  require(recovery.completed && before > 0, "recover");
  auto final = ArchiveUnzipOperation::Run(record, fixture.repository, {});
  require(final.success, "after recovery");
  std::cout << "after recovery folder=" << final.outputFolder.filename()
            << " reused=" << final.reusedCompletedFolder
            << " charts=" << session->CountAllChartMeta() << '\n';
}
}

int main() {
  require(sqlite3_auto_extension(reinterpret_cast<void(*)()>(installTrace)) == SQLITE_OK, "trace");
  for (int n : {4, 8, 16}) batch(n);
  retry();
  auto fonts = fs::path(std::getenv("GFX_ROOT")) / "assets/fonts";
  fs::create_directory("assets");
  fs::create_directory_symlink(fonts, "assets/fonts");
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = init.resolution.height = 64;
  require(bgfx::init(init), "renderer");
  progressAndWindow();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
}
