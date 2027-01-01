"""Check native ABI coverage in assembled APKs and Play bundles."""

import argparse
from pathlib import Path
import struct
import zipfile


def check_package(path):
    prefix = "base/lib/" if path.suffix == ".aab" else "lib/"
    required = {"arm64-v8a/" + name for name in (
        "libmain.so", "libtranslate_jni.so", "liblanguage_id_l2c_jni.so")}
    with zipfile.ZipFile(path) as package:
        libraries = {}
        for entry in package.infolist():
            if not entry.filename.startswith(prefix) or not entry.filename.endswith(".so"):
                continue
            name = entry.filename[len(prefix):]
            if name in libraries:
                raise AssertionError(f"{path.name}: duplicate library {name}")
            libraries[name] = entry
        missing = required - libraries.keys()
        unexpected = {name for name in libraries if not name.startswith("arm64-v8a/")}
        if missing or unexpected:
            raise AssertionError(f"{path.name}: missing {sorted(missing)}, "
                                 f"unsupported ABI libraries {sorted(unexpected)}")
        for name, entry in libraries.items():
            with package.open(entry) as stream:
                header = stream.read(64)
            # ELF64, little endian, ET_DYN, EM_AARCH64, EV_CURRENT.
            if (len(header) != 64 or header[:7] != b"\x7fELF\x02\x01\x01"
                    or struct.unpack_from("<HHI", header, 16) != (3, 183, 1)):
                raise AssertionError(f"{path.name}: invalid arm64-v8a ELF header in {name}")
    print(f"PASS: {path.name} contains {len(libraries)} arm64-v8a libraries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("packages", nargs="+", type=Path)
    for package in parser.parse_args().packages:
        check_package(package)
