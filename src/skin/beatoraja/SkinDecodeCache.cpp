#include "SkinDecodeCache.h"

#include <iterator>
#include <mutex>
#include <utility>

namespace skin {

std::optional<image_decode::DecodedImageData>
SkinDecodeCache::find(Lookup key) const {
  std::unique_lock lock(mutex_);
  const auto found = entries_.find(key);
  if (found == entries_.end()) return std::nullopt;
  order_.splice(order_.end(), order_, found->second);
  return found->second->pixels;
}

void SkinDecodeCache::store(Entry entry) {
  std::unique_lock lock(mutex_);
  const auto bytes = entry.pixels.byteSize();
  if (const auto old = entries_.find(entry.key()); old != entries_.end()) {
    auto node = old->second;
    decodedBytes_ -= node->pixels.byteSize();
    node->pixels = std::move(entry.pixels);
    node->encodedBytes = entry.encodedBytes;
    order_.splice(order_.end(), order_, node);
  } else {
    order_.push_back(std::move(entry));
    try {
      entries_.emplace(order_.back().key(), std::prev(order_.end()));
    } catch (...) {
      order_.pop_back();
      throw;
    }
  }
  decodedBytes_ += bytes;
  while (decodedBytes_ > byteBudget_ && !order_.empty()) {
    const auto &oldest = order_.front();
    decodedBytes_ -= oldest.pixels.byteSize();
    entries_.erase(oldest.key());
    order_.pop_front();
  }
}

std::optional<image_decode::DecodedImageData>
SkinDecodeCache::findSkinImage(std::string_view revisionKey,
                               std::string_view imageKey) const {
  return find({revisionKey, imageKey, Kind::Image});
}

void SkinDecodeCache::storeSkinImage(Key revisionKey, std::string imageKey,
                                     image_decode::DecodedImageData image) {
  store({std::move(revisionKey), std::move(imageKey), Kind::Image,
         std::move(image), std::nullopt});
}

std::optional<image_decode::DecodedImageData>
SkinDecodeCache::findFontPage(std::string_view revisionKey,
                              std::string_view physicalKey) const {
  return find({revisionKey, physicalKey, Kind::FontPage});
}

std::optional<std::size_t> SkinDecodeCache::findFontPageEncodedBytes(
    std::string_view revisionKey, std::string_view physicalKey) const {
  std::shared_lock lock(mutex_);
  const auto found = entries_.find({revisionKey, physicalKey, Kind::FontPage});
  if (found == entries_.end()) return std::nullopt;
  return found->second->encodedBytes;
}

void SkinDecodeCache::storeFontPage(Key revisionKey, std::string physicalKey,
                                    image_decode::DecodedImageData pixels,
                                    std::optional<std::size_t> encodedBytes) {
  store({std::move(revisionKey), std::move(physicalKey), Kind::FontPage,
         std::move(pixels), encodedBytes});
}

void SkinDecodeCache::dropAll() {
  std::unique_lock lock(mutex_);
  entries_.clear();
  order_.clear();
  decodedBytes_ = 0;
}

std::size_t SkinDecodeCache::decodedBytes() const noexcept {
  std::shared_lock lock(mutex_);
  return decodedBytes_;
}

} // namespace skin
