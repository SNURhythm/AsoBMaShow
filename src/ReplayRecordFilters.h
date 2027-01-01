#pragma once
#include "ClearLampOrder.h"

#include "PlayOptionUtils.h"
#include "ReplayClearMarkUtils.h"
#include "ResultRecordSummary.h"
#include "repositories/ReplayRepository.h"
#include "ScoreRankUtils.h"
#include "scene/play/RhythmState.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

enum class ReplayRecordSortCriterion {
  Newest,
  ClearMark,
  Score,
  MaxCombo,
};

struct ReplayRecordFilters {
  std::optional<int> clearMarkRank;
  std::optional<std::string> playOption;
  std::optional<std::string> scoreRank;
  ReplayRecordSortCriterion sort = ReplayRecordSortCriterion::Newest;
};

namespace replay_record_filters {

inline int clearMarkBucket(int clearTypeRank) {
  clearTypeRank = normalizeClearLamp(clearTypeRank);
  if (clearTypeRank >= kClearTypeMaxRank) return kClearTypeMaxRank;
  if (clearTypeRank >= kClearTypePerfectRank) return kClearTypePerfectRank;
  if (clearTypeRank >= kClearTypeFullComboRank) {
    return kClearTypeFullComboRank;
  }
  if (clearTypeRank >= kClearTypeExHardClearRank) {
    return kClearTypeExHardClearRank;
  }
  if (clearTypeRank >= kClearTypeHardClearRank) {
    return kClearTypeHardClearRank;
  }
  if (clearTypeRank >= kClearTypeNormalClearRank) {
    return kClearTypeNormalClearRank;
  }
  if (clearTypeRank >= kClearTypeEasyClearRank) {
    return kClearTypeEasyClearRank;
  }
  if (clearTypeRank >= kClearTypeAssistedEasyClearRank) {
    return kClearTypeAssistedEasyClearRank;
  }
  if (clearTypeRank >= kClearTypeLightAssistedEasyClearRank) {
    return kClearTypeLightAssistedEasyClearRank;
  }
  return kClearTypeFailedRank;
}

inline std::string
normalizedPlayOptionForFilter(const std::optional<std::string> &option) {
  return option.has_value() ? play_options::normalizePlayOption(*option)
                            : "NORMAL";
}

inline bool matchesPlayOption(const ReplaySummary &summary,
                              const std::string &filterOption) {
  const std::string normalizedFilter =
      play_options::normalizePlayOption(filterOption);
  const std::string option = normalizedPlayOptionForFilter(summary.playOption);
  const std::string option2 =
      normalizedPlayOptionForFilter(summary.playOption2);
  if (normalizedFilter == "NORMAL") {
    return play_options::isNormalPlayOption(option) &&
           play_options::isNormalPlayOption(option2);
  }
  return option == normalizedFilter || option2 == normalizedFilter;
}

inline bool matches(const ReplaySummary &summary,
                    const ReplayRecordFilters &filters) {
  if (filters.clearMarkRank.has_value() &&
      clearMarkBucket(replay_clear_mark::effectiveClearRank(summary)) !=
          *filters.clearMarkRank) {
    return false;
  }
  if (filters.playOption.has_value() &&
      !matchesPlayOption(summary, *filters.playOption)) {
    return false;
  }
  if (filters.scoreRank.has_value() &&
      score_rank::labelForScore(summary.finalScore, summary.maxScore) !=
          *filters.scoreRank) {
    return false;
  }
  return true;
}

inline bool
supportsScoreRankFilter(const std::vector<ReplaySummary> &summaries) {
  return std::any_of(summaries.begin(), summaries.end(),
                     [](const ReplaySummary &summary) {
                       return !summary.courseReplay && summary.maxScore > 0;
                     });
}

inline std::vector<ReplaySummary>
apply(const std::vector<ReplaySummary> &summaries,
      const ReplayRecordFilters &filters) {
  ReplayRecordFilters effectiveFilters = filters;
  if (effectiveFilters.scoreRank.has_value() &&
      !supportsScoreRankFilter(summaries)) {
    effectiveFilters.scoreRank.reset();
  }

  std::vector<ReplaySummary> result;
  result.reserve(summaries.size());
  for (const ReplaySummary &summary : summaries) {
    if (matches(summary, effectiveFilters)) {
      result.push_back(summary);
    }
  }

  std::stable_sort(result.begin(), result.end(),
                   [&](const ReplaySummary &a, const ReplaySummary &b) {
                     const int aClearRank =
                         replay_clear_mark::effectiveClearRank(a);
                     const int bClearRank =
                         replay_clear_mark::effectiveClearRank(b);
                     switch (effectiveFilters.sort) {
                     case ReplayRecordSortCriterion::ClearMark:
                       if (clearLampOrder(aClearRank) != clearLampOrder(bClearRank)) {
                         return clearLampOrder(aClearRank) > clearLampOrder(bClearRank);
                       }
                       if (a.finalScore != b.finalScore) {
                         return a.finalScore > b.finalScore;
                       }
                       if (a.maxCombo != b.maxCombo) {
                         return a.maxCombo > b.maxCombo;
                       }
                       break;
                     case ReplayRecordSortCriterion::Score:
                       if (a.finalScore != b.finalScore) {
                         return a.finalScore > b.finalScore;
                       }
                       if (clearLampOrder(aClearRank) != clearLampOrder(bClearRank)) {
                         return clearLampOrder(aClearRank) > clearLampOrder(bClearRank);
                       }
                       if (a.maxCombo != b.maxCombo) {
                         return a.maxCombo > b.maxCombo;
                       }
                       break;
                     case ReplayRecordSortCriterion::MaxCombo:
                       if (a.maxCombo != b.maxCombo) {
                         return a.maxCombo > b.maxCombo;
                       }
                       if (a.finalScore != b.finalScore) {
                         return a.finalScore > b.finalScore;
                       }
                       if (clearLampOrder(aClearRank) != clearLampOrder(bClearRank)) {
                         return clearLampOrder(aClearRank) > clearLampOrder(bClearRank);
                       }
                       break;
                     case ReplayRecordSortCriterion::Newest:
                       break;
                     }
                     return a.id > b.id;
                   });
  return result;
}

inline bool hasActiveCriteria(const ReplayRecordFilters &filters) {
  return filters.clearMarkRank.has_value() || filters.playOption.has_value() ||
         filters.scoreRank.has_value() ||
         filters.sort != ReplayRecordSortCriterion::Newest;
}

inline bool matchesPlayOption(const ResultRecordSummary &summary,
                              const std::string &filterOption) {
  if (summary.autoPlayReplay.has_value()) {
    return matchesPlayOption(*summary.autoPlayReplay, filterOption);
  }
  if (!summary.playOption.has_value()) {
    return false;
  }
  const std::string normalizedFilter =
      play_options::normalizePlayOption(filterOption);
  const std::string option =
      normalizedPlayOptionForFilter(summary.playOption);
  const std::string option2 =
      normalizedPlayOptionForFilter(summary.playOption2);
  if (normalizedFilter == "NORMAL") {
    return play_options::isNormalPlayOption(option) &&
           play_options::isNormalPlayOption(option2);
  }
  return option == normalizedFilter || option2 == normalizedFilter;
}

inline bool matches(const ResultRecordSummary &summary,
                    const ReplayRecordFilters &filters) {
  if (filters.clearMarkRank.has_value() &&
      (!summary.clearRankAvailable ||
       clearMarkBucket(summary.clearRank) != normalizeClearLamp(*filters.clearMarkRank))) {
    return false;
  }
  if (filters.playOption.has_value() &&
      !matchesPlayOption(summary, *filters.playOption)) {
    return false;
  }
  if (filters.scoreRank.has_value() &&
      (!summary.scoreAvailable || !summary.maxScoreAvailable ||
       summary.maxScore <= 0 ||
       score_rank::labelForScore(summary.score, summary.maxScore) !=
           *filters.scoreRank)) {
    return false;
  }
  return true;
}

inline bool
supportsScoreRankFilter(const std::vector<ResultRecordSummary> &summaries) {
  return std::any_of(summaries.begin(), summaries.end(),
                     [](const ResultRecordSummary &summary) {
                       return summary.scoreAvailable &&
                              summary.maxScoreAvailable && summary.maxScore > 0;
                     });
}

inline std::vector<std::size_t>
matchingIndices(const std::vector<ResultRecordSummary> &summaries,
                const ReplayRecordFilters &filters) {
  ReplayRecordFilters effectiveFilters = filters;
  if (effectiveFilters.scoreRank.has_value() &&
      !supportsScoreRankFilter(summaries)) {
    effectiveFilters.scoreRank.reset();
  }

  std::vector<std::size_t> result;
  result.reserve(summaries.size());
  for (std::size_t i = 0; i < summaries.size(); ++i)
    if (matches(summaries[i], effectiveFilters)) result.push_back(i);

  std::stable_sort(
      result.begin(), result.end(),
      [&](std::size_t left, std::size_t right) {
        const auto &a = summaries[left];
        const auto &b = summaries[right];
        if (a.autoPlay != b.autoPlay) {
          return a.autoPlay;
        }
        switch (effectiveFilters.sort) {
        case ReplayRecordSortCriterion::ClearMark:
          if (a.clearRankAvailable != b.clearRankAvailable) {
            return a.clearRankAvailable;
          }
          if (a.clearRankAvailable && clearLampOrder(a.clearRank) != clearLampOrder(b.clearRank)) {
            return clearLampOrder(a.clearRank) > clearLampOrder(b.clearRank);
          }
          if (a.scoreAvailable != b.scoreAvailable) {
            return a.scoreAvailable;
          }
          if (a.scoreAvailable && a.score != b.score) {
            return a.score > b.score;
          }
          if (a.maxCombo != b.maxCombo) {
            return a.maxCombo > b.maxCombo;
          }
          break;
        case ReplayRecordSortCriterion::Score:
          if (a.scoreAvailable != b.scoreAvailable) {
            return a.scoreAvailable;
          }
          if (a.scoreAvailable && a.score != b.score) {
            return a.score > b.score;
          }
          if (a.clearRankAvailable != b.clearRankAvailable) {
            return a.clearRankAvailable;
          }
          if (a.clearRankAvailable && clearLampOrder(a.clearRank) != clearLampOrder(b.clearRank)) {
            return clearLampOrder(a.clearRank) > clearLampOrder(b.clearRank);
          }
          if (a.maxCombo != b.maxCombo) {
            return a.maxCombo > b.maxCombo;
          }
          break;
        case ReplayRecordSortCriterion::MaxCombo:
          if (a.maxCombo != b.maxCombo) {
            return a.maxCombo > b.maxCombo;
          }
          if (a.scoreAvailable != b.scoreAvailable) {
            return a.scoreAvailable;
          }
          if (a.scoreAvailable && a.score != b.score) {
            return a.score > b.score;
          }
          if (a.clearRankAvailable != b.clearRankAvailable) {
            return a.clearRankAvailable;
          }
          if (a.clearRankAvailable && clearLampOrder(a.clearRank) != clearLampOrder(b.clearRank)) {
            return clearLampOrder(a.clearRank) > clearLampOrder(b.clearRank);
          }
          break;
        case ReplayRecordSortCriterion::Newest:
          if (a.displayedTimeUnixMillis != b.displayedTimeUnixMillis) {
            return a.displayedTimeUnixMillis > b.displayedTimeUnixMillis;
          }
          return false;
        }
        if (a.displayedTimeUnixMillis != b.displayedTimeUnixMillis) {
          return a.displayedTimeUnixMillis > b.displayedTimeUnixMillis;
        }
        return a.stableKey() < b.stableKey();
      });
  return result;
}

inline std::vector<ResultRecordSummary>
apply(const std::vector<ResultRecordSummary> &summaries,
      const ReplayRecordFilters &filters) {
  const auto indices = matchingIndices(summaries, filters);
  std::vector<ResultRecordSummary> result;
  result.reserve(indices.size());
  for (const auto index : indices) result.push_back(summaries[index]);
  return result;
}

} // namespace replay_record_filters
