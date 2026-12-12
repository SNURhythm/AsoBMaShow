#pragma once

#include "AudioMix.h"
#include <cstdint>
#include <functional>

namespace audio {

// The iOS application owner registers once. Notifications only publish intent.
void observeIOSGameplayAudioInterruptions();
bool recoverIOSGameplayAudioIfNeeded(
    bool playerRequested, const std::function<playback::BackendOperationResult()> &startOutput);

class IOSGameplayAudioProgress {
public:
  bool shouldCheckOutput(bool playing, long long songMicros, std::uint64_t nowMillis);
private:
  std::uint64_t nextCheckMillis = 0;
  long long lastSongMicros = 0;
};

}
