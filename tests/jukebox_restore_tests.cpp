#include "ArchiveFile.h"
#include "BmsonAudioFixture.h"
#include "BmsonPhaseFixture.h"
#include "BmsonReleaseFixture.h"
#include "scene/play/ReplayKeysoundSchedule.h"
#include "audio/AudioDeviceManager.h"
#include "audio/Jukebox.h"
#include "audio/DecodedAssetCache.h"
#include "rendering/UniformCache.h"
#include "support/AllocationFailure.h"

#include <archive.h>
#include <archive_entry.h>
#include <bgfx/bgfx.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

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

void require(bool condition, std::string_view message) {
  if (!condition) {
    throw std::runtime_error(std::string(message));
  }
}

struct BackendControl {
  std::deque<bool> startResults;
  std::optional<test_support::FailNextAllocation> *failAfterStart = nullptr;
  bool running = false;
  unsigned int startCalls = 0;
  audio::RenderCallback renderCallback = nullptr;
  void *renderUserData = nullptr;
  audio::RenderTimingCallback timingCallback = nullptr;
  void *timingUserData = nullptr;
};

class TestStream final : public audio::IBackend {
public:
  TestStream(std::shared_ptr<BackendControl> control,
             audio::StreamRequest request)
      : control_(std::move(control)) {
    state_.request = std::move(request);
    state_.effectiveSampleRate =
        state_.request.sampleRate == 0 ? 44100 : state_.request.sampleRate;
    state_.effectiveBufferFrames = state_.request.bufferFrames;
  }

  bool start(std::string &errorMessage) override {
    ++control_->startCalls;
    const bool result =
        control_->startResults.empty() ? true : control_->startResults.front();
    if (!control_->startResults.empty()) {
      control_->startResults.pop_front();
    }
    if (!result) {
      errorMessage = "injected candidate start failure";
      return false;
    }
    running_ = true;
    control_->running = true;
    if (control_->failAfterStart) {
      control_->failAfterStart->emplace();
    }
    return true;
  }

  void setRenderTimingCallback(audio::RenderTimingCallback callback,
                               void *userData) override {
    control_->timingCallback = callback;
    control_->timingUserData = userData;
  }

  bool stop(std::string &) override {
    running_ = false;
    control_->running = false;
    return true;
  }

  [[nodiscard]] bool isStarted() const override { return running_; }

  [[nodiscard]] audio::RuntimeState runtimeState() const override {
    return state_;
  }

private:
  std::shared_ptr<BackendControl> control_;
  audio::RuntimeState state_;
  bool running_ = false;
};

class TestFactory final : public audio::IBackendFactory {
public:
  explicit TestFactory(std::shared_ptr<BackendControl> control)
      : control_(std::move(control)) {}

  [[nodiscard]] audio::Capabilities capabilities() const override {
    return {
        .canSelectOutputDevice = true,
        .canSelectSampleRate = true,
        .canSelectBufferFrames = true,
        .outputDevices =
            {
                {.id = "default",
                 .name = "Default",
                 .isDefault = true,
                 .sampleRates = {44100},
                 .bufferFrames = {0, 128}},
                {.id = "usb",
                 .name = "USB",
                 .sampleRates = {48000},
                 .bufferFrames = {64}},
            },
    };
  }

  std::unique_ptr<audio::IBackend> open(const audio::StreamRequest &request,
                                        audio::RenderCallback renderCallback,
                                        void *renderUserData,
                                        std::string &) override {
    control_->renderCallback = renderCallback;
    control_->renderUserData = renderUserData;
    return std::make_unique<TestStream>(control_, request);
  }

private:
  std::shared_ptr<BackendControl> control_;
};

