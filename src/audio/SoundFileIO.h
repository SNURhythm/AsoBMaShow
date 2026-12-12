#pragma once

#include "../RAII.h"

#include <cstdio>
#include <filesystem>
#include <sndfile.h>

namespace asobmashow::audio {

using SoundFileHandle = UniqueResource<SNDFILE, sf_close>;

constexpr sf_count_t seekVirtualSoundFile(sf_count_t &position, sf_count_t length,
                                          sf_count_t offset, int whence) noexcept {
  sf_count_t base;
  switch (whence) {
  case SEEK_SET: base = 0; break;
  case SEEK_CUR: base = position; break;
  case SEEK_END: base = length; break;
  default: return -1;
  }
  // Check the displacement before adding it. Even negating the most negative
  // offset would overflow, so only negate the nonnegative base.
  if (base < 0 || base > length || offset < -base || offset > length - base) {
    return -1;
  }
  position = base + offset;
  return position;
}

inline SNDFILE *openSoundFile(const std::filesystem::path &path, int mode,
                              SF_INFO &info) {
#ifdef _WIN32
  return sf_wchar_open(path.wstring().c_str(), mode, &info);
#else
  return sf_open(path.string().c_str(), mode, &info);
#endif
}

inline SoundFileHandle openSoundFileHandle(const std::filesystem::path &path,
                                           int mode, SF_INFO &info) {
  return SoundFileHandle(openSoundFile(path, mode, info));
}

} // namespace asobmashow::audio
