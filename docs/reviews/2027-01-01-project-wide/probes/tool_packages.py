"""Use empty ZIP fixtures and synthetic shader timestamps only, without SDKs."""
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import subprocess
import sys
import zipfile

ROOT = Path(__file__).resolve().parents[4]
with TemporaryDirectory() as work:
    work = Path(work).resolve()
    packages = []
    for suffix, prefix in (("apk", "lib"), ("aab", "base/lib")):
        package = work / ("demo." + suffix)
        with zipfile.ZipFile(package, "w") as archive:
            for library in ("libmain.so", "libtranslate_jni.so", "liblanguage_id_l2c_jni.so"):
                archive.writestr(f"{prefix}/arm64-v8a/{library}", b"")
        packages.append(package)
    subprocess.run([sys.executable, "-B", ROOT / "tests/android_native_libraries_tests.py", *packages],
                   check=True, cwd=work)

    source = work / "shader_src"
    source.mkdir()
    for name, stamp in (("vs_artwork_glow.sc", 1000), ("artwork_glow_varying.def.sc", 1002)):
        (source / name).write_text("fixture")
        os.utime(source / name, (stamp, stamp))
    for backend in ("metal", "spirv", "essl", "dx11"):
        output = work / "shaders" / backend / "vs_artwork_glow.bin"
        output.parent.mkdir(parents=True)
        output.write_bytes(b"#version 300 es\nold")
        os.utime(output, (1001, 1001))
    # Any compiler invocation should fail here. No real shader is compiled.
    result = subprocess.run([sys.executable, "-B", ROOT / "shader_src/make.py"], cwd=source,
                            env={"SHADERC": "/usr/bin/false"}, capture_output=True)
    print("newer varying definition, compiler always fails, make.py exit", result.returncode)
    os.utime(source / "vs_artwork_glow.sc", (1003, 1003))
    result = subprocess.run([sys.executable, "-B", ROOT / "shader_src/make.py"], cwd=source,
                            env={"SHADERC": "/usr/bin/false"}, capture_output=True)
    print("newer source, compiler always fails, make.py exit", result.returncode)
