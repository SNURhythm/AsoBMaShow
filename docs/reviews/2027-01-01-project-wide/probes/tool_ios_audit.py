"""Exercise only the unsigned iOS audit fixture, with a diagnostic-tool failure."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import plistlib
import runpy

ROOT = Path(__file__).resolve().parents[4]
test = runpy.run_path(str(ROOT / "tests/ios_artifact_audit_tests.py"))["IOSArtifactAuditTests"]()
with TemporaryDirectory() as directory:
    work = Path(directory)
    os.environ.clear()
    os.environ.update(PATH="/usr/bin:/bin:/usr/sbin:/sbin", HOME=directory, TMPDIR=directory)
    app = test.make_app(work)
    assert not (app / "shaders/metal/fs_skin_distance_field.bin").exists()

    def check(label):
        result = test.run_audit(app)
        print(label, result.returncode, result.stdout.strip().splitlines()[-1:] or result.stderr.strip())

    check("only the four fixture shaders")
    info = app / "Info.plist"
    original = info.read_bytes()
    values = plistlib.loads(original)
    del values["CFBundleVersion"]
    info.write_bytes(plistlib.dumps(values))
    check("without CFBundleVersion")
    info.write_bytes(original)
    tool = work / "otool"
    tool.write_text("""#!/bin/sh
if [ "$1" = "-L" ]; then
    echo failed >> "$HOME/attempts"
    exit 17
fi
exec /usr/bin/otool "$@"
""")
    tool.chmod(0o755)
    os.environ["PATH"] = directory + os.pathsep + os.environ["PATH"]
    check("otool -L exits 17")
    assert (work / "attempts").read_text().strip() == "failed"
