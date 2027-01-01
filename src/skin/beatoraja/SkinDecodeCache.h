#pragma once

#include "../../view/DecodedImageCache.h"

#include <cstddef>
#include <list>
#include <map>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <tuple>

namespace skin {

// Revision-keyed decode cache shared across threads: the render thread clears
// it (dropAll) while asynchronous planning threads read and populate it
// (find*/store*). Every method synchronizes on an internal mutex, so the
// cache is safe for concurrent access without the caller serializing on the
// owning service. DecodedImageData is shared_ptr-backed, so all values are
// copied out cheaply and no raw pointer or reference escapes a lock.
//
// The cache is bounded: decoded RGBA retained here lives in CPU memory even
// after the GPU texture exists, so entries beyond the budget are evicted
// in least-recently-used order across revisions.
class SkinDecodeCache {
public:
  using Key = std::string; // lowercased revision sha256

  explicit SkinDecodeCache(
      std::size_t byteBudget = SkinDecodeCache::kDefaultByteBudget)
      : byteBudget_(byteBudget) {}

  [[nodiscard]] std::optional<image_decode::DecodedImageData>
  findSkinImage(std::string_view revisionKey, std::string_view imageKey) const;
  void storeSkinImage(Key revisionKey, std::string imageKey,
                      image_decode::DecodedImageData image);

  [[nodiscard]] std::optional<image_decode::DecodedImageData>
  findFontPage(std::string_view revisionKey,
               std::string_view physicalKey) const;
  [[nodiscard]] std::optional<std::size_t> findFontPageEncodedBytes(
      std::string_view revisionKey, std::string_view physicalKey) const;
  void storeFontPage(Key revisionKey, std::string physicalKey,
                     image_decode::DecodedImageData pixels,
                     std::optional<std::size_t> encodedBytes);

  void dropAll();
  [[nodiscard]] std::size_t decodedBytes() const noexcept;
  [[nodiscard]] std::size_t byteBudget() const noexcept {
    return byteBudget_;
  }

private:
  enum class Kind { Image, FontPage };
  using Lookup = std::tuple<std::string_view, std::string_view, Kind>;
  struct Entry {
    std::string revision;
    std::string path;
    Kind kind;
    image_decode::DecodedImageData pixels;
    std::optional<std::size_t> encodedBytes;
    [[nodiscard]] Lookup key() const noexcept { return {revision, path, kind}; }
  };
  std::optional<image_decode::DecodedImageData> find(Lookup key) const;
  void store(Entry entry);

  static constexpr std::size_t kDefaultByteBudget = 128U * 1024U * 1024U;
  std::size_t byteBudget_;
  mutable std::shared_mutex mutex_;
  std::size_t decodedBytes_ = 0;
  // The index borrows the stable list nodes' strings. Splicing keeps both
  // their addresses and their iterators valid. Erase the index first.
  mutable std::list<Entry> order_;
  std::map<Lookup, std::list<Entry>::iterator> entries_;
};

} // namespace skin
