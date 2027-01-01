#include "MusicSelectFolderStatusLoader.h"

#include <algorithm>
#include <exception>
#include <string_view>
#include <utility>

MusicSelectFolderStatusLoader::~MusicSelectFolderStatusLoader() {
  cancel();
  worker_.request_stop();
  condition_.notify_all();
}

bool MusicSelectFolderStatusLoader::request(std::vector<MusicSelectBar> bars,
                                           std::string modeFilter,
                                           int longNoteMode, Processor process,
                                           MusicSelectBarId priority) {
  std::vector<MusicSelectBarId> rows;
  rows.reserve(bars.size());
  // These views reference rows, whose storage stays fixed until the request
  // is committed. A parent can also appear among the visible folder rows.
  std::unordered_set<std::string_view> included;
  included.reserve(bars.size());
  std::erase_if(bars, [&](const auto &bar) {
    if (included.contains(bar.id.value)) return true;
    rows.push_back(bar.id);
    included.insert(rows.back().value);
    return false;
  });
  std::unique_lock lock(mutex_);
  const bool sameConfiguration = modeFilter == modeFilter_ &&
                                 longNoteMode == longNoteMode_;
  const bool sameRequest = rows == rows_ && sameConfiguration;
  if (sameRequest &&
      (!retryAt_ || std::chrono::steady_clock::now() < *retryAt_)) {
    auto priorityStop = prioritizeLocked(priority);
    lock.unlock();
    if (priorityStop) priorityStop->request_stop();
    condition_.notify_all();
    return false;
  }
  const bool preserveActive = sameConfiguration && activeId_ &&
      activeGeneration_ == generation_ && included.contains(activeId_->value) &&
      !activeStop_.stop_requested();
  // Prepare all allocations before committing deduplication or retry state.
  // On retry, completed_ already excludes every row that needs another try.
  auto next = std::make_unique<Request>();
  next->process = std::make_shared<Processor>(std::move(process));
  bool preemptActive = false;
  for (auto &bar : bars) {
    if ((sameConfiguration && completed_.contains(bar.id.value)) ||
        (preserveActive && bar.id == *activeId_)) continue;
    if (bar.id == priority) {
      next->bars.push_front(std::move(bar));
      preemptActive = preserveActive;
    } else {
      next->bars.push_back(std::move(bar));
    }
  }
  if (!worker_.joinable()) {
    worker_ = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  std::erase_if(completed_, [&](const auto &id) {
    return !sameConfiguration || !included.contains(id);
  });
  std::erase_if(results_, [&](const auto &result) {
    return !sameConfiguration || !included.contains(result.id.value);
  });
  priority_ = std::move(priority);
  retryAt_.reset();
  retryNeeded_ = false;
  auto previousStop = activeStop_;
  if (!preserveActive) ++generation_;
  rows_ = std::move(rows);
  modeFilter_ = std::move(modeFilter);
  longNoteMode_ = longNoteMode;
  next->generation = generation_;
  pending_.swap(next);
  lock.unlock();
  if (!preserveActive || preemptActive) previousStop.request_stop();
  condition_.notify_all();
  return true;
}

void MusicSelectFolderStatusLoader::prioritize(const MusicSelectBarId &id) {
  std::unique_lock lock(mutex_);
  auto previousStop = prioritizeLocked(id);
  lock.unlock();
  if (previousStop) previousStop->request_stop();
  condition_.notify_all();
}

std::optional<std::stop_source> MusicSelectFolderStatusLoader::prioritizeLocked(
    const MusicSelectBarId &id) {
  priority_ = id;
  if (!pending_) return std::nullopt;
  const auto found = std::ranges::find(pending_->bars, id, &MusicSelectBar::id);
  if (found == pending_->bars.end()) return std::nullopt;
  std::rotate(pending_->bars.begin(), found, std::next(found));
  if (activeId_ && *activeId_ != id) return activeStop_;
  return std::nullopt;
}

void MusicSelectFolderStatusLoader::cancel() {
  std::unique_ptr<Request> discarded;
  std::unique_lock lock(mutex_);
  auto previousStop = activeStop_;
  ++generation_;
  pending_.swap(discarded);
  results_.clear();
  rows_.clear();
  completed_.clear();
  priority_ = {};
  modeFilter_.clear();
  longNoteMode_ = -1;
  retryNeeded_ = false;
  retryAt_.reset();
  lock.unlock();
  previousStop.request_stop();
  condition_.notify_all();
}

std::vector<MusicSelectFolderStatusLoader::Result>
MusicSelectFolderStatusLoader::takeResults() {
  std::lock_guard lock(mutex_);
  return std::exchange(results_, {});
}

bool MusicSelectFolderStatusLoader::retryReady() {
  std::lock_guard lock(mutex_);
  return retryAt_ && std::chrono::steady_clock::now() >= *retryAt_;
}

void MusicSelectFolderStatusLoader::run(std::stop_token stop) {
  while (!stop.stop_requested()) {
    MusicSelectBar bar;
    std::shared_ptr<Processor> process;
    std::uint64_t generation;
    std::stop_token operationStop;
    {
      std::unique_lock lock(mutex_);
      if (!condition_.wait(lock, stop, [this] {
            return pending_ && !pending_->bars.empty();
          })) {
        return;
      }
      bar = std::move(pending_->bars.front());
      pending_->bars.pop_front();
      process = pending_->process;
      generation = pending_->generation;
      activeId_ = bar.id;
      activeGeneration_ = generation;
      activeStop_ = std::stop_source{};
      operationStop = activeStop_.get_token();
    }
    Result result{.id = bar.id};
    for (int attempt = 0; attempt < 2; ++attempt) {
      if (operationStop.stop_requested()) break;
      try {
        result.frame = (*process)(bar, operationStop);
        result.error.clear();
        break;
      } catch (const std::exception &error) {
        result.error = error.what();
        if (result.error.empty()) result.error = "Folder statistics failed";
      } catch (...) {
        result.error = "Unknown folder statistics failure";
      }
      if (attempt == 0) {
        std::unique_lock lock(mutex_);
        condition_.wait_for(lock, operationStop, std::chrono::milliseconds(100),
                            [&] { return generation != generation_; });
      }
    }
    std::lock_guard lock(mutex_);
    activeId_.reset();
    if (stop.stop_requested() || generation != generation_) continue;
    if (operationStop.stop_requested()) {
      if (bar.id == priority_) pending_->bars.push_front(std::move(bar));
      else pending_->bars.push_back(std::move(bar));
      continue;
    }
    if (!result.error.empty()) retryNeeded_ = true;
    else completed_.insert(bar.id.value);
    results_.push_back(std::move(result));
    if (pending_->bars.empty() && retryNeeded_) {
      retryAt_ = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    }
  }
}
