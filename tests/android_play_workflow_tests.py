#!/usr/bin/env python3
"""Exercise release orchestration without contacting Google Play or compiling."""
import json
import os
from pathlib import Path
import shutil
import struct
import warnings
import subprocess
import tempfile
import unittest
import zipfile

if __package__:
    from .support.android_manifest import write_artifact
else:
    from support.android_manifest import write_artifact


ROOT = Path(__file__).resolve().parents[1]
AAB = "android/app/build/outputs/bundle/restricted_file_accessRelease/app-restricted_file_access-release.aab"
APK = "android/app/build/outputs/apk/restricted_file_access/release/app-restricted_file_access-release.apk"

def elf_header(machine=183):
    return struct.pack("<16sHHI40x", b"\x7fELF\x02\x01\x01", 3, machine, 1)


# Substitute only the external Fastlane actions; evaluate the actual lane bodies.
HARNESS = r'''
require "json"
module UI
  def self.user_error!(message); raise message; end
  def self.success(message); end
end
def default_platform(*); end
def platform(*); yield; end
def desc(*); end
def lane(name, &block); define_singleton_method(name, &block); end
def sh(*args); raise "Build failed" unless system(*args); end
def upload_to_play_store(**args)
  File.write("upload.json", JSON.generate(args))
end
load ARGV.fetch(0)
public_send(ARGV.fetch(1))
'''


class AndroidPlayWorkflowTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name).resolve()
        (self.root / "android/fastlane").mkdir(parents=True)
        (self.root / "scripts").mkdir()
        self.env = {k: v for k, v in os.environ.items()
                    if not k.startswith(("GOOGLE_PLAY_", "SUPPLY_", "ANDROID_", "FIREBASE_"))}
        self.env.pop("GITHUB_RUN_NUMBER", None)
        shutil.copy(ROOT / "scripts/android_artifact_identity.py", self.root / "scripts")

    def run_lane(self, lane, *, fail_build=False, omit_bundle=False, stale_bundle=False):
        fastfile = ROOT / "android/fastlane/Fastfile"
        self.assertTrue(fastfile.is_file(), "Android Fastlane lanes are missing")
        shutil.copyfile(fastfile, self.root / "android/fastlane/Fastfile")
        artifact = self.root / AAB
        if lane != "build_bundle":
            self.env.setdefault("ANDROID_VERSION_CODE", "42")
        if stale_bundle:
            artifact.parent.mkdir(parents=True)
            write_artifact(artifact, 42)
            self.old_bundle = artifact.read_bytes()
        write_artifact(self.root / "fixture.aab", 42)
        helper = self.root / "scripts/android_firebase_deploy.sh"
        helper.write_text(
            '#!/bin/sh\nprintf "%s\\n" "$@" > build-args.txt\n' +
            ("exit 1\n" if fail_build else "" if omit_bundle else
             f'mkdir -p "{artifact.parent}"\ncp fixture.aab "{artifact}"\n'))
        helper.chmod(0o755)
        self.prepare_signing_stub()
        return subprocess.run(
            ["ruby", "-e", HARNESS, str(self.root / "android/fastlane/Fastfile"), lane],
            cwd=self.root, env=self.env, text=True, capture_output=True)

    def prepare_signing_stub(self):
        (self.root / "scripts/android_sign_bundle.py").write_text(
            'import os, pathlib, sys\n'
            'pathlib.Path("signing-args.txt").write_text("\\n".join(sys.argv[1:]))\n'
            'sys.exit(int(os.environ.get("FIXTURE_SIGNING_EXIT", "0")))\n')

    def test_build_only_needs_no_play_credentials_and_cannot_upload(self):
        result = self.run_lane("build_bundle")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse((self.root / "upload.json").exists())
        self.assertEqual((self.root / "build-args.txt").read_text().splitlines(),
                         ["--build-only", "--bundle", "--variant", "restricted_file_accessRelease"])

    def test_uploads_only_aab_to_public_beta_as_draft(self):
        self.env["GOOGLE_PLAY_SERVICE_ACCOUNT_JSON"] = '{"type":"service_account","private_key":"fixture"}'
        result = self.run_lane("play_beta")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        upload = json.loads((self.root / "upload.json").read_text())
        self.assertEqual(upload["track"], "beta")
        self.assertEqual(upload["release_status"], "draft")
        self.assertEqual(upload["package_name"], "com.snurhythm.asobmashow")
        self.assertEqual(upload["aab"], str(self.root / AAB))
        self.assertEqual(upload["json_key_data"], self.env["GOOGLE_PLAY_SERVICE_ACCOUNT_JSON"])
        for key in ("skip_upload_apk", "skip_upload_metadata", "skip_upload_images",
                    "skip_upload_screenshots", "skip_upload_changelogs"):
            self.assertTrue(upload[key], key)
        self.assertNotIn("private_key", result.stdout + result.stderr)

    def test_missing_credentials_fails_before_build(self):
        result = self.run_lane("play_beta")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("GOOGLE_PLAY_SERVICE_ACCOUNT_JSON", result.stderr)
        self.assertFalse((self.root / "build-args.txt").exists())
        self.assertFalse((self.root / "upload.json").exists())

    def test_failed_build_never_uploads_stale_artifact(self):
        self.env["GOOGLE_PLAY_SERVICE_ACCOUNT_JSON"] = "{}"
        result = self.run_lane("play_beta", fail_build=True, stale_bundle=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.root / "upload.json").exists())

    def test_missing_bundle_never_uploads_stale_artifact(self):
        self.env["GOOGLE_PLAY_SERVICE_ACCOUNT_JSON"] = "{}"
        result = self.run_lane("play_beta", omit_bundle=True, stale_bundle=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("AAB", result.stderr)
        self.assertFalse((self.root / "upload.json").exists())

    def test_upload_existing_bundle_does_not_build(self):
        self.env["GOOGLE_PLAY_SERVICE_ACCOUNT_JSON"] = "{}"
        result = self.run_lane("upload_beta", stale_bundle=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertFalse((self.root / "build-args.txt").exists())
        upload = json.loads((self.root / "upload.json").read_text())
        self.assertEqual(upload["aab"], str(self.root / AAB))
        self.assertEqual(upload["release_status"], "draft")
        self.assertEqual((self.root / AAB).read_bytes(), self.old_bundle)
        self.assertEqual((self.root / "signing-args.txt").read_text().splitlines(),
                         ["--verify-only", str(self.root / AAB)])

    def test_even_a_verified_bundle_requires_matching_package_and_version(self):
        self.env.update(GOOGLE_PLAY_SERVICE_ACCOUNT_JSON="{}", ANDROID_VERSION_CODE="42")
        artifact = self.root / AAB
        artifact.parent.mkdir(parents=True)
        for version, package in ((99, "com.snurhythm.asobmashow"), (42, "other.app")):
            with self.subTest(version=version, package=package):
                write_artifact(artifact, version, package)
                original = artifact.read_bytes()
                result = self.run_lane("upload_beta")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("identity mismatch", result.stderr)
                self.assertFalse((self.root / "upload.json").exists())
                self.assertEqual(artifact.read_bytes(), original)

    def test_play_rejects_bundle_with_wrong_signature_before_upload(self):
        self.env["GOOGLE_PLAY_SERVICE_ACCOUNT_JSON"] = "{}"
        self.env["FIXTURE_SIGNING_EXIT"] = "23"
        result = self.run_lane("upload_beta", stale_bundle=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse((self.root / "upload.json").exists())

    def test_upload_existing_bundle_rejects_missing_or_empty_artifact(self):
        self.env["GOOGLE_PLAY_SERVICE_ACCOUNT_JSON"] = "{}"
        for empty in (False, True):
            with self.subTest(empty=empty):
                if empty:
                    artifact = self.root / AAB
                    artifact.parent.mkdir(parents=True)
                    artifact.touch()
                result = self.run_lane("upload_beta")
                self.assertNotEqual(result.returncode, 0)
                self.assertIn("AAB not found or empty", result.stderr)
                self.assertFalse((self.root / "build-args.txt").exists())
                self.assertFalse((self.root / "upload.json").exists())

    def test_bundle_flag_requires_build_only(self):
        result = subprocess.run([str(ROOT / "scripts/android_firebase_deploy.sh"), "--bundle"],
                                env=self.env, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("--bundle requires --build-only", result.stderr)

    def prepare_build_fixture(self):
        self.prepare_signing_stub()
        shutil.copyfile(ROOT / "scripts/android_firebase_deploy.sh",
                        self.root / "scripts/android_firebase_deploy.sh")
        (self.root / "scripts/android_firebase_deploy.sh").chmod(0o755)
        ndk = self.root / "sdk/ndk/28.2.13676358"
        (ndk / "build/cmake").mkdir(parents=True)
        (ndk / "build/cmake/android.toolchain.cmake").touch()
        (ndk / "source.properties").write_text("Pkg.Revision = 28.2.13676358\n")
        java = self.root / "java/bin/java"
        java.parent.mkdir(parents=True)
        java.write_text('#!/bin/sh\necho \'openjdk version "17.0.1"\' >&2\n')
        java.chmod(0o755)
        (self.root / "release.jks").touch()
        (self.root / "upload.jks").touch()
        self.env.update({
            "ANDROID_HOME": str(self.root / "sdk"),
            "ANDROID_SDK_ROOT": str(self.root / "sdk"),
            "ANDROID_NDK_HOME": str(ndk), "VCPKG_ROOT": str(self.root),
            "JAVA_HOME": str(java.parent.parent),
            "ANDROID_KEYSTORE_PATH": "release.jks",
            "ANDROID_KEYSTORE_PASSWORD": "fixture-password",
            "ANDROID_KEY_ALIAS": "release", "ANDROID_KEY_PASSWORD": "fixture-password",
            "ANDROID_UPLOAD_KEYSTORE_PATH": "upload.jks",
            "ANDROID_UPLOAD_KEYSTORE_PASSWORD": "upload-password",
            "ANDROID_UPLOAD_KEY_ALIAS": "upload", "ANDROID_UPLOAD_KEY_PASSWORD": "upload-password",
            "GITHUB_SHA": "fixture", "GITHUB_HEAD_REF": "fixture",
        })
        gradle = self.root / "android/gradlew"
        gradle.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > gradle-args.txt\n'
                          'printf "call\\n" >> gradle-calls.txt\n'
                          'printf "%s" "$ANDROID_KEYSTORE_PATH" > signing-path.txt\n'
                          'printf "%s" "$ANDROID_VERSION_CODE" > version-code.txt\n'
                          'exit "${FIXTURE_GRADLE_EXIT:-0}"\n')
        gradle.chmod(0o755)

    def test_android_deploy_checks_standalone_ndk_before_build(self):
        self.prepare_build_fixture()
        ndk = Path(self.env["ANDROID_NDK_HOME"]).rename(self.root / "standalone-ndk")
        self.env["ANDROID_NDK_HOME"] = str(ndk)
        self.env.update(HOME=str(self.root), PATH="/usr/bin:/bin")
        script = self.root / "scripts/android_firebase_deploy.sh"
        config = self.root / "fixture.env"
        config.write_text("ANDROID_HOME=/missing\nVCPKG_ROOT=/missing\n")
        calls = self.root / "gradle-calls.txt"
        for args in (["--env-file", "--build-only"], ["--build-only", "--env-file"],
                     ["--env-file", "missing", "--build-only"], ["--groups", "--build-only"],
                     ["--build-only", "--skip-build"], ["--skip-build", "--build-only"]):
            with self.subTest(args=args):
                result = subprocess.run([str(script), *args], cwd=self.root, env=self.env,
                                        text=True, capture_output=True)
                self.assertEqual(result.returncode, 2, result.stdout + result.stderr)
                self.assertFalse(calls.exists())
        command = [str(script), "--env-file", config.name, "--build-only", "--android-home",
                   str(self.root / "sdk"), "--vcpkg-root", str(self.root)]
        result = subprocess.run(command, cwd=self.root, env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(calls.read_text(), "call\n")
        for file, error in (("source.properties", "28.2.13676358 is required"),
                            ("build/cmake/android.toolchain.cmake", "does not contain")):
            if file == "source.properties":
                (ndk / file).write_text("Pkg.Revision = 28.1\n")
            else:
                (ndk / file).unlink()
            result = subprocess.run(command, cwd=self.root, env=self.env, text=True, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn(error, result.stderr)
            self.assertEqual(calls.read_text(), "call\n")

    def test_combined_build_requests_both_artifacts_in_one_gradle_invocation(self):
        self.prepare_build_fixture()
        command = [str(self.root / "scripts/android_firebase_deploy.sh"),
                   "--build-only", "--apk-and-bundle", "--version-code", "42"]
        result = subprocess.run(command, cwd=self.root, env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "gradle-args.txt").read_text().splitlines(),
                         ["-p", str(self.root / "android"),
                          ":app:assembleRestricted_file_accessRelease",
                          ":app:bundleRestricted_file_accessRelease", "--no-daemon"])
        self.assertEqual((self.root / "version-code.txt").read_text(), "42")
        self.assertEqual((self.root / "gradle-calls.txt").read_text(), "call\n")
        self.assertEqual((self.root / "signing-path.txt").read_text(), str(self.root / "release.jks"))
        self.assertEqual((self.root / "signing-args.txt").read_text(), str(self.root / AAB))
        self.env["FIXTURE_GRADLE_EXIT"] = "19"
        result = subprocess.run(command, cwd=self.root, env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 19)

    def test_native_library_checks_reject_empty_mismatched_or_duplicate_entries(self):
        checker = ROOT / "tests/android_native_libraries_tests.py"
        for artifact, prefix in ((APK, "lib"), (AAB, "base/lib")):
            path = self.root / Path(artifact).name
            for case, payload in (("empty", b""), ("wrong machine", elf_header(62)),
                                  ("duplicate", elf_header()), ("valid", elf_header())):
                with self.subTest(artifact=artifact, case=case):
                    with zipfile.ZipFile(path, "w") as package:
                        for name in ("libmain.so", "libtranslate_jni.so", "liblanguage_id_l2c_jni.so"):
                            entry = f"{prefix}/arm64-v8a/{name}"
                            package.writestr(entry, payload if name == "libmain.so" else elf_header())
                        if case == "duplicate":
                            with warnings.catch_warnings():
                                warnings.simplefilter("ignore", UserWarning)
                                package.writestr(entry, elf_header())
                    result = subprocess.run(["python3", str(checker), str(path)], text=True, capture_output=True)
                    self.assertEqual(result.returncode == 0, case == "valid", result.stdout + result.stderr)

    def test_workflow_build_uses_one_counter_and_rejects_stale_outputs(self):
        workflow = json.loads(subprocess.check_output(
            ["ruby", "-r", "yaml", "-r", "json", "-e",
             "puts JSON.generate(YAML.load_file(ARGV.fetch(0)))",
             str(ROOT / ".github/workflows/android-play-deploy.yml")], text=True))
        job = workflow["jobs"]["android-release"]
        build = next(step for step in job["steps"] if step.get("id") == "build")
        app_keys = {"ANDROID_KEYSTORE_PATH", "ANDROID_KEYSTORE_PASSWORD",
                    "ANDROID_KEY_ALIAS", "ANDROID_KEY_PASSWORD"}
        upload_keys = {key.replace("ANDROID_", "ANDROID_UPLOAD_") for key in app_keys}
        for step in job["steps"]:
            effective_env = {**workflow.get("env", {}), **job.get("env", {}),
                             **step.get("env", {})}
            expected = set()
            if step is build:
                expected = app_keys | upload_keys
            elif "android_play_deploy.sh" in step.get("run", ""):
                expected = upload_keys
            self.assertEqual((app_keys | upload_keys).intersection(effective_env),
                             expected, step.get("name", step.get("uses")))
        self.prepare_build_fixture()
        (self.root / "tests").mkdir()
        checker = "tests/android_native_libraries_tests.py"
        shutil.copyfile(ROOT / checker, self.root / checker)
        self.env["GITHUB_RUN_NUMBER"] = "42"
        (self.root / ".env.local").write_text("ANDROID_VERSION_CODE=99\nGITHUB_RUN_NUMBER=99\n")
        gradle = self.root / "android/gradlew"
        script = gradle.read_text().replace('exit "${FIXTURE_GRADLE_EXIT:-0}"', '')
        for output, prefix in ((APK, "lib"), (AAB, "base/lib")):
            artifact = self.root / output
            artifact.parent.mkdir(parents=True, exist_ok=True)
            with zipfile.ZipFile(self.root / artifact.name, "w") as package:
                for library in ("libmain.so", "libtranslate_jni.so", "liblanguage_id_l2c_jni.so"):
                    package.writestr(f"{prefix}/arm64-v8a/{library}", elf_header())
            script += f'cp "{artifact.name}" "{artifact}"\n'
        gradle.write_text(script)
        result = subprocess.run(["bash", "-e", "-c", build["run"]], cwd=self.root,
                                env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "version-code.txt").read_text(), "42")
        self.assertEqual((self.root / "gradle-calls.txt").read_text(), "call\n")
        for output in (APK, AAB):
            self.assertEqual((self.root / output).read_bytes(),
                             (self.root / Path(output).name).read_bytes())

        # A dependency shipping an extra ABI must fail the build before upload.
        with zipfile.ZipFile(self.root / Path(AAB).name, "a") as package:
            package.writestr("base/lib/x86/libtranslate_jni.so", b"unused")
        result = subprocess.run(["bash", "-e", "-c", build["run"]], cwd=self.root,
                                env=self.env, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("x86/libtranslate_jni.so", result.stderr)

        # A successful command that omits an artifact must not reuse a prior run's output.
        gradle.write_text("#!/bin/sh\nexit 0\n")
        result = subprocess.run(["bash", "-e", "-c", build["run"]], cwd=self.root,
                                env=self.env, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        for output in (APK, AAB):
            self.assertFalse((self.root / output).exists())

    def test_combined_build_cannot_deploy_or_skip_build(self):
        for arguments in (["--apk-and-bundle"],
                          ["--apk-and-bundle", "--build-only", "--skip-build"]):
            result = subprocess.run([str(ROOT / "scripts/android_firebase_deploy.sh"), *arguments],
                                    env=self.env, text=True, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("requires --build-only", result.stderr)

    def test_bundle_build_uses_signed_release_task_and_propagates_failure(self):
        self.prepare_build_fixture()
        command = [str(self.root / "scripts/android_firebase_deploy.sh"), "--build-only", "--bundle"]
        result = subprocess.run(command, cwd=self.root, env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "gradle-args.txt").read_text().splitlines(),
                         ["-p", str(self.root / "android"), ":app:bundleRestricted_file_accessRelease", "--no-daemon"])
        self.assertEqual((self.root / "signing-path.txt").read_text(), str(self.root / "upload.jks"))
        self.assertEqual((self.root / "signing-args.txt").read_text().splitlines(),
                         ["--verify-only", str(self.root / AAB)])
        self.assertEqual((self.root / "version-code.txt").read_text(), "1")
        self.env["GITHUB_RUN_NUMBER"] = "12"
        (self.root / ".env.local").write_text("GITHUB_RUN_NUMBER=''\n")
        for arguments, expected in (([], "12"), (["--version-code", "77"], "77")):
            result = subprocess.run(command + arguments, cwd=self.root, env=self.env,
                                    text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual((self.root / "version-code.txt").read_text(), expected)
        self.env["ANDROID_VERSION_CODE"] = "88"
        result = subprocess.run(command, cwd=self.root, env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "version-code.txt").read_text(), "88")
        self.env["FIXTURE_GRADLE_EXIT"] = "19"
        result = subprocess.run(command, cwd=self.root, env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 19)

    def test_bundle_only_does_not_need_app_signing_credentials(self):
        self.prepare_build_fixture()
        for name in ("ANDROID_KEYSTORE_PATH", "ANDROID_KEYSTORE_PASSWORD",
                     "ANDROID_KEY_ALIAS", "ANDROID_KEY_PASSWORD"):
            self.env.pop(name)
        result = subprocess.run([str(self.root / "scripts/android_firebase_deploy.sh"),
                                 "--build-only", "--bundle"], cwd=self.root,
                                env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "signing-path.txt").read_text(), str(self.root / "upload.jks"))

    def test_missing_upload_credentials_fail_before_gradle_without_fallback(self):
        self.prepare_build_fixture()
        for name in ("ANDROID_UPLOAD_KEYSTORE_PATH", "ANDROID_UPLOAD_KEYSTORE_PASSWORD",
                     "ANDROID_UPLOAD_KEY_ALIAS", "ANDROID_UPLOAD_KEY_PASSWORD"):
            value = self.env.pop(name)
            for flag in ("--bundle", "--apk-and-bundle"):
                with self.subTest(name=name, flag=flag):
                    result = subprocess.run([str(self.root / "scripts/android_firebase_deploy.sh"),
                                             "--build-only", flag], cwd=self.root,
                                            env=self.env, text=True, capture_output=True)
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn(name, result.stderr)
                    self.assertFalse((self.root / "gradle-calls.txt").exists())
            self.env[name] = value

    def test_apk_only_does_not_need_upload_credentials(self):
        self.prepare_build_fixture()
        self.env = {k: v for k, v in self.env.items() if not k.startswith("ANDROID_UPLOAD_")}
        result = subprocess.run([str(self.root / "scripts/android_firebase_deploy.sh"),
                                 "--build-only"], cwd=self.root, env=self.env,
                                text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "signing-path.txt").read_text(), str(self.root / "release.jks"))
        self.assertFalse((self.root / "signing-args.txt").exists())

    def test_upload_keystore_paths_resolve_before_gradle(self):
        self.prepare_build_fixture()
        self.env["HOME"] = str(self.root)
        for path in ("upload.jks", "~/upload.jks", str(self.root / "upload.jks")):
            with self.subTest(path=path):
                self.env["ANDROID_UPLOAD_KEYSTORE_PATH"] = path
                result = subprocess.run([str(self.root / "scripts/android_firebase_deploy.sh"),
                                         "--build-only", "--bundle"], cwd=self.root,
                                        env=self.env, text=True, capture_output=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertEqual((self.root / "signing-path.txt").read_text(), str(self.root / "upload.jks"))

    def test_debug_bundle_does_not_require_or_use_release_keys(self):
        self.prepare_build_fixture()
        self.env = {k: v for k, v in self.env.items()
                    if not k.startswith(("ANDROID_UPLOAD_", "ANDROID_KEY"))}
        result = subprocess.run([str(self.root / "scripts/android_firebase_deploy.sh"),
                                 "--build-only", "--apk-and-bundle",
                                 "--variant", "restricted_file_accessDebug"], cwd=self.root,
                                env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual((self.root / "signing-path.txt").read_text(), "")
        self.assertFalse((self.root / "signing-args.txt").exists())

    def test_combined_build_propagates_signing_failure(self):
        self.prepare_build_fixture()
        self.env["FIXTURE_SIGNING_EXIT"] = "23"
        result = subprocess.run([str(self.root / "scripts/android_firebase_deploy.sh"),
                                 "--build-only", "--apk-and-bundle"], cwd=self.root,
                                env=self.env, text=True, capture_output=True)
        self.assertEqual(result.returncode, 23)

    def test_play_helper_preserves_ci_run_number_across_private_env_files(self):
        helper = self.root / "scripts/android_play_deploy.sh"
        shutil.copyfile(ROOT / "scripts/android_play_deploy.sh", helper)
        helper.chmod(0o755)
        (self.root / "android/.ruby-version").write_text("fixture\n")
        binaries = self.root / "bin"
        binaries.mkdir()
        for name, body in {
            "ruby": "#!/bin/sh\nexit 0\n",
            "bundle": '#!/bin/sh\n[ "$1" = check ] && exit 0\n'
                      'printf "%s" "$GITHUB_RUN_NUMBER" > "$FIXTURE_RUN_NUMBER_FILE"\n',
        }.items():
            path = binaries / name
            path.write_text(body)
            path.chmod(0o755)
        run_number_file = self.root / "run-number.txt"
        self.env.update({"PATH": str(binaries) + os.pathsep + self.env["PATH"],
                         "GITHUB_RUN_NUMBER": "12",
                         "FIXTURE_RUN_NUMBER_FILE": str(run_number_file)})
        for private_value in ("", "99"):
            with self.subTest(private_value=private_value):
                (self.root / "android/.env.local").write_text(
                    f"GITHUB_RUN_NUMBER='{private_value}'\n")
                for arguments in ([], ["--build-only"]):
                    result = subprocess.run([str(helper), *arguments], cwd=self.root,
                                            env=self.env, text=True, capture_output=True)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual(run_number_file.read_text(), "12")

    def run_play_helper(self, *arguments):
        helper = self.root / "scripts/android_play_deploy.sh"
        shutil.copyfile(ROOT / "scripts/android_play_deploy.sh", helper)
        helper.chmod(0o755)
        (self.root / "android/.ruby-version").write_text("fixture\n")
        binaries = self.root / "bin"
        binaries.mkdir(exist_ok=True)
        for name, body in {
            "ruby": '#!/bin/sh\necho ruby >> "$FIXTURE_CALLS"\n',
            "bundle": '#!/bin/sh\nprintf "%s\\n" "$*" >> "$FIXTURE_CALLS"\n',
        }.items():
            path = binaries / name
            path.write_text(body)
            path.chmod(0o755)
        env = dict(self.env, PATH=str(binaries) + os.pathsep + self.env["PATH"],
                   FIXTURE_CALLS=str(self.root / "calls.txt"))
        return subprocess.run([str(helper), *arguments], cwd=self.root,
                              env=env, text=True, capture_output=True)

    def test_play_wrapper_passes_resolved_version_through_fastlane_to_gradle(self):
        self.prepare_build_fixture()
        helper = self.root / "scripts/android_play_deploy.sh"
        shutil.copy(ROOT / "scripts/android_play_deploy.sh", helper)
        shutil.copy(ROOT / "android/fastlane/Fastfile", self.root / "android/fastlane")
        (self.root / "android/.ruby-version").write_text("fixture\n")
        (self.root / "harness.rb").write_text(HARNESS)
        binaries = self.root / "bin"
        binaries.mkdir()
        for name, body in {
            "ruby": "exit 0",
            "bundle": '[ "$1" = check ] && exit 0\n'
                      'exec "$REAL_RUBY" ../harness.rb fastlane/Fastfile "$4"',
        }.items():
            program = binaries / name
            program.write_text("#!/bin/sh\n" + body + "\n")
            program.chmod(0o755)
        gradle = self.root / "android/gradlew"
        artifact = self.root / AAB
        artifact.parent.mkdir(parents=True)
        gradle.write_text(gradle.read_text().replace('exit "${FIXTURE_GRADLE_EXIT:-0}"',
                                                     f'cp fixture.aab "{artifact}"'))
        self.env.update({"HOME": str(self.root), "PATH": f"{binaries}:/usr/bin:/bin",
                         "REAL_RUBY": shutil.which("ruby"), "GOOGLE_PLAY_SERVICE_ACCOUNT_JSON": "{}"})
        for exported, counter, expected in (("123", "", "123"), ("", "34", "34")):
            for saved in ("", "123", "99"):
                with self.subTest(exported=exported, counter=counter, saved=saved):
                    (self.root / "android/.env").write_text(f"ANDROID_VERSION_CODE='{saved}'\n")
                    write_artifact(self.root / "android/fixture.aab", int(expected))
                    env = dict(self.env, ANDROID_VERSION_CODE=exported, GITHUB_RUN_NUMBER=counter)
                    result = subprocess.run([str(helper)], cwd=self.root, env=env, text=True, capture_output=True)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertEqual((self.root / "android/version-code.txt").read_text(), expected)
                    self.assertTrue((self.root / "android/upload.json").is_file())

    def test_local_play_upload_requires_version_before_toolchain_setup(self):
        result = self.run_play_helper()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("ANDROID_VERSION_CODE", result.stderr)
        self.assertFalse((self.root / "calls.txt").exists())

    def test_play_upload_rejects_invalid_version_before_toolchain_setup(self):
        for name in ("ANDROID_VERSION_CODE", "GITHUB_RUN_NUMBER"):
            for value in ("0", "-1", "abc", "1.5", "2100000001", "999999999999999999999"):
                with self.subTest(name=name, value=value):
                    self.env[name] = value
                    result = self.run_play_helper()
                    self.assertNotEqual(result.returncode, 0)
                    self.assertIn("2100000000", result.stderr)
                    self.assertFalse((self.root / "calls.txt").exists())
            self.env.pop(name)

    def test_play_upload_accepts_explicit_version_or_ci_counter(self):
        for values in ({"ANDROID_VERSION_CODE": "1"},
                       {"ANDROID_VERSION_CODE": "2100000000"},
                       {"GITHUB_RUN_NUMBER": "12"},
                       {"ANDROID_VERSION_CODE": "77", "GITHUB_RUN_NUMBER": "invalid"}):
            with self.subTest(values=values):
                self.env.update(values)
                result = self.run_play_helper()
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("exec fastlane android play_beta", (self.root / "calls.txt").read_text())
                for name in values:
                    self.env.pop(name)

    def test_play_upload_loads_explicit_version_from_private_env(self):
        (self.root / "android/.env.local").write_text("ANDROID_VERSION_CODE=77\n")
        result = self.run_play_helper()
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_play_build_only_allows_default_local_version(self):
        result = self.run_play_helper("--build-only")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("exec fastlane android build_bundle", (self.root / "calls.txt").read_text())

    def test_play_skip_build_selects_upload_only_lane(self):
        self.env["GITHUB_RUN_NUMBER"] = "42"
        result = self.run_play_helper("--skip-build")
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("exec fastlane android upload_beta", (self.root / "calls.txt").read_text())

    def test_play_rejects_conflicting_build_options(self):
        for arguments in (["--build-only", "--skip-build"],
                          ["--skip-build", "--build-only"]):
            result = self.run_play_helper(*arguments)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("cannot be combined", result.stderr)
            self.assertFalse((self.root / "calls.txt").exists())


if __name__ == "__main__":
    unittest.main()
