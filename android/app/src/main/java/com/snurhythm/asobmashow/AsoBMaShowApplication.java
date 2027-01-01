package com.snurhythm.asobmashow;

import android.app.Application;
import android.system.ErrnoException;
import android.system.Os;

public final class AsoBMaShowApplication extends Application {
    @Override
    public void onCreate() {
        super.onCreate();
        try {
            String cachePath = getCacheDir().getAbsolutePath();
            // libc++ otherwise falls back to /data/local/tmp, outside app storage.
            Os.setenv("TMPDIR", cachePath, true);
            Os.setenv("SQLITE_TMPDIR", cachePath, true);
            // Pin the trusted container before SDL starts. Native code appends
            // Documents itself so it can still reject symlinks in the shared tree.
            Os.setenv("ASOBMSHOW_DOCUMENTS_CONTAINER",
                    AsoBMaShowDocumentsProvider.filesDirectoryForSession(this).getPath(), true);
        } catch (ErrnoException | java.io.IOException error) {
            throw new IllegalStateException("Could not configure application storage", error);
        }
        try {
            AsoBMaShowDocumentsProvider.initializeDocuments(this);
        } catch (java.io.IOException error) {
            android.util.Log.e("AsoBMaShow", "Could not initialize Documents/Skins", error);
        }
    }
}
