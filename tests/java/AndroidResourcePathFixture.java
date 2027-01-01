package com.snurhythm.asobmashow;

import java.util.*;
import java.util.concurrent.*;

public final class AndroidResourcePathFixture {
    private static final String ERROR_PREFIX = "ERROR:", SUCCESS_RESULT = "OK";
    private static class Intent { static final int FLAG_GRANT_READ_URI_PERMISSION = 1; }
    boolean hasPersistedReadPermission(Uri uri) { return resolver.persisted; }
    static final int MODE_PRIVATE = 0;
    static class Preferences {
        Map<String, String> pending = new HashMap<>();
        Preferences edit() { return this; }
        Preferences putString(String uri, String root) { pending.put(uri, root); return this; }
        Preferences remove(String uri) { pending.remove(uri); return this; }
        Map<String, String> getAll() { return pending; }
        boolean commit() { return true; }
    }
    static class JsonObject {
        final Map<String, String> values;
        JsonObject(Map<String, String> values) { this.values = values; }
        public String toString() { return values.toString(); }
    }
    Preferences store = new Preferences();
    Preferences getSharedPreferences(String name, int mode) { return store; }
    private static final class JsonNames {
        final List<String> names = new ArrayList<>();
        JsonNames() {}
        JsonNames(String encoded) {
            names.addAll(Arrays.asList(encoded.substring(2, encoded.length() - 2).split("\",\"")));
        }
        String getString(int index) { return names.get(index); }
        void put(String name) { names.add(name); }
        int length() { return names.size(); }
    }
    private final Map<String, Map<String, String>> chartIdsByTree = new HashMap<>();
    // CACHE_FIELD
    private final Resolver resolver = new Resolver();
    private static final class Uri {
        final String value;
        Uri(String value) { this.value = value; }
        static Uri parse(String value) { return new Uri(value); }
        public String toString() { return value; }
    }
    private static final class Document {
        static final String COLUMN_DOCUMENT_ID = "id", COLUMN_DISPLAY_NAME = "name", COLUMN_MIME_TYPE = "mime", MIME_TYPE_DIR = "directory";
    }
    private static final class Bundle {
        String issue;
        Bundle(String value) { issue = value; }
        boolean getBoolean(String name, boolean fallback) { return name.equals(issue); }
        boolean containsKey(String name) { return name.equals(issue); }
    }
    private static final class DocumentsContract {
        static final String EXTRA_LOADING = "loading", EXTRA_ERROR = "error";
        static boolean isTreeUri(Uri uri) { return uri.value.equals("tree"); }
        static String getTreeDocumentId(Uri tree) { return "root"; }
        static Uri buildChildDocumentsUriUsingTree(Uri tree, String id) { return new Uri(tree.value + ":" + id); }
    }
    private static final class Cursor implements AutoCloseable {
        final List<String[]> rows;
        int index = -1;
        String issue;
        Cursor(List<String[]> rows, String issue) { this.rows = rows; this.issue = issue; }
        Bundle getExtras() {
            if ("late-error".equals(issue)) return index < 0 ? null : new Bundle("error");
            return new Bundle(issue);
        }
        int getColumnIndexOrThrow(String name) { return name.equals("id") ? 0 : 1; }
        boolean moveToNext() { return ++index < rows.size(); }
        String getString(int column) { return column == 2 ? "file" : rows.get(index)[column]; }
        public void close() {}
    }
    private static final class Resolver {
        final Map<String, List<String[]>> children = new HashMap<>();
        int queries, releases;
        boolean persisted = true;
        void releasePersistableUriPermission(Uri uri, int flags) {
            check(isValid(uri, flags), "only the requested read grant may be released");
            persisted = false;
            ++releases;
        }
        boolean isValid(Uri uri, int flags) { return uri.value.equals("tree") && flags == 1; }
        String gatedUri, issue;
        CountDownLatch queryEntered, releaseQuery;
        Cursor query(Uri uri, String[] columns, Object a, Object b, Object c) {
            ++queries;
            var rows = children.get(uri.value);
            if (uri.value.equals(gatedUri)) {
                queryEntered.countDown();
                try { if (!releaseQuery.await(5, TimeUnit.SECONDS)) throw new AssertionError("query gate timeout"); }
                catch (InterruptedException e) { throw new AssertionError(e); }
            }
            return rows == null ? null : new Cursor(rows, issue);
        }
    }
    private Resolver getContentResolver() { return resolver; }
    private String cacheKey(Uri tree, String path) { return tree.value + ":" + path; }
    // PRODUCTION_METHODS
    private static void check(boolean value, String message) { if (!value) throw new AssertionError(message); }
    private static void testClearDuringTextListing() throws Exception {
        var f = new AndroidResourcePathFixture();
        var tree = new Uri("tree");
        f.resolver.children.put("tree:root", List.<String[]>of(new String[]{"sounds", "Sounds"}));
        f.resolver.children.put("tree:sounds", List.<String[]>of(new String[]{"old", "Readme.TXT"}));
        check("sounds".equals(f.resolveDocumentId(tree, "Sounds")), "Resolve directory before listing");
        f.resolver.gatedUri = "tree:sounds";
        f.resolver.queryEntered = new CountDownLatch(1);
        f.resolver.releaseQuery = new CountDownLatch(1);
        Thread listing = new Thread(() -> f.listTreeTextFiles("tree", "Sounds"));
        listing.start();
        check(f.resolver.queryEntered.await(5, TimeUnit.SECONDS), "Listing acquired old provider snapshot");
        Thread clearing = new Thread(f::clearTransientTreeFileCache);
        clearing.start();
        // Let clear either complete or block on the listing's transaction.
        long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(5);
        while (clearing.isAlive() && clearing.getState() != Thread.State.BLOCKED && System.nanoTime() < deadline)
            Thread.yield();
        check(!clearing.isAlive() || clearing.getState() == Thread.State.BLOCKED, "Clear reached its synchronization boundary");
        f.resolver.children.put("tree:sounds", List.<String[]>of(new String[]{"new", "Readme.TXT"}));
        f.resolver.releaseQuery.countDown();
        listing.join(5000);
        clearing.join(5000);
        check(!listing.isAlive() && !clearing.isAlive(), "Listing and clear finish");
        f.resolver.gatedUri = null;
        check("new".equals(f.resolveDocumentId(tree, "Sounds/Readme.TXT")), "In-flight listing cannot resurrect aliases after clear");
    }

