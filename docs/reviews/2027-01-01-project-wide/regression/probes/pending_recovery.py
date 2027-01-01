"""Exercise replay staging and pending-score enumeration with a single invalid owner."""
from review_probe import ROOT, run_probe


target = "chart_replay_persistence_tests"
unit = f"tests/{target}.cpp"
fixture = (ROOT / unit).read_text().split("int main() {")[0]
test = fixture.split("void testRecoveryVisitsEachInitialResultOnceDespitePriorFailures() {")[1]
start = test.split("  std::string last;")[0]
callbacks = test[test.index("  ChartReplayPersistence persistence("):test.index("  const auto recovered")]
callbacks = callbacks[:callbacks.index("        const int id")] + """
        return ProjectionOutcome{.status = ProjectionStatus::Inserted};
""" + callbacks[callbacks.index("      },\n      .acknowledge"):]
driver = fixture + r"""
int main() {
  for (const bool invalid : {false, true}) {
""" + start + r"""
    for (int i = 1; i <= 3; ++i) stage(i);
    repository.Shutdown();
    if (invalid) {
      sqlite3 *db = nullptr;
      expect(sqlite3_open((profile.path / "replays.db").string().c_str(), &db) == SQLITE_OK, "open DB");
      expect(sqlite3_exec(db, "PRAGMA foreign_keys=OFF;"
              "UPDATE modern_pending_chart_score_writes SET modern_chart_result_id='lost' "
              "WHERE modern_chart_result_id=2", nullptr, nullptr, nullptr) == SQLITE_OK &&
              sqlite3_changes(db) == 1, "inject exactly one invalid owner in the synthetic fixture");
      sqlite3_close(db);
    }
    const bool opened = repository.EnsureSchema();
""" + callbacks + r"""
    const auto recovered = persistence.recoverAll();
    std::cout << "invalid=" << invalid << " opened=" << opened
              << " attempted=" << recovered.attempted << " saved=" << recovered.saved << std::endl;
  }
  return failures != 0;
}
"""
run_probe(target, unit, driver)
