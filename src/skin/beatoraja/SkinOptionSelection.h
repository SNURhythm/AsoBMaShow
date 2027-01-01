#pragma once

#include "BeatorajaSkinModel.h"

#include <algorithm>
#include <optional>
#include <random>

namespace skin {

inline std::size_t randomSkinChoiceIndex(std::size_t count) {
  // Skin choices are independent of the chart and lane random streams.
  thread_local std::mt19937 generator(std::random_device{}());
  return std::uniform_int_distribution<std::size_t>(0, count - 1)(generator);
}

struct SkinOptionSelection {
  int persisted = -1;
  int runtime = -1;
};

inline std::optional<SkinOptionSelection> selectSkinOption(
    const SkinHeaderOption &option, std::size_t index,
    const EntryProfileSettings *desired, const RuntimeSkinConfigurationSelection *pinned) {
  const auto &choices = option.choices;
  if (choices.empty()) return SkinOptionSelection{};
  if (desired) {
    const auto saved = desired->options.find(option.name);
    if (saved != desired->options.end()) {
      if (saved->second == -1) {
        if (!pinned) {
          return SkinOptionSelection{-1, choices[randomSkinChoiceIndex(choices.size())].value};
        }
        if (index >= pinned->orderedOptions.size()) return std::nullopt;
        const auto &fixed = pinned->orderedOptions[index];
        if (fixed.name != option.name ||
            std::ranges::find(choices, fixed.value, &SkinHeaderOptionChoice::value) == choices.end()) {
          return std::nullopt;
        }
        return SkinOptionSelection{-1, fixed.value};
      }
      if (std::ranges::find(choices, saved->second, &SkinHeaderOptionChoice::value) != choices.end()) {
        return SkinOptionSelection{saved->second, saved->second};
      }
    }
  }
  int value = choices.front().value;
  for (const auto &choice : choices) {
    if (choice.label == option.defaultLabel) value = choice.value;
  }
  return SkinOptionSelection{value, value};
}

} // namespace skin
