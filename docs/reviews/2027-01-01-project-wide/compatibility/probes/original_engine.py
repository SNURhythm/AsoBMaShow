"""Check the original interpretation of committed fixtures, without recapturing them."""
from pathlib import Path
from tempfile import TemporaryDirectory
import ast
import hashlib
import json
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[5]
TESTS = ROOT / "tests"
FIXTURES = TESTS / "fixtures/historical_replays"
PINNED = TESTS / "capture_historical_replays.py"


def check_files():
    manifest = json.loads((FIXTURES / "manifest.json").read_text())
    for filename, expected in manifest["files"].items():
        if hashlib.sha256((FIXTURES / filename).read_bytes()).hexdigest() != expected:
            raise RuntimeError(f"Immutable fixture changed: {filename}")
    return manifest


def main():
    manifest = check_files()
    # Borrow just the historical revision, parser digests and source file list.
    constants = {}
    for item in ast.parse(PINNED.read_text()).body:
        if isinstance(item, ast.Assign) and isinstance(item.targets[0], ast.Name):
            key = item.targets[0].id
            if key in {"REVISION", "HASHES", "SOURCES"}:
                constants[key] = ast.literal_eval(item.value)
    rev = constants["REVISION"]
    if rev != manifest["applicationRevision"]:
        raise RuntimeError("The archived engine and the fixture set do not match.")
    with TemporaryDirectory(prefix="archived-replay-check-") as tmp:
        work = Path(tmp)
        archive = work / "source.tar"
        subprocess.run(["git", "archive", "--format=tar", "-o", archive, rev, "src"],
                       cwd=ROOT, check=True)
        subprocess.run(["tar", "-xf", archive], cwd=work, check=True)
        for name in ("bgfx", "yoga"):
            (work / name).symlink_to(ROOT / name, target_is_directory=True)
        source = work / "src"
        for name, expected in constants["HASHES"].items():
            if hashlib.sha256((source / name).read_bytes()).hexdigest() != expected:
                raise RuntimeError("Historical parser does not match the pinned source")
        include = [source, TESTS, ROOT / "yoga/lib", ROOT / "include",
                   ROOT / "bgfx/bgfx/include", ROOT / "bgfx/bx/include",
                   ROOT / "cmake-build-debug/vcpkg_installed/arm64-osx/include"]
        # The historical keysound headers still transitively include SDL2.
        for base in (include[-1], Path("/opt/homebrew/include"),
                     Path.home() / "vcpkg/installed/arm64-osx/include", Path("/usr/local/include")):
            if (base / "SDL2/SDL.h").is_file():
                (work / "SDL2").symlink_to(base / "SDL2", target_is_directory=True)
                include.append(work)
                break
        else:
            raise RuntimeError("The archived engine requires local SDL2 headers.")
        subprocess.run(["cc", "-O1", "-c", source / "MinizBridge.c", "-o", "miniz.o"],
                       check=True, cwd=work)
        command = ["c++", "-std=c++23", "-O1", "-pthread", *["-I" + str(p) for p in include],
                   Path(__file__).resolve().with_suffix(".cc"),
                   *[source / path for path in constants["SOURCES"]], "miniz.o", "-lsqlite3"]
        if sys.platform == "darwin":
            command.extend(["-framework", "CoreFoundation"])
        subprocess.run(command + ["-o", "observe"], cwd=work, check=True)
        subprocess.run([work / "observe", FIXTURES], cwd=work, timeout=120, check=True)
    check_files()


if __name__ == "__main__":
    main()
