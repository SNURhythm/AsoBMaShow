#pragma once

#include "ArchiveFile.h"
#include "ChartLaneOptions.h"
#include "ChartLanePreparation.h"
#include "ChartPlayability.h"
#include "CoursePlaySession.h"
#include "DurablePayloadLimits.h"
#include "ReplayData.h"
#include "ResultContracts.h"
#include "bms_parser.hpp"
#include "path.h"
#include "replay/ReplayOption.h"
#include "utils/Ascii.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace play_options {

struct PlayOptionReplayInfo {
  std::optional<std::string> option;
  std::optional<long long> seed;
  std::optional<std::string> option2;
  std::optional<long long> seed2;
};

struct PlayModeDisplayLabel {
  std::string mode;
  std::string laneOrder;
};

inline constexpr auto kPlayOptions = replay::kBeatorajaReplayOptions;

inline void trimOptionWhitespace(std::string &value) {
  value.erase(value.begin(),
              std::find_if(value.begin(), value.end(), [](unsigned char c) {
                return std::isspace(c) == 0;
              }));
  value.erase(
      std::find_if(value.rbegin(), value.rend(),
                   [](unsigned char c) { return std::isspace(c) == 0; })
          .base(),
      value.end());
}

inline std::string normalizeLaneAssignNotation(std::string notation) {
  trimOptionWhitespace(notation);

  std::transform(notation.begin(), notation.end(), notation.begin(),
                 [](unsigned char c) {
                   return static_cast<char>(std::toupper(c));
                 });

  constexpr std::array<std::string_view, 4> prefixes = {
      "ASSIGN:", "ASSIGN-", "MANUAL:", "MANUAL-"};
  for (std::string_view prefix : prefixes) {
    if (notation.rfind(prefix, 0) == 0) {
      notation.erase(0, prefix.size());
      break;
    }
  }

  std::string result;
  result.reserve(notation.size());
  bool hasDigit = false;
  for (unsigned char c : notation) {
    if (std::isspace(c) || c == '-' || c == '_' || c == '/' || c == ':') {
      continue;
    }
    const char upper = static_cast<char>(std::toupper(c));
    hasDigit = hasDigit || (upper >= '1' && upper <= '9');
    result.push_back(upper);
  }
  return hasDigit ? result : "";
}

inline std::optional<std::string>
laneAssignNotationFromOption(const std::string &option) {
  const std::string normalized = normalizeLaneAssignNotation(option);
  if (normalized.empty()) {
    return std::nullopt;
  }
  for (char c : normalized) {
    if (c != 'S' && c != 'L' && c != 'R' && (c < '1' || c > '9') &&
        (c < 'A' || c > 'E')) {
      return std::nullopt;
    }
  }
  return normalized;
}

inline std::string makeLaneAssignOption(const std::string &notation) {
  const auto normalized = laneAssignNotationFromOption(notation);
  return normalized.has_value() ? "ASSIGN:" + *normalized : "NORMAL";
}

inline std::string defaultLaneAssignNotation(
    const bms_parser::ChartMeta &meta) {
  constexpr std::string_view keySymbols = "123456789ABCDE";
  const auto keyLanes = meta.GetKeyLaneIndices();
  const auto scratchLanes = meta.GetScratchLaneIndices();
  if (keyLanes.empty() || keyLanes.size() > keySymbols.size() ||
      scratchLanes.size() > (meta.IsDP ? 2u : 1u)) return {};
  std::string notation;
  if (meta.IsDP && scratchLanes.size() >= 2) {
    notation.push_back('L');
  } else if (!meta.IsDP && !scratchLanes.empty()) {
    notation.push_back('S');
  }
  notation.append(keySymbols.substr(0, keyLanes.size()));
  if (meta.IsDP && scratchLanes.size() >= 2) {
    notation.push_back('R');
  }
  return notation;
}

inline bool validateLaneAssignOption(const bms_parser::ChartMeta &meta,
                                     const std::string &option,
                                     std::string *error = nullptr) {
  const auto notation = laneAssignNotationFromOption(option);
  if (!notation.has_value()) {
    if (error != nullptr) {
      *error = "Invalid lane assign notation.";
    }
    return false;
  }
  return bms_parser::ValidateLaneAssignNotation(meta, *notation, error);
}

inline std::string normalizePlayOption(std::string option) {
  trimOptionWhitespace(option);
  std::transform(option.begin(), option.end(), option.begin(),
                 [](unsigned char c) {
                   if (c == '_' || c == ' ') {
                     return '-';
                   }
                   return static_cast<char>(std::toupper(c));
                 });
  if (option == "OFF") {
    return "NORMAL";
  }
  for (std::string_view candidate : kPlayOptions) {
    if (option == candidate) {
      return option;
    }
  }
  if (const auto notation = laneAssignNotationFromOption(option);
      notation.has_value()) {
    return "ASSIGN:" + *notation;
  }
  return "NORMAL";
}