class TemporaryVideoFixture {
public:
  TemporaryVideoFixture() {
    directory =
        std::filesystem::temp_directory_path() /
        ("asobmashow-jukebox-restore-" +
         std::to_string(
             std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    std::ofstream stream(directory / "clip.mp4", std::ios::binary);
    stream << "YUV4MPEG2 W2 H2 F1:1 Ip A1:1 C420jpeg\nFRAME\n";
    constexpr char frame[] = {
        16, 16, 16, 16, static_cast<char>(128), static_cast<char>(128)};
    stream.write(frame, sizeof(frame));
    require(stream.good(), "temporary video fixture is written completely");
  }

  ~TemporaryVideoFixture() {
    std::error_code error;
    std::filesystem::remove_all(directory, error);
  }

  std::filesystem::path directory;
};

std::string singlePixelPpm(unsigned char red, unsigned char green,
                           unsigned char blue) {
  std::string bytes = "P6\n1 1\n255\n";
  bytes.push_back(static_cast<char>(red));
  bytes.push_back(static_cast<char>(green));
  bytes.push_back(static_cast<char>(blue));
  return bytes;
}

std::string singleFrameY4m() {
  std::string bytes = "YUV4MPEG2 W2 H2 F1:1 Ip A1:1 C420jpeg\nFRAME\n";
  constexpr char frame[] = {
      16, 16, 16, 16, static_cast<char>(128), static_cast<char>(128)};
  bytes.append(frame, sizeof(frame));
  return bytes;
}

std::string shortWave(unsigned frames = 64, std::int16_t sample = 1000) {
  std::string bytes;
  auto append = [&](unsigned value, unsigned count) {
    for (unsigned offset = 0; offset < count; ++offset) {
      bytes.push_back(static_cast<char>(value >> (offset * 8)));
    }
  };
  bytes = "RIFF";
  append(36 + frames * 2, 4);
  bytes += "WAVEfmt ";
  append(16, 4);
  append(1, 2);
  append(1, 2);
  append(44100, 4);
  append(88200, 4);
  append(2, 2);
  append(16, 2);
  bytes += "data";
  append(frames * 2, 4);
  for (unsigned frame = 0; frame < frames; ++frame) {
    append(static_cast<std::uint16_t>(sample), 2);
  }
  return bytes;
}

void writeChartArchive(
    const std::filesystem::path &path,
    const std::vector<std::pair<std::string, std::string>> &files,
    bool store = false) {
  archive *writer = archive_write_new();
  require(writer != nullptr, "archive visual fixture creates a writer");
  if (path.extension() == ".7z") {
    require(archive_write_set_format_7zip(writer) == ARCHIVE_OK,
            "archive visual fixture selects 7-Zip");
    if (store) {
      require(archive_write_set_options(writer, "7zip:compression=store") ==
                  ARCHIVE_OK,
              "archive visual fixture selects 7-Zip storage");
    }
  } else {
    require(archive_write_set_format_zip(writer) == ARCHIVE_OK,
            "archive visual fixture selects ZIP");
    require(archive_write_set_options(writer, "zip:compression=store") ==
                ARCHIVE_OK,
            "archive visual fixture selects deterministic storage");
  }
  require(archive_write_open_filename(writer, path.string().c_str()) ==
              ARCHIVE_OK,
          "archive visual fixture opens its destination");
  for (const auto &[name, contents] : files) {
    archive_entry *entry = archive_entry_new();
    require(entry != nullptr, "archive visual fixture creates an entry");
    archive_entry_set_pathname(entry, name.c_str());
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_perm(entry, 0644);
    archive_entry_set_size(entry, static_cast<la_int64_t>(contents.size()));
    require(archive_write_header(writer, entry) == ARCHIVE_OK,
            "archive visual fixture writes an entry header");
    require(archive_write_data(writer, contents.data(), contents.size()) ==
                static_cast<la_ssize_t>(contents.size()),
            "archive visual fixture writes complete entry bytes");
    require(archive_write_finish_entry(writer) == ARCHIVE_OK,
            "archive visual fixture finishes an entry");
    archive_entry_free(entry);
  }
  require(archive_write_close(writer) == ARCHIVE_OK,
          "archive visual fixture closes cleanly");
  require(archive_write_free(writer) == ARCHIVE_OK,
          "archive visual fixture releases its writer");
}

class TemporaryArchivedVisualFixture {
public:
  TemporaryArchivedVisualFixture() {
    directory =
        std::filesystem::temp_directory_path() /
        ("asobmashow-jukebox-archive-visual-" +
         std::to_string(
             std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    archivePath = directory / "visuals.zip";
    writeChartArchive(archivePath,
             {{"song/chart.bms", "#TITLE archive visual fixture\n"},
              {"song/first.bmp", singlePixelPpm(0x22, 0x44, 0x66)},
              {"song/second.mp4", singleFrameY4m()}});
  }

  ~TemporaryArchivedVisualFixture() {
    std::error_code error;
    std::filesystem::remove_all(directory, error);
  }

  std::filesystem::path directory;
  std::filesystem::path archivePath;
};

void populateVisualChart(bms_parser::Chart &chart, bool layer,
                         const std::filesystem::path &folder,
                         std::string resource, long long timingMicros = 0) {
  chart.Meta.Folder = folder;
  chart.ReferencedBmpTable.emplace(1, std::move(resource));

  auto *measure = new bms_parser::Measure();
  auto *timeline = new bms_parser::TimeLine(1, false);
  timeline->Timing = timingMicros;
  if (layer) {
    timeline->BgaLayer = 1;
  } else {
    timeline->BgaBase = 1;
  }
  measure->TimeLines.push_back(timeline);
  chart.Measures.push_back(measure);
}

void runManagerVisualRestoreCase(bool layer, bool paused, bool candidateStarts,
                                 const std::filesystem::path &folder,
                                 std::string resource, long long snapshotMicros,
                                 bool expectVideo) {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  bms_parser::Chart chart;
  populateVisualChart(chart, layer, folder, std::move(resource));
  std::atomic_bool cancelled = false;
  jukebox.loadVisuals(chart, cancelled);
  require(!expectVideo || jukebox.activeMaterializedVideoPaths().size() == 1,
          "scheduled video is fully materialized before playback can start");

  require(jukebox.stop().success,
          "production Jukebox drains before selecting a playback rate");
  std::string rateError;
  require(jukebox.setPlaybackRate({.percent = 50}, rateError),
          "visual restore fixture selects a stopped pitch-shift rate");
  require(jukebox.play(snapshotMicros).success,
          "production Jukebox starts the visual restoration fixture");
  if (paused) {
    jukebox.pause();
  }
  jukebox.seekVisualsToSongTime(snapshotMicros);
  require(jukebox.hasActiveVisuals(),
          "fixture publishes the visual active at the snapshot");
  require(!expectVideo || jukebox.activeMaterializedVideoPaths().size() == 1,
          "activation reuses the video materialized during chart loading");

  player_settings::AudioSettings initial;
  audio::AudioDeviceManager manager(jukebox.audioRuntime(), jukebox, initial);
  player_settings::AudioSettings candidate;
  candidate.outputDeviceId = "usb";
  candidate.requestedSampleRate = 48000;
  candidate.requestedBufferFrames = 64;
  control->startResults =
      candidateStarts ? std::deque<bool>{true} : std::deque<bool>{false, true};

  const auto result = manager.apply(candidate);
  require(result.status == (candidateStarts
                                ? audio::ApplyStatus::Applied
                                : audio::ApplyStatus::FailedRolledBack),
          "manager reaches the expected successful or rollback restore path");
  require(jukebox.hasActiveVisuals(),
          layer ? "rollback/restart reconstructs the active BMP layer"
                : "rollback/restart reconstructs the active base BGA");
  require(jukebox.isPaused() == paused,
          "visual restoration preserves the snapshot clock mode");
  require(jukebox.getTimeMicros() == snapshotMicros,
          "visual restoration preserves the exact song position");
  require(jukebox.playbackRate() == audio::PlaybackRate{.percent = 50},
          "visual restoration preserves the playback rate");
}

void testVideoMaterializationCompletesBeforePlayback() {
  TemporaryVideoFixture video;
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  bms_parser::Chart chart;
  chart.Meta.Folder = video.directory;
  for (int id = 1; id <= 4; ++id) {
    chart.ReferencedBmpTable.emplace(id, "clip.bmp");
    auto *measure = new bms_parser::Measure();
    auto *timeline = new bms_parser::TimeLine(1, false);
    timeline->Timing = static_cast<long long>(id - 1) * 1'000;
    timeline->BgaBase = id;
    measure->TimeLines.push_back(timeline);
    chart.Measures.push_back(measure);
  }
  std::atomic_bool cancelled = false;
  jukebox.loadVisuals(chart, cancelled);
  require(jukebox.activeMaterializedVideoPaths().size() == 4,
          "every scheduled video is materialized before playback");
  require(jukebox.getScheduledVisualEndMicros() > 3'000,
          "preloaded video duration preserves the replay export BGA tail");
  require(jukebox.play(0).success, "preloaded video fixture starts playback");
  for (int id = 1; id <= 4; ++id) {
    jukebox.seekVisualsToSongTime(static_cast<long long>(id - 1) * 1'000);
    require(jukebox.activeMaterializedVideoPaths().size() == 4,
            "event activation performs no video materialization or eviction");
  }
}

void testArchivedVisualsPreloadInOneArchiveBatch() {
  TemporaryArchivedVisualFixture fixture;
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  bms_parser::Chart chart;
  chart.Meta.BmsPath = archive_file::makeVirtualPath(
      fixture.archivePath, std::filesystem::path("song/chart.bms"));
  chart.Meta.Folder = archive_file::makeVirtualPath(
      fixture.archivePath, std::filesystem::path("song"));
  chart.ReferencedBmpTable.emplace(1, "first.bmp");
  chart.ReferencedBmpTable.emplace(2, "second.bmp");
  for (int id = 1; id <= 2; ++id) {
    auto *measure = new bms_parser::Measure();
    auto *timeline = new bms_parser::TimeLine(1, false);
    timeline->Timing = static_cast<long long>(id - 1) * 1'000;
    timeline->BgaBase = id;
    measure->TimeLines.push_back(timeline);
    chart.Measures.push_back(measure);
  }

  const std::size_t logStart = archive_file::debugLogLines().size();
  std::atomic_bool cancelled = false;
  jukebox.loadVisuals(chart, cancelled);
  const auto logLines = archive_file::debugLogLines();
  std::size_t batchReads = 0;
  for (std::size_t index = std::min(logStart, logLines.size());
       index < logLines.size(); ++index) {
    if (logLines[index].find("Read preloaded visual archive batch:") !=
        std::string::npos) {
      ++batchReads;
    }
  }
  require(batchReads == 1,
          "all visuals from one archive are extracted in one preload batch");
  require(jukebox.activeMaterializedVideoPaths().size() == 1,
          "the archived video is materialized before playback");
  require(jukebox.getScheduledVisualEndMicros() > 1'000,
          "the archived video duration is known before its scheduled event");
  require(jukebox.play(0).success,
          "batched archive visual fixture starts playback");
  jukebox.seekVisualsToSongTime(0);
  require(jukebox.hasActiveVisuals(),
          "first archive visual is ready at its scheduled event");
  jukebox.seekVisualsToSongTime(1'000);
  require(jukebox.hasActiveVisuals(),
          "second archive visual is ready without event-time extraction");
  require(jukebox.stop().success, "drain scheduler before querying selected media types");
  jukebox.seekVisualsToSongTime(0);
  require(!jukebox.hasActiveVideoVisuals(),
          "an image does not require video presentation even with a preloaded video");
  jukebox.seekVisualsToSongTime(1'000);
  require(jukebox.hasActiveVideoVisuals(),
          "a selected video with a stopped clock still requires decoded frame presentation");
  jukebox.setVisualsSuspended(true);
  require(!jukebox.hasActiveVideoVisuals(), "suspended video visuals can idle");
  jukebox.setVisualsSuspended(false);
  jukebox.setVisualsEnabled(false);
  require(!jukebox.hasActiveVideoVisuals(), "disabled video visuals can idle");
  jukebox.setVisualsEnabled(true);
  jukebox.seekVisualsToSongTime(0);
  jukebox.seekVisualsToSongTime(1'000);
  require(jukebox.hasActiveVideoVisuals(), "reenabled selected video resumes presentation");
  require(jukebox.activeMaterializedVideoPaths().size() == 1,
          "timed activation reuses the preloaded archived video");
}

void testUnicodeChartAssetReferences() {
  TemporaryVideoFixture fixture;
  const std::filesystem::path soundName = u8"\u97f3\u697d\U0001f3b5.wav";
  const std::filesystem::path imageName = u8"\u753b\u50cf\U0001f3b5.bmp";
  const std::filesystem::path videoName = u8"\u52d5\u753b\U0001f3b5.mp4";
  const auto write = [&](const std::filesystem::path &name,
                         const std::string &bytes) {
    std::ofstream stream(fixture.directory / name, std::ios::binary);
    stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(stream.good(), "Unicode chart asset fixture is written");
  };
  write(soundName, shortWave());
  write(imageName, singlePixelPpm(0x22, 0x44, 0x66));
  write(videoName, singleFrameY4m());
  for (const bool video : {false, true}) {
    Stopwatch stopwatch;
    Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(
                                   std::make_shared<BackendControl>()));
    bms_parser::Chart chart;
    populateVisualChart(chart, false, fixture.directory,
                        fspath_to_utf8(video ? videoName : imageName));
    chart.Meta.BmsPath = fixture.directory / "ascii-chart.bms";
    chart.ReferencedWavTable = {{7, fspath_to_utf8(soundName)}};
    std::atomic_bool cancelled = false;
    require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
            "ASCII chart with UTF-8 asset references preloads");
    const auto sound = jukebox.resolveRealtimeKeySound(7);
    require(sound && sound->valid(), "Unicode sound reference decodes");
    require(jukebox.reloadChartResources(chart, true, cancelled).success,
            "Unicode assets reload and retain their sound");
    require(sound->valid(), "Unicode sound is reused on reload");
    require(jukebox.activeMaterializedVideoPaths().size() == (video ? 1 : 0),
            "Unicode video reference resolves when selected");
    require(jukebox.play(0).success, "Unicode chart assets start playback");
    jukebox.seekVisualsToSongTime(0);
    require(jukebox.hasActiveVisuals(), "Unicode chart visual is available");
    require(jukebox.stop().success, "Unicode chart assets stop cleanly");
  }
}

void testArchivedChartLoadsAudioAboveSchedulingBudget(bool sevenZip,
                                                     bool singleAsset) {
  TemporaryArchivedVisualFixture fixture;
  if (sevenZip) {
    fixture.archivePath.replace_extension(".7z");
  }
  // A large legal RIFF JUNK chunk exercises encoded size without large PCM.
  const unsigned paddingBytes = (singleAsset ? 65U : 33U) * 1024U * 1024U;
  auto wave = shortWave();
  std::string padding(8 + paddingBytes, '\0');
  padding.replace(0, 4, "JUNK");
  for (unsigned offset = 0; offset < 4; ++offset) {
    padding[4 + offset] = static_cast<char>(paddingBytes >> (offset * 8));
  }
  wave.insert(36, padding);
  const auto riffBytes = static_cast<unsigned>(wave.size() - 8);
  for (unsigned offset = 0; offset < 4; ++offset) {
    wave[4 + offset] = static_cast<char>(riffBytes >> (offset * 8));
  }
  // Scheduling uses extracted WAV bytes; compressing the padding adds no coverage.
  // The smaller archive fixtures retain the default 7-Zip compression.
  writeChartArchive(fixture.archivePath,
                    {{"song/large.wav", wave}, {"song/small.wav", shortWave()},
                     {"song/third.wav", shortWave()}, {"song/fourth.wav", shortWave()}},
                    true);
  Stopwatch stopwatch;
  Jukebox jukebox(&stopwatch,
                  std::make_unique<TestFactory>(std::make_shared<BackendControl>()));
  bms_parser::Chart chart;
  chart.Meta.Folder = archive_file::makeVirtualPath(fixture.archivePath, "song");
  chart.Meta.BmsPath = chart.Meta.Folder / "large.bms";
  chart.ReferencedWavTable = {{1, "large.wav"}};
  if (!singleAsset) {
    chart.ReferencedWavTable.emplace(2, "small.wav");
    chart.ReferencedWavTable.emplace(3, "third.wav");
    chart.ReferencedWavTable.emplace(4, "fourth.wav");
  }
  std::atomic_bool cancelled = false;
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "archived chart with oversized encoded audio loads");
  for (const auto &[id, path] : chart.ReferencedWavTable) {
    const auto sound = jukebox.resolveRealtimeKeySound(id);
    require(sound && sound->valid(),
            "audio above the scheduling budget decodes to a playable sound");
  }
}

void testGameplayArchiveBytesUseValidatedBatch() {
  TemporaryArchivedVisualFixture fixture;
  const auto wave = shortWave(128);
  writeChartArchive(fixture.archivePath, {{"tone.wav", wave}});
  auto cache = std::make_shared<audio::DecodedAssetCache>();
  const auto batch = cache->BeginArchiveBatch(fixture.archivePath);
  require(bool(batch), "capture resolved archive source before extraction");
  Stopwatch stopwatch;
  AudioWrapper wrapper(&stopwatch, std::make_unique<TestFactory>(std::make_shared<BackendControl>()));
  wrapper.setDecodedAssetCache(cache);
  std::atomic_bool cancelled{false};
  std::atomic_uint checks{0};
  archive_file::setCachePathNormalizer([&](std::filesystem::path &) { ++checks; });
  const auto reset = makeScopeExit([] { archive_file::setCachePathNormalizer({}); });
  require(wrapper.loadSoundFromMemory(fspath_to_path_t(fixture.archivePath / "tone.wav"),
              {wave.begin(), wave.end()}, cancelled, {}, true, &*batch),
          "load extracted gameplay bytes under the validated archive snapshot");
  require(checks == 0 && cache->GetStatistics().decoderOpens == 1 &&
              cache->GetStatistics().archiveReads == 0,
          "archive byte decode and PCM handoff perform no per-entry path or metadata lookup");
  require(cache->ArchiveBatchUnchanged(*batch), "caller still validates the batch after preparation");
}

void testClubBeatRetainsPcmUntilUnload() {
  Stopwatch clock;
  auto control = std::make_shared<BackendControl>();
  AudioWrapper wrapper(&clock, std::make_unique<TestFactory>(control));
  Jukebox playback(&clock, wrapper);
  bms_parser::Chart chart;
  chart.Meta.Bpm = 120;
  chart.Measures.push_back(new bms_parser::Measure());
  std::atomic_bool cancelled{false};
  const auto schedule = [&] {
    playback.schedule(chart, true, cancelled, std::nullopt, nullptr, true);
  };
  schedule();
  const auto kick = wrapper.decodedSoundSnapshot(PATH("@club_kick"));
  const auto clap = wrapper.decodedSoundSnapshot(PATH("@club_clap"));
  const auto end = playback.getScheduledAudioEndMicros();
  require(kick && clap && end > 0, "club beat supplies both synthetic sounds");
  {
    test_support::AllocationSizeObserver allocations;
    schedule();
    require(allocations.largest() < 16 * 1024, "a retry skips both synthetic PCM allocations");
  }
  require(wrapper.decodedSoundSnapshot(PATH("@club_kick"))->pcm.data() == kick->pcm.data() &&
              wrapper.decodedSoundSnapshot(PATH("@club_clap"))->pcm.data() == clap->pcm.data() &&
              playback.getScheduledAudioEndMicros() == end,
          "retry keeps club PCM owners and schedule");
  require(wrapper.unloadSounds().success, "clear club PCM");
  schedule();
  const auto regeneratedKick = wrapper.decodedSoundSnapshot(PATH("@club_kick"));
  const auto regeneratedClap = wrapper.decodedSoundSnapshot(PATH("@club_clap"));
  require(regeneratedKick && regeneratedClap &&
              regeneratedKick->pcm.data() != kick->pcm.data() && regeneratedClap->pcm.data() != clap->pcm.data() &&
              *regeneratedKick->pcm.storage() == *kick->pcm.storage() &&
              *regeneratedClap->pcm.storage() == *clap->pcm.storage() &&
              playback.getScheduledAudioEndMicros() == end,
          "unload regenerates identical samples on the same schedule");
}

void testGameplaySharesPreparedPcm() {
  for (const bool archived : {false, true}) {
    for (const std::uint32_t rate : {44100U, 48000U}) {
      TemporaryArchivedVisualFixture fixture;
      const auto bytes = shortWave(44100, 1000);
      const auto path = archived ? fixture.archivePath / "song/shared.wav" :
                                   fixture.directory / "shared.wav";
      if (archived) writeChartArchive(fixture.archivePath, {{"song/shared.wav", bytes}});
      else { std::ofstream file(path, std::ios::binary); file << bytes; }
      auto cache = std::make_shared<audio::DecodedAssetCache>();
      std::atomic_bool cancelled{false};
      auto native = cache->Load(path, cancelled);
      require(bool(native), "preview prepared native PCM");
      audio::SharedPcmBuffer prepared = rate == native->info.samplerate ? native->pcm :
          audio::SharedPcmBuffer(audio::ResamplePcm(native->pcm, native->info.channels,
                                                   native->info.samplerate, rate));
      native->RememberPreparedOutput(rate, prepared);
      std::weak_ptr<const std::vector<short>> nativeStorage = native->pcm.storage();
      std::weak_ptr<const std::vector<short>> outputStorage = prepared.storage();
      Stopwatch stopwatch;
      auto control = std::make_shared<BackendControl>();
      AudioWrapper wrapper(&stopwatch, std::make_unique<TestFactory>(control));
      std::string error;
      require(wrapper.stopSounds().success, "suspend playback before selecting its output rate");
      require(wrapper.restart({.deviceId = rate == 44100 ? "default" : "usb",
                               .sampleRate = rate, .bufferFrames = rate == 44100 ? 128U : 64U}, error),
              "select gameplay output rate");
      wrapper.setDecodedAssetCache(cache);
      const auto opens = cache->GetStatistics().decoderOpens;
      const bool loaded = archived
          ? wrapper.loadSoundFromMemory(fspath_to_path_t(path),
                                         {bytes.begin(), bytes.end()}, cancelled)
          : wrapper.loadSound(fspath_to_path_t(path), cancelled);
      require(loaded && cache->GetStatistics().decoderOpens == opens,
              "gameplay reuses prepared loose and archive decodes");
      require(wrapper.playSound(fspath_to_path_t(path), audio::Bus::System), "play shared sound");
      std::array<std::int16_t, 128> output{};
      control->renderCallback(output.data(), 64, 2, control->renderUserData);
      const auto &state = *static_cast<UserData *>(control->renderUserData)->callbackState;
      require(state.playingSoundCount == 1, "shared sound reaches the callback");
      const auto *sound = state.playingSounds[0].soundData;
      require(sound->sourceData.data() == prepared.data(),
              "gameplay retains prepared output as its only resampling source");
      require(sound->outputData.data() == prepared.data(),
              "gameplay must share the prepared output at both native and converted rates");
      native.reset();
      require(nativeStorage.expired() == (rate != 44100),
              "native allocation releases per sound even while its preparation cache stays alive");
      auto retained = cache->Find(path);
      require(retained && retained->pcm.data() == prepared.data() &&
                  retained->info.samplerate == static_cast<int>(rate),
              "preparation cache aliases output PCM with the retained rate");
      wrapper.setDecodedAssetCache(nullptr);
      cache->Clear();
      require(cache->GetStatistics().retainedBytes == 0 && !cache->Contains(path),
              "handoff releases cache ownership");
      cache.reset();
      retained.reset();
      native.reset();
      prepared = {};
      require(nativeStorage.expired() == (rate != 44100) && !outputStorage.expired(),
              "gameplay retains only prepared output after preparation owners release native PCM");
      control->renderCallback(output.data(), 64, 2, control->renderUserData);
      require(std::any_of(output.begin(), output.end(), [](auto sample) { return sample > 0; }),
              "gameplay PCM stays playable after preparation cache release");
      require(wrapper.unloadSounds().success, "drain and release shared gameplay audio");
      require(nativeStorage.expired() && outputStorage.expired(),
              "retiring the last playback owner frees shared PCM");
    }
  }
}

void testBmsonSharedBackgroundSliceBus() {
  TemporaryArchivedVisualFixture fixture;
  for (const auto [layered, chordKeys] : {std::pair{false, 1}, std::pair{true, 1},
                                         std::pair{false, 16}, std::pair{true, 16}}) {
    auto chart = bmsonSharedBusFixture(fixture.directory / std::to_string(chordKeys) /
        (layered ? "layered" : "same-wav"), layered, chordKeys);
    Stopwatch stopwatch;
    auto control = std::make_shared<BackendControl>();
    Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
    std::atomic_bool cancelled{false};
    require(jukebox.loadChartPreservingDevice(*chart, true, cancelled).success,
            "shared BGM/key slice gameplay resources load");
    for (const auto volumes : {audio::Volumes{1.0f, 0.0f, 1.0f},
                               audio::Volumes{1.0f, 1.0f, 0.0f}}) {
      jukebox.audioRuntime().setVolumes(volumes);
      require(jukebox.play(0).success, "shared BGM/key slice gameplay starts");
      std::vector<std::int16_t> output(44100 * 2);
      control->renderCallback(output.data(), 44100, 2, control->renderUserData);
      const float expected = (9999 * volumes.bgm + (layered ? 999 * volumes.keysound : 0)) * 0.9f;
      require(std::abs(output[26460 * 2] - expected) < 2,
              "Jukebox and preview must use BGM gain for the shared slice and key gain for its layer");
      require(jukebox.stopKeepDevice().success, "shared BGM/key slice gameplay stops");
    }
  }
}

void testBmsonReusesSlicesAndPreparesEveryMissingKeysound() {
  for (const bool archived : {false, true}) {
    TemporaryArchivedVisualFixture fixture;
    const auto bytes = shortWave(44101);
    const auto path = archived ? fixture.archivePath / "stem.wav" : fixture.directory / "stem.wav";
    if (archived) writeChartArchive(fixture.archivePath, {{"stem.wav", bytes}});
    else { std::ofstream file(path, std::ios::binary); file << bytes; }
    bms_parser::Chart chart;
    chart.Meta.Folder = archived ? fixture.archivePath : fixture.directory;
    chart.Meta.SHA256 = "reuse-slices";
    chart.ReferencedWavTable = {{1, "stem.wav"}};
    chart.WavSlices[2] = {{.SourceWav = 1, .StartMicros = 0,
                           .DurationMicros = 100000, .SliceId = 101}};
    chart.WavSlices[5] = {{.SourceWav = 1, .StartMicros = 2000000,
                           .DurationMicros = 100000, .SliceId = 104}};
    Stopwatch stopwatch;
    auto control = std::make_shared<BackendControl>();
    Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
    auto cache = std::make_shared<audio::DecodedAssetCache>();
    jukebox.setDecodedAssetCache(cache);
    std::string error;
    require(jukebox.stop().success && jukebox.audioRuntime().restart(
                {.deviceId = "usb", .sampleRate = 48000, .bufferFrames = 64}, error),
            "prepare reuse fixture at a non-native rate");
    std::atomic_bool cancelled = false;
    require(jukebox.loadChartPreservingDevice(chart, false, cancelled).success,
            "first slice preparation succeeds");
    const auto firstKey = PATH("@bmson/reuse-slices/slice/101");
    const auto first = jukebox.audioRuntime().resolveRealtimeSound(firstKey);
    const auto firstPcm = jukebox.audioRuntime().decodedSoundSnapshot(firstKey);
    const auto decoded = cache->GetStatistics().decoderOpens;
    require(first && firstPcm && decoded == 1, "first source decoded once");
    require(!jukebox.audioRuntime().resolveRealtimeSound(fspath_to_path_t(path)) &&
                cache->GetStatistics().retainedBytes == 0,
            "slice-only stems retain no full playback buffer or native cache entry");
    require(jukebox.loadChartPreservingDevice(chart, false, cancelled).success &&
                first->valid() && cache->GetStatistics().decoderOpens == decoded &&
                jukebox.audioRuntime().decodedSoundSnapshot(firstKey)->pcm.data() == firstPcm->pcm.data(),
            "unchanged slices reuse their owners and PCM without reopening the source");

    // A ready stem and one ready slice do not prove every requested keysound is ready.
    chart.WavSlices[3] = {{.SourceWav = 1, .StartMicros = 200000,
                           .DurationMicros = 100000, .SliceId = 102}};
    chart.WavSlices[4] = {{.SourceWav = 1, .StartMicros = 400000,
                           .DurationMicros = 100000, .SliceId = 103}};
    require(jukebox.loadChartPreservingDevice(chart, false, cancelled).success && first->valid() &&
                cache->GetStatistics().decoderOpens == decoded + 1,
            "one original decode fills all missing slices while preserving existing output");
    for (const auto id : {102, 103}) {
      const auto key = utf8_to_path_t("@bmson/reuse-slices/slice/" + std::to_string(id));
      const auto pcm = jukebox.audioRuntime().decodedSoundSnapshot(key);
      require(pcm && pcm->pcm.size() == 4800 && pcm->info.samplerate == 48000,
              "all required keysounds are populated before the original is discarded");
    }
    require(jukebox.loadChartPreservingDevice(chart, false, cancelled).success &&
                cache->GetStatistics().decoderOpens == decoded + 1,
            "completed expanded recipe set reuses without another decode");
    chart.WavSlices[2][0].DurationMicros = 200000;
    require(jukebox.loadChartPreservingDevice(chart, false, cancelled).success && !first->valid() &&
                jukebox.audioRuntime().decodedSoundSnapshot(firstKey)->pcm.size() == 9600 &&
                cache->GetStatistics().decoderOpens == decoded + 2,
            "a changed slice recipe is rebuilt even when the chart key is unchanged");
    if (archived) writeChartArchive(fixture.archivePath, {{"stem.wav", shortWave(44101, -1000)}});
    else { std::ofstream file(path, std::ios::binary); file << shortWave(44101, -1000); }
    require(jukebox.loadChartPreservingDevice(chart, false, cancelled).success &&
                jukebox.audioRuntime().decodedSoundSnapshot(firstKey)->pcm[0] < 0 &&
                cache->GetStatistics().decoderOpens == decoded + 3,
            "source replacement invalidates every dependent slice");
    auto *measure = new bms_parser::Measure();
    auto *timeline = new bms_parser::TimeLine(1, false);
    timeline->AddBackgroundNote(new bms_parser::Note(1));
    measure->TimeLines.push_back(timeline);
    chart.Measures.push_back(measure);
    require(jukebox.loadChartPreservingDevice(chart, false, cancelled).success &&
                jukebox.audioRuntime().resolveRealtimeSound(fspath_to_path_t(path)),
            "a stem used directly as BGM retains full playback alongside its slices");
    chart.Measures.clear();
    delete measure;
    require(jukebox.loadChartPreservingDevice(chart, false, cancelled).success &&
                !jukebox.audioRuntime().resolveRealtimeSound(fspath_to_path_t(path)),
            "removing direct playback prunes the full stem while retaining slices");
  }
}

void testCancelledBmsonSlicesArePrunedOnNextChart() {
  TemporaryArchivedVisualFixture fixture;
  const auto path = fixture.directory / "cancel-stem.wav";
  { std::ofstream file(path, std::ios::binary); file << shortWave(44101); }
  bms_parser::Chart chart;
  chart.Meta.Folder = fixture.directory;
  chart.Meta.SHA256 = "cancelled-slices";
  chart.ReferencedWavTable = {{1, "cancel-stem.wav"}};
  chart.WavSlices[2] = {{.SourceWav = 1, .StartMicros = 0,
                         .DurationMicros = 100000, .SliceId = 101}};
  chart.WavSlices[2].push_back({.SourceWav = 1, .StartMicros = 100000,
                               .DurationMicros = 150000, .SliceId = 102});
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  std::string error;
  require(jukebox.stop().success && jukebox.audioRuntime().restart(
              {.deviceId = "usb", .sampleRate = 48000, .bufferFrames = 64}, error),
          "select a rate that requires conversion");
  std::atomic_bool cancelled = false;
  {
    // The first slice is published before the second slice conversion.
    test_support::CancelOnAllocationSize cancelAtStem(cancelled, 7200 * sizeof(short));
    (void)jukebox.loadChartPreservingDevice(chart, false, cancelled);
  }
  const auto key = PATH("@bmson/cancelled-slices/slice/101");
  auto handle = jukebox.audioRuntime().resolveRealtimeSound(key);
  require(cancelled && handle && handle->valid(),
          "cancel fixture leaves a published slice before source preparation finishes");
  cancelled = false;
  bms_parser::Chart next;
  require(jukebox.loadChartPreservingDevice(next, false, cancelled).success,
          "switch away from cancelled preparation");
  require(!handle->valid() && !jukebox.audioRuntime().resolveRealtimeSound(key),
          "next chart prunes slices published by a cancelled load");
}

void testBmsonGameplaySlicesAndVisualTransitions() {
  const auto originalDirectory = std::filesystem::current_path();
  const auto restoreDirectory = makeScopeExit([&] {
    std::error_code ignored;
    std::filesystem::current_path(originalDirectory, ignored);
  });
  std::filesystem::current_path(std::filesystem::path(__FILE__).parent_path().parent_path());
  TemporaryArchivedVisualFixture fixture;
  auto chart = bmsonAudioFixture(fixture.directory / "bmson");
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  std::atomic_bool cancelled{false};
  require(jukebox.loadChartPreservingDevice(*chart, false, cancelled).success,
          "bmson gameplay resources load");
  auto *first = chart->Measures.front()->TimeLines.front();
  const auto layered = first->Notes[0]->Wav;
  const auto chord = first->Notes[1]->Wav;
  const auto handle = jukebox.resolveRealtimeKeySound(layered);
  require(handle && handle->valid(), "layered bmson note exposes a live keysound");
  require(jukebox.play(0).success, "bmson gameplay starts");
  jukebox.playKeySound(layered);
  jukebox.playKeySound(chord);
  std::array<std::int16_t, 128> output{};
  control->renderCallback(output.data(), 64, 2, control->renderUserData);
  require(std::abs(output[0] - 1348) <= 2 && output[0] == output[1],
          "gameplay mixes shared chord slice once alongside its independent layer");
  require(jukebox.stopKeepDevice().success, "bmson gameplay stops");

  const auto imagePath = fixture.directory / "black.bmp";
  { std::ofstream image(imagePath, std::ios::binary); image << singlePixelPpm(0, 0, 0); }
  for (const bool bmson : {true, false}) {
    bms_parser::Chart visual;
    populateVisualChart(visual, true, fixture.directory, "black.bmp");
    if (bmson) visual.Meta.Values["bmson.version"] = "1.0.0";
    jukebox.loadVisuals(visual, cancelled);
    require(jukebox.prepareGameplayAudioFromPreview(visual, cancelled).success,
            "visual-only preparation transfers chart-specific layer semantics to gameplay");
    const auto frame = jukebox.prepareVisualFrameAt(bmson ? 9100 : 9101, 0, {});
    require(frame.layer.has_value(), "visual-only preparation publishes the layer");
    const std::array<BgaDrawTarget, 1> targets{{{
        .role = GameplayBgaRole::Layer,
        .destination = {{{0, 64}, {64, 64}, {64, 0}, {0, 0}}}}}};
    const auto preflight = jukebox.preflight(frame, targets);
    require(preflight.ready, preflight.failure ? preflight.failure->message :
            "layer resources survive bmson to BMS visual-only transition");
    jukebox.finalizePrepared(frame);
  }
  require(!handle->valid(), "switching charts retires the old bmson group owner");
}

void testPreviewGameplayPreparationRetainsVisuals() {
  TemporaryArchivedVisualFixture fixture;
  const auto imagePath = fixture.directory / "preview.bmp";
  { std::ofstream image(imagePath, std::ios::binary); image << singlePixelPpm(255, 0, 0); }
  { std::ofstream sound(fixture.directory / "key.wav", std::ios::binary); sound << shortWave(); }
  Stopwatch stopwatch;
  Jukebox jukebox(&stopwatch,
                  std::make_unique<TestFactory>(std::make_shared<BackendControl>()));
  bms_parser::Chart chart;
  populateVisualChart(chart, false, fixture.directory, "preview.bmp");
  chart.ReferencedWavTable = {{1, "key.wav"}};
  std::atomic_bool cancelled = false;
  jukebox.loadVisuals(chart, cancelled);
  jukebox.seekVisualsToSongTime(0);
  require(jukebox.hasActiveVisuals(), "preview fixture has a loaded image");
  // Already decoded visuals must survive without opening the asset again.
  std::filesystem::remove(imagePath);
  require(jukebox.prepareGameplayAudioFromPreview(chart, cancelled).success,
          "preview finishes gameplay preparation");
  const auto sound = jukebox.resolveRealtimeKeySound(1);
  require(sound && sound->valid(), "preparation publishes playable gameplay audio");
  jukebox.seekVisualsToSongTime(0);
  require(jukebox.hasActiveVisuals(), "gameplay preparation retains the decoded preview image");
}

void testRegularChartReusesSoundsAndInvalidatesReplacement() {
  TemporaryArchivedVisualFixture fixture;
  const auto soundPath = fixture.directory / "shared.wav";
  auto writeSound = [&](std::int16_t sample) {
    std::ofstream stream(soundPath, std::ios::binary | std::ios::trunc);
    stream << shortWave(64, sample);
    require(stream.good(), "regular sound fixture writes PCM");
  };
  writeSound(1000);
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  bms_parser::Chart chart;
  chart.Meta.Folder = fixture.directory;
  chart.Meta.BmsPath = fixture.directory / "chart.bms";
  chart.ReferencedWavTable = {{1, "shared.wav"}};
  std::atomic_bool cancelled = false;
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "regular sound loads");
  const auto original = jukebox.resolveRealtimeKeySound(1);
  require(original && original->valid(), "regular sound has a live handle");
  auto previewCache = std::make_shared<audio::DecodedAssetCache>();
  jukebox.setDecodedAssetCache(previewCache);
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success &&
              original->valid(),
          "unchanged regular sound retains decoded PCM");
  require(bool(previewCache->Load(soundPath, cancelled)) &&
              previewCache->GetStatistics().decoderOpens == 0,
          "a fresh preview cache must reuse retained gameplay PCM without decoding");
  const auto size = std::filesystem::file_size(soundPath);
  const auto modified = std::filesystem::last_write_time(soundPath);
  writeSound(-1000);
  std::filesystem::last_write_time(soundPath, modified);
  require(std::filesystem::file_size(soundPath) == size &&
              std::filesystem::last_write_time(soundPath) == modified,
          "regular sound replacement preserves size and modification time");
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "regular sound replacement reloads");
  require(!original->valid(), "regular sound replacement retires stale PCM");
  const auto replacement = jukebox.resolveRealtimeKeySound(1);
  require(replacement && replacement->valid(), "replacement has a live handle");
  require(jukebox.play(0).success, "replacement starts playback");
  jukebox.playKeySound(1);
  std::vector<std::int16_t> output(128);
  control->renderCallback(output.data(), 64, 2, control->renderUserData);
  require(jukebox.stopKeepDevice().success, "replacement stops playback");
  require(std::any_of(output.begin(), output.end(),
                      [](auto sample) { return sample < 0; }) &&
              std::none_of(output.begin(), output.end(),
                           [](auto sample) { return sample > 0; }),
          "regular sound replacement renders refreshed negative PCM");
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success &&
              replacement->valid(),
          "unchanged regular replacement retains decoded PCM");
}

void testArchivedChartReusesSharedSoundsAndInvalidatesReplacement(bool sevenZip) {
  TemporaryArchivedVisualFixture fixture;
  if (sevenZip) {
    fixture.archivePath.replace_extension(".7z");
  }
  writeChartArchive(fixture.archivePath,
           {{"song/shared.wav", shortWave()},
            {"song/removed.wav", shortWave()},
            {"song/added.wav", shortWave()}});
  Stopwatch stopwatch;
  Jukebox jukebox(&stopwatch,
                  std::make_unique<TestFactory>(std::make_shared<BackendControl>()));
  bms_parser::Chart chart;
  chart.Meta.Folder = archive_file::makeVirtualPath(fixture.archivePath, "song");
  chart.Meta.BmsPath = chart.Meta.Folder / "easy.bms";
  chart.ReferencedWavTable = {{1, "shared.wav"}, {2, "removed.wav"}};
  std::atomic_bool cancelled = false;
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "first archived chart loads");
  const auto shared = jukebox.resolveRealtimeKeySound(1);
  const auto removed = jukebox.resolveRealtimeKeySound(2);
  require(shared && shared->valid() && removed && removed->valid(),
          "initial archive sounds have live handles");
  chart.Meta.BmsPath = chart.Meta.Folder / "hard.bms";
  chart.ReferencedWavTable = {{7, "shared.wav"}, {8, "shared.wav"},
                            {9, "added.wav"}};
  auto previewCache = std::make_shared<audio::DecodedAssetCache>();
  jukebox.setDecodedAssetCache(previewCache);
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "sibling archived chart loads");
  const auto beforePreview = previewCache->GetStatistics();
  require(bool(previewCache->Load(chart.Meta.Folder / "shared.wav", cancelled)) &&
              previewCache->GetStatistics().decoderOpens == beforePreview.decoderOpens &&
              previewCache->GetStatistics().archiveReads == beforePreview.archiveReads,
          "sibling preview must reuse retained PCM without reopening archive payloads");
  require(!previewCache->Contains(chart.Meta.Folder / "removed.wav"),
          "preview cache retention is limited to the current chart's sounds");
  require(shared->valid(), "sibling chart retains the original decoded sound");
  require(!removed->valid(), "sibling chart retires unreferenced sounds");
  const auto remapped = jukebox.resolveRealtimeKeySound(7);
  const auto alias = jukebox.resolveRealtimeKeySound(8);
  const auto added = jukebox.resolveRealtimeKeySound(9);
  require(remapped && remapped->valid() && alias && alias->valid() &&
              added && added->valid(),
          "remapped aliases and added sounds are available");
  require(jukebox.reloadChartResources(chart, true, cancelled).success &&
              shared->valid(),
          "resource reload retains the same unchanged archived sound");
  const auto originalTime = std::filesystem::last_write_time(fixture.archivePath);
  std::filesystem::last_write_time(fixture.archivePath,
                                   originalTime + std::chrono::seconds(1));
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "same-size archive timestamp change reloads");
  require(!shared->valid(), "timestamp change invalidates decoded sounds");
  const auto timestampReplacement = jukebox.resolveRealtimeKeySound(7);
  require(timestampReplacement && timestampReplacement->valid(),
          "timestamp change publishes a replacement sound");
  const auto previousSize = std::filesystem::file_size(fixture.archivePath);
  const auto previousTime = std::filesystem::last_write_time(fixture.archivePath);
  writeChartArchive(fixture.archivePath,
           {{"song/shared.wav", shortWave(128)},
            {"song/added.wav", shortWave(128)}});
  std::filesystem::last_write_time(fixture.archivePath, previousTime);
  require(std::filesystem::file_size(fixture.archivePath) != previousSize &&
              std::filesystem::last_write_time(fixture.archivePath) == previousTime,
          "size replacement preserves timestamp and changes only size");
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "replaced archive reloads");
  require(!timestampReplacement->valid(),
          "changed archive size invalidates the old decoded sound");
  const auto sizeReplacement = jukebox.resolveRealtimeKeySound(7);
  require(sizeReplacement && sizeReplacement->valid(),
          "changed archive publishes a replacement sound");
  cancelled = true;
  chart.ReferencedWavTable.clear();
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success &&
              sizeReplacement->valid(),
          "already cancelled load leaves retained resources unchanged");
  cancelled = false;
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success &&
              !sizeReplacement->valid() && !jukebox.hasLoadedResources(),
          "empty chart retires all old assets");
}

