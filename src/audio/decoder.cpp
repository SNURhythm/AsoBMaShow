#include "decoder.h"
#include "AudioPreparationBudget.h"
#include "AudioDecodeProfiling.h"
#include "../ArchiveFile.h"
#include "../FileExtensionResolver.h"
#include "../RAII.h"
#include "ChartAssetExtensions.h"
#include "SoundFileIO.h"
#include "../targets.h"
#if TARGET_OS_ANDROID
#include "../AndroidNatives.h"
#endif
#if !defined(_WIN32)
#include <cerrno>
#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cinttypes>
#include <cstring>
#include <iostream>
#include <memory>
#include <optional>
namespace {
std::filesystem::path resolveAudioFilePath(const std::filesystem::path &path) {
  static const std::vector<std::string_view> extensions(
      asobmshow::chart_assets::kAudioExtensions.begin(),
      asobmshow::chart_assets::kAudioExtensions.end());
  return archive_file::findFileWithExtensions(path, extensions).value_or(path);
}

struct MemoryAudioFile {
  const unsigned char *data = nullptr;
  sf_count_t size = 0;
  sf_count_t offset = 0;
};

sf_count_t memoryFileLength(void *userData) {
  auto *file = static_cast<MemoryAudioFile *>(userData);
  return file == nullptr ? 0 : file->size;
}

sf_count_t memoryFileSeek(sf_count_t offset, int whence, void *userData) {
  auto *file = static_cast<MemoryAudioFile *>(userData);
  if (file == nullptr) {
    return -1;
  }

  return asobmashow::audio::seekVirtualSoundFile(file->offset, file->size,
                                                 offset, whence);
}

sf_count_t memoryFileRead(void *ptr, sf_count_t count, void *userData) {
  auto *file = static_cast<MemoryAudioFile *>(userData);
  if (file == nullptr || ptr == nullptr || count <= 0) {
    return 0;
  }
  const sf_count_t remaining = file->size - file->offset;
  const sf_count_t toRead = std::min(count, remaining);
  if (toRead <= 0) {
    return 0;
  }
  std::memcpy(ptr, file->data + file->offset, static_cast<size_t>(toRead));
  file->offset += toRead;
  return toRead;
}

sf_count_t memoryFileWrite(const void *, sf_count_t, void *) { return 0; }

sf_count_t memoryFileTell(void *userData) {
  auto *file = static_cast<MemoryAudioFile *>(userData);
  return file == nullptr ? 0 : file->offset;
}

bool decodeAudioFile(SNDFILE *file, const path_t &displayPath,
                     std::vector<short> &buffer, SF_INFO &fileInfo,
                     std::atomic<bool> &isCancelled,
                     AudioDecodeLimits limits, std::uintmax_t encodedBytes,
                     std::stop_token stop = {}) {
  UniqueResource<SNDFILE, sf_close> fileHandle(file);
  if (!file) {
    SDL_Log("Failed to open audio file %s, error: %s",
            path_t_to_utf8(displayPath).c_str(), sf_strerror(file));
    return false;
  }

  if (stop.stop_requested() || isCancelled) {
    return false;
  }
  if (fileInfo.frames < 0 || fileInfo.channels <= 0 || fileInfo.samplerate <= 0) {
    return false;
  }
  const auto channels = static_cast<std::size_t>(fileInfo.channels);
  auto maximumNativeFrames = static_cast<std::uintmax_t>(limits.maximumPcmSamples / channels);
  if (limits.outputSampleRate > 0) {
    // ceil(nativeFrames * outputRate / nativeRate) must fit whole output frames.
    // Divide first so even an unlimited caller allowance cannot overflow.
    const auto outputFrames = limits.maximumOutputSamples / channels;
    const auto rate = static_cast<std::uintmax_t>(fileInfo.samplerate);
    const auto outputRate = static_cast<std::uintmax_t>(limits.outputSampleRate);
    const auto whole = outputFrames / outputRate;
    const auto fraction = (outputFrames % outputRate) * rate / outputRate;
    if (whole <= maximumNativeFrames / rate) {
      const auto base = whole * rate;
      maximumNativeFrames = base + std::min(fraction, maximumNativeFrames - base);
    }
  }
  const auto maximumFrames = static_cast<sf_count_t>(std::min<std::uintmax_t>(
      fileInfo.frames, maximumNativeFrames));
  const std::size_t sampleCount = static_cast<std::size_t>(maximumFrames) * channels;
  audio::AudioPreparationScope preparation(isCancelled);
  if (!preparation.reserve(sampleCount, fileInfo.channels, fileInfo.samplerate)) return false;
  // Reserve small keysounds once. Larger header counts remain untrusted (for
  // example FLAC STREAMINFO): grow only alongside actually produced PCM.
  buffer.clear();
  constexpr std::size_t maximumInitialSamples = 256U * 1024U;
  if (sampleCount <= maximumInitialSamples) buffer.reserve(sampleCount);
  // Append finished samples instead of zero-initializing the final PCM and
  // overwriting it. A bounded scratch block also preserves vectorized PCM16
  // amplitude conversion without per-sample vector growth checks.
  // Vorbis already decodes to float internally; keep its native scratch type.
  const int container = fileInfo.format & SF_FORMAT_TYPEMASK;
  const bool pcm16 = (fileInfo.format & SF_FORMAT_SUBMASK) == SF_FORMAT_PCM_16 &&
      (container == SF_FORMAT_WAV || container == SF_FORMAT_WAVEX ||
       container == SF_FORMAT_RF64);
  const bool vorbis = container == SF_FORMAT_OGG &&
      (fileInfo.format & SF_FORMAT_SUBMASK) == SF_FORMAT_VORBIS;
  std::array<short, 8192> converted;
  if (channels > converted.size()) return false;
  const sf_count_t chunkFrames = std::min<sf_count_t>(fileInfo.frames,
      std::min<std::size_t>(4096, converted.size() / channels));
  const auto scratchSamples = static_cast<std::size_t>(chunkFrames) * channels;
  auto tempBuffer = pcm16 || vorbis ? nullptr : std::make_unique_for_overwrite<double[]>(scratchSamples);
  auto floatBuffer = vorbis ? std::make_unique_for_overwrite<float[]>(scratchSamples) : nullptr;
  // Uncompressed PCM16 cannot produce more samples than its physical encoded
  // bytes contain. This permits one reservation for long WAVs without trusting
  // a forged data length or a compressed format's advertised duration.
  if (pcm16 && sampleCount <= encodedBytes / sizeof(short)) buffer.reserve(sampleCount);
  sf_count_t numFrames = 0;
  while (numFrames < fileInfo.frames) {
    if (stop.stop_requested() || isCancelled) {
      return false;
    }
    if (numFrames == maximumFrames) {
      // A dishonest duration can exceed the budget while its actual payload
      // fits. Probe one frame without growing the output to distinguish EOF
      // from decoded data that really exceeds the limit.
      std::vector<short> probe(channels);
      const auto extra = sf_readf_short(fileHandle.get(), probe.data(), 1);
      if (stop.stop_requested() || isCancelled || extra != 0) {
        buffer.clear();
        return false;
      }
      break;
    }
    const sf_count_t requested = std::min(chunkFrames, maximumFrames - numFrames);
    const auto needed = static_cast<std::size_t>(numFrames + requested) * channels;
    if (needed > buffer.capacity()) {
      const auto grown = buffer.capacity() > sampleCount / 2
          ? sampleCount : buffer.capacity() * 2;
      buffer.reserve(std::max(needed, grown));
    }
    auto *output = converted.data();
    const sf_count_t read = ASOBM_AUDIO_MEASURE(read,
        pcm16 ? sf_readf_short(fileHandle.get(), output, requested) :
        vorbis ? sf_readf_float(fileHandle.get(), floatBuffer.get(), requested) :
                 sf_readf_double(fileHandle.get(), tempBuffer.get(), requested));
    if (stop.stop_requested() || isCancelled) {
      return false;
    }
    if (read < 0) {
      SDL_Log("Failed to read audio data from file %s, error: %s",
              path_t_to_utf8(displayPath).c_str(),
              sf_strerror(fileHandle.get()));
      return false;
    }
    const auto readSamples = static_cast<std::size_t>(read) * channels;
    ASOBM_AUDIO_MEASURE(convert, [&] {
      if (pcm16) {
        // trunc(sample * 32767 / 32768), exactly, for all 65,536 int16 values.
        // The independent integer operations also allow CPU auto-vectorization.
        for (std::size_t i = 0; i < readSamples; ++i) {
          const int value = output[i];
          output[i] = static_cast<short>(value - (value > 0) + (value < 0));
        }
      } else if (vorbis) {
        std::transform(floatBuffer.get(), floatBuffer.get() + readSamples,
                       output, [](float value) { return audioSampleToPcm16(value); });
      } else {
        std::transform(tempBuffer.get(), tempBuffer.get() + readSamples,
                       output, audioSampleToPcm16);
      }
    }());
    buffer.insert(buffer.end(), converted.data(), converted.data() + readSamples);
    numFrames += read;
    if (read < requested) {
      break;
    }
  }
  if (stop.stop_requested() || isCancelled) {
    return false;
  }

  if (numFrames < fileInfo.frames) {
    SDL_Log("Audio file %s ended early; playing %" PRId64 " decoded frames",
            path_t_to_utf8(displayPath).c_str(),
            static_cast<std::int64_t>(numFrames));
  }
  // Publish only complete decoded frames, including the duration consumers
  // use for resampling and playback. Never manufacture the declared tail.
  buffer.resize(static_cast<std::size_t>(numFrames) * channels);
  if (buffer.capacity() > buffer.size()) {
    // Shared PCM retains this allocation, while cache budgets count samples.
    // Rebuild the short result rather than retaining the decode buffer's slack.
    std::vector<short>(buffer.begin(), buffer.end()).swap(buffer);
  }
  fileInfo.frames = numFrames;

  return true;
}

// Reads an audio asset through SDL_IOFromFile with an explicit Apple bundle
// fallback: SDL3 no longer performs SDL2's implicit Resources lookup.
// Returns std::nullopt when the lookup misses or
// the encoded file exceeds maximumEncodedBytes.
std::optional<std::vector<unsigned char>>
readBundleAwareAudioBytes(const path_t &path, std::size_t maximumEncodedBytes) {
  struct RwCloser {
    void operator()(SDL_IOStream *ops) const { SDL_CloseIO(ops); }
  };
  auto owned = file_extension_resolver::find(
      std::filesystem::path(path), asobmshow::chart_assets::kAudioExtensions,
      [](const std::filesystem::path &candidate) {
        const auto utf8Path = fspath_to_utf8(candidate);
        std::unique_ptr<SDL_IOStream, RwCloser> stream(SDL_IOFromFile(utf8Path.c_str(), "rb"));
#ifdef __APPLE__
        if (!stream && !candidate.is_absolute()) {
          if (const char *basePath = SDL_GetBasePath()) {
            const auto bundledPath = fspath_to_utf8(std::filesystem::path(basePath) / candidate);
            stream.reset(SDL_IOFromFile(bundledPath.c_str(), "rb"));
          }
        }
#endif
        return stream;
      });
  if (!owned) {
    return std::nullopt;
  }
  const Sint64 reportedSize = SDL_GetIOSize(owned.get());
  if (reportedSize >= 0) {
    const auto size = static_cast<std::uint64_t>(reportedSize);
    if (size > maximumEncodedBytes) {
      return std::nullopt;
    }
    std::vector<unsigned char> result(static_cast<std::size_t>(size));
    if (!result.empty() &&
        SDL_ReadIO(owned.get(), result.data(), result.size()) !=
            result.size()) {
      return std::nullopt;
    }
    return result;
  }

  std::vector<unsigned char> result;
  std::array<unsigned char, 64U * 1024U> buffer{};
  for (;;) {
    const std::size_t read =
        SDL_ReadIO(owned.get(), buffer.data(), buffer.size());
    if (read >
        maximumEncodedBytes - std::min(result.size(), maximumEncodedBytes)) {
      return std::nullopt;
    }
    result.insert(result.end(), buffer.begin(), buffer.begin() + read);
    if (read < buffer.size()) {
      return result;
    }
  }
}
} // namespace

