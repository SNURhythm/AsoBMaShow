// Exercise the scene's publication and control state with no account, database or transport.
#include "scene/IrCandidateLoadTask.h"
#include "scene/IrUploadsController.h"
#include "view/AppTheme.h"
#include "view/IrUploadCandidateListView.h"

#include <chrono>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <thread>

struct Screen {
  ir_uploads::Controller controller;
  ir_uploads::CandidateLoadTask candidateLoadTask;
  i18n::Text loadError, loadDiagnostic;
  bool providerCanSubmit = true, presentationActive = true;
  bool reloadRequested = false, candidatesLoaded = false;
  View *rootLayout = nullptr;
  TextView *candidateCountText = nullptr, *selectionCountText = nullptr;
  TextView *uploadButtonText = nullptr, *stateText = nullptr;
  struct Label {
    i18n::Text value;
    void setLocalizedText(const i18n::Text &text) { value = text; }
  } progress, *progressText = &progress;
  Button select, upload;
  Button *refreshButton = nullptr, *clearButton = nullptr;
  Button *selectAllButton = &select, *uploadButton = &upload;
  IrUploadCandidateListView list;
  IrUploadCandidateListView *candidateList = &list;
  Screen() {
    // Only list visibility is under test. Avoid constructing font-backed rows.
    list.onCreateView = [](const auto &) { return new View(); };
    list.onBind = [](View *, const auto &, int, bool) {};
  }
  void refreshUi();
  void applyCandidateLoad();
};

#include "ir_screen.inc"

static ir::IrUploadCandidateSummary row(int n) {
  char id[40]{};
  std::snprintf(id, sizeof(id), "123e4567-e89b-42d3-a456-42661417%04x", unsigned(n));
  ir::IrUploadCandidateSummary result;
  result.modernChartResultId = result.result.resultId = n;
  result.result.attemptId = id;
  return result;
}

static std::string diagnostic(int count) {
  return std::to_string(count) + " modern IR rows were omitted because durable facts disagreed.";
}

static void load(Screen &screen, bool success, int count, int omitted = 0) {
  screen.candidatesLoaded = false;
  screen.loadError = {};
  if (!screen.candidateLoadTask.start([=](std::optional<int>, std::size_t) {
        ir::IrUploadCandidateSummaryReadOutcome result;
        if (success) result.status = ir::IrUploadCandidateReadStatus::Loaded;
        result.omittedRows = omitted;
        if (omitted) result.diagnostic = diagnostic(omitted);
        for (int i = count; i > 0; --i) result.candidates.push_back(row(i));
        return result;
      })) throw std::runtime_error("candidate reader busy");
  screen.refreshUi();
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (screen.candidateLoadTask.hasWorker()) {
    if (std::chrono::steady_clock::now() >= until) throw std::runtime_error("reader timeout");
    screen.applyCandidateLoad();
    std::this_thread::yield();
  }
}

static void pages(int count, bool omissions) {
  ir_uploads::CandidateLoadTask task;
  int skipped = 0;
  if (!task.start([&](std::optional<int> before, std::size_t limit) {
        ir::IrUploadCandidateSummaryReadOutcome result;
        result.status = ir::IrUploadCandidateReadStatus::Loaded;
        int n = before.value_or(count + 1) - 1;
        const int missing = !omissions ? 0 : n == count ? 1 : n == count - 32 ? 2 : 0;
        skipped += missing;
        result.omittedRows = missing;
        if (missing) result.diagnostic = diagnostic(missing);
        for (int i = 0; i < int(limit) && n > 0; ++i, --n)
          if (i >= missing) result.candidates.push_back(row(n));
        if (n > 0) result.nextBeforeModernChartResultId = n + 1;
        return result;
      })) throw std::runtime_error("could not start page reader");
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (std::chrono::steady_clock::now() < until) {
    if (const auto result = task.takeResult()) {
      std::cout << "rows=" << count << " omitted=" << skipped << " shown=" << result->candidates.size()
                << " message=[" << result->diagnostic.resolve() << "]\n";
      return;
    }
    std::this_thread::yield();
  }
  throw std::runtime_error("page timeout");
}

static void show(Screen &screen, const char *stage) {
  std::cout << stage << " error=" << !screen.loadError.empty()
            << " rows=" << screen.controller.candidates().size()
            << " visible=" << screen.list.getVisible()
            << " select-all=" << screen.select.isEnabled()
            << " selected=" << screen.controller.selectedCount()
            << " upload=" << screen.upload.isEnabled() << '\n';
}

int main() {
  for (bool success : {false, true}) {
    Screen screen;
    load(screen, true, 2);
    screen.controller.toggle(row(1).result.attemptId);
    screen.refreshUi();
    show(screen, "initial");
    load(screen, success, 0);
    show(screen, success ? "empty" : "failed");
    if (screen.select.isEnabled()) screen.controller.selectAll();
    screen.refreshUi();
    show(screen, "after-select");
    if (screen.upload.isEnabled())
      std::cout << "preparation=" << screen.controller.beginPreparation().size() << '\n';
  }
  for (bool completed : {false, true}) {
    Screen screen;
    load(screen, true, 2);
    if (completed) {
      screen.controller.toggle(row(2).result.attemptId);
      const auto chosen = screen.controller.beginPreparation();
      screen.controller.completePreparation({.queuedAttemptIds = {chosen.at(0).result.attemptId}});
    }
    load(screen, true, 1, 1);
    std::cout << "completed=" << completed << " fetched=[" << screen.loadDiagnostic.resolve()
              << "] displayed=[" << screen.progress.value.resolve() << "]\n";
  }
  pages(64, true);
  pages(16416, false);
  pages(16416, true);
  for (int count : {32, 1024, 4096, int(ir::kMaximumIrUploadCandidateRows)}) {
    ir_uploads::Controller controller;
    std::vector<ir::IrUploadCandidateSummary> rows;
    for (int i = 0; i < count; ++i) rows.push_back(row(i));
    controller.replaceCandidates(std::move(rows));
    controller.selectAll();
    IrUploadCandidateListView list;
    list.setSelectedAttemptIds(controller.selectedAttemptIds());
    const auto start = std::chrono::steady_clock::now();
    for (int n = 0; n < 128; ++n) list.setSelectedAttemptIds(controller.selectedAttemptIds());
    std::cout << "unchanged=" << count << " repeats=128 elapsed_us="
              << std::chrono::duration_cast<std::chrono::microseconds>(
                     std::chrono::steady_clock::now() - start).count() << '\n';
  }
}
