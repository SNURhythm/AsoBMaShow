#!/usr/bin/env python3
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]


def read(relative_path: str) -> str:
    return (ROOT / relative_path).read_text(encoding="utf-8")


class CrossPlatformReleaseContractTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cmake = read("CMakeLists.txt")
        cls.src_cmake = read("src/CMakeLists.txt")
        cls.skin_cmake = read("src/skin/CMakeLists.txt")
        cls.gitmodules = read(".gitmodules")
        cls.xcode_project = read(
            "ios/Xcode/AsoBMaShow/AsoBMaShow.xcodeproj/project.pbxproj"
        )
        cls.info_plist = read("Info.plist")
        cls.macos_init = read("scripts/macos_init.sh")
        cls.macos_workflow = read(".github/workflows/macos-build.yml")
        cls.android_workflow = read(".github/workflows/android-play-deploy.yml")
        cls.android_gradle = read("android/app/build.gradle")
        cls.android_manifest = read("android/app/src/main/AndroidManifest.xml")
        cls.android_deploy = read("scripts/android_firebase_deploy.sh")
        cls.main = read("src/main.cpp")
        cls.audio_decoder = read("src/audio/decoder.cpp")
        cls.replay_store = read("src/replay/ReplayFileStore.cpp")
        cls.curl_raii = read("src/CurlRAII.h")
        cls.difficulty_importer = read("src/DifficultyTableImporter.cpp")
        cls.android_natives_header = read("src/AndroidNatives.h")
        cls.android_natives = read("src/AndroidNatives.cpp")
        cls.android_activity = read(
            "android/app/src/main/java/com/snurhythm/asobmashow/"
            "AsoBMaShowActivity.java"
        )
        cls.ios_natives_header = read("src/iOSNatives.hpp")
        cls.ios_natives = read("src/iOSNatives.mm")
        cls.sqlite_header = read("src/sqlite3.h")
        cls.macos_triplet = read("vcpkg-triplets/arm64-osx-asobmashow.cmake")
        cls.vcpkg_manifest = json.loads(read("vcpkg.json"))
        cls.play_skin_state_bridge = read(
            "src/skin/beatoraja/PlaySkinStateBridge.cpp"
        )
        cls.skin_2d_renderer = read("src/skin/beatoraja/Skin2DRenderer.cpp")
        cls.skin_destination_evaluator = read(
            "src/skin/beatoraja/SkinDestinationEvaluator.cpp"
        )
        cls.msvc_test_diagnostics = read("tests/support/MsvcTestDiagnostics.cpp")

    def test_vendored_sqlite_includes_audited_memory_safety_fixes(self):
        version_match = re.search(
            r"^#define SQLITE_VERSION_NUMBER\s+(\d+)$",
            self.sqlite_header,
            flags=re.MULTILINE,
        )
        self.assertIsNotNone(version_match)
        self.assertGreaterEqual(int(version_match.group(1)), 3_053_004)

    def test_download_redirects_cannot_downgrade_https_to_http(self):
        self.assertIn("CurlRedirectProtocolsForInitialUrl", self.curl_raii)
        for source in (self.difficulty_importer,):
            # Audit each request before execution, including newly added probes.
            requests = re.findall(
                r"curl_easy_setopt\(curl\.get\(\), CURLOPT_URL,.*?"
                r"curl_easy_perform\(curl\.get\(\)\)",
                source,
                flags=re.DOTALL,
            )
            self.assertTrue(requests, "No curl requests found to audit")
            for request in requests:
                with self.subTest(request=request):
                    self.assertRegex(
                        request,
                        r"CURLOPT_REDIR_PROTOCOLS_STR,\s*"
                        r"CurlRedirectProtocolsForInitialUrl\(url\)",
                    )
        self.assertIn("AsoHttpsRedirectDelegate", self.ios_natives)
        self.assertIn("rejectedInsecureRedirect", self.ios_natives)
        self.assertIn(
            'HTTPS download redirected to insecure HTTP.', self.ios_natives
        )
        self.assertNotIn(
            "requireHttps = requireHttps || [scheme isEqualToString:@\"https\"]",
            self.ios_natives,
        )
        for function_name, next_function_name in (
            ("bool DownloadURLTextIOS", "bool PostURLTextIOS"),
            ("bool PostURLTextIOS", "bool DownloadURLBinaryIOS"),
        ):
            function = self.ios_natives.split(function_name, 1)[1].split(
                next_function_name, 1
            )[0]
            self.assertNotIn("sharedSession", function)

    def test_mobile_difficulty_table_downloads_observe_task_checkpoints(self):
        self.assertIn("IOSDownloadCheckpoint", self.ios_natives_header)
        ios_text_download = self.ios_natives.split(
            "bool RequestURLTextIOS", 1
        )[1].split("bool DownloadURLTextIOS", 1)[0]
        self.assertIn("checkpoint()", ios_text_download)
        self.assertIn("[task suspend]", ios_text_download)
        self.assertIn("[task resume]", ios_text_download)

        self.assertIn("AndroidDownloadCheckpoint", self.android_natives_header)
        self.assertIn("nativeDownloadUrlTextCheckpoint", self.android_natives)
        self.assertIn("nativeDownloadUrlTextPauseRequested", self.android_natives)
        android_text_download = self.android_activity.split(
            "public String downloadUrlText", 1
        )[1].split("public String postUrlText", 1)[0]
        self.assertIn("checkpointToken", android_text_download)
        self.assertIn("pauseMonitor", android_text_download)
        self.assertIn("nativeDownloadUrlTextPauseRequested", android_text_download)
        read_text_response = self.android_activity.split(
            "private String readTextResponse", 1
        )[1].split("private void copyBinaryResponse", 1)[0]
        self.assertIn("nativeDownloadUrlTextCheckpoint", read_text_response)

        fetch_url_text = self.difficulty_importer.split(
            "std::optional<std::string> fetchUrlText", 1
        )[1].split("\n}\n", 1)[0]
        ios_import = fetch_url_text.split(
            "#if TARGET_OS_IOS || TARGET_OS_SIMULATOR", 1
        )[1].split("#elif TARGET_OS_ANDROID", 1)[0]
        android_import = fetch_url_text.split(
            "#elif TARGET_OS_ANDROID", 1
        )[1].split("#else", 1)[0]
        self.assertIn("checkpoint", ios_import)
        self.assertIn("checkpoint", android_import)

    def test_release_contract_targets_keep_transitive_dependencies_and_feature_guards(self):
        redirect_target = self.cmake.split(
            "if (NOT IOS)\n        add_executable(curl_redirect_policy_tests", 1
        )[1].split("    endif()", 1)[0]
        self.assertIn(
            "target_link_libraries(curl_redirect_policy_tests PRIVATE CURL::libcurl)",
            redirect_target,
        )
        self.assertIn(
            "if (TARGET curl_redirect_policy_tests)\n"
            "        asobmashow_register_test(curl_redirect_policy_tests)",
            self.cmake,
        )
        self.assertIn(
            "if (TARGET beatoraja_skin_model_tests)\n"
            "        add_test(NAME beatoraja_gameplay_skin_ledger",
            self.cmake,
        )
        self.assertIn(
            "if (TARGET json_gameplay_skin_decoder_tests)\n"
            "        add_test(NAME beatoraja_gameplay_skin_ledger_evidence_contract",
            self.cmake,
        )

    def test_music_select_ledger_evidence_contract_is_registered_after_configure(self):
        target_declaration = self.cmake.index(
            "add_executable(gameplay_skin_traits_tests"
        )
        evidence_registration = self.cmake.index(
            "add_test(NAME beatoraja_music_select_skin_ledger_evidence_contract"
        )
        self.assertGreater(
            evidence_registration,
            target_declaration,
            "the evidence test must be registered only after its CMake target exists",
        )

    def test_music_select_toolbar_persistence_is_registered_in_ctest(self):
        target_declaration = self.cmake.index(
            "add_executable(application_ui_state_store_tests"
        )
        registration = "asobmashow_register_test(application_ui_state_store_tests)"
        self.assertIn(
            registration,
            self.cmake,
            "toolbar persistence must be exercised by the normal CTest suite",
        )
        test_registration = self.cmake.index(registration)
        self.assertGreater(
            test_registration,
            target_declaration,
            "toolbar persistence must be exercised by the normal CTest suite",
        )

    def test_result_persistence_wrapper_ignores_inherited_cdpath(self):
        with tempfile.TemporaryDirectory() as temporary:
            Path(temporary, "scripts").mkdir()
            environment = os.environ.copy()
            environment["CDPATH"] = temporary
            result = subprocess.run(
                ["/bin/sh", "scripts/check_result_persistence_flow.sh"],
                cwd=ROOT,
                env=environment,
                text=True,
                capture_output=True,
            )

        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_public_version_is_0_0_1_on_desktop_and_android(self):
        self.assertRegex(
            self.cmake,
            r"project\(AsoBMaShow VERSION 0\.0\.1 LANGUAGES C CXX\)",
        )
        self.assertIn("<string>@PROJECT_VERSION@</string>", self.info_plist)
        self.assertIn("findProperty('androidVersionName') ?: '0.0.1'", self.android_gradle)
        self.assertIn(
            '"-DASOBMASHOW_APPLICATION_VERSION=${androidVersionNameText}"',
            self.android_gradle,
        )
        self.assertIn(
            'ASOBMASHOW_APPLICATION_VERSION "${PROJECT_VERSION}" CACHE STRING',
            self.cmake,
        )
        self.assertIn('export ANDROID_VERSION_NAME="0.0.1"', self.android_deploy)
        self.assertNotIn('ANDROID_VERSION_NAME="1.0.${ANDROID_VERSION_CODE}"', self.android_deploy)

    def test_android_version_code_uses_ci_counter_or_local_default(self):
        version_function = self.android_deploy.split(
            "android_default_version_code()", 1
        )[1].split("apply_cli_overrides()", 1)[0]
        version_function = "android_default_version_code()" + version_function
        for run_number, expected in ((None, 1), ("", 1), ("1", 1), ("2", 2), ("345", 345)):
            with self.subTest(run_number=run_number):
                environment = os.environ.copy()
                environment.pop("GITHUB_RUN_NUMBER", None)
                if run_number is not None:
                    environment["GITHUB_RUN_NUMBER"] = run_number
                command = version_function + '\nandroid_default_version_code\n'
                result = subprocess.run(["bash", "-c", command], env=environment,
                                        text=True, capture_output=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(result.stdout.strip(), str(expected))

        android_job = self.android_workflow.split("  android-release:", 1)[1]
        self.assertIn("group: android-google-play", android_job)
        self.assertIn("cancel-in-progress: false", android_job)

    def test_android_enables_libcxx_stop_token_support(self):
        android_target = self.cmake.split(
            "target_sources(main PRIVATE "
            "$<TARGET_OBJECTS:asobmashow_build_identity>)",
            1,
        )[1].split("endif()", 1)[0]
        self.assertIn("_LIBCPP_ENABLE_EXPERIMENTAL", android_target)

    def test_java_pattern_backend_is_repo_owned_on_cmake_platforms_and_foundation_on_ios(self):
        self.assertIn('[submodule "third_party/pcre2"]', self.gitmodules)
        self.assertIn(
            "url = https://github.com/PCRE2Project/pcre2.git", self.gitmodules
        )
        self.assertIn("if(NOT IOS)", self.cmake)
        self.assertIn(
            "add_subdirectory(third_party/pcre2 EXCLUDE_FROM_ALL)", self.cmake
        )
        self.assertIn(
            "target_link_libraries(${target_name} PRIVATE pcre2-8-static)",
            self.cmake,
        )
        self.assertIn("LuaSkinJavaPatternPcre2.cpp", self.cmake)
        self.assertIn("LuaSkinJavaPatternFoundation.mm", self.cmake)
        self.assertIn("asobmashow_enable_lua_skin_java_pattern(main)", self.skin_cmake)
        self.assertIn("PBXFileSystemSynchronizedRootGroup", self.xcode_project)
        self.assertNotIn(
            "skin/beatoraja/LuaSkinJavaPatternFoundation.mm,",
            self.xcode_project.split("membershipExceptions = (", 1)[1].split(")", 1)[0],
        )

    def test_android_launcher_uses_the_approved_application_icon(self):
        self.assertIn('android:icon="@mipmap/ic_launcher"', self.android_manifest)
        icon = ROOT / "android/app/src/main/res/mipmap-xxxhdpi/ic_launcher.png"
        self.assertTrue(icon.is_file())
        self.assertGreater(icon.stat().st_size, 1024)

    def test_macos_release_has_an_explicit_overridable_minimum(self):
        self.assertIn(
            'MACOS_DEPLOYMENT_TARGET="${ASOBMASHOW_MACOS_DEPLOYMENT_TARGET:-13.0}"',
            self.macos_init,
        )
        self.assertIn('export MACOSX_DEPLOYMENT_TARGET="${MACOS_DEPLOYMENT_TARGET}"', self.macos_init)
        self.assertIn('-DCMAKE_OSX_DEPLOYMENT_TARGET="${MACOS_DEPLOYMENT_TARGET}"', self.macos_init)
        self.assertIn("-DVCPKG_TARGET_TRIPLET=arm64-osx-asobmashow", self.macos_init)
        self.assertIn('-DVCPKG_OVERLAY_TRIPLETS="${ROOT_DIR}/vcpkg-triplets"', self.macos_init)
        self.assertIn('set(VCPKG_OSX_DEPLOYMENT_TARGET "12.0")', self.macos_triplet)

    def test_macos_bundle_uses_imported_zlib_and_an_icon(self):
        self.assertIn("find_package(ZLIB REQUIRED)", self.cmake)
        self.assertIn("ZLIB::ZLIB", self.cmake)
        self.assertNotRegex(self.cmake, r"\bbz2 z iconv\b")
        self.assertIn("$<$<CONFIG:Release>:LINKER:-fatal_warnings>", self.cmake)
        static_release_bundle_guard = (
            'if (BUILD_MACOS_BUNDLE\n'
            '        AND CMAKE_BUILD_TYPE STREQUAL "Release"\n'
            '        AND VCPKG_TARGET_TRIPLET STREQUAL "arm64-osx-asobmashow")'
        )
        self.assertIn(static_release_bundle_guard, self.cmake)
        guarded_rpath = self.cmake.split(static_release_bundle_guard, 1)[1].split(
            "endif()", 1
        )[0]
        self.assertIn(
            "set_target_properties(main PROPERTIES SKIP_BUILD_RPATH TRUE)",
            guarded_rpath,
        )
        self.assertIn("MACOSX_BUNDLE_ICON_FILE", self.cmake)
        self.assertIn("<key>CFBundleIconFile</key>", self.info_plist)
        self.assertIn("@MACOS_BUNDLE_ICON_FILE@", self.info_plist)

    def test_release_build_does_not_force_debug_information(self):
        common_non_msvc = self.cmake.split("if (MSVC)", 1)[1].split(
            "# ------------------------------------------------------------------------------\n# Dependency Management",
            1,
        )[0]
        self.assertNotRegex(common_non_msvc, r"add_compile_options\([^\)]*\s-g(?:\s|\))")

    def test_windows_executable_location_preserves_wide_paths_and_sdl_utf8_fallback(self):
        start = self.main.index("#ifdef _WIN32", self.main.index("std::filesystem::path exePath;"))
        windows = self.main[start:self.main.index("#elif TARGET_OS_IPHONE", start)]
        self.assertIn("GetModuleFileNameW(", windows)
        self.assertNotIn("GetModuleFileNameA(", windows)
        self.assertIn("exePathBuf.resize(", windows)
        self.assertIn("utf8_to_path_t(args[0])", windows)

    def test_msvc_parallel_builds_serialize_compiler_pdb_writes(self):
        msvc = self.cmake.split("if (MSVC)", 1)[1].split("else ()", 1)[0]
        self.assertRegex(msvc, r"add_compile_options\([^\)]*/MP")
        self.assertRegex(msvc, r"add_compile_options\([^\)]*/FS")

    def test_skin_runtime_integer_arithmetic_is_msvc_portable(self):
        for source in (
            self.play_skin_state_bridge,
            self.skin_2d_renderer,
            self.skin_destination_evaluator,
        ):
            self.assertNotIn("__int128", source)

    def test_msvc_test_failures_stay_in_the_cli(self):
        for token in (
            "_CrtSetReportMode",
            "_CRTDBG_FILE_STDERR",
            "_set_abort_behavior",
            "SEM_NOGPFAULTERRORBOX",
        ):
            self.assertIn(token, self.msvc_test_diagnostics)
        register_function = self.cmake.split(
            "function(asobmashow_register_test target_name)", 1
        )[1].split("endfunction()", 1)[0]
        self.assertIn("tests/support/MsvcTestDiagnostics.cpp", register_function)
        self.assertIn(
            "target_sources(skin_package_operation_service_tests PRIVATE",
            self.cmake,
        )
        self.assertIn(
            "target_sources(skin_commit_coordinator_tests PRIVATE", self.cmake
        )

    def test_msvc_app_failures_stay_in_the_cli(self):
        diagnostics_path = ROOT / "src/MsvcCliDiagnostics.cpp"
        self.assertTrue(diagnostics_path.is_file())
        diagnostics = diagnostics_path.read_text(encoding="utf-8")
        for token in (
            "_CrtSetReportMode",
            "_CRTDBG_FILE_STDERR",
            "_set_abort_behavior",
            "SEM_NOGPFAULTERRORBOX",
        ):
            self.assertIn(token, diagnostics)
        self.assertIn("MsvcCliDiagnostics.cpp", self.src_cmake)

    @unittest.skipUnless(sys.platform in ("darwin", "linux"), "uses the host C++ driver")
    def test_windows_browser_dispatch_preserves_unicode_and_percent_encoding(self):
        source = read("src/PlatformOpen.cpp")
        start = source.index("bool openExternalUrl(")
        function = source[start:source.index("} // namespace platform_open", start)]
        harness = r"""
#include "PlatformOpen.h"
#include <cassert>
#include <cstdint>
#undef TARGET_OS_OSX
#define TARGET_OS_OSX 0
#define TARGET_OS_ANDROID 0
#define _WIN32 1
using HINSTANCE = void *;
constexpr int SW_SHOWNORMAL = 1;
const std::string expected = "https://example.test/日本語?q=한글%20x";
const std::wstring wide = L"https://example.test/日本語?q=한글%20x";
std::wstring utf8_to_path_t(const std::string &text) {
  return text == expected ? wide : std::wstring{};
}
int calls = 0;
HINSTANCE ShellExecuteW(void *, const wchar_t *verb, const wchar_t *target,
                        void *, void *, int) {
  assert(std::wstring(verb) == L"open" && target == wide);
  ++calls;
  return reinterpret_cast<HINSTANCE>(33);
}
namespace platform_open {
IMPLEMENTATION
}
int main() {
  std::string error;
  assert(platform_open::openExternalUrl(expected, error));
  assert(!platform_open::openExternalUrl("https://example.test/\xff", error));
  assert(!error.empty() && calls == 1);
}
""".replace("IMPLEMENTATION", function)
        with tempfile.TemporaryDirectory() as directory:
            fixture = Path(directory) / "browser.cpp"
            fixture.write_text(harness, encoding="utf-8")
            binary = fixture.with_suffix("")
            subprocess.run(["c++", "-std=c++20", "-I", str(ROOT / "src"), str(fixture),
                            "-o", str(binary)], check=True)
            subprocess.run([str(binary)], check=True, timeout=15)

    def test_play_skin_session_archive_target_links_windows_system_libraries(self):
        session_target = self.cmake.split(
            "add_executable(play_skin_session_tests", 1
        )[1].split("add_executable(playfield_presentation_coordinator_tests", 1)[0]
        self.assertIn("src/ArchiveFile.cpp", session_target)
        windows_link = re.search(
            r"if\(WIN32\)\s*"
            r"target_link_libraries\(play_skin_session_tests PRIVATE"
            r"(?P<libraries>.*?)\)\s*else\(\)",
            session_target,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(windows_link)
        for library in ("shell32", "ole32"):
            self.assertRegex(windows_link.group("libraries"), rf"\b{library}\b")

    def test_play_skin_session_archive_target_stages_sevenzip_on_windows(self):
        staging_function = self.cmake.split(
            "function(asobmashow_stage_sevenzip_runtime target_name)", 1
        )[1].split("endfunction()", 1)[0]
        self.assertIn("if(WIN32)", staging_function)
        self.assertIn("$<TARGET_FILE:7zip::7zip>", staging_function)
        archive_targets = self.cmake.split(
            "foreach(archive_file_target IN ITEMS", 1
        )[1].split(")", 1)[0]
        self.assertRegex(archive_targets, r"\bplay_skin_session_tests\b")

    def test_release_test_binaries_keep_assertion_based_fixture_setup(self):
        register_function = self.cmake.split(
            "function(asobmashow_register_test target_name)", 1
        )[1].split("endfunction()", 1)[0]
        helper = self.cmake.split(
            "function(asobmashow_enable_test_assertions target_name)", 1
        )[1].split("endfunction()", 1)[0]
        for option in ("-UNDEBUG", "/UNDEBUG"):
            self.assertIn(f"target_compile_options(${{target_name}} PRIVATE {option})", helper)
        self.assertIn("asobmashow_enable_test_assertions(${target_name})", register_function)
        standalone = self.cmake.split("foreach(candidate IN LISTS test_candidates)", 1)[1].split("endforeach()", 1)[0]
        self.assertIn("asobmashow_enable_test_assertions(${candidate})", standalone)

    def test_foundation_fixtures_enable_arc_for_mm_sources_even_in_cxx_projects(self):
        for source in ("MacNatives.mm", "skin/beatoraja/LuaSkinFoundationHttpTransport.mm",
                       "skin/beatoraja/LuaSkinJavaPatternFoundation.mm"):
            self.assertRegex(self.cmake,
                             r'set_source_files_properties\(src/' + re.escape(source) +
                             r'\s+PROPERTIES COMPILE_OPTIONS "-fobjc-arc"\)')

    def test_macos_shader_inputs_have_a_real_build_dependency(self):
        self.assertIn("add_custom_target(copy_macos_bundle_shaders", self.cmake)
        self.assertIn("add_dependencies(main copy_macos_bundle_shaders)", self.cmake)
        target_post_build = re.findall(
            r"add_custom_command\(\s*TARGET main POST_BUILD(?P<body>.*?)\n\s*\)",
            self.cmake,
            flags=re.DOTALL,
        )
        self.assertIn("add_custom_target(sync_desktop_assets", self.cmake)
        self.assertIn("add_dependencies(main sync_desktop_assets)", self.cmake)
        self.assertTrue(all("copy_directory" not in body or "/assets" not in body for body in target_post_build))
        self.assertTrue(all("DEPENDS" not in body for body in target_post_build))

    def test_first_party_portability_diagnostics_are_type_correct(self):
        self.assertIn("PRId64", self.audio_decoder)
        initializer = self.replay_store.split(
            "outcome.observedMetadata = ReplayFileMetadata{", 1
        )[1].split("};", 1)[0]
        self.assertLess(initializer.index(".sha256"), initializer.index(".compressedSize"))

    def test_macos_ci_runs_tests_and_audits_before_packaging(self):
        build_job = self.macos_workflow.split("jobs:", 1)[1]
        ctest_index = build_job.index("ctest --test-dir")
        audit_index = build_job.index("scripts/macos_artifact_audit.sh")
        zip_index = build_job.index("ditto -c -k")
        self.assertLess(ctest_index, audit_index)
        self.assertLess(audit_index, zip_index)
        self.assertIn("tests/cross_platform_release_contract_tests.py", build_job)
        self.assertIn("tests/macos_artifact_audit_tests.py", build_job)

    def test_macos_ci_pins_vcpkg_and_has_strict_tag_release_gates(self):
        workflow_scope = self.macos_workflow.split("jobs:", 1)[0]
        build_job = self.macos_workflow.split("jobs:", 1)[1]
        self.assertNotIn("runner.temp", workflow_scope)
        self.assertNotIn("${{ runner.temp }}", build_job)
        self.assertIn(
            'ASOBMASHOW_MACOS_BUILD_DIR=$RUNNER_TEMP/asobmashow-macos-'
            '$GITHUB_RUN_ID-$GITHUB_RUN_ATTEMPT',
            build_job,
        )
        self.assertIn('>> "$GITHUB_ENV"', build_job)
        self.assertIn("VCPKG_TOOL_COMMIT:", self.macos_workflow)
        self.assertIn("GITHUB_RUN_ATTEMPT", self.macos_workflow)
        self.assertRegex(self.macos_workflow, r"git .*checkout --detach")
        self.assertNotIn("git pull", self.macos_workflow)
        self.assertIn("codesign --force --deep --options runtime", self.macos_workflow)
        self.assertIn("xcrun notarytool submit", self.macos_workflow)
        self.assertIn("xcrun stapler staple", self.macos_workflow)
        self.assertIn("--require-signature", self.macos_workflow)
        self.assertIn("--require-gatekeeper", self.macos_workflow)

    def test_macos_ci_pins_the_beatoraja_java_runtime(self):
        self.assertIn("actions/setup-java@v4", self.macos_workflow)
        self.assertIn("distribution: zulu", self.macos_workflow)
        self.assertIn('java-version: "17"', self.macos_workflow)

    def test_gameplay_oracle_check_skips_without_external_reference(self):
        with tempfile.TemporaryDirectory() as temporary:
            environment = os.environ.copy()
            environment["ASOBMASHOW_BEATORAJA_ROOT"] = temporary
            result = subprocess.run(
                [
                    sys.executable,
                    str(ROOT / "tests/beatoraja_gameplay_oracle_tests.py"),
                    "GameplaySkinOracleTests.test_generator_check_is_byte_stable",
                ],
                cwd=ROOT,
                env=environment,
                text=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                check=False,
            )
        self.assertEqual(0, result.returncode, result.stdout)
        self.assertIn("skipped=1", result.stdout)

    def test_macos_ci_registry_resolves_the_manifest_luajit_override(self):
        workflow_scope = self.macos_workflow.split("jobs:", 1)[0]
        build_job = self.macos_workflow.split("jobs:", 1)[1]
        tool_commit_match = re.search(
            r"VCPKG_TOOL_COMMIT:\s*([0-9a-f]{40})", workflow_scope
        )
        self.assertIsNotNone(tool_commit_match)
        tool_commit = tool_commit_match.group(1)
        manifest_baseline = self.vcpkg_manifest["builtin-baseline"]
        workflow_baseline_match = re.search(
            r"VCPKG_MANIFEST_BASELINE:\s*([0-9a-f]{40})", workflow_scope
        )
        self.assertIsNotNone(workflow_baseline_match)
        workflow_baseline = workflow_baseline_match.group(1)
        self.assertEqual(manifest_baseline, workflow_baseline)
        self.assertIn(
            'fetch origin "$VCPKG_TOOL_COMMIT" "$VCPKG_MANIFEST_BASELINE" --depth=1',
            build_job,
        )

        luajit_override = next(
            override
            for override in self.vcpkg_manifest["overrides"]
            if override["name"] == "luajit"
        )
        vcpkg_root = Path(os.environ.get("VCPKG_ROOT", "/Users/xf/vcpkg"))
        if not (vcpkg_root / ".git").is_dir():
            self.skipTest("a vcpkg Git checkout is required for registry validation")
        versions = subprocess.run(
            [
                "git",
                "-C",
                str(vcpkg_root),
                "show",
                f"{tool_commit}:versions/l-/luajit.json",
            ],
            text=True,
            capture_output=True,
            check=False,
        )
        self.assertEqual(0, versions.returncode, versions.stderr)
        available = json.loads(versions.stdout)["versions"]
        self.assertTrue(
            any(
                entry.get("version-date") == luajit_override["version-date"]
                for entry in available
            )
        )

    def test_firebase_android_lane_remains_fast_iteration(self):
        android_job = self.android_workflow.split("  android-release:", 1)[1]
        self.assertNotIn("ctest --test-dir", android_job)
        self.assertNotIn("scripts/macos_artifact_audit.sh", android_job)


if __name__ == "__main__":
    unittest.main()