bool decodeAudioBytesToPCM(const path_t &displayPath,
                           const std::vector<unsigned char> &bytes,
                           std::vector<short> &buffer, SF_INFO &fileInfo,
                           std::atomic<bool> &isCancelled) {
  return decodeAudioBytesToPCMBounded(
      displayPath, bytes, buffer, fileInfo, isCancelled,
      std::numeric_limits<std::size_t>::max());
}

static bool decodeAudioBytesWithLimits(const path_t &displayPath,
                                  const std::vector<unsigned char> &bytes,
                                  std::vector<short> &buffer, SF_INFO &fileInfo,
                                  std::atomic<bool> &isCancelled,
                                  AudioDecodeLimits limits, std::stop_token stop = {}) {
  fileInfo = {};
  MemoryAudioFile memoryFile{
      .data = bytes.data(),
      .size = static_cast<sf_count_t>(bytes.size()),
      .offset = 0,
  };
  SF_VIRTUAL_IO io{
      .get_filelen = memoryFileLength,
      .seek = memoryFileSeek,
      .read = memoryFileRead,
      .write = memoryFileWrite,
      .tell = memoryFileTell,
  };
  SNDFILE *file = ASOBM_AUDIO_MEASURE(open,
      sf_open_virtual(&io, SFM_READ, &fileInfo, &memoryFile));
  return decodeAudioFile(file, displayPath, buffer, fileInfo, isCancelled,
                         limits, bytes.size(), stop);
}

