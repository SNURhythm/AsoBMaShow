#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace skin {

enum class GameplaySkinSourceFormat : std::uint8_t { Lua, Json, Lr2 };

[[nodiscard]] std::optional<GameplaySkinSourceFormat>
gameplaySkinSourceFormatForPath(std::string_view packageRelativePath) noexcept;

// MusicSelectSkinSession currently loads Lua entry points only.
[[nodiscard]] inline bool gameplaySkinSourceSupportsType(
    std::string_view path, int skinType) noexcept {
  return skinType != 5 ||
         gameplaySkinSourceFormatForPath(path) == GameplaySkinSourceFormat::Lua;
}

inline constexpr char musicSelectFormatCode[] = "skin.music_select.lua_required";
inline constexpr char musicSelectFormatMessage[] =
    "Music Select requires a Lua skin in this build";

} // namespace skin