inline bool isNormalPlayOption(const std::string &option) {
  return normalizePlayOption(option) == "NORMAL";
}

inline bool usesRandomizer(const std::string &option) {
  const std::string normalized = normalizePlayOption(option);
  return normalized == "RANDOM" || normalized == "R-RANDOM" ||
         normalized == "S-RANDOM" || normalized == "SPIRAL" ||
         normalized == "H-RANDOM" || normalized == "ALL-SCR" ||
         normalized == "RANDOM-EX" || normalized == "S-RANDOM-EX";
}

inline bool usesRandomizer(const std::optional<std::string> &option) {
  return option.has_value() && usesRandomizer(*option);
}

inline bool isLaneShuffleOption(const std::optional<std::string> &option) {
  const std::string normalized =
      option.has_value() ? normalizePlayOption(*option) : "NORMAL";
  return normalized == "MIRROR" || normalized == "RANDOM" ||
         normalized == "R-RANDOM" || normalized == "RANDOM-EX";
}

inline std::optional<std::string>
formatLaneOrderSummary(const bms_parser::ChartMeta &meta,
                       const std::vector<int> &laneOrder) {
  const std::vector<int> destinationLanes = meta.GetTotalLaneIndices();
  if (destinationLanes.empty() || laneOrder.size() != destinationLanes.size()) {
    return std::nullopt;
  }

  std::unordered_map<int, char> laneToSymbol;
  const auto scratchLanes = meta.GetScratchLaneIndices();
  if (meta.IsDP) {
    if (scratchLanes.size() >= 2) {
      laneToSymbol[scratchLanes.front()] = 'L';
      laneToSymbol[scratchLanes.back()] = 'R';
    }
  } else if (!scratchLanes.empty()) {
    laneToSymbol[scratchLanes.front()] = 'S';
  }

  constexpr std::string_view keySymbols = "123456789ABCDE";
  const auto keyLanes = meta.GetKeyLaneIndices();
  if (keyLanes.size() > keySymbols.size()) {
    return std::nullopt;
  }
  for (size_t i = 0; i < keyLanes.size(); ++i) {
    laneToSymbol[keyLanes[i]] = keySymbols[i];
  }

  std::string result;
  result.reserve(laneOrder.size());
  for (int sourceLane : laneOrder) {
    const auto symbol = laneToSymbol.find(sourceLane);
    if (symbol == laneToSymbol.end()) {
      return std::nullopt;
    }
    result.push_back(symbol->second);
  }
  return result;
}

inline std::optional<std::vector<int>>
laneOrderForPlayOption(const bms_parser::ChartMeta &meta,
                       const std::optional<std::string> &option,
                       const std::optional<long long> &seed, int player) {
  const std::string normalized =
      option.has_value() ? normalizePlayOption(*option) : "NORMAL";
  if (usesRandomizer(normalized) && !seed.has_value()) {
    return std::nullopt;
  }

  auto modifier = bms_parser::CreatePlayOptionModifier(
      normalized, seed.value_or(-1), player);
  if (modifier == nullptr) {
    return std::nullopt;
  }

  const auto totalLanes = meta.GetTotalLaneIndices();
  if (totalLanes.empty()) {
    return std::nullopt;
  }
  const int laneCount = *std::max_element(totalLanes.begin(), totalLanes.end()) + 1;
  if (laneCount <= 0) {
    return std::nullopt;
  }

  bms_parser::Chart syntheticChart;
  syntheticChart.Meta = meta;
  auto measure = std::make_unique<bms_parser::Measure>();
  auto timeline = std::make_unique<bms_parser::TimeLine>(laneCount, false);
  measure->TimeLines.push_back(timeline.get());
  timeline.release();
  syntheticChart.Measures.push_back(measure.get());
  measure.release();
  modifier->Modify(syntheticChart);
  return modifier->GetLaneOrder(meta);
}