bool decodeAudioBytesToPCMBounded(const path_t &displayPath,
                                  const std::vector<unsigned char> &bytes,
                                  std::vector<short> &buffer, SF_INFO &fileInfo,
                                  std::atomic<bool> &isCancelled,
                                  std::size_t maximumPcmSamples) {
  return decodeAudioBytesWithLimits(displayPath, bytes, buffer, fileInfo,
                                    isCancelled, {.maximumPcmSamples = maximumPcmSamples});
}

#if !defined(_WIN32)
bool decodeAudioDescriptorToPCMBounded(const path_t &displayPath, int descriptor,
                                       std::vector<short> &buffer, SF_INFO &fileInfo,
                                       std::atomic_bool &cancelled,
                                       AudioDecodeLimits limits, std::stop_token stop) {
  fileInfo = {};
  buffer.clear();
  struct stat status{};
  if (cancelled || stop.stop_requested() || fstat(descriptor, &status) != 0) return false;
  if (S_ISREG(status.st_mode)) {
    if (status.st_size < 0 || static_cast<std::uintmax_t>(status.st_size) > limits.maximumEncodedBytes)
      return false;
    auto *file = ASOBM_AUDIO_MEASURE(open, sf_open_fd(descriptor, SFM_READ, &fileInfo, SF_FALSE));
    return decodeAudioFile(file, displayPath, buffer, fileInfo, cancelled, limits, status.st_size, stop);
  }
  if (!S_ISFIFO(status.st_mode) && !S_ISSOCK(status.st_mode)) return false;

  // Non-seekable document providers cannot be passed to libsndfile's seek
  // callbacks. Poll so cancellation also works while a writer has stalled.
  constexpr std::size_t maximumStreamBytes = 256U * 1024U * 1024U;
  const auto maximum = std::min(limits.maximumEncodedBytes, maximumStreamBytes);
  limits.maximumPcmSamples = std::min(limits.maximumPcmSamples, maximumStreamBytes / sizeof(short));
  std::array<unsigned char, 64 * 1024> chunk;
  std::vector<unsigned char> bytes;
  pollfd input{descriptor, POLLIN, 0};
  while (!cancelled && !stop.stop_requested()) {
    const int ready = poll(&input, 1, 20);
    if (ready < 0 && errno == EINTR) continue;
    if (ready < 0 || (input.revents & (POLLERR | POLLNVAL))) return false;
    if (!ready) continue;
    const auto available = maximum - bytes.size();
    const auto count = read(descriptor, chunk.data(), std::min(chunk.size(), available + 1));
    if (count < 0 && (errno == EINTR || errno == EAGAIN)) continue;
    if (count < 0 || static_cast<std::size_t>(count) > available) return false;
    if (count == 0) {
      return !bytes.empty() && !cancelled && !stop.stop_requested() &&
          decodeAudioBytesWithLimits(displayPath, bytes, buffer, fileInfo, cancelled, limits, stop);
    }
    bytes.insert(bytes.end(), chunk.begin(), chunk.begin() + count);
  }
  return false;
}
#endif

