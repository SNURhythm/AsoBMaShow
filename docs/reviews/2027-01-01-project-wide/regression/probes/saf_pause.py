"""A Java-only fake SAF cursor. deleteDocument increments an in-memory counter."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from review_probe import ROOT

java = ROOT / "android/app/src/main/java/com/snurhythm/asobmashow"
source = (java / "SafChartFolderSource.java").read_text()
body = source[source.index("    @Override public void delete("):source.index("    private static void requireComplete(")]
engine = (java / "ChartFolderImport.java").read_text()
entry = engine[engine.index("    static final class Entry {"):].split("\n    }", 1)[0] + "\n    }\n"
assert engine.index("if (!control.continueWithoutWaiting(generation)) continue validate;") < engine.index("source.delete(child.entry);")
driver = r"""
package com.snurhythm.asobmashow;
import java.io.IOException;
import java.io.InterruptedIOException;

final class ChartFolderImport {
""" + entry + r"""
}

interface Delete {
    void delete(ChartFolderImport.Entry file) throws IOException;
}

public final class PauseProbe implements Delete {
    static final class Uri {}
    static final class SafImportCancellation {
        static final class Operation implements AutoCloseable {
            Object signal;
            public void close() {}
        }
        Operation begin() { return new Operation(); }
    }
    static final class Cursor implements AutoCloseable {
        boolean moveToFirst() { return true; }
        boolean moveToNext() { return false; }
        public void close() {}
    }
    final class Resolver {
        Cursor query(Uri target, Object columns, Object filter, Object args, Object order, Object signal) {
            state = afterQuery;
            return new Cursor();
        }
        void count() { ++calls; }
    }
    static final class DocumentsContract {
        static boolean deleteDocument(Resolver fake, Uri target) {
            fake.count();
            return true;
        }
    }
    int state = 1, afterQuery, calls;
    final ChartImportCopyControl control = new ChartImportCopyControl(() -> state, () -> false);
    final Resolver resolver = new Resolver();
    final SafImportCancellation providerCalls = new SafImportCancellation();
    final Object COLUMNS = null;
    final ChartFolderImport.Entry row = new ChartFolderImport.Entry("x", "a.bms", false, 11, 33);
    void requireComplete(Cursor cursor) {}
    Uri document(String id) { return new Uri(); }
    ChartFolderImport.Entry entry(Cursor cursor) { return row; }
""" + body + r"""
    public static void main(String[] args) throws IOException {
        for (int state : new int[]{1, 0, -1}) {
            PauseProbe probe = new PauseProbe();
            probe.afterQuery = state;
            long generation = probe.control.pauseGeneration();
            if (!probe.control.continueWithoutWaiting(generation)) throw new AssertionError();
            try {
                probe.delete(probe.row);
            } catch (InterruptedIOException cancelled) {
                if (state >= 0) throw cancelled;
            }
            boolean permitted = state >= 0 && probe.control.continueWithoutWaiting(generation);
            System.out.println("state=" + state + " permitted=" + permitted + " requests=" + probe.calls);
        }
    }
}
"""
with TemporaryDirectory(prefix="asobma-pause-") as temp:
    path = Path(temp) / "PauseProbe.java"
    path.write_text(driver)
    subprocess.run(["javac", "--release", "17", "-d", temp, java / "ChartImportCopyControl.java", path],
                   check=True, cwd=temp)
    subprocess.run(["java", "-cp", temp, "com.snurhythm.asobmashow.PauseProbe"],
                   check=True, cwd=temp, timeout=15)
