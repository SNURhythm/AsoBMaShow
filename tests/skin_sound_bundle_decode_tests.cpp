#include "audio/decoder.h"
#include "audio/PreviewAudioRead.h"
#include <SDL3/SDL_log.h>
#include "audio/AudioDecodeProfiling.h"
#include "audio/SoundFileIO.h"
#include "support/AllocationFailure.h"
#include "ArchiveFile.h"
#include "ArchiveRAII.h"
#include "RAII.h"
#include "Utils.h"

#include <archive_entry.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#ifdef __APPLE__
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef ASOBMASHOW_AUDIO_DECODE_BENCHMARK
#include "audio/DecodedAssetCache.h"
// The benchmark script compiles the actual pre-change decoder under these names.
bool benchmarkBaselineDecodeAudioToPCMBounded(
    const path_t &, std::vector<short> &, SF_INFO &, std::atomic<bool> &,
    AudioDecodeLimits, std::stop_token);
bool benchmarkBaselineDecodeAudioBytesToPCMBounded(
    const path_t &, const std::vector<unsigned char> &, std::vector<short> &,
    SF_INFO &, std::atomic<bool> &, std::size_t);
#endif

namespace {

int failures = 0;

void expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ++failures;
  }
}

class SoundSandbox {
public:
  SoundSandbox() {
    root_ = std::filesystem::temp_directory_path() /
            ("skin_sound_bundle_decode_tests_" +
             std::to_string(reinterpret_cast<std::uintptr_t>(this)));
    std::filesystem::create_directories(root_);
  }
  ~SoundSandbox() { std::filesystem::remove_all(root_); }
  SoundSandbox(const SoundSandbox &) = delete;
  SoundSandbox &operator=(const SoundSandbox &) = delete;

  std::filesystem::path copyBundledAudio() {
    const std::filesystem::path source =
        std::filesystem::path(ASOBMASHOW_SOURCE_DIR) / "assets" / "select.ogg";
    const auto destination = root_ / "select.ogg";
    std::ifstream input(source, std::ios::binary);
    expect(input.is_open(), "open the real assets/select.ogg fixture");
    std::ofstream output(destination, std::ios::binary);
    output << input.rdbuf();
    if (!output) {
      expect(false, "sandbox copies assets/select.ogg into the temp dir");
    }
    return destination;
  }

  [[nodiscard]] const std::filesystem::path &root() const { return root_; }

private:
  std::filesystem::path root_;
};

// Constant evaluation also catches overflow before an invalid seek is rejected.
static_assert([] {
  using asobmashow::audio::seekVirtualSoundFile;
  constexpr auto largest = std::numeric_limits<sf_count_t>::max();
  constexpr auto smallest = std::numeric_limits<sf_count_t>::min();
  sf_count_t position = 4;
  return seekVirtualSoundFile(position, 8, largest, SEEK_CUR) == -1 &&
         seekVirtualSoundFile(position, 8, largest, SEEK_END) == -1 &&
         seekVirtualSoundFile(position, 8, smallest, SEEK_CUR) == -1 &&
         position == 4 &&
         seekVirtualSoundFile(position, 8, 4, SEEK_CUR) == 8 &&
         seekVirtualSoundFile(position, 8, -8, SEEK_END) == 0;
}());

void testImaAdpcmFrameCountWidensBeforeMultiplication() {
  // Five million 256-byte mono IMA blocks contain 2,525,000,000 frames.
  // Virtual I/O exposes the length without allocating or scanning the payload.
  struct VirtualWave {
    std::array<unsigned char, 48> header{};
    sf_count_t position = 0;
    sf_count_t bytesRead = 0;
    static constexpr sf_count_t length() { return 1280000048; }
  } wave;
  auto put16 = [&](std::size_t offset, unsigned value) {
    for (unsigned i = 0; i < 2; ++i) wave.header[offset + i] = value >> (8 * i);
  };
  auto put32 = [&](std::size_t offset, unsigned value) {
    for (unsigned i = 0; i < 4; ++i) wave.header[offset + i] = value >> (8 * i);
  };
  std::memcpy(wave.header.data(), "RIFF", 4);
  put32(4, 1280000040);
  std::memcpy(wave.header.data() + 8, "WAVEfmt ", 8);
  put32(16, 20);
  put16(20, 0x11); // WAVE_FORMAT_IMA_ADPCM
  put16(22, 1);
  put32(24, 8000);
  put32(28, 4055);
  put16(32, 256);
  put16(34, 4);
  put16(36, 2);
  put16(38, 505);
  std::memcpy(wave.header.data() + 40, "data", 4);
  put32(44, 1280000000);
  SF_VIRTUAL_IO io{};
  io.get_filelen = [](void *) -> sf_count_t { return VirtualWave::length(); };
  io.seek = [](sf_count_t offset, int whence, void *data) -> sf_count_t {
    auto &file = *static_cast<VirtualWave *>(data);
    return asobmashow::audio::seekVirtualSoundFile(
        file.position, VirtualWave::length(), offset, whence);
  };
  io.read = [](void *output, sf_count_t count, void *data) -> sf_count_t {
    auto &file = *static_cast<VirtualWave *>(data);
    count = std::min(count, VirtualWave::length() - file.position);
    if (count <= 0) return 0;
    std::memset(output, 0, static_cast<std::size_t>(count));
    if (file.position < static_cast<sf_count_t>(file.header.size())) {
      const auto copied = std::min(count,
          static_cast<sf_count_t>(file.header.size()) - file.position);
      std::memcpy(output, file.header.data() + file.position,
                  static_cast<std::size_t>(copied));
    }
    file.position += count;
    file.bytesRead += count;
    return count;
  };
  io.tell = [](void *data) -> sf_count_t {
    return static_cast<VirtualWave *>(data)->position;
  };
  SF_INFO info{};
  SNDFILE *file = sf_open_virtual(&io, SFM_READ, &info, &wave);
  if (!file) std::cerr << "IMA open diagnostic: " << sf_strerror(nullptr) << '\n';
  expect(file != nullptr, "large virtual IMA WAV opens");
  if (file) {
    expect(info.frames == 2525000000LL,
           "IMA frame count remains correct above signed 32-bit range");
    sf_close(file);
  }
  expect(wave.bytesRead < 4096, "IMA metadata check reads bounded header data");
}