bool decodeSkinSoundBundleAware(const path_t &displayPath,
                                std::vector<short> &buffer, SF_INFO &fileInfo,
                                std::atomic<bool> &isCancelled,
                                AudioDecodeLimits limits, std::stop_token stop) {
  if (stop.stop_requested()) {
    return false;
  }
  const std::filesystem::path fsPath(displayPath);
  // Bundle-aware read first: the explicit fallback resolves relative assets
  // against the app bundle on iOS/macOS, and reads Files-app storage files that
  // plain fopen cannot (the same SDL read images use). Archive (virtual) paths
  // are excluded because their synthetic form must stay with the archive reader.
  if (!archive_file::isVirtualPath(fsPath)) {
    if (auto bytes =
            readBundleAwareAudioBytes(displayPath, limits.maximumEncodedBytes)) {
      if (decodeAudioBytesWithLimits(displayPath, *bytes, buffer, fileInfo,
                                       isCancelled,
                                       limits) &&
          !stop.stop_requested() && !isCancelled) {
        return true;
      }
      buffer.clear();
      fileInfo = {};
    }
    // The SDL read missed (e.g. a path the bundle/filesystem layer cannot open
    // with SDL_IOFromFile). Fall back to readFileBounded, which on iOS reads
    // through the same SDL-backed path and on other platforms through ifstream;
    // decode the bytes from memory so we never rely on sf_open's plain fopen
    // (which cannot open iOS Files-app storage).
    std::vector<unsigned char> bytes;
    const auto resolvedPath = resolveAudioFilePath(fsPath);
    if (archive_file::readFileBounded(resolvedPath, bytes,
                                      limits.maximumEncodedBytes,
                                      nullptr, stop) &&
        !bytes.empty() &&
        decodeAudioBytesWithLimits(displayPath, bytes, buffer, fileInfo,
                                     isCancelled,
                                     limits) &&
        !stop.stop_requested() && !isCancelled) {
      return true;
    }
    buffer.clear();
    fileInfo = {};
  }
  // Fallback: archives, user files with absolute paths, and relative paths the
  // bundle lookup genuinely cannot see keep using the existing bounded decode.
  return decodeAudioToPCMBounded(displayPath, buffer, fileInfo, isCancelled,
                                 limits, std::move(stop));
}

