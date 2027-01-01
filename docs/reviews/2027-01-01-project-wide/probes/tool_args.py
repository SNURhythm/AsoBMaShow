"""Run only argument and example-file parsing from the audited revision."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[4]


def snippets(filename, ranges):
    lines = (ROOT / "scripts" / filename).read_text().splitlines()
    return "\n".join(line for start, end in ranges for line in lines[start - 1:end])


def parse(source, arguments, report, **extra):
    with tempfile.TemporaryDirectory() as empty:
        prefix = 'set -eu\nROOT_DIR="$HOME"\nANDROID_DIR="$HOME/android"\nIOS_DIR="$HOME/ios"\n'
        result = subprocess.run(
            ["/bin/bash", "-c", prefix + source + "\n" + report, "parse", *arguments],
            cwd=empty, capture_output=True, text=True,
            env={"HOME": empty, "PATH": "/bin:/usr/bin", **extra},
        )
        print(result.returncode, (result.stdout + result.stderr).strip().splitlines()[-1])


for platform, ranges in (
    ("android", [(4, 4), (9, 27), (76, 182), (191, 200), (309, 319), (680, 689)]),
    ("ios", [(6, 13), (48, 104), (207, 209)]),
):
    filename = platform + "_firebase_deploy"
    parser = snippets(filename + ".sh", ranges)
    options = ["--groups", "qa", "--testers", "fixture@example.invalid", "--build-number", "42"]
    if platform == "android":
        options += ["--firebase-cli", "/fixture/firebase"]
    print(platform, "explicit options alone, then with the example file")
    report = ('echo "groups=$FIREBASE_APP_DISTRIBUTION_GROUPS testers=$FIREBASE_APP_DISTRIBUTION_TESTERS '
              'number=$GITHUB_RUN_NUMBER cli=${FIREBASE_CLI_BIN:-n/a}"')
    parse(parser, options, report)
    parse(parser, options + ["--env-file", ROOT / "scripts" / (filename + ".env.example")], report)
    print(platform, "missing option value before build-only")
    parse(parser, ["--env-file", "--build-only"], 'echo "build_only=$BUILD_ONLY"')

print("Play exported version code alone, then with the example file")
play = snippets("android_play_deploy.sh", [(4, 4), (8, 41)])
validation = snippets("android_play_deploy.sh", [(43, 69)])
for files in ('', f'ENV_FILES=("{ROOT}/scripts/android_firebase_deploy.env.example")\n'):
    parse(play + "\n" + files + validation, [], 'echo "code=$play_version_code"', ANDROID_VERSION_CODE="123")
