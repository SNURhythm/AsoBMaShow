#include "ProfileSettingsPersistenceCoordinator.h"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>

namespace {
using player_settings::PresentationOrientation;
using player_settings::kPresentationOrientations;

skin::SkinDiagnostic failureDiagnostic(std::string code, std::string message) {
  return {.code = std::move(code),
          .message = std::move(message),
          .severity = skin::DiagnosticSeverity::Error};
}

skin::SkinProfileCommitResult unknownCommit(std::uint64_t ticket) {
  return {.status = skin::SkinProfileCommitResult::Status::RetryableFailure,
          .ticket = ticket,
          .failure = failureDiagnostic("skin_profile_ticket_unknown",
                                       "Skin profile ticket is not available")};
}

} // namespace

namespace skin {

ProfileInventoryMutationBarrier::ProfileInventoryMutationBarrier(
    std::function<void()> release)
    : release_(std::move(release)) {}

ProfileInventoryMutationBarrier::ProfileInventoryMutationBarrier(
    ProfileInventoryMutationBarrier &&other) noexcept
    : release_(std::move(other.release_)) {
  other.release_ = {};
}

ProfileInventoryMutationBarrier &ProfileInventoryMutationBarrier::operator=(
    ProfileInventoryMutationBarrier &&other) noexcept {
  if (this != &other) {
    release();
    release_ = std::move(other.release_);
    other.release_ = {};
  }
  return *this;
}

ProfileInventoryMutationBarrier::~ProfileInventoryMutationBarrier() {
  release();
}

void ProfileInventoryMutationBarrier::release() noexcept {
  if (!release_) {
    return;
  }
  auto release = std::move(release_);
  try {
    release();
  } catch (...) {
  }
}

} // namespace skin

namespace {
struct InventoryGateState {
  std::mutex mutex;
  std::condition_variable cv;
  std::uint64_t generation = 1;
  std::size_t activeFences = 0;
  bool mutationActive = false;
  bool stopping = false;
};
} // namespace

struct ProfileSettingsPersistenceCoordinator::Impl {
  struct SkinState {
    std::uint64_t generation = 1;
    std::uint64_t highWaterGeneration = 1;
    skin::SkinProfileSettings settings;
    std::optional<std::uint64_t> unresolvedTicket;
  };

  struct ProfileState {
    std::array<SkinState, 2> skins;
    AppSettings durableSettings;
    SkinState &skin(PresentationOrientation orientation) { return skins[static_cast<std::size_t>(orientation)]; }
    const SkinState &skin(PresentationOrientation orientation) const { return skins[static_cast<std::size_t>(orientation)]; }
  };

  struct WaitResult {
    std::mutex mutex;
    std::condition_variable cv;
    bool done = false;
    bool success = false;
    AppSettings settings;
    std::string error;
  };

  enum class JobKind { SkinCommit, FullSave, Flush, SnapshotAll };

  struct SnapshotInput {
    skin::SkinProfileId id;
    std::filesystem::path path;
    bool active = false;
  };

  struct Job {
    JobKind kind = JobKind::Flush;
    std::uint64_t ticket = 0;
    skin::SkinProfileId profileId;
    std::filesystem::path path;
    AppSettings settings;
    skin::SkinProfileSettings previousSkin;
    PresentationOrientation orientation = PresentationOrientation::Landscape;
    bool policyChanged = false;
    skin::SkinSafetyLevel previousPolicy = skin::SkinSafetyLevel::Standard;
    std::shared_ptr<WaitResult> waiter;
    std::uint64_t inventoryGeneration = 0;
    std::array<std::uint64_t, 2> skinGenerations{};
    std::vector<SnapshotInput> snapshotInputs;
  };

  PlayerProfileManager &manager;
  AppSettings &activeSettings;
  ProfileSettingsPersistenceDependencies dependencies;
  mutable std::mutex mutex;
  std::condition_variable cv;
  std::deque<Job> jobs;
  std::map<std::string, ProfileState, std::less<>> profiles;
  std::map<std::uint64_t, skin::SkinProfileCommitResult> commits;
  std::map<std::uint64_t, skin::AllSkinProfileSnapshotsResult> snapshots;
  std::set<std::uint64_t> pendingSnapshots;
  std::string activeProfileId;
  std::uint64_t nextTicket = 1;
  std::shared_ptr<InventoryGateState> inventoryGate =
      std::make_shared<InventoryGateState>();
  bool stopping = false;
  bool stopped = false;
  // Deliberately last: reverse destruction cannot tear down borrowed state
  // before shutdown has joined the worker.
  std::thread worker;