// Function to decode audio file to PCM
bool decodeAudioToPCM(const path_t &filePath, std::vector<short> &buffer,
                      SF_INFO &fileInfo, std::atomic<bool> &isCancelled) {
  return decodeAudioToPCMBounded(filePath, buffer, fileInfo, isCancelled, {});
}

bool decodeAudioToPCMBounded(const path_t &filePath,
                             std::vector<short> &buffer, SF_INFO &fileInfo,
                             std::atomic<bool> &isCancelled,
                             AudioDecodeLimits limits, std::stop_token stop) {
  fileInfo = {};
  if (stop.stop_requested() || isCancelled) return false;
  const std::filesystem::path fsPath(filePath);
  std::filesystem::path archive, inner;
  if (archive_file::splitVirtualPath(fsPath, archive, inner)) {
    static const std::vector<std::string_view> extensions(
        asobmshow::chart_assets::kAudioExtensions.begin(),
        asobmshow::chart_assets::kAudioExtensions.end());
    std::vector<std::optional<std::filesystem::path>> resolved;
    std::vector<unsigned char> bytes;
    std::string errorMessage;
    if (!archive_file::resolveArchiveEntriesWithExtensions(archive, {inner}, extensions, resolved, &errorMessage,
            [&] { return !stop.stop_requested() && !isCancelled; }) || !resolved.front()) return false;
    const auto source = archive_file::makeVirtualPath(archive, *resolved.front());
    if (!ASOBM_AUDIO_MEASURE(input, archive_file::readFileBounded(source, bytes,
                                       limits.maximumEncodedBytes,
                                       &errorMessage, stop))) {
      SDL_Log("Failed to read archived audio file %s: %s",
              path_t_to_utf8(filePath).c_str(), errorMessage.c_str());
      return false;
    }
    return decodeAudioBytesWithLimits(filePath, bytes, buffer, fileInfo,
                                        isCancelled, limits, stop);
  }

  const auto resolvedPath = resolveAudioFilePath(fsPath);
#if TARGET_OS_ANDROID
  if (IsAndroidTreePath(resolvedPath)) {
    std::string error;
    const auto descriptor = OpenAndroidTreeFileDescriptor(resolvedPath, error);
    if (!descriptor) return false;
    ScopeExit closeDescriptor([&] { close(*descriptor); });
    return decodeAudioDescriptorToPCMBounded(filePath, *descriptor, buffer, fileInfo,
                                              isCancelled, limits, stop);
  }
#endif
  std::error_code sizeError;
  const std::uintmax_t encodedBytes = std::filesystem::file_size(resolvedPath,
                                                                 sizeError);
  if (!sizeError && encodedBytes > limits.maximumEncodedBytes) {
    SDL_Log("Encoded audio exceeds the byte limit for %s",
            path_t_to_utf8(filePath).c_str());
    return false;
  }

  SNDFILE *file = ASOBM_AUDIO_MEASURE(open,
      asobmashow::audio::openSoundFile(resolvedPath, SFM_READ, fileInfo));
  return decodeAudioFile(file, filePath, buffer, fileInfo, isCancelled,
                         limits, sizeError ? 0 : encodedBytes, stop);
}
