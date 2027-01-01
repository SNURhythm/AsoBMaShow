package com.snurhythm.asobmashow;

import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.SystemClock;
import android.provider.DocumentsContract;
import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;

public final class AndroidDocumentsActivityFixture extends Context {
    private static final String SUCCESS_RESULT = "__OK__", ERROR_PREFIX = "__ERROR__:";
    private boolean externalAvailable;
    private File internal;
    private Intent launched;

    AndroidDocumentsActivityFixture(File root, boolean externalAvailable) {
        super(root);
        this.externalAvailable = externalAvailable;
    }
    @Override public File getFilesDir() { return internal == null ? super.getFilesDir() : internal; }
    @Override public File getExternalFilesDir(String type) {
        return externalAvailable ? super.getExternalFilesDir(type) : null;
    }
    public android.content.pm.PackageManager getPackageManager() {
        return new android.content.pm.PackageManager();
    }
    public void startActivity(Intent intent) { launched = intent; }
    private String storagePathForTree(Uri uri) { return ""; }
    private String messageForException(Exception error, String fallback) { return error.getMessage(); }

    // PRODUCTION_METHODS

    private static void check(boolean value, String message) {
        if (!value) throw new AssertionError(message);
    }

    public static void main(String[] args) throws Exception {
        Path base = Files.createTempDirectory("activity-documents-").toRealPath();
        try {
            Path realFiles = Files.createDirectories(base.resolve("real/package/files"));
            Files.createSymbolicLink(base.resolve("alias"), base.resolve("real"));
            AndroidDocumentsActivityFixture activity = new AndroidDocumentsActivityFixture(
                    base.resolve("alias/package/files").toFile(), args[0].equals("external"));
            if (args[0].startsWith("volume-")) {
                boolean initiallyExternal = args[0].equals("volume-external");
                activity.externalAvailable = initiallyExternal;
                activity.internal = Files.createDirectories(base.resolve("private/files")).toFile();
                Path internal = activity.internal.toPath();
                String[] records = {"scores.db", "replays.db", "replay/1.brd"};
                for (Path files : new Path[]{internal, realFiles}) {
                    Path profile = Files.createDirectories(files.resolve("Documents/profiles/same"));
                    Files.createDirectory(profile.resolve("replay"));
                    for (String file : records) Files.writeString(profile.resolve(file), files.toString() + file);
                }
                Path expected = initiallyExternal ? realFiles : internal;
                AsoBMaShowDocumentsProvider.initializeDocuments(activity);
                for (boolean connected : new boolean[]{true, false, true}) {
                    activity.externalAvailable = connected;
                    check(AsoBMaShowDocumentsProvider.filesDirectoryForSession(activity).toPath().equals(expected),
                            "Native and Files storage must stay fixed until restart");
                    if (initiallyExternal && !connected) {
                        try {
                            AsoBMaShowDocumentsProvider.documentsDirectory(activity);
                            throw new AssertionError("Import resolved a disconnected volume");
                        } catch (java.io.FileNotFoundException expectedFailure) { }
                        try {
                            AsoBMaShowDocumentsProvider.initializeDocuments(activity);
                            throw new AssertionError("A disconnected volume resolved into a different profile");
                        } catch (java.io.FileNotFoundException expectedFailure) { }
                        continue;
                    }
                    check(AsoBMaShowDocumentsProvider.documentsDirectory(activity).toPath()
                                    .equals(expected.resolve("Documents")),
                            "Directory sync must use the provider's session root");
                    DocumentsPathPolicy active = AsoBMaShowDocumentsProvider.initializeDocuments(activity);
                    for (String file : records) {
                        Path resolved = active.resolve("documents:profiles/same/" + file).toPath();
                        check(Files.readString(resolved).equals(expected.toString() + file),
                                "Profile or replay crossed volumes");
                    }
                }
                return;
            }
            DocumentsPathPolicy policy = AsoBMaShowDocumentsProvider.initializeDocuments(activity);
            if (args[0].equals("symlink")) {
                Path outside = Files.createDirectory(base.resolve("outside"));
                Files.createSymbolicLink(realFiles.resolve("Documents/BMS"), outside);
                check(activity.openDocumentsFolder().startsWith(ERROR_PREFIX),
                        "Open in Files must reject a symlinked BMS directory");
                try {
                    activity.documentsBmsDirectory();
                    throw new AssertionError("Import helper accepted a symlinked BMS directory");
                } catch (Exception expected) {
                    check(expected instanceof IOException, "BMS symlink rejection must be an I/O error");
                }
                try (var children = Files.list(outside)) {
                    check(children.findAny().isEmpty(), "Rejected BMS symlink changed external storage");
                }
                return;
            }
            String opened = activity.openDocumentsFolder();
            check(SUCCESS_RESULT.equals(opened), "Open in Files failed: " + opened);
            check(activity.launched != null && "documents".equals(activity.launched.data.documentId)
                            && DocumentsContract.Root.MIME_TYPE_ITEM.equals(activity.launched.mimeType),
                    "Open in Files must launch the provider root using its root MIME type");
            File bms = activity.documentsBmsDirectory();
            check(bms.equals(realFiles.resolve("Documents/BMS").toFile()),
                    "Activity import destination must use the policy's canonical root");
            for (boolean move : new boolean[]{false, true}) {
                File output = new File(bms, move ? "Move" : "Copy");
                ChartFolderImport.Result result = activity.copyTreeUriToBmsFolder(new Uri(), output, move,
                        new ChartImportCopyControl(() -> 1, () -> false), (f, t, b, tb, n, p) -> {});
                check(result.complete, "Folder import failed: " + result.error);
                check(Arrays.equals(Files.readAllBytes(output.toPath().resolve("chart.bms")),
                                SafChartFolderSource.CONTENT), "Imported bytes differ");
                check(SafChartFolderSource.deleted == move, "Source deletion must follow Copy/Move selection");
                check(policy.documentId(output).equals("documents:BMS/" + (move ? "Move" : "Copy")),
                        "Imported output is not owned by the canonical Documents root");
            }
        } finally {
            try (var paths = Files.walk(base)) {
                for (Path path : paths.sorted(Comparator.reverseOrder()).toList()) Files.delete(path);
            }
        }
    }
}
