"""Run archived single-chart results through production record and replay consumers."""
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent / "probes"))
from run import BUILD, ROOT, commands


def main():
    # Use the existing target's library, flags and link recipe. The build tree
    # and committed fixture directory are both read-only during this probe.
    compiler, original, entry, _ = commands("chart_record_actions_tests")
    with TemporaryDirectory(prefix="historical-results-") as scratch:
        work = Path(scratch)
        objects = []
        for source in (HERE / "historical_results.cpp", ROOT / "src/scene/play/ReplayKeysoundSchedule.cpp"):
            obj = work / (source.stem + ".o")
            subprocess.run([*compiler, "-UNDEBUG", f"-I{ROOT / 'yoga/lib'}", "-c", source, "-o", obj],
                           cwd=BUILD, check=True)
            objects.append(obj)
        link = original.copy()
        index = link.index(entry)
        link[index:index + 1] = objects
        executable = work / "verify_historical"
        link[link.index("-o") + 1] = executable
        subprocess.run(link, cwd=BUILD, check=True)
        env = dict(os.environ, HOME=scratch, TMPDIR=scratch)
        subprocess.run([executable, ROOT], cwd=work, env=env, check=True, timeout=120)


if __name__ == "__main__":
    main()
