#include "MusicSelectSkinStateBridge.h"

#include "BeatorajaBooleanPropertyNames.h"
#include "BeatorajaFloatPropertyNames.h"
#include "BeatorajaIntegerPropertyNames.h"
#include "BeatorajaStringPropertyNames.h"
#include "GameplaySkinBuiltinCatalog.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace skin {
namespace {

template <typename Value> SkinPropertyLookup<Value> supported(Value value) {
  return {.value = std::move(value), .supported = true};
}

bool builtinContains(SkinBindingType type,
                     const SkinBuiltinPropertySelector &selector) {
  if (const auto *numeric = std::get_if<int>(&selector.value)) {
    return gameplaySkinBuiltinNumericContains(type, *numeric);
  }
  // Named selectors have their own aliases and pattern rules; keep the
  // authored name rather than admitting it through its normalized numeric ID.
  return gameplaySkinBuiltinCatalog().contains(type, selector);
}

SkinBindingType integerType(SkinIntegerPropertyDomain domain) {
  return {.kind = SkinBindingKind::IntegerProperty,
          .integerDomain = domain};
}

SkinBindingType floatType(SkinFloatPropertyDomain domain) {
  return {.kind = SkinBindingKind::FloatProperty, .floatDomain = domain};
}

std::optional<int> integerName(std::string_view name,
                               SkinIntegerPropertyDomain domain) {
  return domain == SkinIntegerPropertyDomain::IntegerValue
             ? beatorajaIntegerValuePropertySelector(name)
             : beatorajaImageIndexPropertySelector(name);
}

template <typename Value>
std::optional<Value> numericValue(const SkinBuiltinPropertySelector &selector,
                                  const std::map<int, Value> &values) {
  const auto *id = std::get_if<int>(&selector.value);
  if (!id) {
    return std::nullopt;
  }
  const auto found = values.find(*id);
  return found == values.end() ? std::nullopt
                               : std::optional<Value>(found->second);
}

template <typename Value>
std::optional<Value> namedValue(
    const SkinBuiltinPropertySelector &selector,
    const std::map<std::string, Value, std::less<>> &values) {
  const auto *name = std::get_if<std::string>(&selector.value);
  if (!name) {
    return std::nullopt;
  }
  const auto found = values.find(*name);
  return found == values.end() ? std::nullopt
                               : std::optional<Value>(found->second);
}

} // namespace

MusicSelectSkinStateBridge::MusicSelectSkinStateBridge(
    const MusicSelectSkinFrame &frame, MusicSelectSkinActionSink actionSink,
    SkinSafetyPolicy safetyPolicy, std::map<int, double> initialFloatValues)
    : frame_(&frame), actionSink_(std::move(actionSink)),
      safetyPolicy_(safetyPolicy), floatOverrides_(std::move(initialFloatValues)) {}

MusicSelectSkinStateBridge::MusicSelectSkinStateBridge(
    const MusicSelectSkinFrame &frame,
    std::map<int, std::int64_t> &persistentCustomTimerValues,
    const std::set<int> &activeCustomTimerIds,
    MusicSelectSkinActionSink actionSink, SkinSafetyPolicy safetyPolicy,
    std::map<int, double> initialFloatValues)
    : frame_(&frame),
      persistentCustomTimerValues_(&persistentCustomTimerValues),
      activeCustomTimerIds_(&activeCustomTimerIds),
      actionSink_(std::move(actionSink)), safetyPolicy_(safetyPolicy),
      floatOverrides_(std::move(initialFloatValues)) {}

std::uint64_t MusicSelectSkinStateBridge::frameSerial() const noexcept {
  return frame_->serial;
}

SkinPropertyLookup<bool> MusicSelectSkinStateBridge::booleanProperty(
    const SkinBuiltinPropertySelector &selector) {
  std::optional<int> id;
  if (const auto *numeric = std::get_if<int>(&selector.value)) {
    id = *numeric;
  } else if (const auto *name = std::get_if<std::string>(&selector.value)) {
    if (const auto direct = frame_->properties.namedBooleans.find(*name);
        direct != frame_->properties.namedBooleans.end()) {
      return supported(direct->second);
    }
    id = beatorajaBooleanPropertySelector(*name);
  }
  if (!id || !builtinContains(
                 {.kind = SkinBindingKind::BooleanProperty}, selector)) {
    return {};
  }
  const bool negated = *id < 0;
  const int positive = negated ? -*id : *id;
  if (publishedSongResources_) {
    std::optional<bool> available;
    switch (positive) {
    case 190:
    case 191: available = publishedSongResources_->stageFile; break;
    case 192:
    case 193: available = publishedSongResources_->banner; break;
    case 194:
    case 195: available = publishedSongResources_->backBmp; break;
    default: break;
    }
    if (available) {
      const bool artworkProperty = positive == 191 || positive == 193 ||
                                   positive == 195;
      const bool value = artworkProperty ? *available : !*available;
      return supported(negated ? !value : value);
    }
  }
  const auto found = frame_->properties.booleans.find(positive);
  const bool value = found != frame_->properties.booleans.end()
                         ? found->second
                         : false;
  return supported(negated ? !value : value);
}

