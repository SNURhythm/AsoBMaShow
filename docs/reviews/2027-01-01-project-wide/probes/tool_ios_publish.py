"""Inject local copy and validation failures into utf8proc output publication."""
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch
import sys

ROOT = Path(__file__).resolve().parents[4]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "scripts"))
import ios_utf8proc as module


for phase in ("copy", "validation"):
    with TemporaryDirectory() as directory:
        cache, output = Path(directory) / "cache", Path(directory) / "output"
        library = Path("lib/libutf8proc.xcframework/version")
        header = Path("include/utf8proc.h")
        for root, version in ((cache, "new"), (output, "old")):
            for path in (library, header):
                (root / path).parent.mkdir(parents=True, exist_ok=True)
                (root / path).write_text(version)
        errors = [module.ArtifactError("different version"), module.ArtifactError("late error")]
        with patch.object(module, "verify_artifacts", side_effect=errors), \
             patch.object(module.shutil, "copytree", wraps=module.shutil.copytree) as copy:
            if phase == "copy":
                copy.side_effect = OSError("no space")
            try:
                module.publish_output(cache, output, Path(directory) / "license", "demo", {})
            except (OSError, module.ArtifactError) as error:
                print(phase, error, "framework", (output / library).read_text()
                      if (output / library).exists() else "missing", "header", (output / header).read_text())