    private static void testReleaseClearsOnlyRemovedChartIndex() {
        var original = new AndroidResourcePathFixture();
        check(original.deferTreePermissionRelease("tree", "root").equals(SUCCESS_RESULT), "Saved release");
        var f = new AndroidResourcePathFixture();
        f.store = original.store;
        check(f.pendingTreePermissionReleases().equals("{tree=root}"), "Pending release survives restart");
        f.chartIdsByTree.put("tree", Map.of("first.bms", "stale"));
        f.chartIdsByTree.put("other", Map.of("second.bms", "retained"));
        f.resourceDirectoryCache.rememberAlias("tree:asset", "old");
        f.resourceDirectoryCache.rememberAlias("other:asset", "other");
        f.resourceDirectoryCache.remember("tree:root", new ResourceDirectoryCache.Directory(null));
        f.resourceDirectoryCache.remember("other:root", new ResourceDirectoryCache.Directory(null));
        check(f.releaseTreePermission("tree").equals(SUCCESS_RESULT), "Released tree");
        check(f.pendingTreePermissionReleases().equals("{}"), "Released tree leaves the pending set");
        check(!f.chartIdsByTree.containsKey("tree") && f.chartIdsByTree.containsKey("other")
                && f.resourceDirectoryCache.alias("tree:asset") == null && f.resourceDirectoryCache.get("tree:root") == null
                && f.resourceDirectoryCache.alias("other:asset").equals("other") && f.resourceDirectoryCache.get("other:root") != null,
                "Removed only obsolete chart index and aliases");
        check(f.releaseTreePermission("tree").equals(SUCCESS_RESULT)
                && f.resolver.releases == 1, "Already revoked grants need no second release");
    }

