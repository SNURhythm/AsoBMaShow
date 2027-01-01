package com.snurhythm.asobmashow;

import java.io.*;
import java.nio.file.*;
import java.util.UUID;

class AndroidDocumentHandoffFixture {
    static final String ERROR_PREFIX="__ERROR__:", CANCELLED_RESULT="__CANCELLED__", SUCCESS_RESULT="__OK__";
    static final DocumentHandoffRollbackCoordinator DOCUMENT_HANDOFF_ROLLBACKS =
        DocumentHandoffRollbackCoordinator.createDefault(Throwable::printStackTrace);
    enum DocumentHandoffKind { IMPORT, EXPORT }
    static class Looper { static int myLooper(){return 0;} static int getMainLooper(){return 1;} }
    static class Intent {
        static final int ACTION_OPEN_DOCUMENT=1, EXTRA_MIME_TYPES=2, ACTION_CREATE_DOCUMENT=0, CATEGORY_OPENABLE=1, EXTRA_TITLE=2,
                FLAG_GRANT_WRITE_URI_PERMISSION=4, FLAG_GRANT_READ_URI_PERMISSION=8;
        Intent(int i){} void addCategory(int i){} void setType(String s){}
        void putExtra(int i,Object s){} void addFlags(int flags){}
    }
    static class DocumentHandoffOperation { boolean cancelled = false; String originalSourceName = ""; }
    static class CancellationSignal { boolean isCanceled() { return false; } }
    static class OpenableColumns { static final String SIZE = "size", DISPLAY_NAME = "name"; }
    String displayName;
    class Cursor implements AutoCloseable {
        public boolean moveToFirst() { return true; }
        public int getColumnIndex(String column) { return column.equals(OpenableColumns.SIZE) ? 0 : 1; }
        public boolean isNull(int column) { return scenario.equals("unknown"); }
        public long getLong(int column) throws IOException {
            if (scenario.equals("short")) return 100;
            if (scenario.equals("long")) return 1;
            return Files.size(destination);
        }
        public String getString(int column) { return displayName; }
        public void close() {}
    }
    Cursor query(Uri uri, String[] columns, Object a, Object b, Object c, CancellationSignal signal) {
        return new Cursor();
    }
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
    static class ParcelFileDescriptor implements AutoCloseable {
        final RandomAccessFile file;
        final boolean failClose;
        ParcelFileDescriptor(Path path, String mode, boolean failClose) throws IOException {
            file = new RandomAccessFile(path.toFile(), mode.equals("r") ? "r" : "rw");
            if (mode.equals("rwt")) file.setLength(0);
            this.failClose = failClose;
        }
        FileDescriptor getFileDescriptor() throws IOException { return file.getFD(); }
        int getFd() { return 1; }
        boolean canDetectErrors() { return true; }
        void checkError() throws IOException { if (providerError) throw new IOException("provider error"); }
        public void close() throws IOException {
            file.close();
            if (failClose) throw new IOException("provider close error");
        }
    }
    private static boolean providerError;
    private String scenario;
    private Path root, destination;
    private int commits;
    private DocumentSelection selection;
    DocumentSelection awaitDocumentSelection(Object kind, String token, Intent intent) {
        selection = new DocumentSelection();
        return selection;
    }
    boolean finishDocumentHandoffOperation(DocumentHandoffOperation op) { return !op.cancelled; }
    boolean commitDocumentHandoffOperation(DocumentHandoffOperation op) { return !op.cancelled; }
    boolean nativeCommitDocumentHandoff(String token) { ++commits; return true; }
    boolean nativePrepareDocumentExport(int fd) throws IOException {
        return !scenario.equals("unsupported") && Files.size(destination) == 0;
    }
    boolean registerDocumentHandoffIo(DocumentHandoffOperation op, Object signal, Object io) {
        if (io != null && scenario.equals("cancel-open")) op.cancelled = true;
        return !op.cancelled;
    }
    void clearDocumentHandoffIo(DocumentHandoffOperation op, Object signal, Object io) {
        if (scenario.equals("cancel-written")) {
            try { Files.writeString(destination, "another writer"); }
            catch (IOException error) { throw new AssertionError(error); }
            op.cancelled = true;
        }
    }
    String messageForException(Exception e, String fallback) { return e.toString(); }
    void deleteRecursively(File directory) {
        for (File file : directory.listFiles()) require(file.delete());
        require(directory.delete());
    }
    File createPrivateDocumentHandoffBase() { return root.toFile(); }
    AndroidDocumentHandoffFixture getContentResolver() { return this; }
    ParcelFileDescriptor openFileDescriptor(Uri u, String mode, CancellationSignal signal) throws IOException {
        if (scenario.equals("cancel-null")) selection.operation.cancelled = true;
        if (scenario.endsWith("null")) return null;
        if (scenario.equals("late")) Files.writeString(destination, "another writer");
        require(mode.equals("rw") || mode.equals("r"));
        return new ParcelFileDescriptor(destination, mode, scenario.equals("close"));
    }

