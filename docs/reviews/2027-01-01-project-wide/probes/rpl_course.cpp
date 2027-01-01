// Reuse the existing synthetic two-stage replay fixture, with and without LN.
#define main replay_course_tests_main
#include "tests/course_replay_persistence_tests.cpp"
#undef main
#include "replay/ReplayFileActionService.h"

static replay::CapturedCourseReplayAttempt makeCourse(int i, bool forceLN) {
  auto captured = attempt(true, true);
  auto &r = captured.result;
  r.attemptId.replace(33, 3, std::to_string(100 + i));
  r.playedAtUnixMillis += 1'000 * i;
  r.constraintJson = forceLN ? "[\"ln\"]" : "[]";
  r.courseKey = "course:v1:" + repeated(forceLN ? 'd' : 'c', 64);
  captured.pathInput.beatorajaConstraintIds = forceLN ? std::vector<int>{12} : std::vector<int>{};
  r.resultFingerprint = result_persistence::modernResultFingerprint(r);
  return captured;
}

int main() {
  TemporaryDirectory tmp;
  ReplayRepository db(tmp.path / "replays.db");
  replay::CourseReplayPersistence persistence(db);
  replay::ReplayFileActionService actions(db);
  if (!db.EnsureSchema()) return 1;
  for (int i=0; i<=12; ++i) {
    auto input=makeCourse(i,false);
    const auto first=persistence.persist(input);
    if (!first.saved() || !first.replayAttached) throw std::runtime_error(first.diagnostic);
    if (i==12) {
      const auto before = db.LoadModernCourseResultByAttempt(input.result.attemptId);
      std::cout << "history12=" << before.record->replayFile->identity.relativePath << '\n';
      const auto deleted = actions.remove({.owner=ModernReplayOwnerKind::CourseResult,.attemptId=input.result.attemptId});
      if (!deleted.changed || deleted.cleanupPending) throw std::runtime_error(deleted.diagnostic);
    }
  }
  auto ln = makeCourse(13,true);
  for (int retry = 0; retry < 2; ++retry) {
    const auto saved = persistence.persist(ln);
    const auto reservations = db.ListModernReplayPathReservations();
    std::cout << "LN save=" << saved.saved() << " diagnostic=" << saved.diagnostic
              << " found=" << bool(db.LoadModernCourseResultByAttempt(ln.result.attemptId).record)
              << " reserved=" << (reservations.reservations.empty() ? std::filesystem::path{} :
                  reservations.reservations.front().identity.relativePath) << '\n';
  }
  return failures ? 1 : 0;
}
