#pragma once

#include "../../scene/play/GameplayGaugeTypes.h"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>

namespace ir::tachi::fields {
using Json = nlohmann::json;

inline constexpr std::size_t kMaximumChartIdBytes = 256;

inline bool validChartId(std::string_view value) {
  return !value.empty() && value.size() <= kMaximumChartIdBytes &&
         std::ranges::none_of(value, [](unsigned char c) {
           return c <= 0x20U || c == 0x7fU;
         });
}

inline std::optional<std::int64_t> jsonInteger(const Json &value) {
  if (value.is_number_unsigned()) {
    const auto number = value.get<std::uint64_t>();
    if (number >
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      return std::nullopt;
    }
    return static_cast<std::int64_t>(number);
  }
  if (!value.is_number_integer()) {
    return std::nullopt;
  }
  return value.get<std::int64_t>();
}

inline std::optional<std::int64_t> requiredInteger(const Json &object,
                                                   std::string_view key) {
  const auto value = object.find(key);
  return value == object.end() ? std::nullopt : jsonInteger(*value);
}

inline std::optional<std::int64_t> positiveInteger(const Json &value) {
  const auto parsed = jsonInteger(value);
  return parsed && *parsed > 0 ? parsed : std::nullopt;
}

inline std::optional<int> mapBmsLamp(std::string_view lamp) {
  if (lamp == "NO PLAY" || lamp == "FAILED") {
    return kClearTypeFailedRank;
  }
  if (lamp == "ASSIST CLEAR") {
    return kClearTypeAssistedEasyClearRank;
  }
  if (lamp == "EASY CLEAR") {
    return kClearTypeEasyClearRank;
  }
  if (lamp == "CLEAR") {
    return kClearTypeNormalClearRank;
  }
  if (lamp == "HARD CLEAR") {
    return kClearTypeHardClearRank;
  }
  if (lamp == "EX HARD CLEAR") {
    return kClearTypeExHardClearRank;
  }
  if (lamp == "FULL COMBO") {
    return kClearTypeFullComboRank;
  }
  return std::nullopt;
}

inline bool readOptionalNonnegativeInt(const Json &object, std::string_view key,
                                       std::optional<int> &result) {
  const auto value = object.find(key);
  if (value == object.end() || value->is_null()) {
    result.reset();
    return true;
  }
  const auto parsed = jsonInteger(*value);
  if (!parsed || *parsed < 0 || *parsed > std::numeric_limits<int>::max()) {
    return false;
  }
  result = static_cast<int>(*parsed);
  return true;
}

// Rankings store these fields directly. Imported scores group them under
// judgements and timing, but use the same wire keys and integer limits.
inline bool parseJudgements(const Json &judgements, auto &score) {
  return judgements.is_object() &&
         readOptionalNonnegativeInt(judgements, "pgreat", score.pGreat) &&
         readOptionalNonnegativeInt(judgements, "great", score.great) &&
         readOptionalNonnegativeInt(judgements, "good", score.good) &&
         readOptionalNonnegativeInt(judgements, "bad", score.bad) &&
         readOptionalNonnegativeInt(judgements, "poor", score.poor);
}

inline bool parseTiming(const Json &optional, auto &timing) {
  return optional.is_object() &&
         readOptionalNonnegativeInt(optional, "epg", timing.earlyPGreat) &&
         readOptionalNonnegativeInt(optional, "lpg", timing.latePGreat) &&
         readOptionalNonnegativeInt(optional, "egr", timing.earlyGreat) &&
         readOptionalNonnegativeInt(optional, "lgr", timing.lateGreat) &&
         readOptionalNonnegativeInt(optional, "egd", timing.earlyGood) &&
         readOptionalNonnegativeInt(optional, "lgd", timing.lateGood) &&
         readOptionalNonnegativeInt(optional, "ebd", timing.earlyBad) &&
         readOptionalNonnegativeInt(optional, "lbd", timing.lateBad) &&
         readOptionalNonnegativeInt(optional, "epr", timing.earlyPoor) &&
         readOptionalNonnegativeInt(optional, "lpr", timing.latePoor);
}

} // namespace ir::tachi::fields