struct ReferencePcm {
  SF_INFO info{};
  sf_count_t framesRead = 0;
  std::vector<short> samples;
};

// Preserve the old one-shot decoder as an independent compatibility oracle.
ReferencePcm readOneShotPcm(const std::filesystem::path &path) {
  ReferencePcm result;
  auto file = asobmashow::audio::openSoundFileHandle(path, SFM_READ, result.info);
  expect(bool(file), "open the one-shot reference audio");
  if (!file) return result;
  const auto sampleCount = static_cast<std::size_t>(result.info.frames) *
                           result.info.channels;
  std::vector<double> decoded(sampleCount);
  result.framesRead = sf_readf_double(file.get(), decoded.data(), result.info.frames);
  expect(result.framesRead >= 0, "the one-shot reference read succeeds");
  result.samples.resize(sampleCount);
  std::transform(decoded.begin(), decoded.end(), result.samples.begin(),
      [](double value) {
        return static_cast<short>(std::clamp(value, -1.0, 1.0) * 32767);
      });
  if (result.framesRead >= 0 && result.framesRead < result.info.frames) {
    std::fill(result.samples.begin() + result.framesRead * result.info.channels,
              result.samples.end(), 0);
  }
  return result;
}

void compareFileAndMemoryDecode(const std::filesystem::path &path,
                               const ReferencePcm &reference) {
  std::ifstream input(path, std::ios::binary);
  const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)), {});
  for (bool fromMemory : {false, true}) {
    // Reuse a nonzero output to catch stale samples after a short final read.
    std::vector<short> pcm(reference.samples.size(), 1234);
    SF_INFO info{};
    std::atomic<bool> cancelled{false};
    const bool decoded = fromMemory
        ? decodeAudioBytesToPCM(fspath_to_path_t(path), bytes, pcm, info, cancelled)
        : decodeAudioToPCM(fspath_to_path_t(path), pcm, info, cancelled);
    expect(decoded, "file and memory decoding succeed");
    expect(info.frames == reference.info.frames &&
               info.channels == reference.info.channels &&
               info.samplerate == reference.info.samplerate &&
               info.format == reference.info.format,
           "chunked decoding preserves audio metadata");
    expect(pcm == reference.samples, "every PCM sample equals the one-shot decoder");
  }
}

bool writeAudioFixture(const std::filesystem::path &path, int format,
                       int channels, sf_count_t frames) {
  SF_INFO info{};
  info.samplerate = 44100;
  info.channels = channels;
  info.format = format;
  auto file = asobmashow::audio::openSoundFileHandle(path, SFM_WRITE, info);
  expect(bool(file), "create the encoded audio compatibility fixture");
  if (!file) return false;
  std::vector<double> samples(static_cast<std::size_t>(frames) * channels);
  for (std::size_t index = 0; index < samples.size(); ++index) {
    samples[index] = (static_cast<int>((index * 7919) % 65536) - 32768) / 32768.0;
  }
  if ((format & SF_FORMAT_SUBMASK) == SF_FORMAT_DOUBLE) {
    const std::array<double, 9> edges{-1.5, -1.0, -0.5, -0.00001, 0.0,
                                     0.00001, 0.5, 1.0, 1.5};
    for (std::size_t index = 0; index < samples.size(); index += 31) {
      samples[index] = edges[(index / 31) % edges.size()];
    }
  }
  expect(sf_writef_double(file.get(), samples.data(), frames) == frames,
         "write every fixture frame");
  return true;
}

void testKeysoundDecodeAvoidsRepeatedGrowth() {
  SoundSandbox sandbox;
  const auto path = sandbox.root() / "short-key.wav";
  for (const auto frames : {44100, 441000}) {
    if (!writeAudioFixture(path, SF_FORMAT_WAV | SF_FORMAT_PCM_16, 2, frames)) return;
    const auto reference = readOneShotPcm(path);
    std::atomic_bool cancelled{false};
    SF_INFO info{};
    std::vector<short> pcm;
    std::ifstream stream(path, std::ios::binary);
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)), {});
    std::size_t allocated = 0;
    {
      test_support::AllocationSizeObserver observer;
      expect(decodeAudioBytesToPCM(fspath_to_path_t(path), bytes, pcm, info, cancelled),
             "decode short ordinary keysound");
      allocated = observer.totalBytes();
    }
    expect(pcm == reference.samples, "single-reservation decoding preserves every sample");
    expect(allocated < pcm.size() * sizeof(short) + 4096,
           "small keysounds and physically bounded WAVs allocate PCM without growth copies");
  }
}

