#pragma once

#include "AudioMix.h"
#include <functional>

namespace audio {

// The iOS application owner registers once. Notifications only publish intent.
void observeIOSGameplayAudioInterruptions();
bool recoverIOSGameplayAudioIfNeeded(
    bool playerRequested, const std::function<playback::BackendOperationResult()> &startOutput);

}
