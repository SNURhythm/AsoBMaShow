"""Read desktop flags and preprocess the actual test without running its null callback."""
from pathlib import Path
import json
import re
import subprocess

ROOT = Path(__file__).resolve().parents[4]
commands = json.loads((ROOT / "cmake-build-debug/compile_commands.json").read_text())
affected = {}
for command in commands:
    path = Path(command["file"])
    if path.parent != ROOT / "tests" or path.suffix != ".cpp" or "-UNDEBUG" in command["command"]:
        continue
    count = len(re.findall(r"\bassert\s*\(", path.read_text()))
    if count:
        affected[path.name] = count
print(affected, "assert sites:", sum(affected.values()))
for flag in ("-UNDEBUG", "-DNDEBUG"):
    text = subprocess.check_output(["c++", "-Isrc", "-Iinclude", "-std=c++23", flag,
                                    "-E", "-P", "tests/preview_stream_player_tests.cpp"],
                                   cwd=ROOT, text=True)
    print(flag, "start helper")
    print(text[text.index("void start(audio::PreviewStreamPlayer"):text.index("bool all(const std::vector<short>")])
    print("pump remains:", "const auto stereo = backend->pump(128);" in text)
