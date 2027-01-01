// Reuse only the synthetic fixture and in-memory driver. No HTTP.
#define main ir_original_service_test_main
#include "tests/ir_submission_service_tests.cpp"
#undef main

int main() {
  using State = ir::IrOutboxState;
  constexpr auto origin = "https://example.invalid";
  {
    Harness h;
    h.setCredential("offline");
    makeFailed(h, 1);
    const auto a = load(h, 1).id;
    expect(h.repository.RetryIrOutbox(a, h.now.load()).affectedRows == 1, "retry");
    const auto b = h.enqueueReady(draft(2, h.now.load()), false).entry.value().id;
    h.driver->pushSubmit({.status = ir::DeliveryStatus::Deferred,
                          .remoteJobId = "mock-job", .remoteOrigin = origin});
    h.driver->pushPoll({.status = ir::DeliveryStatus::Succeeded, .remoteUserId = 42,
                        .remoteScoreIds = {"first-in-post", "second-in-post"}});
    h.service->start(profile(true, true, origin));
    expect(h.waitForState(attemptId(1), State::AwaitingRemoteResult) &&
           h.waitForState(attemptId(2), State::AwaitingRemoteResult), "both deferred");
    h.now += 200;
    h.service->notifyOutboxChanged();
    expect(h.waitForState(attemptId(1), State::Succeeded) &&
           h.waitForState(attemptId(2), State::Succeeded), "both succeeded");
    const auto calls = h.driver->calls();
    expect(calls.size() == 2, "POST then poll");
    for (const auto &call : calls) {
      std::cout << (call.poll ? "poll" : "post");
      for (auto id : call.rowIds) std::cout << " " << id;
      std::cout << "\n";
    }
    for (int i : {1, 2}) {
      const auto r = h.repository.LoadIrSubmissionReceipt("fake", origin, attemptId(i));
      std::cout << "row=" << (i == 1 ? a : b)
                << " receipt=" << r.receipt.value().remoteScoreId << "\n";
    }
  }
  {
    Harness h;
    h.setCredential("offline");
    const auto a = h.enqueueReady(draft(1, h.now.load()), false).entry.value().id;
    h.enqueueReady(draft(2, h.now.load()), false);
    h.driver->blockRequestsUntilReleased();
    h.service->start(profile(true, true, origin));
    expect(h.driver->waitForCalls(1), "worker claimed both");
    const auto before = h.waiter.entryCount();
    auto result = h.service->discard(a);
    h.driver->releaseBlockedRequests();
    expect(h.waiter.waitForEntries(before + 1), "worker idle");
    std::cout << "discarded=" << result.affectedRows
              << " sibling-uploading=" << (load(h, 2).state == State::Uploading)
              << " sibling-receipt=" << h.repository.LoadIrSubmissionReceipt(
                   "fake", origin, attemptId(2)).receipt.has_value() << "\n";
  }
  {
    Harness h;
    h.setCredential("offline");
    const auto a = h.enqueueReady(draft(1, h.now.load()), false).entry.value().id;
    h.enqueueReady(draft(2, h.now.load()), false);
    h.driver->pushSubmit({.status = ir::DeliveryStatus::Deferred,
                          .remoteJobId = "mock-job", .remoteOrigin = origin});
    h.driver->pushPoll({.status = ir::DeliveryStatus::Succeeded, .remoteUserId = 42,
                        .remoteScoreIds = {"first-in-post", "second-in-post"}});
    h.service->start(profile(true, true, origin));
    expect(h.waitForState(attemptId(1), State::AwaitingRemoteResult) &&
           h.waitForState(attemptId(2), State::AwaitingRemoteResult), "both deferred");
    expect(h.service->discard(a).affectedRows == 1, "one removed during wait");
    h.now += 200;
    h.service->notifyOutboxChanged();
    expect(h.waitForState(attemptId(2), State::FailedPermanent), "partial job failed");
    const auto other = load(h, 2);
    std::cout << "partial job error=" << other.lastErrorCode << " remote-id="
              << other.remoteJobId << "\n";
  }
  return failures ? 1 : 0;
}