void testSkinDecodeUsesOutputRateBudget() {
  SoundSandbox sandbox;
  const auto path = sandbox.root() / "output-budget.wav";
  if (!writeAudioFixture(path, SF_FORMAT_WAV | SF_FORMAT_PCM_16, 2, 20000)) return;
  std::atomic_bool cancelled{false};
  SF_INFO info{};
  std::vector<short> pcm;
  expect(decodeSkinSoundBundleAware(fspath_to_path_t(path), pcm, info, cancelled,
             {.maximumOutputSamples = 20000, .outputSampleRate = 22050}),
         "downsampling admits native PCM larger than the retained output allowance");
  std::vector<short>().swap(pcm);
  expect(!decodeSkinSoundBundleAware(fspath_to_path_t(path), pcm, info, cancelled,
              {.maximumOutputSamples = 20, .outputSampleRate = 48000}) && pcm.capacity() <= 20,
         "insufficient output allowance stops native decoding before a full allocation");
  std::vector<short>().swap(pcm);
  expect(!decodeAudioToPCMBounded(fspath_to_path_t(path), pcm, info, cancelled,
              {.maximumOutputSamples = 0, .outputSampleRate = 44100}) && pcm.capacity() == 0,
         "exhausted output allowance cannot allocate native PCM");
}

void testChunkedDecodeMatchesOneShot() {
  SoundSandbox sandbox;
  for (const int channels : {1, 2, 3}) {
    for (const sf_count_t frames : {0, 1, 4095, 4096, 4097, 12305}) {
      const auto path = sandbox.root() / "boundary.wav";
      if (writeAudioFixture(path, SF_FORMAT_WAV | SF_FORMAT_PCM_16, channels, frames)) {
        compareFileAndMemoryDecode(path, readOneShotPcm(path));
      }
    }
  }
  struct FormatCase { const char *name; int format; int channels; };
  for (const auto &test : {
           FormatCase{"float.wav", SF_FORMAT_WAV | SF_FORMAT_DOUBLE, 3},
           FormatCase{"float32.wav", SF_FORMAT_WAV | SF_FORMAT_FLOAT, 2},
           FormatCase{"pcm8.wav", SF_FORMAT_WAV | SF_FORMAT_PCM_U8, 1},
           FormatCase{"pcm24.wav", SF_FORMAT_WAV | SF_FORMAT_PCM_24, 2},
           FormatCase{"pcm32.wav", SF_FORMAT_WAV | SF_FORMAT_PCM_32, 2},
           FormatCase{"big-endian.wav", SF_FORMAT_WAV | SF_FORMAT_PCM_16 | SF_ENDIAN_BIG, 2},
           FormatCase{"extended.wav", SF_FORMAT_WAVEX | SF_FORMAT_PCM_16, 3},
           FormatCase{"rf64.wav", SF_FORMAT_RF64 | SF_FORMAT_PCM_16, 2},
           FormatCase{"lossless.flac", SF_FORMAT_FLAC | SF_FORMAT_PCM_24, 2},
           FormatCase{"lossy.ogg", SF_FORMAT_OGG | SF_FORMAT_VORBIS, 2},
           FormatCase{"lossy.mp3", SF_FORMAT_MPEG | SF_FORMAT_MPEG_LAYER_III, 2}}) {
    const auto path = sandbox.root() / test.name;
    if (writeAudioFixture(path, test.format, test.channels, 12305)) {
      compareFileAndMemoryDecode(path, readOneShotPcm(path));
    }
  }
  const auto truncated = sandbox.root() / "truncated.flac";
  if (writeAudioFixture(truncated, SF_FORMAT_FLAC | SF_FORMAT_PCM_24, 2, 12305)) {
    std::filesystem::resize_file(truncated, std::filesystem::file_size(truncated) - 64);
    const auto reference = readOneShotPcm(truncated);
    expect(reference.framesRead > 4096 && reference.framesRead < reference.info.frames,
           "truncated FLAC exercises a short read after complete chunks");
    std::ifstream input(truncated, std::ios::binary);
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)), {});
    for (const bool fromMemory : {false, true}) {
      std::vector<short> pcm;
      SF_INFO info{};
      std::atomic<bool> cancelled{false};
      const bool decoded = fromMemory
          ? decodeAudioBytesToPCM(fspath_to_path_t(truncated), bytes, pcm, info, cancelled)
          : decodeAudioToPCM(fspath_to_path_t(truncated), pcm, info, cancelled);
      expect(decoded && info.frames == reference.framesRead &&
                 pcm.size() == static_cast<std::size_t>(reference.framesRead * info.channels) &&
                 std::equal(pcm.begin(), pcm.end(), reference.samples.begin()),
             "truncated audio plays the decoded prefix with its actual duration and no silent tail");
    }
  }
}

void testNonFiniteFloatSamples() {
  SoundSandbox sandbox;
  const auto path = sandbox.root() / "non-finite.wav";
  SF_INFO info{};
  info.samplerate = 44100;
  info.channels = 1;
  info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
  const auto infinity = std::numeric_limits<float>::infinity();
  const std::array samples{-0.5f, -infinity, std::numeric_limits<float>::quiet_NaN(),
                           infinity, 0.5f};
  {
    auto file = asobmashow::audio::openSoundFileHandle(path, SFM_WRITE, info);
    expect(file && sf_writef_float(file.get(), samples.data(), samples.size()) ==
                       static_cast<sf_count_t>(samples.size()),
           "write floating-point WAV with a NaN between clipped samples");
  }
  info.frames = samples.size();
  compareFileAndMemoryDecode(path, {info, info.frames, {-16383, -32767, 0, 32767, 16383}});
}

