package com.snurhythm.asobmashow;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.os.CancellationSignal;
import android.provider.OpenableColumns;

import java.io.IOException;
import java.util.Locale;
import java.util.concurrent.Future;
import java.util.concurrent.SynchronousQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;

/** Provider metadata can block even after cancellation, especially getType(), which has no signal. */
final class ArchiveImportMetadata {
    private static final ThreadPoolExecutor queries = new ThreadPoolExecutor(
            0, 2, 30, TimeUnit.SECONDS, new SynchronousQueue<>(), action -> {
                Thread thread = new Thread(action, "archive-metadata");
                thread.setDaemon(true);
                return thread;
            });

    static String read(ContentResolver resolver, Uri uri, ChartImportCopyControl control) throws Exception {
        CancellationSignal signal = new CancellationSignal();
        Future<String> query = queries.submit(() -> {
            String name = displayNameForUri(resolver, uri, signal);
            signal.throwIfCanceled();
            if (isSupportedArchiveFileName(name)) return name;
            return isSupportedArchiveMimeType(resolver.getType(uri)) ? name : null;
        });
        try {
            while (true) {
                control.checkCancellation();
                try {
                    String name = query.get(50, TimeUnit.MILLISECONDS);
                    control.checkpoint();
                    if (name == null) throw new IOException("Selected file is not a supported archive.");
                    return name;
                } catch (TimeoutException pending) {
                    // Poll native cancellation while the provider is busy.
                }
            }
        } finally {
            if (!query.isDone()) {
                query.cancel(true);
                signal.cancel();
            }
        }
    }

    static String[] archiveMimeTypes() {
        return new String[] {
                "application/zip",
                "application/x-zip-compressed",
                "application/x-7z-compressed",
                "application/vnd.rar",
                "application/x-rar-compressed",
                "application/x-lha",
                "application/x-lzh-compressed",
                "application/x-lzh",
                "application/x-tar",
                "application/gzip",
                "application/x-gzip",
                "application/x-bzip2",
                "application/x-xz",
                "application/zstd",
                "application/x-zstd"
        };
    }

    private static boolean isSupportedArchiveMimeType(String mimeType) {
        if (mimeType == null) {
            return false;
        }
        String lower = mimeType.toLowerCase(Locale.US);
        for (String archiveMimeType : archiveMimeTypes()) {
            if (lower.equals(archiveMimeType)) {
                return true;
            }
        }
        return false;
    }

    private static boolean isSupportedArchiveFileName(String displayName) {
        if (displayName == null) {
            return false;
        }
        String lower = displayName.toLowerCase(Locale.US);
        String[] archiveExtensions = new String[] {
                ".tar.bz2", ".tar.gz", ".tar.xz", ".tar.zst", ".tbz2",
                ".tgz", ".txz", ".tzst", ".zip", ".zipx", ".cbz", ".7z",
                ".cb7", ".rar", ".cbr", ".lzh", ".lha", ".tar", ".gz",
                ".bz2", ".xz", ".zst"
        };
        for (String extension : archiveExtensions) {
            if (lower.endsWith(extension)) {
                return true;
            }
        }
        return false;
    }

    private static String displayNameForUri(ContentResolver resolver, Uri uri, CancellationSignal signal) {
        if (uri == null) {
            return "imported-archive";
        }
        if (ContentResolver.SCHEME_CONTENT.equals(uri.getScheme())) {
            try (Cursor cursor = resolver.query(
                    uri, new String[] { OpenableColumns.DISPLAY_NAME },
                    null, null, null, signal)) {
                if (cursor != null && cursor.moveToFirst()) {
                    int column = cursor.getColumnIndex(OpenableColumns.DISPLAY_NAME);
                    if (column >= 0) {
                        String name = cursor.getString(column);
                        if (name != null && !name.isEmpty()) {
                            return name;
                        }
                    }
                }
            } catch (RuntimeException ignored) {
                signal.throwIfCanceled();
            }
        }
        String last = uri.getLastPathSegment();
        return last == null || last.isEmpty() ? "imported-archive" : last;
    }
}