    private static void testIncompleteListings() {
        var tree = new Uri("tree");
        for (String issue : List.of("loading", "error", "late-error")) {
            var f = new AndroidResourcePathFixture();
            f.resolver.children.put("tree:root", List.<String[]>of(new String[]{"stale", "song.txt"}));
            f.resolver.issue = issue;
            check(f.cacheTreeDirectory("tree", "[\"\",\"song.txt\"]").startsWith(ERROR_PREFIX),
                    "Incomplete preparation reports failure");
            check(f.listTreeTextFiles("tree", "").startsWith(ERROR_PREFIX), "Incomplete text listing reports failure");
            try {
                f.resolveDocumentId(tree, "song.txt");
                throw new AssertionError("Incomplete lookup retained a partial alias");
            } catch (IllegalStateException expected) {}
            f.resolver.children.put("tree:root", List.<String[]>of(new String[]{"ready", "song.txt"}));
            f.resolver.issue = null;
            check("ready".equals(f.resolveDocumentId(tree, "song.txt")), "Completed provider snapshot is retried");
        }
    }

    private static void testLargePreparation() {
        var f = new AndroidResourcePathFixture();
        var tree = new Uri("tree");
        List<String[]> rows = new ArrayList<>();
        for (int i = 0; i < 100000; ++i) rows.add(new String[]{"id" + i, "file" + i + ".ogg"});
        rows.add(new String[]{"one", "Clap.wav"});
        rows.add(new String[]{"two", "CLAP.wav"});
        f.resolver.children.put("tree:root", rows);
        StringBuilder encoded = new StringBuilder("[\"\",\"clap.wav\",\"missing.wav\"");
        for (int i = 99990; i < 100000; ++i) encoded.append(",\"FILE").append(i).append(".WAV\"");
        check("100002".equals(f.cacheTreeDirectory("tree", encoded.append("]").toString())), "Scanned all rows");
        for (int i = 99990; i < 100000; ++i) {
            check(f.resolveDocumentId(tree, "FILE" + i + ".WAV") == null, "Missing extension is cached");
            check(("id" + i).equals(f.resolveDocumentId(tree, "FILE" + i + ".OGG")), "Folded fallback extension");
        }
        check(f.resolveDocumentId(tree, "clap.wav") == null, "Folded collision remains ambiguous");
        check("one".equals(f.resolveDocumentId(tree, "Clap.wav")), "Exact match takes precedence");
        check(f.resolveDocumentId(tree, "missing.wav") == null, "Negative requested name is cached");
        check(f.resolver.queries == 1 && f.resourceDirectoryCache.retainedNames() < 50,
                "One scan retains only requested names, folded matches and aliases");
        for (int i = 0; i < 100000; ++i)
            f.resourceDirectoryCache.rememberAlias("tree/" + i + "x".repeat(42), "id" + i);
        check(f.resourceDirectoryCache.retainedNames() <= 65536 &&
                f.resourceDirectoryCache.retainedChars() <= 2 * 1024 * 1024, "Shared cache budget includes aliases");
    }

