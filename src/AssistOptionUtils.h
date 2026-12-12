#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace assist_options {
inline constexpr const char *kOff = "OFF";
inline constexpr const char *kDrag = "DRAG";
inline constexpr const char *kBpmGuide = "BPM-GUIDE";
inline constexpr const char *kDragBpmGuide = "DRAG+BPM-GUIDE";
// Result-only assist classification, without enabling an input/play aid.
inline constexpr const char *kAssisted = "ASSISTED";

// Profiles, score provenance and replays share a single canonical option ID.
inline constexpr const char *fromFlags(bool drag, bool bpmGuide) noexcept {
  if (drag) return bpmGuide ? kDragBpmGuide : kDrag;
  return bpmGuide ? kBpmGuide : kOff;
}

inline std::string normalize(std::string option) {
  option.erase(option.begin(), std::find_if_not(option.begin(), option.end(),
                                                [](unsigned char ch) {
                                                  return std::isspace(ch) != 0;
                                                }));
  option.erase(
      std::find_if_not(option.rbegin(), option.rend(),
                       [](unsigned char ch) { return std::isspace(ch) != 0; })
          .base(),
      option.end());
  std::transform(option.begin(), option.end(), option.begin(),
                 [](unsigned char ch) {
                   if (ch == '_' || ch == ' ') {
                     return '-';
                   }
                   return static_cast<char>(std::toupper(ch));
                 });
  if (option == "DRAG" || option == "DRAG-MODE") {
    return kDrag;
  }
  if (option == "BPM-GUIDE" || option == "BPMGUIDE") {
    return kBpmGuide;
  }
  if (option == kDragBpmGuide || option == kAssisted) {
    return option;
  }
  return kOff;
}

inline bool isEnabled(const std::string &option) {
  return normalize(option) != kOff;
}

inline bool isDragMode(const std::string &option) {
  const auto id = normalize(option);
  return id == kDrag || id == kDragBpmGuide;
}

inline bool isBpmGuide(const std::string &option) {
  const auto id = normalize(option);
  return id == kBpmGuide || id == kDragBpmGuide;
}

// BMSPlayer only applies BPM Guide's light-assist result consequence when
// there is an authored BPM range.  The setting remains selected on a
// constant-tempo chart, but has no score/clear effect there.
inline bool bpmGuideAffectsClear(const std::string &option, double minimumBpm,
                                 double maximumBpm) noexcept {
  return isBpmGuide(option) && minimumBpm < maximumBpm;
}

// Score provenance records the effective attempt modifier. A BPM Guide
// setting on a constant-tempo chart is inert in BMSPlayer, so it must not
// turn that otherwise normal attempt into an assisted record.
inline std::string effectiveForChart(std::string option, double minimumBpm,
                                     double maximumBpm) {
  option = normalize(std::move(option));
  // Drag already makes the attempt assisted. Preserve both flags for replay
  // and retry, including STOP guides on charts with constant BPM.
  if (option == kBpmGuide && !(minimumBpm < maximumBpm)) return kOff;
  return option;
}
} // namespace assist_options