  Impl(PlayerProfileManager &managerValue, AppSettings &settingsValue,
       ProfileSettingsPersistenceDependencies dependencyValue)
      : manager(managerValue), activeSettings(settingsValue),
        dependencies(std::move(dependencyValue)),
        activeProfileId(manager.activeProfile().id) {
    for (auto orientation : kPresentationOrientations) {
      profiles[activeProfileId].skin(orientation).settings = activeSettings.presentation(orientation).skin;
    }
    profiles[activeProfileId].durableSettings = activeSettings;
    worker = std::thread([this] { run(); });
  }

  ~Impl() { shutdown(); }

  std::uint64_t allocateTicket() {
    if (nextTicket == 0) {
      ++nextTicket;
    }
    return nextTicket++;
  }

  skin::VersionedSkinProfileSettings
  snapshotLocked(const skin::SkinProfileId &profileId, PresentationOrientation orientation) const {
    const auto found = profiles.find(profileId.opaque);
    if (found == profiles.end()) {
      return {.profileId = profileId, .orientation = orientation};
    }
    return {.profileId = profileId,
            .generation = found->second.skin(orientation).generation,
            .settings = found->second.skin(orientation).settings,
            .orientation = orientation};
  }

  void enqueue(Job job) {
    jobs.push_back(std::move(job));
    cv.notify_one();
  }

  void completeWaiter(const std::shared_ptr<WaitResult> &waiter, bool success,
                      AppSettings settings, std::string error) {
    if (!waiter) {
      return;
    }
    std::lock_guard lock(waiter->mutex);
    waiter->success = success;
    waiter->settings = std::move(settings);
    waiter->error = std::move(error);
    waiter->done = true;
    waiter->cv.notify_all();
  }

  void restorePolicy(ProfileState &state, const Job &job) {
    if (job.policyChanged) {
      for (auto orientation : kPresentationOrientations) {
        state.skin(orientation).settings.safetyLevel = job.previousPolicy;
      }
    }
  }

  void processSkinCommit(Job &job) {
    AppSettings merged;
    bool alreadyDurable = false;
    {
      std::lock_guard lock(mutex);
      const auto state = profiles.find(job.profileId.opaque);
      if (state == profiles.end()) {
        return;
      }
      merged = state->second.durableSettings;
      alreadyDurable = merged.presentation(job.orientation).skin ==
                           job.settings.presentation(job.orientation).skin &&
                       merged.skinSafetyLevel == job.settings.skinSafetyLevel;
      merged.presentation(job.orientation).skin = job.settings.presentation(job.orientation).skin;
      merged.skinSafetyLevel = job.settings.skinSafetyLevel;
    }
    merged.sanitize();
    std::string error;
    // Keep normal generation and ticket ordering for in-flight Lua writers.
    const bool saved = alreadyDurable || dependencies.saveAtomic(job.path, merged, error);
    std::lock_guard lock(mutex);
    auto &state = profiles[job.profileId.opaque];
    skin::SkinProfileCommitResult result{
        .status = saved
                      ? skin::SkinProfileCommitResult::Status::Persisted
                      : skin::SkinProfileCommitResult::Status::RetryableFailure,
        .ticket = job.ticket,
        .snapshot = snapshotLocked(job.profileId, job.orientation),
    };
    if (!saved) {
      state.skin(job.orientation).settings = std::move(job.previousSkin);
      restorePolicy(state, job);
      result.snapshot = snapshotLocked(job.profileId, job.orientation);
      result.failure = failureDiagnostic(
          "skin_profile_save_failed",
          error.empty() ? "Skin profile settings could not be saved" : error);
    } else {
      state.durableSettings = std::move(merged);
    }
    commits[job.ticket] = std::move(result);
  }