void testArchivedHandoffRejectsSourceChangeDuringPreparation() {
  TemporaryArchivedVisualFixture fixture;
  writeChartArchive(fixture.archivePath,
                    {{"song/cached.wav", shortWave()},
                     {"song/uncached.wav", shortWave()}});
  std::atomic_bool cancelled{false};
  auto cache = std::make_shared<audio::DecodedAssetCache>();
  require(bool(cache->Load(fixture.archivePath / "song/cached.wav", cancelled)),
          "prepare one archived keysound before handoff");
  const auto beforeHits = cache->GetStatistics().cacheHitFrames;
  const auto modified = std::filesystem::last_write_time(fixture.archivePath);
  std::atomic_bool changed{false};
  struct ResetNormalizer {
    ~ResetNormalizer() { archive_file::setCachePathNormalizer({}); }
  } reset;
  // The uncached entry's extraction consults the source after the cached PCM
  // has been found. Mutate there without sleeps or a racing background thread.
  archive_file::setCachePathNormalizer([&](std::filesystem::path &path) {
    if (path == fixture.archivePath &&
        cache->GetStatistics().cacheHitFrames > beforeHits && !changed.exchange(true))
      std::filesystem::last_write_time(path, modified + std::chrono::seconds(1));
  });
  Stopwatch stopwatch;
  Jukebox jukebox(&stopwatch,
                  std::make_unique<TestFactory>(std::make_shared<BackendControl>()));
  jukebox.setDecodedAssetCache(cache);
  bms_parser::Chart chart;
  chart.Meta.Folder = fixture.archivePath / "song";
  chart.Meta.BmsPath = chart.Meta.Folder / "chart.bms";
  chart.ReferencedWavTable = {{1, "cached.wav"}, {2, "uncached.wav"}};
  const auto loaded = jukebox.loadChartPreservingDevice(chart, true, cancelled);
  archive_file::setCachePathNormalizer({});
  require(changed && !loaded.success && !jukebox.hasLoadedResources(),
          "source change during handoff fails and retires partially attached PCM");
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success &&
              jukebox.resolveRealtimeKeySound(1) && jukebox.resolveRealtimeKeySound(2),
          "next preparation can load the changed archive cleanly");
}

