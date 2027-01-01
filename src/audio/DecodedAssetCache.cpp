#include "DecodedAssetCache.h"

#include "../ArchiveFile.h"
#include "../ArchiveSourceIdentity.h"
#include "../RAII.h"
#include "../targets.h"
#include "ChartAssetExtensions.h"
#include "decoder.h"
#if TARGET_OS_ANDROID
#include "../AndroidNatives.h"
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <list>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace audio {
namespace {
struct CacheFailure : std::runtime_error {
  DecodedAssetCache::FailureKind kind;
  CacheFailure(DecodedAssetCache::FailureKind value, const char *message)
      : std::runtime_error(message), kind(value) {}
};

bool cancelled(const std::atomic_bool &value, std::stop_token stop) {
  return value.load(std::memory_order_relaxed) || stop.stop_requested();
}
void checkpoint(const std::atomic_bool &value, std::stop_token stop) {
  if (cancelled(value, stop)) throw CacheFailure(
      DecodedAssetCache::FailureKind::Cancelled, "Audio preparation cancelled.");
}

std::filesystem::path normalizeResourcePath(const std::filesystem::path &path) {
  // Lexical '..' removal changes the target when the preceding component is a
  // symlink. Resolve only those uncommon native paths through the filesystem.
  if (!archive_file::isVirtualPath(path) &&
      std::find(path.begin(), path.end(), "..") != path.end()) {
    std::error_code error;
    const auto canonical = std::filesystem::canonical(path, error);
    if (!error) return canonical;
    return path;
  }
  return path.lexically_normal();
}

std::filesystem::path resolvedPath(const std::filesystem::path &path,
                                   const std::atomic_bool *cancelled = nullptr) {
  static const std::vector<std::string_view> extensions(
      asobmshow::chart_assets::kAudioExtensions.begin(),
      asobmshow::chart_assets::kAudioExtensions.end());
  auto resolved = archive_file::findFileWithExtensions(path, extensions, cancelled).value_or(path);
  if (!archive_file::isVirtualPath(resolved)) {
#if TARGET_OS_ANDROID
    if (IsAndroidTreePath(resolved)) return resolved.lexically_normal();
#endif
    std::error_code error;
    auto absolute = std::filesystem::absolute(resolved, error);
    if (!error) resolved = std::move(absolute);
  }
  return normalizeResourcePath(resolved);
}

std::string fileIdentity(std::filesystem::path source, [[maybe_unused]] int *opened = nullptr) {
#if TARGET_OS_ANDROID
  if (IsAndroidTreePath(source)) {
    std::string error;
    const auto fd = OpenAndroidTreeFileDescriptor(source, error);
    if (!fd) return {};
    struct stat status{};
    const bool valid = fstat(*fd, &status) == 0;
    if (valid && opened && (S_ISREG(status.st_mode) || S_ISFIFO(status.st_mode) || S_ISSOCK(status.st_mode)))
      *opened = *fd;
    else
      close(*fd);
    if (!valid || !S_ISREG(status.st_mode)) return {};
    return std::to_string(status.st_dev) + ':' +
           std::to_string(status.st_ino) + ':' + std::to_string(status.st_size) + ':' +
           std::to_string(status.st_mtim.tv_sec) + ':' + std::to_string(status.st_mtim.tv_nsec) + ':' +
           std::to_string(status.st_ctim.tv_sec) + ':' + std::to_string(status.st_ctim.tv_nsec);
  }
#endif
#if !defined(_WIN32)
  // A single stat follows symlinks and snapshots every invalidation field.
  // Canonicalizing each path component and then querying size/time/identity
  // separately is especially costly on Android's emulated storage.
  if (!archive_source::isReference(source)) {
    struct stat status{};
    if (::stat(source.c_str(), &status) != 0 || !S_ISREG(status.st_mode)) return {};
#if defined(__APPLE__)
    const auto modified = status.st_mtimespec;
    const auto changed = status.st_ctimespec;
#else
    const auto modified = status.st_mtim;
    const auto changed = status.st_ctim;
#endif
    return std::to_string(status.st_dev) + ':' + std::to_string(status.st_ino) + ':' +
        std::to_string(status.st_size) + ':' + std::to_string(modified.tv_sec) + ':' +
        std::to_string(modified.tv_nsec) + ':' + std::to_string(changed.tv_sec) + ':' +
        std::to_string(changed.tv_nsec);
  }
#endif
  if (!archive_source::isReference(source)) {
    std::error_code error;
    auto canonical = std::filesystem::weakly_canonical(source, error);
    if (!error) source = std::move(canonical);
  }
  return archive_source_identity::KeyForPath(source);
}

std::string sourceIdentity(const std::filesystem::path &path, int *opened = nullptr) {
  std::filesystem::path source, inner;
  const bool archived = archive_file::splitVirtualPath(path, source, inner);
  if (!archived) source = path;
  const auto identity = fileIdentity(source, archived ? nullptr : opened);
  return identity.empty() ? std::string{} : fspath_to_utf8(path) + '|' + identity;
}

std::string batchAssetIdentity(const DecodedAssetCache::ArchiveBatch &batch,
                               const std::filesystem::path &path) {
  const auto inner = path.lexically_relative(batch.path);
  if (batch.identity.empty() || inner.empty() || inner == "." || inner.is_absolute() ||
      *inner.begin() == "..") return {};
  return fspath_to_utf8(path) + '|' + batch.identity;
}

} // namespace

struct DecodedAssetCache::Impl {
  struct Entry {
    std::string identity;
    std::timed_mutex decodeMutex;
    std::shared_ptr<const DecodedSound> sound; // Protected by the cache mutex.
    bool retained = false;
    std::list<std::shared_ptr<Entry>>::iterator lru;
  };
  explicit Impl(std::size_t maximum) : maximumBytes(maximum) {}
  const std::size_t maximumBytes;
  mutable std::mutex mutex;
  std::map<std::filesystem::path, std::shared_ptr<Entry>> entries;
  std::list<std::shared_ptr<Entry>> lru;
  Statistics statistics;

  void forget(Entry &entry) {
    if (!entry.retained) return;
    statistics.retainedBytes -= entry.sound->pcm.size() * sizeof(short);
    entry.sound.reset();
    lru.erase(entry.lru);
    entry.retained = false;
  }

  std::shared_ptr<const DecodedSound> cached(const std::shared_ptr<Entry> &entry, bool requireOriginal = false) {
    std::lock_guard lock(mutex);
    if (requireOriginal && entry->sound && !entry->sound->originalPcm) forget(*entry);
    return cachedLocked(entry);
  }

  std::shared_ptr<const DecodedSound> cachedLocked(const std::shared_ptr<Entry> &entry) {
    if (!entry->sound) return {};
    lru.splice(lru.end(), lru, entry->lru);
    statistics.cacheHitFrames += entry->sound->info.frames;
    return entry->sound;
  }

  std::shared_ptr<const DecodedSound> load(const std::filesystem::path &path,
      const std::vector<unsigned char> *encoded, const std::atomic_bool &cancel,
      std::stop_token stop, std::string *error, FailureKind *failure,
      const ArchiveBatch *batch = nullptr, bool requireOriginal = false) {
    if (error) error->clear();
    if (failure) *failure = FailureKind::None;
    try {
      checkpoint(cancel, stop);
      if (encoded && encoded->size() > kMaximumEncodedAssetBytes)
        throw CacheFailure(FailureKind::InvalidAsset, "Encoded audio exceeds the byte limit.");
      const auto resolved = batch ? path.lexically_normal() : resolvedPath(path, &cancel);
      checkpoint(cancel, stop);
      int document = -1;
#if TARGET_OS_ANDROID
      ScopeExit closeDocument([&] { if (document >= 0) close(document); });
#endif
      const auto identity = batch ? batchAssetIdentity(*batch, resolved)
                                  : sourceIdentity(resolved, encoded ? nullptr : &document);
      if (identity.empty() && document < 0)
        throw CacheFailure(FailureKind::InvalidAsset, "Audio source is unavailable.");
      std::shared_ptr<Entry> entry;
      if (identity.empty()) {
        // A provider pipe has no reusable source identity. Its private
        // decode never enters the index or the retained PCM list.
        entry = std::make_shared<Entry>();
      } else {
        std::lock_guard lock(mutex);
        auto &current = entries[resolved];
        if (!current || current->identity != identity) {
          if (current) forget(*current);
          current = std::make_shared<Entry>();
          current->identity = identity;
        }
        entry = current;
      }
      if (auto ready = cached(entry, requireOriginal)) return ready;
      std::unique_lock entryLock(entry->decodeMutex, std::defer_lock);
      while (!entryLock.try_lock_for(std::chrono::milliseconds(10))) checkpoint(cancel, stop);
      checkpoint(cancel, stop);
      if (auto ready = cached(entry, requireOriginal)) return ready;
      auto sound = std::make_shared<DecodedSound>();
      {
        std::lock_guard lock(mutex);
        ++statistics.decoderOpens;
        ++statistics.liveDecoders;
        statistics.peakLiveDecoders = std::max(statistics.peakLiveDecoders, statistics.liveDecoders);
        if (!encoded && document < 0 && archive_file::isVirtualPath(resolved)) ++statistics.archiveReads;
      }
      ScopeExit closed([&] {
        std::lock_guard lock(mutex);
        --statistics.liveDecoders;
      });
      // The legacy full decoder only reads this flag; its older API is non-const.
      auto &decodeCancelled = const_cast<std::atomic_bool &>(cancel);
      constexpr AudioDecodeLimits limits{
          .maximumEncodedBytes = kMaximumEncodedAssetBytes,
          .maximumPcmSamples = kMaximumPcmAssetBytes / sizeof(short)};
      std::vector<short> pcm;
      bool decoded;
#if TARGET_OS_ANDROID
      if (document >= 0) {
        decoded = decodeAudioDescriptorToPCMBounded(fspath_to_path_t(resolved), document,
            pcm, sound->info, decodeCancelled, limits, stop);
      } else
#endif
      if (encoded) {
        decoded = decodeAudioBytesToPCMBounded(fspath_to_path_t(resolved), *encoded,
            pcm, sound->info, decodeCancelled, limits.maximumPcmSamples);
      } else {
        decoded = decodeAudioToPCMBounded(fspath_to_path_t(resolved), pcm,
            sound->info, decodeCancelled, limits, stop);
      }
      checkpoint(cancel, stop);
      if (!batch && !identity.empty() && sourceIdentity(resolved) != identity)
        throw std::runtime_error("Audio source changed during preparation.");
      if (!decoded || sound->info.samplerate <= 0) throw CacheFailure(FailureKind::InvalidAsset, "Could not decode audio source.");
      sound->pcm = std::move(pcm);
      const auto bytes = sound->pcm.size() * sizeof(short);
      {
        std::lock_guard lock(mutex);
        statistics.decodedFrames += sound->info.frames;
        const auto current = entries.find(resolved);
        if (current != entries.end() && current->second == entry && bytes <= maximumBytes) {
          while (statistics.retainedBytes > maximumBytes - bytes && !lru.empty())
            forget(*lru.front());
          lru.push_back(entry);
          entry->sound = sound;
          entry->lru = std::prev(lru.end());
          entry->retained = true;
          statistics.retainedBytes += bytes;
        }
      }
      return sound;
    } catch (const std::exception &exception) {
      if (error) *error = exception.what();
      if (failure) {
        const auto *classified = dynamic_cast<const CacheFailure *>(&exception);
        *failure = classified ? classified->kind : FailureKind::Operation;
      }
      return {};
    }
  }
};

DecodedAssetCache::DecodedAssetCache(std::size_t maximum)
    : impl(std::make_shared<Impl>(maximum)) {}
DecodedAssetCache::~DecodedAssetCache() = default;
std::shared_ptr<const DecodedAssetCache::DecodedSound> DecodedAssetCache::Load(
    const std::filesystem::path &path, const std::atomic_bool &cancel,
    std::stop_token stop, std::string *error, FailureKind *failure, bool requireOriginal) {
  return impl->load(path, nullptr, cancel, stop, error, failure, nullptr, requireOriginal);
}
std::shared_ptr<const DecodedAssetCache::DecodedSound> DecodedAssetCache::LoadBytes(
    const std::filesystem::path &path, const std::vector<unsigned char> &bytes,
    const std::atomic_bool &cancel, std::stop_token stop, std::string *error,
    FailureKind *failure, bool requireOriginal) {
  return impl->load(path, &bytes, cancel, stop, error, failure, nullptr, requireOriginal);
}
std::optional<DecodedAssetCache::SourceSnapshot> DecodedAssetCache::CaptureSource(
    const std::filesystem::path &path) const {
  auto normalized = normalizeResourcePath(path);
  auto identity = fileIdentity(normalized);
  if (identity.empty()) return std::nullopt;
  return ArchiveBatch{std::move(normalized), std::move(identity)};
}
std::optional<DecodedAssetCache::ArchiveBatch> DecodedAssetCache::BeginArchiveBatch(
    const std::filesystem::path &path) const {
  return CaptureSource(path);
}
void DecodedAssetCache::RememberLoadedSound(const SourceSnapshot &source,
    const std::filesystem::path &path, std::shared_ptr<const DecodedSound> sound) {
  if (!sound || source.identity.empty() ||
      sound->pcm.size() > impl->maximumBytes / sizeof(short)) return;
  const bool regular = normalizeResourcePath(path) == source.path;
  const auto resolved = regular ? resolvedPath(path) : path.lexically_normal();
  const auto identity = regular ? fspath_to_utf8(resolved) + '|' + source.identity
                               : batchAssetIdentity(source, resolved);
  if (identity.empty()) return;
  const auto bytes = sound->pcm.size() * sizeof(short);
  std::lock_guard lock(impl->mutex);
  auto &entry = impl->entries[resolved];
  if (entry && entry->identity == identity && entry->sound) return;
  if (entry) impl->forget(*entry);
  entry = std::make_shared<Impl::Entry>();
  entry->identity = identity;
  while (impl->statistics.retainedBytes > impl->maximumBytes - bytes && !impl->lru.empty())
    impl->forget(*impl->lru.front());
  impl->lru.push_back(entry);
  entry->sound = std::move(sound);
  entry->lru = std::prev(impl->lru.end());
  entry->retained = true;
  impl->statistics.retainedBytes += bytes;
}
bool DecodedAssetCache::ArchiveBatchUnchanged(const ArchiveBatch &batch) const {
  return !batch.identity.empty() && fileIdentity(batch.path) == batch.identity;
}
std::shared_ptr<const DecodedAssetCache::DecodedSound> DecodedAssetCache::FindArchiveAsset(
    const ArchiveBatch &batch, const std::filesystem::path &path) {
  const auto resolved = path.lexically_normal();
  const auto identity = batchAssetIdentity(batch, resolved);
  std::lock_guard lock(impl->mutex);
  const auto found = impl->entries.find(resolved);
  if (identity.empty() || found == impl->entries.end() || found->second->identity != identity)
    return {};
  return impl->cachedLocked(found->second);
}
std::shared_ptr<const DecodedAssetCache::DecodedSound> DecodedAssetCache::LoadArchiveBytes(
    const ArchiveBatch &batch, const std::filesystem::path &path,
    const std::vector<unsigned char> &bytes, const std::atomic_bool &cancel,
    std::stop_token stop, std::string *error, FailureKind *failure, bool requireOriginal) {
  return impl->load(path, &bytes, cancel, stop, error, failure, &batch, requireOriginal);
}
bool DecodedAssetCache::Contains(const std::filesystem::path &path) const {
  const auto resolved = resolvedPath(path);
  const auto identity = sourceIdentity(resolved);
  std::lock_guard lock(impl->mutex);
  const auto found = impl->entries.find(resolved);
  return !identity.empty() && found != impl->entries.end() &&
      found->second->identity == identity && bool(found->second->sound);
}
std::shared_ptr<const DecodedAssetCache::DecodedSound> DecodedAssetCache::Find(
    const std::filesystem::path &path) {
  const auto resolved = resolvedPath(path);
  const auto identity = sourceIdentity(resolved);
  std::lock_guard lock(impl->mutex);
  const auto found = impl->entries.find(resolved);
  if (identity.empty() || found == impl->entries.end() || found->second->identity != identity)
    return {};
  return impl->cachedLocked(found->second);
}
void DecodedAssetCache::ReleaseNativePcm(const std::filesystem::path &path,
    const std::shared_ptr<const DecodedSound> &sound) {
  if (!sound) return;
  const auto prepared = sound->PreparedSnapshot();
  // Gameplay and preview already hold resolved keys. Only legacy/unresolved
  // callers need another filesystem/extension lookup. Pointer identity below
  // prevents a handoff from replacing another generation or decoded owner.
  std::unique_lock lock(impl->mutex);
  auto found = impl->entries.find(path);
  if (found == impl->entries.end()) {
    lock.unlock();
    const auto resolved = resolvedPath(path);
    lock.lock();
    found = impl->entries.find(resolved);
  }
  if (found == impl->entries.end() || found->second->sound != sound) return;
  const auto entry = found->second;
  impl->forget(*entry);
  if (!prepared) return;
  const auto bytes = prepared->pcm.size() * sizeof(short);
  if (bytes > impl->maximumBytes) return;
  while (impl->statistics.retainedBytes > impl->maximumBytes - bytes && !impl->lru.empty())
    impl->forget(*impl->lru.front());
  impl->lru.push_back(entry);
  entry->sound = prepared;
  entry->lru = std::prev(impl->lru.end());
  entry->retained = true;
  impl->statistics.retainedBytes += bytes;
}

void DecodedAssetCache::Clear() {
  std::lock_guard lock(impl->mutex);
  while (!impl->lru.empty()) impl->forget(*impl->lru.front());
  impl->entries.clear();
}
DecodedAssetCache::Statistics DecodedAssetCache::GetStatistics() const {
  std::lock_guard lock(impl->mutex);
  return impl->statistics;
}
} // namespace audio
