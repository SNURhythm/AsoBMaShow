"""Resume interrupted profile duplication and duration migration after state changes."""
from review_probe import ROOT, replace, run_probe


target = "player_profile_manager_tests"
unit = f"tests/{target}.cpp"
fixture = (ROOT / unit).read_text().split("int main(int argc, char *argv[]) {")[0]
interrupted = fixture.split("void testDuplicateRetryUsesOnlyAnInterruptedDestination() {")[1]
use = interrupted[interrupted.index("    TempDirectory temp"):interrupted.index("    const auto retried =")]
driver = fixture + """
int main() {
  for (const bool damaged : {false, true}) {
    const int interruption = 1;
""" + replace(use, "    if (!existing.profile) return;", "    if (!existing.profile) return 1;") + r"""
    if (damaged) {
      std::filesystem::rename(recovered.pathsFor(interruptedId).replaysDb, temp.path() / "aside.db");
    } else {
      seedLegacySummaryHistory(recovered.pathsFor(sourceId).replaysDb, "new history");
    }
    const auto retry = recovered.duplicateProfile(sourceId, damaged ? "Other" : "Copy");
    std::cout << "damaged=" << damaged << " ok=" << retry.ok()
              << " reused=" << (retry.profile && retry.profile->id == interruptedId);
    if (retry.profile) {
      const auto rows = [&](const std::string &id) {
        return rowCount(recovered.pathsFor(id).replaysDb, "legacy_chart_result_summaries");
      };
      std::cout << " sourceRows=" << rows(sourceId) << " copyRows=" << rows(retry.profile->id);
    }
    std::cout << " " << retry.message << std::endl;
    if (!damaged) {
      const auto fresh = recovered.duplicateProfile(sourceId, "Fresh");
      expect(fresh.ok() && fresh.profile.has_value(), "control copy works");
      std::cout << "freshRows=" << rowCount(recovered.pathsFor(fresh.profile->id).replaysDb,
                                            "legacy_chart_result_summaries") << std::endl;
    }
  }
  return failures != 0;
}
"""
run_probe(target, unit, driver)

target = "score_provenance_db_tests"
unit = f"tests/{target}.cpp"
fixture = (ROOT / unit).read_text().split("int main() {")[0]
test = "testVersion13RetriesDurationBackfillAfterChartMetadataRebuild"
offset = fixture.index("  ++score_migration::completedScans;", fixture.index("void " + test))
end = fixture.index("  assert(migrated.EnsureSchema());", offset)
driver = fixture[:offset] + r"""
  auto writer = openDatabase(scorePath);
  execOrAbort(writer.get(), "BEGIN IMMEDIATE");
  ++score_migration::completedScans;
  std::cout << "locked=" << migrated.LoadPlayerScoreHistory().playDurationSeconds << std::endl;
  execOrAbort(writer.get(), "ROLLBACK");
  writer.reset();
  std::cout << "released=" << migrated.LoadPlayerScoreHistory().playDurationSeconds << std::endl;
  ++score_migration::completedScans;
  std::cout << "nextScan=" << migrated.LoadPlayerScoreHistory().playDurationSeconds << std::endl;
""" + fixture[end:] + "\nint main() { " + test + "(std::filesystem::current_path()); }\n"
run_probe(target, unit, driver)
