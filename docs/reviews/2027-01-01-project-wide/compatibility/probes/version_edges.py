"""Compare the repository's ruleset gates with an isolated, version-only increment."""
import json
from pathlib import Path
import shutil
import sqlite3
import subprocess
from tempfile import TemporaryDirectory

SRC = Path(__file__).resolve().parents[5] / "src"


def definition(filename, begin, end="\n}"):
    text = (SRC / filename).read_text()
    start = text.index(begin)
    stop = text.index(end, start) + len(end)
    return text[start:stop]


def sample(scratch, increment):
    target = scratch / "scene/play/GameplayRuleset.h"
    target.parent.mkdir(parents=True)
    header = (SRC / "scene/play/GameplayRuleset.h").read_text()
    if increment:
        for old, new in (("kCurrentVersion = 5;", "kCurrentVersion = 6;"),
                         (".version = 4,", ".version = 5,")):
            if header.count(old) != 1:
                raise ValueError("Recheck version constants before running this experiment.")
            header = header.replace(old, new)
    target.write_text(header)
    for name in ("ClearLampOrder.h", "ScoreRulesetCompatibility.h"):
        shutil.copyfile(SRC / name, scratch / name)
    code = "\n".join([
        '#include "ScoreRulesetCompatibility.h"',
        '#include "ClearLampOrder.h"',
        '#include <iostream>',
        definition("ScoreProvenance.h", "enum class ScoreEligibility", "\n};"),
        definition("repositories/ScoreCacheQueries.h", "inline std::string scoreParticipatesInBestExpr("),
        definition("replay/ReplaySetup.cpp", "bool replayRulesetCanBeRejudged("),
        "inline constexpr bool " + definition("ir/tachi/TachiEligibility.h", "supportsVerifiedLr2Revision(int"),
        r'''
int main() {
  std::cout << scoreParticipatesInBestExpr("s") << "\n"
            << scoreParticipatesInBestExpr("s", true) << "\n"
            << int(ScoreEligibility::Verified) << " " << int(ScoreEligibility::Modified) << "\n";
  for (auto kind : {GameplayRuleset::LR2, GameplayRuleset::Beatoraja}) {
    for (int n = 2; n <= 6; ++n) {
      auto d = RulesetDescriptor::For(kind);
      d.version = n;
      std::cout << d.id << " " << n << " " << d.scoringModel << " "
                << d.judgementModel << " " << d.gaugeModel << " "
                << replayRulesetCanBeRejudged(d) << " "
                << (kind == GameplayRuleset::LR2 && supportsVerifiedLr2Revision(n)) << "\n";
    }
  }
}
'''])
    (scratch / "routes.cpp").write_text(code)
    subprocess.run(["clang++", "-std=c++20", "routes.cpp", "-o", "routes"],
                   cwd=scratch, check=True)
    lines = subprocess.check_output([scratch / "routes"], text=True, cwd=scratch).splitlines()
    best, lamp = lines[:2]
    verified, modified = map(int, lines[2].split())
    db = sqlite3.connect(":memory:")
    select = (f"SELECT {best}, {lamp} FROM (SELECT ? AS provenance_json, ? AS ruleset_version, "
              "? AS eligibility, ? AS clear_type) AS s")
    results = {}
    for line in lines[3:]:
        kind, version, scoring, judgement, gauge, replay, ir = line.split()
        # Minimal synthetic fields inspected by the actual SQL, not a saved IR proof.
        record = json.dumps(dict(
            ruleset=dict(id=kind, version=int(version), scoringModel=scoring,
                         judgementModel=judgement, gaugeModel=gauge),
            autoPlay=False, practice=False, judgeWindowScalePercent=100,
            startingGaugePercent=None))
        plain = db.execute(select, (record, int(version), verified, 300)).fetchone()
        assist = db.execute(select, (record, int(version), modified, 150)).fetchone()
        same = db.execute(select, (record, int(version), modified, 50)).fetchone()
        if same != assist:
            raise ValueError("Legacy Light Assist Easy alias no longer agrees")
        descriptor = (kind, int(version), scoring, judgement, gauge)
        results[descriptor] = (int(replay), *plain, *assist, int(ir))
    db.close()
    return results


if __name__ == "__main__":
    with TemporaryDirectory(prefix="replay-rules-") as tmp:
        before = sample(Path(tmp) / "baseline", False)
        bumped = sample(Path(tmp) / "increment", True)
        print("ruleset [rejudge,verified-EX,verified-lamp,modified-EX,modified-lamp-150,LR2-revision-gate]")
        for key, value in before.items():
            print(f"{key[0]}/{key[1]}", value, "->", bumped[key])

        # A proposed routing model, not runtime code. Keep the accepted legacy
        # descriptors for reading and a distinct view for the older leaderboard.
        # Never infer submission rights for a newly introduced ruleset.
        known = {key for key, flags in before.items() if flags[0]}
        prior_best = {key for key, flags in before.items() if flags[1]}
        next_best = {key for key, flags in bumped.items() if flags[1]}
        if prior_best & next_best:
            raise ValueError("Review changed score group semantics")
        for key in sorted(known | next_best):
            can_read = key in known or bool(bumped[key][0])
            old_view = before[key][1:5] if key in prior_best else (0, 0, 0, 0)
            next_view = bumped[key][1:5] if key in next_best else (0, 0, 0, 0)
            if old_view != before[key][1:5] or not can_read:
                raise ValueError("A previously visible result was lost")
            print(f"separate {key[0]}/{key[1]} read={int(can_read)} old={old_view} new={next_view}")