void testForgedFrameCountDoesNotAllocateDeclaredPcm() {
  SoundSandbox sandbox;
  const auto path = sandbox.root() / "forged.flac";
  if (!writeAudioFixture(path, SF_FORMAT_FLAC | SF_FORMAT_PCM_16, 1, 32)) return;
  const auto reference = readOneShotPcm(path);
  std::ifstream input(path, std::ios::binary);
  const std::string original((std::istreambuf_iterator<char>(input)), {});
  input.close();
  std::vector<unsigned char> bytes(original.begin(), original.end());
  expect(bytes.size() >= 42 && original.starts_with("fLaC"), "FLAC has a STREAMINFO header");
  if (bytes.size() < 42) return;
  // STREAMINFO packs total samples in the low 36 bits of bytes 18..25.
  // The actual payload still contains only 32 mono frames.
  std::uint64_t packed = 0;
  for (std::size_t index = 18; index < 26; ++index) packed = (packed << 8) | bytes[index];
  packed = (packed & ~((std::uint64_t{1} << 36) - 1)) | (std::uint64_t{1} << 31);
  for (std::size_t index = 26; index-- > 18;) {
    bytes[index] = static_cast<unsigned char>(packed);
    packed >>= 8;
  }
  {
    std::ofstream output(path, std::ios::binary);
    output.write(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  }
  SF_INFO advertised{};
  auto file = asobmashow::audio::openSoundFileHandle(path, SFM_READ, advertised);
  expect(file && advertised.frames == (sf_count_t{1} << 31),
         "real decoder accepts the forged multi-gigabyte PCM declaration");
  file.reset();
  const auto displayPath = fspath_to_path_t(path);
  for (const int source : {0, 1, 2}) {
    std::vector<short> pcm;
    SF_INFO info{};
    std::atomic<bool> cancelled{false};
    bool decoded = false, threw = false;
    std::size_t largest = 0;
    {
      test_support::AllocationSizeLimit limit(1024 * 1024);
      test_support::AllocationSizeObserver observer;
      try {
        decoded = source == 0 ? decodeAudioToPCM(displayPath, pcm, info, cancelled)
            : source == 1 ? decodeAudioBytesToPCM(displayPath, bytes, pcm, info, cancelled)
                          : decodeSkinSoundBundleAware(displayPath, pcm, info, cancelled, {});
      } catch (const std::bad_alloc &) {
        threw = true;
      }
      largest = observer.largest();
    }
    expect(!threw && largest <= 1024 * 1024,
           "file, memory and preview decoding allocate from produced audio, not forged frame count");
    expect(decoded && info.frames == 32 && pcm == reference.samples,
           "forged duration plays only the actual decoded samples");
  }
  for (const std::size_t limit : {31, 32, 64}) {
    std::vector<short> pcm;
    SF_INFO info{};
    std::atomic<bool> cancelled{false};
    const bool decoded = decodeAudioBytesToPCMBounded(
        displayPath, bytes, pcm, info, cancelled, limit);
    expect(limit >= 32 ? decoded && info.frames == 32 && pcm == reference.samples
                       : !decoded && pcm.empty(),
           "bounded decode limits actual samples, not a truncated file's claimed duration");
  }

}

// A direct PCM16 read must still reproduce the historical normalized-double
// conversion, including both extrema and the one-unit truncation toward zero.
void testPcm16DecodeWithoutFloatingScratch() {
  SoundSandbox sandbox;
  const auto path = sandbox.root() / "all-pcm16.wav";
  SF_INFO written{};
  written.samplerate = 44100;
  written.channels = 1;
  written.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
  std::vector<short> input(65536);
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = static_cast<short>(static_cast<int>(i) - 32768);
  {
    auto file = asobmashow::audio::openSoundFileHandle(path, SFM_WRITE, written);
    expect(file && sf_writef_short(file.get(), input.data(), input.size()) ==
                       static_cast<sf_count_t>(input.size()), "write every PCM16 value");
  }
  const auto reference = readOneShotPcm(path);
  compareFileAndMemoryDecode(path, reference);
  expect(reference.samples.front() == -32767 && reference.samples.back() == 32766 &&
             reference.samples[32767] == 0 && reference.samples[32769] == 0,
         "PCM16 extrema and near-zero values retain historical scaling");
  std::ifstream stream(path, std::ios::binary);
  const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)), {});
  std::vector<short> pcm(input.size());
  SF_INFO info{};
  std::atomic<bool> cancelled{false};
  std::size_t largest = 0;
  {
    test_support::AllocationSizeObserver observer;
    expect(decodeAudioBytesToPCM(fspath_to_path_t(path), bytes, pcm, info, cancelled),
           "decode PCM16 into a reserved output buffer");
    largest = observer.largest();
  }
  expect(pcm == reference.samples, "direct PCM16 matches every reference sample");
  expect(largest < 4096, "PCM16 decoding avoids a floating-point scratch block");
}

void testLongDecodeUsesBoundedScratch() {
  SoundSandbox sandbox;
  const auto path = sandbox.copyBundledAudio();
  const auto reference = readOneShotPcm(path);
  compareFileAndMemoryDecode(path, reference);
  // Reserve only the final PCM outside observation: a clip-sized floating-point
  // temporary would otherwise dwarf the intended bounded scratch allocation.
  std::vector<short> pcm(reference.samples.size());
  SF_INFO info{};
  std::atomic<bool> cancelled{false};
  std::size_t largestAllocation = 0;
  {
    test_support::AllocationSizeObserver observer;
    expect(decodeAudioToPCM(fspath_to_path_t(path), pcm, info, cancelled),
           "decode the complete 60-second track with allocation observation");
    largestAllocation = observer.largest();
  }
  expect(pcm == reference.samples, "bounded scratch preserves the long track sample-for-sample");
  expect(largestAllocation <= 16U * 1024U,
         "Vorbis decoding uses at most one float scratch block per channel");
  std::cout << "60-second mono decode largest scratch allocation: "
            << largestAllocation << " bytes\n";
}