inline std::optional<std::string> formatLaneShuffleSummary(
    const bms_parser::ChartMeta &meta, const std::optional<std::string> &option,
    const std::optional<long long> &seed,
    const std::optional<std::string> &option2 = std::nullopt,
    const std::optional<long long> &seed2 = std::nullopt) {
  if (!isLaneShuffleOption(option) &&
      (!meta.IsDP || !isLaneShuffleOption(option2))) {
    return std::nullopt;
  }

  const std::vector<int> identityLaneOrder = meta.GetTotalLaneIndices();
  std::vector<int> combinedLaneOrder = identityLaneOrder;
  auto mergeLaneOrder = [&](const std::vector<int> &laneOrder) {
    if (laneOrder.size() != combinedLaneOrder.size() ||
        laneOrder.size() != identityLaneOrder.size()) {
      return;
    }
    for (size_t i = 0; i < laneOrder.size(); ++i) {
      if (laneOrder[i] != identityLaneOrder[i]) {
        combinedLaneOrder[i] = laneOrder[i];
      }
    }
  };

  if (isLaneShuffleOption(option)) {
    const auto laneOrder = laneOrderForPlayOption(meta, option, seed, 0);
    if (!laneOrder.has_value()) {
      return std::nullopt;
    }
    mergeLaneOrder(*laneOrder);
  }
  if (meta.IsDP && isLaneShuffleOption(option2)) {
    const auto laneOrder = laneOrderForPlayOption(meta, option2, seed2, 1);
    if (!laneOrder.has_value()) {
      return std::nullopt;
    }
    mergeLaneOrder(*laneOrder);
  }

  return formatLaneOrderSummary(meta, combinedLaneOrder);
}

inline bool hasSamePatternRandomization(
    const bms_parser::ChartMeta &meta,
    const std::optional<std::string> &option = std::nullopt,
    const std::optional<std::string> &option2 = std::nullopt) {
  return !meta.RandomValues.empty() || usesRandomizer(option) ||
         usesRandomizer(option2);
}

inline bool hasSamePatternRandomization(const ReplayData &replay) {
  return !replay.randomValues.empty() ||
         hasSamePatternRandomization(replay.chartMeta, replay.playOption,
                                     replay.playOption2);
}

inline std::string
formatPlayOptionLabel(const std::optional<std::string> &option,
                      const std::optional<long long> &seed = std::nullopt,
                      const std::optional<std::string> &option2 = std::nullopt,
                      const std::optional<long long> &seed2 = std::nullopt) {
  if (option.has_value()) {
    if (const auto assign = laneAssignNotationFromOption(*option);
        assign.has_value()) {
      return "ASSIGN " + *assign;
    }
  }
  const std::string normalizedOption =
      option.has_value() ? normalizePlayOption(*option) : "NORMAL";
  const std::string normalizedOption2 =
      option2.has_value() ? normalizePlayOption(*option2) : "NORMAL";
  const bool hasOption = !isNormalPlayOption(normalizedOption);
  const bool hasOption2 =
      option2.has_value() && !isNormalPlayOption(normalizedOption2);
  if (!hasOption && !hasOption2) {
    return "";
  }

  auto formatSingle = [](const std::string &name,
                         const std::optional<long long> &optionSeed) {
    std::string label = name;
    if (optionSeed.has_value()) {
      label += " #" + std::to_string(*optionSeed);
    }
    return label;
  };

  if (hasOption2) {
    return formatSingle(normalizedOption, seed) + " / " +
           formatSingle(normalizedOption2, seed2);
  }
  return formatSingle(normalizedOption, seed);
}

inline PlayModeDisplayLabel formatPlayModeDisplayLabel(
    const bms_parser::ChartMeta &meta, const std::optional<std::string> &option,
    const std::optional<long long> &seed = std::nullopt,
    const std::optional<std::string> &option2 = std::nullopt,
    const std::optional<long long> &seed2 = std::nullopt) {
  if (option.has_value()) {
    if (const auto assign = laneAssignNotationFromOption(*option);
        assign.has_value()) {
      return {.mode = "ASSIGN", .laneOrder = *assign};
    }
  }

  PlayModeDisplayLabel display{
      .mode = formatPlayOptionLabel(option, seed, option2, seed2)};
  if (display.mode.empty()) {
    display.mode = "NORMAL";
  }

  if (const auto laneSummary =
          formatLaneShuffleSummary(meta, option, seed, option2, seed2);
      laneSummary.has_value()) {
    display.laneOrder = *laneSummary;
  }
  return display;
}

inline PlayModeDisplayLabel formatPlayModeDisplayLabel(
    const ReplayData &replay) {
  return formatPlayModeDisplayLabel(
      replay.chartMeta, replay.playOption, replay.playOptionSeed,
      replay.playOption2, replay.playOption2Seed);
}

inline std::string formatPlayModeLabel(
    const bms_parser::ChartMeta &meta, const std::optional<std::string> &option,
    const std::optional<long long> &seed = std::nullopt,
    const std::optional<std::string> &option2 = std::nullopt,
    const std::optional<long long> &seed2 = std::nullopt) {
  const PlayModeDisplayLabel display =
      formatPlayModeDisplayLabel(meta, option, seed, option2, seed2);
  return display.laneOrder.empty() ? display.mode
                                   : display.mode + " Lane " + display.laneOrder;
}

