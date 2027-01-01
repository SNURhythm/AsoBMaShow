#include "InputProfile.h"

#include "ChartLaneBinding.h"
#include "InputBindingDirection.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace {

bool isExactDuplicate(const input::InputBinding &left,
                      const input::InputBinding &right) {
  return left.id == right.id && left.scope == right.scope &&
         left.action == right.action && left.control == right.control &&
         left.deadZone == right.deadZone &&
         left.activationThreshold == right.activationThreshold &&
         left.releaseThreshold == right.releaseThreshold &&
         left.inverted == right.inverted;
}

void resetThresholdsToDefaults(input::InputBinding &binding) {
  binding.deadZone = 0.0F;
  binding.releaseThreshold = input::kDefaultBindingReleaseThreshold;
  binding.activationThreshold = input::kDefaultBindingActivationThreshold;
}

bool hasValidThresholdOrder(const input::InputBinding &binding) {
  return binding.deadZone >= 0.0f &&
         binding.deadZone < binding.releaseThreshold &&
         binding.releaseThreshold < binding.activationThreshold &&
         binding.activationThreshold <= 1.0f;
}

} // namespace

bool InputProfile::hasGyroscopeBindings() const {
  for (const auto &binding : bindings) {
    if (binding.control.deviceClass == input::DeviceClass::Gyroscope) return true;
  }
  return false;
}

void InputProfile::sanitize(std::vector<std::string> &diagnostics) {
  if (schemaVersion != kSchemaVersion) {
    schemaVersion = kSchemaVersion;
    diagnostics.emplace_back("Reset unsupported input schema version to " +
                             std::to_string(kSchemaVersion) + ".");
  }

  gyroscopeTurntable.sanitize(diagnostics);
  for (auto &[keyMode, config] : playfieldTouch) config.sanitize(keyMode);
  for (auto &[keyMode, config] : virtualControllers) {
    config.sanitize(diagnostics);
    if (!input::VirtualControllerConfig::isScratchlessKeyMode(keyMode)) {
      config.scratchEnabled = true;
    }
  }

  for (auto &binding : bindings) {
    if (binding.scope.player != 1 && binding.scope.player != 2) {
      binding.scope.player = binding.scope.player > 1 ? 2 : 1;
      diagnostics.emplace_back("Clamped input binding player to 1 or 2.");
    }

    if (binding.scope.keyMode <= 0 && binding.scope.keyMode != -5 &&
        binding.scope.keyMode != -7) {
      binding.scope.keyMode = 7;
      diagnostics.emplace_back("Reset non-positive input key mode to 7.");
    }

    if (!std::isfinite(binding.deadZone) ||
        !std::isfinite(binding.releaseThreshold) ||
        !std::isfinite(binding.activationThreshold)) {
      resetThresholdsToDefaults(binding);
      diagnostics.emplace_back("Reset non-finite input thresholds.");
    } else {
      binding.deadZone = std::clamp(binding.deadZone, 0.0f, 1.0f);
      binding.releaseThreshold =
          std::clamp(binding.releaseThreshold, 0.0f, 1.0f);
      binding.activationThreshold =
          std::clamp(binding.activationThreshold, 0.0f, 1.0f);
    }

    if (!hasValidThresholdOrder(binding)) {
      resetThresholdsToDefaults(binding);
      diagnostics.emplace_back(
          "Reset input thresholds to preserve hysteresis ordering.");
    }
  }

  std::vector<input::InputBinding> uniqueBindings;
  uniqueBindings.reserve(bindings.size());
  for (const auto &binding : bindings) {
    const bool duplicate = std::ranges::any_of(
        uniqueBindings, [&](const input::InputBinding &existing) {
          return isExactDuplicate(existing, binding);
        });
    if (duplicate) {
      diagnostics.emplace_back("Removed an exact duplicate input binding.");
      continue;
    }
    uniqueBindings.push_back(binding);
  }
  bindings = std::move(uniqueBindings);

  std::set<std::string> reservedOriginalIds;
  for (const auto &binding : bindings) {
    if (!binding.id.empty()) {
      reservedOriginalIds.insert(binding.id);
    }
  }

  std::set<std::string> usedIds;
  std::size_t nextBlankId = 1;
  for (auto &binding : bindings) {
    if (!binding.id.empty() && usedIds.insert(binding.id).second) {
      continue;
    }

    const std::string originalId = binding.id;
    std::string repairedId;
    if (originalId.empty()) {
      do {
        repairedId = "binding-" + std::to_string(nextBlankId++);
      } while (reservedOriginalIds.contains(repairedId) ||
               usedIds.contains(repairedId));
      diagnostics.emplace_back("Assigned missing input binding ID '" +
                               repairedId + "'.");
    } else {
      std::size_t suffix = 2;
      do {
        repairedId = originalId + "-" + std::to_string(suffix++);
      } while (reservedOriginalIds.contains(repairedId) ||
               usedIds.contains(repairedId));
      diagnostics.emplace_back("Reassigned duplicate input binding ID '" +
                               originalId + "' to '" + repairedId + "'.");
    }
    binding.id = std::move(repairedId);
    usedIds.insert(binding.id);
  }
}

bool input_profile::migrateCompactScratchlessLaneBindings(
    InputProfile &profile) {
  bool changed = false;
  for (auto &binding : profile.bindings) {
    if (binding.action.kind != input::LogicalActionKind::Lane ||
        (binding.scope.keyMode != 4 && binding.scope.keyMode != 6 &&
         binding.scope.keyMode != 8)) {
      continue;
    }
    const auto lane = chartLaneForKeyPosition(binding.scope.keyMode,
                                              binding.action.lane);
    if (lane.has_value() && *lane != binding.action.lane) {
      binding.action.lane = *lane;
      changed = true;
    }
  }
  return changed;
}

std::vector<std::reference_wrapper<const input::InputBinding>>
InputProfile::bindingsFor(input::InputScope scope) const {
  std::vector<std::reference_wrapper<const input::InputBinding>> matches;
  for (const auto &binding : bindings) {
    if (binding.scope == scope) {
      matches.emplace_back(std::cref(binding));
    }
  }
  return matches;
}

std::vector<input::InputBinding>
InputProfile::conflictsWith(const input::InputBinding &candidate) const {
  std::vector<input::InputBinding> conflicts;
  for (const auto &binding : bindings) {
    if (binding.scope == candidate.scope &&
        input::bindingsShareControl(binding, candidate) &&
        binding.action != candidate.action) {
      conflicts.push_back(binding);
    }
  }
  return conflicts;
}

bool InputProfile::hasDigitalBinding(input::InputScope scope,
                                     input::LogicalAction action,
                                     std::string_view deviceId,
                                     int scancode) const {
  return std::ranges::any_of(bindings, [&](const input::InputBinding &binding) {
    return binding.scope == scope && binding.action == action &&
           binding.control.deviceClass == input::DeviceClass::Keyboard &&
           binding.control.kind == input::ControlKind::Key &&
           binding.control.direction == input::ControlDirection::Any &&
           std::string_view(binding.control.deviceId) == deviceId &&
           binding.control.index == scancode;
  });
}