#ifdef ASOBMASHOW_AUDIO_DECODE_BENCHMARK
int benchmarkDecodeFiles(int argc, char **argv) {
  if (argc < 3) return 2;
  constexpr std::size_t maximumSamples = 64U * 1024U * 1024U;
  for (int index = 2; index < argc; ++index) {
    const auto path = std::filesystem::path(argv[index]);
    const auto displayPath = fspath_to_path_t(path);
    std::ifstream input(path, std::ios::binary);
    const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(input)), {});
    std::atomic<bool> cancelled{false};
    SF_INFO referenceInfo{};
    std::vector<short> reference;
    if (!benchmarkBaselineDecodeAudioBytesToPCMBounded(
            displayPath, bytes, reference, referenceInfo, cancelled, maximumSamples)) return 1;
    std::cout << "AUDIO_INPUT case=" << index - 2
              << " extension=" << path.extension().string() << " encoded_bytes=" << bytes.size()
              << " frames=" << referenceInfo.frames << " channels=" << referenceInfo.channels
              << " sample_rate=" << referenceInfo.samplerate
              << " format=" << referenceInfo.format << '\n';
    SoundSandbox sandbox;
    const auto archivePath = sandbox.root() / "audio.zip";
    const auto innerPath = std::filesystem::path("sound" + path.extension().string());
    {
      UniqueResource<struct archive, archive_write_free> writer(archive_write_new());
      expect(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK, "benchmark ZIP format");
      expect(archive_write_open_filename(writer.get(), archivePath.string().c_str()) == ARCHIVE_OK,
             "benchmark ZIP open");
      UniqueResource<struct archive_entry, archive_entry_free> entry(archive_entry_new());
      archive_entry_set_pathname(entry.get(), innerPath.string().c_str());
      archive_entry_set_size(entry.get(), bytes.size());
      archive_entry_set_filetype(entry.get(), AE_IFREG);
      archive_entry_set_perm(entry.get(), 0600);
      expect(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK, "benchmark ZIP header");
      expect(archive_write_data(writer.get(), bytes.data(), bytes.size()) ==
                 static_cast<la_ssize_t>(bytes.size()), "benchmark ZIP payload");
      expect(archive_write_close(writer.get()) == ARCHIVE_OK, "benchmark ZIP close");
    }
    if (failures) return 1;
    const auto archivedPath = archive_file::makeVirtualPath(archivePath, innerPath);
    for (int source = 0; source < 3; ++source) {
      const bool fromMemory = source == 1;
      const auto inputPath = source == 2 ? fspath_to_path_t(archivedPath) : displayPath;
      // Warm both backends, then alternate their order for eight paired trials.
      for (int iteration = -1; iteration < 8; ++iteration) {
        for (int trial = 0; trial < 2; ++trial) {
          const bool baseline = (iteration + trial) % 2 == 0;
          SF_INFO info{};
          std::vector<short> pcm;
          bool decoded = false;
          std::size_t allocationCount = 0, allocationBytes = 0, largestAllocation = 0;
          double elapsedMs = 0;
          {
            test_support::AllocationSizeObserver observer;
            audio::decode_profiling::timings = {};
            const auto start = std::chrono::steady_clock::now();
            if (fromMemory) {
              const auto decode = baseline ? benchmarkBaselineDecodeAudioBytesToPCMBounded
                                           : decodeAudioBytesToPCMBounded;
              decoded = decode(displayPath, bytes, pcm, info, cancelled, maximumSamples);
            } else {
              const auto decode = baseline ? benchmarkBaselineDecodeAudioToPCMBounded
                                           : decodeAudioToPCMBounded;
              decoded = decode(inputPath, pcm, info, cancelled,
                               {.maximumPcmSamples = maximumSamples}, {});
            }
            elapsedMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - start).count();
            allocationCount = observer.count();
            allocationBytes = observer.totalBytes();
            largestAllocation = observer.largest();
          }
          expect(decoded && pcm == reference && info.frames == referenceInfo.frames &&
                     info.channels == referenceInfo.channels &&
                     info.samplerate == referenceInfo.samplerate && info.format == referenceInfo.format,
                 "benchmark decode exactly matches the pre-change PCM and metadata");
          if (failures) return 1;
          if (iteration < 0) continue;
          std::cout << "AUDIO case=" << index - 2 << " source=" << (source == 2 ? "archive" : fromMemory ? "memory" : "file")
                    << " backend=" << (baseline ? "baseline" : "current")
                    << " iteration=" << iteration << " ms=" << elapsedMs
                    << " allocations=" << allocationCount << " allocated_bytes=" << allocationBytes
                    << " largest_allocation=" << largestAllocation;
#ifdef ASOBMASHOW_AUDIO_DECODE_PROFILE
          if (!baseline) {
            const auto &timings = audio::decode_profiling::timings;
            std::cout << " input_ms=" << timings.input / 1e6
                      << " open_ms=" << timings.open / 1e6
                      << " read_ms=" << timings.read / 1e6
                      << " convert_ms=" << timings.convert / 1e6;
          }
#endif
          std::cout << '\n';
        }
      }
    }
    for (bool archived : {false, true}) {
      audio::DecodedAssetCache cache(maximumSamples * sizeof(short));
      for (int iteration = 0; iteration < 9; ++iteration) {
        const auto start = std::chrono::steady_clock::now();
        const auto sound = cache.Load(archived ? archivedPath : path, cancelled);
        const auto elapsedMs = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        expect(sound && std::equal(sound->pcm.begin(), sound->pcm.end(),
                                   reference.begin(), reference.end()), "cache PCM matches baseline");
        const auto stats = cache.GetStatistics();
        expect(stats.decoderOpens == 1 && stats.archiveReads == (archived ? 1 : 0),
               "cache reuse avoids repeated decoding and archive extraction");
        if (failures) return 1;
        std::cout << "CACHE case=" << index - 2 << " source=" << (archived ? "archive" : "file")
                  << " iteration=" << iteration << " ms=" << elapsedMs
                  << " decoder_opens=" << stats.decoderOpens
                  << " archive_reads=" << stats.archiveReads << '\n';
      }
    }
  }
  return 0;
}
#endif

