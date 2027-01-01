// Use the repository's synthetic result factory. Do not run its test main.
#define main replay_modern_chart_tests_main
#include "tests/replay_repository_modern_chart_tests.cpp"
#undef main
#include "replay/ChartReplayPersistence.h"
#include "replay/ReplayFileReconciler.h"
#include <map>

static int statements = 0;
static int traceReplay(unsigned, void *, void *, void *) {
  ++statements;
  return 0;
}
static int traceConnection(sqlite3 *db, char **, const sqlite3_api_routines *) {
  return sqlite3_trace_v2(db, SQLITE_TRACE_PROFILE, traceReplay, nullptr);
}
int main() {
  if (sqlite3_auto_extension(reinterpret_cast<void (*)()>(traceConnection)) != SQLITE_OK) return 1;
  TemporaryDirectory tmp;
  // Keep shared-snapshot cleanup outside this benchmark and isolate the replay folder.
  replay::ReplayFileStore store(tmp.path);
  ReplayRepository replayDb(tmp.path / "replays.db");
  if (!replayDb.EnsureSchema()) return 2;
  replay::ReplayFileReconciler cleaner({
      .listTombstones=[&]{return replay::loadAgreedModernReplayTombstoneInventory(replayDb);},
      .removeTombstonedEntryIfMatches=[&](const auto &m,auto &e){return store.removeIfMatches(m,e);},
      .removeStaleTemporaryFiles=[&](auto cutoff){store.removeStaleTemporaryFiles(cutoff);},
      .listReservations=[&]{return replay::loadAgreedModernReplayPathReservationInventory(replayDb);}
  });
  using namespace result_persistence;
  for (int i = 1; i <= 257; ++i) {
    const auto input = result(i);
    const auto path = replayDb.ReserveModernReplayPath(input.attemptId, input.score.chartSha256, input.playedAtUnixMillis);
    if (!path.reservation) return 3;
    const auto file = attachment(*path.reservation);
    if (replayDb.RecordModernReplayInstallIntent(*path.reservation, {.attemptToken=input.attemptId, .metadata=file.metadata}).status != ModernReplayOwnershipRecordStatus::Recorded) return 4;
    if (replayDb.StageModernChartResult(input, {}, file).status != ModernChartStageStatus::Staged) return 5;
    const auto loaded = replayDb.LoadModernChartResultByAttempt(input.attemptId);
    if (!loaded.record || !loaded.record->replayFile) return 6;
    if (replayDb.MarkModernReplayFileUserDeleted(ModernReplayOwnerKind::ChartResult, input.attemptId, *loaded.record->replayFile).status != ModernReplayFileMutationStatus::Changed) return 7;
    if (i == 1 || i == 32 || i == 257) {
      for (bool directory: {false,true}) {
        if (directory && !std::filesystem::create_directory(tmp.path/"replay")) return 9;
        statements = 0;
        const auto start = std::chrono::steady_clock::now();
        auto report = cleaner.reconcile(std::chrono::system_clock::now() - std::chrono::hours(24));
        if (!report.failures.empty()) throw std::runtime_error(report.failures.front());
        std::cout << "directory=" << directory << " deleted=" << report.tombstonesFound << " statements=" << statements
                  << " removed=" << report.filesRemoved << " ms="
                  << std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count() << '\n';
        if (directory) std::filesystem::remove(tmp.path/"replay");
      }
    }
  }
  for (int i=0; i<2; ++i)
    if (replayDb.RecordPendingModernChartScoreRecoveryAttempt(attemptId(257), RecoveryAttemptKind::StorageFailure).status != RecoveryMarkStatus::Recorded) return 8;
  std::map<std::string,int> calls;
  replay::ChartReplayPersistence recovery({
    .listPending = [&](auto n) { return replayDb.ListPendingModernChartScores(n); },
    .project = [&](const auto &row) {
      ++calls[row.attemptId];
      return ProjectionOutcome{.status=row.attemptId == attemptId(1) ? ProjectionStatus::IntegrityConflict : ProjectionStatus::Inserted};
    },
    .acknowledge = [&](auto id, auto owner) { return replayDb.AcknowledgePendingModernChartScore(id, owner); },
    .recordRecoveryAttempt = [&](auto id, auto kind) { return replayDb.RecordPendingModernChartScoreRecoveryAttempt(id, kind); }
  });
  auto summary = recovery.recoverAll();
  std::cout << "attempted=" << summary.attempted << " saved=" << summary.saved << " pending=" << summary.pending
            << " conflicts=" << summary.conflicts << " unique=" << calls.size() << " calls_first=" << calls[attemptId(1)]
            << " calls_last=" << calls[attemptId(257)] << " stored_pending=" << replayDb.ListPendingModernChartScores(10).entries.size() << '\n';
}
