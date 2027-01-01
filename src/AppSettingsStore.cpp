#include "AppSettingsStore.h"

#include "VersionedJson.h"
#include "scene/play/GameplayRuleset.h"
#include "skin/SkinTargetTraits.h"
#include "skin/package/SkinPathPolicy.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <system_error>
#include <type_traits>
#include <utility>

namespace {
using nlohmann::json;

void invalidValue(std::string_view key, std::string_view reason,
                  std::vector<std::string> &diagnostics) {
  diagnostics.push_back("Invalid setting '" + std::string(key) +
                        "': " + std::string(reason));
}

template <typename Value>
bool readValue(const json &document, std::string_view key, Value &destination,
               std::vector<std::string> &diagnostics) {
  const auto found = document.find(std::string(key));
  if (found == document.end()) {
    return false;
  }
  try {
    if constexpr (std::is_same_v<Value, bool>) {
      if (!found->is_boolean()) {
        invalidValue(key, "expected boolean", diagnostics);
        return false;
      }
      destination = found->get<bool>();
    } else if constexpr (std::is_integral_v<Value>) {
      if (found->is_number_unsigned()) {
        const std::uint64_t encoded = found->get<std::uint64_t>();
        if (encoded >
            static_cast<std::uint64_t>(std::numeric_limits<Value>::max())) {
          invalidValue(key, "integer is out of range", diagnostics);
          return false;
        }
        destination = static_cast<Value>(encoded);
      } else if (found->is_number_integer()) {
        const std::int64_t encoded = found->get<std::int64_t>();
        if constexpr (std::is_unsigned_v<Value>) {
          if (encoded < 0 || static_cast<std::uint64_t>(encoded) >
                                 static_cast<std::uint64_t>(
                                     std::numeric_limits<Value>::max())) {
            invalidValue(key, "integer is out of range", diagnostics);
            return false;
          }
        } else if (encoded < static_cast<std::int64_t>(
                                 std::numeric_limits<Value>::lowest()) ||
                   encoded > static_cast<std::int64_t>(
                                 std::numeric_limits<Value>::max())) {
          invalidValue(key, "integer is out of range", diagnostics);
          return false;
        }
        destination = static_cast<Value>(encoded);
      } else {
        invalidValue(key, "expected integer", diagnostics);
        return false;
      }
    } else if constexpr (std::is_floating_point_v<Value>) {
      if (!found->is_number()) {
        invalidValue(key, "expected number", diagnostics);
        return false;
      }
      const long double encoded =
          found->is_number_unsigned()
              ? static_cast<long double>(found->get<std::uint64_t>())
          : found->is_number_integer()
              ? static_cast<long double>(found->get<std::int64_t>())
              : static_cast<long double>(found->get<double>());
      if (!std::isfinite(encoded) ||
          encoded <
              static_cast<long double>(std::numeric_limits<Value>::lowest()) ||
          encoded >
              static_cast<long double>(std::numeric_limits<Value>::max())) {
        invalidValue(key, "number is out of range", diagnostics);
        return false;
      }
      destination = static_cast<Value>(encoded);
    } else if constexpr (std::is_same_v<Value, std::string>) {
      if (!found->is_string()) {
        invalidValue(key, "expected string", diagnostics);
        return false;
      }
      destination = found->get<std::string>();
    } else {
      destination = found->get<Value>();
    }
  } catch (const json::exception &error) {
    invalidValue(key, error.what(), diagnostics);
    return false;
  }
  return true;
}

template <typename Enum>
void readEnum(const json &document, std::string_view key, Enum &destination,
              std::vector<std::string> &diagnostics) {
  static_assert(std::is_enum_v<Enum>);
  std::underlying_type_t<Enum> encoded{};
  if (!readValue(document, key, encoded, diagnostics)) return;
  if constexpr (std::is_same_v<Enum, audio::PlaybackMode>) {
    if (encoded != static_cast<int>(audio::PlaybackMode::PitchShift) &&
        encoded != static_cast<int>(audio::PlaybackMode::TimeStretch)) {
      invalidValue(key, "expected 0 or 1", diagnostics);
      return;
    }
  }
  destination = static_cast<Enum>(encoded);
}

void readAutoSaveReplay(const json &document, std::array<int, 4> &slots,
                        std::vector<std::string> &diagnostics) {
  const auto found = document.find("autoSaveReplay");
  if (found == document.end()) return;
  if (!found->is_array()) {
    invalidValue("autoSaveReplay", "expected array", diagnostics);
    return;
  }
  for (std::size_t i = 0; i < slots.size(); ++i) {
    if (i < found->size()) {
      const auto &value = (*found)[i];
      if (value.is_number_integer() && value >= 0 && value <= 10) {
        slots[i] = value.get<int>();
        continue;
      }
    }
    invalidValue("autoSaveReplay[" + std::to_string(i) + "]",
                 "expected integer from 0 to 10", diagnostics);
  }
  if (found->size() > slots.size()) {
    invalidValue("autoSaveReplay", "expected four slots", diagnostics);
  }
}

void readBoundedSkinString(const json &document, std::string_view key,
                           std::string &destination,
                           std::vector<std::string> &diagnostics) {
  const auto found = document.find(std::string(key));
  if (found == document.end()) {
    return;
  }
  if (!found->is_string()) {
    invalidValue(key, "expected string", diagnostics);
    return;
  }
  const auto &value = found->get_ref<const std::string &>();
  if (value.size() > AppSettings::kMaximumSkinPropertyStringBytes) {
    invalidValue(key, "string exceeds skin property byte limit", diagnostics);
    return;
  }
  destination = value;
}

void readBoundedSkinTargetList(const json &document,
                               std::vector<std::string> &destination,
                               std::vector<std::string> &diagnostics) {
  constexpr std::string_view key = "skinTargetList";
  const auto found = document.find(std::string(key));
  if (found == document.end()) {
    return;
  }
  if (!found->is_array()) {
    invalidValue(key, "expected array", diagnostics);
    return;
  }
  std::vector<std::string> bounded;
  bounded.reserve(std::min(found->size(),
                           AppSettings::kMaximumSkinTargetListEntries));
  std::size_t index = 0;
  std::size_t bytes = 0;
  for (const auto &encoded : *found) {
    if (index >= AppSettings::kMaximumSkinTargetListEntries) {
      invalidValue(key, "array exceeds skin target count limit", diagnostics);
      break;
    }
    if (!encoded.is_string()) {
      invalidValue(key, "array contains a non-string value", diagnostics);
    } else {
      const auto &value = encoded.get_ref<const std::string &>();
      if (value.size() > AppSettings::kMaximumSkinPropertyStringBytes) {
        invalidValue(key, "target exceeds skin property byte limit",
                     diagnostics);
      } else if (value.size() >
                 AppSettings::kMaximumSkinTargetListBytes - bytes) {
        invalidValue(key, "array exceeds skin target byte limit", diagnostics);
        break;
      } else {
        bytes += value.size();
        bounded.push_back(value);
      }
    }
    ++index;
  }
  destination = std::move(bounded);
}

const char *viewportModeToString(skin::ViewportMode mode) {
  switch (mode) {
  case skin::ViewportMode::Fit:
    return "fit";
  case skin::ViewportMode::Stretch:
    return "stretch";
  case skin::ViewportMode::Custom:
    return "custom";
  }
  return "fit";
}

const char *customViewportBaseToString(skin::CustomViewportBase base) {
  switch (base) {
  case skin::CustomViewportBase::Fit:
    return "fit";
  case skin::CustomViewportBase::Stretch:
    return "stretch";
  }
  return "fit";
}

json skinEntryIdToJson(const skin::SkinEntryId &entry) {
  return {{"package", entry.package.directoryName},
          {"path", entry.packageRelativePath}};
}

json skinProfileSettingsToJson(const skin::SkinProfileSettings &skinSettings) {
  json entries = json::array();
  for (const auto &[entry, settings] : skinSettings.entries) {
    json offsets = json::object();
    for (const auto &[name, offset] : settings.offsets) {
      offsets[name] = {{"x", offset.x}, {"y", offset.y}, {"w", offset.w},
                       {"h", offset.h}, {"r", offset.r}, {"a", offset.a}};
    }
    entries.push_back(
        {{"entry", skinEntryIdToJson(entry)},
         {"settings",
          {{"options", settings.options},
           {"filePaths", settings.filePaths},
           {"offsets", std::move(offsets)},
           {"fastSlowCriteria", static_cast<int>(settings.fastSlowCriteria)},
           {"millisecondsCriteria", static_cast<int>(settings.millisecondsCriteria)},
           {"viewport",
            {{"mode", viewportModeToString(settings.viewport.mode)},
             {"customBase",
              customViewportBaseToString(settings.viewport.customBase)},
             {"scaleX", settings.viewport.scaleX},
             {"scaleY", settings.viewport.scaleY},
             {"translateX", settings.viewport.translateX},
             {"translateY", settings.viewport.translateY},
             {"centerPlayArea", settings.viewport.centerPlayArea},
             {"keepHudFixed", settings.viewport.keepHudFixed},
             {"playAreaZoom", settings.viewport.playAreaZoom},
             {"playAreaBottomPaddingPercent",
              settings.viewport.playAreaBottomPaddingPercent}}}}}});
  }
  json selectedSkinEntries = json::object();
  for (const auto &[skinType, entry] : skinSettings.selectedSkinEntries) {
    selectedSkinEntries[std::to_string(skinType)] = skinEntryIdToJson(entry);
  }
  json modeEntries = json::object();
  for (const auto &[target, entries] : skinSettings.modeEntries) {
    skin::SkinProfileSettings scoped;
    scoped.entries = entries;
    modeEntries[std::to_string(target)] = skinProfileSettingsToJson(scoped)["entries"];
  }
  return {{"safetyLevel", static_cast<int>(skinSettings.safetyLevel)},
          {"modeEntries", std::move(modeEntries)},
          {"follow5K1S", skinSettings.follow5K1S},
          {"follow7K1S", skinSettings.follow7K1S},
          {"selectedSkinEntries", std::move(selectedSkinEntries)},
          {"entries", std::move(entries)}};
}

std::optional<skin::SkinEntryId>
readSkinEntryId(const json &encoded, std::string_view key,
                std::vector<std::string> &diagnostics) {
  if (!encoded.is_object()) {
    invalidValue(key, "expected package/path object", diagnostics);
    return std::nullopt;
  }
  const auto packageValue = encoded.find("package");
  const auto pathValue = encoded.find("path");
  if (packageValue == encoded.end() || !packageValue->is_string() ||
      pathValue == encoded.end() || !pathValue->is_string()) {
    invalidValue(key, "expected package and path strings", diagnostics);
    return std::nullopt;
  }
  const auto &packageName = packageValue->get_ref<const std::string &>();
  const auto &relativePath = pathValue->get_ref<const std::string &>();
  if (packageName.size() > skin::SkinPackagePolicy::maxPackageNameBytes ||
      relativePath.size() > skin::SkinPackagePolicy::maxPathBytes) {
    invalidValue(key, "package or path exceeds its byte limit", diagnostics);
    return std::nullopt;
  }
  const auto package = skin::normalizePackageId(packageName);
  if (!package.package) {
    invalidValue(key, "invalid package identity", diagnostics);
    return std::nullopt;
  }
  const auto entry = skin::normalizeEntryPath(*package.package, relativePath);
  if (!entry.entry) {
    invalidValue(key, "invalid entry identity", diagnostics);
    return std::nullopt;
  }
  return *entry.entry;
}

void readViewport(const json &encoded, skin::ViewportSettings &viewport,
                  std::vector<std::string> &diagnostics) {
  if (!encoded.is_object()) {
    invalidValue("skin.entries.settings.viewport", "expected object",
                 diagnostics);
    viewport.mode = static_cast<skin::ViewportMode>(255);
    return;
  }
  std::string mode = "fit";
  if (readValue(encoded, "mode", mode, diagnostics)) {
    if (mode == "fit") {
      viewport.mode = skin::ViewportMode::Fit;
    } else if (mode == "stretch") {
      viewport.mode = skin::ViewportMode::Stretch;
    } else if (mode == "custom") {
      viewport.mode = skin::ViewportMode::Custom;
    } else {
      viewport.mode = static_cast<skin::ViewportMode>(255);
      invalidValue("skin.entries.settings.viewport.mode",
                   "expected fit, stretch, or custom", diagnostics);
    }
  }
  std::string base = "fit";
  if (readValue(encoded, "customBase", base, diagnostics)) {
    if (base == "fit") {
      viewport.customBase = skin::CustomViewportBase::Fit;
    } else if (base == "stretch") {
      viewport.customBase = skin::CustomViewportBase::Stretch;
    } else {
      viewport.customBase = static_cast<skin::CustomViewportBase>(255);
      invalidValue("skin.entries.settings.viewport.customBase",
                   "expected fit or stretch", diagnostics);
    }
  }
  readValue(encoded, "scaleX", viewport.scaleX, diagnostics);
  readValue(encoded, "scaleY", viewport.scaleY, diagnostics);
  readValue(encoded, "translateX", viewport.translateX, diagnostics);
  readValue(encoded, "translateY", viewport.translateY, diagnostics);
  readValue(encoded, "centerPlayArea", viewport.centerPlayArea, diagnostics);
  readValue(encoded, "keepHudFixed", viewport.keepHudFixed, diagnostics);
  readValue(encoded, "playAreaZoom", viewport.playAreaZoom, diagnostics);
  readValue(encoded, "playAreaBottomPaddingPercent",
            viewport.playAreaBottomPaddingPercent, diagnostics);
}

void readSkinProfileSettings(const json &document,
                             skin::SkinProfileSettings &destination,
                             std::vector<std::string> &diagnostics) {
  const auto found = document.find("skin");
  if (found == document.end()) {
    return;
  }
  if (!found->is_object()) {
    invalidValue("skin", "expected object", diagnostics);
    return;
  }
  readValue(*found, "gameplayCompatibilityEnabled",
            destination.gameplayCompatibilityEnabled, diagnostics);
  readEnum(*found, "safetyLevel", destination.safetyLevel, diagnostics);
  readValue(*found, "follow5K1S", destination.follow5K1S, diagnostics);
  readValue(*found, "follow7K1S", destination.follow7K1S, diagnostics);
  if (const auto selected = found->find("selected7KeyEntry");
      selected != found->end() && !selected->is_null()) {
    destination.selected7KeyEntry =
        readSkinEntryId(*selected, "skin.selected7KeyEntry", diagnostics);
  }
  const auto selectedSkinEntries = found->find("selectedSkinEntries");
  if (selectedSkinEntries != found->end()) {
    destination.selected7KeyEntry.reset();
    destination.gameplayCompatibilityEnabled = false;
  }
  const auto legacyGameplayEntries = found->find("selectedGameplayEntries");
  if (const auto selectedEntries =
          selectedSkinEntries != found->end() ? selectedSkinEntries
                                              : legacyGameplayEntries;
      selectedEntries != found->end()) {
    if (!selectedEntries->is_object()) {
      invalidValue("skin.selectedSkinEntries", "expected object",
                   diagnostics);
    } else {
      for (const auto &[rawSkinType, encodedEntry] :
           selectedEntries->items()) {
        int skinType = -1;
        const auto parsed = std::from_chars(
            rawSkinType.data(), rawSkinType.data() + rawSkinType.size(),
            skinType);
        if (parsed.ec != std::errc{} || parsed.ptr != rawSkinType.data() + rawSkinType.size() ||
            !skin::skinTargetTraitForType(skinType)) {
          invalidValue("skin.selectedSkinEntries",
                       "key is not a supported skin type",
                       diagnostics);
          continue;
        }
        const auto entry = readSkinEntryId(
            encodedEntry, "skin.selectedSkinEntries." + rawSkinType,
            diagnostics);
        if (entry) {
          destination.selectedSkinEntries.insert_or_assign(skinType, *entry);
        }
      }
    }
  }
  if (const auto modes = found->find("modeEntries"); modes != found->end()) {
    if (!modes->is_object()) {
      invalidValue("skin.modeEntries", "expected object", diagnostics);
    } else {
      for (const auto &[rawTarget, records] : modes->items()) {
        int target = 0;
        const auto parsed = std::from_chars(rawTarget.data(), rawTarget.data() + rawTarget.size(), target);
        if (parsed.ec != std::errc{} || parsed.ptr != rawTarget.data() + rawTarget.size() ||
            !skin::isAdditionalGameplaySkinTarget(target)) {
          invalidValue("skin.modeEntries", "unsupported gameplay target", diagnostics);
          continue;
        }
        skin::SkinProfileSettings scoped;
        readSkinProfileSettings(json{{"skin", {{"entries", records}}}}, scoped, diagnostics);
        destination.modeEntries.emplace(target, std::move(scoped.entries));
      }
    }
  }
  const auto entries = found->find("entries");
  if (entries == found->end()) {
    return;
  }
  if (!entries->is_array()) {
    invalidValue("skin.entries", "expected array", diagnostics);
    return;
  }
  struct RetainedEntry {
    const json *settings = nullptr;
  };
  std::map<skin::SkinEntryId, RetainedEntry> retainedEntries;
  for (const auto &record : *entries) {
    if (!record.is_object() || !record.contains("entry") ||
        !record.contains("settings") || !record["settings"].is_object()) {
      invalidValue("skin.entries", "expected entry/settings record",
                   diagnostics);
      continue;
    }
    auto entry =
        readSkinEntryId(record["entry"], "skin.entries.entry", diagnostics);
    if (!entry) {
      continue;
    }
    const auto collision =
        std::ranges::find_if(retainedEntries, [&](const auto &candidate) {
          return candidate.first.collisionKey == entry->collisionKey;
        });
    if (collision != retainedEntries.end()) {
      if (!(*entry < collision->first)) {
        continue;
      }
      retainedEntries.erase(collision);
    }
    retainedEntries.emplace(*entry,
                            RetainedEntry{.settings = &record["settings"]});
  }

  struct RetainedMapValue {
    std::string rawKey;
    const json *value = nullptr;
  };
  const auto retainUniqueMapValues = [&](const json &map,
                                         std::string_view name) {
    std::map<std::string, RetainedMapValue, std::less<>> retained;
    for (const auto &[rawKey, value] : map.items()) {
      auto key = skin::normalizeSkinConfigurationKey(rawKey);
      if (!key) {
        invalidValue("skin.entries.settings." + std::string(name),
                     "key is invalid", diagnostics);
        continue;
      }
      const auto existing = retained.find(*key);
      if (existing != retained.end()) {
        if (rawKey < existing->second.rawKey) {
          existing->second = {.rawKey = rawKey, .value = &value};
        }
        continue;
      }
      retained.emplace(std::move(*key),
                       RetainedMapValue{.rawKey = rawKey, .value = &value});
    }
    return retained;
  };

  for (const auto &[entry, retainedEntry] : retainedEntries) {
    skin::EntryProfileSettings settings;
    const auto &encoded = *retainedEntry.settings;
    const auto readMap = [&](std::string_view name, auto &target) {
      const auto map = encoded.find(std::string(name));
      if (map == encoded.end()) {
        return;
      }
      if (!map->is_object()) {
        invalidValue("skin.entries.settings." + std::string(name),
                     "expected object", diagnostics);
        return;
      }
      auto retained = retainUniqueMapValues(*map, name);
      for (const auto &[key, candidate] : retained) {
        try {
          using Mapped = typename std::decay_t<decltype(target)>::mapped_type;
          const auto &value = *candidate.value;
          if constexpr (std::is_same_v<Mapped, std::string>) {
            if (!value.is_string()) {
              invalidValue("skin.entries.settings." + std::string(name),
                           "value is not a string", diagnostics);
              continue;
            }
          }
          target.emplace(key, value.template get<Mapped>());
        } catch (const std::exception &) {
          invalidValue("skin.entries.settings." + std::string(name),
                       "invalid mapped value", diagnostics);
        }
      }
    };
    readEnum(encoded, "fastSlowCriteria", settings.fastSlowCriteria, diagnostics);
    readEnum(encoded, "millisecondsCriteria", settings.millisecondsCriteria, diagnostics);
    readMap("options", settings.options);
    readMap("filePaths", settings.filePaths);
    if (const auto offsets = encoded.find("offsets");
        offsets != encoded.end()) {
      if (!offsets->is_object()) {
        invalidValue("skin.entries.settings.offsets", "expected object",
                     diagnostics);
      } else {
        auto retained = retainUniqueMapValues(*offsets, "offsets");
        for (const auto &[name, candidate] : retained) {
          const auto &value = *candidate.value;
          if (!value.is_object()) {
            invalidValue("skin.entries.settings.offsets." + name,
                         "expected object", diagnostics);
            continue;
          }
          skin::ConfigOffset offset;
          readValue(value, "x", offset.x, diagnostics);
          readValue(value, "y", offset.y, diagnostics);
          readValue(value, "w", offset.w, diagnostics);
          readValue(value, "h", offset.h, diagnostics);
          readValue(value, "r", offset.r, diagnostics);
          readValue(value, "a", offset.a, diagnostics);
          settings.offsets[name] = offset;
        }
      }
    }
    if (const auto viewport = encoded.find("viewport");
        viewport != encoded.end()) {
      readViewport(*viewport, settings.viewport, diagnostics);
    }
    destination.entries.try_emplace(entry, std::move(settings));
  }
}

json builtInNotesToJson(const built_in_notes::Settings &settings) {
  auto result = json::object();
  for (const auto &[mode, lanes] : settings) {
    for (const auto &[lane, types] : lanes) {
      for (const auto &[type, style] : types) {
        result[std::to_string(mode)][std::to_string(lane)]
              [built_in_notes::kTypeNames[static_cast<int>(type)]] =
            {{"color", built_in_notes::colorHex(style.color)}, {"thickness", style.thickness}};
      }
    }
  }
  return result;
}

void readBuiltInNotes(const json &document, built_in_notes::Settings &settings,
                      std::vector<std::string> &diagnostics) {
  const auto notes = document.find("builtInNotes");
  if (notes == document.end()) return;
  if (!notes->is_object()) {
    invalidValue("builtInNotes", "expected object", diagnostics);
    return;
  }
  // Probe only supported identities, bounding allocations even for hostile JSON.
  for (const int mode : built_in_notes::kModes) {
    const auto lanes = notes->find(std::to_string(mode));
    if (lanes == notes->end() || !lanes->is_object()) continue;
    for (int lane = 0; lane < built_in_notes::kMaxLanes; ++lane) {
      const auto types = lanes->find(std::to_string(lane));
      if (types == lanes->end() || !types->is_object()) continue;
      for (std::size_t t = 0; t < built_in_notes::kTypeNames.size(); ++t) {
        const auto value = types->find(built_in_notes::kTypeNames[t]);
        if (value == types->end() || !value->is_object()) continue;
        const auto color = value->find("color");
        if (color == value->end() || !color->is_string()) continue;
        const auto rgb = built_in_notes::parseColor(color->get_ref<const std::string &>());
        if (!rgb) {
          invalidValue("builtInNotes.color", "expected six hexadecimal digits", diagnostics);
          continue;
        }
        built_in_notes::Style style{*rgb, built_in_notes::defaultThickness(
            static_cast<built_in_notes::Type>(t))};
        readValue(*value, "thickness", style.thickness, diagnostics);
        settings[mode][lane][static_cast<built_in_notes::Type>(t)] = style;
      }
    }
  }
  built_in_notes::sanitize(settings);
}

json builtInJudgeLinesToJson(const built_in_judge_line::Settings &settings) {
  auto result = json::object();
  for (const auto &[mode, style] : settings)
    result[std::to_string(mode)] = {{"color", built_in_notes::colorHex(style.color)},
                                   {"heightPercent", style.heightPercent}};
  return result;
}

void readBuiltInJudgeLines(const json &document, built_in_judge_line::Settings &settings,
                           std::vector<std::string> &diagnostics) {
  const auto lines = document.find("builtInJudgeLines");
  if (lines == document.end()) return;
  if (!lines->is_object()) {
    invalidValue("builtInJudgeLines", "expected object", diagnostics);
    return;
  }
  for (const int mode : built_in_notes::kModes) {
    const auto value = lines->find(std::to_string(mode));
    if (value == lines->end() || !value->is_object()) continue;
    built_in_judge_line::Style style;
    const auto color = value->find("color");
    if (color != value->end()) {
      const auto rgb = color->is_string()
          ? built_in_notes::parseColor(color->get_ref<const std::string &>()) : std::nullopt;
      if (rgb) style.color = *rgb;
      else invalidValue("builtInJudgeLines.color", "expected six hexadecimal digits", diagnostics);
    }
    readValue(*value, "heightPercent", style.heightPercent, diagnostics);
    settings[mode] = built_in_judge_line::sanitizeStyle(style);
  }
}

json builtInLanesToJson(const built_in_lane::Settings &settings) {
  auto result = json::object();
  for (const auto &[mode, style] : settings)
    result[std::to_string(mode)] = {
        {"measureLineColor", built_in_notes::colorHex(style.measureLineColor)},
        {"measureLineThicknessPercent", style.measureLineThicknessPercent},
        {"backgroundOpacityPercent", style.backgroundOpacityPercent}};
  return result;
}

void readBuiltInLanes(const json &document, built_in_lane::Settings &settings,
                      std::vector<std::string> &diagnostics) {
  const auto lanes = document.find("builtInLanes");
  if (lanes == document.end()) return;
  if (!lanes->is_object()) {
    invalidValue("builtInLanes", "expected object", diagnostics);
    return;
  }
  for (const int mode : built_in_notes::kModes) {
    const auto value = lanes->find(std::to_string(mode));
    if (value == lanes->end() || !value->is_object()) continue;
    built_in_lane::Style style;
    const auto color = value->find("measureLineColor");
    if (color != value->end()) {
      const auto rgb = color->is_string()
          ? built_in_notes::parseColor(color->get_ref<const std::string &>()) : std::nullopt;
      if (rgb) style.measureLineColor = *rgb;
      else invalidValue("builtInLanes.measureLineColor", "expected six hexadecimal digits", diagnostics);
    }
    readValue(*value, "measureLineThicknessPercent", style.measureLineThicknessPercent, diagnostics);
    readValue(*value, "backgroundOpacityPercent", style.backgroundOpacityPercent, diagnostics);
    settings[mode] = built_in_lane::sanitizeStyle(style);
  }
}

json indicatorStyleToJson(const judgement_indicator::EventStyle &style) {
  json value = {{"visible", style.visible}};
  if (style.color) value["color"] = built_in_notes::colorHex(*style.color);
  return value;
}

json indicatorColorizationToJson(const judgement_indicator::Colorization &settings) {
  json judgements = json::object();
  for (const auto &option : player_settings::kJudgementTextVisibilityOptions)
    judgements[option.label] = indicatorStyleToJson(settings.judgements[option.judgement]);
  json ranges = json::array();
  for (const auto &range : settings.ranges) {
    auto entry = indicatorStyleToJson(range.style);
    entry["fromMilliseconds"] = range.fromMilliseconds;
    entry["toMilliseconds"] = range.toMilliseconds;
    ranges.push_back(std::move(entry));
  }
  return {{"mode", static_cast<int>(settings.mode)},
          {"judgements", std::move(judgements)}, {"ranges", std::move(ranges)},
          {"outerRange", indicatorStyleToJson(settings.outerRange)}};
}

json presentationToJson(const AppSettings::PresentationSettings &settings) {
  json keybombs = json::object();
  for (const auto &[mode, styles] : settings.keybombs) {
    auto &modeStyles = keybombs[std::to_string(mode)];
    for (const auto &option : player_settings::kJudgementTextVisibilityOptions) {
      const auto style = keybomb::sanitize(styles[option.judgement]);
      modeStyles[option.label] = {{"visible", style.visible}, {"sizePercent", style.sizePercent},
                                  {"opacityPercent", style.opacityPercent}};
      if (style.color) modeStyles[option.label]["color"] = built_in_notes::colorHex(*style.color);
    }
  }
  json judgementVisibility = json::object();
  for (const auto &option : player_settings::kJudgementTextVisibilityOptions) {
    judgementVisibility[option.label] = settings.judgementTextVisibility.*option.member;
  }
  judgementVisibility["COMBO"] = settings.judgementTextVisibility.combo;
  return {
      {"scratchLaneOnRight", settings.scratchLaneOnRight},
      {"hideEmptyScratchLane5K", settings.hideEmptyScratchLane5K},
      {"hideEmptyScratchLane7K", settings.hideEmptyScratchLane7K},
      {"playAreaWidthScratchless5K", settings.playAreaWidthScratchless5K},
      {"playAreaWidthScratchless7K", settings.playAreaWidthScratchless7K},
      {"laneAngleDegrees", settings.laneAngleDegrees},
      {"laneLength", settings.laneLength},
      {"laneBeamLengthPercent", settings.laneBeamLengthPercent},
      {"builtInNotes", builtInNotesToJson(settings.builtInNotes)},
      {"builtInJudgeLines", builtInJudgeLinesToJson(settings.builtInJudgeLines)},
      {"builtInLanes", builtInLanesToJson(settings.builtInLanes)},
      {"noteStartPositionPercent", settings.noteStartPositionPercent},
      {"laneCoverEnabled", settings.laneCoverEnabled},
      {"liftEnabled", settings.liftEnabled},
      {"liftRatio", settings.liftRatio},
      {"hiddenEnabled", settings.hiddenEnabled},
      {"hiddenRatio", settings.hiddenRatio},
      {"playAreaWidth4K", settings.playAreaWidth4K},
      {"playAreaWidth5K", settings.playAreaWidth5K},
      {"playAreaWidth6K", settings.playAreaWidth6K},
      {"playAreaWidth7K", settings.playAreaWidth7K},
      {"playAreaWidth8K", settings.playAreaWidth8K},
      {"playAreaWidth9K", settings.playAreaWidth9K},
      {"playAreaWidth10K", settings.playAreaWidth10K},
      {"playAreaWidth14K", settings.playAreaWidth14K},
      {"playAreaWidth24K", settings.playAreaWidth24K},
      {"playAreaWidth48K", settings.playAreaWidth48K},
      {"judgementIndicatorEnabled", settings.judgementIndicatorEnabled},
      {"judgementIndicatorY", settings.judgementIndicatorY},
      {"judgementIndicatorWidthScale", settings.judgementIndicatorWidthScale},
      {"judgementIndicatorLineThicknessPercent", settings.judgementIndicatorLineThicknessPercent},
      {"judgementIndicatorEventHeightPercent", settings.judgementIndicatorEventHeightPercent},
      {"judgementIndicatorEventThicknessPercent", settings.judgementIndicatorEventThicknessPercent},
      {"judgementIndicatorColorization",
       indicatorColorizationToJson(settings.judgementIndicatorColorization)},
      {"judgementIndicatorRangeMilliseconds",
       settings.judgementIndicatorRangeMilliseconds},
      {"keybombs", std::move(keybombs)},
      {"judgementTextVisibility", std::move(judgementVisibility)},
      {"judgementTextY", settings.judgementTextY},
      {"judgementTimingY", settings.judgementTimingY},
      {"judgementFeedbackSizeVersion", 2},
      {"judgementTextSizePercent", settings.judgementTextSizePercent},
      {"judgementTextBold", settings.judgementTextBold},
      {"judgementComboSeparated", settings.judgementComboSeparated},
      {"comboTextY", settings.comboTextY},
      {"comboTextSizePercent", settings.comboTextSizePercent},
      {"comboTextBold", settings.comboTextBold},
      {"judgementTimingSizePercent", settings.judgementTimingSizePercent},
      {"judgementTimingBold", settings.judgementTimingBold},
      {"pacemakerDiffY", settings.pacemakerDiffY},
      {"pacemakerDiffSizePercent", settings.pacemakerDiffSizePercent},
      {"pacemakerDiffBold", settings.pacemakerDiffBold},
      {"judgementIndicatorRenderMode",
       static_cast<int>(settings.judgementIndicatorRenderMode)},
      {"judgementCounterEnabled", settings.judgementCounterEnabled},
      {"judgementCounterPosition",
       static_cast<int>(settings.judgementCounterPosition)},
      {"judgementTimingFastSlowCriteria",
       static_cast<int>(settings.judgementTimingFastSlowCriteria)},
      {"judgementTimingMillisecondsCriteria",
       static_cast<int>(settings.judgementTimingMillisecondsCriteria)},
      {"gaugeBarPosition", static_cast<int>(settings.gaugeBarPosition)},
      {"skin", skinProfileSettingsToJson(settings.skin)},
  };
}

json storagePolicyToJson(const storage_management::StoragePolicy &policy) {
  return {{"audio", static_cast<int>(policy.audio)},
          {"bga", static_cast<int>(policy.bga)},
          {"videoQuality", static_cast<int>(policy.videoQuality)},
          {"resolution", static_cast<int>(policy.resolution)},
          {"maxFps", policy.maxFps},
          {"videoCodec", static_cast<int>(policy.videoCodec)},
          {"reencodeEfficientVideo", policy.reencodeEfficientVideo}};
}

bool readStoragePolicy(const json &document, std::string_view key,
                       storage_management::StoragePolicy &policy,
                       std::vector<std::string> &diagnostics) {
  const auto found = document.find(std::string(key));
  if (found == document.end()) return true;
  bool valid = found->is_object();
  if (valid) {
    auto read = [&](std::string_view field, auto &value) {
      if (!found->contains(std::string(field))) return;
      int encoded = static_cast<int>(value);
      if (!readValue(*found, field, encoded, diagnostics)) valid = false;
      else value = static_cast<std::remove_reference_t<decltype(value)>>(encoded);
    };
    read("audio", policy.audio);
    read("bga", policy.bga);
    read("videoQuality", policy.videoQuality);
    read("resolution", policy.resolution);
    read("maxFps", policy.maxFps);
    read("videoCodec", policy.videoCodec);
    if (found->contains("reencodeEfficientVideo") &&
        !readValue(*found, "reencodeEfficientVideo", policy.reencodeEfficientVideo, diagnostics))
      valid = false;
    valid = storage_management::IsValid(policy) && valid;
  }
  if (!valid) {
    policy = {};
    invalidValue("storagePreferences." + std::string(key),
                 "invalid policy; reset to Keep and disable automation", diagnostics);
  }
  return valid;
}

void readStoragePreferences(const json &document,
                            storage_management::StoragePreferences &preferences,
                            std::vector<std::string> &diagnostics) {
  const auto found = document.find("storagePreferences");
  if (found == document.end()) return;
  if (!found->is_object()) {
    preferences = {};
    invalidValue("storagePreferences", "expected object", diagnostics);
    return;
  }
  readValue(*found, "afterDownload", preferences.afterDownload, diagnostics);
  const bool manualValid = readStoragePolicy(*found, "manual", preferences.manual, diagnostics);
  const bool downloadValid = readStoragePolicy(*found, "download", preferences.download, diagnostics);
  if (!manualValid || !downloadValid) preferences.afterDownload = false;
}

json settingsToJson(const AppSettings &settings) {
  const AppSettings::AudioTimingProfile currentTiming{
      settings.audioOffsetMs, settings.visualOffsetMs, settings.inputKeysoundEnabled};
  auto timingProfiles = settings.audioTimingProfiles.value_or(std::array{currentTiming, currentTiming});
  timingProfiles[settings.bluetoothAudioTimingActive() ? 1 : 0] = currentTiming;
  const auto timingJson = [](const AppSettings::AudioTimingProfile &profile) {
    return json{{"audioOffsetMs", profile.audioOffsetMs},
                {"visualOffsetMs", profile.visualOffsetMs},
                {"inputKeysoundEnabled", profile.inputKeysoundEnabled}};
  };
  json document = {
      {"schemaVersion", AppSettingsStore::kCurrentSchemaVersion},
      {"storagePreferences", {
          {"manual", storagePolicyToJson(settings.storagePreferences.manual)},
          {"download", storagePolicyToJson(settings.storagePreferences.download)},
          {"afterDownload", settings.storagePreferences.afterDownload}}},
      {"notePriorityMode", static_cast<int>(settings.notePriorityMode)},
      {"chatteringPreventionEnabled", settings.chatteringPreventionEnabled},
      {"chatteringThresholdMs", settings.chatteringThresholdMs},
      {"audioTimingProfiles", {
          {"nonBluetooth", timingJson(timingProfiles[0])},
          {"bluetooth", timingJson(timingProfiles[1])}}},
      {"audioOffsetMs", settings.audioOffsetMs},
      {"visualOffsetMs", settings.visualOffsetMs},
      {"visibleTimeDurationMilliseconds",
       settings.visibleTimeDurationMilliseconds},
      {"gameplayHispeed", settings.gameplayHispeed},
      {"hispeedMargin", settings.hispeedMargin},
      {"visibleTimeUseMilliseconds", settings.visibleTimeUseMilliseconds},
      {"hispeedFixMode", static_cast<int>(settings.hispeedFixMode)},
      {"inputKeysoundEnabled", settings.inputKeysoundEnabled},
      {"prepMetronomeEnabled", settings.prepMetronomeEnabled},
      {"prepMetronomeMaxDurationMilliseconds",
       settings.prepMetronomeMaxDurationMilliseconds},
      {"ipadGestureReminderEnabled", settings.ipadGestureReminderEnabled},
      {"startLaneIndicatorsEnabled", settings.startLaneIndicatorsEnabled},
      {"showInvisibleNotes", settings.showInvisibleNotes},
      {"showPastNotes", settings.showPastNotes},
      {"markProcessedNotes", settings.markProcessedNotes},
      {"customJudge", settings.customJudge},
      {"showJudgeArea", settings.showJudgeArea},
      {"notesDisplayTimingAutoAdjust", settings.notesDisplayTimingAutoAdjust},
      {"notesDisplayTimingMilliseconds",
       settings.notesDisplayTimingMilliseconds},
      {"autoSaveReplay", settings.autoSaveReplay},
      {"guideSoundEffects", settings.guideSoundEffects},
      {"extraNoteDepth", settings.extraNoteDepth},
      {"mineMode", settings.mineMode},
      {"scrollMode", settings.scrollMode},
      {"longNoteModifierMode", settings.longNoteModifierMode},
      {"sevenToNinePattern", settings.sevenToNinePattern},
      {"sevenToNineType", settings.sevenToNineType},
      {"constantScroll", settings.constantScroll},
      {"constantFadeInMilliseconds", settings.constantFadeInMilliseconds},
      {"touchVisualizationEnabled", settings.touchVisualizationEnabled},
      {"replayPreferences",
       {{"exportFps", settings.replayPreferences.exportFps},
        {"exportFullResolution", settings.replayPreferences.exportFullResolution},
        {"renderTouchPoints", settings.replayPreferences.renderTouchPoints},
        {"renderGhosts", settings.replayPreferences.renderGhosts},
        {"autoKeySound", settings.replayPreferences.autoKeySound}}},
      {"archiveChartPreviewEnabled", settings.archiveChartPreviewEnabled},
      {"chartPreviewMode", static_cast<int>(settings.chartPreviewMode)},
      {"chartPreviewFallbackHighlight", settings.chartPreviewFallbackHighlight},
      {"findBmsSkipUnarchivingForNonSolidArchives",
       settings.findBmsSkipUnarchivingForNonSolidArchives},
      {"bgaEnabled", settings.bgaEnabled},
      {"bgaBrightnessPercent", settings.bgaBrightnessPercent},
      {"bgaBlurStrength", settings.bgaBlurStrength},
      {"bgaDisplayMode", static_cast<int>(settings.bgaDisplayMode)},
      {"hispeedAutoAdjust", settings.hispeedAutoAdjust},
      {"uiThemeMode", static_cast<int>(settings.uiThemeMode)},
      {"screenOrientation", static_cast<int>(settings.screenOrientation)},
      {"iosMetalDisplayLink", settings.iosMetalDisplayLink},
      {"systemPlaybackShowJacket", settings.systemPlaybackShowJacket},
      {"systemPlaybackShowTitle", settings.systemPlaybackShowTitle},
      {"systemPlaybackShowArtist", settings.systemPlaybackShowArtist},
      {"musicPlayerPlaybackRatePercent",
       settings.musicPlayerPlaybackRatePercent},
      {"musicPlayerPlaybackMode",
       static_cast<int>(settings.musicPlayerPlaybackMode)},
      {"gameplayClubModeEnabled", settings.gameplayClubModeEnabled},
      {"musicPlayerClubModeEnabled", settings.musicPlayerClubModeEnabled},
      {"selectedGameplayRuleset", settings.selectedGameplayRuleset},
      {"selectedGaugeType", settings.selectedGaugeType},
      {"selectedGaugeAutoShiftMode", settings.selectedGaugeAutoShiftMode},
      {"selectedGaugeAutoShiftLowerBound",
       settings.selectedGaugeAutoShiftLowerBound},
      {"selectedPlayOption", settings.selectedPlayOption},
      {"selectedLnMode", settings.selectedLnMode},
      {"selectedAssistOption", settings.selectedAssistOption},
      {"selectedPacemakerTarget", settings.selectedPacemakerTarget},
      {"pacemakerDisplayMode", settings.pacemakerDisplayMode},
      {"quickRetryEnabled", settings.quickRetryEnabled},
      {"quickRetryAllConditionsFail", settings.quickRetryAllConditionsFail},
      {"quickRetryGauge", settings.quickRetryGauge},
      {"quickRetryPacemaker", settings.quickRetryPacemaker},
      {"quickRetryGoals", settings.quickRetryGoals},
      {"quickRetryNewPattern", settings.quickRetryNewPattern},
      {"selectedPacemakerGoalId", settings.selectedPacemakerGoalId},
      {"skinModeFilterName", settings.skinModeFilterName},
      {"skinSortId", settings.skinSortId},
      {"skinDifficultyFilterName", settings.skinDifficultyFilterName},
      {"skinChartReplicationMode", settings.skinChartReplicationMode},
      {"skinMusicSelectInput", settings.skinMusicSelectInput},
      {"skinMusicSelectScrollDurationLow",
       settings.skinMusicSelectScrollDurationLow},
      {"skinMusicSelectScrollDurationHigh",
       settings.skinMusicSelectScrollDurationHigh},
      {"skinMusicSelectAnalogTicksPerScroll",
       settings.skinMusicSelectAnalogTicksPerScroll},
      {"skinMusicSelectMaxSearchBarCount",
       settings.skinMusicSelectMaxSearchBarCount},
      {"skinSelectSoundSetPath", settings.skinSelectSoundSetPath},
      {"skinSelectSoundSetBookmark", settings.skinSelectSoundSetBookmark},
      {"skinPlayer2RandomOption", settings.skinPlayer2RandomOption},
      {"independentPlayer2Option", settings.independentPlayer2Option},
      {"skinDoublePlayOption", settings.skinDoublePlayOption},
      {"skinBgaMode", settings.skinBgaMode},
      {"skinBgaExpandMode", settings.skinBgaExpandMode},
      {"skinTargetId", settings.skinTargetId},
      {"skinTargetList", settings.skinTargetList},
      {"selectedPlaybackRatePercent", settings.selectedPlaybackRatePercent},
      {"selectedPlaybackMode", static_cast<int>(settings.selectedPlaybackMode)},
      {"scratchless5K", {{"mode", static_cast<int>(settings.scratchless5K.mode)},
                         {"tableUrls", settings.scratchless5K.tableUrls}}},
      {"scratchless7K", {{"mode", static_cast<int>(settings.scratchless7K.mode)},
                         {"tableUrls", settings.scratchless7K.tableUrls}}},
      {"defaultDifficultyTablesSeeded", settings.defaultDifficultyTablesSeeded},
      {"audio",
       {{"outputDeviceId", settings.audioVideo.audio.outputDeviceId},
        {"requestedSampleRate", settings.audioVideo.audio.requestedSampleRate},
        {"requestedBufferFrames",
         settings.audioVideo.audio.requestedBufferFrames},
        {"masterVolume", settings.audioVideo.audio.masterVolume},
        {"bgmVolume", settings.audioVideo.audio.bgmVolume},
        {"keysoundVolume", settings.audioVideo.audio.keysoundVolume},
        {"menuSfxVolume", settings.audioVideo.audio.menuSfxVolume},
        {"gameplaySfxVolume", settings.audioVideo.audio.gameplaySfxVolume},
        {"monoAudio", settings.audioVideo.audio.monoAudio}}},
      {"video",
       {{"mode", static_cast<int>(settings.audioVideo.video.mode)},
        {"displayIndex", settings.audioVideo.video.displayIndex},
        {"width", settings.audioVideo.video.width},
        {"height", settings.audioVideo.video.height},
        {"vsync", settings.audioVideo.video.vsync},
        {"msaaSamples", settings.audioVideo.video.msaaSamples},
        {"frameCap", settings.audioVideo.video.frameCap}}},
  };
  json providers = json::object();
  for (const auto &[providerId, provider] : settings.irProviders) {
    providers[providerId] = {
        {"enabled", provider.enabled},
        {"autoSubmit", provider.autoSubmit},
        {"serverOrigin", provider.serverOrigin},
    };
  }
  document["ir"] = {{"providers", std::move(providers)}};
  document["skinSafetyLevel"] = static_cast<int>(settings.skinSafetyLevel);
  for (auto orientation : player_settings::kPresentationOrientations) {
    document["presentations"][player_settings::presentationOrientationName(orientation)] =
        presentationToJson(settings.presentation(orientation));
  }
  const auto &audio = settings.audioVideo.audio;
  if (!audio.legacyOutputDeviceId.empty()) {
    document["audio"]["outputDeviceId"] = audio.legacyOutputDeviceId;
    document["audio"]["confirmedOutputDeviceId"] = audio.outputDeviceId;
  }
  return document;
}

void readPresentation(const json &document, AppSettings::PresentationSettings &settings,
                      std::vector<std::string> &diagnostics,
                      AppSettings::PresentationOrientation orientation =
                          AppSettings::PresentationOrientation::Landscape) {
  readBuiltInNotes(document, settings.builtInNotes, diagnostics);
  readBuiltInJudgeLines(document, settings.builtInJudgeLines, diagnostics);
  readBuiltInLanes(document, settings.builtInLanes, diagnostics);
  readValue(document, "scratchLaneOnRight", settings.scratchLaneOnRight, diagnostics);
  readValue(document, "hideEmptyScratchLane5K", settings.hideEmptyScratchLane5K, diagnostics);
  readValue(document, "hideEmptyScratchLane7K", settings.hideEmptyScratchLane7K, diagnostics);
  readValue(document, "playAreaWidthScratchless5K", settings.playAreaWidthScratchless5K, diagnostics);
  readValue(document, "playAreaWidthScratchless7K", settings.playAreaWidthScratchless7K, diagnostics);
  readValue(document, "laneAngleDegrees", settings.laneAngleDegrees,
            diagnostics);
  readValue(document, "laneLength", settings.laneLength, diagnostics);
  readValue(document, "laneBeamLengthPercent", settings.laneBeamLengthPercent,
            diagnostics);
  readValue(document, "noteStartPositionPercent",
            settings.noteStartPositionPercent, diagnostics);
  readValue(document, "laneCoverEnabled", settings.laneCoverEnabled,
            diagnostics);
  readValue(document, "liftEnabled", settings.liftEnabled, diagnostics);
  readValue(document, "liftRatio", settings.liftRatio, diagnostics);
  readValue(document, "hiddenEnabled", settings.hiddenEnabled, diagnostics);
  readValue(document, "hiddenRatio", settings.hiddenRatio, diagnostics);
  readValue(document, "playAreaWidth4K", settings.playAreaWidth4K, diagnostics);
  readValue(document, "playAreaWidth5K", settings.playAreaWidth5K, diagnostics);
  readValue(document, "playAreaWidth6K", settings.playAreaWidth6K, diagnostics);
  readValue(document, "playAreaWidth7K", settings.playAreaWidth7K, diagnostics);
  readValue(document, "playAreaWidth8K", settings.playAreaWidth8K, diagnostics);
  readValue(document, "playAreaWidth9K", settings.playAreaWidth9K, diagnostics);
  readValue(document, "playAreaWidth10K", settings.playAreaWidth10K,
            diagnostics);
  readValue(document, "playAreaWidth14K", settings.playAreaWidth14K,
            diagnostics);
  readValue(document, "playAreaWidth24K", settings.playAreaWidth24K, diagnostics);
  readValue(document, "playAreaWidth48K", settings.playAreaWidth48K, diagnostics);
  readValue(document, "judgementIndicatorEnabled",
            settings.judgementIndicatorEnabled, diagnostics);
  readValue(document, "judgementIndicatorY", settings.judgementIndicatorY,
            diagnostics);
  readValue(document, "judgementIndicatorWidthScale",
            settings.judgementIndicatorWidthScale, diagnostics);
  readValue(document, "judgementIndicatorLineThicknessPercent",
            settings.judgementIndicatorLineThicknessPercent, diagnostics);
  readValue(document, "judgementIndicatorEventHeightPercent",
            settings.judgementIndicatorEventHeightPercent, diagnostics);
  readValue(document, "judgementIndicatorEventThicknessPercent",
            settings.judgementIndicatorEventThicknessPercent, diagnostics);
  if (const auto found = document.find("judgementIndicatorColorization");
      found != document.end()) {
    if (!found->is_object()) {
      invalidValue("judgementIndicatorColorization", "expected object", diagnostics);
    } else {
      auto &colorization = settings.judgementIndicatorColorization;
      readEnum(*found, "mode", colorization.mode, diagnostics);
      const auto readStyle = [&diagnostics](const json &value,
                                            judgement_indicator::EventStyle &style) {
        readValue(value, "visible", style.visible, diagnostics);
        if (const auto color = value.find("color"); color != value.end()) {
          const auto rgb = color->is_string()
              ? built_in_notes::parseColor(color->get_ref<const std::string &>()) : std::nullopt;
          if (rgb) style.color = *rgb;
          else invalidValue("judgementIndicatorColorization.color",
                            "expected six-digit RGB color", diagnostics);
        }
      };
      if (const auto outer = found->find("outerRange"); outer != found->end()) {
        if (outer->is_object()) readStyle(*outer, colorization.outerRange);
        else invalidValue("judgementIndicatorColorization.outerRange", "expected object", diagnostics);
      }
      if (const auto judgements = found->find("judgements"); judgements != found->end()) {
        if (judgements->is_object()) {
          for (const auto &option : player_settings::kJudgementTextVisibilityOptions) {
            if (const auto entry = judgements->find(option.label); entry != judgements->end()) {
              if (entry->is_object()) readStyle(*entry, colorization.judgements[option.judgement]);
              else invalidValue("judgementIndicatorColorization.judgements",
                                "expected judgement object", diagnostics);
            }
          }
        } else invalidValue("judgementIndicatorColorization.judgements", "expected object", diagnostics);
      }
      if (const auto ranges = found->find("ranges"); ranges != found->end()) {
        if (ranges->is_array()) {
          colorization.ranges.clear();
          const auto count = std::min(ranges->size(), judgement_indicator::kMaxColorRanges);
          if (ranges->size() > count)
            invalidValue("judgementIndicatorColorization.ranges", "too many ranges", diagnostics);
          for (std::size_t index = 0; index < count; ++index) {
            const auto &entry = (*ranges)[index];
            if (!entry.is_object()) {
              invalidValue("judgementIndicatorColorization.ranges", "expected range object", diagnostics);
              continue;
            }
            judgement_indicator::ColorRange range;
            readValue(entry, "fromMilliseconds", range.fromMilliseconds, diagnostics);
            readValue(entry, "toMilliseconds", range.toMilliseconds, diagnostics);
            readStyle(entry, range.style);
            colorization.ranges.push_back(range);
          }
          const auto before = colorization.ranges;
          judgement_indicator::sanitizeColorization(colorization);
          if (colorization.ranges != before)
            invalidValue("judgementIndicatorColorization.ranges",
                         "ranges sorted, bounded, or invalid overlaps removed", diagnostics);
        } else invalidValue("judgementIndicatorColorization.ranges", "expected array", diagnostics);
      }
    }
  }
  readValue(document, "judgementIndicatorRangeMilliseconds",
            settings.judgementIndicatorRangeMilliseconds, diagnostics);
  if (const auto found = document.find("keybombs"); found != document.end()) {
    if (found->is_object()) {
      for (const int mode : built_in_notes::kModes) {
        const auto modeStyles = found->find(std::to_string(mode));
        if (modeStyles == found->end()) continue;
        if (!modeStyles->is_object()) {
          invalidValue("keybombs", "expected mode object", diagnostics);
          continue;
        }
        for (const auto &option : player_settings::kJudgementTextVisibilityOptions) {
          const auto entry = modeStyles->find(option.label);
          if (entry == modeStyles->end()) continue;
          if (!entry->is_object()) {
            invalidValue("keybombs", "expected judgement object", diagnostics);
            continue;
          }
          auto &style = settings.keybombs[mode][option.judgement];
          readValue(*entry, "visible", style.visible, diagnostics);
          readValue(*entry, "sizePercent", style.sizePercent, diagnostics);
          readValue(*entry, "opacityPercent", style.opacityPercent, diagnostics);
          if (const auto color = entry->find("color"); color != entry->end()) {
            const auto rgb = color->is_string()
                ? built_in_notes::parseColor(color->get_ref<const std::string &>()) : std::nullopt;
            if (rgb) style.color = *rgb;
            else invalidValue("keybombs.color", "expected six-digit RGB color", diagnostics);
          }
          style = keybomb::sanitize(style);
        }
      }
    } else {
      invalidValue("keybombs", "expected object", diagnostics);
    }
  }
  if (const auto found = document.find("judgementTextVisibility"); found != document.end()) {
    if (found->is_object()) {
      for (const auto &option : player_settings::kJudgementTextVisibilityOptions) {
        readValue(*found, option.label, settings.judgementTextVisibility.*option.member,
                  diagnostics);
      }
      readValue(*found, "COMBO", settings.judgementTextVisibility.combo, diagnostics);
    } else {
      invalidValue("judgementTextVisibility", "expected object", diagnostics);
    }
  }
  readValue(document, "judgementTextY", settings.judgementTextY, diagnostics);
  settings.judgementTimingY = std::clamp(settings.judgementTextY +
      (AppSettings::PresentationSettings(orientation).judgementTimingY -
       AppSettings::kDefaultJudgementTextY), 0.0f, 1.0f);
  readValue(document, "judgementTimingY", settings.judgementTimingY, diagnostics);
  readValue(document, "judgementTextSizePercent", settings.judgementTextSizePercent, diagnostics);
  readValue(document, "judgementTextBold", settings.judgementTextBold, diagnostics);
  readValue(document, "judgementComboSeparated", settings.judgementComboSeparated, diagnostics);
  readValue(document, "comboTextY", settings.comboTextY, diagnostics);
  readValue(document, "comboTextSizePercent", settings.comboTextSizePercent, diagnostics);
  readValue(document, "comboTextBold", settings.comboTextBold, diagnostics);
  readValue(document, "judgementTimingSizePercent", settings.judgementTimingSizePercent, diagnostics);
  readValue(document, "judgementTimingBold", settings.judgementTimingBold, diagnostics);
  readValue(document, "pacemakerDiffY", settings.pacemakerDiffY, diagnostics);
  readValue(document, "pacemakerDiffSizePercent", settings.pacemakerDiffSizePercent, diagnostics);
  readValue(document, "pacemakerDiffBold", settings.pacemakerDiffBold, diagnostics);
  int feedbackSizeVersion = 1;
  readValue(document, "judgementFeedbackSizeVersion", feedbackSizeVersion, diagnostics);
  if (feedbackSizeVersion < 2) {
    // Version 2 makes the former 200% size the new 100% baseline.
    if (document.contains("judgementTextSizePercent"))
      settings.judgementTextSizePercent = static_cast<int>(std::lround(
          std::clamp(settings.judgementTextSizePercent, 50, 200) / 2.0f));
    if (document.contains("judgementTimingSizePercent"))
      settings.judgementTimingSizePercent = static_cast<int>(std::lround(
          std::clamp(settings.judgementTimingSizePercent, 50, 200) / 2.0f));
  }
  readEnum(document, "judgementIndicatorRenderMode",
           settings.judgementIndicatorRenderMode, diagnostics);
  readValue(document, "judgementCounterEnabled",
            settings.judgementCounterEnabled, diagnostics);
  readEnum(document, "judgementCounterPosition",
           settings.judgementCounterPosition, diagnostics);
  readEnum(document, "judgementTimingFastSlowCriteria",
           settings.judgementTimingFastSlowCriteria, diagnostics);
  readEnum(document, "judgementTimingMillisecondsCriteria",
           settings.judgementTimingMillisecondsCriteria, diagnostics);
  readEnum(document, "gaugeBarPosition", settings.gaugeBarPosition,
           diagnostics);
  readSkinProfileSettings(document, settings.skin, diagnostics);
}

AppSettings settingsFromJson(const json &document,
                             std::vector<std::string> &diagnostics) {
  AppSettings settings;
  readStoragePreferences(document, settings.storagePreferences, diagnostics);
  if (!document.contains("selectedGaugeAutoShiftMode") &&
      document.contains("selectedGaugeType")) {
    settings.selectedGaugeAutoShiftMode = "none";
  }
  readEnum(document, "notePriorityMode", settings.notePriorityMode, diagnostics);
  readValue(document, "chatteringPreventionEnabled",
            settings.chatteringPreventionEnabled, diagnostics);
  readValue(document, "chatteringThresholdMs", settings.chatteringThresholdMs, diagnostics);
  readValue(document, "audioOffsetMs", settings.audioOffsetMs, diagnostics);
  readValue(document, "visualOffsetMs", settings.visualOffsetMs, diagnostics);
  if (document.contains("visibleTimeDurationMilliseconds")) {
    readValue(document, "visibleTimeDurationMilliseconds",
              settings.visibleTimeDurationMilliseconds, diagnostics);
  } else {
    int legacyGreenNumber = settings.visibleTimeGreenNumber();
    if (readValue(document, "visibleTimeGreenNumber", legacyGreenNumber,
                  diagnostics)) {
      settings.setVisibleTimeGreenNumber(legacyGreenNumber);
    }
  }
  readValue(document, "gameplayHispeed", settings.gameplayHispeed,
            diagnostics);
  readValue(document, "hispeedMargin", settings.hispeedMargin, diagnostics);
  readValue(document, "visibleTimeUseMilliseconds",
            settings.visibleTimeUseMilliseconds, diagnostics);
  readEnum(document, "hispeedFixMode", settings.hispeedFixMode, diagnostics);
  readValue(document, "inputKeysoundEnabled", settings.inputKeysoundEnabled,
            diagnostics);
  // Seed BOTH categories before reading overrides, including partially missing
  // documents. The runtime output selects a category after the device opens.
  settings.captureAudioTimingProfile();
  if (const auto profiles = document.find("audioTimingProfiles"); profiles != document.end()) {
    if (profiles->is_object()) {
      for (const auto &[name, index] : {std::pair{"nonBluetooth", 0}, std::pair{"bluetooth", 1}}) {
        if (const auto block = profiles->find(name); block != profiles->end()) {
          if (!block->is_object()) {
            invalidValue(name, "expected audio timing profile object", diagnostics);
            continue;
          }
          auto &profile = (*settings.audioTimingProfiles)[index];
          readValue(*block, "audioOffsetMs", profile.audioOffsetMs, diagnostics);
          readValue(*block, "visualOffsetMs", profile.visualOffsetMs, diagnostics);
          readValue(*block, "inputKeysoundEnabled", profile.inputKeysoundEnabled, diagnostics);
        }
      }
    } else {
      invalidValue("audioTimingProfiles", "expected object", diagnostics);
    }
  }
  const auto &initialTiming = (*settings.audioTimingProfiles)[0];
  settings.audioOffsetMs = initialTiming.audioOffsetMs;
  settings.visualOffsetMs = initialTiming.visualOffsetMs;
  settings.inputKeysoundEnabled = initialTiming.inputKeysoundEnabled;
  readValue(document, "prepMetronomeEnabled", settings.prepMetronomeEnabled,
            diagnostics);
  readValue(document, "prepMetronomeMaxDurationMilliseconds",
            settings.prepMetronomeMaxDurationMilliseconds, diagnostics);
  // Existing profiles predate the reminder; enable it by default only for newcomers.
  settings.ipadGestureReminderEnabled = false;
  readValue(document, "ipadGestureReminderEnabled",
            settings.ipadGestureReminderEnabled, diagnostics);
  readValue(document, "startLaneIndicatorsEnabled",
            settings.startLaneIndicatorsEnabled, diagnostics);
  readValue(document, "showInvisibleNotes", settings.showInvisibleNotes,
            diagnostics);
  readValue(document, "showPastNotes", settings.showPastNotes, diagnostics);
  readValue(document, "markProcessedNotes", settings.markProcessedNotes,
            diagnostics);
  readValue(document, "customJudge", settings.customJudge, diagnostics);
  readValue(document, "showJudgeArea", settings.showJudgeArea, diagnostics);
  readValue(document, "notesDisplayTimingAutoAdjust",
            settings.notesDisplayTimingAutoAdjust, diagnostics);
  readValue(document, "notesDisplayTimingMilliseconds",
            settings.notesDisplayTimingMilliseconds, diagnostics);
  readAutoSaveReplay(document, settings.autoSaveReplay, diagnostics);
  readValue(document, "guideSoundEffects", settings.guideSoundEffects,
            diagnostics);
  readValue(document, "extraNoteDepth", settings.extraNoteDepth,
            diagnostics);
  readValue(document, "mineMode", settings.mineMode, diagnostics);
  readValue(document, "scrollMode", settings.scrollMode, diagnostics);
  readValue(document, "longNoteModifierMode", settings.longNoteModifierMode,
            diagnostics);
  readValue(document, "sevenToNinePattern", settings.sevenToNinePattern,
            diagnostics);
  readValue(document, "sevenToNineType", settings.sevenToNineType,
            diagnostics);
  readValue(document, "constantScroll", settings.constantScroll,
            diagnostics);
  readValue(document, "constantFadeInMilliseconds",
            settings.constantFadeInMilliseconds, diagnostics);
  readValue(document, "touchVisualizationEnabled",
            settings.touchVisualizationEnabled, diagnostics);
  settings.replayPreferences.renderTouchPoints = settings.touchVisualizationEnabled;
  if (const auto preferences = document.find("replayPreferences");
      preferences != document.end()) {
    if (!preferences->is_object()) {
      invalidValue("replayPreferences", "expected object", diagnostics);
    } else {
      readValue(*preferences, "exportFps", settings.replayPreferences.exportFps,
                diagnostics);
      readValue(*preferences, "exportFullResolution",
                settings.replayPreferences.exportFullResolution, diagnostics);
      readValue(*preferences, "renderTouchPoints",
                settings.replayPreferences.renderTouchPoints, diagnostics);
      readValue(*preferences, "renderGhosts",
                settings.replayPreferences.renderGhosts, diagnostics);
      readValue(*preferences, "autoKeySound",
                settings.replayPreferences.autoKeySound, diagnostics);
    }
  }
  readEnum(document, "chartPreviewMode", settings.chartPreviewMode, diagnostics);
  readValue(document, "chartPreviewFallbackHighlight",
            settings.chartPreviewFallbackHighlight, diagnostics);
  readValue(document, "archiveChartPreviewEnabled",
            settings.archiveChartPreviewEnabled, diagnostics);
  readValue(document, "findBmsSkipUnarchivingForNonSolidArchives",
            settings.findBmsSkipUnarchivingForNonSolidArchives, diagnostics);
  readValue(document, "bgaEnabled", settings.bgaEnabled, diagnostics);
  readValue(document, "bgaBrightnessPercent", settings.bgaBrightnessPercent,
            diagnostics);
  readValue(document, "bgaBlurStrength", settings.bgaBlurStrength, diagnostics);
  readEnum(document, "bgaDisplayMode", settings.bgaDisplayMode, diagnostics);
  readValue(document, "hispeedAutoAdjust", settings.hispeedAutoAdjust,
            diagnostics);
  readEnum(document, "uiThemeMode", settings.uiThemeMode, diagnostics);
  readEnum(document, "screenOrientation", settings.screenOrientation, diagnostics);
  readValue(document, "iosMetalDisplayLink", settings.iosMetalDisplayLink, diagnostics);
  readValue(document, "systemPlaybackShowJacket",
            settings.systemPlaybackShowJacket, diagnostics);
  readValue(document, "systemPlaybackShowTitle",
            settings.systemPlaybackShowTitle, diagnostics);
  readValue(document, "systemPlaybackShowArtist",
            settings.systemPlaybackShowArtist, diagnostics);
  readValue(document, "musicPlayerPlaybackRatePercent",
            settings.musicPlayerPlaybackRatePercent, diagnostics);
  readEnum(document, "musicPlayerPlaybackMode",
           settings.musicPlayerPlaybackMode, diagnostics);
  readValue(document, "gameplayClubModeEnabled",
            settings.gameplayClubModeEnabled, diagnostics);
  readValue(document, "musicPlayerClubModeEnabled",
            settings.musicPlayerClubModeEnabled, diagnostics);
  std::string selectedGameplayRuleset = settings.selectedGameplayRuleset;
  if (readValue(document, "selectedGameplayRuleset", selectedGameplayRuleset,
                diagnostics)) {
    if (gameplayRulesetFromId(selectedGameplayRuleset).has_value()) {
      settings.selectedGameplayRuleset = std::move(selectedGameplayRuleset);
    } else {
      invalidValue("selectedGameplayRuleset", "expected lr2 or beatoraja",
                   diagnostics);
    }
  }
  readValue(document, "selectedGaugeType", settings.selectedGaugeType,
            diagnostics);
  readValue(document, "selectedGaugeAutoShiftMode",
            settings.selectedGaugeAutoShiftMode, diagnostics);
  readValue(document, "selectedGaugeAutoShiftLowerBound",
            settings.selectedGaugeAutoShiftLowerBound, diagnostics);
  readValue(document, "selectedPlayOption", settings.selectedPlayOption,
            diagnostics);
  readValue(document, "selectedLnMode", settings.selectedLnMode, diagnostics);
  readValue(document, "selectedAssistOption", settings.selectedAssistOption,
            diagnostics);
  readValue(document, "selectedPacemakerTarget",
            settings.selectedPacemakerTarget, diagnostics);
  readValue(document, "pacemakerDisplayMode", settings.pacemakerDisplayMode, diagnostics);
  readValue(document, "quickRetryEnabled", settings.quickRetryEnabled, diagnostics);
  readValue(document, "quickRetryAllConditionsFail", settings.quickRetryAllConditionsFail, diagnostics);
  readValue(document, "quickRetryGauge", settings.quickRetryGauge, diagnostics);
  readValue(document, "quickRetryPacemaker", settings.quickRetryPacemaker, diagnostics);
  readValue(document, "quickRetryGoals", settings.quickRetryGoals, diagnostics);
  readValue(document, "quickRetryNewPattern", settings.quickRetryNewPattern, diagnostics);
  readValue(document, "selectedPacemakerGoalId",
            settings.selectedPacemakerGoalId, diagnostics);
  readBoundedSkinString(document, "skinModeFilterName",
                        settings.skinModeFilterName, diagnostics);
  readBoundedSkinString(document, "skinSortId", settings.skinSortId,
                        diagnostics);
  readBoundedSkinString(document, "skinDifficultyFilterName",
                        settings.skinDifficultyFilterName, diagnostics);
  readBoundedSkinString(document, "skinChartReplicationMode",
                        settings.skinChartReplicationMode, diagnostics);
  readValue(document, "skinMusicSelectInput", settings.skinMusicSelectInput,
            diagnostics);
  readValue(document, "skinMusicSelectScrollDurationLow",
            settings.skinMusicSelectScrollDurationLow, diagnostics);
  readValue(document, "skinMusicSelectScrollDurationHigh",
            settings.skinMusicSelectScrollDurationHigh, diagnostics);
  readValue(document, "skinMusicSelectAnalogTicksPerScroll",
            settings.skinMusicSelectAnalogTicksPerScroll, diagnostics);
  readValue(document, "skinMusicSelectMaxSearchBarCount",
            settings.skinMusicSelectMaxSearchBarCount, diagnostics);
  readValue(document, "skinSelectSoundSetPath",
            settings.skinSelectSoundSetPath, diagnostics);
  readValue(document, "skinSelectSoundSetBookmark",
            settings.skinSelectSoundSetBookmark, diagnostics);
  readValue(document, "skinPlayer2RandomOption",
            settings.skinPlayer2RandomOption, diagnostics);
  readValue(document, "independentPlayer2Option",
            settings.independentPlayer2Option, diagnostics);
  readValue(document, "skinDoublePlayOption", settings.skinDoublePlayOption,
            diagnostics);
  if (document.contains("skinBgaMode")) {
    readValue(document, "skinBgaMode", settings.skinBgaMode, diagnostics);
  } else {
    // The selector value was introduced after bgaEnabled. Preserve the
    // existing profile setting's ON/OFF state rather than displaying ON for
    // profiles that already disabled BGA.
    settings.skinBgaMode = settings.bgaEnabled ? 0 : 2;
  }
  if (document.contains("skinBgaExpandMode")) {
    readValue(document, "skinBgaExpandMode", settings.skinBgaExpandMode,
              diagnostics);
  } else {
    switch (settings.bgaDisplayMode) {
    case AppSettings::BgaDisplayMode::Stretch:
      settings.skinBgaExpandMode = 0;
      break;
    case AppSettings::BgaDisplayMode::NoExpand:
      settings.skinBgaExpandMode = 2;
      break;
    default:
      settings.skinBgaExpandMode = 1;
      break;
    }
  }
  readBoundedSkinString(document, "skinTargetId", settings.skinTargetId,
                        diagnostics);
  readBoundedSkinTargetList(document, settings.skinTargetList, diagnostics);
  readValue(document, "selectedPlaybackRatePercent",
            settings.selectedPlaybackRatePercent, diagnostics);
  readEnum(document, "selectedPlaybackMode", settings.selectedPlaybackMode,
           diagnostics);
  // Migrate the former shared policy. Split the old Aery defaults by mode,
  // while retaining explicitly customized or empty selections for both modes.
  auto sharedMode = AppSettings::ScratchlessMode::SelectedTables;
  readEnum(document, "scratchlessMode", sharedMode, diagnostics);
  settings.scratchless5K.mode = settings.scratchless7K.mode = sharedMode;
  std::vector<std::string> sharedUrls;
  if (readValue(document, "scratchlessTableUrls", sharedUrls, diagnostics)) {
    const bool previousDefaults = sharedUrls.size() == 2 &&
        std::ranges::find(sharedUrls, settings.scratchless5K.tableUrls.front()) != sharedUrls.end() &&
        std::ranges::find(sharedUrls, settings.scratchless7K.tableUrls.front()) != sharedUrls.end();
    if (!previousDefaults) {
      settings.scratchless5K.tableUrls = settings.scratchless7K.tableUrls = sharedUrls;
    }
  }
  for (const auto keyMode : {5, 7}) {
    const char *key = keyMode == 5 ? "scratchless5K" : "scratchless7K";
    if (const auto found = document.find(key); found != document.end()) {
      if (found->is_object()) {
        auto &policy = settings.scratchlessForKeyMode(keyMode);
        readEnum(*found, "mode", policy.mode, diagnostics);
        readValue(*found, "tableUrls", policy.tableUrls, diagnostics);
      } else {
        invalidValue(key, "expected object", diagnostics);
      }
    }
  }
  readValue(document, "aeryDifficultyTablesSeeded", settings.aeryDifficultyTablesSeeded, diagnostics);
  readValue(document, "defaultDifficultyTablesSeeded",
            settings.defaultDifficultyTablesSeeded, diagnostics);

  const auto irObject = document.find("ir");
  if (irObject != document.end()) {
    if (!irObject->is_object()) {
      invalidValue("ir", "expected object", diagnostics);
    } else {
      const auto providers = irObject->find("providers");
      if (providers == irObject->end() || !providers->is_object()) {
        invalidValue("ir.providers", "expected object", diagnostics);
      } else {
        for (const auto &[providerId, encoded] : providers->items()) {
          if (!encoded.is_object()) {
            invalidValue("ir.providers." + providerId, "expected object",
                         diagnostics);
            continue;
          }
          ir::IrProviderSettings provider;
          readValue(encoded, "enabled", provider.enabled, diagnostics);
          readValue(encoded, "autoSubmit", provider.autoSubmit, diagnostics);
          readValue(encoded, "serverOrigin", provider.serverOrigin,
                    diagnostics);
          const auto normalized =
              ir::normalizeServerOrigin(provider.serverOrigin);
          if (!normalized) {
            invalidValue("ir.providers." + providerId + ".serverOrigin",
                         "expected absolute HTTP or HTTPS origin", diagnostics);
            provider.serverOrigin = std::string(ir::kDefaultTachiServerOrigin);
          } else {
            provider.serverOrigin = *normalized;
          }
          settings.irProviders[providerId] = std::move(provider);
        }
      }
    }
  }

  const auto audio = document.find("audio");
  if (audio != document.end()) {
    if (!audio->is_object()) {
      diagnostics.push_back("Invalid setting 'audio': expected object");
    } else {
      readValue(*audio, "outputDeviceId",
                settings.audioVideo.audio.outputDeviceId, diagnostics);
      std::string confirmedDevice;
      if (settings.audioVideo.audio.outputDeviceId.starts_with("portaudio:") &&
          readValue(*audio, "confirmedOutputDeviceId", confirmedDevice, diagnostics)) {
        auto &settingsAudio = settings.audioVideo.audio;
        settingsAudio.legacyOutputDeviceId = std::move(settingsAudio.outputDeviceId);
        settingsAudio.outputDeviceId = std::move(confirmedDevice);
      }
      readValue(*audio, "requestedSampleRate",
                settings.audioVideo.audio.requestedSampleRate, diagnostics);
      readValue(*audio, "requestedBufferFrames",
                settings.audioVideo.audio.requestedBufferFrames, diagnostics);
      readValue(*audio, "masterVolume", settings.audioVideo.audio.masterVolume,
                diagnostics);
      readValue(*audio, "bgmVolume", settings.audioVideo.audio.bgmVolume,
                diagnostics);
      readValue(*audio, "monoAudio", settings.audioVideo.audio.monoAudio, diagnostics);
      readValue(*audio, "keysoundVolume",
                settings.audioVideo.audio.keysoundVolume, diagnostics);
      readValue(*audio, "menuSfxVolume",
                settings.audioVideo.audio.menuSfxVolume, diagnostics);
      readValue(*audio, "gameplaySfxVolume",
                settings.audioVideo.audio.gameplaySfxVolume, diagnostics);
    }
  }

  const auto video = document.find("video");
  if (video != document.end()) {
    if (!video->is_object()) {
      diagnostics.push_back("Invalid setting 'video': expected object");
    } else {
      readEnum(*video, "mode", settings.audioVideo.video.mode, diagnostics);
      readValue(*video, "displayIndex", settings.audioVideo.video.displayIndex,
                diagnostics);
      readValue(*video, "width", settings.audioVideo.video.width, diagnostics);
      readValue(*video, "height", settings.audioVideo.video.height,
                diagnostics);
      readValue(*video, "vsync", settings.audioVideo.video.vsync, diagnostics);
      readValue(*video, "msaaSamples", settings.audioVideo.video.msaaSamples, diagnostics);
      readValue(*video, "frameCap", settings.audioVideo.video.frameCap,
                diagnostics);
    }
  }

  settings.presentation(AppSettings::PresentationOrientation::Portrait).useLegacyWidths();
  const auto presentations = document.find("presentations");
  if (presentations == document.end()) {
    readPresentation(document, settings.presentation(), diagnostics);
    settings.presentation(AppSettings::PresentationOrientation::Portrait).skin =
        settings.presentation().skin;
    settings.skinSafetyLevel = settings.presentation().skin.safetyLevel;
  } else if (!presentations->is_object()) {
    invalidValue("presentations", "expected object", diagnostics);
  } else {
    for (auto orientation : player_settings::kPresentationOrientations) {
      const auto name = player_settings::presentationOrientationName(orientation);
      const auto block = presentations->find(name);
      if (block == presentations->end()) continue;
      if (!block->is_object()) {
        invalidValue(std::string("presentations.") + name, "expected object", diagnostics);
        continue;
      }
      readPresentation(*block, settings.presentation(orientation), diagnostics, orientation);
    }
  }
  readEnum(document, "skinSafetyLevel", settings.skinSafetyLevel, diagnostics);

  const json beforeSanitize = settingsToJson(settings);
  settings.sanitize();
  if (settingsToJson(settings) != beforeSanitize) {
    diagnostics.push_back("One or more settings were outside valid ranges and "
                          "were sanitized");
  }
  return settings;
}

AppSettingsLoadStatus mapFailure(versioned_json::LoadStatus status) {
  if (status == versioned_json::LoadStatus::IoError) {
    return AppSettingsLoadStatus::IoError;
  }
  if (status == versioned_json::LoadStatus::FutureVersion) {
    return AppSettingsLoadStatus::FutureVersion;
  }
  if (status == versioned_json::LoadStatus::Missing) {
    return AppSettingsLoadStatus::Missing;
  }
  return AppSettingsLoadStatus::Invalid;
}
} // namespace