  void processFullSave(Job &job) {
    {
      std::lock_guard lock(mutex);
      const auto state = profiles.find(job.profileId.opaque);
      if (state == profiles.end()) {
        completeWaiter(job.waiter, false, {}, "Skin profile is not bound");
        return;
      }
      for (auto orientation : kPresentationOrientations) {
        const auto &skin = state->second.skin(orientation);
        if (skin.generation == job.skinGenerations[static_cast<std::size_t>(orientation)]) {
          job.settings.presentation(orientation).skin = skin.settings;
        }
      }
      job.settings.skinSafetyLevel = job.settings.presentation(PresentationOrientation::Landscape).skin.safetyLevel;
    }
    job.settings.sanitize();
    std::string error;
    const bool saved = dependencies.saveAtomic(job.path, job.settings, error);
    if (saved) {
      std::lock_guard lock(mutex);
      const auto state = profiles.find(job.profileId.opaque);
      if (state != profiles.end()) {
        state->second.durableSettings = job.settings;
      }
    }
    completeWaiter(job.waiter, saved, std::move(job.settings),
                   saved ? std::string() : std::move(error));
  }

  bool snapshotWasCancelled(std::uint64_t ticket) {
    std::lock_guard lock(mutex);
    return stopping || !pendingSnapshots.contains(ticket);
  }

  void processSnapshotAll(Job &job) {
    skin::AllSkinProfileSnapshotsResult result;
    skin::ProfileInventorySnapshot inventory{.inventoryGeneration =
                                                 job.inventoryGeneration};
    const auto mutateIfCurrent = [&](auto &&mutation) {
      const auto gate = inventoryGate;
      std::lock_guard gateLock(gate->mutex);
      std::lock_guard lock(mutex);
      if (gate->stopping || stopping ||
          job.inventoryGeneration != gate->generation) {
        return false;
      }
      mutation();
      return true;
    };
    for (const auto &input : job.snapshotInputs) {
      if (snapshotWasCancelled(job.ticket)) {
        result.cancelled = true;
        break;
      }
      if (input.active) {
        if (!mutateIfCurrent(
                [&] {
                  for (auto orientation : kPresentationOrientations)
                    inventory.profiles.push_back(snapshotLocked(input.id, orientation));
                })) {
          result.cancelled = true;
          break;
        }
        continue;
      }
      const auto loaded = dependencies.loadSettings(input.path);
      if (loaded.status != AppSettingsLoadStatus::Loaded) {
        if (!mutateIfCurrent([] {})) {
          result.cancelled = true;
          break;
        }
        result.diagnostics.push_back(failureDiagnostic(
            "skin_profile_snapshot_load_failed",
            "Profile settings could not be loaded for " + input.id.opaque));
        continue;
      }
      if (!mutateIfCurrent([&] {
            auto [state, inserted] = profiles.try_emplace(input.id.opaque);
            for (auto orientation : kPresentationOrientations) {
              auto &slot = state->second.skin(orientation);
              const auto &loadedSkin = loaded.settings.presentation(orientation).skin;
              if (!inserted && (slot.settings != loadedSkin || state->second.durableSettings != loaded.settings)) {
                if (slot.highWaterGeneration == std::numeric_limits<std::uint64_t>::max()) {
                  result.diagnostics.push_back(failureDiagnostic(
                      "skin_profile_generation_exhausted", "Profile generations are exhausted during inventory refresh"));
                  return;
                }
                slot.generation = ++slot.highWaterGeneration;
              }
              slot.settings = loadedSkin;
              inventory.profiles.push_back(snapshotLocked(input.id, orientation));
            }
            state->second.durableSettings = loaded.settings;
          })) {
        result.cancelled = true;
        break;
      }
    }
    if (!result.cancelled && result.diagnostics.empty() &&
        inventory.profiles.size() == job.snapshotInputs.size() * 2) {
      std::set<std::string, std::less<>> capturedProfileIds;
      for (const auto &input : job.snapshotInputs) {
        capturedProfileIds.insert(input.id.opaque);
      }
      if (!mutateIfCurrent([&] {
            std::erase_if(profiles, [&capturedProfileIds](const auto &profile) {
              return !capturedProfileIds.contains(profile.first);
            });
          })) {
        result.cancelled = true;
      } else {
        std::sort(inventory.profiles.begin(), inventory.profiles.end(),
                  [](const auto &left, const auto &right) {
                    return std::tie(left.profileId, left.orientation) < std::tie(right.profileId, right.orientation);
                  });
        result.complete = true;
        result.inventory = std::move(inventory);
      }
    }
    std::lock_guard lock(mutex);
    if (pendingSnapshots.erase(job.ticket)) {
      snapshots[job.ticket] = std::move(result);
    }
  }

