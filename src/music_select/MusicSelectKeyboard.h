#pragma once

#include "MusicSelectInputProcessor.h"

#include <SDL3/SDL_events.h>
#include <optional>

inline std::optional<MusicSelectControlKey> musicSelectControlKey(SDL_Keycode key) {
  switch (key) {
  case SDLK_0: return MusicSelectControlKey::Num0;
  case SDLK_1: return MusicSelectControlKey::Num1;
  case SDLK_2: return MusicSelectControlKey::Num2;
  case SDLK_3: return MusicSelectControlKey::Num3;
  case SDLK_4: return MusicSelectControlKey::Num4;
  case SDLK_5: return MusicSelectControlKey::Num5;
  case SDLK_6: return MusicSelectControlKey::Num6;
  case SDLK_7: return MusicSelectControlKey::Num7;
  case SDLK_8: return MusicSelectControlKey::Num8;
  case SDLK_9: return MusicSelectControlKey::Num9;
  case SDLK_UP: return MusicSelectControlKey::Up;
  case SDLK_DOWN: return MusicSelectControlKey::Down;
  case SDLK_LEFT: return MusicSelectControlKey::Left;
  case SDLK_RIGHT: return MusicSelectControlKey::Right;
  case SDLK_RETURN:
  case SDLK_KP_ENTER: return MusicSelectControlKey::Enter;
  case SDLK_ESCAPE: return MusicSelectControlKey::Escape;
  default: return std::nullopt;
  }
}

inline std::optional<MusicSelectCommandKey> musicSelectCommandKey(const SDL_KeyboardEvent &key) {
  const bool control = (key.mod & SDL_KMOD_CTRL) != 0;
  const bool shift = (key.mod & SDL_KMOD_SHIFT) != 0;
  switch (key.key) {
  case SDLK_F2: return MusicSelectCommandKey::UpdateFolder;
  case SDLK_F3:
    if (control && shift) return MusicSelectCommandKey::CopySha256;
    if (control) return MusicSelectCommandKey::CopyMd5;
    return MusicSelectCommandKey::OpenExplorer;
  case SDLK_F8: return MusicSelectCommandKey::AddFavoriteSong;
  case SDLK_F9: return MusicSelectCommandKey::AddFavoriteChart;
  case SDLK_F10: return MusicSelectCommandKey::AutoplayFolder;
  case SDLK_F11: return MusicSelectCommandKey::OpenIr;
  default: return std::nullopt;
  }
}
