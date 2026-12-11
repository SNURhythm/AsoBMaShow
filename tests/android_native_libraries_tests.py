"""Check native ABI coverage in assembled APKs and Play bundles."""

import argparse
from pathlib import Path
import zipfile


def check_package(path):
    prefix = "base/lib/" if path.suffix == ".aab" else "lib/"
    with zipfile.ZipFile(path) as package:
        libraries = {name[len(prefix):] for name in package.namelist()
                     if name.startswith(prefix) and name.endswith(".so")}
    required = {"arm64-v8a/" + name for name in (
        "libmain.so", "libtranslate_jni.so", "liblanguage_id_l2c_jni.so")}
    missing = required - libraries
    unexpected = {name for name in libraries if not name.startswith("arm64-v8a/")}
    if missing or unexpected:
        raise AssertionError(f"{path.name}: missing {sorted(missing)}, "
                             f"unsupported ABI libraries {sorted(unexpected)}")
    print(f"PASS: {path.name} contains {len(libraries)} arm64-v8a libraries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("packages", nargs="+", type=Path)
    for package in parser.parse_args().packages:
        check_package(package)
