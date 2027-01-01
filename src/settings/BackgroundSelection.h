#pragma once

#include "../AppSettings.h"

namespace background_selection {

// Old profiles can contain two different answers. Project what is actually
// played and preserve the extra AUTO state while playback is enabled.
inline int playbackIndex(const AppSettings &settings) {
  if (!settings.bgaEnabled) return 2;
  return settings.skinBgaMode == 1 ? 1 : 0;
}

inline int aspectIndex(AppSettings::BgaDisplayMode mode) {
  switch (mode) {
  case AppSettings::BgaDisplayMode::Stretch: return 0;
  case AppSettings::BgaDisplayMode::NoExpand: return 2;
  default: return 1; // Fit and Fill share the same skin image.
  }
}

inline void togglePlayback(AppSettings &settings) {
  settings.bgaEnabled = !settings.bgaEnabled;
  settings.skinBgaMode = settings.bgaEnabled ? 0 : 2;
}

inline void setAspect(AppSettings &settings, AppSettings::BgaDisplayMode mode) {
  settings.bgaDisplayMode = mode;
  settings.skinBgaExpandMode = aspectIndex(mode);
}

} // namespace background_selection
