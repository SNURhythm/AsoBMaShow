"""Exercise the simulation and replay decoder using the macOS debug test objects."""
import json
import os
from pathlib import Path
import shlex
import subprocess
from tempfile import TemporaryDirectory

from review_probe import BUILD, ROOT, original, replace


FIXTURES = Path(__file__).resolve().with_name("judge")
RECIPES = (BUILD / "build.ninja").read_text().splitlines()
OBJECTS = {
    "RealtimeGameplayWorker.cpp.o", "RealtimeGameplayInputBridge.cpp.o",
    "ReplayInputRecorder.cpp.o", "ReplayResultStateBuilder.cpp.o",
    "ResultRecordSummary.cpp.o", "PlayfieldChartVisualModel.cpp.o",
}


def objects_for(name):
    line = next(line for line in RECIPES if line.startswith(f"build {name}: "))
    inputs = line.split(" | ")[0].split()[3:]
    return {Path(p).name: BUILD / p for p in inputs if "/src/" in p and (BUILD / p).is_file()}


def compile_case(case, old, work):
    projection = case == "projection"
    target = "playfield_projection_tests" if projection else "replay_playback_driver_tests"
    database = json.loads((BUILD / "compile_commands.json").read_text())
    command = next(c["command"] for c in database if c["file"].endswith(f"/tests/{target}.cpp"))
    args = shlex.split(command)
    args = args[:args.index("-o")] + ["-g0", f"-I{ROOT}", f"-I{ROOT / 'tests'}", "-Wl,-dead_strip"]
    objects = objects_for(target)
    if not projection:
        for p, path in objects_for("beatoraja_replay_codec_tests").items():
            objects.setdefault(p, path)
        for dependency in ("realtime_gameplay_worker_tests", "replay_summary_list_tests",
                           "replay_input_recorder_tests", "replay_records_modal_tests"):
            if not any(line.startswith(f"build {dependency}: ") for line in RECIPES):
                continue
            for p, path in objects_for(dependency).items():
                if p in OBJECTS:
                    objects.setdefault(p, path)
        if "ReplayInputRecorder.cpp.o" not in objects:
            objects["ReplayInputRecorder.cpp.o"] = next((BUILD / "CMakeFiles").rglob("ReplayInputRecorder.cpp.o"))

    source = (FIXTURES / f"{case}.cpp").read_text()
    if case == "handoff" and not old:
        objects["RhythmLaneInputController.cpp.o"] = next((BUILD / "CMakeFiles").glob(
            "asobmashow_test_dependencies*/src/scene/play/RhythmLaneInputController.cpp.o"))
    if old and case == "handoff":
        # Keep controller layout and implementation together in this translation unit.
        impl = original("src/scene/play/RhythmLaneInputController.cpp")
        source = replace(source, '#include "scene/play/RhythmLaneInputController.h"', "")
        source = replace(source, "if(eager)controller.prepareOrdinaryInput();", "")
        source = replace(source, "for(bool eager:{false,true})", "for(bool eager:{false})")
        header = original("src/scene/play/RhythmLaneInputController.h").removeprefix("#pragma once")
        source = header + "\n" + replace(impl, '#include "RhythmLaneInputController.h"', "") + "\n" + source
        args.append(f"-I{ROOT / 'src/scene/play'}")
    elif old:
        # Compare the pre-update input-only materializer on the same unmodified fixtures.
        source = replace(source, "for(bool v5:{true,false})", "for(bool v5:{false})")
        source = original("src/replay/ReplayPlaybackMaterializer.cpp") + "\n" + source
        objects.pop("ReplayPlaybackMaterializer.cpp.o")
        args.append(f"-I{ROOT / 'src/replay'}")
    path = work / f"{case}.cpp"
    path.write_text(source)
    exe = work / case
    subprocess.run([*args, path, *objects.values(), BUILD / "libasobmashow_localization.a",
                    "-framework", "CoreFoundation", "-o", exe], cwd=work, check=True)
    return exe


with TemporaryDirectory(prefix="asobma-judge-") as directory:
    work = Path(directory)
    legacy = original("src/ReplayAutoPlay.h").replace("replay_autoplay", "old_autoplay")
    (work / "old_auto.h").write_text(legacy)
    for case in ("commands", "late", "handoff", "bmson", "cadence", "projection", "dense"):
        for old in ([True, False] if case in {"commands", "late", "handoff"} else [False]):
            print("case", case, "baseline" if old else "current", flush=True)
            exe = compile_case(case, old, work)
            inputs = [("300000", "10000"), ("2000", "209000")] if case == "late" else [()]
            for arguments in inputs:
                if arguments:
                    print("delay", arguments[0], "offset", arguments[1], flush=True)
                subprocess.run([exe, *arguments], cwd=work, check=True, timeout=60,
                               env={**os.environ, "TMPDIR": directory, "HOME": directory})