void testArchivedChartReloadsPreservedMetadataReplacement(bool sevenZip,
                                                        bool replaceFile) {
  TemporaryArchivedVisualFixture fixture;
  if (sevenZip) fixture.archivePath.replace_extension(".7z");
  const auto replacementPath = fixture.directory /
      (sevenZip ? "replacement.7z" : "replacement.zip");
  writeChartArchive(fixture.archivePath,
                    {{"song/shared.wav", shortWave()},
                     {"song/other.wav", shortWave(64, 2000)}});
  writeChartArchive(replacementPath,
                    {{"song/other.wav", shortWave(64, 2000)},
                     {"song/shared.wav", shortWave(64, -1000)}});
  const auto size = std::max(std::filesystem::file_size(fixture.archivePath),
                             std::filesystem::file_size(replacementPath));
  std::filesystem::resize_file(fixture.archivePath, size);
  std::filesystem::resize_file(replacementPath, size);
  const auto modified = std::filesystem::last_write_time(fixture.archivePath);
  const auto originalKey = archive_file::cacheKeyForPath(fixture.archivePath);
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  bms_parser::Chart chart;
  chart.Meta.Folder = archive_file::makeVirtualPath(fixture.archivePath, "song");
  chart.Meta.BmsPath = chart.Meta.Folder / "chart.bms";
  chart.ReferencedWavTable = {{1, "shared.wav"}};
  std::atomic_bool cancelled = false;
  auto cache = std::make_shared<audio::DecodedAssetCache>();
  require(bool(cache->Load(chart.Meta.Folder / "shared.wav", cancelled)),
          "preview caches the original archive PCM");
  const auto previewFrames = cache->GetStatistics().decodedFrames;
  jukebox.setDecodedAssetCache(cache);
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "original archive sound loads");
  require(cache->GetStatistics().decodedFrames == previewFrames,
          "archive handoff reuses the prepared decode");
  const auto original = jukebox.resolveRealtimeKeySound(1);
  require(original && original->valid(), "original decoded sound is live");
  auto renderSound = [&] {
    require(jukebox.play(0).success, "replacement fixture starts playback");
    jukebox.playKeySound(1);
    std::vector<std::int16_t> output(128);
    control->renderCallback(output.data(), 64, 2, control->renderUserData);
    require(jukebox.stopKeepDevice().success, "replacement fixture stops playback");
    return output;
  };
  const auto initialOutput = renderSound();
  require(std::any_of(initialOutput.begin(), initialOutput.end(),
                      [](auto sample) { return sample > 0; }),
          "original archive renders positive PCM");
  if (replaceFile) {
    std::filesystem::rename(replacementPath, fixture.archivePath);
  } else {
    std::filesystem::copy_file(replacementPath, fixture.archivePath,
                               std::filesystem::copy_options::overwrite_existing);
  }
  std::filesystem::last_write_time(fixture.archivePath, modified);
  require(std::filesystem::file_size(fixture.archivePath) == size &&
              archive_file::cacheKeyForPath(fixture.archivePath) == originalKey,
          "replacement preserves size, mtime, and legacy cache key");
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "preserved-metadata replacement reloads");
  require(!original->valid(), "preserved-metadata replacement retires stale PCM");
  const auto replacement = jukebox.resolveRealtimeKeySound(1);
  require(replacement && replacement->valid(), "replacement decoded sound is live");
  const auto output = renderSound();
  require(std::any_of(output.begin(), output.end(),
                      [](auto sample) { return sample < 0; }) &&
              std::none_of(output.begin(), output.end(),
                           [](auto sample) { return sample > 0; }),
          "replacement renders new negative PCM rather than cached positive PCM");
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success &&
              replacement->valid(),
          "unchanged replacement retains its decoded sound");
}

