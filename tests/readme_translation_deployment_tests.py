"""The Swift translation archive must run on the C++ caller's macOS target."""
import re
import subprocess
import sys


def versions(path):
    commands = subprocess.check_output(["xcrun", "otool", "-l", path], text=True)
    matches = re.findall(r"(?:^\s*minos|cmd LC_VERSION_MIN_MACOSX\s+cmdsize \d+\s+version)\s+([0-9.]+)",
                         commands, re.MULTILINE)
    if not matches:
        raise RuntimeError(f"No macOS minimum version found in {path}")
    return [tuple(map(int, (version + ".0.0").split(".")[:3])) for version in matches]


if __name__ == "__main__":
    cpp = min(versions(sys.argv[1]))
    swift = max(versions(sys.argv[2]))
    print(f"C++ minimum {cpp}, highest Swift object minimum {swift}")
    if swift > cpp:
        sys.exit("Swift translation requires a newer macOS than its C++ caller")
