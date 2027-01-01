"""Compare two course gauge interpretations in throwaway binaries and profiles."""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from run import HERE, runner

# Preserve exact comparisons. Add only the resolved form of a known default
# profile, with checks on both adjacent stages and any explicit constraints.
CONTINUATION = r"""
bool adjacentDefaults(const ReplaySetup &setup, const CourseContinuationState &state,
                      const GaugeStateSnapshot &completed) noexcept {
  if (state.stageSetups.empty() || !state.stageSetups.back() ||
      std::ranges::any_of(state.constraints.beatorajaConstraintIds,
                         [](int id) { return id >= 7 && id <= 11; })) return false;
  const auto &last = *state.stageSetups.back();
  const auto known = RulesetDescriptor::For(GameplayRuleset::Beatoraja);
  return setup.ruleset == known && last.ruleset == known &&
         last.gaugeProfile == state.gauge.gaugeProfile &&
         last.gaugeProfile == gaugeProfileForKeyMode(last.chart.keyMode, true) &&
         setup.gaugeProfile == completed.gaugeProfile &&
         setup.gaugeProfile == gaugeProfileForKeyMode(setup.chart.keyMode, true);
}
"""
AGREEMENT = r"""
bool resolvedDefault(const ReplaySetup &setup,
                     const result_persistence::ModernCourseResult &result) {
  if (result.gaugeProfile != GaugeProfile::CourseDefault ||
      courseConstraintSettingsFromJson(result.constraintJson).gaugeProfile != GaugeProfile::CourseDefault ||
      result.provenance.ruleset != setup.ruleset || !isSupportedRulesetDescriptor(setup.ruleset))
    return false;
  const auto expected = setup.ruleset.id == "lr2" ? GaugeProfile::CourseLR2
                                                   : gaugeProfileForKeyMode(setup.chart.keyMode, true);
  return setup.gaugeProfile == expected;
}
"""


def replace_one(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f"Recheck experiment against this revision: {old}")
    return text.replace(old, new)


def variant(name):
    source = (runner.ROOT / f"src/replay/{name}.cpp").read_text()
    if name == "CourseContinuation":
        source = replace_one(source, "bool setupAgreesWithCourse(",
                             CONTINUATION + "\nbool setupAgreesWithCourse(")
        source = replace_one(source, "const CourseContinuationState &state) noexcept {",
                             "const CourseContinuationState &state, const GaugeStateSnapshot &completed) noexcept {")
        source = replace_one(source, "setup.gaugeProfile == state.gauge.gaugeProfile &&",
                             "(setup.gaugeProfile == state.gauge.gaugeProfile || adjacentDefaults(setup, state, completed)) &&")
        return replace_one(source, "setupAgreesWithCourse(*completion.setup, current)",
                           "setupAgreesWithCourse(*completion.setup, current, completion.gauge)")
    source = '#include "CourseConstraintUtils.h"\n' + source
    source = replace_one(source, "namespace {", "namespace {\n" + AGREEMENT)
    return replace_one(source, "setup.gaugeProfile != result.gaugeProfile ||",
                       "(setup.gaugeProfile != result.gaugeProfile && !resolvedDefault(setup, result)) ||")


def run_experiment(work):
    compiler, linker, original, entry = runner.commands("main")

    def compile_one(src, dst, *flags):
        args = [*compiler, "-I" + str(runner.ROOT / "src/replay"), *flags, "-c", src, "-o", dst]
        subprocess.run(args, cwd=runner.BUILD, check=True)
        return dst

    link = linker.copy()
    link[link.index(original)] = compile_one(entry, work / "main.o", "-Dmain=unused_app_main")
    link.extend([compile_one(HERE / "course_profiles.cc", work / "course.o"), "-Wl,-dead_strip"])
    for version in ("baseline", "candidate"):
        if version == "candidate":
            for stem in ("CourseContinuation", "CourseReplayAgreement"):
                copy = work / (stem + ".cpp")
                copy.write_text(variant(stem))
                obj = f"CMakeFiles/main.dir/src/replay/{stem}.cpp.o"
                link[link.index(obj)] = compile_one(copy, work / (stem + ".o"))
        link[link.index("-o") + 1] = work / version
        subprocess.run(link, check=True, cwd=runner.BUILD)
    env = dict(os.environ, HOME=str(work), TMPDIR=str(work))
    for writer in ("baseline", "candidate"):
        dest = work / (writer + "-data")
        dest.mkdir()
        for reader in (writer, "candidate" if writer == "baseline" else "baseline"):
            print(f"writer={writer} reader={reader}", flush=True)
            subprocess.run([work / reader, writer, reader], check=True, cwd=dest, env=env, timeout=120)


if __name__ == "__main__":
    with TemporaryDirectory(prefix="course-compat-") as scratch:
        run_experiment(Path(scratch))