  void terminalizeWorkerFailure(Job &job, std::string message) {
    switch (job.kind) {
    case JobKind::SkinCommit: {
      std::lock_guard lock(mutex);
      auto state = profiles.find(job.profileId.opaque);
      if (state != profiles.end()) {
        state->second.skin(job.orientation).settings = std::move(job.previousSkin);
        restorePolicy(state->second, job);
      }
      commits[job.ticket] = {
          .status = skin::SkinProfileCommitResult::Status::RetryableFailure,
          .ticket = job.ticket,
          .snapshot = snapshotLocked(job.profileId, job.orientation),
          .failure = failureDiagnostic("skin_profile_worker_failure",
                                       std::move(message)),
      };
      return;
    }
    case JobKind::SnapshotAll: {
      std::lock_guard lock(mutex);
      if (pendingSnapshots.erase(job.ticket)) {
        snapshots[job.ticket] = {
            .diagnostics = {failureDiagnostic("skin_snapshot_worker_failure",
                                              std::move(message))}};
      }
      return;
    }
    case JobKind::FullSave:
    case JobKind::Flush:
      completeWaiter(job.waiter, false, {}, std::move(message));
      return;
    }
  }

  void run() noexcept {
    for (;;) {
      Job job;
      {
        std::unique_lock lock(mutex);
        cv.wait(lock, [&] { return stopping || !jobs.empty(); });
        if (jobs.empty()) {
          if (stopping) {
            return;
          }
          continue;
        }
        job = std::move(jobs.front());
        jobs.pop_front();
      }
      try {
        switch (job.kind) {
        case JobKind::SkinCommit:
          processSkinCommit(job);
          break;
        case JobKind::FullSave:
          processFullSave(job);
          break;
        case JobKind::Flush:
          completeWaiter(job.waiter, true, {}, {});
          break;
        case JobKind::SnapshotAll:
          processSnapshotAll(job);
          break;
        }
      } catch (const std::exception &error) {
        terminalizeWorkerFailure(job, error.what());
      } catch (...) {
        terminalizeWorkerFailure(job, "Unknown persistence failure");
      }
    }
  }

  void shutdown() noexcept {
    {
      std::lock_guard gateLock(inventoryGate->mutex);
      inventoryGate->stopping = true;
      inventoryGate->cv.notify_all();
    }
    {
      std::lock_guard lock(mutex);
      if (stopped || stopping) {
        return;
      }
      stopping = true;
      cv.notify_all();
    }
    if (worker.joinable()) {
      worker.join();
    }
    std::lock_guard lock(mutex);
    stopped = true;
  }
};

ProfileSettingsPersistenceCoordinator::ProfileSettingsPersistenceCoordinator(
    PlayerProfileManager &manager, AppSettings &activeSettings,
    ProfileSettingsPersistenceDependencies dependencies)
    : impl_(std::make_unique<Impl>(manager, activeSettings,
                                   std::move(dependencies))) {}

ProfileSettingsPersistenceCoordinator::
    ~ProfileSettingsPersistenceCoordinator() {
  shutdown();
}

skin::VersionedSkinProfileSettings
ProfileSettingsPersistenceCoordinator::snapshot(
    const skin::SkinProfileId &profileId, PresentationOrientation orientation) const {
  std::lock_guard lock(impl_->mutex);
  return impl_->snapshotLocked(profileId, orientation);
}

