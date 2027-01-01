#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace android_tree_access {

struct Candidate {
  std::string id;
  std::string uri;
  std::filesystem::path root;
  std::uint64_t generation;
};

struct ProfileUsers {
  std::filesystem::path profilesDirectory;
  std::string soundSetPath;
  std::string soundSetBookmark;
};

inline bool references(const Candidate &candidate, const std::string &path,
                       const std::string &bookmark) {
  if (bookmark == candidate.uri) return true;
  const auto tree = candidate.root.parent_path().generic_string() + "/";
  return path.starts_with(tree);
}

// Read all settings files, including inactive profiles. A partial inventory or
// unknown settings version must never authorize releasing a grant.
template <typename Load>
bool profilesAllowRelease(const Candidate &candidate, const ProfileUsers &users, Load load) {
  if (references(candidate, users.soundSetPath, users.soundSetBookmark)) return false;
  std::error_code error;
  const auto status = std::filesystem::symlink_status(users.profilesDirectory, error);
  if (error || !std::filesystem::is_directory(status)) return false;
  std::filesystem::directory_iterator it(users.profilesDirectory, error);
  bool checkedProfile = false;
  for (; !error && it != std::filesystem::directory_iterator{}; it.increment(error)) {
    const auto entry = it->symlink_status(error);
    if (error || std::filesystem::is_symlink(entry)) return false;
    if (!std::filesystem::is_directory(entry)) continue;
    const auto settingsPath = it->path() / "settings.json";
    const auto settingsStatus = std::filesystem::symlink_status(settingsPath, error);
    if (error || !std::filesystem::is_regular_file(settingsStatus)) return false;
    const auto settings = load(settingsPath);
    if (!settings || references(candidate, settings->skinSelectSoundSetPath,
                                 settings->skinSelectSoundSetBookmark))
      return false;
    checkedProfile = true;
  }
  return !error && checkedProfile;
}

// Readers keep a shared URI through the final JNI call. A retirement is
// admitted only after the database delete commits. A newer explicit pick
// revives the original root and invalidates older cleanup requests.
class Registry {
  struct Entry {
    std::filesystem::path root;
    std::shared_ptr<const std::string> uri;
    std::uint64_t pending = 0;
  };
  std::mutex mutex_;
  std::unordered_map<std::string, Entry> entries_;
  std::unordered_set<std::string> removed_;
  std::uint64_t nextGeneration_ = 1;
  std::atomic_size_t pending_ = 0;

public:
  std::filesystem::path remember(const std::string &id, const std::string &uri,
                                 const std::filesystem::path &root, bool picked = false) {
    std::lock_guard lock(mutex_);
    if (picked) removed_.erase(id);
    if (removed_.contains(id)) return {};
    auto &entry = entries_[id];
    if (!entry.uri) {
      entry.root = root;
      entry.uri = std::make_shared<const std::string>(uri);
    }
    if (*entry.uri != uri) return {};
    if (picked && entry.pending != 0) {
      entry.pending = 0;
      --pending_;
    }
    return entry.root;
  }

  std::shared_ptr<const std::string> acquire(const std::string &id) {
    std::lock_guard lock(mutex_);
    const auto it = entries_.find(id);
    return it == entries_.end() ? nullptr : it->second.uri;
  }

  void retire(const std::string &id, const std::string &uri) {
    std::lock_guard lock(mutex_);
    auto it = entries_.find(id);
    if (it == entries_.end() || *it->second.uri != uri) return;
    if (!it->second.pending) ++pending_;
    it->second.pending = nextGeneration_++;
  }

  bool pending() const { return pending_.load() != 0; }

  std::vector<Candidate> candidates() {
    std::lock_guard lock(mutex_);
    std::vector<Candidate> result;
    for (const auto &[id, entry] : entries_) {
      if (entry.pending && entry.uri.use_count() == 1)
        result.push_back({id, *entry.uri, entry.root, entry.pending});
    }
    return result;
  }

  template <typename Release>
  bool release(const Candidate &candidate, Release unusedAndReleased) {
    std::lock_guard lock(mutex_);
    auto it = entries_.find(candidate.id);
    if (it == entries_.end() || !it->second.pending ||
        it->second.pending != candidate.generation || it->second.uri.use_count() != 1 ||
        *it->second.uri != candidate.uri)
      return false;
    for (const auto &[id, entry] : entries_) {
      if (id != candidate.id && *entry.uri == candidate.uri && !entry.pending) return false;
    }
    if (!unusedAndReleased()) return false;
    // A late scan with a stale entry may not republish a removed tree.
    removed_.insert(candidate.id);
    entries_.erase(it);
    --pending_;
    return true;
  }
};

} // namespace android_tree_access