inline std::string formatPlayModeLabel(const ReplayData &replay) {
  const PlayModeDisplayLabel display = formatPlayModeDisplayLabel(replay);
  return display.laneOrder.empty() ? display.mode
                                   : display.mode + " Lane " + display.laneOrder;
}

inline bool
applyPlayOptionModifier(bms_parser::Chart &chart, const std::string &option,
                        std::optional<long long> seed, int player,
                        std::optional<std::string> &appliedOption,
                        std::optional<long long> &appliedSeed,
                        std::string_view logContext = "play option",
                        std::vector<int> *appliedLaneOrder = nullptr) {
  const std::string normalized = normalizePlayOption(option);
  if (normalized.empty() || normalized == "NORMAL") {
    return true;
  }
  if (laneAssignNotationFromOption(normalized).has_value()) {
    std::string error;
    if (!validateLaneAssignOption(chart.Meta, normalized, &error)) {
      SDL_Log("Invalid %.*s modifier %s: %s",
              static_cast<int>(logContext.size()), logContext.data(),
              normalized.c_str(), error.c_str());
      return false;
    }
  }

  auto modifier = bms_parser::CreatePlayOptionModifier(
      normalized, seed.value_or(-1), player);
  if (modifier == nullptr) {
    SDL_Log("Unsupported %.*s modifier: %s",
            static_cast<int>(logContext.size()), logContext.data(),
            normalized.c_str());
    return false;
  }

  modifier->Modify(chart);
  chart_playability::alignDetachedLongNoteLanes(chart);
  applyEffectiveLongNoteModeToChart(chart);
  appliedOption = modifier->Name();
  appliedSeed = usesRandomizer(*appliedOption)
                    ? std::optional<long long>(modifier->GetSeed())
                    : std::nullopt;
  if (appliedLaneOrder != nullptr) {
    *appliedLaneOrder = modifier->GetLaneOrder(chart.Meta);
  }
  return true;
}

inline bool applyReplayPlayOptions(bms_parser::Chart &chart,
                                   const ReplayData &replay) {
  if (replay.provenance.doublePlayFlip) {
    applyDoublePlayFlipToChart(chart);
  }
  std::optional<std::string> ignoredOption;
  std::optional<long long> ignoredSeed;
  if (replay.playOption.has_value() &&
      !applyPlayOptionModifier(chart, *replay.playOption, replay.playOptionSeed,
                               0, ignoredOption, ignoredSeed, "replay")) {
    return false;
  }
  if (chart.Meta.IsDP && replay.playOption2.has_value() &&
      !applyPlayOptionModifier(chart, *replay.playOption2,
                               replay.playOption2Seed, 1, ignoredOption,
                               ignoredSeed, "replay")) {
    return false;
  }
  return true;
}

inline PlayOptionReplayInfo
applySelectedPlayOptions(bms_parser::Chart &chart, const std::string &option,
                         const std::string &option2, bool doublePlayFlip = false) {
  if (doublePlayFlip) {
    applyDoublePlayFlipToChart(chart);
  }
  PlayOptionReplayInfo info;
  if (!applyPlayOptionModifier(chart, option, std::nullopt, 0, info.option,
                               info.seed)) {
    return {};
  }
  if (usesSeparatePlayer2Option(chart.Meta.IsDP, info.option.value_or("NORMAL")) &&
      !applyPlayOptionModifier(chart, option2, std::nullopt, 1, info.option2,
                               info.seed2)) {
    return {};
  }
  return info;
}

inline PlayOptionReplayInfo
applySelectedPlayOptions(bms_parser::Chart &chart, const std::string &option) {
  return applySelectedPlayOptions(chart, option, option);
}

inline std::optional<std::vector<int>>
randomValuesOrNull(const std::vector<int> &randomValues) {
  if (randomValues.empty()) {
    return std::nullopt;
  }
  return randomValues;
}

inline void assignParsedChartPathMetadata(bms_parser::Chart &chart,
                                          const std::filesystem::path &path) {
  chart.Meta.BmsPath = path;
  std::filesystem::path archivePath;
  std::filesystem::path innerPath;
  if (archive_file::splitVirtualPath(path, archivePath, innerPath)) {
    chart.Meta.Folder =
        archive_file::makeVirtualPath(archivePath, innerPath.parent_path());
  } else {
    chart.Meta.Folder = path.parent_path();
  }
}