void MusicSelectSkinStateBridge::setPublishedSongResources(
    MusicSelectPublishedSongResources resources) noexcept {
  publishedSongResources_ = resources;
}

SkinPropertyLookup<std::int64_t> MusicSelectSkinStateBridge::integerProperty(
    const SkinBuiltinPropertySelector &selector,
    SkinIntegerPropertyDomain domain) {
  if (domain == SkinIntegerPropertyDomain::ImageIndex) {
    if (const auto *id = std::get_if<int>(&selector.value);
        id && *id >= 386 && *id <= 388) {
      // Numeric skin-selection controls precede ranking player patterns in
      // the source factory. Named ranking selectors retain their own rows.
      return supported<std::int64_t>(std::numeric_limits<int>::min());
    }
  }
  if (domain == SkinIntegerPropertyDomain::IntegerValue) {
    if (const auto *name = std::get_if<std::string>(&selector.value);
        name && *name == "time") {
      return supported<std::int64_t>(
          std::max<std::int64_t>(0, frame_->elapsedMillis) * 1'000);
    }
  }
  const auto *numericId = std::get_if<int>(&selector.value);
  const auto id = numericId
                      ? std::optional<int>(*numericId)
                      : integerName(std::get<std::string>(selector.value), domain);
  if (domain == SkinIntegerPropertyDomain::IntegerValue) {
    if (id && *id >= 57 && *id <= 59) {
      if (const auto volume = floatOverrides_.find(*id - 40);
          volume != floatOverrides_.end()) {
        const double percent = static_cast<float>(volume->second) * 100.0F;
        const int result = std::isnan(percent) ? 0
            : percent >= std::numeric_limits<int>::max() ? std::numeric_limits<int>::max()
            : percent <= std::numeric_limits<int>::min() ? std::numeric_limits<int>::min()
            : static_cast<int>(percent);
        return supported<std::int64_t>(result);
      }
    }
  }
  const auto &numeric = domain == SkinIntegerPropertyDomain::IntegerValue
                            ? frame_->properties.integers
                            : frame_->properties.imageIndexes;
  const auto &named = domain == SkinIntegerPropertyDomain::IntegerValue
                          ? frame_->properties.namedIntegers
                          : frame_->properties.namedImageIndexes;
  if (const auto value = numericValue(selector, numeric)) {
    return supported(*value);
  }
  if (const auto value = namedValue(selector, named)) {
    return supported(*value);
  }
  if (!numericId) {
    if (!id) {
      return {};
    }
    if (const auto found = numeric.find(*id); found != numeric.end()) {
      return supported(found->second);
    }
  }
  if (!builtinContains(integerType(domain), selector)) {
    return {};
  }
  return supported<std::int64_t>(std::numeric_limits<std::int32_t>::min());
}

SkinPropertyLookup<double> MusicSelectSkinStateBridge::floatProperty(
    const SkinBuiltinPropertySelector &selector,
    SkinFloatPropertyDomain domain) {
  const auto &numeric = domain == SkinFloatPropertyDomain::Rate
                            ? frame_->properties.rates
                            : frame_->properties.floats;
  const auto &named = domain == SkinFloatPropertyDomain::Rate
                          ? frame_->properties.namedRates
                          : frame_->properties.namedFloats;
  const auto *numericId = std::get_if<int>(&selector.value);
  const auto id = numericId
                      ? std::optional<int>(*numericId)
                      : beatorajaFloatPropertySelector(
                            std::get<std::string>(selector.value));
  if (id) {
    if (const auto override = floatOverrides_.find(*id);
        override != floatOverrides_.end()) return supported(override->second);
  }
  if (const auto value = numericValue(selector, numeric)) {
    return supported(*value);
  }
  if (const auto value = namedValue(selector, named)) {
    return supported(*value);
  }
  if (!builtinContains(floatType(domain), selector)) {
    return {};
  }
  if (!numericId && id) {
    if (const auto found = numeric.find(*id); found != numeric.end()) {
      return supported(found->second);
    }
  }
  if (domain == SkinFloatPropertyDomain::FloatValue &&
      builtinContains(
          floatType(SkinFloatPropertyDomain::Rate), selector)) {
    return floatProperty(selector, SkinFloatPropertyDomain::Rate);
  }
  return supported<double>(std::numeric_limits<float>::denorm_min());
}

SkinPropertyLookup<std::string_view>
MusicSelectSkinStateBridge::stringProperty(
    const SkinBuiltinPropertySelector &selector) {
  if (const auto *id = std::get_if<int>(&selector.value)) {
    if (const auto found = frame_->properties.strings.find(*id);
        found != frame_->properties.strings.end()) {
      return supported<std::string_view>(found->second);
    }
  } else if (const auto *name = std::get_if<std::string>(&selector.value)) {
    if (const auto found = frame_->properties.namedStrings.find(*name);
        found != frame_->properties.namedStrings.end()) {
      return supported<std::string_view>(found->second);
    }
    if (const auto id = beatorajaStringPropertySelector(*name)) {
      if (const auto found = frame_->properties.strings.find(*id);
          found != frame_->properties.strings.end()) {
        return supported<std::string_view>(found->second);
      }
    }
  }
  if (!builtinContains(
          {.kind = SkinBindingKind::StringProperty}, selector)) {
    return {};
  }
  return supported<std::string_view>({});
}

SkinPropertyLookup<SkinRuntimeOffset>
MusicSelectSkinStateBridge::offsetProperty(int id) {
  if (id < 0 || id > SkinCommandPolicy::maximumBeatorajaOffsetId) {
    return {};
  }
  return supported(SkinRuntimeOffset{});
}

std::int64_t MusicSelectSkinStateBridge::timerProperty(
    const SkinBuiltinPropertySelector &selector) {
  if (const auto *id = std::get_if<int>(&selector.value)) {
    if (persistentCustomTimerValues_ != nullptr) {
      if (const auto custom = persistentCustomTimerValues_->find(*id);
          custom != persistentCustomTimerValues_->end()) {
        return custom->second;
      }
    }
    if (const auto custom = customTimerValues_.find(*id);
        custom != customTimerValues_.end()) {
      return custom->second;
    }
  }
  if (const auto value = numericValue(selector, frame_->properties.timers)) {
    return *value;
  }
  if (const auto value = namedValue(selector, frame_->properties.namedTimers)) {
    return *value;
  }
  if (!builtinContains(
          {.kind = SkinBindingKind::TimerProperty}, selector)) {
    return std::numeric_limits<std::int64_t>::min();
  }
  return std::numeric_limits<std::int64_t>::min();
}

bool MusicSelectSkinStateBridge::setTimerProperty(int id,
                                                  std::int64_t value) {
  if (id < 10'000 || id > 19'999) return false;
  if (activeCustomTimerIds_ != nullptr &&
      activeCustomTimerIds_->contains(id)) {
    return true;
  }
  if (persistentCustomTimerValues_ != nullptr) {
    persistentCustomTimerValues_->insert_or_assign(id, value);
  } else {
    customTimerValues_.insert_or_assign(id, value);
  }
  return true;
}

bool MusicSelectSkinStateBridge::setFloatProperty(int id, double value) {
  if ((id < 17 || id > 19) || !actionSink_.floatWriter) return false;
  if (safetyPolicy_.enforces(SkinSafetyGuard::LuaDecoderLimit)) {
    if (!std::isfinite(value)) return false;
    value = std::clamp(value, 0.0, 1.0);
  }
  value = static_cast<float>(value);
  try {
    actionSink_.floatWriter(id, value);
    floatOverrides_.insert_or_assign(id, value);
    return true;
  } catch (...) {
    return false;
  }
}

void MusicSelectSkinStateBridge::setCustomTimer(int id, std::int64_t value) {
  if (persistentCustomTimerValues_ != nullptr) {
    persistentCustomTimerValues_->insert_or_assign(id, value);
  } else {
    customTimerValues_.insert_or_assign(id, value);
  }
}

std::span<const SkinProjectedNoteView>
MusicSelectSkinStateBridge::projectedNotes() const noexcept {
  return {};
}

std::span<const SkinProjectedLongNoteView>
MusicSelectSkinStateBridge::projectedLongNotes() const noexcept {
  return {};
}

std::span<const SkinProjectedLineView>
MusicSelectSkinStateBridge::projectedLines() const noexcept {
  return {};
}

SkinGaugeStateView MusicSelectSkinStateBridge::gaugeState() const noexcept {
  return {};
}

SkinJudgeStateView
MusicSelectSkinStateBridge::judgeState(int) const noexcept {
  return {};
}

SkinNoteExpansionStateView
MusicSelectSkinStateBridge::noteExpansionState() const noexcept {
  return {};
}

SkinGameplayGraphStateView
MusicSelectSkinStateBridge::gameplayGraphState() const noexcept {
  SkinGameplayGraphStateView result;
  if (frame_ == nullptr || frame_->gameplayGraph.chart == nullptr) {
    return result;
  }
  const auto &chart = *frame_->gameplayGraph.chart;
  if (!chart.distributionOmitted) result.normalDistribution = chart.normalDistribution;
  if (!chart.bpmSeriesOmitted) result.bpmSeries = chart.bpmSeries;
  result.mainBpm = chart.mainBpm;
  result.minimumBpm = chart.minimumBpm;
  result.maximumBpm = chart.maximumBpm;
  return result;
}

} // namespace skin
