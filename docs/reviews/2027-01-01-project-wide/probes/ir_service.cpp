// Existing fixture supplies temporary databases and a local, non-networking driver.
#define main ir_original_service_test_main
#include "tests/ir_submission_service_tests.cpp"
#undef main

static std::string uuidFor(int i) {
  char id[40]{};
  std::snprintf(id, sizeof(id), "00000000-0000-4000-8000-%012x", unsigned(i));
  return id;
}

int main() {
  constexpr auto origin = "https://example.invalid";
  for (const int localCount : {50000, 50001}) {
    int pages = 0;
    Harness h({.readOnly=false, .scoreSubmission=true,
               .deferredSubmission=true, .scoreReconciliation=true});
    h.setCredential("offline");
    h.reconciliationCandidateLoader = [&](auto, auto, std::optional<int> cursor,
                                           std::size_t limit, auto) {
      ++pages;
      ir::IrReconciliationReadOutcome page{
          .status=ir::IrReconciliationReadOutcome::Status::Loaded,
          .diagnostic="1 modern IR row was omitted."};
      int n = cursor.value_or(localCount + 1) - 1;
      while (n > 0 && page.candidates.size() < limit) {
        page.candidates.push_back({.modernChartResultId=n, .attemptId=uuidFor(n),
            .keyMode=7, .chartSha256=std::string(64, 'c'),
            .score=150, .lampRank=300, .eligible=false});
        --n;
      }
      if (n) page.nextBeforeModernChartResultId = n + 1;
      return page;
    };
    h.driver->pushReconciliation({.status=ir::IrUserScoreSnapshotStatus::Succeeded,
                                  .snapshot=ir::IrUserScoreSnapshot{.scores={remoteScore()}}});
    h.driver->releaseReconciliationStage(2);
    h.service->start(profile(true, true, origin));
    expect(h.service->requestUserScoreReconciliation("fake") ==
        ir::IrReconciliationRequestStatus::Accepted, "reconciliation accepted");
    expect(waitForReconciliationPhase(h, localCount == 50000
        ? ir::IrReconciliationPhase::Succeeded : ir::IrReconciliationPhase::Failed),
        "terminal phase");
    const auto done = h.service->reconciliationStatus("fake");
    h.service->stop();
    const auto mirror = h.repository.ListIrRemoteScores("fake", origin);
    std::cout << "local=" << localCount << " pages=" << pages
              << " mirror=" << mirror.scores.size()
              << " warning/error=[" << done.diagnostic << "]\n";
  }
  {
    Harness h;
    h.service->setApplicationActive(false);
    h.service->start(profile(true, true, origin));
    std::vector<ir::IrOutboxDraft> batch;
    for (int i = 2; i <= 1025; ++i) {
      auto item = draft(1, h.now.load());
      item.attemptId = uuidFor(i);
      batch.push_back(item);
    }
    expect(h.service->enqueueManualBatch(batch).storageAvailable, "initial batch");
    for (int i : {1, 1026}) {
      auto item = draft(1, h.now.load() + i);
      item.attemptId = uuidFor(i);
      expect(h.service->enqueueManual(item).entry.has_value(), "individual queue");
    }
    std::cout << "snapshots=" << h.service->statuses("fake").size()
              << " oldest-present=" << h.service->status("fake", uuidFor(3)).found
              << " penultimate-present=" << h.service->status("fake", uuidFor(1)).found
              << " durable=" << h.repository.LoadIrOutbox("fake", uuidFor(1)).entry.has_value() << "\n";
  }
  {
    Harness h;
    h.setCredential("offline");
    const auto path = h.temp.path() / "replays.db";
    h.enqueueReady(draft(1, h.now.load()), false);
    h.enqueueReady(draft(2, h.now.load()), false);
    expect(executeSql(path, "UPDATE ir_outbox SET payload_json='{' WHERE id=1"), "fixture");
    const auto due = h.repository.ListDueIrOutbox("fake", h.now.load(), 64);
    const auto list = h.repository.ListIrOutbox(1024);
    h.service->start(profile(true, true, origin));
    expect(h.waiter.waitForEntries(2), "worker retried");
    std::cout << "due=" << due.entries.size() << " statuses=" << list.entries.size()
              << " mock-deliveries=" << h.driver->calls().size()
              << " healthy-pending=" << (load(h, 2).state == ir::IrOutboxState::Pending) << "\n";
  }
  return failures ? 1 : 0;
}
