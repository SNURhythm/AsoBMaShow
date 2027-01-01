"""Exercise dependency tool failures on synthetic Apple bundles."""

import os
import plistlib
import shutil
from unittest import mock


def check_dependency_inspection(test, app, executable, frameworks):
    tools = app.parent / "tools"
    tools.mkdir()
    otool = tools / "otool"
    otool.write_text("""#!/bin/sh
if [ "$1" = "-L" ] && [ "$2" = "$AUDIT_FIXTURE_TARGET" ]; then
    case "$AUDIT_FIXTURE_OUTPUT" in
      none) exit 17 ;;
      partial) printf '%s:\\n\\t/usr/lib/libSystem.B.dylib\\n' "$2"; exit 17 ;;
      empty) printf '%s:\\n' "$2"; exit 0 ;;
    esac
fi
exec "$REAL_OTOOL" "$@"
""")
    otool.chmod(0o755)
    overrides = {"PATH": f"{tools}:{os.environ['PATH']}", "REAL_OTOOL": shutil.which("otool"),
                 "AUDIT_FIXTURE_TARGET": str(executable.resolve()), "AUDIT_FIXTURE_OUTPUT": "empty"}
    with mock.patch.dict(os.environ, overrides):
        result = test.run_audit(app)
        test.assertEqual(0, result.returncode, result.stderr)
        framework = frameworks / "Embedded.framework"
        framework.mkdir(parents=True)
        embedded = framework / "Embedded"
        shutil.copy2(executable, embedded)
        (framework / "Info.plist").write_bytes(plistlib.dumps({"CFBundleExecutable": "Embedded"}))
        for target in (executable, embedded):
            for output in ("none", "partial"):
                with test.subTest(target=target.name, output=output):
                    os.environ["AUDIT_FIXTURE_TARGET"] = str(target.resolve())
                    os.environ["AUDIT_FIXTURE_OUTPUT"] = output
                    result = test.run_audit(app)
                    test.assertNotEqual(0, result.returncode)
                    test.assertIn("unable to inspect dependencies", result.stderr)
                    test.assertIn(target.name, result.stderr)
