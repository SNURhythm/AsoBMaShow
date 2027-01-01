#include "ProfileSessionCoordinator.h"

#include "AppSettingsStore.h"
#include "ProfileDatabaseActivity.h"
#include "RAII.h"
#include "repositories/ReplayRepository.h"
#include "repositories/ScoreRepository.h"
#include "input/InputProfileStore.h"
#include "replay/ReplayFileReconciler.h"

#include <SDL3/SDL_log.h>

#include <chrono>
#include <exception>
#include <utility>

namespace {
ProfileSwitchResult switchFailure(ProfileError error, std::string message) {
  return {.error = error, .message = std::move(message)};
}

ProfileSwitchResult switchSuccess(std::string message = {}) {
  return {.message = std::move(message)};
}

void appendRollbackError(std::string &message, std::string_view operation,
                         const std::exception &error) {
  if (!message.empty()) {
    message += "; ";
  }
  message += std::string(operation) + ": " + error.what();
}

void appendRollbackError(std::string &message, std::string_view operation,
                         const std::string &error) {
  if (!message.empty()) {
    message += "; ";
  }
  message += std::string(operation) + ": " + error;
}
} // namespace

ProfileSessionCoordinator::ProfileSessionCoordinator(
    PlayerProfileManager &manager, ScoreRepository &score,
    ReplayRepository &replay, Blocker blocker, ApplyInput applyInput,
    RestoreInput restoreInput, RefreshCaches refreshCaches,
    ProfileSessionDependencies dependencies)
    : manager_(manager), score_(score), replay_(replay),
      blocker_(std::move(blocker)), applyInput_(std::move(applyInput)),
      restoreInput_(std::move(restoreInput)),
      refreshCaches_(std::move(refreshCaches)),
      dependencies_(std::move(dependencies)) {
  if (!dependencies_.saveSettings) {
    dependencies_.saveSettings = [](std::string_view, AppSettings &,
                                    std::string &error) {
      error = "profile-owned settings persistence is not configured";
      return false;
    };
  }
  if (!dependencies_.saveInput) {
    dependencies_.saveInput = [](const std::filesystem::path &,
                                 std::string &error) {
      error = "active input profile persistence is not configured";
      return false;
    };
  }
  if (!dependencies_.bindScore) {
    dependencies_.bindScore =
        [](ScoreRepository &helper, const std::filesystem::path &path,
           std::string &error) { return helper.BindDatabasePath(path, error); };
  }
  if (!dependencies_.bindReplay) {
    dependencies_.bindReplay =
        [](ReplayRepository &helper, const std::filesystem::path &path,
           std::string &error) { return helper.BindDatabasePath(path, error); };
  }
  if (!dependencies_.recoverPendingResults) {
    dependencies_.recoverPendingResults = [] {
      return replay::ChartReplayRecoverySummary{};
    };
  }
  if (!dependencies_.pauseProfileServices) {
    dependencies_.pauseProfileServices = [](std::string &) { return true; };
  }
  if (!dependencies_.activateProfileServices) {
    dependencies_.activateProfileServices = [](std::string_view,
                                               const AppSettings &,
                                               std::string &) { return true; };
  }
  if (!dependencies_.restoreProfileServices) {
    dependencies_.restoreProfileServices = [](std::string_view,
                                              const AppSettings &,
                                              std::string &) { return true; };
  }
  if (!dependencies_.activeProfileCommitted) {
    dependencies_.activeProfileCommitted = [](std::string_view, AppSettings &) {
    };
  }
}

void ProfileSessionCoordinator::suspendSession() {
  recoveryRequired_ = true;
  score_.SetSessionSuspended(true);
  replay_.SetSessionSuspended(true);
}

