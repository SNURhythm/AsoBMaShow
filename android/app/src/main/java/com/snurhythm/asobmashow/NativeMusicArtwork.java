package com.snurhythm.asobmashow;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.system.Os;
import android.system.StructStat;

// The activity and foreground service share one notification-sized decode.
final class NativeMusicArtwork {
    private static final int MAX_SIDE = 384;
    private static String lastPath;
    private static StructStat lastStat;
    private static Bitmap thumbnail;

    private static boolean sameFile(StructStat a, StructStat b) {
        return a != null && a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size
                && a.st_mtim.equals(b.st_mtim) && a.st_ctim.equals(b.st_ctim);
    }

    static synchronized Bitmap load(String path) {
        if (path == null || path.trim().isEmpty()) return null;
        try {
            StructStat before = Os.stat(path);
            if (path.equals(lastPath) && sameFile(lastStat, before)) return thumbnail;
            BitmapFactory.Options options = new BitmapFactory.Options();
            options.inJustDecodeBounds = true;
            BitmapFactory.decodeFile(path, options);
            int side = Math.max(options.outWidth, options.outHeight);
            if (options.outWidth <= 0 || options.outHeight <= 0) return null;
            options.inJustDecodeBounds = false;
            options.inScaled = false;
            options.inSampleSize = 1;
            while (side > (long) MAX_SIDE * options.inSampleSize) options.inSampleSize *= 2;
            Bitmap decoded = BitmapFactory.decodeFile(path, options);
            if (decoded == null || !sameFile(before, Os.stat(path))) return null;
            lastPath = path;
            lastStat = before;
            thumbnail = decoded;
            return thumbnail;
        } catch (Exception ignored) {
            return null;
        }
    }

    private NativeMusicArtwork() {}
}
