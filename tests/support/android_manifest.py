"""Minimal synthetic root manifest elements for offline distribution tests."""

import struct
import zipfile


PACKAGE = "com.snurhythm.asobmashow"
ANDROID = "http://schemas.android.com/apk/res/android"


def apk_xml(package, version):
    strings = [ANDROID, "manifest", "package", package, "versionCode"]
    pool = bytearray()
    offsets = bytearray()
    for text in strings:
        offsets.extend(struct.pack("<I", len(pool)))
        pool.extend(struct.pack("<H", len(text)) + text.encode("utf-16le") + b"\0\0")
    pool.extend(b"\0" * (-len(pool) % 4))
    start = 28 + len(offsets)
    chunk = struct.pack("<HHIIIIII", 1, 28, start + len(pool), len(strings), 0, 0, start, 0)
    chunk += offsets + pool
    missing = 0xffffffff
    chunk += struct.pack("<HHIIIIIHHHHHH", 0x102, 16, 76, 1, missing, missing, 1, 20, 20, 2, 0, 0, 0)
    chunk += struct.pack("<IIIHBBI", missing, 2, 3, 8, 0, 3, 3)
    chunk += struct.pack("<IIIHBBI", 0, 4, missing, 8, 0, 16, version)
    chunk += struct.pack("<HHIIIII", 0x103, 16, 24, 1, missing, missing, 1)
    return struct.pack("<HHI", 3, 8, len(chunk) + 8) + chunk


def bundle_xml(package, version):
    def integer(value):
        return bytes([value]) if value < 128 else bytes([128 + value % 128]) + integer(value // 128)

    def data(field, value):
        return integer(field * 8 + 2) + integer(len(value)) + value

    name = data(2, b"package") + data(3, package.encode())
    code = data(1, ANDROID.encode()) + data(2, b"versionCode") + data(3, str(version).encode())
    code += data(6, data(7, integer(6 * 8) + integer(version)))
    return data(1, data(3, b"manifest") + data(4, name) + data(4, code))


def write_artifact(path, version, package=PACKAGE):
    with zipfile.ZipFile(path, "w") as artifact:
        if path.suffix == ".aab":
            artifact.writestr("base/manifest/AndroidManifest.xml", bundle_xml(package, version))
        else:
            artifact.writestr("AndroidManifest.xml", apk_xml(package, version))