skin::SkinProfileCommitResult
ProfileSettingsPersistenceCoordinator::beginCommit(
    const skin::SkinProfileId &profileId, PresentationOrientation orientation, std::uint64_t expectedGeneration,
    skin::SkinProfileSettings candidate) {
  candidate.sanitize();
  const auto gate = impl_->inventoryGate;
  std::unique_lock gateLock(gate->mutex);
  gate->cv.wait(gateLock, [&] {
    return gate->stopping || (gate->activeFences == 0 && !gate->mutationActive);
  });
  std::lock_guard lock(impl_->mutex);
  auto found = impl_->profiles.find(profileId.opaque);
  if (gate->stopping || impl_->stopping || found == impl_->profiles.end()) {
    return {.status = skin::SkinProfileCommitResult::Status::RetryableFailure,
            .failure = failureDiagnostic("skin_profile_not_bound",
                                         "Skin profile is not bound")};
  }
  auto &profileState = found->second;
  auto &state = profileState.skin(orientation);
  if (state.generation != expectedGeneration) {
    return {.status = skin::SkinProfileCommitResult::Status::GenerationChanged,
            .generationChanged = true,
            .snapshot = impl_->snapshotLocked(profileId, orientation)};
  }
  if (std::any_of(profileState.skins.begin(), profileState.skins.end(), [](const auto &slot) { return slot.unresolvedTicket.has_value(); })) {
    return {.status = skin::SkinProfileCommitResult::Status::RetryableFailure,
            .snapshot = impl_->snapshotLocked(profileId, orientation),
            .failure = failureDiagnostic("skin_profile_commit_unresolved",
                                         "A profile commit is unresolved")};
  }

  const std::uint64_t ticket = impl_->allocateTicket();
  if (state.highWaterGeneration == std::numeric_limits<std::uint64_t>::max() ||
      (candidate.safetyLevel != state.settings.safetyLevel &&
       std::any_of(profileState.skins.begin(), profileState.skins.end(), [](const auto &slot) {
         return slot.highWaterGeneration == std::numeric_limits<std::uint64_t>::max();
       }))) {
    return {.status = skin::SkinProfileCommitResult::Status::RetryableFailure,
            .failure =
                failureDiagnostic("skin_profile_generation_exhausted",
                                  "Skin profile generations are exhausted")};
  }
  const std::uint64_t previousGeneration = state.generation;
  const std::uint64_t reservedGeneration = state.highWaterGeneration + 1;

  skin::SkinProfileSettings previous;
  skin::SkinProfileSettings activePrevious;
  skin::SkinProfileSettings activeCandidate;
  AppSettings full;
  Impl::Job job;
  skin::SkinProfileCommitResult pending;
  skin::SkinProfileCommitResult callerResult;
  skin::SkinProfileCommitResult admissionFailure;
  try {
    previous = state.settings;
    activePrevious = impl_->activeSettings.presentation(orientation).skin;
    activeCandidate = candidate;
    full = impl_->activeSettings;
    full.presentation(orientation).skin = candidate;
    full.skinSafetyLevel = candidate.safetyLevel;
    const skin::VersionedSkinProfileSettings nextSnapshot{
        .profileId = profileId,
        .generation = reservedGeneration,
        .settings = candidate,
        .orientation = orientation,
    };
    pending = {
        .status = skin::SkinProfileCommitResult::Status::Pending,
        .ticket = ticket,
        .snapshot = nextSnapshot,
    };
    callerResult = pending;
    admissionFailure = {
        .status = skin::SkinProfileCommitResult::Status::RetryableFailure,
        .snapshot = impl_->snapshotLocked(profileId, orientation),
        .failure = failureDiagnostic(
            "skin_profile_commit_admission_failed",
            "Skin profile commit admission failed before worker handoff"),
    };
    job = {.kind = Impl::JobKind::SkinCommit,
           .ticket = ticket,
           .profileId = profileId,
           .path = impl_->manager.pathsFor(profileId.opaque).settingsJson,
           .settings = std::move(full),
           .previousSkin = previous,
           .orientation = orientation,
           .policyChanged = candidate.safetyLevel != previous.safetyLevel,
           .previousPolicy = previous.safetyLevel};
    impl_->commits.emplace(ticket, std::move(pending));
    try {
      impl_->jobs.push_back(std::move(job));
    } catch (...) {
      impl_->commits.erase(ticket);
      throw;
    }
  } catch (...) {
    return admissionFailure.failure
               ? std::move(admissionFailure)
               : skin::SkinProfileCommitResult{
                     .status = skin::SkinProfileCommitResult::Status::
                         RetryableFailure,
                     .failure = failureDiagnostic(
                         "skin_profile_commit_admission_failed",
                         "Skin profile commit admission could not be "
                         "allocated")};
  }

  static_assert(std::is_nothrow_move_assignable_v<skin::SkinProfileSettings>);
  state.highWaterGeneration = reservedGeneration;
  state.generation = reservedGeneration;
  state.settings = std::move(candidate);
  state.unresolvedTicket = ticket;
  const bool policyChanged = state.settings.safetyLevel != previous.safetyLevel;
  const auto otherOrientation = orientation == PresentationOrientation::Landscape
                                    ? PresentationOrientation::Portrait : PresentationOrientation::Landscape;
  auto &other = profileState.skin(otherOrientation);
  const auto previousOtherGeneration = other.generation;
  if (policyChanged) {
    other.settings.safetyLevel = state.settings.safetyLevel;
    other.generation = ++other.highWaterGeneration;
  }
  const bool activeProfile = impl_->activeProfileId == profileId.opaque;
  if (activeProfile) {
    impl_->activeSettings.presentation(orientation).skin = std::move(activeCandidate);
    impl_->activeSettings.presentation(otherOrientation).skin.safetyLevel = state.settings.safetyLevel;
    impl_->activeSettings.skinSafetyLevel = state.settings.safetyLevel;
  }
  try {
    if (impl_->dependencies.afterSkinCommitStatePublished) {
      impl_->dependencies.afterSkinCommitStatePublished();
    }
  } catch (...) {
    if (activeProfile) {
      impl_->activeSettings.presentation(orientation).skin = std::move(activePrevious);
    }
    if (policyChanged) {
      other.settings.safetyLevel = previous.safetyLevel;
      other.generation = previousOtherGeneration;
      if (activeProfile) {
        impl_->activeSettings.presentation(otherOrientation).skin.safetyLevel = previous.safetyLevel;
        impl_->activeSettings.skinSafetyLevel = previous.safetyLevel;
      }
    }
    state.settings = std::move(previous);
    state.generation = previousGeneration;
    state.unresolvedTicket.reset();
    impl_->jobs.pop_back();
    impl_->commits.erase(ticket);
    return admissionFailure;
  }

  impl_->cv.notify_one();
  return callerResult;
}

