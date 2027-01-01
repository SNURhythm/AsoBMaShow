// Use the existing synthetic remote score factory, no HTTP.
#define main ir_original_projection_test_main
#include "tests/ir_score_import_projection_tests.cpp"
#undef main
#include "tests/StorageTestSupport.h"

int main() {
  using storage_test::require;
  storage_test::TempDirectory tmp;
  ScoreRepository scores(tmp.root / "score.db");
  ReplayRepository replays(tmp.root / "replay.db");
  require(scores.EnsureSchema() && replays.EnsureSchema(), "schemas");
  ir::IrRemoteSnapshotMutation m{
      .providerId="tachi", .serverOrigin="https://example.invalid",
      .synchronizedAtUnixMillis=1'700'000'100'000LL};
  for (int i = 0; i < 256; ++i)
    m.scores.push_back(remoteScore(std::to_string(i), 'a', 190, kClearTypeNormalClearRank));
  for (int step = 0; step < 3; ++step) {
    const auto before = scores.GetRevision();
    const auto mirror = replays.ReplaceIrRemoteScoreMirror(m);
    require(mirror.status == ir::IrRemoteSnapshotApplyOutcome::Status::Applied, "mirror");
    const auto projected = scores.ReplaceImportedIrScores(
        m.providerId, m.serverOrigin, mirror.syncGeneration, m.scores);
    const auto done = replays.FinalizeIrRemoteSnapshot(m, mirror.syncGeneration);
    require(done.status == ir::IrRemoteSnapshotApplyOutcome::Status::Applied, "finalize");
    std::cout << "generation=" << mirror.syncGeneration << " added=" << mirror.remoteScoresAdded
              << " removed=" << mirror.remoteScoresRemoved
              << " reapplied=" << (projected.status == ImportedIrScoreProjectionStatus::Applied)
              << " rows=" << projected.projectedScores
              << " revision-delta=" << scores.GetRevision()-before << "\n";
  }
  bms_parser::ChartMeta meta;
  meta.SHA256 = std::string(64,'a');
  meta.MD5 = std::string(32,'a');
  meta.TotalNotes = 100;
  const auto all = scores.LoadBestScores().bestForHash(meta.SHA256, 0);
  const auto lr2 = scores.LoadBestScoreForRuleset(meta,
      RulesetDescriptor::For(GameplayRuleset::LR2), 0);
  std::cout << "all=" << all.value().score << " lr2-present=" << lr2.has_value() << "\n";
}
