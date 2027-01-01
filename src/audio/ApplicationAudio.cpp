#include "ApplicationAudio.h"
#include "../RAII.h"

namespace audio {
ApplicationAudio::ApplicationAudio(Stopwatch *clock)
    : ApplicationAudio(clock, CreatePlatformBackendFactory()) {}

ApplicationAudio::ApplicationAudio(Stopwatch *clock, std::unique_ptr<IBackendFactory> factory)
    : output_(std::move(factory)),
      gameplay_(clock, output_.createSubmixFactory(0)),
      system_(&systemClock_, output_.createSubmixFactory(1)) {}

Capabilities ApplicationAudio::capabilities() const { return output_.capabilities(); }
RuntimeState ApplicationAudio::runtimeState() const { return output_.runtimeState(); }
std::optional<bool> ApplicationAudio::outputIsBluetooth(bool refresh) const {
  return output_.outputIsBluetooth(refresh);
}

bool ApplicationAudio::restart(const StreamRequest &request, std::string &error) {
  error.clear();
  // Exclude producers across the whole output transaction. A system play or
  // disposal cannot restart a node while either PCM store is being converted.
  std::scoped_lock lock(gameplay_.deviceLifecycleMutex, system_.deviceLifecycleMutex);
  for (auto *processor : {&gameplay_, &system_}) {
    const auto stopped = processor->suspendRenderingWithLifecycleLocked();
    if (!stopped.success) { error = stopped.diagnostic; return false; }
  }
  if (!output_.reopen(request, error)) return false;
  ScopeExit rollback([&] {
    // Conversion can fail before native start, or start can run callbacks
    // before reporting failure. Neither case may leave a deferred stream.
    (void)gameplay_.suspendRenderingWithLifecycleLocked();
    (void)system_.suspendRenderingWithLifecycleLocked();
    output_.cancelReconfiguration();
  });
  if (!gameplay_.restartWithLifecycleLocked(request, error) ||
      !system_.restartWithLifecycleLocked(request, error) ||
      !output_.start(error)) return false;
  rollback.dismiss();
  return true;
}

bool ApplicationAudio::restore(const RuntimeState &previous, std::string &error) {
  return restart(previous.request, error);
}
void ApplicationAudio::setVolumes(const Volumes &volumes) {
  gameplay_.setVolumes(volumes);
  // Legacy System voices retain their complete source gain (including Lua's
  // multiplier). SFX buses apply master and category volume in the mixer.
  system_.setVolumes(volumes);
}
void ApplicationAudio::setMonoAudio(bool enabled) {
  gameplay_.setMonoAudio(enabled);
  system_.setMonoAudio(enabled);
}
void ApplicationAudio::setApplicationSuspended(bool suspended) noexcept {
  gameplay_.setApplicationSuspended(suspended);
  system_.setApplicationSuspended(suspended);
}
}
