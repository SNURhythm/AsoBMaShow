#pragma once

#include <string_view>

namespace asobmashow::text {

// Byte length of a leading Unicode White_Space scalar. Match complete UTF-8
// sequences so a continuation byte inside a filename cannot split the text.
constexpr std::size_t whitespaceBytes(std::string_view text) noexcept {
  if (text.empty()) return 0;
  const auto first = static_cast<unsigned char>(text.front());
  if (first < 0x80) return (first == ' ' || (first >= '\t' && first <= '\r')) ? 1 : 0;
  if (first == 0xc2)
    return text.starts_with("\u0085") || text.starts_with("\u00a0") ? 2 : 0;
  if (first < 0xe1 || first > 0xe3 || text.size() < 3) return 0;
  const auto third = static_cast<unsigned char>(text[2]);
  if (text.starts_with("\xe2\x80") && third >= 0x80 && third <= 0x8a) return 3;
  return text.starts_with("\u1680") || text.starts_with("\u2028") ||
         text.starts_with("\u2029") || text.starts_with("\u202f") ||
         text.starts_with("\u205f") || text.starts_with("\u3000") ? 3 : 0;
}

constexpr std::string_view trimWhitespace(std::string_view text) noexcept {
  while (const auto length = whitespaceBytes(text)) text.remove_prefix(length);
  while (!text.empty()) {
    auto begin = text.size() - 1;
    while (begin && (text[begin] & 0xc0) == 0x80) --begin;
    if (whitespaceBytes(text.substr(begin)) != text.size() - begin) break;
    text.remove_suffix(text.size() - begin);
  }
  return text;
}

} // namespace asobmashow::text
