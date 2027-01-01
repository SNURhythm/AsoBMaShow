#include "ArchiveFile.h"
#include "ArchiveRAII.h"
#include "StorageTestSupport.h"
#include "audio/Jukebox.h"
#include "audio/MusicPlaylist.h"
#include "rendering/ShaderManager.h"
#include "rendering/UniformCache.h"
#include <archive_entry.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <iostream>

namespace fs = std::filesystem;
using storage_test::TempDirectory;
using storage_test::require;

class SilentStream final : public audio::IBackend {
  audio::RuntimeState state;
  bool running = false;
public:
  explicit SilentStream(const audio::StreamRequest &req) {
    state.request = req;
    state.effectiveSampleRate = req.sampleRate ? req.sampleRate : 44100;
    state.effectiveBufferFrames = req.bufferFrames;
  }
  bool start(std::string &) override { running = true; return true; }
  bool stop(std::string &) override { running = false; return true; }
  bool isStarted() const override { return running; }
  audio::RuntimeState runtimeState() const override { return state; }
};
class SilentFactory final : public audio::IBackendFactory {
public:
  audio::Capabilities capabilities() const override { return {}; }
  std::unique_ptr<audio::IBackend> open(const audio::StreamRequest &request,
      audio::RenderCallback, void *, std::string &) override {
    return std::make_unique<SilentStream>(request);
  }
};

std::string bitmap(unsigned side) {
  // Plain blue 24-bit BMP. Side length is a multiple of four.
  std::string bytes(54 + side * side * 3, '\0');
  auto number = [&](unsigned offset, unsigned value) {
    for (unsigned i = 0; i < 4; ++i) bytes[offset+i] = char(value >> (8*i));
  };
  bytes[0] = 'B'; bytes[1] = 'M';
  number(2, bytes.size()); number(10, 54); number(14, 40);
  number(18, side); number(22, side); bytes[26] = 1; bytes[28] = 24;
  for (size_t i = 54; i < bytes.size(); i+=3) bytes[i] = char(255);
  return bytes;
}

void makeArchive(const fs::path &path, size_t otherFiles) {
  auto writer = makeArchiveWriteHandle();
  require(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK, "format");
  require(archive_write_open_filename(writer.get(), path.string().c_str()) == ARCHIVE_OK, "open");
  auto add = [&](const std::string &name, const std::string &contents) {
    auto *entry = archive_entry_new();
    archive_entry_set_pathname(entry, name.c_str());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, contents.size());
    require(archive_write_header(writer.get(), entry) == ARCHIVE_OK &&
            archive_write_data(writer.get(), contents.data(), contents.size()) == static_cast<la_ssize_t>(contents.size()), "entry");
    archive_entry_free(entry);
  };
  add("song/base.bmp", bitmap(4));
  add("song/cover.bmp", bitmap(1024));
  for (int i = 0; i < otherFiles; ++i)
    add("library-" + std::to_string(i/100) + "/file-" + std::to_string(i) + ".txt", "song");
  require(archive_write_close(writer.get()) == ARCHIVE_OK, "close");
}

double medianMs(auto op) {
  std::array<double, 7> times;
  for (auto &time : times) {
    const auto t = std::chrono::steady_clock::now();
    op();
    time = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
  }
  std::sort(times.begin(), times.end());
  return times[times.size()/2];
}

void artwork(const fs::path &zip, std::string name) {
  music_playlist::MusicTrack track;
  track.artworkPath = zip / "song" / name;
  const auto output = music_playlist::MakeNativeMetadata(track).artworkPath;
  require(fs::exists(output), "cached artwork");
  const auto stamp = fs::last_write_time(output);
  const auto time = medianMs([&] { require(music_playlist::MakeNativeMetadata(track).artworkPath == output, "same path"); });
  std::cout << "artwork=" << name << " bytes=" << fs::file_size(output) << " cached_ms=" << time
            << " unchanged=" << (stamp == fs::last_write_time(output)) << '\n';
}

void visual(const fs::path &zip, size_t otherFiles) {
  makeArchive(zip, otherFiles);
  Stopwatch watch;
  Jukebox box(&watch, std::make_unique<SilentFactory>());
  bms_parser::Chart chart;
  chart.Meta.Folder = zip / "song";
  chart.ReferencedBmpTable.emplace(1, "base.bmp");
  std::atomic_bool cancel = false;
  std::vector<std::optional<fs::path>> paths;
  auto resolve = [&] {
    require(archive_file::resolveArchiveEntriesWithExtensions(zip, {"song/base.bmp"}, {}, paths) && paths.at(0), "indexed lookup");
  };
  resolve();
  auto load = [&] { box.loadVisuals(chart, cancel); };
  load();
  std::cout << "extra_names=" << otherFiles << " resolve_ms=" << medianMs(resolve) << " load_visuals_ms=" << medianMs(load) << '\n';
  if (otherFiles == 0) {
    artwork(zip, "base.bmp");
    artwork(zip, "cover.bmp");
  }
}

int main() {
  TempDirectory temp;
  require(setenv("TMPDIR", temp.root.c_str(), 1) == 0 && fs::equivalent(fs::temp_directory_path(), temp.root), "isolated temporary cache");
  archive_file::setArchiveIndexCacheDirectory(temp.root / "indexes");
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = init.resolution.height = 64;
  require(bgfx::init(init), "no-op renderer");
  for (int n : {0, 1000, 4000, 16000}) visual(temp.root / (std::to_string(n) + ".zip"), n);
  rendering::ShaderManager::getInstance().release();
  rendering::UniformCache::getInstance().destroyAll();
  bgfx::shutdown();
}
