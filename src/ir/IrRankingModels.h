#pragma once

#include "../i18n/Localization.h"

#include "../bms_parser.hpp"
#include "../scene/play/GameplayScoreState.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <utility>
#include <compare>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ir {

enum class ChartRankingStatus;

struct IrChartQuery {
  int keyMode = 0;
  std::string chartMd5;
  std::string chartSha256;
  int totalNotes = 0;

  bool operator==(const IrChartQuery &) const = default;
};

struct IrChartQueryBuildOutcome {
  std::optional<IrChartQuery> value;
  std::string diagnostic;
};

struct IrChartRankingEntry {
  int rank = 0;
  std::string providerEntryId;
  std::string playerName;
  int score = 0;
  int maxScore = 0;
  std::optional<int> pGreat;
  std::optional<int> great;
  std::optional<int> good;
  std::optional<int> bad;
  std::optional<int> poor;
  std::optional<int> earlyPGreat;
  std::optional<int> latePGreat;
  std::optional<int> earlyGreat;
  std::optional<int> lateGreat;
  std::optional<int> earlyGood;
  std::optional<int> lateGood;
  std::optional<int> earlyBad;
  std::optional<int> lateBad;
  std::optional<int> earlyPoor;
  std::optional<int> latePoor;
  int clearType = kClearTypeFailedRank;
  std::optional<int> badPoints;
  std::optional<int> maxCombo;
  std::optional<std::int64_t> achievedAtUnixMillis;
  bool currentUser = false;

  bool operator==(const IrChartRankingEntry &) const = default;
};

// Drivers fill a mutable vector. Published rankings share sealed pages so an
// appended page does not move rows retained by a previous UI snapshot.
class IrRankingEntries {
  using Row = IrChartRankingEntry;
  using Rows = std::vector<Row>;
  struct Page {
    std::size_t offset;
    std::shared_ptr<const Rows> rows;
  };
  std::vector<Page> pages_;
  std::size_t published_ = 0;
  std::optional<std::size_t> own_;
  Rows rows_;

  Rows &editable() {
    if (pages_.empty()) return rows_;
    Rows flat;
    flat.reserve(size());
    for (const auto &page : pages_)
      flat.insert(flat.end(), page.rows->begin(), page.rows->end());
    flat.insert(flat.end(), rows_.begin(), rows_.end());
    clear();
    rows_ = std::move(flat);
    return rows_;
  }

public:
  IrRankingEntries() = default;
  IrRankingEntries(Rows rows) : rows_(std::move(rows)) {}
  IrRankingEntries(std::initializer_list<Row> rows) : rows_(rows) {}

  std::size_t size() const { return published_ + rows_.size(); }
  bool empty() const { return size() == 0; }
  void clear() { pages_.clear(); published_ = 0; rows_.clear(); own_.reset(); }
  void push_back(Row row) { rows_.push_back(std::move(row)); }

  const Row &operator[](std::size_t index) const {
    if (index >= published_) return rows_[index - published_];
    const auto page = std::prev(std::ranges::upper_bound(pages_, index, {}, &Page::offset));
    return (*page->rows)[index - page->offset];
  }
  const Row &at(std::size_t index) const {
    if (index >= size()) throw std::out_of_range("ranking row");
    return (*this)[index];
  }
  const Row &front() const { return (*this)[0]; }
  const Row &back() const { return (*this)[size() - 1]; }
  Row &operator[](std::size_t index) { return editable()[index]; }
  Row &front() { return editable().front(); }
  Row &back() { return editable().back(); }

  struct const_iterator {
    using value_type = Row;
    using difference_type = std::ptrdiff_t;
    using iterator_category = std::forward_iterator_tag;
    const IrRankingEntries *entries = nullptr;
    std::size_t index = 0;
    const Row &operator*() const { return (*entries)[index]; }
    const Row *operator->() const { return &**this; }
    const_iterator &operator++() { ++index; return *this; }
    const_iterator operator++(int) { auto copy = *this; ++*this; return copy; }
    difference_type operator-(const_iterator other) const {
      return static_cast<difference_type>(index) - static_cast<difference_type>(other.index);
    }
    bool operator==(const const_iterator &) const = default;
  };
  const_iterator begin() const { return {this, 0}; }
  const_iterator end() const { return {this, size()}; }
  auto begin() { return editable().begin(); }
  auto end() { return editable().end(); }