void testBundleAwareDecodeProducesPcm(bool extensionFallback) {
  SoundSandbox sandbox;
  const auto audioPath = sandbox.copyBundledAudio();
  const auto requestedPath = extensionFallback ? sandbox.root() / "select.wav" : audioPath;
  expect(std::filesystem::file_size(audioPath) < 1024U * 1024U,
         "the bundled select Ogg stays below one MiB");
  std::vector<short> pcm;
  SF_INFO info{};
  std::atomic<bool> cancelled{false};
  const bool decoded = decodeSkinSoundBundleAware(
      fspath_to_path_t(requestedPath), pcm, info, cancelled, {});
  expect(decoded, extensionFallback
                      ? "the bundled select.wav hint resolves to the real select.ogg"
                      : "the bundle-aware skin-sound decode reads the real bundled Ogg");
  expect(pcm.size() == 2646000 && info.frames == 2646000,
         "the bundle-aware decode produces the complete 60-second select track");
  expect(info.channels == 1 && info.samplerate == 44100,
         "the bundle-aware decode preserves mono 44100 Hz select audio");
  expect((info.format & SF_FORMAT_TYPEMASK) == SF_FORMAT_OGG &&
             (info.format & SF_FORMAT_SUBMASK) == SF_FORMAT_VORBIS,
         "the bundled select track decodes as Ogg Vorbis");
  expect(!cancelled.load(), "an uncancelled decode stays uncancelled");
}

void testPreviewExtensionFallback(bool archived, bool bundleAware) {
  SoundSandbox sandbox;
  const auto storedPath = sandbox.root() / "preview.ogg";
  SF_INFO writtenInfo{};
  writtenInfo.samplerate = 44100;
  writtenInfo.channels = 1;
  writtenInfo.format = SF_FORMAT_OGG | SF_FORMAT_VORBIS;
  auto *sound = sf_open(storedPath.string().c_str(), SFM_WRITE, &writtenInfo);
  expect(sound != nullptr, "create a real Ogg preview fixture");
  if (!sound) return;
  std::array<short, 1024> samples;
  samples.fill(4000);
  expect(sf_write_short(sound, samples.data(), samples.size()) == samples.size(),
         "write the complete Ogg preview fixture");
  expect(sf_close(sound) == 0, "close the Ogg preview fixture");
  auto requestedPath = sandbox.root() / "preview.wav";
  if (archived) {
    const auto archivePath = sandbox.root() / "chart.zip";
    std::ifstream input(storedPath, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(input)), {});
    auto writer = makeArchiveWriteHandle();
    expect(archive_write_set_format_zip(writer.get()) == ARCHIVE_OK,
           "choose ZIP format for preview fixture");
    expect(archive_write_open_filename(writer.get(), archivePath.string().c_str()) == ARCHIVE_OK,
           "open preview ZIP fixture");
    auto entry = std::unique_ptr<archive_entry, decltype(&archive_entry_free)>(
        archive_entry_new(), archive_entry_free);
    archive_entry_set_pathname(entry.get(), "preview.ogg");
    archive_entry_set_size(entry.get(), bytes.size());
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    expect(archive_write_header(writer.get(), entry.get()) == ARCHIVE_OK,
           "write preview ZIP entry header");
    expect(archive_write_data(writer.get(), bytes.data(), bytes.size()) == bytes.size(),
           "write preview ZIP entry data");
    expect(archive_write_close(writer.get()) == ARCHIVE_OK, "close preview ZIP fixture");
    requestedPath = archive_file::makeVirtualPath(archivePath, "preview.wav");
  }
  std::vector<short> pcm;
  SF_INFO info{};
  std::atomic<bool> cancelled{false};
  const auto decode = bundleAware ? decodeSkinSoundBundleAware : decodeAudioToPCMBounded;
  const bool decoded = decode(fspath_to_path_t(requestedPath), pcm, info,
                              cancelled, {}, {});
  expect(decoded, archived ? "archived preview.wav resolves to preview.ogg"
                           : "loose preview.wav resolves to preview.ogg");
  expect(pcm.size() == samples.size() && info.channels == 1 && info.samplerate == 44100,
         "preview extension fallback decodes the complete requested audio");
  for (const auto limits : {AudioDecodeLimits{.maximumEncodedBytes = 1},
                             AudioDecodeLimits{.maximumPcmSamples = 1}}) {
    pcm.clear();
    expect(!decode(fspath_to_path_t(requestedPath), pcm, info, cancelled, limits, {}),
           "preview extension fallback preserves encoded and decoded size limits");
    expect(pcm.empty(), "oversized fallback audio does not publish partial PCM");
  }
  std::stop_source stopped;
  stopped.request_stop();
  expect(!decode(fspath_to_path_t(requestedPath), pcm, info, cancelled, {}, stopped.get_token()),
         "a stopped preview does not decode an alternate extension");
  cancelled = true;
  expect(!decode(fspath_to_path_t(requestedPath), pcm, info, cancelled, {}, {}),
         "a cancelled preview does not decode an alternate extension");
  expect(pcm.empty(), "cancelled fallback audio does not publish PCM");
}