skin::SkinProfileCommitResult
ProfileSettingsPersistenceCoordinator::pollCommit(std::uint64_t ticket) {
  std::lock_guard lock(impl_->mutex);
  const auto found = impl_->commits.find(ticket);
  if (found == impl_->commits.end()) {
    return unknownCommit(ticket);
  }
  if (found->second.status != skin::SkinProfileCommitResult::Status::Pending &&
      found->second.snapshot &&
      found->second.snapshot->profileId.opaque == impl_->activeProfileId) {
    for (auto orientation : kPresentationOrientations)
      impl_->activeSettings.presentation(orientation).skin = impl_->profiles.at(impl_->activeProfileId).skin(orientation).settings;
    impl_->activeSettings.skinSafetyLevel = found->second.snapshot->settings.safetyLevel;
  }
  return found->second;
}

void ProfileSettingsPersistenceCoordinator::acknowledgeCommit(
    std::uint64_t ticket) noexcept {
  try {
    std::lock_guard lock(impl_->mutex);
    const auto found = impl_->commits.find(ticket);
    if (found == impl_->commits.end() ||
        found->second.status ==
            skin::SkinProfileCommitResult::Status::Pending) {
      return;
    }
    if (found->second.snapshot) {
      auto state =
          impl_->profiles.find(found->second.snapshot->profileId.opaque);
      if (state != impl_->profiles.end() &&
          state->second.skin(found->second.snapshot->orientation).unresolvedTicket == ticket) {
        state->second.skin(found->second.snapshot->orientation).unresolvedTicket.reset();
      }
    }
    impl_->commits.erase(found);
  } catch (...) {
  }
}