AppSettingsLoadResult
AppSettingsStore::Load(const std::filesystem::path &settingsJson) {
  const std::array<versioned_json::Migration, 8> migrations = {
      [](json &document, std::string &) {
        document["schemaVersion"] = 1;
        return true;
      },
      [](json &document, std::string &) {
        if (!document.contains("ir")) {
          document["ir"] = json::object();
        }
        if (document["ir"].is_object() &&
            !document["ir"].contains("providers")) {
          document["ir"]["providers"] = json::object();
        }
        if (document["ir"].is_object() &&
            document["ir"].value("providers", json{}).is_object() &&
            !document["ir"]["providers"].contains("tachi")) {
          document["ir"]["providers"]["tachi"] = {
              {"enabled", false},
              {"autoSubmit", false},
              {"serverOrigin", ir::kDefaultTachiServerOrigin},
          };
        }
        return true;
      },
      [](json &document, std::string &) {
        if (!document.contains("selectedGameplayRuleset")) {
          document["selectedGameplayRuleset"] = "lr2";
        }
        return true;
      },
      [](json &document, std::string &) {
        if (!document.contains("skin")) {
          document["skin"] = {
              {"gameplayCompatibilityEnabled", false},
              {"selected7KeyEntry", nullptr},
              {"entries", json::array()},
          };
        }
        return true;
      },
      [](json &document, std::string &) {
        if (!document.contains("visibleTimeDurationMilliseconds") &&
            document.contains("visibleTimeGreenNumber")) {
          const auto &legacy = document["visibleTimeGreenNumber"];
          if (legacy.is_number_integer()) {
            if (legacy.is_number_unsigned()) {
              const auto value = legacy.get<std::uint64_t>();
              if (value <= static_cast<std::uint64_t>(
                               std::numeric_limits<int>::max())) {
                document["visibleTimeDurationMilliseconds"] =
                    AppSettings::greenNumberToDurationMilliseconds(
                        static_cast<int>(value));
              }
            } else {
              const auto value = legacy.get<std::int64_t>();
              if (value >= static_cast<std::int64_t>(
                               std::numeric_limits<int>::lowest()) &&
                  value <= static_cast<std::int64_t>(
                               std::numeric_limits<int>::max())) {
                document["visibleTimeDurationMilliseconds"] =
                    AppSettings::greenNumberToDurationMilliseconds(
                        static_cast<int>(value));
              }
            }
          }
        }
        return true;
      },
      [](json &document, std::string &) {
        // Versions through schema 5 represented fixed Hi-Speed as a second
        // multiplier layered over duration and either chart/time-weighted BPM.
        // That state has no Beatoraja-equivalent persisted value. Migrate to
        // the upstream default fixed MAIN mode and discard the transient
        // multiplier rather than silently retaining a different note speed.
        if (!document.contains("hispeedFixMode")) {
          document["hispeedFixMode"] =
              static_cast<int>(AppSettings::HiSpeedFixMode::Main);
        }
        if (!document.contains("gameplayHispeed")) {
          document["gameplayHispeed"] = 1.0F;
        }
        if (!document.contains("hispeedMargin")) {
          document["hispeedMargin"] = AppSettings::kDefaultHispeedMargin;
        }
        return true;
      },
      [](json &document, std::string &) {
        if (!document.contains("skin")) {
          document["skin"] = json::object();
        }
        if (document["skin"].is_object() &&
            !document["skin"].contains("safetyLevel")) {
          document["skin"]["safetyLevel"] =
              static_cast<int>(skin::SkinSafetyLevel::Standard);
        }
        return true;
      },
      [](json &, std::string &) {
        // The decoder initializes missing presentation blocks from legacy
        // fields once; subsequent saves write both named blocks.
        return true;
      }};
  auto loaded = versioned_json::loadAndMigrate(
      settingsJson, kCurrentSchemaVersion, migrations);

  AppSettingsLoadResult result;
  result.diagnostics = std::move(loaded.diagnostics);
  if (loaded.status != versioned_json::LoadStatus::Loaded) {
    result.status = mapFailure(loaded.status);
    result.settings.sanitize();
    return result;
  }
  result.status = AppSettingsLoadStatus::Loaded;
  result.settings = settingsFromJson(loaded.document, result.diagnostics);
  return result;
}

