#pragma once

#include "UnicodeWhitespace.h"

#include <utf8proc.h>

#include <algorithm>
#include <iterator>
#include <string_view>
#include <vector>

namespace asobmashow::text {

// Offsets stay in the original UTF-8 bytes. Stateful segmentation must see
// adjacent code points in order, including regional indicators and ZWJ spans.
class GraphemeBoundaries {
public:
  void assign(std::string_view text) {
    offsets_.resize(1);
    utf8proc_int32_t previous = 0, state = 0;
    for (std::size_t offset = 0; offset < text.size();) {
      utf8proc_int32_t current;
      const auto size = utf8proc_iterate(
          reinterpret_cast<const utf8proc_uint8_t *>(text.data() + offset),
          static_cast<utf8proc_ssize_t>(text.size() - offset), &current);
      if (size <= 0) current = 0xfffd;
      if (offset && utf8proc_grapheme_break_stateful(previous, current, &state)) {
        offsets_.push_back(offset);
      }
      previous = current;
      offset += size > 0 ? static_cast<std::size_t>(size) : 1;
    }
    if (!text.empty()) offsets_.push_back(text.size());
  }

  std::size_t atOrAfter(std::size_t offset) const {
    const auto it = std::ranges::lower_bound(offsets_, offset);
    return it == offsets_.end() ? offsets_.back() : *it;
  }
  std::size_t previous(std::size_t offset) const {
    const auto it = std::ranges::lower_bound(offsets_, offset);
    return it == offsets_.begin() ? 0 : *std::prev(it);
  }
  std::size_t next(std::size_t offset) const {
    const auto it = std::ranges::upper_bound(offsets_, offset);
    return it == offsets_.end() ? offsets_.back() : *it;
  }
  std::size_t previousWord(std::string_view text, std::size_t offset) const {
    auto it = std::ranges::lower_bound(offsets_, std::min({offset, text.size(), offsets_.back()}));
    while (it != offsets_.begin() && whitespaceBytes(text.substr(*std::prev(it)))) --it;
    while (it != offsets_.begin() && !whitespaceBytes(text.substr(*std::prev(it)))) --it;
    return *it;
  }
  std::size_t nextWord(std::string_view text, std::size_t offset) const {
    auto it = std::ranges::lower_bound(offsets_, std::min({offset, text.size(), offsets_.back()}));
    while (it != std::prev(offsets_.end()) && *it < text.size() && whitespaceBytes(text.substr(*it))) ++it;
    while (it != std::prev(offsets_.end()) && *it < text.size() && !whitespaceBytes(text.substr(*it))) ++it;
    return *it;
  }
  const auto &offsets() const { return offsets_; }

private:
  std::vector<std::size_t> offsets_{0};
};

} // namespace asobmashow::text
