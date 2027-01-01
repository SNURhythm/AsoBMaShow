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
    if not c["file"].endswith(("/LuaSkinFoundationHttpTransport.mm", "/MacNatives.mm",
                               "/LuaSkinJavaPatternFoundation.mm")):
        continue
    command = shlex.split(c["command"])
    args = command[:command.index("-o")]
    target = (build / c["output"]).relative_to(build).parts[1]
    if target in checked:
        continue
    checked.add(target)
    for label, extra in (("generated", []), ("control", ["-fobjc-arc"])):
        result = subprocess.run(args + extra + ["-x", "objective-c++", "-E", "-P", "-"],
                                input=probe, cwd=c["directory"], check=True,
                                text=True, capture_output=True)
        print(target, label, result.stdout.strip())
        if c["file"].endswith(("/MacNatives.mm", "/LuaSkinJavaPatternFoundation.mm")):
            report = subprocess.run(args + extra + ["--analyze", "-Xanalyzer", "-analyzer-output=text",
                                    "-Xanalyzer", "-analyzer-config", "-Xanalyzer", "mode=shallow",
                                    "-w", c["file"]], cwd=build, check=True, capture_output=True, text=True)
            print("retained-object diagnostics", report.stderr.count("[osx.cocoa.RetainCount]"))
if len(checked) != 4:
    raise SystemExit("Use the macOS test preset with main and all three Foundation targets.")
