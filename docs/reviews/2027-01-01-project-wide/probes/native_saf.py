"""Run production SAF lookup methods in the repository's synthetic Java provider."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess
import sys

root = Path(__file__).resolve().parents[4]
sys.dont_write_bytecode = True
sys.path.insert(0, str(root / "tests"))
from android_folder_picker_lifecycle_tests import method

java = root / "android/app/src/main/java/com/snurhythm/asobmashow"
activity = (java / "AsoBMaShowActivity.java").read_text()
signatures = (
    "private String resolveDocumentId(", "private String findChildDocumentId(",
    "private int cacheDirectChildren(", "public String clearTransientTreeFileCache(",
    "private String normalizeRelativePath(", "public String listTreeTextFiles(",
    "public String cacheTreeDirectory(", "private ResourceDirectoryCache.Directory readResourceDirectory(",
    "static void requireChartFilesCursor(", "public String existsTreeFile(",
)
methods = "\n".join(method(activity, signature) for signature in signatures)
fixture = (root / "tests/java/AndroidResourcePathFixture.java").read_text()
fixture = fixture.replace(method(fixture, "private void requireChartFilesCursor("), """
    static boolean loading;
    static final class Bundle {
        boolean getBoolean(String key, boolean fallback) { return loading; }
        boolean containsKey(String key) { return false; }
    }
""").replace("int index = -1;", "int index = -1; Bundle getExtras() { return new Bundle(); }")
fixture = fixture.replace("static String getTreeDocumentId(", """
    static final String EXTRA_LOADING = "loading", EXTRA_ERROR = "error";
    static String getTreeDocumentId(""")
fixture = fixture.replace("// CACHE_FIELD", "private final ResourceDirectoryCache resourceDirectoryCache = new ResourceDirectoryCache();")
fixture = fixture.replace("// PRODUCTION_METHODS", methods.replace("org.json.JSONArray", "JsonNames"))
fixture = fixture.replace("testClearDuringTextListing();", """
        {
            var probe = new AndroidResourcePathFixture();
            var rows = new ArrayList<String[]>();
            probe.resolver.children.put("t:root", rows);
            loading = true;
            System.out.println("loading scan: " + probe.existsTreeFile("t", "song.bms"));
            loading = false;
            rows.add(new String[]{"file", "song.bms"});
            System.out.println("ready scan: " + probe.existsTreeFile("t", "song.bms")
                + " queries=" + probe.resolver.queries);
            probe.clearTransientTreeFileCache();
            System.out.println("after clear: " + probe.existsTreeFile("t", "song.bms"));
            probe.clearTransientTreeFileCache();
            loading = true;
            System.out.println("loading prewarm: " + probe.cacheTreeDirectory("t", ""));
            loading = false;
            rows.add(new String[]{"asset", "hit.wav"});
            System.out.println("ready lookup: " + probe.existsTreeFile("t", "hit.wav"));
            probe.clearTransientTreeFileCache();
            rows.clear();
            for (int i = 0; i < 100000; i++) rows.add(new String[]{"id" + i, "asset-" + i + ".wav"});
            System.out.println("prewarm=" + probe.cacheTreeDirectory("t", "")
                + " transient=" + probe.transientDocumentIdCache.size()
                + " directoryRetained=" + (probe.resourceDirectoryCache.get("t:root") != null));
            int initial = probe.resolver.queries;
            for (int i = 0; i < 10; ++i)
                check("1".equals(probe.existsTreeFile("t", "ASSET-" + i + ".WAV")), "case lookup");
            System.out.println("ten case differences, extra queries=" + (probe.resolver.queries - initial));
        }
        testClearDuringTextListing();""")
with TemporaryDirectory() as tmp:
    generated = Path(tmp) / "AndroidResourcePathFixture.java"
    generated.write_text(fixture)
    subprocess.run(["javac", "-d", tmp, generated, java / "ResourceDirectoryCache.java"], check=True)
    subprocess.run(["java", "-Xmx256m", "-cp", tmp, "com.snurhythm.asobmashow.AndroidResourcePathFixture"], check=True)
