#pragma once

namespace skin {

constexpr bool isSkinVariationSelector(char32_t scalar) noexcept {
  return (scalar >= 0xfe00 && scalar <= 0xfe0f) ||
         (scalar >= 0xe0100 && scalar <= 0xe01ef);
}

// Internal atlas keys only. The high bit cannot occur in decoded Unicode
// scalars. The next eight bits above the base encode VS1 through VS256.
constexpr char32_t skinVariationKey(char32_t base, char32_t selector) noexcept {
  const auto index = selector <= 0xfe0f ? selector - 0xfe00 : selector - 0xe0100 + 16;
  return 0x80000000U | (index << 21) | base;
}

constexpr char32_t skinVariationBase(char32_t key) noexcept {
  return key & 0x1fffffU;
}

constexpr char32_t skinVariationSelector(char32_t key) noexcept {
  const auto index = (key >> 21) & 255U;
  return index < 16 ? 0xfe00 + index : 0xe0100 + index - 16;
}

} // namespace skin
