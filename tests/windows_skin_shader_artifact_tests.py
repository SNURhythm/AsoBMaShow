import os
import runpy
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock


ROOT = Path(__file__).resolve().parents[1]
VERIFY_SHADER_OUTPUTS = ROOT / "scripts/verify_skin_shader_outputs.py"


class WindowsSkinShaderArtifactTests(unittest.TestCase):
    def test_desktop_renderer_fallbacks_ship_all_shader_stages(self):
        sources = ROOT / "shader_src"
        for backend in ("dx11", "spirv", "glsl"):
            for source in sources.rglob("[fv]s_*.sc"):
                if source.name.endswith("def.sc"):
                    continue
                path = ROOT / "shaders" / backend / source.relative_to(sources).with_suffix(".bin")
                with self.subTest(shader=path):
                    data = path.read_bytes()
                    self.assertGreater(len(data), 16)
                    self.assertEqual(data[:3], b"VSH" if source.name.startswith("vs_") else b"FSH")
                    if backend == "glsl":
                        self.assertIn(b"#version 430", data)
                        self.assertNotIn(b"(-1.0/0.0)", data)

    def test_incremental_compilation_tracks_varying_nested_includes_and_options(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            root = Path(temporary_directory)
            source = root / "shader_src"
            source.mkdir()
            script = source / "make.py"
            shutil.copy(ROOT / "shader_src/make.py", script)
            (source / "vs_artwork_glow.sc").write_text('#include <bgfx_shader.sh>\n')
            (source / "fs_simple.sc").write_text('#include "bgfx_shader.sh"\n')
            (source / "bgfx_shader.sh").write_text('#include "nested.sh"\n')
            for name in ("artwork_glow_varying.def.sc", "varying.def.sc", "nested.sh"):
                (source / name).touch()
            for item in source.iterdir():
                os.utime(item, (1000, 1000))
            calls = []

            def compile_shader(args):
                output = Path(args[args.index("-o") + 1])
                calls.append(output.stem)
                output.write_bytes(b"#version 310 es")
                return subprocess.CompletedProcess(args, 0)

            old_cwd = Path.cwd()
            try:
                os.chdir(source)
                with mock.patch.dict(os.environ, {"SHADERC": "fixture"}), \
                        mock.patch("subprocess.run", side_effect=compile_shader):
                    build = runpy.run_path(str(script))["compile_all_shaders"]
                    build()
                    self.assertEqual({"fs_simple", "vs_artwork_glow"}, set(calls))
                    calls.clear()
                    build()
                    self.assertFalse(calls)
                    for changed, expected in (
                        ("artwork_glow_varying.def.sc", {"vs_artwork_glow"}),
                        ("varying.def.sc", {"fs_simple"}),
                        ("nested.sh", {"fs_simple", "vs_artwork_glow"}),
                        ("make.py", {"fs_simple", "vs_artwork_glow"}),
                    ):
                        for binary in (root / "shaders").rglob("*.bin"):
                            os.utime(binary, (1001, 1001))
                        os.utime(changed, (1002, 1002))
                        build()
                        self.assertEqual(expected, set(calls), changed)
                        os.utime(changed, (1000, 1000))
                        calls.clear()
            finally:
                os.chdir(old_cwd)

    def test_dx11_gameplay_skin_shaders_are_packaged(self):
        for shader in ("skin_quad", "skin_yuvrgb"):
            with self.subTest(shader=shader):
                with tempfile.TemporaryDirectory() as temporary_directory:
                    isolated_root = Path(temporary_directory)
                    for relative in (
                        Path("shader_src") / f"vs_{shader}.sc",
                        Path("shader_src") / f"fs_{shader}.sc",
                        Path("shaders") / "dx11" / f"vs_{shader}.bin",
                        Path("shaders") / "dx11" / f"fs_{shader}.bin",
                    ):
                        destination = isolated_root / relative
                        destination.parent.mkdir(parents=True, exist_ok=True)
                        if (ROOT / relative).is_file():
                            shutil.copy2(ROOT / relative, destination)

                    result = subprocess.run(
                        [
                            sys.executable,
                            str(VERIFY_SHADER_OUTPUTS),
                            "--root",
                            str(isolated_root),
                            "--shader",
                            shader,
                            "--require-backends",
                            "dx11",
                        ],
                        text=True,
                        capture_output=True,
                        check=False,
                    )

                self.assertEqual(0, result.returncode, result.stderr)

    def test_shared_vertices_and_extra_skin_fragments_are_required_on_every_backend(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            files = ("vs_skin_quad", "fs_skin_quad", "fs_skin_distance_field",
                     "vs_skin_yuvrgb", "fs_skin_yuvrgb", "fs_skin_video_nv12")
            backends = ("metal", "spirv", "essl", "dx11", "glsl")
            (root / "shader_src").mkdir()
            for stem in files:
                (root / f"shader_src/{stem}.sc").write_bytes(b"source")
            for backend in backends:
                folder = root / "shaders" / backend
                folder.mkdir(parents=True)
                for stem in files:
                    (folder / f"{stem}.bin").write_bytes(b"shader")
            def check():
                return subprocess.run([sys.executable, str(VERIFY_SHADER_OUTPUTS), "--root", directory,
                                       "--all-gameplay-programs", "--require-backends", ",".join(backends)],
                                      text=True, capture_output=True)
            result = check()
            self.assertEqual(0, result.returncode, result.stderr)
            for backend in backends:
                for stem in ("fs_skin_distance_field", "fs_skin_video_nv12"):
                    artifact = root / "shaders" / backend / f"{stem}.bin"
                    with self.subTest(backend=backend, stem=stem):
                        artifact.unlink()
                        self.assertIn("missing required file", check().stderr)
                        artifact.touch()
                        self.assertIn("required file is empty", check().stderr)
                        artifact.write_bytes(b"shader")

    def test_configured_git_executable_is_used_for_worktree_inspection(self):
        git_executable = shutil.which("git")
        self.assertIsNotNone(git_executable, "Git is required for this contract")
        with tempfile.TemporaryDirectory() as temporary_directory:
            isolated_root = Path(temporary_directory)
            for relative in (
                Path("shader_src/vs_skin_quad.sc"),
                Path("shader_src/fs_skin_quad.sc"),
                Path("shaders/dx11/vs_skin_quad.bin"),
                Path("shaders/dx11/fs_skin_quad.bin"),
            ):
                destination = isolated_root / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / relative, destination)
            subprocess.run(
                [git_executable, "init", "-q"], cwd=isolated_root, check=True
            )
            environment = os.environ.copy()
            environment["ASOBMASHOW_GIT_EXECUTABLE"] = git_executable
            environment["PATH"] = ""

            result = subprocess.run(
                [
                    sys.executable,
                    str(VERIFY_SHADER_OUTPUTS),
                    "--root",
                    str(isolated_root),
                    "--shader",
                    "skin_quad",
                    "--require-backends",
                    "dx11",
                ],
                env=environment,
                text=True,
                capture_output=True,
                check=False,
            )

        self.assertEqual(0, result.returncode, result.stderr)

    def test_unavailable_configured_git_executable_fails_clearly(self):
        with tempfile.TemporaryDirectory() as temporary_directory:
            isolated_root = Path(temporary_directory)
            (isolated_root / ".git").mkdir()
            for relative in (
                Path("shader_src/vs_skin_quad.sc"),
                Path("shader_src/fs_skin_quad.sc"),
                Path("shaders/dx11/vs_skin_quad.bin"),
                Path("shaders/dx11/fs_skin_quad.bin"),
            ):
                destination = isolated_root / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(ROOT / relative, destination)
            unavailable = isolated_root / "missing" / "git.exe"
            environment = os.environ.copy()
            environment["ASOBMASHOW_GIT_EXECUTABLE"] = str(unavailable)

            result = subprocess.run(
                [
                    sys.executable,
                    str(VERIFY_SHADER_OUTPUTS),
                    "--root",
                    str(isolated_root),
                    "--shader",
                    "skin_quad",
                    "--require-backends",
                    "dx11",
                ],
                env=environment,
                text=True,
                capture_output=True,
                check=False,
            )

        self.assertNotEqual(0, result.returncode)
        self.assertIn("configured Git executable is unavailable", result.stderr)


if __name__ == "__main__":
    unittest.main()
