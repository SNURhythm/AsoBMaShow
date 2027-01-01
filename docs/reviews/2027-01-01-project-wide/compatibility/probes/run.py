"""Run compatibility observations using the audit's isolated macOS build harness."""
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
entry = HERE.parents[1] / "probes/run.py"
spec = spec_from_file_location("audit_runner", entry)
runner = module_from_spec(spec)
sys.dont_write_bytecode = True
spec.loader.exec_module(runner)
# Only substitute the sources. Keep the parent runner's build root and linker.
runner.HERE = HERE

if __name__ == "__main__":
    sys.exit(runner.main())
