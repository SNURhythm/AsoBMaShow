#!/usr/bin/env python3
"""Verify exact portable artifacts for one or more gameplay skin shaders."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path
from typing import NoReturn


# Preserve the existing pinned gameplay manifest's explicit backend set.
MANIFEST_BACKENDS = ("metal", "spirv", "essl", "dx11")
KNOWN_BACKENDS = (*MANIFEST_BACKENDS, "glsl")
PINNED_BEATORAJA_COMMIT = "ad42f56c4658e968f93b24bf23440fe51cb9878e"
GIT_EXECUTABLE_ENV = "ASOBMASHOW_GIT_EXECUTABLE"


def fail(message: str) -> NoReturn:
    print(f"skin shader verification failed: {message}", file=sys.stderr)
    raise SystemExit(1)


def digest(path: Path) -> dict[str, object]:
    data = path.read_bytes()
    return {"bytes": len(data), "sha256": hashlib.sha256(data).hexdigest()}


def require_file(root: Path, relative: str) -> Path:
    path = root / relative
    if not path.is_file():
        fail(f"missing required file: {relative}")
    if path.stat().st_size == 0:
        fail(f"required file is empty: {relative}")
    return path


def resolve_git_executable() -> str:
    configured = os.environ.get(GIT_EXECUTABLE_ENV, "").strip()
    if configured:
        path = Path(configured).expanduser()
        if not path.is_absolute() or not path.is_file():
            fail(f"configured Git executable is unavailable: {configured}")
        if os.name != "nt" and not os.access(path, os.X_OK):
            fail(f"configured Git executable is unavailable: {configured}")
        return str(path)
    discovered = shutil.which("git")
    if discovered is None:
        fail(f"Git executable is unavailable; set {GIT_EXECUTABLE_ENV}")
    return discovered


def changed_shader_paths(root: Path) -> set[str]:
    if not (root / ".git").exists() and not any(
        parent.joinpath(".git").exists() for parent in root.parents
    ):
        return set()
    git_executable = resolve_git_executable()
    commands = (
        [git_executable, "diff", "--name-only", "--", "shader_src", "shaders"],
        [
            git_executable,
            "diff",
            "--cached",
            "--name-only",
            "--",
            "shader_src",
            "shaders",
        ],
        [
            git_executable,
            "ls-files",
            "--others",
            "--exclude-standard",
            "--",
            "shader_src",
            "shaders",
        ],
    )
    result: set[str] = set()
    for command in commands:
        try:
            completed = subprocess.run(
                command, cwd=root, text=True, capture_output=True, check=False
            )
        except OSError as error:
            fail(f"could not run Git executable {git_executable}: {error}")
        if completed.returncode != 0:
            fail(f"could not inspect shader-tree changes: {completed.stderr.strip()}")
        result.update(line for line in completed.stdout.splitlines() if line)
    return result


def manifest_data(
    shaders: tuple[str, ...],
    sources: dict[str, dict[str, object]],
    outputs: dict[str, dict[str, object]],
) -> dict[str, object]:
    return {
        "format": 2,
        "shaders": list(shaders),
        "beatoraja_reference": {
            "commit": PINNED_BEATORAJA_COMMIT,
            "paths": [
                "src/bms/player/beatoraja/skin/Skin.java",
                "src/bms/player/beatoraja/skin/SkinObject.java",
                "src/bms/player/beatoraja/skin/SkinText.java",
                "src/bms/player/beatoraja/skin/StretchType.java",
                "src/glsl/bilinear.frag",
            ],
            "compatibility_notes": [
                "Blend ID 3 uses the documented source-minus-destination state; the pinned renderer restores ADD before the current sprite and is treated as an upstream state-order bug.",
                "Nearest, hardware-linear, and alpha-preserving Beatoraja bilinear sampling are isolated per command with clamp-to-edge instead of mutating a shared texture filter.",
                "Scalable and bitmap glyph runs inherit the last successfully submitted compatibility draw blend; image fonts use their image blend.",
                "Destination rotation and clip geometry are consumed after command lowering and are not applied a second time by the backend.",
            ],
        },
        "sources": sources,
        "outputs": outputs,
    }


def parse_arguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=Path.cwd())
    selection = parser.add_mutually_exclusive_group(required=True)
    selection.add_argument("--shader", action="append")
    selection.add_argument("--all-gameplay-programs", action="store_true")
    parser.add_argument(
        "--require-backends",
        default=",".join(MANIFEST_BACKENDS),
        help="comma-separated backend directories",
    )
    manifest = parser.add_mutually_exclusive_group()
    manifest.add_argument("--write-manifest", type=Path)
    manifest.add_argument("--manifest", type=Path)
    parser.add_argument("--changed-path", action="append", default=[])
    parser.add_argument(
        "--allow-other-shader-changes",
        action="store_true",
        help="permit shader-tree changes outside the named skin shaders",
    )
    return parser.parse_args()


def main() -> int:
    arguments = parse_arguments()
    root = arguments.root.resolve()
    programs = {}
    for line in Path(__file__).with_name("skin_shader_programs.txt").read_text(encoding="utf-8").splitlines():
        vertex, fragment = line.split()
        programs[fragment.removeprefix("fs_")] = (vertex, fragment)
    if not programs:
        fail("gameplay shader program list is empty")
    shaders = tuple(programs) if arguments.all_gameplay_programs else tuple(dict.fromkeys(arguments.shader))
    backends = tuple(
        backend.strip()
        for backend in arguments.require_backends.split(",")
        if backend.strip()
    )
    if not backends:
        fail("at least one backend is required")
    unknown = sorted(set(backends) - set(KNOWN_BACKENDS))
    if unknown:
        fail(f"unknown backend(s): {', '.join(unknown)}")

    stages = tuple(dict.fromkeys(
        stage for shader in shaders
        for stage in programs.get(shader, (f"vs_{shader}", f"fs_{shader}"))
    ))
    source_paths = tuple(f"shader_src/{stage}.sc" for stage in stages)
    output_paths = tuple(f"shaders/{backend}/{stage}.bin" for backend in backends for stage in stages)
    sources = {relative: digest(require_file(root, relative)) for relative in source_paths}
    outputs = {relative: digest(require_file(root, relative)) for relative in output_paths}

    allowed_changes = set(source_paths)
    allowed_changes.update(
        f"shaders/{backend}/{stage}.bin" for backend in KNOWN_BACKENDS for stage in stages
    )
    # Explicit paths are additive evidence for fixtures/CI; they must never
    # suppress inspection of the real worktree when one is available.
    actual_changes = set(arguments.changed_path)
    actual_changes.update(changed_shader_paths(root))
    unexpected = sorted(actual_changes - allowed_changes)
    if unexpected and not arguments.allow_other_shader_changes:
        fail("unexpected shader-tree change: " + ", ".join(unexpected))

    current = manifest_data(shaders, sources, outputs)
    if arguments.write_manifest is not None:
        path = arguments.write_manifest
        if not path.is_absolute():
            path = root / path
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(
            json.dumps(current, indent=2, sort_keys=True) + "\n", encoding="utf-8"
        )

    if arguments.manifest is not None:
        path = arguments.manifest
        if not path.is_absolute():
            path = root / path
        if not path.is_file():
            fail(f"manifest is missing: {path}")
        try:
            recorded = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            fail(f"manifest could not be read: {error}")
        if recorded != current:
            fail("manifest hashes or metadata do not match current shader outputs")

    for relative in output_paths:
        print(f"verified {relative} ({outputs[relative]['bytes']} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
