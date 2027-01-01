#pragma once

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace beatoraja_integer {
inline std::optional<std::uint32_t> nextUtf8CodePoint(std::string_view value,
                                                      std::size_t &index) {
  if (index >= value.size()) {
    return std::nullopt;
  }
  const auto byte = [&](std::size_t offset) {
    return static_cast<unsigned char>(value[index + offset]);
  };
  const unsigned char lead = byte(0);
  if (lead < 0x80) {
    ++index;
    return lead;
  }
  std::size_t length = 0;
  std::uint32_t codePoint = 0;
  std::uint32_t minimum = 0;
  if (lead >= 0xc2 && lead <= 0xdf) {
    length = 2;
    codePoint = lead & 0x1fU;
    minimum = 0x80;
  } else if (lead >= 0xe0 && lead <= 0xef) {
    length = 3;
    codePoint = lead & 0x0fU;
    minimum = 0x800;
  } else if (lead >= 0xf0 && lead <= 0xf4) {
    length = 4;
    codePoint = lead & 0x07U;
    minimum = 0x10000;
  } else {
    return std::nullopt;
  }
  if (index + length > value.size()) {
    return std::nullopt;
  }
  for (std::size_t offset = 1; offset < length; ++offset) {
    const unsigned char continuation = byte(offset);
    if ((continuation & 0xc0U) != 0x80U) {
      return std::nullopt;
    }
    codePoint = (codePoint << 6U) | (continuation & 0x3fU);
  }
  if (codePoint < minimum || codePoint > 0x10ffffU ||
      (codePoint >= 0xd800U && codePoint <= 0xdfffU)) {
    return std::nullopt;
  }
  index += length;
  return codePoint;
}

inline std::optional<unsigned int> javaDecimalDigit(std::uint32_t codePoint) {
  // Integer.parseInt iterates UTF-16 chars and Character.digit(char, 10).
  // These are the complete BMP decimal-digit blocks in pinned OpenJDK 25;
  // supplementary mathematical digits are rejected because Java sees their
  // surrogate halves separately in parseInt(String).
  constexpr std::array<std::uint16_t, 37> zeroCodePoints = {
      0x0030, 0x0660, 0x06f0, 0x07c0, 0x0966, 0x09e6, 0x0a66, 0x0ae6,
      0x0b66, 0x0be6, 0x0c66, 0x0ce6, 0x0d66, 0x0de6, 0x0e50, 0x0ed0,
      0x0f20, 0x1040, 0x1090, 0x17e0, 0x1810, 0x1946, 0x19d0, 0x1a80,
      0x1a90, 0x1b50, 0x1bb0, 0x1c40, 0x1c50, 0xa620, 0xa8d0, 0xa900,
      0xa9d0, 0xa9f0, 0xaa50, 0xabf0, 0xff10,
  };
  if (codePoint > 0xffffU) {
    return std::nullopt;
  }
  for (const std::uint16_t zero : zeroCodePoints) {
    if (codePoint >= zero && codePoint <= zero + 9U) {
      return static_cast<unsigned int>(codePoint - zero);
    }
  }
  return std::nullopt;
}

inline std::optional<int> parse(std::string_view value) {
  if (value.empty()) {
    return std::nullopt;
  }
  bool negative = false;
  std::size_t index = 0;
  if (value.front() == '+' || value.front() == '-') {
    negative = value.front() == '-';
    index = 1;
  }
  if (index == value.size()) {
    return std::nullopt;
  }
  constexpr std::uint64_t positiveLimit =
      static_cast<std::uint64_t>(std::numeric_limits<int>::max());
  constexpr std::uint64_t negativeLimit = positiveLimit + 1;
  const std::uint64_t limit = negative ? negativeLimit : positiveLimit;
  std::uint64_t magnitude = 0;
  while (index < value.size()) {
    const auto codePoint = nextUtf8CodePoint(value, index);
    if (!codePoint) {
      return std::nullopt;
    }
    const auto parsedDigit = javaDecimalDigit(*codePoint);
    if (!parsedDigit) {
      return std::nullopt;
    }
    const std::uint64_t digit = *parsedDigit;
    if (magnitude > (limit - digit) / 10) {
      return std::nullopt;
    }
    magnitude = magnitude * 10 + digit;
  }
  if (!negative) {
    return static_cast<int>(magnitude);
  }
  if (magnitude == negativeLimit) {
    return std::numeric_limits<int>::min();
  }
  return -static_cast<int>(magnitude);
}

} // namespace beatoraja_integer
