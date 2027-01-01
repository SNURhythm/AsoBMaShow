"""Exercise extracted Android handoff methods with synthetic provider responses."""
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[4]
sys.dont_write_bytecode = True
sys.path.insert(0, str(root / "tests"))
from android_folder_picker_lifecycle_tests import method

java = root / "android/app/src/main/java/com/snurhythm/asobmashow"
activity = (java / "AsoBMaShowActivity.java").read_text()
methods = "\n".join(method(activity, signature) for signature in (
    "public String exportDocument(", "private void copyStreamBounded(",
    "private void throwIfDocumentHandoffCancelled(", "private boolean isValidMimeType(",
    "private boolean isValidSuggestedFileName(", "private static class DocumentHandoffCancelledException",
    "private String copyDocumentUriToPrivateTemp(",
))
helpers = ["DocumentHandoff" + name + ".java" for name in
           ("ExportPolicy", "RestoreRegistry", "RollbackCoordinator", "UriKeyPolicy")]

fixture = r'''
package com.snurhythm.asobmashow;

import java.io.*;
import java.nio.file.*;
import java.util.UUID;

class NativeDocumentReview {
    static final String ERROR_PREFIX="__ERROR__:", CANCELLED_RESULT="__CANCELLED__", SUCCESS_RESULT="__OK__";
    static final DocumentHandoffRollbackCoordinator DOCUMENT_HANDOFF_ROLLBACKS =
        DocumentHandoffRollbackCoordinator.createDefault(Throwable::printStackTrace);
    enum DocumentHandoffKind { EXPORT }
    static class Looper { static int myLooper(){return 0;} static int getMainLooper(){return 1;} }
    static class Intent {
        static final int ACTION_CREATE_DOCUMENT=0, CATEGORY_OPENABLE=1, EXTRA_TITLE=2, FLAG_GRANT_WRITE_URI_PERMISSION=3;
        Intent(int i){} void addCategory(int i){} void setType(String s){}
        void putExtra(int i,String s){} void addFlags(int flags){}
    }
    static class DocumentHandoffOperation { boolean cancelled = false; }
    static class CancellationSignal {}
    static class Uri {
        String getScheme(){return "content";}
        String getAuthority(){return "example";}
    }
    static class DocumentSelection {
        DocumentHandoffOperation operation = new DocumentHandoffOperation();
        String result = "";
        Uri uri = new Uri();
    }
    static class DocumentsContract {
        static boolean isDocumentUri(Object a,Uri u){return true;}
        static String getDocumentId(Uri u){return "item";}
    }
    static class ContentResolver { static final String SCHEME_CONTENT="content"; }
    static class ParcelFileDescriptor {
        final RandomAccessFile file;
        final boolean failClose;
        ParcelFileDescriptor(Path path, String mode, boolean failClose) throws IOException {
            file = new RandomAccessFile(path.toFile(), mode.equals("r") ? "r" : "rw");
            if (mode.equals("rwt")) file.setLength(0);
            this.failClose = failClose;
        }
        FileDescriptor getFileDescriptor() throws IOException { return file.getFD(); }
        void close() throws IOException {
            file.close();
            if (failClose) throw new IOException("provider close error");
        }
    }
    DocumentSelection awaitDocumentSelection(Object kind,String token,Intent i){return new DocumentSelection();}
    boolean finishDocumentHandoffOperation(DocumentHandoffOperation op){return !op.cancelled;}
    boolean commitDocumentHandoffOperation(DocumentHandoffOperation op){return !op.cancelled;}
    boolean nativeCommitDocumentHandoff(String token){++commits;return true;}
    boolean registerDocumentHandoffIo(Object... args){return true;}
    void clearDocumentHandoffIo(Object... args){}
    void restoreEmptyDocument(Uri uri,DocumentHandoffRollbackCoordinator.Lease lease){
        DOCUMENT_HANDOFF_ROLLBACKS.finish(lease);
    }
    String messageForException(Exception e, String fallback){return e.toString();}
    void deleteRecursively(File directory){throw new AssertionError("unexpected cleanup");}
    File createPrivateDocumentHandoffBase(){return root.toFile();}
    NativeDocumentReview getContentResolver(){return this;}
    String test;
    Path root, destination;
    int commits;
    long queryDocumentSize(Uri u,CancellationSignal signal) throws IOException {
        if (test.equals("shortRead")) return 100;
        return Files.size(destination);
    }
    ParcelFileDescriptor openFileDescriptor(Uri u,String mode,CancellationSignal signal) throws IOException {
        if (test.equals("nullDescriptor")) return null;
        if (test.equals("lateWrite")) Files.writeString(destination, "another writer");
        return new ParcelFileDescriptor(destination, mode, test.equals("closeError"));
    }

    // PRODUCTION

    public static void main(String[] args) throws Exception {
        var probe = new NativeDocumentReview();
        probe.root = Path.of(args[0]);
        var source = Files.writeString(probe.root.resolve("source.brd"), "new");
        probe.destination = probe.root.resolve("destination");
        for (String test : new String[]{"normal", "alreadyUsed", "nullDescriptor", "closeError", "lateWrite"}) {
            probe.test = test;
            probe.commits = 0;
            Files.writeString(probe.destination, test.equals("alreadyUsed") ? "old" : "");
            String result = probe.exportDocument("1", source.toString(), "application/gzip", "sample.brd", 1024);
            System.out.printf("%s result=%s commits=%d bytes=%s%n", test, result, probe.commits, Files.readString(probe.destination));
        }
        probe.test = "shortRead";
        Files.writeString(probe.destination, "abc");
        String result = probe.copyDocumentUriToPrivateTemp(new Uri(), 1024, new DocumentHandoffOperation());
        System.out.println("shortRead reported=100 staged=" + Files.size(Path.of(result)));
    }
}
'''
with TemporaryDirectory() as tmp:
    generated = Path(tmp) / "NativeDocumentReview.java"
    generated.write_text(fixture.replace("// PRODUCTION", methods))
    subprocess.run(["javac", "-d", tmp, generated, *(java / name for name in helpers)], check=True)
    subprocess.run(["java", "-cp", tmp, "com.snurhythm.asobmashow.NativeDocumentReview", tmp], check=True)
