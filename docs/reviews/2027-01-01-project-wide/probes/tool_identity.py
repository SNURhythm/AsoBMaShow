"""Exercise incremental Ninja identity refresh with a fake read-only Git command."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[4]
with TemporaryDirectory() as work:
    work = Path(work).resolve()
    source = work / "source"
    build = work / "build"
    source.mkdir()
    git = work / "git"
    git.write_text("""#!/bin/sh
case "$3" in
  rev-parse) if [ "$4" = --show-toplevel ]; then echo "$2"; else echo "$HEAD_ID"; fi ;;
  status) if [ "$DIRTY" = 1 ]; then echo ' M fixture.txt'; fi ;;
  *) exit 1 ;;
esac
""")
    git.chmod(0o755)
    for name in ("BuildIdentity.h", "BuildIdentity.cpp"):
        shutil.copyfile(ROOT / "src" / name, source / name)
    (source / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.22)
project(identity_check LANGUAGES CXX)
include("{ROOT}/cmake/BuildIdentity.cmake")
add_library(identity OBJECT BuildIdentity.cpp)
target_compile_features(identity PRIVATE cxx_std_23)
asobmashow_configure_build_identity_refresh(identity "${{CMAKE_SOURCE_DIR}}")
add_executable(report main.cpp $<TARGET_OBJECTS:identity>)
target_compile_features(report PRIVATE cxx_std_23)
""")
    (source / "main.cpp").write_text("""
#include "BuildIdentity.h"
#include <iostream>
int main() {
  auto id = skin::compiledSkinBuildIdentity();
  std::cout << id.commit.front() << " clean=" << id.cleanSource << '\\n';
}
""")
    env = {"PATH": str(work) + os.pathsep + os.environ["PATH"], "HOME": str(work)}

    def run(*args):
        return subprocess.check_output(args, cwd=work, env=env, text=True).strip()

    run("cmake", "-G", "Ninja", "-S", source, "-B", build, "-DCMAKE_BUILD_TYPE=Debug")
    for commit, dirty in (("a", "0"), ("b", "1"), ("b", "1"), ("b", "1")):
        env.update(HEAD_ID=commit * 40, DIRTY=dirty)
        run("cmake", "--build", build, "-j", "6")
        header = (build / "generated/Debug/BuildIdentityConfig.h").read_text()
        assert commit * 40 in header and "SOURCE_CLEAN " + str(1 - int(dirty)) in header
        print(f"header={commit} clean={1 - int(dirty)}, binary={run(build / 'report')}")
