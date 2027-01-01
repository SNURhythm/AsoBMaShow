"""Cross-check the audit ledger against the original findings, matrix and local Git history."""
from collections import Counter
import csv
from pathlib import Path
import re
import subprocess


HERE = Path(__file__).resolve().parent
REVIEW = HERE.parent
ROOT = REVIEW.parents[2]
REVIEWED_SOURCE = "https://github.com/SNURhythm/AsoBMaShow/blob/42fcd7d5a2153332db3530b5795855257c5d7133/"


def rows(path):
    result = {}
    with path.open(encoding="utf-8-sig", newline="") as source:
        for row in csv.DictReader(source):
            key = row["번호"]
            if not re.fullmatch(r"[A-Z]\d\d", key) or key in result:
                raise ValueError(f"{path.name} has an invalid or duplicate ID {key!r}")
            result[key] = row
    return result


def changes(refs):
    if not refs or any(not re.fullmatch(r"[0-9a-f]{8}", ref) for ref in refs):
        raise ValueError("Expected the eight-digit commit IDs recorded in the ledger")
    history = subprocess.check_output(
        ["git", "log", "--no-walk", "--name-only", "--format=%x1e%H%x09%s", *sorted(refs), "--"],
        cwd=ROOT, text=True)
    result = {}
    for block in history.split("\x1e")[1:]:
        header, *paths = block.splitlines()
        revision, subject = header.split("\t", 1)
        ids = set(re.findall(r"\b[A-Z]\d\d\b", subject))
        for prefix, start, other, end in re.findall(r"\b([A-Z])(\d\d)[–-]([A-Z]?)(\d\d)\b", subject):
            if not other or other == prefix:
                ids.update(f"{prefix}{n:02d}" for n in range(int(start), int(end) + 1))
        result[revision[:8]] = ids, set(filter(None, paths))
    if result.keys() != refs:
        raise ValueError("Could not resolve every referenced commit")
    return result


def check_evidence(issue, lines):
    key, row = issue["번호"], issue["문서 행"]
    if not row.isdecimal() or not 1 <= int(row) <= len(lines):
        raise ValueError(f"{key} points outside the original report")
    index = int(row) - 1
    anchor = next((lines[i] for i in range(index - 1, -1, -1) if lines[i].strip()), "")
    heading = "## " + " · ".join(issue[name] for name in ("번호", "우선순위", "근거", "현상"))
    if anchor != f'<a name="{key.lower()}"></a>' or lines[index].replace("`", "") != heading:
        raise ValueError(f"{key} does not match the heading on line {row}")

    # The next entry may cite the same file at a different line.
    path, _, number = issue["대표 코드 위치"].rpartition(":")
    if not path or not number.isdecimal():
        raise ValueError(f"{key} lacks a source path and line number")
    relative = "../" * len((REVIEW / issue["검토 문서"]).parent.relative_to(ROOT).parts)
    targets = (f"]({relative}{path}#L{number})", f"]({REVIEWED_SOURCE}{path}#L{number})")
    for i in range(index + 1, len(lines)):
        line = lines[i]
        if line.startswith('<a name="') or line.startswith("## "):
            break
        if any(target in line for target in targets):
            return
    raise ValueError(f"{key} lacks the cited source location in its own section")


def verify():
    original = rows(REVIEW / "findings.csv")
    matrix = rows(REVIEW / "compatibility/matrix.csv")
    status = rows(HERE / "status.csv")
    if len(original) != 556 or original.keys() != matrix.keys() or original.keys() != status.keys():
        raise ValueError("The three CSV files must identify the same 556 findings")
    histories = changes({ref for row in status.values() for ref in row["연결된 커밋"].split()})
    reports = {name: (REVIEW / name).read_text().splitlines()
               for name in {r["검토 문서"] for r in original.values()}}
    tests = set()
    for key, row in status.items():
        issue, risk = original[key], matrix[key]
        report = issue["검토 문서"]
        check_evidence(issue, reports[report])
        if not (issue["분야"] == row["분야"] == risk["분야"] and
                issue["우선순위"] == row["우선순위"] == risk["기존 우선순위"] and
                issue["현상"] == row["원래 현상"] == risk["기존 문제"] and
                risk["호환 분류"] == row["구버전 자료와의 관계"] and
                row["원래 분석"] == f"../{report}#{key.lower()}"):
            raise ValueError(f"{key} differs from the finding, compatibility matrix or report")
        refs = row["연결된 커밋"].split()
        if len(refs) != len(set(refs)) or any(key not in histories[ref][0] for ref in refs):
            raise ValueError(f"{key} has a duplicate or unrelated commit")
        paths = set().union(*(histories[ref][1] for ref in refs))
        android_tests = ("android/app/src/test/", "android/app/src/androidTest/")
        product = {p for p in paths
                   if not p.startswith(("docs/", "tests/", "scripts/tests/", *android_tests))}
        # T09 fixes a pre-deployment gate invoked from the Android Play workflow.
        if key == "T09" and "tests/android_native_libraries_tests.py" in paths:
            workflow = (ROOT / ".github/workflows/android-play-deploy.yml").read_text()
            if "android_native_libraries_tests.py" in workflow:
                product.add("tests/android_native_libraries_tests.py")
        if not product:
            raise ValueError(f"{key} lacks an implementation change")
        prefixes = ("tests/", "scripts/tests/", "scripts/check_", *android_tests)
        expected = {p for p in paths if p.startswith(prefixes) or "/tests/" in p}
        if not expected or sorted(expected) != row["같은 커밋에서 수정한 테스트 파일"].split():
            raise ValueError(f"{key} has an incomplete test file list")
        tests.update(expected)
    missing = sorted(p for p in tests if not (ROOT / p).is_file())
    if missing:
        raise ValueError(f"Missing test files: {missing}")
    counts = Counter(row["우선순위"] for row in status.values())
    print(f"{len(status)} findings {dict(sorted(counts.items()))}, "
          f"{len(histories)} commits, {len(tests)} test files")


if __name__ == "__main__":
    verify()