void testArchivedChartCombinesSoundAndVisualExtraction(bool sevenZip) {
  TemporaryArchivedVisualFixture fixture;
  if (sevenZip) {
    fixture.archivePath.replace_extension(".7z");
  }
  writeChartArchive(fixture.archivePath,
           {{"song/shared.wav", shortWave()},
            {"song/first.bmp", singlePixelPpm(0, 0, 0)},
            {"song/second.mp4", singleFrameY4m()},
            {"song/poor.bmp", singlePixelPpm(80, 40, 20)}});
  Stopwatch stopwatch;
  Jukebox jukebox(&stopwatch,
                  std::make_unique<TestFactory>(std::make_shared<BackendControl>()));
  bms_parser::Chart chart;
  chart.Meta.Folder = archive_file::makeVirtualPath(fixture.archivePath, "song");
  chart.Meta.BmsPath = chart.Meta.Folder / "chart.bms";
  chart.ReferencedWavTable = {{1, "shared.wav"}};
  chart.ReferencedBmpTable = {{1, "first.bmp"}, {2, "second.bmp"}, {3, "poor.bmp"}};
  auto *measure = new bms_parser::Measure();
  auto *timeline = new bms_parser::TimeLine(1, false);
  timeline->BgaBase = 2;
  timeline->BgaLayer = 1;
  timeline->BgaPoor = bms_parser::BgaPoorSequence{.Frames = {3}};
  measure->TimeLines.push_back(timeline);
  chart.Measures.push_back(measure);
  const auto logStart = archive_file::debugLogLines().size();
  std::atomic_bool cancelled = false;
  require(jukebox.loadChartPreservingDevice(chart, true, cancelled).success,
          "mixed archived chart loads");
  const auto lines = archive_file::debugLogLines();
  std::size_t extractionPasses = 0;
  for (std::size_t index = logStart; index < lines.size(); ++index) {
    if (lines[index].find("Read archive batch via ") != std::string::npos ||
        lines[index].find("Read archive range via ") != std::string::npos ||
        lines[index].find("Streamed archive batch via ") != std::string::npos) {
      ++extractionPasses;
    }
  }
  require(extractionPasses == 1,
          "missing sounds and all visuals use one archive extraction pass");
  const auto sound = jukebox.resolveRealtimeKeySound(1);
  require(sound && sound->valid(),
          "combined extraction publishes sound");
  require(jukebox.activeMaterializedVideoPaths().size() == 1,
          "combined extraction materializes the video before playback");
  require(jukebox.play(0).success, "combined fixture starts playback");
  jukebox.seekVisualsToSongTime(0);
  require(jukebox.hasActiveVisuals(), "combined visuals are ready at activation");
  jukebox.pause();
  const auto prepared = jukebox.prepareVisualFrameAt(9001, 0, {});
  require(prepared.layer &&
              prepared.layer->mediaKind == GameplayBgaMediaKind::Image,
          "combined image preload retains the prepared layer representation");
  jukebox.finalizePrepared(prepared);
  const auto miss = jukebox.prepareVisualFrameAt(
      9002, 1, {.active = true, .startedBgaMicros = 1});
  require(miss.miss && miss.miss->mediaKind == GameplayBgaMediaKind::Image,
          "poor-only image is materialized in the same mixed extraction plan");
  jukebox.finalizePrepared(miss);
}