AppSettingsLoadResult
AppSettingsStore::LoadLegacyCfg(const std::filesystem::path &settingsCfg) {
  AppSettingsLoadResult result;
  std::error_code ec;
  const bool exists = std::filesystem::exists(settingsCfg, ec);
  if (ec) {
    result.status = AppSettingsLoadStatus::Invalid;
    result.diagnostics.push_back("Legacy settings existence check failed: " +
                                 ec.message());
    result.settings.sanitize();
    return result;
  }
  if (!exists) {
    result.status = AppSettingsLoadStatus::Missing;
    result.settings.sanitize();
    return result;
  }
  ec.clear();
  if (!std::filesystem::is_regular_file(settingsCfg, ec) || ec) {
    result.status = AppSettingsLoadStatus::Invalid;
    result.diagnostics.push_back(
        ec ? "Legacy settings type check failed: " + ec.message()
           : "Legacy settings path is not a regular file");
    result.settings.sanitize();
    return result;
  }
  AppSettings parsed;
  parsed.ipadGestureReminderEnabled = false;
  parsed.selectedGaugeAutoShiftMode = "none";
  if (!AppSettings::loadLegacyCfg(settingsCfg, parsed, &result.diagnostics)) {
    result.status = AppSettingsLoadStatus::Invalid;
    result.settings.sanitize();
    return result;
  }
  result.settings = std::move(parsed);
  result.status = AppSettingsLoadStatus::Loaded;
  return result;
}

bool AppSettingsStore::Save(const std::filesystem::path &settingsJson,
                            const AppSettings &settings,
                            std::string &errorMessage) {
  AppSettings sanitized = settings;
  sanitized.sanitize();
  return versioned_json::saveAtomic(settingsJson, settingsToJson(sanitized),
                                    errorMessage);
}

#ifdef APP_SETTINGS_STORE_TESTING
AppSettingsLoadResult
AppSettingsStore::LoadLegacyCfgStreamForTesting(std::istream &input) {
  AppSettingsLoadResult result;
  AppSettings parsed;
  parsed.ipadGestureReminderEnabled = false;
  parsed.selectedGaugeAutoShiftMode = "none";
  if (!AppSettings::parseLegacyCfg(input, parsed, &result.diagnostics)) {
    result.status = AppSettingsLoadStatus::Invalid;
    result.settings.sanitize();
    return result;
  }
  result.settings = std::move(parsed);
  result.status = AppSettingsLoadStatus::Loaded;
  return result;
}
#endif
