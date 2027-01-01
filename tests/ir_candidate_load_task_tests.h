namespace {
void finishCandidateLoad(IrUploadsScene &scene) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (scene.candidateLoadTask.hasWorker() && std::chrono::steady_clock::now() < deadline) {
    scene.applyCandidateLoad();
    std::this_thread::yield();
  }
  assert(!scene.candidateLoadTask.hasWorker());
}

void testBackgroundCandidatesAndStaleScope() {
  PreparationContext application;
  IrUploadsScene scene(application);
  PreparationCandidateList list;
  scene.candidateList = &list;
  PreparationGate gate;
  const auto uiThread = std::this_thread::get_id();
  application.replayRepository.reader = [&](auto, std::size_t limit) {
    assert(std::this_thread::get_id() != uiThread && limit <= 64);
    gate.block();
    return ir::IrUploadCandidateSummaryReadOutcome{.status = ir::IrUploadCandidateReadStatus::Loaded,
        .candidates = {candidate(7)}};
  };
  scene.reloadCandidates();
  gate.wait(); // The application thread is free while the database is blocked.
  assert(scene.profileSwitchBlocker() && !scene.candidatesLoaded);
  scene.reloadRequested = true;
  gate.release.set_value();
  finishCandidateLoad(scene);
  assert(scene.controller.candidates().empty());
  application.replayRepository.reader = [](auto before, auto) {
    return ir::IrUploadCandidateSummaryReadOutcome{.status = ir::IrUploadCandidateReadStatus::Loaded,
        .candidates = {candidate(before ? 6 : 8)},
        .nextBeforeModernChartResultId = before ? std::nullopt : std::optional(8)};
  };
  scene.reloadCandidates();
  finishCandidateLoad(scene);
  assert(scene.candidatesLoaded && list.candidates.size() == 2 && list.scrollOffset == 25);
  assert(list.candidates.front().attemptId() == attemptId(8));
  assert(!scene.profileSwitchBlocker());
  scene.controller.toggle(attemptId(8));
  // A failing refresh keeps the published controller state intact.
  application.replayRepository.reader = [](auto, auto) -> ir::IrUploadCandidateSummaryReadOutcome {
    throw std::runtime_error("read failed");
  };
  scene.reloadCandidates();
  finishCandidateLoad(scene);
  assert(!scene.loadError.empty() && scene.controller.candidates().size() == 2);
  scene.controller.selectAll();
  scene.startUpload();
  expect(scene.controller.selectedCount() == 1 &&
             !scene.preparationTask.hasWorker(),
         "invisible rows cannot be selected or uploaded after a failed refresh");
  if (scene.preparationTask.hasWorker()) {
    scene.onProfileWillChange();
    return;
  }
  application.replayRepository.reader = [](auto, auto) {
    return ir::IrUploadCandidateSummaryReadOutcome{
        .status = ir::IrUploadCandidateReadStatus::Loaded,
        .candidates = {candidate(8), candidate(9)}};
  };
  scene.reloadCandidates();
  finishCandidateLoad(scene);
  expect(scene.controller.selectedCount() == 1 &&
             scene.controller.isSelected(attemptId(8)) &&
             !scene.controller.isSelected(attemptId(9)),
         "only selected rows still present after recovery are restored");
  scene.onProfileWillChange();
  assert(scene.controller.candidates().empty() && !scene.candidatesLoaded);
}

void testMultipleOmissionPagesAndTruncation() {
  PreparationContext application;
  IrUploadsScene scene(application);
  for (const int count : {64, 16416}) {
    application.replayRepository.reader = [=](std::optional<int> before, std::size_t limit) {
      ir::IrUploadCandidateSummaryReadOutcome page{
          .status = ir::IrUploadCandidateReadStatus::Loaded};
      const int first = before.value_or(count + 1) - 1;
      page.omittedRows = first == count ? 1 : first == count - 32 ? 2 : 0;
      if (page.omittedRows) page.diagnostic = "first page only";
      int id = first;
      for (std::size_t i = 0; i < limit && id > 0; ++i, --id) {
        if (i < page.omittedRows) continue;
        auto item = candidate(1);
        item.result.attemptId = "attempt-" + std::to_string(id);
        page.candidates.push_back(std::move(item));
      }
      if (id > 0) page.nextBeforeModernChartResultId = id + 1;
      return page;
    };
    scene.reloadCandidates();
    finishCandidateLoad(scene);
    const auto message = scene.loadDiagnostic.resolve();
    expect(message.find("3") != std::string::npos &&
               (message.find("newest") != std::string::npos) == (count > 64),
           "omission totals and list truncation are displayed together");
    expect(scene.controller.candidates().size() == (count == 64 ? 61 : 16384),
           "the page limit counts candidates independently of skipped rows");
  }
}

void testCandidateCancellationAndPagination() {
  PreparationContext application;
  IrUploadsScene scene(application);
  PreparationGate gate;
  int reads = 0;
  application.replayRepository.reader = [&](auto, auto) {
    ++reads;
    gate.block();
    return ir::IrUploadCandidateSummaryReadOutcome{.status = ir::IrUploadCandidateReadStatus::Loaded,
        .nextBeforeModernChartResultId = 9};
  };
  scene.reloadCandidates();
  gate.wait();
  scene.candidateLoadTask.requestStop();
  gate.release.set_value();
  scene.onProfileWillChange();
  assert(reads == 1 && !scene.candidateLoadTask.hasWorker() && !scene.candidateLoadTask.takeResult());
  application.replayRepository.reader = [](auto, auto) {
    return ir::IrUploadCandidateSummaryReadOutcome{.status = ir::IrUploadCandidateReadStatus::Loaded,
        .nextBeforeModernChartResultId = 9};
  };
  scene.reloadCandidates();
  finishCandidateLoad(scene);
  assert(!scene.loadError.empty() && !scene.candidatesLoaded);
}
} // namespace
