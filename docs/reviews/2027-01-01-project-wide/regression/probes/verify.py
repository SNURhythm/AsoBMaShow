"""Replay the review observations at the audited revision, in sequence."""
import argparse
from pathlib import Path
import re
import subprocess
import sys


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
DOC = HERE / "observations.md"


def cases():
    headings = r"^## \[(\w+)\.py\]\(\1\.py\)\n\n```text\n(.*?)\n```$"
    found = {}
    for name, body in re.findall(headings, DOC.read_text(), flags=re.MULTILINE | re.DOTALL):
        if name in found or not body.strip():
            raise ValueError(f"Duplicate or empty observation for {name}")
        found[name] = body.splitlines()
    files = {p.stem for p in HERE.glob("*.py")} - {"verify", "review_probe"}
    if not files or found.keys() != files:
        raise ValueError(f"Script / observation mismatch {sorted(files ^ found.keys())}")
    return found


def compare(program, values):
    process = subprocess.run([sys.executable, "-B", HERE / f"{program}.py"], cwd=ROOT,
                             capture_output=True, text=True, timeout=300)
    if process.returncode:
        print(process.stderr[-2500:], file=sys.stderr)
        raise RuntimeError(f"{program} exited with status {process.returncode}")
    offset = 0
    for value in values:
        position = process.stdout.find(value, offset)
        if position < 0:
            print(process.stdout[offset:offset + 500], file=sys.stderr)
            raise ValueError(f"{program} differs from the recorded observation {value!r}")
        offset = position + len(value)


def main():
    expected = cases()
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("names", nargs="*", help="Optional script names, without .py")
    args = parser.parse_args()
    programs = args.names or list(expected)
    for name in programs:
        if name not in expected:
            parser.error(f"Unknown observation {name}")
    for index, name in enumerate(programs, 1):
        print(f"[{index}/{len(programs)}] {name}", flush=True)
        compare(name, expected[name])
    print(f"Matched {sum(len(expected[k]) for k in programs)} observations in {len(programs)} programs.")


if __name__ == "__main__":
    main()
