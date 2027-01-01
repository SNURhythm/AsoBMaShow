#pragma once

#include "MusicSelectTypes.h"

#include <condition_variable>
#include <chrono>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>
#include <unordered_set>

class MusicSelectFolderStatusLoader final {
public:
  using Processor = std::function<skin::MusicSelectBarFrame(
      const MusicSelectBar &, std::stop_token)>;
  using LegacyProcessor =
      std::function<skin::MusicSelectBarFrame(const MusicSelectBar &)>;
  struct Result {
    MusicSelectBarId id;
    skin::MusicSelectBarFrame frame;
    std::string error;
  };

  ~MusicSelectFolderStatusLoader();
  bool request(std::vector<MusicSelectBar>, std::string modeFilter,
               int longNoteMode, Processor, MusicSelectBarId priority = {});
  template <typename Process>
    requires std::is_invocable_r_v<skin::MusicSelectBarFrame, Process &,
                                    const MusicSelectBar &>
  bool request(std::vector<MusicSelectBar> bars, std::string modeFilter,
               int longNoteMode, Process process, MusicSelectBarId priority = {}) {
    return request(std::move(bars), std::move(modeFilter), longNoteMode,
        [process = std::move(process)](const MusicSelectBar &bar,
                                       std::stop_token) mutable {
          return process(bar);
        }, std::move(priority));
  }
  void prioritize(const MusicSelectBarId &);
  void cancel();
  [[nodiscard]] bool retryReady();
  [[nodiscard]] std::vector<Result> takeResults();

private:
  struct Request {
    std::deque<MusicSelectBar> bars;
    std::shared_ptr<Processor> process;
    std::uint64_t generation = 0;
  };

  void run(std::stop_token);
  std::optional<std::stop_source> prioritizeLocked(const MusicSelectBarId &);
  std::mutex mutex_;
  std::condition_variable_any condition_;
  std::unique_ptr<Request> pending_;
  std::vector<Result> results_;
  std::uint64_t generation_ = 0;
  std::vector<MusicSelectBarId> rows_;
  std::string modeFilter_;
  int longNoteMode_ = -1;
  std::stop_source activeStop_;
  std::optional<MusicSelectBarId> activeId_;
  std::uint64_t activeGeneration_ = 0;
  MusicSelectBarId priority_;
  std::unordered_set<std::string> completed_;
  bool retryNeeded_ = false;
  std::optional<std::chrono::steady_clock::time_point> retryAt_;
  std::jthread worker_;
};