ProfileSwitchResult ProfileSessionCoordinator::recoverSession(
    AppSettings &currentSettings) {
  std::string error;
  const auto blocked = [&] {
    suspendSession();
    return switchFailure(ProfileError::SwitchBlocked,
                         "Profile recovery is required: " + error);
  };
  try {
    if (!dependencies_.pauseProfileServices(error)) return blocked();
    profile_database_activity::SwitchGuard guard;
    if (!guard.ownsLock()) {
      return switchFailure(ProfileError::SwitchBlocked,
                           "A score or replay database operation is active.");
    }
    const PlayerProfile owner = manager_.activeProfile();
    const auto paths = manager_.pathsFor(owner.id);
    const auto validated = manager_.validateProfileForActivation(owner.id);
    if (!validated.ok()) {
      error = validated.message;
      return blocked();
    }
    if (!manager_.restoreSwitchSelection(owner, error) ||
        !score_.BindDatabasePath(paths.scoresDb, error) ||
        !replay_.BindDatabasePath(paths.replaysDb, error)) {
      return blocked();
    }
    const auto settings = AppSettingsStore::Load(paths.settingsJson);
    if (settings.status != AppSettingsLoadStatus::Loaded) {
      error = "Unable to restore profile settings.";
      return blocked();
    }
    if (dependencies_.beforeInputReplacement) dependencies_.beforeInputReplacement();
    if (!applyInput_ || !applyInput_(paths.inputJson, error)) return blocked();
    const auto orientation = currentSettings.activePresentationOrientation();
    currentSettings = settings.settings;
    currentSettings.setActivePresentationOrientation(orientation);
    // Only this thread can access the rebound repositories until the switch
    // guard is released. Service restoration may need synchronous DB access.
    auto onFailure = makeScopeExit([&] { suspendSession(); });
    score_.SetSessionSuspended(false);
    replay_.SetSessionSuspended(false);
    if (refreshCaches_) refreshCaches_();
    if (!dependencies_.restoreProfileServices(owner.id, currentSettings, error) ||
        manager_.activeProfile().id != owner.id ||
        score_.GetDatabasePath() != paths.scoresDb ||
        replay_.GetDatabasePath() != paths.replaysDb) {
      return blocked();
    }
    dependencies_.activeProfileCommitted(owner.id, currentSettings);
    recoveryRequired_ = false;
    onFailure.dismiss();
    return switchSuccess();
  } catch (const std::exception &failure) {
    error = failure.what();
  } catch (...) {
    error = "Unable to restore the previous profile.";
  }
  return blocked();
}

