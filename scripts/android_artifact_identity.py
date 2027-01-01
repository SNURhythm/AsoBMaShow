#!/usr/bin/env python3
"""Read only the compiled root manifest. Upload-only hosts need no Android SDK."""

import argparse
from pathlib import Path
import struct
import sys
import zipfile


PACKAGE = "com.snurhythm.asobmashow"
ANDROID = "http://schemas.android.com/apk/res/android"
MAX_MANIFEST_BYTES = 4 * 1024 * 1024


def checked(condition):
    if not condition:
        raise ValueError("Invalid or ambiguous Android manifest")


def apk_attributes(data):
    # Android ResXMLTree nodes refer to a shared ResStringPool.
    kind, offset, size = struct.unpack_from("<HHI", data)
    checked(kind == 3 and offset >= 8 and size == len(data))
    pool = None

    def string(index):
        if index == 0xffffffff:
            return ""
        checked(index < count)
        pos = start + struct.unpack_from("<I", pool, header + 4 * index)[0]
        if flags & 0x100:
            # UTF-8 strings carry both a character and a byte length.
            pos += 2 if pool[pos] & 0x80 else 1
            length = pool[pos]
            pos += 1
            if length & 0x80:
                length = ((length & 0x7f) << 8) | pool[pos]
                pos += 1
            encoding = "utf-8"
        else:
            length, = struct.unpack_from("<H", pool, pos)
            pos += 2
            if length & 0x8000:
                length = ((length & 0x7fff) << 16) | struct.unpack_from("<H", pool, pos)[0]
                pos += 2
            length *= 2
            encoding = "utf-16le"
        checked(pos + length <= len(pool))
        return bytes(pool[pos:pos + length]).decode(encoding)

    while offset < size:
        kind, head, length = struct.unpack_from("<HHI", data, offset)
        checked(8 <= head <= length <= size - offset)
        chunk = memoryview(data)[offset:offset + length]
        offset += length
        if kind == 1:
            checked(pool is None and head >= 28)
            pool, header = chunk, head
            count, _, flags, start = struct.unpack_from("<IIII", pool, 8)
            checked(header + count * 4 <= start <= len(pool))
        elif kind == 0x102:  # RES_XML_START_ELEMENT_TYPE
            checked(pool is not None and head >= 16)
            _, name, first, stride, total = struct.unpack_from("<IIHHH", chunk, head)
            checked(string(name) == "manifest" and first >= 20 and stride >= 20)
            checked(head + first + stride * total <= length)
            for index in range(total):
                pos = head + first + index * stride
                ns, key, _, value_size, _, fmt, value = struct.unpack_from("<IIIHBBI", chunk, pos)
                checked(value_size == 8)
                yield string(ns), string(key), string(value) if fmt == 3 else value if fmt in (16, 17) else None
            return
    raise ValueError("Missing Android manifest root")


def protobuf_fields(data):
    # aapt2 Resources.proto uses only varints and length-delimited values
    # along XmlNode.element -> XmlElement.attribute -> Item.prim.
    offset = 0

    def varint():
        nonlocal offset
        value = 0
        for shift in range(0, 64, 7):
            byte = data[offset]
            offset += 1
            value |= (byte & 127) << shift
            if byte < 128:
                return value
        raise ValueError("Invalid protobuf integer")

    fields = {}
    while offset < len(data):
        tag = varint()
        number, wire = divmod(tag, 8)
        checked(number and wire in (0, 2))
        if wire == 0:
            value = varint()
        else:
            length = varint()
            checked(length <= len(data) - offset)
            value = data[offset:offset + length]
            offset += length
        fields.setdefault(number, []).append(value)
    return fields


def one(fields, key, default=None):
    values = fields.get(key, [default])
    checked(len(values) == 1)
    return values[0]


def bundle_attributes(data):
    root = protobuf_fields(one(protobuf_fields(data), 1))
    checked(one(root, 3) == b"manifest")
    for raw in root.get(4, []):
        attr = protobuf_fields(raw)
        namespace = one(attr, 1, b"").decode()
        name = one(attr, 2).decode()
        value = one(attr, 3, b"").decode()
        if namespace == ANDROID and name in ("versionCode", "versionCodeMajor") and 6 in attr:
            item = protobuf_fields(one(attr, 6))
            primitive = protobuf_fields(one(item, 7))
            checked((6 in primitive) != (7 in primitive))
            compiled = one(primitive, 6, one(primitive, 7))
            checked(isinstance(compiled, int) and (not value or int(value) == compiled))
            value = compiled
        yield namespace, name, value


def verify(path, kind, expected):
    name = "AndroidManifest.xml" if kind == "apk" else "base/manifest/AndroidManifest.xml"
    with zipfile.ZipFile(path) as package:
        matches = [e for e in package.infolist() if e.filename == name]
        checked(len(matches) == 1 and 0 < matches[0].file_size <= MAX_MANIFEST_BYTES)
        data = package.read(matches[0])
    result = {}
    for ns, key, value in (apk_attributes if kind == "apk" else bundle_attributes)(data):
        if (ns, key) in (("", "package"), (ANDROID, "versionCode"), (ANDROID, "versionCodeMajor")):
            checked(key not in result and value is not None)
            result[key] = value
    if (result.get("package") != PACKAGE or int(result.get("versionCode", 0)) != expected
            or int(result.get("versionCodeMajor", 0)) != 0 or not 1 <= expected <= 2100000000):
        raise ValueError(f"{path.name}: identity mismatch, expected {PACKAGE} versionCode={expected}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kind", choices=("apk", "aab"))
    parser.add_argument("path", type=Path)
    parser.add_argument("version_code", type=int)
    args = parser.parse_args()
    try:
        verify(args.path, args.kind, args.version_code)
    except (OSError, ValueError, TypeError, AttributeError, IndexError, struct.error, zipfile.BadZipFile) as error:
        sys.exit(f"Android artifact validation failed: {error}")