std::uint64_t
ProfileSettingsPersistenceCoordinator::beginSnapshotAllProfiles() {
  const auto gate = impl_->inventoryGate;
  std::unique_lock gateLock(gate->mutex);
  std::unique_lock lock(impl_->mutex);
  const std::uint64_t ticket = impl_->allocateTicket();
  if (gate->stopping || impl_->stopping) {
    impl_->snapshots[ticket] = {.cancelled = true};
    return ticket;
  }
  const std::uint64_t generation = gate->generation;
  const std::string activeProfileId = impl_->activeProfileId;
  lock.unlock();
  gateLock.unlock();

  std::vector<Impl::SnapshotInput> inputs;
  for (const auto &profile : impl_->manager.listProfiles()) {
    auto id = skin::makeSkinProfileId(profile.id);
    if (!id) {
      continue;
    }
    inputs.push_back({.id = *id,
                      .path = impl_->manager.pathsFor(profile.id).settingsJson,
                      .active = profile.id == activeProfileId});
  }
  try {
    if (impl_->dependencies.afterSnapshotInputsCaptured) {
      impl_->dependencies.afterSnapshotInputsCaptured();
    }
  } catch (...) {
  }
  gateLock.lock();
  lock.lock();
  if (gate->stopping || impl_->stopping || generation != gate->generation) {
    impl_->snapshots[ticket] = {.cancelled = true};
    return ticket;
  }
  impl_->pendingSnapshots.insert(ticket);
  impl_->enqueue({.kind = Impl::JobKind::SnapshotAll,
                  .ticket = ticket,
                  .inventoryGeneration = generation,
                  .snapshotInputs = std::move(inputs)});
  return ticket;
}

std::optional<skin::AllSkinProfileSnapshotsResult>
ProfileSettingsPersistenceCoordinator::pollSnapshotAllProfiles(
    std::uint64_t ticket) {
  std::lock_guard lock(impl_->mutex);
  const auto found = impl_->snapshots.find(ticket);
  if (found == impl_->snapshots.end()) {
    return std::nullopt;
  }
  auto result = std::move(found->second);
  impl_->snapshots.erase(found);
  return result;
}

void ProfileSettingsPersistenceCoordinator::cancelSnapshotAllProfiles(
    std::uint64_t ticket) noexcept {
  try {
    std::lock_guard lock(impl_->mutex);
    // Explicit cancellation abandons delivery, including a completion
    // racing the caller. Worker-side inventory invalidation remains pollable.
    impl_->pendingSnapshots.erase(ticket);
    impl_->snapshots.erase(ticket);
  } catch (...) {
  }
}

std::optional<skin::ProfileInventoryCommitFence>
ProfileSettingsPersistenceCoordinator::tryAcquireInventoryCommitFence(
    const skin::ProfileInventorySnapshot &inventory) {
  const auto gate = impl_->inventoryGate;
  std::lock_guard gateLock(gate->mutex);
  std::lock_guard lock(impl_->mutex);
  if (gate->stopping || impl_->stopping || gate->mutationActive ||
      inventory.inventoryGeneration != gate->generation ||
      inventory.profiles.size() != impl_->profiles.size() * 2) {
    return std::nullopt;
  }
  std::set<std::pair<std::string, PresentationOrientation>> captured;
  for (const auto &profile : inventory.profiles) {
    if (!captured.emplace(profile.profileId.opaque, profile.orientation).second) {
      return std::nullopt;
    }
    const auto found = impl_->profiles.find(profile.profileId.opaque);
    if (found == impl_->profiles.end() ||
        found->second.skin(profile.orientation).generation != profile.generation) {
      return std::nullopt;
    }
  }
  ++gate->activeFences;
  return skin::ProfileInventoryCommitFence([gate] {
    std::lock_guard lock(gate->mutex);
    if (gate->activeFences != 0) {
      --gate->activeFences;
    }
    gate->cv.notify_all();
  });
}

skin::ProfileInventoryMutationBarrier
ProfileSettingsPersistenceCoordinator::beginInventoryMutation() {
  const auto gate = impl_->inventoryGate;
  std::unique_lock lock(gate->mutex);
  gate->cv.wait(lock, [&] { return gate->stopping || !gate->mutationActive; });
  if (gate->stopping) {
    return skin::ProfileInventoryMutationBarrier([] {});
  }
  gate->mutationActive = true;
  ++gate->generation;
  gate->cv.wait(lock,
                [&] { return gate->stopping || gate->activeFences == 0; });
  return skin::ProfileInventoryMutationBarrier([gate] {
    std::lock_guard lock(gate->mutex);
    if (gate->mutationActive) {
      gate->mutationActive = false;
      ++gate->generation;
    }
    gate->cv.notify_all();
  });
}

