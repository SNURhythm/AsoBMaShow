"""Write with the pre-fix engine, reopen twice, then capture using the fixed engine."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory

PROBES = Path(__file__).resolve().parents[1] / "compatibility/probes"
sys.dont_write_bytecode = True
sys.path.insert(0, str(PROBES))
from course_profiles import replace_one, saved_data
from run import runner

ROOT, BUILD = runner.ROOT, runner.BUILD
BASE = "cec7b762ccc9edc27a85b51e656e900c0f315e7b"
TARGET = "gameplay_terminal_scene_tests"


def recipe():
    # Use installed dependency flags only. All game sources and fixtures are
    # compiled separately for each archived revision, including SQLite.
    with (BUILD / "compile_commands.json").open() as stream:
        items = [item for item in json.load(stream) if f"{TARGET}.dir/" in item["output"]]

    def flags(filename):
        args = shlex.split(next(i["command"] for i in items if i["file"].endswith(filename)))
        return [arg for arg in args[:args.index("-o")]
                if arg not in (f"-I{ROOT / 'src'}", f"-I{ROOT / 'tests'}")]

    steps = subprocess.check_output(["ninja", "-C", BUILD, "-t", "commands", TARGET], text=True)
    parts = (shlex.split(part) for line in reversed(steps.splitlines()) for part in line.split(" && ")
             if f" -o {TARGET} " in line)
    link = next(cmd for cmd in parts if "-o" in cmd and cmd[cmd.index("-o") + 1] == TARGET)
    return flags("gameplay_terminal_scene_fixture.cpp"), flags("/MinizBridge.c"), [
        arg for arg in link if not arg.endswith(".o") and arg not in (
            "libasobmashow_utf8.a", "libasobmashow_localization.a", "libinput_registry_test_support.a")
    ]


def extended_course_fixture(root):
    # Extend only the generator, never either version of the implementation.
    # Keep the input and note count fixed. The second file begins with a BOM.
    source = (PROBES / "course_profiles.cc").read_text()
    source = replace_one(source, 'std::ofstream(paths[i]) << "#TITLE Probe "',
                         r'std::ofstream(paths[i]) << (i && std::getenv("PROBE_BOM") ? '
                         r'"\xef\xbb\xbf" : "") << "#TITLE Probe "')
    checks = r"""
  if (std::getenv("PROBE_BOM")) {
    const auto &saved = before.record->result;
    require(saved.provenance.wireSchemaVersion() == 7 &&
            saved.stages[0].score.provenance.wireSchemaVersion() == 6 &&
            saved.stages[1].score.provenance.wireSchemaVersion() == 7,
            "mixed provenance generations did not survive persistence");
    require(watch.ready() && watch.charts.size() == 2 &&
            !watch.charts[0]->Meta.UsesRevisedBmsHeaders &&
            watch.charts[1]->Meta.UsesRevisedBmsHeaders,
            "stage-specific header mode did not survive replay");
  }
"""
    anchor = "  const auto diagnostic = watch.diagnostic;"
    source = replace_one(source, anchor, checks + anchor)
    # This runs only in a new process with no handles on the synthetic DBs.
    upgrade = r"""
  if (std::getenv("PROBE_166")) {
    testflight166::install("score.db", "scores.sql");
    testflight166::install("replay.db", "replays.sql");
    require(query("score.db", "PRAGMA user_version") == 14 &&
            query("replay.db", "PRAGMA user_version") == 19, "release schema versions");
    ScoreRepository scores("score.db");
    require(scores.EnsureSchema(), "migrate synthetic course scores");
  }
