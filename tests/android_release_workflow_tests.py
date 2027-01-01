#!/usr/bin/env python3
import json
import os
import re
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path
from android_folder_picker_lifecycle_tests import method
from support.android_manifest import write_artifact


ROOT = Path(__file__).resolve().parents[1]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


class AndroidReleaseWorkflowTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.gradle = read("android/app/build.gradle")
        cls.cmake = read("CMakeLists.txt")
        cls.vcpkg_manifest = json.loads(read("vcpkg.json"))
        cls.luajit_overlay = read("vcpkg-overlays/luajit/portfile.cmake")
        cls.root_gradle = read("android/build.gradle")
        cls.lint_config = read("android/app/lint.xml")
        cls.workflow = read(".github/workflows/android-play-deploy.yml")
        cls.deploy_script = read("scripts/android_firebase_deploy.sh")
        cls.android_readme = read("android/README.md")
        cls.manifest = read("android/app/src/main/AndroidManifest.xml")
        cls.activity = read(
            "android/app/src/main/java/com/snurhythm/asobmashow/"
            "AsoBMaShowActivity.java"
        )
        cls.music_service = read(
            "android/app/src/main/java/com/snurhythm/asobmashow/"
            "AsoBMaShowMusicService.java"
        )
        cls.sqlite_raii = read("src/repositories/SqliteRAII.h")
        cls.android_natives = read("src/AndroidNatives.cpp")
        cls.credential_backend = read("src/ir/IrCredentialBackend.cpp")
        cls.sdl_hid_manager = read(
            "SDL/android-project/app/src/main/java/org/libsdl/app/"
            "HIDDeviceManager.java"
        )

    def test_android_links_archive_and_codec_registrations(self):
        block = re.search(r'if\(ANDROID\)\n    # Keep 7-Zip.*?\nendif\(\)', self.cmake, re.S)
        self.assertIsNotNone(block, "Android must retain the side-effect-only 7-Zip registrations")
        for name in ("7zRegister.cpp.o", "LzmaRegister.cpp.o", "Lzma2Register.cpp.o",
                     "DeltaFilter.cpp.o", "RarHandler.cpp.o", "Rar5Handler.cpp.o",
                     "RarCodecsRegister.cpp.o"):
            self.assertIn(name, block.group(0))
        self.assertIn("target_sources(main PRIVATE", block.group(0))

    def test_android_release_toolchain_meets_api_36_policy(self):
        self.assertRegex(self.gradle, r"(?m)^\s*compileSdk 36$")
        self.assertRegex(self.gradle, r"(?m)^\s*targetSdk 36$")
        self.assertIn(
            "id 'com.android.application' version '8.10.1' apply false",
            self.root_gradle,
        )
        self.assertIn("28.2.13676358", self.gradle)
        self.assertIn("source.properties", self.gradle)
        self.assertIn("Pkg.Revision", self.gradle)
        self.assertNotIn("file(androidNdkRoot).name", self.gradle)
        self.assertRegex(self.gradle, r"(?m)^\s*ndkPath androidNdkRoot$")

        wrapper = ROOT / "android/gradle/wrapper/gradle-wrapper.properties"
        self.assertTrue(wrapper.is_file(), "repository-owned Gradle wrapper is missing")
        wrapper_properties = wrapper.read_text(encoding="utf-8")
        self.assertIn("gradle-8.11.1-bin.zip", wrapper_properties)
        self.assertIn(
            "distributionSha256Sum="
            "f397b287023acdba1e9f6fc5ea72d22dd63669d59ed4a289a29b1a76eee151c6",
            wrapper_properties,
        )

    def test_android_import_results_keep_the_originating_token_and_type(self):
        worker = self.activity.split("private void startNextPendingImportCopyLocked()", 1)[1]
        worker = worker.split("private Uri archiveUriFromIntent", 1)[0]
        self.assertIn("nativeBeginChartImport(request.token, request.isTree, request.moveSource)", worker)
        self.assertIn("nativeFinishChartImport(request.token, request.isTree", worker)
        self.assertNotIn("pendingArchiveImportResults", self.activity)
        platform = read("src/library/ChartLibraryPlatform.cpp")
        self.assertNotIn("pendingImports.front()", platform)

    def test_android_copy_checkpoints_cover_storage_and_destroy(self):
        copying = self.activity.split("private String copyArchiveUriToInternalStorage", 1)[1]
        copying = copying.split("private File uniqueFile", 1)[0]
        folder_copy = read("android/app/src/main/java/com/snurhythm/asobmashow/ChartFolderImport.java")
        self.assertIn("control.copy(copiedInput, stream,", folder_copy)
        self.assertIn("ChartFolderImport.run", copying)
        self.assertIn("control.checkpoint()", copying)
        self.assertIn("ChartImportCopyControl control", copying)
        destruction = self.activity.split("protected void onDestroy()", 1)[1]
        destruction = destruction.split("public void setOrientationBis", 1)[0]
        self.assertIn("cancelPendingChartImports()", destruction)

    def test_android_copy_control_behavior(self):
        source = ROOT / "android/app/src/main/java/com/snurhythm/asobmashow/ChartImportCopyControl.java"
        self.assertTrue(source.is_file(), "Android copies need a pause/cancel-aware storage boundary")
        java_home = os.environ.get("JAVA_HOME")
        configured_java_home = bool(java_home)
        if not java_home and Path("/usr/libexec/java_home").is_file():
            try:
                java_home = subprocess.check_output(
                    ["/usr/libexec/java_home", "-v", "17"], text=True,
                    stderr=subprocess.DEVNULL, timeout=5,
                ).strip()
            except (OSError, subprocess.SubprocessError):
                java_home = None
        suffix = ".exe" if os.name == "nt" else ""
        candidates = []
        if java_home:
            candidates.append(tuple(str(Path(java_home) / "bin" / (name + suffix))
                                    for name in ("javac", "java")))
        if not configured_java_home:
            candidates.append((shutil.which("javac"), shutil.which("java")))
        for javac, java in candidates:
            versions = []
            try:
                for executable in (javac, java):
                    if not executable or not Path(executable).is_file():
                        break
                    output = subprocess.check_output(
                        [executable, "-version"], text=True,
                        stderr=subprocess.STDOUT, timeout=5,
                    )
                    version = re.search(r'(?:version "|javac\s+)(?:1\.)?(\d+)', output)
                    if not version:
                        break
                    versions.append(int(version.group(1)))
            except (OSError, subprocess.SubprocessError):
                continue
            if len(versions) == 2 and versions[0] >= 8 and versions[1] >= versions[0]:
                break
        else:
            if configured_java_home:
                self.fail("JAVA_HOME must provide a working Java 8+ compiler and compatible runtime")
            self.skipTest("No working Java 8+ compiler and compatible runtime found")
        with tempfile.TemporaryDirectory() as output:
            signatures = ("private String copyArchiveUriToInternalStorage(",
                          "private File uniqueFile(", "private void deleteRecursively(",
                          "private String sanitizeFileName(")
            methods = "\n".join(method(self.activity, signature) for signature in signatures)
            fixture = read("tests/java/AndroidArchiveCopyActivityFixture.java")
            generated = Path(output) / "AndroidArchiveCopyActivityFixture.java"
            generated.write_text(fixture.replace("ACTIVITY_METHODS", methods))
            subprocess.run(
                [javac, "-d", output, str(source),
                 str(ROOT / "tests/java/ChartImportCopyControlTests.java"), str(generated)],
                check=True,
            )
            subprocess.run(
                [java, "-cp", output, "com.snurhythm.asobmashow.ChartImportCopyControlTests"],
                check=True,
                timeout=15,
            )
            subprocess.run(
                [java, "-cp", output, "com.snurhythm.asobmashow.AndroidArchiveCopyActivityFixture",
                 str(Path(output) / "private-files")], check=True, timeout=15,
            )

    def test_destroyed_import_picker_cannot_wait_or_enqueue(self):
        picker = method(self.activity, "private String pickForImport(")
        self.assertIn("pendingArchiveImportsDestroyed", picker)
        self.assertLess(picker.index("folderPickerRequests.cancelled(request.cancelled)"),
                        picker.index("startPendingImportCopy"))
        queue = method(self.activity, "private String startPendingImportCopy(")
        self.assertLess(queue.index("pendingArchiveImportsDestroyed"), queue.index(".addLast("))
        for callback in ("protected void onActivityResult(", "private void handleArchiveImportIntent("):
            body = method(self.activity, callback)
            self.assertNotIn("getContentResolver()", body)
            self.assertNotIn("ArchiveImportMetadata.read", body)
        worker = method(self.activity, "private void startNextPendingImportCopyLocked(")
        self.assertLess(worker.index("new Thread("), worker.index("ArchiveImportMetadata.read"))
        self.assertLess(worker.index("ArchiveImportMetadata.read"), worker.index("prepareArchiveImport("))

    def test_android_release_entrypoints_use_repository_wrapper(self):
        expected_wrapper = "android/gradlew"
        self.assertIn(expected_wrapper, self.deploy_script)
        self.assertNotIn("SDL/android-project/gradlew", self.deploy_script)
        self.assertIn(expected_wrapper, self.workflow)
        self.assertNotIn("SDL/android-project/gradlew", self.workflow)
        self.assertIn(expected_wrapper, self.android_readme)
        self.assertTrue((ROOT / expected_wrapper).is_file())

    def test_android_file_access_flavors_are_independent_of_distribution(self):
        self.assertIn("flavorDimensions 'fileAccess'", self.gradle)
        for flavor, enabled in (("restricted_file_access", "false"),
                                ("all_file_access", "true")):
            body = re.search(r"\b" + flavor + r"\s*\{([^}]+)\}", self.gradle)
            self.assertIsNotNone(body)
            self.assertIn("dimension 'fileAccess'", body.group(1))
            self.assertIn(
                "buildConfigField 'boolean', 'ASOBMSHOW_MANAGE_EXTERNAL_STORAGE', "
                f"'{enabled}'", body.group(1),
            )
        self.assertNotRegex(self.gradle, r"(?m)^\s*(?:play|firebase)\s*\{")
        self.assertNotIn("android.permission.MANAGE_EXTERNAL_STORAGE", self.manifest)
        self.assertIn("android.permission.MANAGE_EXTERNAL_STORAGE",
                      read("android/app/src/all_file_access/AndroidManifest.xml"))
        self.assertIn('VARIANT="restricted_file_accessRelease"', self.deploy_script)
        self.assertIn("android_firebase_deploy.sh --variant restricted_file_accessRelease",
                      self.workflow)

    def test_android_variant_tasks_and_artifacts_preserve_underscores(self):
        functions = self.deploy_script.split("variant_task_name() {", 1)[1]
        functions = "variant_task_name() {" + functions.split("run_gradle_build() {", 1)[0]
        command = (functions + '\nVARIANT="$1"\nANDROID_DIR="$2"\nAPK_PATH=""\n'
                   'BUILD_BUNDLE=0\nvariant_task_name\nartifact_path_for_variant\n')
        for flavor in ("restricted_file_access", "all_file_access"):
            for build_type in ("Debug", "Release"):
                with self.subTest(flavor=flavor, build_type=build_type):
                    variant = flavor + build_type
                    output = subprocess.check_output(
                        ["bash", "-c", command, "variant-fixture", variant, "/fixture/android"],
                        text=True,
                    ).splitlines()
                    self.assertEqual(output, [
                        "assemble" + variant[0].upper() + variant[1:],
                        f"/fixture/android/app/build/outputs/apk/{flavor}/"
                        f"{build_type.lower()}/app-{flavor}-{build_type.lower()}.apk",
                    ])

    def test_gradle_configures_only_the_app_without_disabling_host_tests(self):
        native = self.gradle.split("targets 'main'", 1)[1].split("signingConfigs", 1)[0]
        self.assertIn("'-DASOBMASHOW_BUILD_TESTS=OFF'", native)
        self.assertIn("if (ASOBMASHOW_BUILD_TESTS AND BUILD_TESTING)", self.cmake)

    def test_android_build_enables_lua_skin_runtime(self):
        self.assertIn(
            "'-DASOBMASHOW_ENABLE_LUA_GAMEPLAY_SKINS=ON'",
            self.gradle,
        )
        self.assertIn("luajit", self.vcpkg_manifest["dependencies"])
        self.assertIn(
            "find_path(LUAJIT_ANDROID_INCLUDE_DIR",
            self.cmake,
        )
        self.assertIn("PATH_SUFFIXES luajit-2.1", self.cmake)
        self.assertIn("if(VCPKG_TARGET_IS_ANDROID)", self.luajit_overlay)
        self.assertIn(
            "elseif(VCPKG_TARGET_IS_LINUX OR VCPKG_TARGET_IS_ANDROID)",
            self.luajit_overlay,
        )
        self.assertIn(
            'file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/tools")',
            self.luajit_overlay,
        )
        self.assertIn("set(VCPKG_FIXUP_ELF_RPATH OFF)", self.luajit_overlay)

    def test_android_sqlite_snapshots_use_private_cache(self):
        self.assertIn("GetAndroidCacheDir()", self.sqlite_raii)
        self.assertRegex(
            self.sqlite_raii,
            r"(?s)#if TARGET_OS_ANDROID.*GetAndroidCacheDir\(\).*#else.*"
            r"temp_directory_path",
        )

    def test_android_ir_credentials_use_private_files_and_migrate(self):
        android_factory = self.credential_backend.split(
            "std::unique_ptr<IrCredentialBackend> CreatePlatformIrCredentialBackend",
            1,
        )[1]
        self.assertIn("GetAndroidInternalFilesDir()", android_factory)
        self.assertIn("requiresLegacyFileMigration", self.credential_backend)
        internal_files = self.android_natives.split(
            "std::string GetAndroidInternalFilesDir()", 1
        )[1].split("std::string GetAndroidCacheDir()", 1)[0]
        self.assertNotIn("GetAndroidExternalFilesDir()", internal_files)

    def test_android_credentials_and_reminders_are_excluded_from_backup_and_transfer(self):
        android_namespace = "http://schemas.android.com/apk/res/android"
        application = ET.fromstring(self.manifest).find("application")
        self.assertIsNotNone(application)
        self.assertEqual(
            application.get(f"{{{android_namespace}}}allowBackup"), "true"
        )
        self.assertEqual(
            application.get(f"{{{android_namespace}}}fullBackupContent"),
            "@xml/backup_rules",
        )
        self.assertEqual(
            application.get(f"{{{android_namespace}}}dataExtractionRules"),
            "@xml/data_extraction_rules",
        )
        self.assertEqual(
            application.get(f"{{{android_namespace}}}backupAgent"),
            ".AsoBMaShowBackupAgent",
        )

        expected_exclusions = {
            ("file", "profiles"),
            ("sharedpref", "kombo_notifications.xml"),
            ("sharedpref", "pending-tree-releases.xml"),
            ("root", "app_webview_bms_browser"),
        }
        legacy_rules = ET.parse(
            ROOT / "android/app/src/main/res/xml/backup_rules.xml"
        ).getroot()
        self.assertEqual(legacy_rules.tag, "full-backup-content")
        self.assertEqual(
            {(node.get("domain"), node.get("path")) for node in legacy_rules},
            expected_exclusions,
        )

        extraction_rules = ET.parse(
            ROOT / "android/app/src/main/res/xml/data_extraction_rules.xml"
        ).getroot()
        self.assertEqual(extraction_rules.tag, "data-extraction-rules")
        for section_name in ("cloud-backup", "device-transfer"):
            section = extraction_rules.find(section_name)
            self.assertIsNotNone(section)
            self.assertEqual(
                {
                    (node.get("domain"), node.get("path"))
                    for node in section.findall("exclude")
                },
                expected_exclusions,
            )

    def test_android_download_redirects_cannot_downgrade_https_to_http(self):
        self.assertIn(
            'requireHttps && !"https".equalsIgnoreCase(redirectUrl.getProtocol())',
            self.activity,
        )
        self.assertIn(
            'throw new IOException("HTTPS download redirected to insecure HTTP.")',
            self.activity,
        )
        self.assertNotIn(
            'requireHttps = requireHttps || "https".equalsIgnoreCase(redirectProtocol)',
            self.activity,
        )

    def test_android_artifact_upload_does_not_require_build_toolchains(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            (root / "scripts").mkdir()
            (root / "android").mkdir()
            script = root / "scripts/android_firebase_deploy.sh"
            shutil.copy(ROOT / script.relative_to(root), script)
            apk = root / "fixture.apk"
            write_artifact(apk, 1)
            identity = ROOT / "scripts/android_artifact_identity.py"
            shutil.copy(identity, script.parent)
            firebase = root / "firebase-fixture"
            firebase.write_text('#!/bin/sh\nprintf "%s\\n" "$@" > firebase-args\n')
            firebase.chmod(0o755)
            (root / "firebase").write_text("#!/bin/sh\nexit 99\n")
            (root / "firebase").chmod(0o755)
            (root / ".env").write_text(
                "FIREBASE_CLI_BIN=firebase\nFIREBASE_APP_DISTRIBUTION_GROUPS=internal\n"
                "FIREBASE_APP_DISTRIBUTION_TESTERS=''\nFIREBASE_PROJECT=old\n"
                "FIREBASE_ANDROID_APP_ID=old\nFIREBASE_APP_DISTRIBUTION_RELEASE_NOTES=old\n"
            )
            result = subprocess.run(
                [str(script), "--skip-build", "--apk", str(apk),
                 "--variant", "restricted_file_accessDebug", "--firebase-cli", str(firebase),
                 "--groups", "qa", "--testers", "qa@example.invalid", "--app-id", "fixture",
                 "--release-notes", "Testing 1=2", "--project", "project"],
                cwd=root, env={"HOME": temporary, "PATH": f"{root}:/usr/bin:/bin",
                               "GITHUB_SHA": "test", "GITHUB_HEAD_REF": "branch",
                               "FIREBASE_TOKEN": "fixture-token"},
                text=True, capture_output=True,
            )
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual((root / "firebase-args").read_text().splitlines(), [
                "appdistribution:distribute", str(apk), "--app", "fixture",
                "--release-notes", "Testing 1=2", "--groups", "qa", "--testers",
                "qa@example.invalid", "--project", "project", "--token", "fixture-token",
            ])
            self.assertNotIn("fixture-token", result.stdout + result.stderr)
            (root / "firebase-args").unlink()
            for version, package in ((2, "com.snurhythm.asobmashow"), (1, "wrong.package")):
                write_artifact(apk, version, package)
                rejected = subprocess.run(result.args, env={"HOME": temporary, "PATH": f"{root}:/usr/bin:/bin",
                                                            "GITHUB_SHA": "test", "GITHUB_HEAD_REF": "branch",
                                                            "FIREBASE_TOKEN": "fixture-token"},
                                          cwd=root, text=True, capture_output=True)
                self.assertNotEqual(rejected.returncode, 0)
                self.assertIn("identity mismatch", rejected.stderr)
                self.assertFalse((root / "firebase-args").exists())

    def test_android_lint_is_fatal_and_runs_before_firebase_deploy(self):
        self.assertIn("abortOnError true", self.gradle)
        self.assertNotIn("abortOnError false", self.gradle)
        self.assertRegex(self.gradle, r"lintConfig\s+file\(['\"]lint\.xml['\"]\)")
        self.assertTrue((ROOT / "android/app/lint.xml").is_file())
        ignored_paths = re.findall(
            r'<ignore path="([^"]+)"', self.lint_config
        )
        self.assertEqual(
            ignored_paths,
            [
                "../../SDL/android-project/app/src/main/java/org/libsdl/app/"
                "HIDDeviceBLESteamController.java",
                "../../SDL/android-project/app/src/main/java/org/libsdl/app/"
                "HIDDeviceManager.java",
                "../../SDL/android-project/app/src/main/java/org/libsdl/app/"
                "SDLAudioManager.java",
            ],
        )

        android_job = self.workflow.split("  android-release:", 1)[1]
        self.assertIn(
            "android/gradlew -p android lintRestricted_file_accessDebug",
            android_job,
        )
        lint_index = android_job.index("lintRestricted_file_accessDebug")
        deploy_index = android_job.index("android_firebase_deploy.sh")
        self.assertLess(lint_index, deploy_index)

    def test_notification_permission_is_declared_requested_and_checked(self):
        self.assertIn("android.permission.POST_NOTIFICATIONS", self.manifest)
        self.assertIn("requestPermissions", self.activity)
        self.assertIn("Manifest.permission.POST_NOTIFICATIONS", self.activity)
        self.assertIn("checkSelfPermission", self.music_service)
        self.assertIn("Manifest.permission.POST_NOTIFICATIONS", self.music_service)

    def test_only_durable_add_folder_access_is_persisted(self):
        permission_calls = re.findall(
            r"takePersistableUriPermission\(\s*\w+,\s*([^\)]+)\)",
            self.activity,
        )
        self.assertEqual(
            permission_calls,
            [
                "Intent.FLAG_GRANT_READ_URI_PERMISSION",
            ],
        )

    def test_sdl_dynamic_receivers_are_android_13_compatible(self):
        # SDL3 uses guarded platform calls rather than the old SDL2 compat helper.
        for receiver in ("mUsbBroadcast", "mBluetoothBroadcast"):
            self.assertRegex(
                self.sdl_hid_manager,
                r"if \(Build.VERSION.SDK_INT >= 33\) \{[^}]*"
                rf"registerReceiver\({receiver}, filter, Context.RECEIVER_EXPORTED\);"
                r"\s*\} else \{\s*"
                rf"mContext.registerReceiver\({receiver}, filter\);",
            )

    def test_sdl_api_29_motion_listener_is_guarded(self):
        activity = read("SDL/android-project/app/src/main/java/org/libsdl/app/SDLActivity.java")
        factory = method(activity, "public static SDLGenericMotionListener_API14 getMotionListener()")
        self.assertRegex(
            factory,
            r"if \(Build.VERSION.SDK_INT >= 29[^\n]*\{\s*"
            r"mMotionListener = new SDLGenericMotionListener_API29\(\);",
        )


if __name__ == "__main__":
    unittest.main()
