#!/usr/bin/env python3
"""Integration coverage for the incremental CMake build-identity refresh."""

from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
BUILD_IDENTITY_MODULE = ROOT / "cmake" / "BuildIdentity.cmake"


class BuildIdentityRefreshTests(unittest.TestCase):
    def run_command(
        self, *command: str, cwd: Path
    ) -> subprocess.CompletedProcess[str]:
        completed = subprocess.run(
            command,
            cwd=cwd,
            text=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
        )
        if completed.returncode != 0:
            self.fail(
                "command failed: "
                + " ".join(command)
                + "\nstdout:\n"
                + completed.stdout
                + "\nstderr:\n"
                + completed.stderr
            )
        return completed

    @unittest.skipUnless(shutil.which("cmake") and shutil.which("ninja"), "CMake and Ninja required")
    def test_desktop_assets_follow_edits_without_relink_and_install_with_shaders(self):
        rules = (ROOT / "CMakeLists.txt").read_text().split("# Assets\n", 1)[1].split("# Subdirectories", 1)[0]
        for macos in ("ON", "OFF"):
            with self.subTest(macos=macos), tempfile.TemporaryDirectory() as temporary:
                fixture = Path(temporary)
                (fixture / "CMakeLists.txt").write_text(
                    "cmake_minimum_required(VERSION 3.22)\n"
                    "project(resources LANGUAGES CXX)\n"
                    "add_executable(main main.cpp)\n"
                    f"set(PLATFORM_MACOS {macos})\n" + rules)
                (fixture / "main.cpp").write_text("int main() {}\n")
                script = ROOT / "cmake/SyncDesktopAssets.cmake"
                (fixture / "cmake").mkdir()
                shutil.copy(script, fixture / "cmake")
                assets = fixture / "assets"
                assets.mkdir()
                (assets / "stable").write_text("same")
                (assets / "edit").write_text("initial")
                (assets / "delete").write_text("remove me")
                (assets / "rename").write_text("moved")
                for backend in ("metal", "glsl"):
                    folder = fixture / "shaders" / backend
                    folder.mkdir(parents=True)
                    (folder / "fs_simple.bin").write_bytes(backend.encode())
                self.run_command("cmake", "-G", "Ninja", "-S", ".", "-B", "build", cwd=fixture)

                def build():
                    self.run_command("cmake", "--build", "build", "--target", "main", "-j", "6", cwd=fixture)

                build()
                binary = fixture / "build/main"
                if not binary.exists():
                    binary = binary.with_suffix(".exe")
                staged = fixture / "build/assets"
                (staged / "local").write_text("unmanaged")
                timestamps = (binary.stat().st_mtime_ns, (staged / "stable").stat().st_mtime_ns)
                (assets / "edit").write_text("changed")
                (assets / "delete").unlink()
                (assets / "rename").rename(assets / "new name")
                (assets / "folder").mkdir()
                (assets / "folder/added").write_text("new")
                build()
                self.assertEqual(timestamps, (binary.stat().st_mtime_ns, (staged / "stable").stat().st_mtime_ns))
                self.assertEqual("unmanaged", (staged / "local").read_text())
                def files(folder):
                    return {item.relative_to(folder): item.read_bytes() for item in folder.rglob("*")
                            if item.is_file() and item.name != "local"}
                self.assertEqual(files(assets), files(staged))
                self.run_command("cmake", "--install", "build", "--prefix", str(fixture / "installed"), cwd=fixture)
                installed = fixture / "installed/bin"
                self.assertEqual(files(assets), files(installed / "assets"))
                self.assertEqual(b"metal", (installed / "shaders/metal/fs_simple.bin").read_bytes())
                self.assertEqual(macos == "OFF", (installed / "shaders/glsl/fs_simple.bin").exists())

    @unittest.skipUnless(shutil.which("cmake") and shutil.which("git") and shutil.which("ninja"),
                         "CMake, Git and Ninja are required")
    def test_incremental_build_refreshes_dirty_source_identity(self) -> None:
        """A source edit makes the next build embed dirty state without a clean rebuild."""
        with tempfile.TemporaryDirectory() as temporary:
            fixture = Path(temporary) / "fixture"
            fixture.mkdir()
            module_path = BUILD_IDENTITY_MODULE.as_posix()
            (fixture / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.22)\n"
                "project(build_identity_fixture LANGUAGES CXX)\n"
                f'include("{module_path}")\n'
                "add_executable(identity main.cpp)\n"
                "asobmashow_configure_build_identity_refresh(identity "
                '"${CMAKE_SOURCE_DIR}")\n',
                encoding="utf-8",
            )
            (fixture / "main.cpp").write_text(
                '#include "BuildIdentityConfig.h"\n'
                "#include <iostream>\n"
                'int main() { std::cout << ASOBMASHOW_BUILD_COMMIT << " " << ASOBMASHOW_SOURCE_CLEAN; }\n',
                encoding="utf-8",
            )
            (fixture / "tracked.txt").write_text("initial\n", encoding="utf-8")
            self.run_command("git", "init", "-q", cwd=fixture)
            self.run_command(
                "git", "config", "user.email", "fixture@example.invalid", cwd=fixture
            )
            self.run_command(
                "git", "config", "user.name", "Build Identity Fixture", cwd=fixture
            )
            self.run_command("git", "add", ".", cwd=fixture)
            self.run_command("git", "commit", "-qm", "initial", cwd=fixture)

            build = Path(temporary) / "build"
            self.run_command(
                "cmake", "-G", "Ninja",
                "-S",
                str(fixture),
                "-B",
                str(build),
                "-DCMAKE_BUILD_TYPE=Debug",
                cwd=fixture,
            )
            def check_identity(clean):
                head = self.run_command("git", "rev-parse", "HEAD", cwd=fixture).stdout.strip()
                self.run_command("cmake", "--build", str(build), "-j", "6", cwd=fixture)
                binary = build / ("identity.exe" if (build / "identity.exe").exists() else "identity")
                actual = self.run_command(str(binary), cwd=fixture)
                self.assertEqual(f"{head} {clean}", actual.stdout)

            check_identity(1)
            (fixture / "tracked.txt").write_text("modified\n", encoding="utf-8")
            check_identity(0)
            self.run_command("git", "commit", "-qam", "record edit", cwd=fixture)
            check_identity(1)
            self.run_command("git", "commit", "-q", "--allow-empty", "-m", "new commit", cwd=fixture)
            check_identity(1)
            # Ninja still invokes the metadata refresh, but its unchanged header
            # must leave both the object and executable untouched.
            outputs = [path for path in build.rglob("*")
                       if path.name in ("main.cpp.o", "main.cpp.obj", "identity", "identity.exe")]
            self.assertEqual(len(outputs), 2)
            mtimes = [path.stat().st_mtime_ns for path in outputs]
            check_identity(1)
            self.assertEqual(mtimes, [path.stat().st_mtime_ns for path in outputs])


if __name__ == "__main__":
    unittest.main()
