// Existing test driver never opens a network connection.
#define main ir_original_service_test_main
#include "tests/ir_submission_service_tests.cpp"
#undef main

int main() {
  constexpr auto origin = "https://example.invalid";
  {
    Harness h;
    h.setCredential("offline");
    const auto path = h.temp.path() / "replays.db";
    h.enqueueReady(draft(1, h.now.load()), false);
    h.driver->pushSubmit({.status=ir::DeliveryStatus::Succeeded, .remoteUserId=42});
    expect(executeSql(path, "CREATE TRIGGER fail_claim BEFORE UPDATE OF state ON ir_outbox "
        "WHEN NEW.state=1 BEGIN SELECT RAISE(ABORT,'fixture'); END"), "claim trigger");
    h.service->start(profile(true, true, origin));
    expect(h.waiter.waitForEntries(2), "worker went idle");
    std::cout << "claim: scheduled=" << h.waiter.deadline().has_value()
              << " pending=" << (load(h,1).state == ir::IrOutboxState::Pending)
              << " delivered=" << h.driver->calls().size();
    expect(executeSql(path, "DROP TRIGGER fail_claim"), "allow claims");
    h.service->notifyOutboxChanged();
    expect(h.waitForState(attemptId(1), ir::IrOutboxState::Succeeded), "resumed");
    std::cout << " delivered-after-signal=" << h.driver->calls().size() << "\n";
  }
  {
    Harness h;
    const auto path = h.temp.path() / "replays.db";
    h.enqueueReady(draft(1, h.now.load()), false);
    expect(executeSql(path, "CREATE TRIGGER fail_block BEFORE UPDATE OF state ON ir_outbox "
        "WHEN NEW.state=3 BEGIN SELECT RAISE(ABORT,'fixture'); END"), "block trigger");
    h.blockNextCredentialLookup(25);
    h.service->start(profile(true, true, origin));
    const auto reached = h.waitForCredentialLookup();
    std::cout << "missing-key: lookup-26-reached=" << reached
              << " wait-entries=" << h.waiter.entryCount()
              << " pending=" << (load(h,1).state == ir::IrOutboxState::Pending) << "\n";
    expect(executeSql(path, "DROP TRIGGER fail_block"), "allow blocking");
    h.releaseCredentialLookup();
    expect(h.waitForState(attemptId(1), ir::IrOutboxState::BlockedConfiguration), "blocked");
  }
  return failures ? 1 : 0;
}
