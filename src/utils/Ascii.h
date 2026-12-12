#pragma once

#include <string_view>

namespace asobmshow::ascii {

// Protocol tokens and file extensions have the same spelling in every locale.
template <typename Char> constexpr Char lower(Char value) {
  return value >= 'A' && value <= 'Z' ? static_cast<Char>(value + ('a' - 'A'))
                                      : value;
}

constexpr bool isAlphanumeric(unsigned char value) {
  return (value >= '0' && value <= '9') ||
         (lower(value) >= 'a' && lower(value) <= 'z');
}

template <typename Char>
constexpr bool equalsIgnoreCase(std::basic_string_view<Char> value,
                                std::string_view token) {
  if (value.size() != token.size()) return false;
  for (std::size_t i = 0; i < token.size(); ++i) {
    if (lower(value[i]) != lower(token[i])) return false;
  }
  return true;
}

template <typename Char>
constexpr bool endsWithIgnoreCase(std::basic_string_view<Char> value,
                                  std::string_view suffix) {
  return value.size() >= suffix.size() &&
         equalsIgnoreCase(value.substr(value.size() - suffix.size()), suffix);
}

} // namespace asobmshow::ascii