  bool operator==(const IrRankingEntries &other) const {
    return std::ranges::equal(*this, other);
  }
  std::optional<std::size_t> currentUserIndex() const {
    if (own_) return own_;
    for (std::size_t i = 0; i < rows_.size(); ++i)
      if (rows_[i].currentUser) return published_ + i;
    return {};
  }
  void seal() {
    if (rows_.empty()) return;
    own_ = currentUserIndex();
    const auto count = rows_.size();
    pages_.push_back({published_, std::make_shared<const Rows>(std::move(rows_))});
    published_ += count;
    rows_.clear();
  }
  void append(IrRankingEntries incoming) {
    seal();
    incoming.seal();
    if (!own_ && incoming.own_) own_ = published_ + *incoming.own_;
    for (auto &page : incoming.pages_)
      pages_.push_back({published_ + page.offset, std::move(page.rows)});
    published_ += incoming.published_;
  }
};

struct IrChartRanking {
  std::string providerId;
  IrChartQuery chart;
  int totalPlayers = 0;
  IrRankingEntries entries;
  std::optional<std::string> nextPageToken;
  std::int64_t fetchedAtUnixMillis = 0;
  // Supplemental rows around the authenticated player, separate from the
  // contiguous top pages used for pagination and population statistics.
  std::vector<IrChartRankingEntry> nearbyEntries;

  bool operator==(const IrChartRanking &) const = default;
};

struct IrLocalComparison {
  i18n::Text label;
  int score = 0;
  int maxScore = 0;
  int clearType = kClearTypeFailedRank;
  std::optional<int> badPoints;
  std::optional<int> maxCombo;

  bool operator==(const IrLocalComparison &) const = default;
};

struct IrRankingRequest {
  std::uint64_t generation = 0;
  std::string profileId;
  std::string providerId;
  std::string serverOrigin;
  IrChartQuery chart;
  std::optional<IrLocalComparison> localComparison;

  bool operator==(const IrRankingRequest &) const = default;
};

struct IrRankingCacheKey {
  std::string profileId;
  std::string providerId;
  std::string serverOrigin;
  int keyMode = 0;
  std::string chartSha256;
  int totalNotes = 0;

  auto operator<=>(const IrRankingCacheKey &) const = default;
};

struct IrRankingCacheKeyBuildOutcome {
  std::optional<IrRankingCacheKey> value;
  std::string diagnostic;
};

enum class IrRankingSnapshotState {
  Closed,
  Loading,
  Succeeded,
  ChartNotFound,
  AuthenticationRequired,
  TransientFailure,
  Unsupported,
  MalformedResponse,
  OversizedResponse,
  Cancelled,
};

struct IrRankingSnapshot {
  std::uint64_t revision = 0;
  std::uint64_t generation = 0;
  IrRankingSnapshotState state = IrRankingSnapshotState::Closed;
  std::optional<IrRankingRequest> request;
  std::shared_ptr<const IrChartRanking> ranking;
  std::string diagnostic;
  bool fromCache = false;
  bool loadingNextPage = false;
  bool paginationBlocked = false;
};

struct IrRankingInvalidation {
  std::optional<std::string> profileId;
  std::optional<std::string> providerId;
  std::optional<std::string> serverOrigin;
  std::optional<std::string> chartSha256;
  bool clearVisible = true;
};

[[nodiscard]] IrChartQueryBuildOutcome
makeIrChartQuery(const bms_parser::ChartMeta &meta) noexcept;

[[nodiscard]] std::optional<int>
calculateIrBadPoints(int bad, int poor, int kPoor) noexcept;

[[nodiscard]] IrRankingCacheKeyBuildOutcome
makeIrRankingCacheKey(const IrRankingRequest &request) noexcept;

[[nodiscard]] IrRankingSnapshotState
snapshotStateFor(ChartRankingStatus status) noexcept;

[[nodiscard]] std::string
describeIrRankingCacheKey(const IrRankingCacheKey &key);

[[nodiscard]] std::string describeIrChartRanking(const IrChartRanking &ranking);

} // namespace ir