"""
    anchor = '  std::ifstream("attempt.txt") >> attempt >> fingerprint;'
    output = root / "course_profiles.cc"
    output.write_text('#include <cstdlib>\n#include "tests/support/TestFlight166Fixture.h"\n' +
                      replace_one(source, anchor, upgrade + anchor))
    return output


def compile_version(work, name, revision, flags):
    root = work / (name + "-src")
    root.mkdir()
    archive = root / "source.tar"
    subprocess.run(["git", "archive", "-o", archive, revision, "src", "tests", "CMakeLists.txt"],
                   cwd=ROOT, check=True)
    subprocess.run(["tar", "-xf", archive], cwd=root, check=True)
    archive.unlink()
    for path in ("bgfx", "yoga", "include"):
        (root / path).symlink_to(ROOT / path, target_is_directory=True)
    generated = root / "cmake-build-debug/gameplay_terminal_scene_fixture.cpp"
    generated.parent.mkdir()
    subprocess.run([sys.executable, "-B", root / "tests/gameplay_terminal_scene_extract.py",
                    "--root", root, "--output", generated], cwd=root, check=True)

    cmake = (root / "CMakeLists.txt").read_text()
    block = cmake.split(f"add_executable({TARGET}", 1)[1].split(f"target_link_libraries({TARGET}", 1)[0]
    sources = {root / p for p in re.findall(r"\bsrc/[\w/.]+\.c(?:pp)?\b", block)}
    sources.update(root / "src" / path for path in (
        "ReplayResultStateBuilder.cpp", "scene/CourseGameplaySessionBuilder.cpp",
        "replay/ReplayCapabilities.cpp", "input/InputDeviceRegistry.cpp",
        "input/InputDeviceIdentity.cpp", "input/SDLInputBackend.cpp",
        "i18n/Localization.cpp", "text/Utf8.cpp"))
    sources.add(PROBES / "course_profiles.cc" if name == "baseline" else extended_course_fixture(root))
    cpp, c, link = flags

    def compile_one(row):
        index, path = row
        obj = root / f"{index}.o"
        args = c if path.suffix == ".c" else cpp
        subprocess.run([*args, f"-I{root}", f"-I{root / 'src'}", f"-I{root / 'tests'}",
                        "-g0", "-O0", "-UNDEBUG", "-c", path, "-o", obj], cwd=BUILD, check=True)
        return obj

    print(f"building {name} {revision} ({len(sources)} units)", flush=True)
    with ThreadPoolExecutor(max_workers=2) as pool:
        objects = list(pool.map(compile_one, enumerate(sorted(sources))))
    output = work / name
    args = link.copy()
    args[args.index("-o") + 1] = output
    args[1:1] = [*objects, "-Wl,-dead_strip"]
    subprocess.run(args, cwd=BUILD, check=True)


def verify(work):
    env = dict(os.environ, HOME=str(work), TMPDIR=str(work))

    env.pop("PROBE_BOM", None)
    env.pop("PROBE_166", None)

    def run(writer, reader, *, mixed=False, upgrade=False):
        folder = work / (writer + ("-mixed" if mixed else "-profiles"))
        folder.mkdir(exist_ok=True)
        print(f"writer={writer} reader={reader} mixed={mixed} upgrade={upgrade}", flush=True)
        options = dict(env)
        if mixed:
            options["PROBE_BOM"] = "1"
        if upgrade:
            options["PROBE_166"] = "1"
        subprocess.run([work / reader, writer, reader], cwd=folder, check=True, timeout=120,
                       env=options)
        return folder

    old = run("baseline", "baseline")
    before = saved_data(old)
    for count in (1, 2):
        run("baseline", "candidate")
        if saved_data(old) != before:
            raise RuntimeError("An old result, stage, reference, score or BRD changed")
        print(f"verified open {count} with 11 profiles, 22 stages and 3 original BRDs", flush=True)
    for count in (1, 2):
        run("baseline", "candidate", upgrade=count == 1)
        if saved_data(old) != before:
            raise RuntimeError("Release profile upgrade changed a saved value or attachment")
        print(f"verified release migration open {count} from score v14 and replay v19", flush=True)
    for mixed in (False, True):
        new = run("candidate", "candidate", mixed=mixed)
        if len(list(new.rglob("*.brd"))) != 11:
            raise RuntimeError("Expected all 11 new captures to have replay files")


def main():
    head = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, text=True).strip()
    flags = recipe()
    with TemporaryDirectory(prefix="course-versions-") as tmp:
        work = Path(tmp)
        compile_version(work, "baseline", BASE, flags)
        compile_version(work, "candidate", head, flags)
        verify(work)


if __name__ == "__main__":
    main()
