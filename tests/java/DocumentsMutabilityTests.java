package com.snurhythm.asobmashow;

import android.content.Context;
import android.database.MatrixCursor;
import android.os.ParcelFileDescriptor;
import android.provider.DocumentsContract.Document;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Comparator;

public final class DocumentsMutabilityTests {
    private static final String ROOT = "documents:";
    private static final byte[] SENTINEL = {1, 7, 23, 91};
    private static final int MUTATIONS = Document.FLAG_SUPPORTS_WRITE | Document.FLAG_SUPPORTS_DELETE
            | Document.FLAG_SUPPORTS_RENAME | Document.FLAG_DIR_SUPPORTS_CREATE;
    interface Action { void run() throws Exception; }

    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }

    private static void denied(Action action) throws Exception {
        try { action.run(); }
        catch (IOException | SecurityException expected) { return; }
        throw new AssertionError("Protected mutation was accepted");
    }

    private static void seed(Path root, String relative) throws IOException {
        Path file = root.resolve(relative);
        Files.createDirectories(file.getParent());
        Files.write(file, SENTINEL);
    }

    private static int flags(AsoBMaShowDocumentsProvider provider, String relative) throws IOException {
        MatrixCursor cursor = (MatrixCursor)provider.queryDocument(ROOT + relative, null);
        check(cursor.rows.size() == 1, "Expected one document row");
        return (Integer)cursor.rows.get(0).get(Document.COLUMN_FLAGS);
    }

    private static void importReservation(AsoBMaShowDocumentsProvider provider, Path documents, boolean move)
            throws Exception {
        String bms = provider.createDocument(ROOT, Document.MIME_TYPE_DIR, "BMS");
        Path output = documents.resolve("BMS/Imported");
        check(AsoBMaShowDocumentsProvider.DOCUMENT_MUTATION_LOCK == DocumentsMutationGuard.LOCK,
                "Provider and import must share the same mutation monitor");
        try (DocumentsMutationGuard.Reservation reservation = DocumentsMutationGuard.reserveNewDestination(output.toFile())) {
            denied(() -> provider.createDocument(bms, Document.MIME_TYPE_DIR, "Imported"));
            denied(() -> provider.deleteDocument(bms));
            denied(() -> provider.renameDocument(bms, "MovedBMS"));
            String sibling = provider.createDocument(bms, Document.MIME_TYPE_DIR, "Sibling");
            provider.deleteDocument(sibling);
            if (!move) {
                seed(documents, "BMS/Imported/chart.bms");
            } else {
                ChartFolderImport.Entry root = new ChartFolderImport.Entry("root", "root", true, -1, 100);
                ChartFolderImport.Entry album = new ChartFolderImport.Entry("album", "Album", true, -1, 100);
                ChartFolderImport.Entry chart = new ChartFolderImport.Entry("chart", "chart.bms", false, SENTINEL.length, 100);
                ChartFolderImport.Entry nestedChart = new ChartFolderImport.Entry("nested", "chart.bms", false, SENTINEL.length, 100);
                java.util.Set<String> removed = new java.util.HashSet<>();
                ChartFolderImport.Source source = new ChartFolderImport.Source() {
                    public ChartFolderImport.Entry root() { return root; }
                    public java.util.List<ChartFolderImport.Entry> children(ChartFolderImport.Entry directory) {
                        if (directory == root) return removed.contains("album") ? java.util.List.of(chart)
                                : java.util.List.of(album, chart);
                        return java.util.List.of(nestedChart);
                    }
                    public java.io.InputStream open(ChartFolderImport.Entry file) {
                        return new java.io.ByteArrayInputStream(SENTINEL);
                    }
                    public void delete(ChartFolderImport.Entry directory) throws IOException {
                        check(Thread.holdsLock(DocumentsMutationGuard.LOCK),
                                "Source removal must be serialized with Files mutations");
                        try {
                            verifyImportBlocked(provider, "BMS/Imported/Album/chart.bms");
                            if (directory == root) verifyImportBlocked(provider, "BMS/Imported/chart.bms");
                        } catch (Exception error) { throw new IOException(error); }
                        removed.add(directory.id);
                    }
                };
                ChartFolderImport.Result result = ChartFolderImport.run(source, reservation.canonicalOutput,
                        true, new ChartImportCopyControl(() -> 1, () -> false),
                        (copied, total, bytes, totalBytes, name, phase) -> {}, () -> {}, DocumentsMutationGuard.LOCK);
                check(result.complete && removed.contains("root") && removed.contains("album"),
                        "Reserved move did not finish: " + result.error);
                check(Arrays.equals(Files.readAllBytes(output.resolve("Album/chart.bms")), SENTINEL),
                        "Previously moved child copy was damaged");
            }
            verifyImportBlocked(provider, "BMS/Imported/chart.bms");
            try (ParcelFileDescriptor descriptor = provider.openDocument(ROOT + "BMS/Imported/chart.bms", "r", null)) {
                check(Arrays.equals(descriptor.readBytes(), SENTINEL), "Import reservation must allow reads");
            }
        }
        // Releasing the lease restores every normal Files operation.
        String created = provider.createDocument(ROOT + "BMS/Imported", "application/octet-stream", "new.bms");
        try (ParcelFileDescriptor descriptor = provider.openDocument(created, "rwt", null)) {
            descriptor.writeBytes(SENTINEL);
        }
        String renamed = provider.renameDocument(ROOT + "BMS/Imported", "Finished");
        provider.deleteDocument(renamed);
        check(!Files.exists(documents.resolve("BMS/Finished")), "Released reservation still blocks Files");
    }

    private static void acknowledgeRefresh(Context context, DocumentsLibraryChanges changes, String operation) {
        check(context.getSharedPreferences("documents-provider", Context.MODE_PRIVATE)
                        .getBoolean("library-dirty", false),
                operation + " did not persist the library dirty flag");
        long revision = changes.readyRevision(android.os.SystemClock.elapsedRealtime() + 3000);
        check(revision != 0, operation + " did not queue a library refresh");
        changes.acknowledge(revision);
        check(!context.getSharedPreferences("documents-provider", Context.MODE_PRIVATE)
                        .getBoolean("library-dirty", false),
                operation + " acknowledgement did not clear the dirty flag");
    }

    private static void aliasRefresh(AsoBMaShowDocumentsProvider provider, Context context, String alias)
            throws Exception {
        DocumentsLibraryChanges changes = AsoBMaShowDocumentsProvider.changes(context);
        String folder = provider.createDocument(ROOT, Document.MIME_TYPE_DIR, alias);
        acknowledgeRefresh(context, changes, "Create " + alias);
        String file = provider.createDocument(folder, "application/octet-stream", "chart.bms");
        acknowledgeRefresh(context, changes, "Create chart under " + alias);
        try (ParcelFileDescriptor descriptor = provider.openDocument(file, "rwt", null)) {
            descriptor.writeBytes(SENTINEL);
            check(context.getSharedPreferences("documents-provider", Context.MODE_PRIVATE)
                            .getBoolean("library-dirty", false),
                    "Opening a writer must persist dirty state before close");
            check(changes.readyRevision(android.os.SystemClock.elapsedRealtime() + 3000) == 0,
                    "Refresh must wait for open writers");
        }
        acknowledgeRefresh(context, changes, "Write under " + alias);
        file = provider.renameDocument(file, "renamed.bms");
        acknowledgeRefresh(context, changes, "Rename under " + alias);
        provider.deleteDocument(file);
        acknowledgeRefresh(context, changes, "Delete chart under " + alias);
        provider.deleteDocument(folder);
        acknowledgeRefresh(context, changes, "Delete " + alias);
    }

    private static void renamedWriterRefresh(AsoBMaShowDocumentsProvider provider, Context context)
            throws Exception {
        DocumentsLibraryChanges changes = AsoBMaShowDocumentsProvider.changes(context);
        String incoming = provider.createDocument(ROOT, Document.MIME_TYPE_DIR, "Incoming");
        String first = provider.createDocument(incoming, "application/octet-stream", "first.bms");
        String second = provider.createDocument(incoming, "application/octet-stream", "second.bms");
        try (ParcelFileDescriptor ordinary = provider.openDocument(first, "wt", null)) {
            ordinary.writeBytes(SENTINEL);
        }
        check(changes.readyRevision(android.os.SystemClock.elapsedRealtime() + 3000) == 0,
                "Unrelated Documents writes should not request library refresh");
        check(!context.getSharedPreferences("documents-provider", Context.MODE_PRIVATE)
                        .getBoolean("library-dirty", false),
                "Unrelated Documents writes should not persist dirty state");
        try (ParcelFileDescriptor one = provider.openDocument(first, "wt", null)) {
            try (ParcelFileDescriptor two = provider.openDocument(second, "wt", null)) {
                one.writeBytes(new byte[]{1});
                provider.renameDocument(incoming, "BMS");
                long revision = changes.readyRevision(android.os.SystemClock.elapsedRealtime() + 3000);
                check(revision == 0, "Renaming into BMS must not refresh while writers remain open");
                changes.acknowledge(revision);
                two.writeBytes(SENTINEL);
            }
            check(changes.readyRevision(android.os.SystemClock.elapsedRealtime() + 3000) == 0,
                    "Refresh must wait for every writer opened before the rename");
            one.writeBytes(SENTINEL);
        }
        check(changes.readyRevision(android.os.SystemClock.elapsedRealtime()) == 0,
                "Writer close must restart the refresh debounce");
        acknowledgeRefresh(context, changes, "Finish writers after folder rename");
    }

    private static void fallbackAlias(Path temporary) throws Exception {
        Path realFiles = Files.createDirectories(temporary.resolve("data/data/package/files"));
        Path alias = Files.createSymbolicLink(temporary.resolve("user0"), temporary.resolve("data/data"));
        Context context = new Context(alias.resolve("package/files").toFile()) {
            @Override public java.io.File getExternalFilesDir(String type) { return null; }
        };
        AsoBMaShowDocumentsProvider provider = new AsoBMaShowDocumentsProvider();
        provider.attachContext(context);
        AsoBMaShowDocumentsProvider.initializeDocuments(context);
        check(Files.isDirectory(realFiles.resolve("Documents/Skins")),
                "Aliased internal fallback must initialize canonical Documents");
        String folder = provider.createDocument(ROOT, Document.MIME_TYPE_DIR, "BMS");
        String file = provider.createDocument(folder, "application/octet-stream", "chart.bms");
        try (ParcelFileDescriptor writer = provider.openDocument(file, "wt", null)) {
            writer.writeBytes(SENTINEL);
        }
        check(Arrays.equals(Files.readAllBytes(realFiles.resolve("Documents/BMS/chart.bms")), SENTINEL),
                "Fallback provider writes must reach the canonical internal root");
        provider.deleteDocument(folder);
        check(!Files.exists(realFiles.resolve("Documents/BMS")), "Fallback provider deletion failed");
    }

    private static void verifyImportBlocked(AsoBMaShowDocumentsProvider provider, String relative) throws Exception {
        for (String mode : new String[]{"w", "wt", "wa", "rw", "rwt"}) {
            denied(() -> provider.openDocument(ROOT + relative, mode, null));
        }
        denied(() -> provider.deleteDocument(ROOT + relative));
        denied(() -> provider.renameDocument(ROOT + relative, "changed.bms"));
        denied(() -> provider.createDocument(ROOT + "BMS/Imported", "application/octet-stream", "other.bms"));
        denied(() -> provider.deleteDocument(ROOT + "BMS/Imported"));
        denied(() -> provider.renameDocument(ROOT + "BMS/Imported", "Moved"));
        denied(() -> provider.deleteDocument(ROOT + "BMS"));
        denied(() -> provider.renameDocument(ROOT + "BMS", "MovedBMS"));
    }

    private static void maintenanceReaders(AsoBMaShowDocumentsProvider provider, Context context,
                                           Path documents) throws Exception {
        seed(documents, "BMS/charts.zip");
        seed(documents, "other.zip");
        Path archive = documents.resolve("BMS/charts.zip");
        DocumentsLibraryChanges changes = AsoBMaShowDocumentsProvider.changes(context);
        try (ParcelFileDescriptor first = provider.openDocument(ROOT + "BMS/charts.zip", "r", null)) {
            try (ParcelFileDescriptor second = provider.openDocument(ROOT + "BMS/charts.zip", "r", null)) {
                check(Arrays.equals(second.readBytes(), SENTINEL), "Concurrent export must remain readable");
                denied(() -> DocumentsMutationGuard.reserveExistingSubtrees(new String[]{archive.toString()}));
            }
            denied(() -> DocumentsMutationGuard.reserveExistingSubtrees(new String[]{archive.toString()}));
            denied(() -> DocumentsMutationGuard.reserveExistingSubtrees(new String[]{archive.getParent().toString()}));
            check(Arrays.equals(first.readBytes(), SENTINEL), "Maintenance rejection must preserve export bytes");
        }
        check(changes.readyRevision(android.os.SystemClock.elapsedRealtime() + 3000) == 0,
                "Reader close must not schedule a library refresh");
        check(!context.getSharedPreferences("documents-provider", Context.MODE_PRIVATE)
                        .getBoolean("library-dirty", false), "Readers must not mark the library dirty");
        try (AutoCloseable maintenance = DocumentsMutationGuard.reserveExistingSubtrees(new String[]{archive.toString()})) {
            int opened = ParcelFileDescriptor.opened;
            denied(() -> provider.openDocument(ROOT + "BMS/charts.zip", "r", null));
            check(ParcelFileDescriptor.opened == opened, "Maintenance must reject readers before opening the file");
            try (ParcelFileDescriptor sibling = provider.openDocument(ROOT + "other.zip", "r", null)) {
                check(Arrays.equals(sibling.readBytes(), SENTINEL), "Unrelated export must remain available");
            }
        }
        try (ParcelFileDescriptor reader = provider.openDocument(ROOT + "BMS/charts.zip", "r", null)) {
            provider.renameDocument(ROOT + "BMS/charts.zip", "renamed.zip");
            provider.renameDocument(ROOT + "BMS", "Moved");
            denied(() -> DocumentsMutationGuard.reserveExistingSubtrees(
                    new String[]{documents.resolve("Moved/renamed.zip").toString()}));
            check(Arrays.equals(reader.readBytes(), SENTINEL), "Renaming must preserve the open export");
        }
        try (AutoCloseable maintenance = DocumentsMutationGuard.reserveExistingSubtrees(
                new String[]{documents.resolve("Moved").toString()})) {}
    }

    public static void main(String[] args) throws Exception {
        Path temporary = Files.createTempDirectory("documents-mutability-").toRealPath();
        try {
            if (args[0].equals("fallback-alias")) {
                fallbackAlias(temporary);
                return;
            }
            Context context = new Context(temporary.toFile());
            AsoBMaShowDocumentsProvider provider = new AsoBMaShowDocumentsProvider();
            provider.attachContext(context);
            provider.queryRoots(null);
            AsoBMaShowDocumentsProvider.initializeDocuments(context);
            Path documents = temporary.resolve("Documents");
            String scenario = args[0];
            String[] databases = {"db/chart.db", "db/chart.db-wal", "db/chart.db-shm",
                    "profiles/player/scores.db", "profiles/player/replays.db-journal"};
            if (scenario.equals("maintenance-readers")) {
                maintenanceReaders(provider, context, documents);
            } else if (scenario.equals("renamed-writers")) {
                renamedWriterRefresh(provider, context);
            } else if (scenario.startsWith("refresh-")) {
                aliasRefresh(provider, context, scenario.substring("refresh-".length()));
            } else if (scenario.equals("reserved-import") || scenario.equals("reserved-move")) {
                importReservation(provider, documents, scenario.equals("reserved-move"));
            } else if (scenario.startsWith("write-")) {
                for (String relative : databases) {
                    seed(documents, relative);
                    int opened = ParcelFileDescriptor.opened;
                    denied(() -> {
                        try (ParcelFileDescriptor descriptor = provider.openDocument(
                                ROOT + relative, scenario.substring(6), null)) {
                            descriptor.writeBytes(new byte[]{99});
                        }
                    });
                    check(ParcelFileDescriptor.opened == opened, "Write rejection occurred after opening the file");
                    check(Arrays.equals(Files.readAllBytes(documents.resolve(relative)), SENTINEL),
                            "Rejected write changed database contents");
                }
            } else if (scenario.equals("read-and-flags")) {
                for (String relative : databases) {
                    seed(documents, relative);
                    check((flags(provider, relative) & MUTATIONS) == 0, "Database advertises mutation support");
                    try (ParcelFileDescriptor descriptor = provider.openDocument(ROOT + relative, "r", null)) {
                        check(Arrays.equals(descriptor.readBytes(), SENTINEL), "Protected database is not readable");
                    }
                }
                for (String relative : new String[]{"db", "profiles", "profiles/player"}) {
                    check((flags(provider, relative) & MUTATIONS) == 0, "Protected directory advertises mutations");
                    MatrixCursor children = (MatrixCursor)provider.queryChildDocuments(ROOT + relative, null, null);
                    check(!children.rows.isEmpty(), "Protected subtree must remain visible");
                }
                check((flags(provider, "") & Document.FLAG_DIR_SUPPORTS_CREATE) != 0,
                        "Documents root must still support normal creation");
            } else if (scenario.equals("ancestors")) {
                for (String relative : databases) seed(documents, relative);
                for (String relative : new String[]{"", "db", "db/chart.db", "profiles", "profiles/player",
                        "profiles/player/scores.db"}) {
                    denied(() -> provider.renameDocument(ROOT + relative, "moved"));
                    denied(() -> provider.deleteDocument(ROOT + relative));
                }
                for (String relative : databases) {
                    check(Arrays.equals(Files.readAllBytes(documents.resolve(relative)), SENTINEL),
                            "Ancestor mutation damaged protected descendants");
                }
            } else if (scenario.equals("create-reserved")) {
                for (String name : new String[]{"db", "DB", "Db", "profiles", "PROFILES"}) {
                    for (String mime : new String[]{Document.MIME_TYPE_DIR, "application/octet-stream"}) {
                        denied(() -> provider.createDocument(ROOT, mime, name));
                        check(!Files.exists(documents.resolve(name)), "Reserved creation changed storage");
                    }
                }
            } else if (scenario.equals("rename-reserved")) {
                String source = provider.createDocument(ROOT, Document.MIME_TYPE_DIR, "ordinary");
                for (String name : new String[]{"db", "DB", "profiles", "PROFILES"}) {
                    denied(() -> provider.renameDocument(source, name));
                    check(Files.isDirectory(documents.resolve("ordinary")), "Reserved rename moved source");
                }
            } else if (scenario.equals("create-inside")) {
                for (String relative : databases) seed(documents, relative);
                for (String parent : new String[]{"db", "profiles", "profiles/player"}) {
                    denied(() -> provider.createDocument(ROOT + parent, "application/octet-stream", "new.db"));
                    denied(() -> provider.createDocument(ROOT + parent, Document.MIME_TYPE_DIR, "new-folder"));
                }
                denied(() -> provider.createDocument(ROOT, Document.MIME_TYPE_DIR, "db"));
                check(!Files.exists(documents.resolve("db (1)")), "Reserved name was silently collision-suffixed");
            } else if (scenario.equals("ordinary")) {
                // A user file can occupy the optional Skins directory's name.
                Files.delete(documents.resolve("Skins"));
                seed(documents, "Skins");
                seed(documents, "notes.txt");
                check((flags(provider, "notes.txt") & Document.FLAG_SUPPORTS_RENAME) != 0,
                        "A file named Skins must not block unrelated queries");
                provider.deleteDocument(provider.renameDocument(ROOT + "notes.txt", "renamed.txt"));
                AsoBMaShowDocumentsProvider.initializeDocuments(context);
                provider.renameDocument(ROOT + "Skins", "saved.bin");
                check(Arrays.equals(Files.readAllBytes(documents.resolve("saved.bin")), SENTINEL),
                        "Initializing Documents must preserve a file named Skins");
                provider.deleteDocument(ROOT + "saved.bin");
                check(!Files.exists(documents.resolve("Skins")), "Provider operations recreated Skins");
                AsoBMaShowDocumentsProvider.initializeDocuments(context);
                for (String folder : new String[]{"BMS", "Skins", "exports", "db-backup", "profiles-backup"}) {
                    String parent = folder.equals("Skins") ? ROOT + folder
                            : provider.createDocument(ROOT, Document.MIME_TYPE_DIR, folder);
                    String nested = provider.createDocument(parent, Document.MIME_TYPE_DIR, "db");
                    String file = provider.createDocument(nested, "application/octet-stream", "user.db");
                    check((flags(provider, file.substring(ROOT.length())) & Document.FLAG_SUPPORTS_WRITE) != 0,
                            "Ordinary database-like files must stay writable");
                    try (ParcelFileDescriptor descriptor = provider.openDocument(file, "rwt", null)) {
                        descriptor.writeBytes(SENTINEL);
                    }
                    String renamed = provider.renameDocument(file, "renamed.db");
                    try (ParcelFileDescriptor descriptor = provider.openDocument(renamed, "r", null)) {
                        check(Arrays.equals(descriptor.readBytes(), SENTINEL), "Ordinary rename changed bytes");
                    }
                    provider.deleteDocument(parent);
                    check(!Files.exists(documents.resolve(folder)), "Ordinary directory delete failed");
                }
            } else if (scenario.equals("aliases")) {
                seed(documents, "DB/chart.db");
                seed(documents, "PrOfIlEs/player/scores.db");
                for (String path : new String[]{"DB/chart.db", "PrOfIlEs/player/scores.db"}) {
                    denied(() -> provider.openDocument(ROOT + path, "rwt", null));
                }
                Files.createSymbolicLink(documents.resolve("alias"), documents.resolve("DB"));
                for (String path : new String[]{"alias/chart.db", "Skins/../DB/chart.db", "/DB/chart.db",
                        "DB//chart.db", "DB/./chart.db", "DB\\chart.db"}) {
                    denied(() -> provider.openDocument(ROOT + path, "rwt", null));
                }
                check(Arrays.equals(Files.readAllBytes(documents.resolve("DB/chart.db")), SENTINEL),
                        "Path alias bypass changed database contents");
            } else {
                throw new AssertionError("Unknown scenario: " + scenario);
            }
        } finally {
            try (var paths = Files.walk(temporary)) {
                for (Path path : paths.sorted(Comparator.reverseOrder()).toList()) Files.delete(path);
            }
        }
    }
}
