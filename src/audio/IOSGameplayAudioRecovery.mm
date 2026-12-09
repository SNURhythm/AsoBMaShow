#include "../targets.h"
#if TARGET_OS_IOS || TARGET_OS_SIMULATOR
#include "IOSGameplayAudioRecovery.h"
#import <AVFoundation/AVFoundation.h>
#include <atomic>

namespace audio {
namespace {
enum class Resume { None, Player, Automatic };
std::atomic<Resume> pending{Resume::None};
}

bool IOSGameplayAudioProgress::shouldCheckOutput(
    bool playing, long long songMicros, std::uint64_t nowMillis) {
  if (!playing || pending.load() != Resume::None) {
    nextCheckMillis = 0;
    return false;
  }
  if (nowMillis < nextCheckMillis) return false;
  const bool stalled = nextCheckMillis != 0 && songMicros == lastSongMicros;
  lastSongMicros = songMicros;
  nextCheckMillis = nowMillis + 1000;
  return stalled;
}

void observeIOSGameplayAudioInterruptions() {
  static dispatch_once_t once;
  dispatch_once(&once, ^{
    [[NSNotificationCenter defaultCenter] addObserverForName:AVAudioSessionInterruptionNotification
        object:AVAudioSession.sharedInstance queue:nil usingBlock:^(NSNotification *notification) {
      const auto type = [notification.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue];
      const auto options = [notification.userInfo[AVAudioSessionInterruptionOptionKey] unsignedIntegerValue];
      const bool automatic = type == AVAudioSessionInterruptionTypeEnded &&
                             (options & AVAudioSessionInterruptionOptionShouldResume);
      pending.store(automatic ? Resume::Automatic : Resume::Player);
    }];
  });
}

bool recoverIOSGameplayAudioIfNeeded(
    bool playerRequested, const std::function<playback::BackendOperationResult()> &startOutput) {
  auto request = pending.load();
  if (request == Resume::None || (request == Resume::Player && !playerRequested)) return true;
  if (!pending.compare_exchange_strong(request, Resume::None)) return true;

  // Miniaudio stops its RemoteIO device on interruption. Reactivate the session
  // before starting that same output, retaining its mixer, voices and song clock.
  NSError *error = nil;
  if ([AVAudioSession.sharedInstance setActive:YES error:&error]) {
    const auto result = startOutput();
    if (result.success) return true;
    NSLog(@"Gameplay audio restart failed: %s", result.diagnostic.c_str());
  } else {
    NSLog(@"Gameplay audio session reactivation failed: %@", error);
  }
  // Permit an explicit retry without overriding a newer system notification.
  request = Resume::None;
  pending.compare_exchange_strong(request, Resume::Player);
  return false;
}
}
#endif