ProfileSwitchResult
ProfileSessionCoordinator::switchTo(std::string_view requestedProfileId,
                                    AppSettings &currentSettings) {
  // The caller can hold selection text in a row rebuilt by a switch callback.
  const std::string profileId(requestedProfileId);
  if (blocker_) {
    try {
      if (const auto reason = blocker_(); reason.has_value()) {
        return switchFailure(ProfileError::SwitchBlocked, *reason);
      }
    } catch (const std::exception &error) {
      return switchFailure(ProfileError::SwitchBlocked,
                           "Unable to evaluate profile switch blockers: " +
                               std::string(error.what()));
    }
  }

  const PlayerProfile previous = manager_.activeProfile();
  const std::string oldProfileId = previous.id;
  const auto oldPaths = manager_.activePaths();
  if (ready() && oldProfileId == profileId) {
    profile_database_activity::SwitchGuard guard;
    if (!guard.ownsLock()) {
      return switchFailure(ProfileError::SwitchBlocked,
                           "A score or replay database operation is active.");
    }
    if (score_.GetDatabasePath() != oldPaths.scoresDb ||
        replay_.GetDatabasePath() != oldPaths.replaysDb) {
      suspendSession();
    }
  }
  if (!ready()) {
    const auto recovery = recoverSession(currentSettings);
    if (!recovery.ok()) return recovery;
  }
  if (oldProfileId == profileId) {
    return switchSuccess();
  }

  ProfileResult target;
  try {
    target = manager_.validateProfileForActivation(profileId);
  } catch (const std::exception &error) {
    return switchFailure(ProfileError::IoFailure,
                         "Unable to validate target profile: " +
                             std::string(error.what()));
  }
  if (!target.ok()) {
    return switchFailure(target.error, target.message);
  }
  const PlayerProfilePaths targetPaths = manager_.pathsFor(profileId);
  const auto targetSettings = AppSettingsStore::Load(targetPaths.settingsJson);
  if (targetSettings.status == AppSettingsLoadStatus::FutureVersion) {
    return switchFailure(ProfileError::FutureVersion,
                         "Target profile settings are newer than supported.");
  }
  if (targetSettings.status != AppSettingsLoadStatus::Loaded) {
    return switchFailure(ProfileError::IntegrityFailure,
                         "Target profile settings could not be loaded.");
  }
  const auto targetInput = InputProfileStore::load(targetPaths.inputJson);
  if (targetInput.status == InputProfileLoadStatus::FutureVersion) {
    return switchFailure(ProfileError::FutureVersion,
                         "Target input profile is newer than supported.");
  }
  if (targetInput.status != InputProfileLoadStatus::Loaded) {
    return switchFailure(ProfileError::IntegrityFailure,
                         "Target input profile could not be loaded.");
  }

  const std::filesystem::path oldScorePath = oldPaths.scoresDb;
  const std::filesystem::path oldReplayPath = oldPaths.replaysDb;
  const AppSettings oldSettings = currentSettings;
  bool inputApplyAttempted = false;

  const auto restoreProfileServices = [&](std::string &message) {
    try {
      std::string restoreError;
      if (dependencies_.restoreProfileServices(oldProfileId, oldSettings,
                                               restoreError)) return;
      appendRollbackError(message, "unable to restore profile services",
                          restoreError);
    } catch (const std::exception &error) {
      appendRollbackError(message, "unable to restore profile services", error);
    } catch (...) {
      appendRollbackError(message, "unable to restore profile services",
                          "unknown failure");
    }
    suspendSession();
  };

  std::string serviceError;
  try {
    if (!dependencies_.pauseProfileServices(serviceError)) {
      std::string message = "Unable to pause profile services: " + serviceError;
      restoreProfileServices(message);
      return switchFailure(ProfileError::SwitchBlocked, std::move(message));
    }
  } catch (const std::exception &error) {
    std::string message =
        "Unable to pause profile services: " + std::string(error.what());
    restoreProfileServices(message);
    return switchFailure(ProfileError::SwitchBlocked, std::move(message));
  } catch (...) {
    std::string message = "Unable to pause profile services: unknown failure";
    restoreProfileServices(message);
    return switchFailure(ProfileError::SwitchBlocked, std::move(message));
  }

  profile_database_activity::SwitchGuard databaseGuard;
  if (!databaseGuard.ownsLock()) {
    std::string message = "A score or replay database operation is active.";
    restoreProfileServices(message);
    return switchFailure(ProfileError::SwitchBlocked, std::move(message));
  }
  if (score_.GetDatabasePath() != oldScorePath ||
      replay_.GetDatabasePath() != oldReplayPath) {
    suspendSession();
    return switchFailure(ProfileError::SwitchBlocked,
                         "Profile database bindings need recovery. Retry the switch.");
  }

  // Suspension must happen while the switch still excludes other DB users,
  // even if an unexpected exception interrupts recovery itself.
  auto suspendUnfinished = makeScopeExit([&] { suspendSession(); });
  auto rollback = [&](ProfileError error, std::string message) {
    bool restored = true;
    if (manager_.activeProfile().id != oldProfileId) {
      try {
        const ProfileResult restoredProfile =
            manager_.commitActiveProfile(oldProfileId);
        if (!restoredProfile.ok()) {
          appendRollbackError(message, "unable to restore active profile",
                              restoredProfile.message);
        }
      } catch (const std::exception &restoreError) {
        appendRollbackError(message, "unable to restore active profile",
                            restoreError);
      } catch (...) {
        appendRollbackError(message, "unable to restore active profile",
                            "unknown failure");
      }
      if (manager_.activeProfile().id != oldProfileId) {
        std::string detail;
        if (!manager_.restoreSwitchSelection(previous, detail)) {
          restored = false;
          appendRollbackError(message, "unable to recover active selection", detail);
        }
      }
    }
    std::string databaseError;
    if (!score_.BindDatabasePath(oldScorePath, databaseError)) {
      restored = false;
      appendRollbackError(message, "unable to restore score database",
                          databaseError);
      score_.SetDatabasePath(oldScorePath);
    }
    databaseError.clear();
    if (!replay_.BindDatabasePath(oldReplayPath, databaseError)) {
      restored = false;
      appendRollbackError(message, "unable to restore replay database",
                          databaseError);
      replay_.SetDatabasePath(oldReplayPath);
    }
    currentSettings = oldSettings;
    if (inputApplyAttempted && !restoreInput_) {
      restored = false;
      appendRollbackError(message, "unable to restore input profile",
                          "input restoration is not configured");
    } else if (inputApplyAttempted) {
      try {
        if (dependencies_.beforeInputReplacement) {
          dependencies_.beforeInputReplacement();
        }
        restoreInput_(oldPaths.inputJson);
      } catch (const std::exception &restoreError) {
        restored = false;
        appendRollbackError(message, "unable to restore input profile",
                            restoreError);
      } catch (...) {
        restored = false;
        appendRollbackError(message, "unable to restore input profile",
                            "unknown failure");
      }
    }
    if (refreshCaches_) {
      try {
        refreshCaches_();
      } catch (const std::exception &refreshError) {
        restored = false;
        appendRollbackError(message, "unable to refresh restored caches",
                            refreshError);
      } catch (...) {
        restored = false;
        appendRollbackError(message, "unable to refresh restored caches",
                            "unknown failure");
      }
    }
    if (restored && manager_.activeProfile().id == oldProfileId &&
        score_.GetDatabasePath() == oldScorePath &&
        replay_.GetDatabasePath() == oldReplayPath) {
      restoreProfileServices(message);
      suspendUnfinished.dismiss();
    }
    return switchFailure(error, std::move(message));
  };

  std::string errorMessage;
  try {
    errorMessage.clear();
    if (!dependencies_.saveSettings(oldProfileId, currentSettings,
                                    errorMessage)) {
      return rollback(ProfileError::IoFailure,
                      "Unable to save current profile settings: " +
                          errorMessage);
    }
  } catch (const std::exception &error) {
    return rollback(ProfileError::IoFailure,
                    "Unable to save current profile settings: " +
                        std::string(error.what()));
  }
  try {
    errorMessage.clear();
    if (!dependencies_.saveInput(oldPaths.inputJson, errorMessage)) {
      return rollback(ProfileError::IoFailure,
                      "Unable to save current input profile: " + errorMessage);
    }
  } catch (const std::exception &error) {
    return rollback(ProfileError::IoFailure,
                    "Unable to save current input profile: " +
                        std::string(error.what()));
  }
  try {
    errorMessage.clear();
    if (!dependencies_.bindScore(score_, targetPaths.scoresDb, errorMessage)) {
      return rollback(ProfileError::IoFailure,
                      "Unable to bind target score database: " + errorMessage);
    }
  } catch (const std::exception &error) {
    return rollback(ProfileError::IoFailure,
                    "Unable to bind target score database: " +
                        std::string(error.what()));
  }

  try {
    errorMessage.clear();
    if (!dependencies_.bindReplay(replay_, targetPaths.replaysDb,
                                  errorMessage)) {
      return rollback(ProfileError::IoFailure,
                      "Unable to bind target replay database: " + errorMessage);
    }
  } catch (const std::exception &error) {
    return rollback(ProfileError::IoFailure,
                    "Unable to bind target replay database: " +
                        std::string(error.what()));
  }

  const auto ownsTargetDatabases = [&] {
    return score_.GetDatabasePath() == targetPaths.scoresDb &&
           replay_.GetDatabasePath() == targetPaths.replaysDb;
  };
  if (!ownsTargetDatabases()) {
    return rollback(ProfileError::IoFailure,
                    "Target databases do not belong to the selected profile.");
  }
  const auto replayReconciliation = replay::reconcileProfileReplayFiles(
      replay_, std::chrono::system_clock::now() - std::chrono::hours(24));
  if (const auto notice = replayReconciliation.manualCleanupNotice(); !notice.empty()) {
    SDL_Log("%s", notice.c_str());
  }
  for (const auto &failure : replayReconciliation.failures) {
    SDL_Log("Replay reconciliation deferred after profile switch: %s",
            failure.c_str());
  }

  std::string recoveryWarning;
  try {
    replay::ChartReplayRecoverySummary recovery =
        dependencies_.recoverPendingResults();
    if (recovery.pending != 0 || recovery.conflicts != 0) {
      recoveryWarning = replay::chartReplayRecoveryUserMessage();
    }
  } catch (const std::exception &) {
    recoveryWarning = replay::chartReplayRecoveryUserMessage();
  } catch (...) {
    recoveryWarning = replay::chartReplayRecoveryUserMessage();
  }

  inputApplyAttempted = true;
  try {
    if (dependencies_.beforeInputReplacement) {
      dependencies_.beforeInputReplacement();
    }
    errorMessage.clear();
    if (!applyInput_ || !applyInput_(targetPaths.inputJson, errorMessage)) {
      return rollback(ProfileError::IoFailure,
                      "Unable to apply target input profile: " + errorMessage);
    }
  } catch (const std::exception &error) {
    return rollback(ProfileError::IoFailure,
                    "Unable to apply target input profile: " +
                        std::string(error.what()));
  }
  currentSettings = targetSettings.settings;
  currentSettings.setActivePresentationOrientation(oldSettings.activePresentationOrientation());

  if (refreshCaches_) {
    try {
      refreshCaches_();
    } catch (const std::exception &error) {
      return rollback(ProfileError::IoFailure,
                      "Unable to refresh target profile caches: " +
                          std::string(error.what()));
    } catch (...) {
      return rollback(ProfileError::IoFailure,
                      "Unable to refresh target profile caches: unknown failure");
    }
  }

  if (!ownsTargetDatabases()) {
    return rollback(ProfileError::IoFailure,
                    "Database ownership changed during cache refresh.");
  }
  ProfileResult committed;
  try {
    committed = manager_.commitActiveProfile(profileId);
  } catch (const std::exception &error) {
    return rollback(ProfileError::IoFailure,
                    "Unable to commit active profile: " +
                        std::string(error.what()));
  }
  if (!committed.ok()) {
    return rollback(committed.error,
                    "Unable to commit active profile: " + committed.message);
  }

  try {
    errorMessage.clear();
    if (!dependencies_.activateProfileServices(profileId, currentSettings,
                                               errorMessage)) {
      return rollback(ProfileError::IoFailure,
                      "Unable to activate target profile services: " +
                          errorMessage);
    }
  } catch (const std::exception &error) {
    return rollback(ProfileError::IoFailure,
                    "Unable to activate target profile services: " +
                        std::string(error.what()));
  } catch (...) {
    return rollback(ProfileError::IoFailure,
                    "Unable to activate target profile services: unknown "
                    "failure");
  }
  if (manager_.activeProfile().id != profileId || !ownsTargetDatabases()) {
    return rollback(ProfileError::IoFailure,
                    "Profile ownership changed during service activation.");
  }
  dependencies_.activeProfileCommitted(profileId, currentSettings);
  suspendUnfinished.dismiss();
  return switchSuccess(std::move(recoveryWarning));
}