inline bool configureParserRandom(
    bms_parser::Parser &parser, const std::optional<unsigned int> &randomSeed,
    const std::optional<std::string> &randomPrng,
    const std::optional<std::vector<int>> &randomValues,
    std::string_view logContext) {
  if (randomPrng.has_value() && !parser.SetRandomPrng(*randomPrng)) {
    SDL_Log("Unsupported %.*s random PRNG: %s",
            static_cast<int>(logContext.size()), logContext.data(),
            randomPrng->c_str());
    archive_file::appendDebugLogLine("Unsupported " + std::string(logContext) +
                                     " random PRNG: " + *randomPrng);
    return false;
  }
  if (randomSeed.has_value()) {
    parser.SetRandomSeed(*randomSeed);
  }
  if (randomValues.has_value()) {
    parser.SetRandomValues(*randomValues);
  }
  return true;
}

inline std::unique_ptr<bms_parser::Chart> parseChartBytes(
    const std::filesystem::path &path, const std::vector<unsigned char> &bytes,
    const std::optional<unsigned int> &randomSeed,
    const std::optional<std::string> &randomPrng,
    const std::optional<std::vector<int>> &randomValues,
    std::atomic_bool &cancelled, std::string_view logContext = "chart",
    std::string *diagnostic = nullptr, bool legacyBmsHeaders = false) {
  if (diagnostic != nullptr) diagnostic->clear();
  if (path.empty()) {
    SDL_Log("Cannot parse %.*s: chart path is empty",
            static_cast<int>(logContext.size()), logContext.data());
    archive_file::appendDebugLogLine(
        "Cannot parse " + std::string(logContext) + ": chart path is empty");
    return nullptr;
  }

  bms_parser::Parser parser;
  parser.SetLegacyBmsHeaders(legacyBmsHeaders);
  if (!configureParserRandom(parser, randomSeed, randomPrng, randomValues,
                             logContext)) {
    return nullptr;
  }

  bms_parser::Chart *parsedChart = nullptr;
  const std::string pathText = fspath_to_utf8(path);
  archive_file::appendDebugLogLine("Parse " + std::string(logContext) +
                                   " from bytes: " + pathText);
  std::filesystem::path archivePath;
  std::filesystem::path innerPath;
  const bool isArchive =
      archive_file::splitVirtualPath(path, archivePath, innerPath);
  parser.Parse(bytes, &parsedChart, false, false, cancelled,
               isArchive ? innerPath : path);
  if (parsedChart != nullptr) {
    assignParsedChartPathMetadata(*parsedChart, path);
    archive_file::appendDebugLogLine(
        "Parse complete " + std::string(logContext) + ": " + pathText +
        " measures=" + std::to_string(parsedChart->Measures.size()));
  } else if (cancelled.load()) {
    archive_file::appendDebugLogLine("Parse cancelled " +
                                     std::string(logContext) + ": " +
                                     pathText);
  } else {
    archive_file::appendDebugLogLine("Parse returned null " +
                                     std::string(logContext) + ": " +
                                     pathText);
  }
  return std::unique_ptr<bms_parser::Chart>(parsedChart);
}

inline std::unique_ptr<bms_parser::Chart>
parseChart(const std::filesystem::path &path,
           const std::optional<unsigned int> &randomSeed,
           const std::optional<std::string> &randomPrng,
           const std::optional<std::vector<int>> &randomValues,
           std::atomic_bool &cancelled, std::string_view logContext = "chart",
           std::string *diagnostic = nullptr, bool legacyBmsHeaders = false) {
  if (diagnostic != nullptr) diagnostic->clear();
  if (path.empty()) {
    SDL_Log("Cannot parse %.*s: chart path is empty",
            static_cast<int>(logContext.size()), logContext.data());
    archive_file::appendDebugLogLine(
        "Cannot parse " + std::string(logContext) + ": chart path is empty");
    return nullptr;
  }

  bms_parser::Parser parser;
  if (!configureParserRandom(parser, randomSeed, randomPrng, randomValues,
                             logContext)) {
    return nullptr;
  }

  bms_parser::Chart *parsedChart = nullptr;
  const std::string pathText = fspath_to_utf8(path);
  archive_file::appendDebugLogLine("Parse " + std::string(logContext) + ": " +
                                   pathText);
  parser.SetLegacyBmsHeaders(legacyBmsHeaders);
  archive_file::parseChart(parser, path, &parsedChart, false, false,
                           cancelled);
  if (parsedChart != nullptr) {
    archive_file::appendDebugLogLine(
        "Parse complete " + std::string(logContext) + ": " + pathText +
        " measures=" + std::to_string(parsedChart->Measures.size()));
  } else if (cancelled.load()) {
    archive_file::appendDebugLogLine("Parse cancelled " +
                                     std::string(logContext) + ": " +
                                     pathText);
  } else {
    archive_file::appendDebugLogLine("Parse returned null " +
                                     std::string(logContext) + ": " +
                                     pathText);
  }
  return std::unique_ptr<bms_parser::Chart>(parsedChart);
}