void testBundleAwareDecodeHonorsPcmBudget() {
  SoundSandbox sandbox;
  const auto audioPath = sandbox.copyBundledAudio();
  std::vector<short> pcm;
  SF_INFO info;
  std::atomic<bool> cancelled{false};
  const bool decoded = decodeSkinSoundBundleAware(
      fspath_to_path_t(audioPath), pcm, info, cancelled,
      {.maximumPcmSamples = 1});
  expect(!decoded,
         "a decode past the PCM sample budget is rejected before allocation");
  expect(pcm.empty(),
         "the rejected decode leaves no partial PCM behind");
}

void testBundleAwareDecodeRejectsOversizedEncodedFile() {
  SoundSandbox sandbox;
  const auto audioPath = sandbox.copyBundledAudio();
  std::vector<short> pcm;
  SF_INFO info;
  std::atomic<bool> cancelled{false};
  const bool decoded = decodeSkinSoundBundleAware(
      fspath_to_path_t(audioPath), pcm, info, cancelled,
      {.maximumEncodedBytes = 1});
  expect(!decoded,
         "an encoded file past the byte cap is rejected without allocation");
  expect(pcm.empty(), "the rejected encoded file leaves no partial PCM behind");
}

void testCancelledPreviewReadsAndCorruptInput() {
  for (const std::int64_t reported : {-1, 8 * 1024 * 1024}) {
    std::atomic_bool cancelled = false;
    int calls = 0;
    const auto bytes = audio::readPreviewBytes(reported, 8U * 1024U * 1024U, cancelled, {},
        [&](unsigned char *, std::size_t bytes) {
          ++calls;
          expect(bytes <= 64U * 1024U, "selection read must remain bounded");
          cancelled = true;
          return bytes;
        });
    expect(!bytes && calls == 1, "stop at the first read after a selection change");
  }
  SoundSandbox sandbox;
  const auto path = sandbox.root() / "invalid.wav";
  std::ofstream(path, std::ios::binary) << "not a sound";
  SDL_LogOutputFunction previous = nullptr;
  void *previousData = nullptr;
  SDL_GetLogOutputFunction(&previous, &previousData);
  int failuresLogged = 0;
  SDL_SetLogOutputFunction([](void *user, int, SDL_LogPriority, const char *message) {
    if (std::string_view(message).contains("Failed to open audio file"))
      ++*static_cast<int *>(user);
  }, &failuresLogged);
  ScopeExit restore([&] { SDL_SetLogOutputFunction(previous, previousData); });
  std::atomic_bool cancelled = false;
  std::vector<short> pcm;
  SF_INFO info{};
  expect(!decodeSkinSoundBundleAware(fspath_to_path_t(path), pcm, info, cancelled, {}) &&
             pcm.empty() && failuresLogged == 1,
         "corrupt preview bytes are not decoded repeatedly through filesystem fallbacks");
}

void testBundleAwareDecodeMissingFileFallsBackToRecordedFailure() {
  std::vector<short> pcm;
  SF_INFO info;
  std::atomic<bool> cancelled{false};
  const bool decoded = decodeSkinSoundBundleAware(
      PATH("/does/not/exist/missing.wav"), pcm, info, cancelled, {});
  expect(!decoded,
         "a missing absolute asset returns false (bundle read and sf_open "
         "both miss) without crashing");
}

void testBundleAwareDecodeBoundedEncodedFallback() {
  SoundSandbox sandbox;
  const auto audioPath = sandbox.copyBundledAudio();
  std::vector<short> pcm;
  SF_INFO info;
  std::atomic<bool> cancelled{false};
  const bool decoded = decodeSkinSoundBundleAware(
      fspath_to_path_t(audioPath), pcm, info, cancelled,
      {.maximumEncodedBytes = 4U * 1024U * 1024U,
       .maximumPcmSamples = 4U * 1024U * 1024U});
  expect(decoded && info.channels > 0 && info.samplerate > 0,
         "a bounded budget that fits the file still decodes through the "
         "bundle-aware path");
}

void testBundleAwareDecodeHonorsStopToken() {
  SoundSandbox sandbox;
  const auto audioPath = sandbox.copyBundledAudio();
  std::vector<short> pcm;
  SF_INFO info;
  std::atomic<bool> cancelled{false};
  std::stop_source source;
  source.request_stop();
  const bool decoded = decodeSkinSoundBundleAware(
      fspath_to_path_t(audioPath), pcm, info, cancelled, {},
      source.get_token());
  expect(!decoded,
         "a stop-requested bundle-aware decode returns no audio");
  expect(pcm.empty(),
         "the stopped bundle-aware decode leaves no PCM behind");
}

#ifdef __APPLE__
void testBundleOnlyPreviewExtensionFallback(const char *executable) {
  SoundSandbox sandbox;
  const auto bundle = sandbox.root() / "Preview.app" / "Contents";
  const auto binary = bundle / "MacOS" / "preview-test";
  const auto resources = bundle / "Resources" / "bundle-preview";
  std::filesystem::create_directories(binary.parent_path());
  std::filesystem::create_directories(resources);
  std::filesystem::copy_file(std::filesystem::absolute(executable), binary);
  std::filesystem::copy_file(sandbox.copyBundledAudio(), resources / "select.ogg");
  std::ofstream(bundle / "Info.plist") <<
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<plist version=\"1.0\"><dict>"
      "<key>CFBundleExecutable</key><string>preview-test</string>"
      "<key>CFBundleIdentifier</key><string>org.asobmashow.preview-test</string>"
      "<key>CFBundlePackageType</key><string>APPL</string>"
      "</dict></plist>";
  const auto child = fork();
  expect(child >= 0, "launch a decoder inside a real application bundle");
  if (child == 0) {
    execl(binary.c_str(), binary.c_str(), "--bundle-preview", nullptr);
    _exit(127);
  }
  if (child < 0) return;
  int status = 0;
  expect(waitpid(child, &status, 0) == child, "wait for bundled decoder regression");
  expect(WIFEXITED(status) && WEXITSTATUS(status) == 0,
         "bundle-only previews resolve alternate extensions outside the working directory");
}

