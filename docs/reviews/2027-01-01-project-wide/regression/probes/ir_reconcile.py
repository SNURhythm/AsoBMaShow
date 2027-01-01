"""Use the fake driver, fake HTTP client, replay DB and service with a controlled clock."""
from review_probe import ROOT, run_probe


target = "ir_submission_service_tests"
unit = f"tests/{target}.cpp"
fixture = (ROOT / unit).read_text().split("int main() {")[0]
test = fixture.split("void testProjectionFailureKeepsReceiptsAndOutboxRetryable() {")[1]
setup = test[:test.index("  harness.projectionShouldSucceed")]
snapshot = test[test.index("  harness.driver->pushReconciliation("):test.index("  expect(harness.service->request")]
driver = fixture + """
void exercise(bool projected) {
""" + setup + r"""
  harness.projectionShouldSucceed = projected;
  harness.driver->pushSubmit({.status = ir::DeliveryStatus::Succeeded});
""" + snapshot + r"""
  expect(harness.service->requestUserScoreReconciliation("fake") ==
             ir::IrReconciliationRequestStatus::Accepted, "accept request");
  expect(waitForReconciliationPhase(harness, projected ? ir::IrReconciliationPhase::Succeeded
                                                       : ir::IrReconciliationPhase::Failed),
         "expected sync state");
  auto mirror = harness.repository.ListIrRemoteScores("fake", "https://boku.tachi.ac");
  auto receipt = harness.repository.LoadIrSubmissionReceipt(
      "fake", "https://boku.tachi.ac", attemptId(38));
  expect(harness.driver->calls().empty(), "no early delivery");
  harness.now.fetch_add(61'000);
  harness.service->notifyOutboxChanged();
  const bool delivery = harness.driver->waitForCalls(1);
  std::cout << "projected=" << projected << " remote=" << mirror.scores.size()
            << " receipt=" << bool(receipt.receipt) << " sentWhenDue=" << delivery << std::endl;
}

void conflict() {
""" + fixture.split("void testReconciliationLoadsPlansAndAppliesOneCompleteSnapshot() {")[1].split(
    "  const auto mirror = harness.repository.ListIrRemoteScores(")[0] + r"""
  expect(receipt.receipt && receipt.receipt->observedInSnapshot, "first receipt confirmed");
  auto changed = remoteScore();
  changed.score -= 1;
  harness.driver->pushReconciliation({
      .status = ir::IrUserScoreSnapshotStatus::Succeeded,
      .snapshot = ir::IrUserScoreSnapshot{.scores = {changed}},
  });
  harness.steadyNow += 61'000;
  harness.now += 61'000;
  harness.driver->releaseReconciliationStage(2);
  expect(harness.service->requestUserScoreReconciliation("fake") ==
             ir::IrReconciliationRequestStatus::Accepted &&
             waitForReconciliationPhase(harness, ir::IrReconciliationPhase::Succeeded),
         "repeat sync using the original ID with conflicting score");
  const auto reported = harness.service->reconciliationStatus("fake");
  auto kept = harness.repository.LoadIrSubmissionReceipt(
      "fake", "https://boku.tachi.ac", attemptId(34));
  auto mirror = harness.repository.ListIrRemoteScores("fake", "https://boku.tachi.ac");
  expect(mirror.scores.size() == 1 && mirror.scores.front().score == changed.score, "new score seen");
  std::cout << "receipt conflict score=" << changed.score << " kept=" << bool(kept.receipt)
            << " upserted=" << reported.receiptsUpserted << " removed=" << reported.receiptsDeleted
            << " ambiguous=" << reported.ambiguousReceiptsPreserved << std::endl;
}

int main() {
  conflict();
  exercise(true);
  exercise(false);
  return failures != 0;
}
"""
run_probe(target, unit, driver)
