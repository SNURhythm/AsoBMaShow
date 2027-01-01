package com.snurhythm.asobmashow;

import com.snurhythm.asobmashow.AndroidArchiveMetadataFixture.ArchiveImportMetadata;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import java.util.concurrent.atomic.AtomicInteger;
import java.lang.reflect.Method;
import java.io.File;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Locale;
import java.util.Map;
import java.util.function.BiPredicate;
import java.util.function.BooleanSupplier;

public final class AndroidFolderPickerActivityFixture {
    public static void main(String[] arguments) throws Exception {
        String scenario = arguments[0];
        PickerActivity activity = new PickerActivity();
        if (scenario.startsWith("library-")) {
            activity.nativeReady = scenario.equals("library-ready");
            activity.onResume();
            activity.onPause();
            activity.onDestroy();
            if (activity.sdlCallbacks != 3 || activity.sensorCallbacks != (scenario.equals("library-ready") ? 3 : 0)) {
                throw new AssertionError("SDL lifecycle must run without JNI after library load failure");
            }
            return;
        }
        if (scenario.equals("share-intent")) {
            Intent intent = new Intent(Intent.ACTION_VIEW);
            intent.setData(Uri.parse("content://slow/without-extension"));
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            activity.acceptSharedArchive(intent);
            if (!intent.getData().equals(activity.importUri) || activity.grantFlags != intent.getFlags()
                    || activity.resolver.queries != 0)
                throw new AssertionError("UI handler must enqueue only the URI and grant flags");
            return;
        }
        if (scenario.startsWith("import-")) {
            boolean tree = !scenario.equals("import-archive");
            boolean move = scenario.equals("import-move");
            AtomicReference<String> result = new AtomicReference<>();
            Runnable pick = () -> result.set(tree ? activity.pickFolderForImport(move ? "move" : "copy", "1")
                    : activity.pickArchiveForImport("1"));
            Thread first = new Thread(pick);
            first.start();
            activity.ui.poll(2, TimeUnit.SECONDS).run();
            int abandonedCode = activity.lastCode;
            activity.ownerStopped = true;
            first.join(1000);
            if (first.isAlive() || !PickerActivity.CANCELLED_RESULT.equals(result.get()))
                throw new AssertionError("native owner must stop a pending import picker");
            activity.ownerStopped = false;
            Thread second = new Thread(pick);
            second.start();
            activity.ui.poll(2, TimeUnit.SECONDS).run();
            Intent returned = new Intent("result");
            returned.setData(Uri.parse(tree ? "content://tree" : "content://archive.zip"));
            returned.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                    | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            if (move) returned.addFlags(Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
            activity.onActivityResult(abandonedCode, Activity.RESULT_OK, returned);
            if (activity.lastCode == abandonedCode || activity.importUri != null || !second.isAlive())
                throw new AssertionError("late callback reached a new picker");
            activity.onActivityResult(activity.lastCode, Activity.RESULT_OK, returned);
            second.join(1000);
            if (second.isAlive() || !returned.getData().equals(activity.importUri)
                    || activity.importTree != tree || activity.moveSource != move
                    || activity.grantFlags != returned.getFlags() || !"queued".equals(result.get()))
                throw new AssertionError("Transient import selection was not delivered");
            if (activity.resolver.persisted) throw new AssertionError("One-shot import retained permanent access");
            // Imports must not consume slots needed for durable Add Folder access.
            testStorageAccess(activity, "storage-30-denied");
            return;
        }
        if (scenario.equals("chart-formats")) {
            Method predicate = PickerActivity.class.getDeclaredMethod("isChartFile", String.class);
            predicate.setAccessible(true);
            for (String name : new String[]{"song.pms", "song.PMS", "song.PmS",
                    "song.bms", "song.BME", "song.bml"}) {
                if (!(Boolean) predicate.invoke(activity, name)) {
                    throw new AssertionError("Supported chart omitted: " + name);
                }
            }
            for (String name : new String[]{"song.pms.zip", "song.wav", "song.pms.bak", "pms"}) {
                if ((Boolean) predicate.invoke(activity, name)) {
                    throw new AssertionError("Non-chart discovered: " + name);
                }
            }
            return;
        }
        if (scenario.equals("chart-names")) {
            activity.resolver.rows = new String[][] {
                {"bad", "extra\nsong.bms", "file"}, {"bad", "NUL\0.bms", "file"},
                {"bad", "a/b.bms", "file"}, {"bad", "a\\b.bms", "file"},
                {"bad", ".", Document.MIME_TYPE_DIR}, {"bad", "..", Document.MIME_TYPE_DIR},
                {"bad", "folder\nextra", Document.MIME_TYPE_DIR}, {"bad", "bad\nfile.txt", "file"},
                {"good", "曲\t1.PMS", "file"}
            };
            ArrayList<String> listed = new ArrayList<>();
            String result = activity.visitChartTree("content://tree",
                    (path, hasDocument) -> !hasDocument && listed.add(path), () -> false);
            if (!PickerActivity.SUCCESS_RESULT.equals(result) ||
                    !listed.equals(java.util.List.of("曲\t1.PMS")) ||
                    !Map.of("曲\t1.PMS", "good").equals(activity.chartIdsByTree.get("content://tree"))) {
                throw new AssertionError("Chart listing or cached names were corrupted: " + listed);
            }
            return;
        }
        if (scenario.equals("chart-stream")) {
            Dummy provider = activity.resolver;
            provider.rows = new String[][] {
                {"child", "nested", Document.MIME_TYPE_DIR},
                {"fresh", "first.bms", "file"}, {"text", "README.TXT", "file"}
            };
            provider.childRows = new String[][] {{"second", "song.bmson", "file"}};
            activity.transientDocumentIdCache.put("content://tree\nfirst.bms", "stale");
            activity.chartIdsByTree.put("content://tree", Map.of("removed.bms", "old"));
            activity.chartIdsByTree.put("content://other", Map.of("other.bms", "keep"));
            ArrayList<String> seen = new ArrayList<>();
            String result = activity.visitChartTree("content://tree", (path, hasDocument) -> {
                if (provider.openCursors != 0 || Thread.holdsLock(activity.resourceDirectoryCache)
                        || provider.queries != seen.size() + 1) {
                    throw new AssertionError("Expected a callback between closed directory queries");
                }
                String id = activity.cachedDocumentId(path);
                return seen.add(path + ":" + id + ":" + hasDocument);
            }, () -> false);
            if (!PickerActivity.SUCCESS_RESULT.equals(result)
                    || activity.chartIdsByTree.get("content://tree").containsKey("removed.bms")
                    || !activity.chartIdsByTree.get("content://other").containsKey("other.bms")
                    || !seen.equals(java.util.List.of("first.bms:fresh:true", "nested/song.bmson:second:false"))) {
                throw new AssertionError("Unexpected streamed chart metadata: " + result + " " + seen);
            }
            return;
        }
        if (scenario.equals("chart-partial")) {
            Dummy provider = activity.resolver;
            provider.rows = new String[][] {{"new", "song.bms", "file"}};
            Map<String, String> original = Map.of("song.bms", "old");
            activity.chartIdsByTree.put("content://tree", original);
            for (String issue : new String[]{DocumentsContract.EXTRA_LOADING, DocumentsContract.EXTRA_ERROR}) {
                provider.issue = issue;
                String result = activity.visitChartTree("content://tree", (path, document) -> {
                    throw new AssertionError("Incomplete chart directory reached the visitor");
                }, () -> false);
                if (!result.startsWith(PickerActivity.ERROR_PREFIX) || provider.openCursors != 0
                        || !original.equals(activity.chartIdsByTree.get("content://tree"))) {
                    throw new AssertionError("Incomplete listing must preserve the previous cache: " + issue);
                }
            }
            provider.issue = null;
            for (String[] row : new String[][] {
                    {null, "song.bms", "file"}, {"", "folder", Document.MIME_TYPE_DIR},
                    {"new", null, "file"}, {"new", "", Document.MIME_TYPE_DIR},
                    {"new", "folder", null}, {"new", "folder", ""}}) {
                provider.rows = new String[][] {{"other", "other.bms", "file"}, row};
                String result = activity.visitChartTree("content://tree", (path, document) -> {
                    throw new AssertionError("An incomplete directory reached the chart visitor");
                }, () -> false);
                if (!result.startsWith(PickerActivity.ERROR_PREFIX) || provider.openCursors != 0
                        || !original.equals(activity.chartIdsByTree.get("content://tree"))) {
                    throw new AssertionError("Missing provider metadata must prevent reconciliation");
                }
            }
            return;
        }
        if (scenario.equals("chart-stop")) {
            Dummy provider = activity.resolver;
            provider.rows = new String[][] {
                {"child", "nested", Document.MIME_TYPE_DIR},
                {"first", "first.bms", "file"}, {"second", "second.bms", "file"}
            };
            for (boolean fail : new boolean[]{false, true}) {
                provider.queries = 0;
                AtomicInteger visits = new AtomicInteger();
                String result = activity.visitChartTree("content://tree", (path, hasDocument) -> {
                    visits.incrementAndGet();
                    if (fail) throw new IllegalStateException("visit failed");
                    return false;
                }, () -> false);
                if (!result.startsWith(PickerActivity.ERROR_PREFIX) || visits.get() != 1
                        || provider.queries != 1 || provider.openCursors != 0) {
                    throw new AssertionError("Visitor failure continued the scan: " + result);
                }
            }
            provider.rows = new String[256][];
            java.util.Arrays.fill(provider.rows, new String[]{"audio", "sample.wav", "file"});
            provider.rowsRead = 0;
            String result = activity.visitChartTree("content://tree", (path, document) -> true,
                    () -> provider.rowsRead > 1);
            if (!result.startsWith(PickerActivity.ERROR_PREFIX)
                    || provider.rowsRead >= provider.rows.length || provider.openCursors != 0) {
                throw new AssertionError("Cancellation must interrupt non-chart rows and close the cursor");
            }
            return;
        }
        if (scenario.startsWith("storage-")) {
            testStorageAccess(activity, scenario);
            return;
        }
        if (scenario.startsWith("resume-") || scenario.startsWith("result-")) {
            testPermissionReturn(activity, scenario);
            return;
        }
        AtomicReference<Throwable> failure = new AtomicReference<>();
        String name = scenario.startsWith("folder") ? "pickChartFolder"
                : "ensureManageExternalStorageAccess";
        Method request = null;
        for (Method candidate : PickerActivity.class.getDeclaredMethods()) {
            if (candidate.getName().equals(name)) request = candidate;
        }
        Method selected = request;
        if (scenario.endsWith("late")) activity.onDestroy();
        Thread worker = new Thread(() -> {
            try {
                Object value = selected.getParameterCount() == 0
                        ? selected.invoke(activity) : selected.invoke(activity, "1");
                if (value == null) throw new AssertionError("Missing cancellation result");
            } catch (Throwable error) {
                failure.set(error);
            }
        });
        activity.nativeWorker = worker;
        worker.start();
        try {
            if (!scenario.endsWith("late")) {
                Runnable dispatch = activity.ui.poll(2, TimeUnit.SECONDS);
                if (dispatch == null) throw new AssertionError("Picker was not queued");
                if (scenario.endsWith("wait")) dispatch.run();
                activity.onDestroy();
                if (scenario.endsWith("dispatch")) {
                    dispatch.run();
                    if (activity.launches != 0) {
                        throw new AssertionError("Destroyed Activity dispatched a picker");
                    }
                }
            }
            worker.join(2000);
            if (worker.isAlive()) throw new AssertionError("Late request waited after destruction");
            if (failure.get() != null) throw new AssertionError(failure.get());
            System.out.println("PASS " + scenario);
        } finally {
            worker.interrupt();
            worker.join(2000);
        }
    }

    private static void testPermissionReturn(PickerActivity activity, String scenario)
            throws Exception {
        AtomicReference<String> result = new AtomicReference<>();
        Thread worker = new Thread(() -> result.set(
                activity.ensureManageExternalStorageAccess("1")));
        worker.start();
        try {
            Runnable dispatch = activity.ui.poll(2, TimeUnit.SECONDS);
            if (dispatch == null) throw new AssertionError("Permission was not queued");
            activity.onPause();
            activity.onResume();
            if (!activity.folderPickerRequests.pending(queuedCode(activity))) {
                throw new AssertionError("Unlaunched permission completed on resume");
            }
            dispatch.run();
            activity.onResume();
            if (!activity.folderPickerRequests.pending(activity.lastCode)) {
                throw new AssertionError("Permission completed without leaving Activity");
            }
            activity.onPause();
            Environment.permissionGranted = scenario.endsWith("grant");
            if (scenario.startsWith("result-")) {
                activity.onActivityResult(activity.lastCode, 0, null);
            }
            activity.onResume();
            worker.join(2000);
            if (worker.isAlive()) throw new AssertionError("Permission return did not release waiter");
            String expected = scenario.endsWith("grant") ? "1" : "0";
            if (!expected.equals(result.get())) throw new AssertionError("Wrong permission result");
            activity.onResume();
            System.out.println("PASS " + scenario);
        } finally {
            worker.interrupt();
            worker.join(2000);
        }
    }

    private static int queuedCode(PickerActivity activity) throws Exception {
        java.lang.reflect.Field active = NativeFolderPickerRequests.class.getDeclaredField("active");
        active.setAccessible(true);
        return ((NativeFolderPickerRequests.Request) active.get(activity.folderPickerRequests)).code;
    }

    private static void testStorageAccess(PickerActivity activity, String scenario)
            throws Exception {
        boolean multiline = scenario.contains("multiline");
        String directory = multiline ? "Charts\nMix" : "Charts";
        DocumentsContract.treeId = "primary:" + directory;
        Build.VERSION.SDK_INT = scenario.equals("storage-28") ? 28
                : scenario.equals("storage-29") ? 29 : 30;
        BuildConfig.ASOBMSHOW_MANAGE_EXTERNAL_STORAGE = !scenario.equals("storage-restricted-file-access");
        Environment.permissionGranted = scenario.endsWith("granted") || scenario.equals("storage-restricted-file-access");
        Method direct = PickerActivity.class.getDeclaredMethod("directPathForTree", Uri.class);
        direct.setAccessible(true);
        String path = (String) direct.invoke(activity, Uri.parse("content://tree"));
        String expected = scenario.endsWith("granted") ? "/storage/emulated/0/" + directory : "";
        if (!expected.equals(path)) {
            throw new AssertionError("SAF must not be replaced by an unauthorized direct path: " + path);
        }
        if (Build.VERSION.SDK_INT < 30 || !BuildConfig.ASOBMSHOW_MANAGE_EXTERNAL_STORAGE) {
            String permission = activity.ensureManageExternalStorageAccess("1");
            if (!"0".equals(permission) || !activity.ui.isEmpty()) {
                throw new AssertionError("SAF-only platforms must skip unavailable all-files settings");
            }
        }
        AtomicReference<String> result = new AtomicReference<>();
        Thread worker = new Thread(() -> result.set(activity.pickChartFolder("1")));
        worker.start();
        try {
            Runnable dispatch = activity.ui.poll(2, TimeUnit.SECONDS);
            if (dispatch == null) throw new AssertionError("SAF picker was not queued");
            dispatch.run();
            Intent returned = new Intent("result");
            returned.setData(Uri.parse("content://tree"));
            boolean existing = scenario.contains("existing");
            boolean missing = scenario.contains("missing");
            boolean denied = scenario.contains("rejected");
            activity.resolver.persisted = existing;
            activity.resolver.reject = denied;
            if (!missing && !existing)
                returned.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                        | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
            activity.onActivityResult(activity.lastCode, Activity.RESULT_OK, returned);
            worker.join(2000);
            if (worker.isAlive()) throw new AssertionError("folder picker did not return");
            String displayName = multiline ? "Charts_Mix" : "Charts";
            if (denied || missing) {
                if (!result.get().startsWith(PickerActivity.ERROR_PREFIX) || !activity.copyNotice
                        || activity.resolver.persisted)
                    throw new AssertionError("a temporary grant must offer copy and never register");
            } else if (!("content://tree\n" + displayName + "\n" + expected).equals(result.get())) {
                throw new AssertionError("Folder handoff lost SAF grant or returned wrong raw path");
            }
            int attempts = expected.isEmpty() && !existing && !missing ? 1 : 0;
            if (activity.resolver.takeCount != attempts ||
                    (attempts > 0 && activity.resolver.persistedFlags != Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    || activity.resolver.persisted != (existing || (attempts > 0 && !denied))) {
                throw new AssertionError("Only new SAF paths may acquire a durable read grant");
            }
        } finally {
            worker.interrupt();
            worker.join(2000);
        }
        System.out.println("PASS " + scenario);
    }
}

class FakeSdlActivity {
    Thread nativeWorker;
    Intent getIntent() { return new Intent("fixture"); }
    int sdlCallbacks;
    protected void onResume() { ++sdlCallbacks; }
    protected void onPause() { ++sdlCallbacks; }
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {}
    protected void onDestroy() {
        ++sdlCallbacks;
        if (nativeWorker == null) return;
        try {
            nativeWorker.join(2000);
        } catch (InterruptedException error) {
            throw new AssertionError(error);
        }
        if (nativeWorker.isAlive()) {
            throw new AssertionError("SDL join blocked by native folder/permission waiter");
        }
    }
}

// Notifications are a separate boundary from the folder-picker lifecycle.
class KomboNotifications {
    static void returned(FakeSdlActivity activity, Intent intent) {}
    static void paused() {}
}

class PickerActivity extends FakeSdlActivity {
    final BlockingQueue<Runnable> ui = new LinkedBlockingQueue<>();
    int launches;
    int lastCode;
    static final String ERROR_PREFIX = "__ERROR__:", CANCELLED_RESULT = "__CANCELLED__";
    static final String SUCCESS_RESULT = "__OK__";
    static final int REQUEST_OPEN_TREE = 1, REQUEST_MANAGE_EXTERNAL_STORAGE = 2;
    final Object pickerLock = new Object(), manageStorageLock = new Object();
    CountDownLatch pickerLatch, manageStorageLatch;
    final AtomicReference<String> pickerResult = new AtomicReference<>("");
    final Object gyroscopeTurntableLock = new Object(), documentHandoffLock = new Object();
    final Object nativeMusicLock = new Object();
    boolean gyroscopeActivityResumed, documentHandoffDestroyed;
    boolean nativeReady = true;
    int sensorCallbacks;
    Dummy gyroscopeTurntableManager;
    boolean nativeDocumentDestroyed;
    Dummy nativeDocumentView, readmeTranslator;
    DocumentHandoffOperation documentHandoffOperation;
    final Dummy DOCUMENT_HANDOFF_TOKENS = new Dummy();
    void runOnUiThread(Runnable action) { ui.add(action); }
    void startActivityForResult(Intent intent, int code) { launches++; lastCode = code; }
    String getPackageName() { return "fixture"; }
    void setRequestedOrientation(int orientation) {}
    void nativeGyroscopeActivityResumed() { ++sensorCallbacks; }
    void nativeGyroscopeActivityPaused() { ++sensorCallbacks; }
    final DocumentHandoffRequestCodeAllocator DOCUMENT_HANDOFF_REQUEST_CODES =
            new DocumentHandoffRequestCodeAllocator(0x5300, 0xffff);
    void acceptSharedArchive(Intent intent) { handleArchiveImportIntent(intent); }
    volatile boolean ownerStopped, pendingArchiveImportsDestroyed;
    volatile Uri importUri;
    int grantFlags;
    boolean importTree, moveSource;
    String startPendingImportCopy(Uri uri, boolean tree, boolean move, int flags) {
        importUri = uri;
        importTree = tree;
        moveSource = move;
        grantFlags = flags;
        return "queued";
    }
    void completeDocumentSelectionLocked(DocumentHandoffOperation operation, Uri uri, String result) {}
    final Dummy resolver = new Dummy();
    boolean copyNotice;
    void showFolderPermissionNotice() { copyNotice = true; }
    Dummy getContentResolver() { return resolver; }
    final Map<String, Map<String, String>> chartIdsByTree = new HashMap<>();
    final Map<String, String> transientDocumentIdCache = new HashMap<>();
    final Map<String, String> resourceDirectoryCache = new HashMap<>();
    String cachedDocumentId(String path) { return resolveDocumentId(Uri.parse("content://tree"), path); }
    String findChildDocumentId(Uri tree, String parent, String name) {
        throw new AssertionError("Missing cached ID for " + name);
    }
    String normalizeRelativePath(String path) { return path; }
    void cancelPendingChartImports() {}
    void nativeGyroscopeActivityDestroyed() { ++sensorCallbacks; }
    void cancelDocumentHandoffLocked(DocumentHandoffOperation operation) {}
    void interruptDocumentHandoffIo(DocumentHandoffOperation operation) {}
    void dismissDocumentHandoffPicker(DocumentHandoffOperation operation) {}
    void stopMidiInput() {}
    void releaseNativeMusicPlayerLocked() {}
    boolean nativeChartFolderPickerCancelled(String token) { return ownerStopped; }
    void startDocumentsLibraryRefresh() {}
    void stopDocumentsLibraryRefresh() {}
    ACTIVITY_FIELDS
    ACTIVITY_METHODS
}

class Dummy {
    boolean persisted;
    int persistedFlags;
    String[][] rows, childRows;
    String issue;
    int openCursors, queries, rowsRead;
    Cursor query(Uri uri, String[] columns, String selection, String[] args, String order) {
        if (openCursors != 0) throw new AssertionError("Parent cursor still open");
        String[][] children = uri.toString().equals(DocumentsContract.treeId) ? rows
                : uri.toString().equals("child") ? childRows : null;
        if (children == null) throw new AssertionError("Unexpected directory query");
        queries++;
        openCursors++;
        return new Cursor(this, children, columns);
    }
    void setActivityResumed(boolean resumed) {}
    int takeCount;
    boolean reject;
    void takePersistableUriPermission(Uri uri, int flags) {
        ++takeCount;
        persistedFlags = flags;
        if (reject) throw new SecurityException("temporary provider");
        persisted = true;
    }
    java.util.List<UriPermission> getPersistedUriPermissions() {
        return persisted ? java.util.List.of(new UriPermission()) : java.util.List.of();
    }
    void destroy() {}
    void activityDestroyed() {}
    void cancel(Object value) {}
}
class DocumentHandoffOperation { Object operationToken; int requestCode; }
class ActivityInfo { static final int SCREEN_ORIENTATION_LANDSCAPE = 0; }
class Activity { static final int RESULT_OK = -1; }
class DocumentsContract {
    static final String EXTRA_LOADING = "loading", EXTRA_ERROR = "error";
    static String treeId = "primary:Charts";
    static boolean isTreeUri(Uri uri) { return uri.toString().equals("content://tree"); }
    static String getTreeDocumentId(Uri uri) { return treeId; }
    static Uri buildChildDocumentsUriUsingTree(Uri tree, String id) { return Uri.parse(id); }
}
class Bundle {
    final String key;
    Bundle(String key) { this.key = key; }
    boolean containsKey(String name) { return name.equals(key); }
    boolean getBoolean(String name, boolean fallback) { return containsKey(name) || fallback; }
}
class Document {
    static final String COLUMN_DOCUMENT_ID = "id", COLUMN_DISPLAY_NAME = "name",
            COLUMN_MIME_TYPE = "type", MIME_TYPE_DIR = "directory";
}
class Cursor implements AutoCloseable {
    private final Dummy provider;
    private final String[][] rows;
    private final String[] columns;
    private int index = -1;
    Cursor(Dummy provider, String[][] rows, String[] columns) {
        this.provider = provider;
        this.rows = rows;
        this.columns = columns;
    }
    int getColumnIndexOrThrow(String name) { return java.util.Arrays.asList(columns).indexOf(name); }
    Bundle getExtras() {
        // A provider may first report an error after cursor iteration finishes.
        return DocumentsContract.EXTRA_LOADING.equals(provider.issue) || index >= rows.length
                ? new Bundle(provider.issue) : null;
    }
    boolean moveToNext() {
        if (++index >= rows.length) return false;
        provider.rowsRead++;
        return true;
    }
    String getString(int column) { return rows[index][column]; }
    public void close() { provider.openCursors--; }
}
class BuildConfig { static boolean ASOBMSHOW_MANAGE_EXTERNAL_STORAGE = true; }
class Build {
    static class VERSION { static int SDK_INT = 30; }
    static class VERSION_CODES { static final int R = 30; }
}
class Environment {
    static boolean permissionGranted;
    static boolean isExternalStorageManager() { return permissionGranted; }
    static File getExternalStorageDirectory() { return new File("/storage/emulated/0"); }
}
class Looper {
    static final Object MAIN = new Object();
    static Object myLooper() { return null; }
    static Object getMainLooper() { return MAIN; }
}
class Settings {
    static final String ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION = "app-permission";
    static final String ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION = "permission";
}
class UriPermission {
    boolean isReadPermission() { return true; }
    Uri getUri() { return Uri.parse("content://tree"); }
}
class Uri {
    private String text;
    static Uri parse(String text) { Uri uri = new Uri(); uri.text = text; return uri; }
    public boolean equals(Object other) { return other instanceof Uri && text.equals(other.toString()); }
    public int hashCode() { return text.hashCode(); }
    String getAuthority() { return "com.android.externalstorage.documents"; }
    public String toString() { return text; }
}
class Intent {
    Uri data;
    int flags;
    Uri getData() { return data; }
    int getFlags() { return flags; }
    static final String ACTION_OPEN_DOCUMENT_TREE = "tree", ACTION_OPEN_DOCUMENT = "document";
    static final String CATEGORY_OPENABLE = "openable", EXTRA_MIME_TYPES = "mime-types";
    void setType(String type) {}
    void addCategory(String category) {}
    void putExtra(String key, String[] data) {}
    static final int FLAG_GRANT_READ_URI_PERMISSION = 1;
    static final int FLAG_GRANT_WRITE_URI_PERMISSION = 2;
    static final int FLAG_GRANT_PERSISTABLE_URI_PERMISSION = 64;
    static final int FLAG_GRANT_PREFIX_URI_PERMISSION = 128;
    static final String ACTION_VIEW = "view", ACTION_SEND = "send", EXTRA_STREAM = "stream";
    String action;
    Intent(String action) { this.action = action; }
    String getAction() { return action; }
    Object getParcelableExtra(String key) { return data; }
    void setData(Uri uri) { data = uri; }
    void addFlags(int flags) { this.flags |= flags; }
}