int runBundleOnlyPreviewDecode() {
  const std::filesystem::path requested = "bundle-preview/select.wav";
  expect(!std::filesystem::exists(requested) &&
             !std::filesystem::exists("bundle-preview/select.ogg"),
         "the preview fixture is not visible through ordinary filesystem lookup");
  std::vector<short> pcm;
  SF_INFO info{};
  std::atomic<bool> cancelled{false};
  expect(decodeSkinSoundBundleAware(PATH("bundle-preview/select.ogg"), pcm, info, cancelled, {}),
         "the real SDL bundle reader can reach the exact Ogg fixture");
  expect(pcm.size() == 2646000 && info.channels == 1 && info.samplerate == 44100,
         "the exact bundled Ogg decodes the complete select track");
  const auto exactPcm = pcm;
  pcm.clear();
  expect(decodeSkinSoundBundleAware(fspath_to_path_t(requested), pcm, info, cancelled, {}),
         "the real SDL bundle reader resolves select.wav to bundled select.ogg");
  expect(!pcm.empty() && pcm == exactPcm,
         "bundle-only extension fallback publishes the same complete Ogg PCM");
  for (const auto limits : {AudioDecodeLimits{.maximumEncodedBytes = 1},
                           AudioDecodeLimits{.maximumPcmSamples = 1}}) {
    pcm.clear();
    expect(!decodeSkinSoundBundleAware(fspath_to_path_t(requested), pcm, info,
                                      cancelled, limits),
           "bundle-only Ogg fallback preserves encoded and decoded size limits");
    expect(pcm.empty(), "oversized bundled Ogg fallback does not publish partial PCM");
  }
  std::stop_source stopped;
  stopped.request_stop();
  expect(!decodeSkinSoundBundleAware(fspath_to_path_t(requested), pcm, info,
                                    cancelled, {}, stopped.get_token()),
         "a stopped bundle-only Ogg fallback does not decode audio");
  cancelled = true;
  expect(!decodeSkinSoundBundleAware(fspath_to_path_t(requested), pcm, info, cancelled, {}),
         "a cancelled bundle-only Ogg fallback does not decode audio");
  expect(pcm.empty(), "cancelled bundled Ogg fallback does not publish PCM");
  return failures == 0 ? 0 : 1;
}
#endif

} // namespace

int main(int argc, char **argv) {
#ifdef ASOBMASHOW_AUDIO_DECODE_BENCHMARK
  if (argc > 1 && std::string_view(argv[1]) == "--benchmark") {
    return benchmarkDecodeFiles(argc, argv);
  }
#endif
#ifdef __APPLE__
  if (argc == 2 && std::string_view(argv[1]) == "--bundle-preview") {
    return runBundleOnlyPreviewDecode();
  }
#endif
#ifndef _WIN32
  SoundSandbox documentsSandbox;
  const char *home = std::getenv("HOME");
  const std::optional<std::string> previousHome = home ? std::make_optional(home) : std::nullopt;
  if (setenv("HOME", documentsSandbox.root().c_str(), 1) != 0) return 2;
  ScopeExit restoreHome([&] {
    if (previousHome) setenv("HOME", previousHome->c_str(), 1);
    else unsetenv("HOME");
  });
  const auto documents = Utils::GetDocumentsPath();
  std::filesystem::create_directories(documents);
#endif
#ifdef __APPLE__
  testBundleOnlyPreviewExtensionFallback(argv[0]);
#endif
  testImaAdpcmFrameCountWidensBeforeMultiplication();
  testForgedFrameCountDoesNotAllocateDeclaredPcm();
  testKeysoundDecodeAvoidsRepeatedGrowth();
  testSkinDecodeUsesOutputRateBudget();
  testChunkedDecodeMatchesOneShot();
  testNonFiniteFloatSamples();
  testPcm16DecodeWithoutFloatingScratch();
  testLongDecodeUsesBoundedScratch();
  testBundleAwareDecodeProducesPcm(false);
  testBundleAwareDecodeProducesPcm(true);
  for (bool archived : {false, true}) {
    for (bool bundleAware : {false, true}) {
      testPreviewExtensionFallback(archived, bundleAware);
    }
  }
  testCancelledPreviewReadsAndCorruptInput();
  testBundleAwareDecodeHonorsPcmBudget();
  testBundleAwareDecodeRejectsOversizedEncodedFile();
  testBundleAwareDecodeMissingFileFallsBackToRecordedFailure();
  testBundleAwareDecodeBoundedEncodedFallback();
  testBundleAwareDecodeHonorsStopToken();
#ifndef _WIN32
  expect(std::filesystem::is_empty(documents),
         "skin sound decoding does not create debug files in documents");
#endif
  if (failures != 0) {
    std::cerr << "skin_sound_bundle_decode_tests: " << failures
              << " assertion(s) failed\n";
    return 1;
  }
  std::cout << "skin_sound_bundle_decode_tests passed\n";
  return 0;
}
