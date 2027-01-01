"""Run the APK's encoder selector and native MP4 writer on a selected arm64 test device.

Use the RelWithDebInfo arm64-v8a CMake directory from the same build as the APK.
The host needs Java 17, Ninja, Android SDK 36, ffmpeg and ffprobe. The test uses
a temporary shell directory, leaves installed apps alone and needs no profile.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
from tempfile import TemporaryDirectory
from uuid import uuid4
import zipfile

sys.dont_write_bytecode = True
from verify_replay_capture import verify

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
HOST = "com.snurhythm.asobmashow.ReplayCaptureTest"


def compile_writer(build, work, stage):
    commands = json.loads((build / "compile_commands.json").read_text())
    entry, = (c for c in commands if c["file"].endswith("/ReplayVideoExporter.cpp"))
    args = shlex.split(entry["command"])
    flags = args[:args.index("-o")]
    if Path(entry["file"]).resolve() != ROOT / "src/ReplayVideoExporter.cpp" or \
            {"-MD", "-MMD", "-MF"}.intersection(flags):
        raise ValueError("Expected this checkout's Android compile command without dependency outputs")
    obj = work / "capture.o"
    subprocess.run([*flags, "-g0", "-fvisibility=hidden", "-fvisibility-inlines-hidden",
                    "-I" + str(ROOT / "src"), "-c", HERE / "replay_capture.cpp", "-o", obj],
                   cwd=build, check=True)

    # Read the app link recipe without executing its shell or post-build steps.
    commands = subprocess.check_output(["ninja", "-C", build, "-t", "commands", "main"], text=True)
    steps = (shlex.split(step) for line in commands.splitlines() for step in line.split(" && ")
             if "-Wl,-soname,libmain.so" in step)
    original, = steps
    helpers = ("/AtomicFile.cpp.o", "/Uuid.cpp.o", "/path.cpp.o")
    link = [s for s in original if not s.endswith(".o") or s.endswith(helpers)]
    link[link.index("-o") + 1] = str(stage / "libreplaytest.so")
    link[link.index("-Wl,-soname,libmain.so")] = "-Wl,-soname,libreplaytest.so"
    exports = work / "exports"
    exports.write_text("{ global: Java_com_snurhythm_asobmashow_ReplayCaptureTest_capture; local: *; };")
    link[1:1] = [obj, "-Wl,-s", "-Wl,--version-script=" + str(exports), "-Wl,--exclude-libs,ALL"]
    subprocess.run(link, cwd=build, check=True)


def prepare_host(sdk, apk, work, stage):
    with zipfile.ZipFile(apk) as archive, zipfile.ZipFile(stage / "app.jar", "w") as dex:
        for name in archive.namelist():
            if re.fullmatch(r"classes\d*\.dex", name):
                dex.writestr(name, archive.read(name))
        for lib in ("libc++_shared.so", "libSDL3.so", "libSDL3_ttf.so"):
            (stage / lib).write_bytes(archive.read("lib/arm64-v8a/" + lib))

    android = sdk / "platforms/android-36/android.jar"
    classes = work / "classes"
    classes.mkdir()
    package = Path("com/snurhythm/asobmashow")
    selector = ROOT / "android/app/src/main/java" / package / "AndroidReplayCodec.java"
    subprocess.run(["javac", "-cp", android, "-d", classes, HERE / "ReplayCaptureTest.java", selector],
                   check=True)
    # Only the test class enters classes.dex. The runtime selector comes from app.jar.
    subprocess.run([sdk / "build-tools/36.0.0/d8", "--lib", android, "--output", stage,
                    classes / package / "ReplayCaptureTest.class"], check=True)


def run_device(adb, stage, work):
    abi = subprocess.check_output([*adb, "shell", "getprop", "ro.product.cpu.abi"], text=True)
    if abi.strip() != "arm64-v8a":
        raise ValueError("This probe needs an arm64-v8a Android device")
    remote = "/data/local/tmp/asobmashow-capture-" + uuid4().hex
    subprocess.run([*adb, "shell", "mkdir", remote], check=True)
    try:
        subprocess.run([*adb, "push", str(stage) + "/.", remote + "/"], check=True)
        for width, height in ((320, 180), (2400, 1080)):
            name = f"{width}x{height}"
            directory = f"{remote}/{name}"
            command = (f"mkdir {directory} && cd {directory} && "
                       f"CLASSPATH={remote}/classes.dex:{remote}/app.jar LD_LIBRARY_PATH={remote} "
                       f"app_process /system/bin {HOST} {remote} {width} {height}")
            subprocess.run([*adb, "shell", command], check=True, timeout=300)
            movies = work / name
            subprocess.run([*adb, "pull", directory + "/out", movies], check=True)
            assert not subprocess.check_output([*adb, "shell", "find", directory, "-name", "'*.wav'"],
                                               text=True).strip(), "Unpublished audio left behind"
            for fps in (60, 120):
                for state in ("completed", "failed"):
                    verify(movies / f"probe-{fps}-{state}.mp4", fps, state == "failed", (width, height))
    finally:
        subprocess.run([*adb, "shell", "rm", "-rf", remote], check=True)


def main():
    if not __debug__:
        raise SystemExit("Run without -O so decoding assertions execute")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--serial", required=True)
    parser.add_argument("--build", type=Path, required=True)
    parser.add_argument("--apk", type=Path, required=True)
    sdk = os.environ.get("ANDROID_SDK_ROOT") or os.environ.get("ANDROID_HOME")
    parser.add_argument("--sdk", type=Path, default=sdk, required=not sdk)
    args = parser.parse_args()
    with TemporaryDirectory(prefix="android-capture-") as scratch:
        work = Path(scratch)
        stage = work / "device"
        stage.mkdir()
        compile_writer(args.build.resolve(), work, stage)
        prepare_host(args.sdk, args.apk, work, stage)
        run_device([args.sdk / "platform-tools/adb", "-s", args.serial], stage, work)


if __name__ == "__main__":
    main()
