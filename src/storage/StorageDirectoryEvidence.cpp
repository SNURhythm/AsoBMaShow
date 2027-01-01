#include "StorageDirectoryEvidence.h"
#include "../BmsChartFile.h"
#include <algorithm>
#ifdef __APPLE__
#include <sys/attr.h>
#include <unistd.h>
#endif

namespace storage_management {
namespace fs = std::filesystem;
namespace {
// APFS reports a generation for each directory mutation. Other filesystems
// keep the full name check unless both counters are available and consistent.
std::optional<std::uint32_t> directoryGeneration(const fs::path &path, std::size_t expectedCount) {
#ifdef __APPLE__
  struct attrlist attrs{};
  attrs.bitmapcount = ATTR_BIT_MAP_COUNT;
  attrs.commonattr = ATTR_CMN_RETURNED_ATTRS | ATTR_CMN_GEN_COUNT;
  attrs.dirattr = ATTR_DIR_ENTRYCOUNT;
  struct {
    std::uint32_t length;
    attribute_set_t returned;
    std::uint32_t generation, count;
  } info{};
  if (getattrlist(path.c_str(), &attrs, &info, sizeof(info), FSOPT_NOFOLLOW | FSOPT_ATTR_CMN_EXTENDED) == 0 &&
      info.length == sizeof(info) && info.returned.commonattr == attrs.commonattr &&
      info.returned.dirattr == attrs.dirattr && info.count == expectedCount && info.generation)
    return info.generation;
#else
  (void)path; (void)expectedCount;
#endif
  return {};
}
std::vector<fs::path> boundaries(const StorageDirectorySummary &summary) {
  return summary.accessRoot.empty() ? std::vector<fs::path>{} : std::vector<fs::path>{summary.accessRoot};
}
bool active(Checkpoint check, std::string &error) {
  if (!check || check()) return true;
  error = "Cancelled"; return false;
}
// The bounded directory store accepts filename keys only. Encode full chart
// paths here so all scopes share one spill budget without relaxing that rule.
fs::path chartKey(const fs::path &path) {
  constexpr char digits[] = "0123456789abcdef";
  std::string key;
  for (const auto byte : path.generic_u8string()) {
    key.push_back(digits[byte >> 4]); key.push_back(digits[byte & 15]);
  }
  return key;
}
std::optional<fs::path> chartPath(const fs::path &key) {
  const auto encoded = key.generic_u8string();
  if (encoded.size() % 2) return {};
  std::u8string path;
  const auto digit = [](char8_t value) {
    if (value >= u8'0' && value <= u8'9') return value - u8'0';
    return value >= u8'a' && value <= u8'f' ? value - u8'a' + 10 : -1;
  };
  for (std::size_t i = 0; i < encoded.size(); i += 2) {
    const auto high = digit(encoded[i]), low = digit(encoded[i + 1]);
    if (high < 0 || low < 0) return {};
    path.push_back(static_cast<char8_t>((high << 4) | low));
  }
  return fs::path(path);
}
}
StorageDirectoryEvidence::StorageDirectoryEvidence(StorageDirectorySummary &summary, const StoragePreflight &preflight,
    StorageDirectoryLimits limits, StorageEvidenceMetrics *metrics)
    : summary_(summary), preflight_(preflight), limits_(std::move(limits)), metrics_(metrics) {}
bool StorageDirectoryEvidence::Load(Checkpoint check, std::string &error) {
  directory_ = LoadStorageDirectory(summary_, preflight_.request, check, error, limits_);
  if (!directory_) return false;
  charts_ = std::make_unique<StorageDirectoryInventory>(summary_.directory, limits_);
  candidates_ = std::make_unique<StorageDirectoryInventory>(summary_.directory, limits_);
  std::string candidateError;
  if (!directory_->Visit(check, [&](const auto &entry) {
    StorageDiagnostic reason;
    const auto asset = StorageCandidateForEntry(entry, *directory_, preflight_.request.policy, {}, reason);
    if (reason.code == StorageReason::IoError) { candidateError = reason.detail; return false; }
    return !asset || candidates_->Add(entry, candidateError);
  }, error)) { if (!candidateError.empty()) error = candidateError; return false; }
  auto path = summary_.directory;
  for (;;) {
    const auto found = preflight_.directories.find(path);
    if (found != preflight_.directories.end()) {
      const auto &summary = found->second;
      auto ancestor = path == summary_.directory ? nullptr : LoadStorageDirectory(summary, preflight_.request, check, error, limits_);
      if (path != summary_.directory && !ancestor) return false;
      auto &entries = ancestor ? *ancestor : *directory_;
      if (!CaptureCharts(entries, check, error)) return false;
      // Only the stamp and path are needed once ancestor membership is verified.
      StorageDirectorySummary scope;
      scope.directory = path; scope.accessRoot = summary.accessRoot; scope.stamp = summary.stamp;
      scopes_.push_back(std::move(scope));
    }
    if (path == path.root_path()) break;
    path = path.parent_path();
  }
  return LoadDescendants(std::move(check), error);
}
bool StorageDirectoryEvidence::CaptureCharts(const StorageDirectoryInventory &entries, Checkpoint check, std::string &error) {
  std::string storeError;
  if (!entries.Visit(check, [&](const auto &entry) {
    if (entry.kind == StorageEntryKind::Directory || !asobmshow::bms_chart_file::isBmsChartPath(entry.name)) return true;
    auto chart = entry;
    chart.name = chartKey(entries.Directory() / entry.name);
    return charts_->Add(chart, storeError);
  }, error)) { if (!storeError.empty()) error = storeError; return false; }
  return true;
}
bool StorageDirectoryEvidence::LoadDescendants(Checkpoint check, std::string &error) {
  std::vector<fs::path> pending;
  for (const auto &child : summary_.childDirectories) pending.push_back(summary_.directory / child);
  while (!pending.empty()) {
    if (!active(check, error)) return false;
    const auto path = std::move(pending.back()); pending.pop_back();
    const auto found = preflight_.directories.find(path);
    if (found == preflight_.directories.end() || found->second.reason.code != StorageReason::None ||
        found->second.chartFingerprint.empty()) { error = "Descendant chart preflight is incomplete"; return false; }
    const auto &summary = found->second;
    StorageDirectoryInventory charts(path, limits_);
    StorageDirectoryStamp stamp;
    std::string storeError;
    if (!VisitStorageDirectory(path, summary.accessRoot, StorageVisitMode::Preflight, check,
        [&](const auto &entry) {
          return (entry.kind != StorageEntryKind::Directory && !asobmshow::bms_chart_file::isBmsChartPath(entry.name)) ||
              charts.Add(entry, storeError);
        }, stamp, nullptr, error)) { if (!storeError.empty()) error = storeError; return false; }
    // Unrelated media edits invalidate that descendant's own full inventory,
    // not its parent's chart evidence. Chart/subdirectory membership must still
    // match review, and all observed stamps remain protected during encoding.
    auto expected = summary.stamp; expected.modified = stamp.modified;
    if (stamp != expected || charts.Fingerprint(check, error) != summary.chartFingerprint) {
      if (error.empty()) error = "Descendant charts changed since preflight";
      return false;
    }
    if (!CaptureCharts(charts, check, error)) return false;
    StorageDirectorySummary scope;
    scope.directory = path; scope.accessRoot = summary.accessRoot; scope.stamp = stamp;
    scopes_.push_back(std::move(scope));
    // Execution schedules ancestors before descendants, so these summaries
    // cannot be advanced by another directory worker while we capture them.
    for (const auto &child : summary.childDirectories) pending.push_back(path / child);
  }
  return true;
}
bool StorageDirectoryEvidence::CheckScopes(bool changingLocal, Checkpoint check, std::string &error) const {
  for (const auto &scope : scopes_) {
    if (!active(check, error)) return false;
    StorageDirectoryStamp stamp;
    if (metrics_) ++metrics_->directoryChecks;
    if (!ReadStorageDirectoryStamp(scope.directory, scope.accessRoot, stamp, error)) return false;
    auto expected = scope.directory == summary_.directory ? summary_.stamp : scope.stamp;
    if (changingLocal && scope.directory == summary_.directory) expected.modified = stamp.modified;
    if (stamp != expected) { error = "Directory changed since preflight"; return false; }
  }
  std::string chartError;
  if (!charts_->Visit(check, [&](const auto &entry) {
    if (!entry.identity || !entry.fileChange) { chartError = "Chart identity cannot be verified"; return false; }
    if (metrics_) ++metrics_->chartChecks;
    const auto path = chartPath(entry.name);
    if (!path) { chartError = "Chart path cannot be verified"; return false; }
    const auto scope = preflight_.directories.find(path->parent_path());
    if (scope == preflight_.directories.end()) { chartError = "Chart scope cannot be verified"; return false; }
    const auto current = ReadFileIdentity(*path, chartError, boundaries(scope->second));
    if (!current || *current != *entry.identity || ReadStorageFileChangeStamp(*path, chartError) != entry.fileChange) {
      chartError = "Chart changed since preflight"; return false;
    }
    return true;
  }, error)) { if (!chartError.empty()) error = chartError; return false; }
  return true;
}
bool StorageDirectoryEvidence::Unchanged(const fs::path &path, const FileIdentity &identity, std::string &error) const {
  const auto reviewed = directory_->Find(path.filename(), error);
  return reviewed && reviewed->identity == identity && reviewed->fileChange &&
      ReadFileIdentity(path, error, boundaries(summary_)) == reviewed->identity &&
      ReadStorageFileChangeStamp(path, error) == reviewed->fileChange;
}
bool StorageDirectoryEvidence::Candidate(const AssetCandidate &asset, Checkpoint check, std::string &error) const {
  if (!CheckScopes(false, check, error)) return false;
  if (!Unchanged(asset.source, asset.identity, error)) { error = "Source changed since preflight"; return false; }
  if (asset.reuseDestination && (!asset.existingDestinationIdentity ||
      !Unchanged(asset.destination, *asset.existingDestinationIdentity, error))) {
    error = "Existing destination changed since preflight"; return false;
  }
  return true;
}
bool StorageDirectoryEvidence::CheckEntries(const std::vector<StorageFileChange> &owned, Checkpoint check,
    std::string &error, StorageDirectoryStamp &stamp) {
  if (!ReadStorageDirectoryStamp(summary_.directory, summary_.accessRoot, stamp, error)) return false;
  std::size_t expectedCount = directory_->Size(), actualCount = 0;
  for (const auto &change : owned) {
    const auto old = directory_->Find(change.path.filename(), error);
    if (!error.empty()) return false;
    if (!old && change.after) ++expectedCount;
    if (old && !change.after) --expectedCount;
  }
  const auto generation = directoryGeneration(summary_.directory, expectedCount);
  bool matched = false;
  if (generation_ && generation && *generation >= *generation_) {
    // A rename can account for one removal and one addition. Require exactly
    // the minimum number of mutations between these two verified snapshots.
    std::size_t added = 0, removed = 0;
    const auto compare = [&](const fs::path &path) {
      const auto original = directory_->Find(path.filename(), error);
      const auto identity = [&](const auto &changes) -> std::optional<FileIdentity> {
        const auto it = std::ranges::find_if(changes, [&](const auto &change) { return change.path == path; });
        if (it != changes.end()) return it->after;
        return original ? original->identity : std::nullopt;
      };
      const auto before = identity(verifiedChanges_), after = identity(owned);
      if (before != after) { added += after.has_value(); removed += before.has_value(); }
    };
    for (const auto &change : owned) compare(change.path);
    for (const auto &previous : verifiedChanges_)
      if (std::ranges::none_of(owned, [&](const auto &change) { return change.path == previous.path; })) compare(previous.path);
    if (!error.empty()) return false;
    matched = *generation - *generation_ == std::max(added, removed);
  }
  if (matched) {
    if (!active(check, error)) return false;
    StorageDirectoryStamp after;
    if (!ReadStorageDirectoryStamp(summary_.directory, summary_.accessRoot, after, error) || stamp != after ||
        directoryGeneration(summary_.directory, expectedCount) != generation) {
      error = "Directory changed during transaction"; return false;
    }
    if (metrics_) ++metrics_->generationChecks;
    generation_ = generation;
    verifiedChanges_ = owned;
    return true;
  }
  if (metrics_) ++metrics_->membershipEnumerations;
  std::error_code ec;
  fs::directory_iterator it(summary_.directory, ec), end;
  for (; !ec && it != end; it.increment(ec)) {
    if (!active(check, error)) return false;
    if (metrics_) ++metrics_->membershipEntries;
    const auto name = it->path().filename();
    const auto change = std::ranges::find_if(owned, [&](const auto &item) { return item.path.filename() == name; });
    const bool expected = change != owned.end() ? change->after.has_value() : directory_->Find(name, error).has_value();
    if (!expected || !error.empty()) { error = "Unexpected directory entry changed during transaction"; return false; }
    ++actualCount;
  }
  StorageDirectoryStamp after;
  if (ec || actualCount != expectedCount ||
      !ReadStorageDirectoryStamp(summary_.directory, summary_.accessRoot, after, error) || after != stamp) {
    error = "Directory membership changed during transaction"; return false;
  }
  generation_ = generation;
  verifiedChanges_ = owned;
  return true;
}
bool StorageDirectoryEvidence::BeforeCommit(const AssetCandidate &asset, const std::vector<StorageFileChange> &owned,
    Checkpoint check, std::string &error) {
  error.clear();
  if (asset.source.parent_path() != summary_.directory || !CheckScopes(true, check, error)) return false;
  const bool sourceChanged = std::ranges::any_of(owned, [&](const auto &change) { return change.path == asset.source; });
  if (!sourceChanged && !Unchanged(asset.source, asset.identity, error)) {
    error = "Source changed before commit"; return false;
  }
  if (asset.reuseDestination && (!asset.existingDestinationIdentity ||
      !Unchanged(asset.destination, *asset.existingDestinationIdentity, error))) {
    error = "Existing destination changed before commit"; return false;
  }
  return CheckChanges(owned, std::move(check), error);
}
bool StorageDirectoryEvidence::CheckChanges(const std::vector<StorageFileChange> &owned,
    Checkpoint check, std::string &error) {
  for (const auto &change : owned) {
    if (change.path.parent_path() != summary_.directory) { error = "Unexpected transaction path"; return false; }
    if (change.after) {
      if (ReadFileIdentity(change.path, error, boundaries(summary_)) != change.after) {
        error = "Transaction file identity changed"; return false;
      }
    } else {
      std::error_code ec; const auto status = fs::symlink_status(change.path, ec);
      if (fs::exists(status) || (ec && ec != std::errc::no_such_file_or_directory)) {
        error = "Foreign file appeared at transaction path"; return false;
      }
    }
  }
  StorageDirectoryStamp stamp;
  return CheckEntries(owned, check, error, stamp);
}
bool StorageDirectoryEvidence::Advance(const AssetCandidate &asset, const FileResult &result, Checkpoint check, std::string &error) {
  if (!BeforeCommit(asset, result.filesystemChanges, check, error)) return false;
  return ApplyChanges(result.filesystemChanges, error);
}
bool StorageDirectoryEvidence::AdvanceRecovery(const std::vector<StorageFileChange> &changes,
    Checkpoint check, std::string &error) {
  error.clear();
  if (!CheckScopes(true, check, error) || !CheckChanges(changes, check, error)) return false;
  return ApplyChanges(changes, error);
}
bool StorageDirectoryEvidence::ApplyChanges(const std::vector<StorageFileChange> &changes, std::string &error) {
  for (const auto &change : changes) {
    if (change.after) {
      std::error_code ec; const auto permissions = fs::status(change.path, ec).permissions();
      if (ec) { error = ec.message(); return false; }
      const auto stamp = ReadStorageFileChangeStamp(change.path, error);
      if (!stamp || !directory_->Set({.name = change.path.filename(), .kind = StorageEntryKind::Regular,
          .bytes = change.after->bytes, .permissions = permissions, .identity = change.after, .fileChange = stamp}, error)) return false;
    } else if (!directory_->Remove(change.path.filename(), error)) return false;
  }
  verifiedChanges_.clear();
  return ReadStorageDirectoryStamp(summary_.directory, summary_.accessRoot, summary_.stamp, error);
}
bool StorageDirectoryEvidence::Finish(Checkpoint check, std::string &error) {
  // Compute from the owned baseline, never adopt a fresh filesystem snapshot.
  summary_.fingerprint = directory_->Fingerprint(std::move(check), error);
  return !summary_.fingerprint.empty();
}
}