void testManagerRestartAndRollbackRestoreProductionJukeboxVisuals() {
  const std::filesystem::path imageFolder =
      std::filesystem::path(ASOBMASHOW_SOURCE_DIR) / "SDL" / "test";
  for (const bool candidateStarts : {true, false}) {
    for (const bool paused : {true, false}) {
      runManagerVisualRestoreCase(false, paused, candidateStarts, imageFolder,
                                  "sample.bmp", 1'500'000, false);
      runManagerVisualRestoreCase(true, paused, candidateStarts, imageFolder,
                                  "sample.bmp", 1'500'000, false);
    }
  }

  TemporaryVideoFixture video;
  for (const bool candidateStarts : {true, false}) {
    for (const bool paused : {true, false}) {
      runManagerVisualRestoreCase(false, paused, candidateStarts,
                                  video.directory, "clip.bmp", 500'000, true);
    }
  }
}

void testNativePauseKeepsPcmAndScheduleOnTheGeneratedTimeline(
    bool queuedOutput, audio::Bus rampBus) {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  auto &audio = jukebox.audioRuntime();
  const path_t rampPath = PATH("pause-timeline-ramp");
  const path_t pulsePath = PATH("pause-timeline-pulse");
  std::vector<short> ramp(44100);
  for (size_t frame = 0; frame < ramp.size(); ++frame) {
    ramp[frame] = static_cast<short>(frame % 16000);
  }
  require(audio.loadGeneratedSound(rampPath, std::move(ramp), 1, 44100) &&
              audio.loadGeneratedSound(pulsePath, {16000}, 1, 44100),
          "native pause fixture loads a PCM ramp and a scheduled pulse");
  require(jukebox.play(0).success &&
              (rampBus == audio::Bus::Keysound
                   ? audio.playSound(rampPath, rampBus)
                   : audio.scheduleSound(rampPath, rampBus, 0)) &&
              audio.scheduleSound(pulsePath, audio::Bus::Bgm, 35'000),
          "native pause fixture starts its production Jukebox schedule");

  const auto firstDac = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count() +
      (queuedOutput ? 1'000'000 : -1'000'000);
  std::array<short, 441 * 2> output{};
  const auto renderAt = [&](long long dac) {
    control->timingCallback({.outputSteadyMicros = dac,
                            .outputTimestampKnown = true}, control->timingUserData);
    control->renderCallback(output.data(), 441, 2, control->renderUserData);
  };
  for (int buffer = 0; buffer < 3; ++buffer) {
    renderAt(firstDac + buffer * 10'000);
  }

  for (int cycle = 0; cycle < 3; ++cycle) {
    jukebox.pause();
    const auto paused = jukebox.getTimeMicros();
    jukebox.pause();
    renderAt(firstDac + 100'000 + cycle * 100'000);
    require(jukebox.getTimeMicros() == paused &&
                std::all_of(output.begin(), output.end(), [](short value) { return value == 0; }),
            "paused callbacks preserve the frozen position and do not advance BGM");
    jukebox.resume();
    jukebox.resume();
    const auto resumedDac = firstDac + 150'000 + cycle * 100'000;
    renderAt(resumedDac);
    const auto expectedChart = 30'000 + cycle * 10'000;
    require(audio.songTimeMicrosAtSteadyMicros(resumedDac) == expectedChart,
            "resume preserves the generated chart position instead of relabeling advanced PCM");
    // Source frames 1323, 1764, 2205, with the mixer's 0.9 headroom.
    constexpr std::array expectedSamples{1190, 1587, 1984};
    require(std::abs(static_cast<int>(output[0]) - expectedSamples[cycle]) <= 1,
            "resumed PCM continues at the frame named by the native presentation clock");
    if (cycle == 0) {
      require(output[220 * 2] < 2000 && output[221 * 2] > 15000 &&
                  output[222 * 2] < 2000,
              "the 35 ms scheduled pulse stays aligned with the continuing BGM after pause");
    }
    require(audio.songTimeMicrosAtSteadyMicros(firstDac + 5'000) == 5'000,
            "ordinary pause preserves valid presentation history for queued audio");
  }
  jukebox.pause();
  require(jukebox.seek(2'000'000).success && jukebox.getTimeMicros() == 2'000'000,
          "an explicit paused seek replaces the old frozen position");
}

void testSeekPreservesContinuousPhase() {
  TemporaryArchivedVisualFixture directory;
  struct Case {
    int sourceRate, speed;
    long long trigger;
    bool layers, continued;
    int frameLimit = 0;
    bool bounded = false;
    audio::PlaybackMode mode = audio::PlaybackMode::PitchShift;
  };
  const std::array cases{
      Case{44100, 125, 1'000'000, false, false},
      Case{44100, 195, 1'000'020, false, false, 14},
      Case{44100, 125, 1'000'020, true, false},
      Case{48000, 195, 1'000'020, true, true, 0, true},
      Case{32000, 150, 1'000'020, true, true},
      Case{44100, 50, 1'002'500, false, true},
      Case{44100, 100, 1'005'000, false, false},
      Case{48000, 200, 1'010'000, true, true},
      Case{48000, 135, 1'000'020, true, true, 0, false, audio::PlaybackMode::TimeStretch},
      Case{44100, 75, 1'002'500, false, true, 0, false, audio::PlaybackMode::TimeStretch}};
  int index = 0;
  for (const auto &c : cases) {
    BmsonPhaseFixture fixture(directory.directory / std::to_string(index++), c.sourceRate,
                              c.trigger, c.frameLimit ? 0 : 1'600'058, c.layers, c.layers, c.continued, c.frameLimit, c.bounded);
    const auto continuous = fixture.continuous(
        c.speed, BmsonPhaseFixture::frameAt(3'200'000, c.speed), 193, c.mode);
    Stopwatch stopwatch;
    auto control = std::make_shared<BackendControl>();
    Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
    std::atomic_bool cancelled{false};
    require(jukebox.loadChartPreservingDevice(*fixture.chart, false, cancelled).success,
            "phase seek loads parsed bmson resources");
    require(jukebox.stop().success, "phase seek drains before rate selection");
    std::string error;
    require(jukebox.setPlaybackRate({.percent = c.speed, .mode = c.mode}, error), "phase seek selects rate");
    jukebox.schedule(*fixture.chart, false, cancelled);
    jukebox.appendScheduledAudioEvents(fixture.schedule);
    require(jukebox.play(0).success, "phase seek starts production playback");
    const auto compare = [&](long long origin, std::size_t frames) {
      int maximum = 0;
      std::array<short, 257 * 2> output{};
      for (std::size_t offset = 0; offset < frames; offset += 257) {
        const auto count = std::min<std::size_t>(257, frames - offset);
        control->renderCallback(output.data(), count, 2, control->renderUserData);
        for (std::size_t i = 0; i < count; ++i) {
          const auto frame = origin + static_cast<long long>(offset + i);
          const int expected = frame < 0 || frame >= continuous.size() ? 0 :
              static_cast<int>(continuous[frame] * 32767);
          maximum = std::max(maximum, std::abs(expected - output[i * 2]));
        }
      }
      return maximum;
    };
    require(compare(0, continuous.size()) <= 1,
            "actual Jukebox callbacks preserve uninterrupted production mixer phase");
    std::vector<long long> origins{-20, 999'980, 1'500'020, 1'600'043, 1'600'058,
                                  1'700'100, 1'800'130, 2'350'020};
    const auto last = std::find_if(continuous.rbegin(), continuous.rend(),
                                    [](float value) { return std::abs(value) > 0.0001F; });
    if (last != continuous.rend()) {
      const auto lastFrame = continuous.size() - 1 - std::distance(continuous.rbegin(), last);
      origins.push_back(std::llround(static_cast<long double>(lastFrame) * 1'000'000 * c.speed /
                                     (44100 * 100)));
    }
    for (const auto originTime : origins) {
      require(jukebox.seek(originTime).success, "phase seek restores production voices");
      const auto origin = BmsonPhaseFixture::frameAt(originTime, c.speed);
      const auto frames = originTime < 0 ? BmsonPhaseFixture::frameAt(1'100'000, c.speed) : 512;
      const auto maximum = compare(origin, frames);
      if (maximum > 1) std::cerr << "actual Jukebox source=" << c.sourceRate << " rate=" << c.speed
          << " trigger=" << c.trigger << " origin=" << originTime << " maxPCM=" << maximum << '\n';
      require(maximum <= 1, "actual Jukebox seek preserves uninterrupted mixer phase");
    }
  }
}

void testLayeredSeekAfterOutputRateChanges() {
  TemporaryArchivedVisualFixture directory;
  struct Case { int sourceRate, sourceFrames, frames44100, frames48000; };
  // Rounding the old group length instead of using the newly prepared layers
  // undercounts the first case and overcounts the second at 48 kHz.
  for (const auto c : {Case{44100, 44101, 44101, 48002},
                       Case{48000, 48006, 44106, 48006}}) {
    BmsonPhaseFixture fixture(directory.directory / std::to_string(c.sourceRate),
        c.sourceRate, 1'000'000, 0, true, true, false, c.sourceFrames);
    for (const int speed : {100, 125, 195}) {
      Stopwatch stopwatch;
      auto control = std::make_shared<BackendControl>();
      Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
      std::atomic_bool cancelled{false};
      require(jukebox.loadChartPreservingDevice(*fixture.chart, false, cancelled).success,
              "layered rate-change fixture loads at 44.1 kHz");
      for (const unsigned rate : {48000U, 44100U, 48000U, 44100U}) {
        require(jukebox.stop().success, "layered rate change drains playback");
        std::string error;
        require(jukebox.audioRuntime().restart(
            {.deviceId = rate == 44100 ? "default" : "usb", .sampleRate = rate,
             .bufferFrames = rate == 44100 ? 128U : 64U}, error),
            "layered fixture changes output device rate");
        require(jukebox.stop().success &&
                    jukebox.setPlaybackRate({.percent = speed}, error),
                "layered fixture selects pitch-shift speed");
        jukebox.schedule(*fixture.chart, false, cancelled);
        jukebox.appendScheduledAudioEvents(fixture.schedule);
        require(jukebox.play(0).success, "layered rate-change playback starts");
        const auto frameAt = [&](long long time) {
          return std::llround(static_cast<long double>(time) * rate * 100 /
                              (1'000'000LL * speed));
        };
        const auto preparedFrames = rate == 44100 ? c.frames44100 : c.frames48000;
        const auto lastFrame = frameAt(1'000'000) +
            (preparedFrames * 100 + speed - 1) / speed - 1;
        std::vector<short> continuous((lastFrame + 1024) * 2);
        std::optional<std::size_t> groupFrames;
        for (std::size_t offset = 0; offset < continuous.size() / 2; offset += 257) {
          const auto count = std::min<std::size_t>(257, continuous.size() / 2 - offset);
          control->renderCallback(continuous.data() + offset * 2, count, 2,
                                   control->renderUserData);
          const auto &state = *static_cast<UserData *>(control->renderUserData)->callbackState;
          if (!groupFrames && state.playingSoundCount && state.playingSounds[0].groupOwner)
            groupFrames = state.playingSounds[0].groupOwner->outputFrameCount;
        }
        require(continuous[lastFrame * 2] != 0 && continuous[(lastFrame + 1) * 2] == 0,
                "uninterrupted layered playback reaches its last prepared sample");
        std::vector<long long> origins{1'300'000, 1'550'000, 1'750'000, 1'850'000};
        for (const auto frame : {lastFrame - 1, lastFrame, lastFrame + 1})
          origins.push_back(std::llround(static_cast<long double>(frame) * 1'000'000 * speed /
                                        (rate * 100LL)));
        for (const auto origin : origins) {
          require(jukebox.seek(origin).success, "layered rate-change seek restores voices");
          std::array<short, 32 * 2> output{};
          control->renderCallback(output.data(), 32, 2, control->renderUserData);
          const auto first = frameAt(origin) * 2;
          require(std::equal(output.begin(), output.end(), continuous.begin() + first),
                  "layered seek after rate switches preserves gains, phase and the final audible frame");
        }
        require(groupFrames == preparedFrames,
                "group duration follows prepared layers without rounding drift or a phantom tail");
      }
    }
  }
}

void testSeekRestoresAdjacentHcnVoices() {
  TemporaryArchivedVisualFixture fixture;
  for (bool nextHcn : {false, true}) for (bool rawBoundary : {false, true}) {
    auto chart = bmsonAdjacentHcnFixture(nextHcn);
    chart->Meta.Folder = fixture.directory;
    for (const auto [name, sample] : {std::pair{"head.wav", 1000}, {"next.wav", 200}, {"tail.wav", 50}}) {
      std::ofstream stream(fixture.directory / name, std::ios::binary);
      stream << shortWave(3 * 44100, sample);
    }
    Stopwatch stopwatch;
    auto control = std::make_shared<BackendControl>();
    Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
    std::atomic_bool cancelled{false};
    require(jukebox.loadChartPreservingDevice(*chart, false, cancelled).success,
            "adjacent HCN seek loads parsed slice resources");
    const auto definition = gameplay::buildGameplayDefinition(*chart, 0);
    std::vector<ReplayEvent> events{
        ReplayEvent{.action = ReplayEventAction::Press, .lane = 0, .noteTimeMicros = 1'000'000,
                    .songTimeMicros = 1'000'000, .judgement = PGreat, .audioLanePressed = true},
        ReplayEvent{.action = ReplayEventAction::Release, .lane = 0, .noteTimeMicros = 2'000'000,
                    .songTimeMicros = 1'200'000, .judgement = Poor, .audioLanePressed = false},
        ReplayEvent{.action = ReplayEventAction::Press, .lane = 0, .noteTimeMicros = 2'100'000,
                    .songTimeMicros = 1'990'000, .judgement = Bad, .audioLanePressed = true},
        ReplayEvent{.action = ReplayEventAction::Release, .lane = 0,
                    .noteTimeMicros = nextHcn ? 2'600'000 : -1, .songTimeMicros = 1'995'000,
                    .judgement = nextHcn ? Poor : None, .audioLanePressed = false}};
    std::vector<ReplayAudioUpdate> audioUpdates;
    if (rawBoundary) {
      events[0].songTimeMicros = 900'000;
      events[1].songTimeMicros = 920'000;
      events.insert(events.begin() + 2, {
          ReplayEvent{.action = ReplayEventAction::Press, .lane = 0, .noteTimeMicros = 1'000'000,
                      .songTimeMicros = 950'000, .judgement = Kpoor, .audioLanePressed = true},
          ReplayEvent{.action = ReplayEventAction::Release, .lane = 0,
                      .songTimeMicros = 980'000, .audioLanePressed = false}});
      audioUpdates = {{.beforeEventIndex = 4, .songTimeMicros = 1'010'000,
                                .lane = 0, .headTimeMicros = 1'000'000, .gain = 0}};
      require(jukebox.stop().success, "drain before selecting the raw boundary playback rate");
      std::string error;
      require(jukebox.setPlaybackRate({.percent = 125}, error), "raw boundary seek uses altered playback rate");
    }
    jukebox.schedule(*chart, false, cancelled);
    jukebox.appendScheduledAudioEvents(buildReplayKeysoundSchedule(
        definition, events, 0, std::nullopt, std::nullopt, GameplayRuleset::LR2, audioUpdates));
    require(jukebox.play(1'500'000).success, "start inside muted first HCN");
    for (const auto [time, expected] : std::array<std::pair<long long, int>, 3>{{
             {rawBoundary ? 1'050'000 : 1'500'000, 0}, {1'992'000, 1080}, {1'997'000, nextHcn ? 45 : 180}}}) {
      require(jukebox.seek(time).success, "seek across adjacent judged press and lift");
      std::array<short, 128> output{};
      control->renderCallback(output.data(), 64, 2, control->renderUserData);
      require(std::abs(output[0] - expected) <= 2 && output[0] == output[1],
              "seek restores both independently owned voices and later resolved release gain");
    }
    require(jukebox.stop().success, "adjacent HCN seek stops");
  }
}

void testSeekRestoresPreviewVoiceGainAndCursor() {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  std::vector<short> pcm(3 * 44100, 1000);
  std::fill(pcm.begin() + 44100, pcm.end(), 3000);
  require(jukebox.loadGeneratedKeySound(8, PATH("missed-hcn-preview"),
      std::move(pcm), 1, 44100), "load long preview head");
  bms_parser::Chart chart;
  std::atomic_bool cancelled{false};
  jukebox.schedule(chart, false, cancelled);
  const std::array events{
      ScheduledAudioEvent{.timeMicros = 500'000, .wav = 8, .bus = audio::Bus::Keysound, .voiceId = 11},
      ScheduledAudioEvent{.timeMicros = 1'300'000, .wav = 8, .bus = audio::Bus::Keysound,
                          .voiceId = 11, .setVoiceGain = true, .gain = 0},
      ScheduledAudioEvent{.timeMicros = 1'600'000, .wav = 8, .bus = audio::Bus::Keysound,
                          .voiceId = 11, .setVoiceGain = true, .gain = 1},
      ScheduledAudioEvent{.timeMicros = 1'700'000, .wav = 8, .bus = audio::Bus::Keysound,
                          .voiceId = 11, .setVoiceGain = true, .gain = 0}};
  jukebox.appendScheduledAudioEvents(events);
  require(jukebox.play(1'400'000).success, "start inside muted preview");
  for (const auto &[time, expected] : std::array<std::pair<long long, int>, 3>{{
           {1'400'000, 0}, {1'650'000, 2700}, {1'750'000, 0}}}) {
    require(jukebox.seek(time).success, "seek across missed-preview voice controls");
    std::array<short, 128> output{};
    control->renderCallback(output.data(), 64, 2, control->renderUserData);
    require(std::abs(output[0] - expected) <= 2 && output[0] == output[1],
            "live seek restores mute/restore gain and original source position");
    const auto &state = *static_cast<UserData *>(control->renderUserData)->callbackState;
    require(state.playingSoundCount == 1 && state.playingSounds[0].voiceId == 11,
            "seek retains exactly one owned preview voice including while muted");
  }
  require(jukebox.stop().success, "seek fixture stops");
}

void testGeneratedKeysoundUsesChartSchedulingMode() {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  require(jukebox.loadGeneratedKeySound(0, PATH("generated-chart-note"), {16000}, 1, 44100),
          "generated keysound is registered for chart playback");
  bms_parser::Chart chart;
  auto *measure = new bms_parser::Measure;
  auto *timeline = new bms_parser::TimeLine(8, false);
  timeline->Timing = 10'000;
  timeline->SetNote(0, new bms_parser::Note(0));
  measure->TimeLines.push_back(timeline);
  chart.Measures.push_back(measure);
  std::atomic_bool cancelled{false};
  for (const bool autoTimed : {false, true}) {
    jukebox.schedule(chart, autoTimed, cancelled);
    require(jukebox.play().success, "generated chart schedule starts");
    std::array<short, 882 * 2> output{};
    control->renderCallback(output.data(), 882, 2, control->renderUserData);
    const auto first = std::ranges::find_if(output, [](short value) { return value != 0; });
    require(autoTimed ? first != output.end() && (first - output.begin()) / 2 == 441
                      : first == output.end(),
            "auto timed notes sound at their chart time; input mode remains silent until input");
    if (!autoTimed) {
      jukebox.playKeySound(0);
      control->renderCallback(output.data(), 882, 2, control->renderUserData);
      require(std::ranges::any_of(output, [](short value) { return value != 0; }),
              "input mode plays the same registered generated keysound on demand");
    }
    require(jukebox.stop().success, "generated keysound mode switch drains playback");
  }
}

void testRateScaledSnapshotRestoresBgaTimeline() {
  const std::filesystem::path imageFolder =
      std::filesystem::path(ASOBMASHOW_SOURCE_DIR) / "SDL" / "test";
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  bms_parser::Chart chart;
  populateVisualChart(chart, false, imageFolder, "sample.bmp", 750'000);
  std::atomic_bool cancelled = false;
  jukebox.loadVisuals(chart, cancelled);
  require(jukebox.stop().success,
          "scaled BGA fixture drains before rate mutation");

  std::string error;
  require(jukebox.setPlaybackRate({.percent = 200}, error),
          "scaled BGA fixture selects 200 percent pitch shift");
  require(jukebox.play(0).success,
          "scaled BGA fixture starts from chart time zero");
  require(!jukebox.hasActiveVisuals(),
          "the future BGA is inactive at chart time zero");
  require(control->renderCallback != nullptr &&
              control->renderUserData != nullptr && control->timingCallback != nullptr,
          "Jukebox backend exposes the production render callback");

  // Model a completed native output interval. No zero-frame callback is needed
  // to move the presentation anchor to the end of the rendered half-second.
  const auto wallNow = std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  control->timingCallback({.outputSteadyMicros = wallNow - 1'000'000,
                          .outputTimestampKnown = true}, control->timingUserData);
  std::vector<std::int16_t> output(22'050 * 2);
  control->renderCallback(output.data(), 22'050, 2, control->renderUserData);
  jukebox.pause();
  require(jukebox.getTimeMicros() == 1'000'000,
          "half a real second publishes one chart second at 200 percent");

  const audio::PlaybackSnapshot snapshot = jukebox.suspendAndDrain();
  require(snapshot.rate == audio::PlaybackRate{.percent = 200} &&
              snapshot.positionMicros == 1'000'000 && snapshot.paused,
          "snapshot retains scaled chart position, rate, and paused state");
  jukebox.seekVisualsToSongTime(0);
  require(!jukebox.hasActiveVisuals(),
          "test reset clears the future BGA before restoration");
  require(jukebox.restorePlayback(snapshot, error),
          "scaled snapshot restores through the production Jukebox");
  require(jukebox.hasActiveVisuals(),
          "restoration applies the scaled chart position to the BGA timeline");
  require(jukebox.playbackRate() == audio::PlaybackRate{.percent = 200} &&
              jukebox.getTimeMicros() == 1'000'000 && jukebox.isPaused(),
          "restoration retains rate, exact position, and paused state");
}

void testNegativeCountInKeepsBgaAtPreChartState() {
  const std::filesystem::path imageFolder =
      std::filesystem::path(ASOBMASHOW_SOURCE_DIR) / "SDL" / "test";
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  bms_parser::Chart chart;
  populateVisualChart(chart, false, imageFolder, "sample.bmp");
  std::atomic_bool cancelled = false;
  jukebox.loadVisuals(chart, cancelled);

  require(jukebox.play(-2'000'000).success,
          "negative count-in starts the production Jukebox");
  require(!jukebox.hasActiveVisuals(),
          "time-zero BGA remains inactive when negative count-in starts");
  jukebox.seekVisualsToSongTime(-1'000'000);
  require(!jukebox.hasActiveVisuals(),
          "negative visual resync retains the pre-chart BGA state");
  jukebox.seekVisualsToSongTime(0);
  require(jukebox.hasActiveVisuals(),
          "time-zero BGA activates when the chart timeline begins");
}

void appendPoorBgaSequence(bms_parser::Chart &chart, long long timingMicros,
                           std::vector<int> frames) {
  auto *measure = new bms_parser::Measure();
  auto *timeline = new bms_parser::TimeLine(1, false);
  timeline->Timing = timingMicros;
  timeline->BgaPoor =
      bms_parser::BgaPoorSequence{.Frames = std::move(frames)};
  measure->TimeLines.push_back(timeline);
  chart.Measures.push_back(measure);
}

void testPoorBgaSchedulePreservesRawSequencesAndResources() {
  bms_parser::Chart chart;
  chart.ReferencedBmpTable.emplace(17, "sample.bmp");
  appendPoorBgaSequence(chart, 1'000, {17, bms_parser::BgaSequenceBlank,
                                       17, bms_parser::BgaSequenceBlank});
  appendPoorBgaSequence(chart, 3'000, {});

  const auto schedule = BuildBgaPoorSequenceSchedule(chart);
  require(schedule.size() == 2,
          "each authored channel-06 measure sequence has one schedule entry");
  require(schedule[0].startMicros == 1'000 &&
              schedule[0].frames ==
                  std::vector<int>{17, bms_parser::BgaSequenceBlank, 17,
                                   bms_parser::BgaSequenceBlank},
          "poor-BGA scheduling retains every authored frame including blanks");
  require(schedule[1].startMicros == 3'000 && schedule[1].frames.empty(),
          "poor-BGA scheduling retains an empty authored sequence");

  chart.Meta.Folder =
      std::filesystem::path(ASOBMASHOW_SOURCE_DIR) / "SDL" / "test";
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  std::atomic_bool cancelled = false;
  jukebox.loadVisuals(chart, cancelled);
  require(jukebox.hasLoadedResources(),
          "Jukebox preloads a visual referenced only by channel 06");
  require(jukebox.poorBgaSequenceSchedule() == schedule,
          "Jukebox retains the raw poor-BGA schedule without rendering it");
}

void testPoorBgaScheduleSelectsLatestAndRecomputesOnSeek() {
  bms_parser::Chart chart;
  appendPoorBgaSequence(chart, 0, {1});
  appendPoorBgaSequence(chart, 100, {2});
  appendPoorBgaSequence(chart, 250, {3});
  const auto schedule = BuildBgaPoorSequenceSchedule(chart);

  require(!SelectBgaPoorSequenceIndexAt(schedule, -1).has_value(),
          "no poor-BGA sequence is selected before its first start");
  require(SelectBgaPoorSequenceIndexAt(schedule, 0) == 0 &&
              SelectBgaPoorSequenceIndexAt(schedule, 249) == 1,
          "the latest poor-BGA sequence at or before the BGA clock is active");
  require(NextBgaPoorSequenceStartAfter(schedule, 0) == 100 &&
              NextBgaPoorSequenceStartAfter(schedule, 100) == 250,
          "the next poor-BGA sequence boundary is strictly after the clock");
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  std::atomic_bool cancelled = false;
  jukebox.loadVisuals(chart, cancelled);
  require(jukebox.poorBgaSequenceIndexAt(260) == 2 &&
              jukebox.poorBgaSequenceIndexAt(50) == 0,
          "backward seek recomputes the poor-BGA sequence from the immutable schedule");
}

void testSchedulerPreparationFailureLeavesPlaybackStoppedAndRetryable() {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  const auto startsBefore = control->startCalls;
  bool threw = false;
  {
    test_support::FailNextAllocation fail;
    try {
      (void)jukebox.play();
    } catch (const std::bad_alloc &) {
      threw = true;
    }
  }
  require(threw, "scheduler preparation must exercise allocation failure");
  require(control->startCalls == startsBefore && !control->running &&
              !stopwatch.isRunning(),
          "failed scheduler preparation must precede backend playback");
  const auto snapshot = jukebox.suspendAndDrain();
  require(snapshot.valid && !snapshot.active,
          "failed scheduler preparation leaves an inactive session");
  require(jukebox.play().success, "scheduler preparation can be retried");
  require(jukebox.stop().success, "retried scheduler can stop and join");
}

void testSchedulerStartupFailureDoesNotLeaveAudioPlaying() {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  std::optional<test_support::FailNextAllocation> allocationFailure;
  control->failAfterStart = &allocationFailure;
  bool allocationThrew = false;
  bool started = false;
  try {
    started = jukebox.play().success;
  } catch (const std::bad_alloc &) {
    allocationThrew = true;
  }
  control->failAfterStart = nullptr;
  allocationFailure.reset();

  const bool audioWasRunning = control->running;
  const bool clockWasRunning = stopwatch.isRunning();
  const auto snapshot = jukebox.suspendAndDrain();
  require(snapshot.valid, "startup probe must drain before checking its result");
  if (allocationThrew) {
    require(!audioWasRunning && !clockWasRunning && !snapshot.active,
            "failed scheduler startup must not leave audio or playback active");
  } else {
    require(started && audioWasRunning && clockWasRunning && snapshot.active,
            "prepared scheduler resources allow playback to start normally");
  }
}

void testPausedSchedulerSleepsAndWakesForResumeAndStop() {
  Stopwatch stopwatch;
  auto control = std::make_shared<BackendControl>();
  Jukebox jukebox(&stopwatch, std::make_unique<TestFactory>(control));
  std::atomic<unsigned int> ticks = 0;
  jukebox.onTick([&ticks](long long) { ++ticks; });
  require(jukebox.play().success, "scheduler playback starts");
  jukebox.pause();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  const auto pausedTicks = ticks.load();
  const auto processCpuSeconds = [] {
#ifdef _WIN32
    FILETIME creation, exit, kernel, user;
    require(GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user),
            "process CPU time is available");
    const auto ticks = [](const FILETIME &time) {
      return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32) |
             time.dwLowDateTime;
    };
    return static_cast<double>(ticks(kernel) + ticks(user)) / 10'000'000.0;
#else
    return static_cast<double>(std::clock()) / CLOCKS_PER_SEC;
#endif
  };
  const auto cpuStart = processCpuSeconds();
  std::this_thread::sleep_for(std::chrono::milliseconds(400));
  const double cpuSeconds = processCpuSeconds() - cpuStart;
  std::cout << "paused scheduler CPU seconds: " << cpuSeconds << '\n';
  require(ticks.load() == pausedTicks, "paused scheduler does not tick");
  require(cpuSeconds < 0.2, "paused scheduler uses bounded CPU, not a busy loop");
  jukebox.resume();
  const auto resumeDeadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
  while (ticks.load() == pausedTicks &&
         std::chrono::steady_clock::now() < resumeDeadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  require(ticks.load() > pausedTicks, "resume promptly wakes the scheduler");
  jukebox.pause();
  const auto stopStart = std::chrono::steady_clock::now();
  require(jukebox.stop().success, "stopping a paused scheduler succeeds");
  require(std::chrono::steady_clock::now() - stopStart <
              std::chrono::milliseconds(150),
          "stop promptly wakes and joins the paused scheduler");
}


} // namespace

int main(int argc, char **argv) {
  bgfx::Init init;
  init.type = bgfx::RendererType::Noop;
  init.resolution.width = 64;
  init.resolution.height = 64;
  require(bgfx::init(init), "headless bgfx initializes for image resources");

  try {
    if (argc == 2 && std::string_view(argv[1]) == "--preview-cache") {
      testRegularChartReusesSoundsAndInvalidatesReplacement();
      for (const bool sevenZip : {false, true})
        testArchivedChartReusesSharedSoundsAndInvalidatesReplacement(sevenZip);
      rendering::UniformCache::getInstance().destroyAll();
      bgfx::shutdown();
      return 0;
    }
    testSeekPreservesContinuousPhase();
    testLayeredSeekAfterOutputRateChanges();
    if (argc == 2 && std::string_view(argv[1]) == "--phase") {
      rendering::UniformCache::getInstance().destroyAll();
      bgfx::shutdown();
      return 0;
    }
    testArchivedHandoffRejectsSourceChangeDuringPreparation();
    testGameplayArchiveBytesUseValidatedBatch();
    testClubBeatRetainsPcmUntilUnload();
    testGameplaySharesPreparedPcm();
    testBmsonReusesSlicesAndPreparesEveryMissingKeysound();
    testCancelledBmsonSlicesArePrunedOnNextChart();
    testBmsonGameplaySlicesAndVisualTransitions();
    testBmsonSharedBackgroundSliceBus();
    testPreviewGameplayPreparationRetainsVisuals();
    testUnicodeChartAssetReferences();
    if (argc == 2 && std::string_view(argv[1]) == "--unicode-assets") {
      rendering::UniformCache::getInstance().destroyAll();
      bgfx::shutdown();
      return 0;
    }
    for (const bool sevenZip : {false, true}) {
      for (const bool singleAsset : {false, true}) {
        testArchivedChartLoadsAudioAboveSchedulingBudget(sevenZip, singleAsset);
      }
    }
    testSchedulerPreparationFailureLeavesPlaybackStoppedAndRetryable();
    testSchedulerStartupFailureDoesNotLeaveAudioPlaying();
    testPausedSchedulerSleepsAndWakesForResumeAndStop();
    testManagerRestartAndRollbackRestoreProductionJukeboxVisuals();
    testVideoMaterializationCompletesBeforePlayback();
    testArchivedVisualsPreloadInOneArchiveBatch();
    testRegularChartReusesSoundsAndInvalidatesReplacement();
    for (const bool sevenZip : {false, true}) {
      testArchivedChartCombinesSoundAndVisualExtraction(sevenZip);
      testArchivedChartReusesSharedSoundsAndInvalidatesReplacement(sevenZip);
      for (const bool replaceFile : {false, true}) {
        testArchivedChartReloadsPreservedMetadataReplacement(sevenZip, replaceFile);
      }
    }
    for (const bool queuedOutput : {true, false}) {
      for (const auto bus : {audio::Bus::Bgm, audio::Bus::Keysound}) {
        testNativePauseKeepsPcmAndScheduleOnTheGeneratedTimeline(queuedOutput, bus);
      }
    }
    testSeekRestoresAdjacentHcnVoices();
    testSeekRestoresPreviewVoiceGainAndCursor();
    testGeneratedKeysoundUsesChartSchedulingMode();
    testRateScaledSnapshotRestoresBgaTimeline();
    testNegativeCountInKeepsBgaAtPreChartState();
    testPoorBgaSchedulePreservesRawSequencesAndResources();
    testPoorBgaScheduleSelectsLatestAndRecomputesOnSeek();
    rendering::UniformCache::getInstance().destroyAll();
    bgfx::shutdown();
    return 0;
  } catch (const std::exception &error) {
    rendering::UniformCache::getInstance().destroyAll();
    bgfx::shutdown();
    std::cerr << "jukebox_restore_tests: " << error.what() << '\n';
    return 1;
  }
}