inline std::unique_ptr<bms_parser::Chart>
parseChart(const std::filesystem::path &path,
           const std::optional<unsigned int> &randomSeed,
           const std::optional<std::string> &randomPrng,
           std::atomic_bool &cancelled, std::string_view logContext = "chart",
           std::string *diagnostic = nullptr) {
  return parseChart(path, randomSeed, randomPrng, std::nullopt, cancelled,
                    logContext, diagnostic);
}

inline std::unique_ptr<bms_parser::Chart>
parseChart(const std::filesystem::path &path, std::atomic_bool &cancelled,
           std::string_view logContext = "chart",
           std::string *diagnostic = nullptr) {
  return parseChart(path, std::nullopt, std::nullopt, std::nullopt, cancelled,
                    logContext, diagnostic);
}

// A path can be reused between selection and launch. Legacy rows without
// a full digest still need a fresh parse; saved plays verify their own facts.
inline bool matchesSelectedChart(std::string_view expectedSha256,
                                 const bms_parser::Chart &parsed) {
  return expectedSha256.size() != 64 ||
         asobmshow::ascii::equalsIgnoreCase(expectedSha256, parsed.Meta.SHA256);
}

inline std::unique_ptr<bms_parser::Chart>
parseChart(const bms_parser::ChartMeta &meta, std::atomic_bool &cancelled,
           std::string_view logContext = "chart",
           std::string *diagnostic = nullptr) {
  auto chart = parseChart(meta.BmsPath, meta.RandomSeed, meta.RandomPrng,
                          randomValuesOrNull(meta.RandomValues), cancelled,
                          logContext, diagnostic);
  if (chart && !matchesSelectedChart(meta.SHA256, *chart)) {
    if (diagnostic) *diagnostic = "The selected chart file has changed.";
    return nullptr;
  }
  return chart;
}

