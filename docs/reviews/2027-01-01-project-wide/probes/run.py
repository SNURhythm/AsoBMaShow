"""Reproduce this audit's independent C++ observations on the macOS Ninja build."""
from argparse import ArgumentParser
from functools import lru_cache
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
BUILD = ROOT / "cmake-build-debug"
TEST_DRIVERS = {
    "av_preview": "audio_wrapper_lifecycle_tests",
    "av_video": "visual_catch_up_tests",
}


@lru_cache(maxsize=None)
def commands(target):
    source = "src/main.cpp" if target == "main" else f"tests/{target}.cpp"
    obj = f"CMakeFiles/{target}.dir/{source}.o"
    with (BUILD / "compile_commands.json").open() as database:
        cc = next((c for c in json.load(database) if BUILD / c.get("output", "") == BUILD / obj), None)
    if cc is None or Path(cc["file"]) != ROOT / source:
        raise ValueError(f"Missing compile command for {obj}. Use the macOS debug preset.")
    args = shlex.split(cc["command"])
    compiler = args[:args.index("-o")] + [
        f"-I{ROOT}", f"-I{ROOT / 'src'}", f"-I{ROOT / 'tests'}", "-O2", "-g0",
    ]
    # Read Ninja's existing link recipe. Never execute its shell or post-build steps.
    output = subprocess.check_output(["ninja", "-C", BUILD, "-t", "commands", target], text=True)
    for step in reversed(output.splitlines()):
        if obj not in step or " -o " not in step:
            continue
        for part in step.split(" && "):
            link = shlex.split(part)
            if obj in link and "-o" in link and link[link.index("-o") + 1] == target:
                return compiler, link, obj, cc["file"]
    raise ValueError(f"Missing standalone link command for {target}")


def compile_probe(name, scratch, work):
    obj, executable = work / "observation.o", work / name
    if name == "life_scenes":
        subprocess.run([sys.executable, "-B", ROOT / "tests/scene_language_lifecycle_extract.py",
                        "--root", ROOT, "--output", work / "scene_language_lifecycle_tests.cpp"],
                       cwd=ROOT, check=True)
        subprocess.run(["clang++", "-std=c++23", "-Isrc", "-Itests", f"-I{work}", "-O2",
                        HERE / "life_scenes.cpp", BUILD / "libasobmashow_localization.a",
                        "-o", executable], cwd=ROOT, check=True)
        return executable
    if name == "native_readme":
        # This probe supplies its own platform bridge.
        subprocess.run(["clang++", "-O2", "-std=c++20", "-Isrc", "-Iyoga/lib",
                        HERE / "native_readme.cpp", "src/library/ReadmeTranslation.cpp",
                        "src/platform/ReadmeTranslationPlatform.cpp", "-o", executable],
                       cwd=ROOT, check=True)
        return executable
    target = TEST_DRIVERS.get(name, "main")
    compiler, original, entry_object, entry_source = commands(target)
    if name == "ir_screen":
        scene = (ROOT / "src/scene/IrUploadsScene.cpp").read_text()
        methods = []
        for method in ("refreshUi", "applyCandidateLoad"):
            start = scene.index(f"void IrUploadsScene::{method}()")
            methods.append(scene[start:scene.index("\n}", start) + 2].replace("IrUploadsScene::", "Screen::"))
        (work / "ir_screen.inc").write_text("\n".join(methods))
        compiler = compiler + [f"-I{work}"]
    if name == "fmt_source":
        lines = (ROOT / "src/scene/ChartViewerScene.cpp").read_text().splitlines(keepends=True)
        drawer = "".join(lines[316:328] + lines[4776:4958]).replace("ChartViewerScene::", "Drawer::")
        (work / "fmt_drawer.inc").write_text(drawer)
        (work / "fmt_canvas.inc").write_text("".join(lines[1541:1661] + lines[1781:1833]))
        compiler = compiler + [f"-I{work}"]
    linker = original.copy()
    entry = scratch / "app_entry.o"
    if target == "main" and not entry.exists():
        subprocess.run(compiler + ["-Dmain=audit_unused_app_main", "-c", entry_source, "-o", entry],
                       cwd=BUILD, check=True)
    # The legacy migration fixtures exercise sqlite3 and child processes in assertions.
    probe_flags = ["-UNDEBUG"] if name in {"legacy_passes", "legacy_resume"} else []
    subprocess.run(compiler + probe_flags + ["-c", HERE / f"{name}.cpp", "-o", obj], cwd=BUILD, check=True)
    linker[linker.index("-o") + 1] = executable
    if target == "main":
        linker[linker.index(entry_object)] = entry
        linker.extend([obj, "-Wl,-dead_strip"])
    else:
        linker[linker.index(entry_object)] = obj
    subprocess.run(linker, cwd=BUILD, check=True)
    return executable


def observe(name, scratch):
    with TemporaryDirectory(dir=scratch) as tmp:
        work = Path(tmp)
        executable = compile_probe(name, scratch, work)
        run_dir = work / "isolated"
        run_dir.mkdir()
        home = work / "home"
        home.mkdir()
        env = dict(os.environ, GFX_ROOT=str(ROOT), HOME=str(home), TMPDIR=str(work))
        args = [executable]
        if name in {"res_records", "res_analysis"}:
            (run_dir / "assets").mkdir()
            (run_dir / "assets/fonts").symlink_to(ROOT / "assets/fonts")
        if name in {"av_video", "res_render"}:
            (run_dir / "shaders").symlink_to(ROOT / "shaders")
        if name == "av_video":
            subprocess.run([sys.executable, ROOT / "tests/skin_movie_clock_tests.py",
                            "--prepare-only", run_dir], cwd=run_dir, env=env, check=True)
            clip = run_dir / "marker.mp4"
            shutil.copyfile(run_dir / "timestamp-coded.mkv", clip)
            args.append(clip)
        subprocess.run(args, cwd=run_dir, env=env, check=True, timeout=240)


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("probes", nargs="*", help="Names without the .cpp suffix")
    parser.add_argument("--all", action="store_true", help="Run all C++ probes, one at a time")
    parser.add_argument("--list", action="store_true", help="Print C++ probe names")
    options = parser.parse_args()
    available = sorted(f.stem for f in HERE.glob("*.cpp"))
    if options.list:
        print(*available, sep="\n")
        return 0
    names = available if options.all else options.probes
    if not names or set(names).difference(available) or (options.all and options.probes):
        parser.error("Specify probe names from --list or use --all")
    failed = []
    with TemporaryDirectory(prefix="asobmashow-review-") as directory:
        for name in names:
            print(f"### {name}", flush=True)
            try:
                observe(name, Path(directory))
            except subprocess.CalledProcessError as error:
                print(f"{name} failed ({error.returncode})", file=sys.stderr)
                failed.append(name)
            except (OSError, ValueError, subprocess.TimeoutExpired) as error:
                print(error, file=sys.stderr)
                failed.append(name)
    print(f"Completed {len(names) - len(failed)}/{len(names)} observations", flush=True)
    if failed:
        print("Failed", *failed, file=sys.stderr)
    return int(bool(failed))


if __name__ == "__main__":
    sys.exit(main())
