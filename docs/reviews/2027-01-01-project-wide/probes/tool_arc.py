"""Check the generated ObjC++ flags with a tiny local preprocessor input."""
import json
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[4]
build = ROOT / "cmake-build-debug"
commands = json.loads((build / "compile_commands.json").read_text())
probe = "#if __has_feature(objc_arc)\nARC_ENABLED\n#else\nARC_DISABLED\n#endif\n"
checked = set()
for c in commands:
    if not c["file"].endswith("/LuaSkinFoundationHttpTransport.mm"):
        continue
    command = shlex.split(c["command"])
    args = command[:command.index("-o")]
    target = Path(c["output"]).relative_to(build).parts[1] if Path(c["output"]).is_absolute() else Path(c["output"]).parts[1]
    if target in checked:
        continue
    checked.add(target)
    for label, extra in (("generated", []), ("control", ["-fobjc-arc"])):
        result = subprocess.run(args + extra + ["-x", "objective-c++", "-E", "-P", "-"],
                                input=probe, cwd=c["directory"], check=True,
                                text=True, capture_output=True)
        print(target, label, result.stdout.strip())
if not checked:
    raise SystemExit("The two Foundation test targets need the macOS test preset.")