inline bool usesBufferedPmsMapping(const std::filesystem::path &path,
                                   const RulesetDescriptor &ruleset,
                                   int keyMode) {
  static const RulesetDescriptor historical{
      "lr2", 4, "asobmashow-v1", "lr2-v1", "lr2-gauge-v1"};
  if (keyMode != 10 || ruleset != historical) return false;
  auto extension = fspath_to_utf8(path.extension());
  std::transform(extension.begin(), extension.end(), extension.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return extension == ".pms";
}

inline std::unique_ptr<bms_parser::Chart> parseChartForSavedPlay(
    const std::filesystem::path &path, const ScoreProvenance &provenance,
    const bms_parser::ChartMeta &savedMeta,
    const std::optional<unsigned int> &randomSeed,
    const std::optional<std::string> &randomPrng,
    const std::optional<std::vector<int>> &randomValues,
    std::atomic_bool &cancelled, std::string_view context,
    std::string *diagnostic = nullptr,
    const std::vector<unsigned char> *cachedSource = nullptr) {
  // A live practice retry can have only its in-memory parsed metadata.
  // For saved plays the stage proof takes precedence over catalogue metadata.
  const auto *stage = score_provenance::uniqueStageForChart(provenance, savedMeta);
  const bool legacyBmsHeaders = stage ? !stage->revisedBmsHeaders
                                      : !savedMeta.UsesRevisedBmsHeaders;
  if (!usesBufferedPmsMapping(path, provenance.ruleset, savedMeta.KeyMode)) {
    if (cachedSource) {
      return parseChartBytes(path, *cachedSource, randomSeed, randomPrng,
                             randomValues, cancelled, context, diagnostic, legacyBmsHeaders);
    }
    return parseChart(path, randomSeed, randomPrng, randomValues, cancelled,
                      context, diagnostic, legacyBmsHeaders);
  }

  // The v4 buffered reader had no source filename. The same bytes loaded
  // through a .pms path describe a different, nine-key lane assignment.
  if (diagnostic) diagnostic->clear();
  const result_contract::ChartIdentity identity{
      .md5 = savedMeta.MD5, .sha256 = savedMeta.SHA256, .keyMode = savedMeta.KeyMode};
  bms_parser::Parser parser;
  parser.SetLegacyBmsHeaders(legacyBmsHeaders);
  if (cancelled || !result_contract::canonicalChartIdentity(identity, false) ||
      !configureParserRandom(parser, randomSeed, randomPrng, randomValues,
                             context)) {
    return nullptr;
  }
  std::vector<unsigned char> bytes;
  if ((!cachedSource && !archive_file::readFile(path, bytes, diagnostic)) || cancelled)
    return nullptr;
  bms_parser::Chart *raw = nullptr;
  parser.Parse(cachedSource ? *cachedSource : bytes, &raw, false, false, cancelled);
  std::unique_ptr<bms_parser::Chart> chart(raw);
  if (!chart || cancelled) return nullptr;
  const auto &meta = chart->Meta;
  if (result_contract::compareChartIdentity(
          identity, {.md5 = meta.MD5, .sha256 = meta.SHA256, .keyMode = meta.KeyMode}) !=
      result_contract::ChartIdentityMatch::Match) {
    if (diagnostic) *diagnostic = "The historical PMS chart identity differs.";
    return nullptr;
  }
  assignParsedChartPathMetadata(*chart, path);
  return chart;
}

inline std::unique_ptr<bms_parser::Chart>
parseChartForReplay(const std::filesystem::path &path, const ReplayData &replay,
                    std::atomic_bool &cancelled,
                    std::string *diagnostic = nullptr) {
  return parseChartForSavedPlay(
      path, replay.provenance, replay.chartMeta,
      replay.randomSeed, replay.randomPrng, randomValuesOrNull(replay.randomValues),
      cancelled, "replay", diagnostic);
}

inline std::optional<std::vector<result_persistence::ModernCourseEntryFacts>>
prepareCourseEntryFacts(const CoursePlaySession &session,
                        std::atomic_bool &cancelled, std::string &diagnostic) {
  if (session.entries.empty() ||
      session.entries.size() > durable_payload::kMaximumCourseStages) {
    diagnostic = "Course entry count is outside durable limits.";
    return std::nullopt;
  }
  std::vector<result_persistence::ModernCourseEntryFacts> facts;
  try {
    facts.reserve(session.entries.size());
    for (std::size_t index = 0; index < session.entries.size(); ++index) {
      if (cancelled) {
        diagnostic = "Course entry fact preparation was cancelled.";
        return std::nullopt;
      }
      if (index < session.modernCourseStageResults.size()) {
        const auto &stage = session.modernCourseStageResults[index];
        if (stage.stageIndex != static_cast<int>(index) ||
            stage.score.maxScore <= 0 || stage.score.maxScore % 2 != 0 ||
            index >= session.completedResults.size()) {
          diagnostic = "Completed course entry facts are unavailable.";
          return std::nullopt;
        }
        facts.push_back({
            .totalNotes = stage.score.maxScore / 2,
            .playLengthMicros = std::max<std::int64_t>(
                0, session.completedResults[index].meta.PlayLength),
        });
        continue;
      }
      std::unique_ptr<bms_parser::Chart> parsed;
      const bms_parser::Chart *chart =
          session.hasPreparedCourseChart(index)
              ? session.preparedCourseCharts[index].get()
              : nullptr;
      if (chart == nullptr) {
        parsed = parseChart(session.entries[index].meta, cancelled,
                            "course entry facts");
        chart = parsed.get();
      }
      if (chart == nullptr || cancelled) {
        diagnostic = "Unplayed course entry fact preparation failed.";
        return std::nullopt;
      }
      std::int64_t totalNotes = 0;
      for (const auto *measure : chart->Measures) {
        if (measure == nullptr) {
          continue;
        }
        for (const auto *timeline : measure->TimeLines) {
          if (cancelled) {
            diagnostic = "Course entry fact preparation was cancelled.";
            return std::nullopt;
          }
          if (timeline == nullptr) {
            continue;
          }
          for (auto *note : timeline->Notes) {
            if (note != nullptr && !note->IsLandmineNote() &&
                (!note->IsLongNote() ||
                 effectiveLongNoteIsCounted(
                     static_cast<bms_parser::LongNote *>(note), *chart,
                     session.longNoteMode))) {
              ++totalNotes;
            }
          }
        }
      }
      if (totalNotes <= 0 ||
          totalNotes > std::numeric_limits<int>::max() / 2) {
        diagnostic = "Unplayed course entry note count is invalid.";
        return std::nullopt;
      }
      facts.push_back({
          .totalNotes = static_cast<int>(totalNotes),
          .playLengthMicros = std::max<std::int64_t>(0, chart->Meta.PlayLength),
      });
    }
  } catch (const std::exception &error) {
    diagnostic = std::string("Course entry fact preparation failed: ") + error.what();
    return std::nullopt;
  }
  return facts;
}

inline bool applyReplayChartSetup(bms_parser::Chart &chart,
                                  const ReplayData &replay,
                                  std::atomic_bool &cancelled) {
  if (cancelled || !applyReplayPlayOptions(chart, replay)) return false;
  applyEffectiveLongNoteModeToChart(chart, replay.chartMeta.LnMode);
  return !cancelled;
}

inline std::unique_ptr<bms_parser::Chart>
prepareReplayChart(const std::filesystem::path &path, const ReplayData &replay,
                   std::atomic_bool &cancelled,
                   std::string *diagnostic = nullptr,
                   int *authoredLongNoteMode = nullptr) {
  auto chart = parseChartForReplay(path, replay, cancelled, diagnostic);
  const int authored = chart ? chart->Meta.LnMode : 0;
  if (chart == nullptr || !applyReplayChartSetup(*chart, replay, cancelled)) {
    return nullptr;
  }
  if (authoredLongNoteMode) *authoredLongNoteMode = authored;
  return chart;
}

using RetryChartLookup = std::function<std::vector<bms_parser::ChartMeta>(
    const std::string &, const std::string &)>;

inline RetryChartLookup retryChartLookup(auto &repository) {
  return [&repository](const std::string &sha256, const std::string &md5) {
    auto session = repository.OpenSession();
    return session ? session->SelectChartMetaByHash(sha256, md5)
                   : std::vector<bms_parser::ChartMeta>{};
  };
}

// A library path may have been reused since the attempt. Check the parsed
// bytes at every location, including candidates from a stale library index.
// A new RANDOM branch can legitimately change both key mode and note count.
inline std::unique_ptr<bms_parser::Chart> parseVerifiedRetrySource(
    const bms_parser::ChartMeta &source, const std::filesystem::path &livePath,
    std::atomic_bool &cancelled, const RetryChartLookup &lookup,
    const auto &parse) {
  if (cancelled || !result_contract::canonicalChartHashes(
                       source.MD5, source.SHA256, false)) return nullptr;
  const auto read = [&](const std::filesystem::path &path)
      -> std::unique_ptr<bms_parser::Chart> {
    if (cancelled || path.empty()) return nullptr;
    try {
      auto chart = parse(path);
      if (chart && !cancelled && chart->Meta.SHA256 == source.SHA256 &&
          (source.MD5.empty() || chart->Meta.MD5 == source.MD5)) return chart;
    } catch (const std::exception &error) {
      SDL_Log("Retry source could not be read: %s", error.what());
    }
    return nullptr;
  };
  if (auto chart = read(livePath)) return chart;
  if (source.BmsPath != livePath) {
    if (auto chart = read(source.BmsPath)) return chart;
  }
  if (lookup && !cancelled) {
    try {
      for (const auto &candidate : lookup(source.SHA256, source.MD5)) {
        if (cancelled) break;
        if (candidate.BmsPath == source.BmsPath || candidate.BmsPath == livePath)
          continue;
        if (auto chart = read(candidate.BmsPath)) return chart;
      }
    } catch (const std::exception &error) {
      SDL_Log("Retry source lookup failed: %s", error.what());
    }
  }
  return nullptr;
}

inline std::unique_ptr<bms_parser::Chart>
parseChartForRetry(const ReplayData &retrySource,
                   const bms_parser::ChartMeta &fallbackMeta,
                   std::atomic_bool &cancelled, bool samePattern,
                   const RetryChartLookup &lookup = {}) {
  const auto &chartMeta = retrySource.chartMeta.SHA256.empty()
                              ? fallbackMeta : retrySource.chartMeta;
  std::optional<std::string> randomPrng;
  std::optional<unsigned int> randomSeed;
  std::optional<std::vector<int>> randomValues;
  if (samePattern) {
    randomPrng = retrySource.randomPrng.has_value() ? retrySource.randomPrng
                                                    : chartMeta.RandomPrng;
    randomSeed = retrySource.randomSeed.has_value() ? retrySource.randomSeed
                                                    : chartMeta.RandomSeed;
    randomValues = !retrySource.randomValues.empty()
                       ? randomValuesOrNull(retrySource.randomValues)
                       : randomValuesOrNull(chartMeta.RandomValues);
  }
  auto chart = parseVerifiedRetrySource(
      chartMeta, fallbackMeta.BmsPath, cancelled, lookup, [&](const auto &path) {
        if (!samePattern) return parseChart(path, cancelled, "retry");
        auto prepared = parseChartForSavedPlay(
            path, retrySource.provenance, chartMeta,
            randomSeed, randomPrng, randomValues, cancelled, "retry");
        if (prepared && prepared->Meta.KeyMode != chartMeta.KeyMode)
          prepared.reset();
        return prepared;
      });
  if (chart != nullptr && !cancelled) {
    applyEffectiveLongNoteModeToChart(*chart, chartMeta.LnMode);
  }
  return chart;
}

} // namespace play_options