    public static void main(String[] args) throws Exception {
        testClearDuringTextListing();
        testIncompleteListings();
        testReleaseClearsOnlyRemovedChartIndex();
        testLargePreparation();
        var f = new AndroidResourcePathFixture();
        var tree = new Uri("tree");
        f.resolver.children.put("tree:root", List.<String[]>of(new String[]{"sounds", "Sounds"}));
        f.resolver.children.put("tree:sounds", new ArrayList<>(List.of(
                new String[]{"kick", "Kick.WAV"}, new String[]{"image", "音A.PNG"},
                new String[]{"one", "Clap.wav"}, new String[]{"two", "CLAP.wav"})));
        check("kick".equals(f.resolveDocumentId(tree, "sounds/kick.wav")), "Nested ASCII case fallback resolves resource");
        check("image".equals(f.resolveDocumentId(tree, "SOUNDS/音a.png")), "Non-ASCII bytes are preserved");
        check("one".equals(f.resolveDocumentId(tree, "Sounds/Clap.wav")), "Exact first spelling wins");
        check("two".equals(f.resolveDocumentId(tree, "Sounds/CLAP.wav")), "Exact second spelling wins");
        check(f.resolveDocumentId(tree, "sounds/clap.wav") == null, "Ambiguous folded match fails");
        check(f.resolver.queries == 2, "One provider listing per directory for all references");
        for (int i = 0; i < 1000; ++i) check(f.resolveDocumentId(tree, "sounds/absent" + i + ".wav") == null, "Missing resource");
        check(f.resolver.queries == 2, "Negative lookups reuse the complete directory index");
        f.resolver.children.get("tree:sounds").add(new String[]{"new", "New.WAV"});
        f.clearTransientTreeFileCache();
        check("new".equals(f.resolveDocumentId(tree, "sounds/new.wav")), "Next preparation sees provider changes");
        f.clearTransientTreeFileCache();
        int before = f.resolver.queries;
        check("5".equals(f.cacheTreeDirectory("tree", "[\"Sounds\",\"kick.wav\"]")), "Prewarm counts children");
        check("kick".equals(f.findChildDocumentId(tree, "sounds", "KICK.WAV")), "Prewarm feeds folded lookup");
        check(f.resolver.queries == before + 2, "Prewarm only queries the parent and target directory");
        f.clearTransientTreeFileCache();
        before = f.resolver.queries;
        var pool = Executors.newFixedThreadPool(6);
        try {
            var tasks = new ArrayList<Callable<String>>();
            for (int i = 0; i < 24; ++i) tasks.add(() -> f.resolveDocumentId(tree, "sounds/kick.wav"));
            for (var result : pool.invokeAll(tasks)) check("kick".equals(result.get()), "Concurrent lookup succeeds");
        } finally { pool.shutdownNow(); }
        check(f.resolver.queries == before + 2, "Concurrent requests share directory queries");
        // Oversized directory indexes retain bounded memory but still finish
        // resolving names at the end of the provider's listing.
        var large = new ArrayList<String[]>();
        String padding = "x".repeat(230);
        for (int i = 0; i < 6000; ++i) large.add(new String[]{"id" + i, padding + i + ".wav"});
        large.add(new String[]{"last", "Last.WAV"});
        f.resolver.children.put("tree:large", large);
        check("last".equals(f.findChildDocumentId(tree, "large", "last.wav")), "Oversized listing still resolves its final name");
        large.add(new String[]{"collision", "LAST.wav"});
        check(f.findChildDocumentId(tree, "large", "last.wav") == null, "Oversized listing still detects ambiguity");
        check("last".equals(f.findChildDocumentId(tree, "large", "Last.WAV")), "Oversized listing preserves exact match priority");
        for (int i = 0; i < 70; ++i) {
            String id = "dir" + i;
            f.resolver.children.put("tree:" + id, List.<String[]>of(new String[]{id, "File.WAV"}));
            check(id.equals(f.findChildDocumentId(tree, id, "file.wav")), "Bounded cache resolves many directories");
        }
        check("kick".equals(f.findChildDocumentId(tree, "sounds", "kick.wav")), "Evicted directories reload correctly");
        var other = new Uri("other");
        f.resolver.children.put("other:root", List.<String[]>of(new String[]{"different", "Sounds"}));
        check("different".equals(f.resolveDocumentId(other, "sounds")), "Different tree with same IDs is isolated");
        f.clearTransientTreeFileCache();
        f.resolver.children.remove("tree:sounds");
        try {
            f.resolveDocumentId(tree, "sounds/kick.wav");
            throw new AssertionError("Provider failure must not look like a missing asset");
        } catch (IllegalStateException expected) {}
        f.resolver.children.put("tree:sounds", List.<String[]>of(new String[]{"restored", "Kick.WAV"}));
        check("restored".equals(f.resolveDocumentId(tree, "sounds/kick.wav")), "Failed listing is retried");
    }
}
