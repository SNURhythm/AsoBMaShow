from pathlib import Path
import os
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
JAVA_ROOT = ROOT / "android/app/src/main/java/com/snurhythm/asobmashow"


def method(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


class AndroidFolderPickerLifecycleTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        java_home = os.environ.get("JAVA_HOME")
        if not java_home and Path("/usr/libexec/java_home").is_file():
            java_home = subprocess.check_output(
                ["/usr/libexec/java_home", "-v", "17"], text=True).strip()
        cls.java = str(Path(java_home) / "bin/java") if java_home else "java"
        javac = str(Path(java_home) / "bin/javac") if java_home else "javac"
        cls.output = tempfile.TemporaryDirectory()
        activity = (JAVA_ROOT / "AsoBMaShowActivity.java").read_text()
        signatures = ["protected void onResume()", "protected void onPause()",
                      "protected void onActivityResult(", "public String pickArchiveForImport(",
                      "public String pickFolderForImport(", "private String pickForImport(",
                      "private Uri archiveUriFromIntent(", "private void handleArchiveImportIntent(",
                      "protected void onDestroy()", "public String pickChartFolder(",
                      "public String ensureManageExternalStorageAccess(",
                      "private boolean hasManageExternalStorageAccess()",
                      "private boolean hasPersistedReadPermission(",
                      "private String directPathForTree(", "private String storagePathForTree(",
                      "private String displayNameForTree(", "private static final class ChartTreeEntry",
                      "String visitChartTree(", "static void requireChartFilesCursor(",
                      "private String cacheKey(", "private String resolveDocumentId(",
                      "private boolean isChartFile("]
        for optional in ["private void finishPicker()",
                         "private void finishManageStorageRequest()"]:
            if optional in activity:
                signatures.append(optional)
        methods = "\n".join(method(activity, signature) for signature in signatures)
        methods = methods.replace("android.content.UriPermission", "UriPermission")
        fixture = (ROOT / "tests/java/AndroidFolderPickerActivityFixture.java").read_text()
        helper = JAVA_ROOT / "NativeFolderPickerRequests.java"
        fields = ""
        sources = []
        if helper.exists():
            fields = "final NativeFolderPickerRequests folderPickerRequests = new NativeFolderPickerRequests();"
            sources = [str(helper), str(JAVA_ROOT / "DocumentHandoffRequestCodeAllocator.java"),
                       str(ROOT / "tests/java/NativeFolderPickerRequestsTests.java")]
        generated = Path(cls.output.name) / "AndroidFolderPickerActivityFixture.java"
        generated.write_text(fixture.replace("ACTIVITY_METHODS", methods).replace("ACTIVITY_FIELDS", fields))
        notifications = (JAVA_ROOT / "KomboNotifications.java").read_text()
        methods = (notifications[notifications.index("    private static final String STORE"):
                                 notifications.index("    static void request(")] +
                   notifications[notifications.index("    private static PendingIntent alarm("):
                                 notifications.index("    private static long time(")])
        fixture = (ROOT / "tests/java/AndroidKomboNotificationFixture.java").read_text()
        kombo = Path(cls.output.name) / "AndroidKomboNotificationFixture.java"
        kombo.write_text(fixture.replace("NOTIFICATION_METHODS", methods))
        metadata = (JAVA_ROOT / "ArchiveImportMetadata.java").read_text()
        fixture = (ROOT / "tests/java/AndroidArchiveMetadataFixture.java").read_text()
        archive = Path(cls.output.name) / "AndroidArchiveMetadataFixture.java"
        archive.write_text(fixture.replace("ARCHIVE_IMPORT_METADATA", metadata[metadata.index("final class "):]))
        subprocess.run([javac, "-d", cls.output.name, str(generated), str(kombo), str(archive),
                        str(JAVA_ROOT / "ChartImportCopyControl.java"), str(JAVA_ROOT / "ResourceDirectoryCache.java"),
                        *sources], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.output.cleanup()

    def run_scenario(self, scenario):
        subprocess.run([self.java, "-cp", self.output.name,
                        "com.snurhythm.asobmashow.AndroidFolderPickerActivityFixture",
                        scenario], check=True, timeout=15)

    def test_metadata_cancellation_stops_blocked_name_and_type_queries(self):
        subprocess.run([self.java, "-ea", "-cp", self.output.name,
                        "com.snurhythm.asobmashow.AndroidArchiveMetadataFixture"],
                       check=True, timeout=15)

    def test_notification_lifecycle_limits_cancellation_and_tracks_permissions(self):
        subprocess.run([self.java, "-ea", "-cp", self.output.name,
                        "com.snurhythm.asobmashow.AndroidKomboNotificationFixture"],
                       check=True, timeout=15)

    def test_failed_library_load_retains_sdl_lifecycle_without_jni(self):
        self.run_scenario("library-broken")
        self.run_scenario("library-ready")

    def test_destroy_releases_folder_before_sdl_join(self):
        self.run_scenario("folder-wait")

    def test_destroy_releases_permission_before_sdl_join(self):
        self.run_scenario("permission-wait")

    def test_destroy_racing_folder_dispatch(self):
        self.run_scenario("folder-dispatch")

    def test_destroy_racing_permission_dispatch(self):
        self.run_scenario("permission-dispatch")

    def test_late_folder_request_is_rejected(self):
        self.run_scenario("folder-late")

    def test_late_permission_request_is_rejected(self):
        self.run_scenario("permission-late")

    def test_owner_cancellation_and_result_delivery(self):
        subprocess.run([self.java, "-cp", self.output.name,
                        "com.snurhythm.asobmashow.NativeFolderPickerRequestsTests"],
                       check=True, timeout=15)

    def test_permission_return_without_activity_result(self):
        self.run_scenario("resume-grant")
        self.run_scenario("resume-deny")

    def test_permission_result_before_resume(self):
        self.run_scenario("result-grant")
        self.run_scenario("result-deny")

    def test_imports_use_transient_grants_and_preserve_durable_add_folder(self):
        for scenario in ("import-copy", "import-move", "import-archive", "share-intent"):
            self.run_scenario(scenario)

    def test_chart_discovery_accepts_pms_and_existing_formats(self):
        self.run_scenario("chart-formats")

    def test_chart_discovery_keeps_provider_names_in_one_component(self):
        self.run_scenario("chart-names")

    def test_chart_discovery_releases_cursors_and_publishes_ids_before_visits(self):
        self.run_scenario("chart-stream")

    def test_chart_discovery_stops_on_cancellation_or_visitor_failure(self):
        self.run_scenario("chart-stop")

    def test_chart_discovery_rejects_loading_and_failed_provider_results(self):
        self.run_scenario("chart-partial")

    def test_storage_tree_access_matches_actual_permission(self):
        for scenario in ("storage-28", "storage-29", "storage-30-denied",
                         "storage-30-granted", "storage-restricted-file-access",
                         "storage-multiline-denied", "storage-multiline-granted",
                         "storage-missing", "storage-rejected", "storage-existing",
                         "storage-existing-granted"):
            self.run_scenario(scenario)


if __name__ == "__main__":
    unittest.main()
