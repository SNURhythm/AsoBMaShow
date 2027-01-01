package com.snurhythm.asobmashow;

import java.io.*;
import java.util.Locale;
import java.util.concurrent.*;
import java.util.concurrent.atomic.AtomicBoolean;

/** Provider doubles cover blocking cancellation without launching the Android picker. */
public final class AndroidArchiveMetadataFixture {
    static class Uri {
        String getScheme() { return "content"; }
        String getLastPathSegment() { return "fallback.zip"; }
    }
    static class CancellationSignal {
        volatile boolean cancelled;
        void cancel() { cancelled = true; }
        void throwIfCanceled() { if (cancelled) throw new CancellationException(); }
    }
    static class OpenableColumns { static final String DISPLAY_NAME = "name"; }
    static class Cursor implements AutoCloseable {
        final String name;
        Cursor(String name) { this.name = name; }
        boolean moveToFirst() { return true; }
        int getColumnIndex(String key) { return 0; }
        String getString(int column) { return name; }
        public void close() {}
    }
    static class ContentResolver {
        static final String SCHEME_CONTENT = "content";
        String displayName = "archive.7z", mimeType = "application/zip";
        volatile boolean holdQuery, holdMime;
        volatile int mimeQueries;
        volatile CancellationSignal observed;
        final CountDownLatch started = new CountDownLatch(1);
        Cursor query(Uri uri, String[] columns, String selection, String[] args, String order,
                     CancellationSignal signal) {
            observed = signal;
            if (holdQuery) {
                started.countDown();
                while (!signal.cancelled) Thread.yield();
                signal.throwIfCanceled();
            }
            return new Cursor(displayName);
        }
        String getType(Uri uri) {
            ++mimeQueries;
            started.countDown();
            while (holdMime) Thread.yield();
            return mimeType;
        }
    }

    static ARCHIVE_IMPORT_METADATA

    public static void main(String[] arguments) throws Exception {
        ContentResolver ready = new ContentResolver();
        ChartImportCopyControl control = new ChartImportCopyControl(() -> 1, () -> false);
        assert ArchiveImportMetadata.read(ready, new Uri(), control).equals("archive.7z");
        assert ready.mimeQueries == 0;
        ready.displayName = "no-extension";
        assert ArchiveImportMetadata.read(ready, new Uri(), control).equals("no-extension");
        assert ready.mimeQueries == 1;
        ready.mimeType = "text/plain";
        try {
            ArchiveImportMetadata.read(ready, new Uri(), control);
            throw new AssertionError("unsupported type must fail");
        } catch (IOException expected) {}
        for (boolean blockName : new boolean[]{true, false}) {
            ContentResolver slow = new ContentResolver();
            slow.holdQuery = blockName;
            slow.holdMime = !blockName;
            slow.displayName = "no-extension";
            AtomicBoolean cancelled = new AtomicBoolean();
            FutureTask<Boolean> worker = new FutureTask<>(() -> {
                try {
                    ArchiveImportMetadata.read(slow, new Uri(), new ChartImportCopyControl(() -> 1, cancelled::get));
                    return true;
                } catch (InterruptedIOException expected) {
                    return false;
                }
            });
            new Thread(worker).start();
            assert slow.started.await(2, TimeUnit.SECONDS);
            cancelled.set(true);
            assert !worker.get(1, TimeUnit.SECONDS) : "cancelled query must not reach the copy";
            assert slow.observed.cancelled;
            slow.holdMime = false;
        }
    }
}
