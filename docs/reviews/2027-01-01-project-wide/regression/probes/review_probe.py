"""Compile an isolated driver against an existing debug Ninja test target."""
from pathlib import Path
import json
import os
import shlex
import subprocess
from tempfile import TemporaryDirectory


ROOT = Path(subprocess.check_output(["git", "rev-parse", "--show-toplevel"], text=True).strip())
BUILD = ROOT / "cmake-build-debug"
BASE = "cec7b762ccc9edc27a85b51e656e900c0f315e7b"


def original(path):
    return subprocess.check_output(["git", "show", f"{BASE}:{path}"], cwd=ROOT, text=True)


def replace(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"Expected a unique source fragment {old!r}")
    return source.replace(old, new)


def run_probe(target, unit, driver, baseline=(), extra=(), other_objects=()):
    obj = f"CMakeFiles/{target}.dir/{unit}.o"
    with (BUILD / "compile_commands.json").open() as database:
        cc = next(c for c in json.load(database) if BUILD / c.get("output", "") == BUILD / obj)
    args = shlex.split(cc["command"])
    compiler = args[:args.index("-o")] + [
        f"-I{ROOT}", f"-I{ROOT / 'src'}", f"-I{ROOT / 'tests'}", f"-I{ROOT / 'yoga/lib'}", "-O0", "-g0", "-UNDEBUG",
    ]
    commands = subprocess.check_output(["ninja", "-C", BUILD, "-t", "commands", target], text=True)
    # Only reuse the linker command. Never execute the build's shell/post-build steps.
    link = next(
        line for step in reversed(commands.splitlines()) if obj in step and " -o " in step
        for line in map(shlex.split, step.split(" && "))
        if obj in line and "-o" in line and line[line.index("-o") + 1] == target
    )
    with TemporaryDirectory(prefix="asobma-regression-") as workdir:
        work = Path(workdir)
        src, compiled, exe = work / "driver.cpp", work / "driver.o", work / "driver"
        src.write_text(driver)
        link[link.index(obj)] = str(compiled)
        link[link.index("-o") + 1] = str(exe)
        for other in other_objects:
            link.insert(link.index(str(compiled)), other)
        for relative in extra:
            companion = work / (Path(relative).stem + ".o")
            subprocess.run([*compiler, "-c", ROOT / relative, "-o", companion], cwd=BUILD, check=True)
            link.insert(link.index(str(compiled)), str(companion))
        for relative in baseline:
            copied = work / relative
            copied.parent.mkdir(parents=True, exist_ok=True)
            copied.write_text(original(relative))
            if copied.suffix == ".cpp":
                previous = copied.with_suffix(".o")
                command = [*compiler, f"-I{(ROOT / relative).parent}", "-c", copied, "-o", previous]
                subprocess.run(command, cwd=BUILD, check=True)
                link[link.index(f"CMakeFiles/{target}.dir/{relative}.o")] = str(previous)
        subprocess.run(compiler + ["-c", src, "-o", compiled], cwd=BUILD, check=True)
        subprocess.run(link, cwd=BUILD, check=True)
        subprocess.run([exe], cwd=work, check=True, timeout=60,
                       env={**os.environ, "TMPDIR": workdir, "HOME": workdir})
