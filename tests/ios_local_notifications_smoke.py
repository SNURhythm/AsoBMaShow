#!/usr/bin/env python3
"""Optional real UserNotifications check on an already booted iOS simulator.

Run with --simulator <UDID>. Use a temporary host to check service readiness,
then install a separate test app with provisional permission to verify replacement,
foreground and relaunch. Remove both. Does not launch the game or test OS delivery/taps.
"""
import argparse
from contextlib import contextmanager
import pathlib
import plistlib
import subprocess
import tempfile
import time
import uuid


def run(*args, **kwargs):
    return subprocess.run(args, check=True, text=True, **kwargs)


def check_launch(simulator, bundle, status, expected, timeout, *arguments):
    status.unlink(missing_ok=True)
    run("xcrun", "simctl", "launch", "--terminate-running-process", simulator, bundle, *arguments)
    started = time.monotonic()
    previous = ""
    while time.monotonic() - started < timeout:
        text = status.read_text() if status.exists() else ""
        if text != previous:
            print(f"{time.monotonic() - started:.1f}s {text}", flush=True)
            previous = text
        if text.startswith(expected):
            return
        if text.startswith("FAIL:"):
            raise RuntimeError(text)
        time.sleep(0.1)
    raise RuntimeError("Timed out waiting for the notification adapter: " + previous)


@contextmanager
def installed(simulator, app, info, bundle):
    (app / "Info.plist").write_bytes(plistlib.dumps(dict(info, CFBundleIdentifier=bundle)))
    run("codesign", "--force", "--sign", "-", str(app), capture_output=True)
    run("xcrun", "simctl", "install", simulator, str(app))
    try:
        data = run("xcrun", "simctl", "get_app_container", simulator, bundle, "data",
                   capture_output=True).stdout.strip()
        yield pathlib.Path(data) / "Documents/status.txt"
    finally:
        subprocess.run(["xcrun", "simctl", "terminate", simulator, bundle],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        run("xcrun", "simctl", "uninstall", simulator, bundle)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--simulator", required=True)
    simulator = parser.parse_args().simulator
    root = pathlib.Path(__file__).resolve().parents[1]
    bundle = "com.snurhythm.combo-notification-smoke." + uuid.uuid4().hex
    with tempfile.TemporaryDirectory(prefix="combo-notification-smoke-") as directory:
        app = pathlib.Path(directory) / "ComboSmoke.app"
        app.mkdir()
        info = {
            "CFBundleName": "ComboSmoke",
            "CFBundleExecutable": "ComboSmoke", "CFBundlePackageType": "APPL",
            "CFBundleVersion": "1", "CFBundleShortVersionString": "1.0",
            "MinimumOSVersion": "15.0", "UIDeviceFamily": [1, 2], "UILaunchScreen": {},
            "UIApplicationSceneManifest": {
                "UIApplicationSupportsMultipleScenes": False,
                "UISceneConfigurations": {"UIWindowSceneSessionRoleApplication": [{
                    "UISceneConfigurationName": "Smoke", "UISceneDelegateClassName": "SmokeScene"}]}}}
        sdk = run("xcrun", "--sdk", "iphonesimulator", "--show-sdk-path", capture_output=True).stdout.strip()
        run("xcrun", "--sdk", "iphonesimulator", "clang++", "-std=c++23", "-fobjc-arc",
            "-target", "arm64-apple-ios15.0-simulator", "-isysroot", sdk,
            "-I" + str(root / "SDL/include"), "-I" + str(root / "src"),
            str(root / "tests/ios_local_notifications_smoke.mm"),
            str(root / "src/notifications/LocalNotificationsIOS.mm"),
            "-framework", "UIKit", "-framework", "Foundation", "-framework", "UserNotifications",
            "-o", str(app / "ComboSmoke"))
        # On a new simulator bootstatus can finish minutes before the
        # notification service registers new installations. Probe with a
        # separate identity and no permission request. Test a single install
        # of the adapter host with the normal deadline and no retries.
        probe = bundle + ".probe"
        with installed(simulator, app, info, probe) as status:
            check_launch(simulator, probe, status, "READY:", 360, "--await-center")
        with installed(simulator, app, info, bundle) as status:
            check_launch(simulator, bundle, status, "READY:", 30)
            run("xcrun", "simctl", "terminate", simulator, bundle)
            check_launch(simulator, bundle, status, "PASS:", 30, "--verify-existing")


if __name__ == "__main__":
    main()