void ProfileSettingsPersistenceCoordinator::finishInventoryMutation(
    skin::ProfileInventoryMutationBarrier &&barrier) noexcept {
  barrier.release();
}

bool ProfileSettingsPersistenceCoordinator::saveActiveSettingsAndWait(
    const skin::SkinProfileId &profileId, AppSettings &settings,
    std::string &error) {
  auto waiter = std::make_shared<Impl::WaitResult>();
  {
    const auto gate = impl_->inventoryGate;
    std::unique_lock gateLock(gate->mutex);
    gate->cv.wait(gateLock, [&] {
      return gate->stopping ||
             (gate->activeFences == 0 && !gate->mutationActive);
    });
    std::lock_guard lock(impl_->mutex);
    if (gate->stopping || impl_->stopping ||
        profileId.opaque != impl_->activeProfileId) {
      error = "The requested profile is not the bound active profile";
      return false;
    }
    impl_->enqueue(
        {.kind = Impl::JobKind::FullSave,
         .profileId = profileId,
         .path = impl_->manager.pathsFor(profileId.opaque).settingsJson,
         .settings = settings,
         .waiter = waiter,
         .skinGenerations = {impl_->profiles.at(profileId.opaque).skin(PresentationOrientation::Landscape).generation,
                             impl_->profiles.at(profileId.opaque).skin(PresentationOrientation::Portrait).generation}});
  }
  try {
    if (impl_->dependencies.afterFullSaveAdmitted) {
      impl_->dependencies.afterFullSaveAdmitted();
    }
  } catch (...) {
  }
  std::unique_lock waitLock(waiter->mutex);
  waiter->cv.wait(waitLock, [&] { return waiter->done; });
  if (!waiter->success) {
    error = std::move(waiter->error);
    return false;
  }
  settings = waiter->settings;
  {
    std::lock_guard lock(impl_->mutex);
    const auto state = impl_->profiles.find(profileId.opaque);
    if (profileId.opaque == impl_->activeProfileId &&
        state != impl_->profiles.end()) {
      for (auto orientation : kPresentationOrientations)
        settings.presentation(orientation).skin = state->second.skin(orientation).settings;
      settings.skinSafetyLevel = settings.presentation().skin.safetyLevel;
      settings.setActivePresentationOrientation(impl_->activeSettings.activePresentationOrientation());
      impl_->activeSettings = settings;
    }
  }
  return true;
}

bool ProfileSettingsPersistenceCoordinator::flushProfileAndWait(
    const skin::SkinProfileId &profileId, std::string &error) {
  auto waiter = std::make_shared<Impl::WaitResult>();
  {
    std::lock_guard lock(impl_->mutex);
    if (impl_->stopping || !impl_->profiles.contains(profileId.opaque)) {
      error = "Skin profile is not available";
      return false;
    }
    impl_->enqueue({.kind = Impl::JobKind::Flush,
                    .profileId = profileId,
                    .waiter = waiter});
  }
  std::unique_lock waitLock(waiter->mutex);
  waiter->cv.wait(waitLock, [&] { return waiter->done; });
  error = std::move(waiter->error);
  return waiter->success;
}

void ProfileSettingsPersistenceCoordinator::bindCommittedActiveProfile(
    skin::SkinProfileId profileId, AppSettings &settings) {
  settings.sanitize();
  const auto gate = impl_->inventoryGate;
  std::unique_lock gateLock(gate->mutex);
  gate->cv.wait(gateLock, [&] {
    return gate->stopping || (gate->activeFences == 0 && !gate->mutationActive);
  });
  if (gate->stopping) {
    return;
  }
  std::lock_guard lock(impl_->mutex);
  auto &state = impl_->profiles[profileId.opaque];
  for (auto orientation : kPresentationOrientations) {
    auto &slot = state.skin(orientation);
    slot.highWaterGeneration = std::max(slot.highWaterGeneration, slot.generation);
    slot.generation = ++slot.highWaterGeneration;
    slot.settings = settings.presentation(orientation).skin;
  }
  state.durableSettings = settings;
  impl_->activeProfileId = profileId.opaque;
  impl_->activeSettings = settings;
  ++gate->generation;
}

void ProfileSettingsPersistenceCoordinator::shutdown() noexcept {
  if (impl_) {
    impl_->shutdown();
  }
}