    // PRODUCTION

    static void require(boolean value) {
        if (!value) throw new AssertionError("Unexpected document handoff result");
    }
    void run() throws Exception {
        Path source = Files.writeString(root.resolve("source.brd"), "new");
        destination = root.resolve("destination");
        for (String test : new String[]{"used", "null", "cancel-null", "cancel-open", "late", "unsupported",
                "cancel-written", "unknown", "close", "normal"}) {
            scenario = test;
            commits = 0;
            Files.writeString(destination, test.equals("used") ? "old" : "");
            String result = exportDocument("1", source.toString(), "application/gzip", "sample.brd", 1024);
            String expected = test.startsWith("cancel") ? CANCELLED_RESULT :
                    test.equals("normal") ? SUCCESS_RESULT : ERROR_PREFIX;
            if (!result.startsWith(expected) || commits != (test.equals("normal") ? 1 : 0)) {
                throw new AssertionError(test + " " + result + " commits=" + commits);
            }
            String data = Files.readString(destination);
            require(data.equals(switch(test) {
                case "used" -> "old";
                case "cancel-written", "late" -> "another writer";
                case "close", "normal" -> "new";
                default -> "";
            }));
            require(Files.readString(source).equals("new"));
        }
        for (String test : new String[]{"short", "long", "provider-error", "close", "unknown", "empty", "normal"}) {
            scenario = test;
            providerError = test.equals("provider-error");
            Files.writeString(destination, test.equals("empty") ? "" : "abc");
            boolean valid = test.equals("unknown") || test.equals("normal") || test.equals("empty");
            try {
                String path = copyDocumentUriToPrivateTemp(new Uri(), 1024, new DocumentHandoffOperation());
                require(valid && Files.readString(Path.of(path)).equals(Files.readString(destination)));
                deleteRecursively(new File(path).getParentFile());
            } catch (IOException failure) {
                if (valid) throw failure;
            }
            require(root.toFile().listFiles().length == 2);
        }
        for (String name : new String[]{"Alpha.zip", "Beta.zip", "Alpha.zip", "bad/name", "bad\nname", null}) {
            displayName = name;
            String staged = importDocument("1", "*/*", 1024);
            String[] parts = staged.split("\n", -1);
            require(parts.length == 2 && Path.of(parts[0]).getFileName().toString().equals("imported-document.zip"));
            require(parts[1].equals(name != null && name.endsWith(".zip") ? name : ""));
            deleteRecursively(new File(parts[0]).getParentFile());
        }
    }
    public static void main(String[] args) throws Exception {
        var fixture = new AndroidDocumentHandoffFixture();
        fixture.root = Files.createTempDirectory(Path.of(args[0]), "handoff-");
        fixture.run();
    }
}
