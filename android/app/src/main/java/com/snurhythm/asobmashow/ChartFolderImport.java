package com.snurhythm.asobmashow;

import java.io.File;
import java.io.FileOutputStream;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.nio.file.LinkOption;
import java.security.DigestInputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.atomic.AtomicBoolean;

final class ChartFolderImport {
    static final class Entry {
        final String id;
        final String name;
        final boolean directory;
        final long size;
        final long lastModified;

        Entry(String id, String name, boolean directory, long size, long lastModified) {
            this.id = id;
            this.name = name;
            this.directory = directory;
            this.size = size;
            this.lastModified = lastModified;
        }
    }

    interface Source {
        Entry root() throws IOException;
        List<Entry> children(Entry directory) throws IOException;
        // Called concurrently for independent files; callbacks must be thread-safe.
        InputStream open(Entry file) throws IOException;
        default void cancel() { }
        // Must not pause between the engine's final validation and the provider call.
        void delete(Entry file) throws IOException;
    }

    interface DirectorySync { void sync(File directory) throws IOException; }

    static void syncDirectory(File directory) throws IOException {
        try (FileChannel channel = FileChannel.open(directory.toPath(), StandardOpenOption.READ)) {
            channel.force(true);
        }
    }

    enum Phase { COUNTING, COPYING, REMOVING_SOURCE }

    interface Progress {
        void update(int copiedFiles, int totalFiles, long copiedBytes, long totalBytes,
                    String currentName, Phase phase);
    }

    static final class Result {
        final boolean complete;
        final boolean retainedOutput;
        final String error;

        Result(boolean complete, boolean retainedOutput, String error) {
            this.complete = complete;
            this.retainedOutput = retainedOutput;
            this.error = error;
        }
    }

    private static final class PlannedEntry {
        final Entry entry;
        final String destinationName;
        final List<PlannedEntry> children;
        byte[] copiedDigest;
        long copiedLength;
        boolean removed;

        PlannedEntry(Entry entry, String destinationName, List<PlannedEntry> children) {
            this.entry = entry;
            this.destinationName = destinationName;
            this.children = Collections.unmodifiableList(new ArrayList<>(children));
        }
    }

    static Result run(Source source, File output, boolean move, ChartImportCopyControl control,
                      Progress progress, Runnable beforeSourceDeletion) {
        return run(source, output, move, control, progress, beforeSourceDeletion, new Object());
    }

    static Result run(Source source, File output, boolean move, ChartImportCopyControl control,
                      Progress progress, Runnable beforeSourceDeletion, Object destinationMutationLock) {
        return run(source, output, move, control, progress, beforeSourceDeletion,
                destinationMutationLock, ChartFolderImport::syncDirectory);
    }

    static Result run(Source source, File output, boolean move, ChartImportCopyControl control,
                      Progress progress, Runnable beforeSourceDeletion, Object destinationMutationLock,
                      DirectorySync directorySync) {
        return new Transfer(source, output, move, control, progress, beforeSourceDeletion,
                destinationMutationLock, directorySync).run();
    }

    private static final class Transfer {
        private final Source source;
        private final File requestedOutput;
        private final boolean move;
        private final ChartImportCopyControl control;
        private final Progress progress;
        private final Runnable beforeSourceDeletion;
        private final Object destinationMutationLock;
        private final DirectorySync directorySync;
        private final Set<String> discoveredIds = new HashSet<>();
        private File output;
        private boolean ownsOutput;
        private boolean deletionAttempted;
        private int totalFiles;
        private int copiedFiles;
        private long totalBytes;
        private long copiedBytes;

        Transfer(Source source, File output, boolean move, ChartImportCopyControl control,
                 Progress progress, Runnable beforeSourceDeletion, Object destinationMutationLock,
                 DirectorySync directorySync) {
            this.source = source;
            this.requestedOutput = output;
            this.move = move;
            this.control = control;
            this.progress = progress;
            this.beforeSourceDeletion = beforeSourceDeletion;
            this.destinationMutationLock = destinationMutationLock;
            this.directorySync = directorySync;
        }

        Result run() {
            try (ImportCopyWorkers workers = new ImportCopyWorkers(control::checkpoint, control::checkCancellation, source::cancel)) {
                report("", Phase.COUNTING);
                control.checkpoint();
                Entry root = source.root();
                if (root == null || !root.directory) {
                    throw new IOException("The selected source is not a folder.");
                }
                PlannedEntry plan = discover(root, root.name, 0);
                control.checkpoint();
                output = requestedOutput.getCanonicalFile();
                if (!output.mkdir()) {
                    throw new IOException("Cannot create a new destination folder: " + output.getName());
                }
                ownsOutput = true;
                copyDirectory(plan, output, workers);
                workers.awaitAll();
                control.checkpoint();
                report(root.name, Phase.COPYING);
                return new Result(true, true, "");
            } catch (IOException | RuntimeException error) {
                // A provider can remove part of a directory and then throw. From the first
                // attempted deletion onward, destination files may be the only copies left.
                if (ownsOutput && !deletionAttempted) {
                    removeOwnedOutput(output);
                }
                boolean retained = ownsOutput && output.exists();
                String message = error.getMessage();
                if (message == null || message.isEmpty()) message = error.getClass().getSimpleName();
                return new Result(false, retained, message);
            }
        }

        private PlannedEntry discover(Entry entry, String destinationName, int depth) throws IOException {
            control.checkpoint();
            validate(entry);
            if (depth > 256 || !discoveredIds.add(entry.id)) {
                throw new IOException("Source contains a repeated entry or excessively deep folders.");
            }
            List<PlannedEntry> children = new ArrayList<>();
            if (entry.directory) {
                Set<String> names = new HashSet<>();
                for (Entry child : list(entry)) {
                    validate(child);
                    children.add(discover(child, uniqueName(child.name, names), depth + 1));
                }
            } else {
                // Admit the entire move before deleting any completed subtree. Without
                // both fields, the final source snapshot cannot be validated reliably.
                if (move && (entry.size < 0 || entry.lastModified <= 0)) {
                    throw new IOException("Cannot safely move a file without its size and modification time: "
                            + entry.name + ". Use Copy instead.");
                }
                if (totalFiles == Integer.MAX_VALUE) throw new IOException("Too many source files.");
                totalFiles++;
                if (entry.size < 0) totalBytes = -1;
                else if (totalBytes >= 0) {
                    if (entry.size > Long.MAX_VALUE - totalBytes) throw new IOException("Source is too large.");
                    totalBytes += entry.size;
                }
            }
            report(entry.name, Phase.COUNTING);
            return new PlannedEntry(entry, destinationName, children);
        }

        private List<Entry> list(Entry directory) throws IOException {
            control.checkpoint();
            List<Entry> children = source.children(directory);
            if (children == null) throw new IOException("Cannot list source folder: " + directory.name);
            return new ArrayList<>(children);
        }

        private void copyDirectory(PlannedEntry directory, File destination, ImportCopyWorkers workers) throws IOException {
            control.checkpoint();
            // Move releases each complete subtree before opening the next one. Copy
            // keeps workers busy across subfolders without waiting at each boundary.
            for (PlannedEntry child : directory.children) {
                if (!child.entry.directory) continue;
                control.checkpoint();
                File childOutput = childPath(destination, child.destinationName);
                if (!childOutput.mkdir()) throw new IOException("Cannot create folder: " + child.destinationName);
                copyDirectory(child, childOutput, workers);
            }
            for (PlannedEntry child : directory.children) {
                if (!child.entry.directory) {
                    File childOutput = childPath(destination, child.destinationName);
                    workers.submit(() -> copyFile(child, childOutput, workers));
                }
            }
            if (move) {
                // Every writer (including its fsync) must finish before source deletion.
                workers.awaitAll();
                // File fsync does not persist its name, or any newly created ancestor.
                // Include empty directories and commit the full new path before removing
                // this source subtree. The caller makes output's existing parent durable.
                for (File current = destination; ; current = current.getParentFile()) {
                    control.checkpoint();
                    directorySync.sync(current);
                    if (current.equals(output.getParentFile())) break;
                }
                report(directory.entry.name, Phase.REMOVING_SOURCE);
                control.checkpoint();
                beforeSourceDeletion.run();
                validate:
                while (true) {
                    control.checkpoint();
                    long generation = control.pauseGeneration();
                    // Hash outside the shared monitor: the reservation prevents Files
                    // writes, while unrelated folders remain usable during large moves.
                    if (!verifyCopiedDestination(directory, destination, generation)) continue;
                    if (!verifySourceContents(directory, generation, workers)) continue;
                    verifyRemainingSource(directory);
                    if (!control.continueWithoutWaiting(generation)) continue;
                    // SAF has no atomic remove-if-empty. A recursive folder deletion
                    // could also discard an entry added after the final listing.
                    for (PlannedEntry child : directory.children) {
                        if (child.entry.directory || child.removed) continue;
                        synchronized (destinationMutationLock) {
                            if (!control.continueWithoutWaiting(generation)) continue validate;
                            verifyCopiedPath(child, destination);
                            if (!control.continueWithoutWaiting(generation)) continue validate;
                            deletionAttempted = true;
                            source.delete(child.entry);
                            child.removed = true;
                        }
                    }
                    break;
                }
            }
        }

        private void copyFile(PlannedEntry file, File destination, ImportCopyWorkers workers) throws IOException {
            control.checkpoint();
            report(file.entry.name, Phase.COPYING);
            if (!destination.createNewFile()) throw new IOException("Destination already exists: " + destination.getName());
            boolean complete = false;
            long[] fileBytes = {0};
            MessageDigest digest = move ? newDigest() : null;
            try {
                try (InputStream input = workers.track(source.open(file.entry));
                     FileOutputStream stream = new FileOutputStream(destination)) {
                    if (input == null) throw new IOException("Cannot read source file: " + file.entry.name);
                    InputStream copiedInput = move ? new DigestInputStream(input, digest) : input;
                    control.copy(copiedInput, stream, workers.buffer(), count -> {
                        fileBytes[0] = Math.addExact(fileBytes[0], count);
                        synchronized (this) {
                            copiedBytes = Math.addExact(copiedBytes, count);
                            report(file.entry.name, Phase.COPYING);
                        }
                    });
                    control.checkpoint();
                    if (file.entry.size >= 0 && fileBytes[0] != file.entry.size) {
                        throw new IOException("Source file size changed: " + file.entry.name);
                    }
                    if (move) stream.getFD().sync();
                }
                if (move) {
                    file.copiedDigest = digest.digest();
                    file.copiedLength = fileBytes[0];
                }
                complete = true;
                synchronized (this) {
                    copiedFiles++;
                    report(file.entry.name, Phase.COPYING);
                }
            } finally {
                if (!complete && !destination.delete() && destination.exists()) {
                    throw new IOException("Cannot remove incomplete destination file: " + destination.getName());
                }
            }
        }

        private static MessageDigest newDigest() throws IOException {
            try { return MessageDigest.getInstance("SHA-256"); }
            catch (NoSuchAlgorithmException error) { throw new IOException("Cannot verify copied data", error); }
        }

        private boolean verifyCopiedDestination(PlannedEntry directory, File destination, long generation)
                throws IOException {
            verifyCopiedPaths(directory, destination);
            byte[] buffer = new byte[64 * 1024];
            for (PlannedEntry child : directory.children) {
                if (!control.continueWithoutWaiting(generation)) return false;
                File copied = childPath(destination, child.destinationName);
                if (child.entry.directory) continue;
                MessageDigest digest = newDigest();
                try (InputStream input = new FileInputStream(copied)) {
                    while (true) {
                        if (!control.continueWithoutWaiting(generation)) return false;
                        int count = input.read(buffer);
                        if (count < 0) break;
                        digest.update(buffer, 0, count);
                    }
                }
                if (!Arrays.equals(child.copiedDigest, digest.digest())) {
                    throw new IOException("Copied file contents changed before source removal: " + child.entry.name);
                }
            }
            return true;
        }

        private void verifyCopiedPaths(PlannedEntry directory, File destination) throws IOException {
            if (!destination.equals(destination.getCanonicalFile())
                    || !Files.isDirectory(destination.toPath(), LinkOption.NOFOLLOW_LINKS)) {
                throw new IOException("Copied folder changed before source removal: " + directory.entry.name);
            }
            for (PlannedEntry child : directory.children) verifyCopiedPath(child, destination);
        }

        private void verifyCopiedPath(PlannedEntry child, File destination) throws IOException {
            File copied = childPath(destination, child.destinationName);
            boolean valid = child.entry.directory
                    ? Files.isDirectory(copied.toPath(), LinkOption.NOFOLLOW_LINKS)
                    : Files.isRegularFile(copied.toPath(), LinkOption.NOFOLLOW_LINKS)
                            && copied.length() == child.copiedLength;
            if (!valid) throw new IOException("Copied entry changed before source removal: " + child.entry.name);
        }

        private boolean verifySourceContents(PlannedEntry directory, long generation,
                                             ImportCopyWorkers workers) throws IOException {
            AtomicBoolean uninterrupted = new AtomicBoolean(true);
            for (PlannedEntry child : directory.children) {
                if (child.entry.directory || child.removed) continue;
                // Keep provider reads on tracked workers so cancellation can close blocked
                // streams and drain them before destination cleanup, just as during copying.
                workers.submit(() -> {
                    MessageDigest digest = newDigest();
                    long length = 0;
                    if (!control.continueWithoutWaiting(generation)) {
                        uninterrupted.set(false);
                        return;
                    }
                    try (InputStream input = workers.track(source.open(child.entry))) {
                        byte[] buffer = workers.buffer();
                        while (true) {
                            if (!control.continueWithoutWaiting(generation)) {
                                uninterrupted.set(false);
                                return;
                            }
                            int count = input.read(buffer);
                            if (count < 0) break;
                            length = Math.addExact(length, count);
                            if (length > child.copiedLength) {
                                throw new IOException("Source file size changed: " + child.entry.name);
                            }
                            digest.update(buffer, 0, count);
                        }
                    }
                    if (length != child.copiedLength || !Arrays.equals(child.copiedDigest, digest.digest())) {
                        throw new IOException("Source file contents changed before source removal: " + child.entry.name);
                    }
                });
            }
            workers.awaitAll();
            return uninterrupted.get() && control.continueWithoutWaiting(generation);
        }

        private void verifyRemainingSource(PlannedEntry directory) throws IOException {
            Map<String, Entry> remainingFiles = new HashMap<>();
            for (PlannedEntry child : directory.children) {
                if (!child.removed) remainingFiles.put(child.entry.id, child.entry);
            }
            for (Entry current : list(directory.entry)) {
                control.checkpoint();
                validate(current);
                Entry original = remainingFiles.remove(current.id);
                // Retained directories may have a new modification time after their files moved.
                if (original == null || original.directory != current.directory || !original.name.equals(current.name)
                        || (!current.directory && (original.size != current.size
                        || original.lastModified != current.lastModified))) {
                    throw new IOException("Source folder changed while copying: " + directory.entry.name);
                }
            }
            if (!remainingFiles.isEmpty()) {
                throw new IOException("Source folder changed while copying: " + directory.entry.name);
            }
        }

        private File childPath(File parent, String name) throws IOException {
            File child = new File(parent, name);
            if (!child.getCanonicalFile().getParentFile().equals(parent)) {
                throw new IOException("Unsafe destination path: " + name);
            }
            return child;
        }

        private synchronized void report(String name, Phase phase) {
            progress.update(copiedFiles, totalFiles, copiedBytes, totalBytes, name, phase);
        }
    }

    private static void validate(Entry entry) throws IOException {
        if (entry == null || entry.id == null || entry.id.isEmpty() || entry.name == null
                || entry.name.isEmpty() || entry.name.equals(".") || entry.name.equals("..")
                || entry.name.indexOf('/') >= 0 || entry.name.indexOf('\\') >= 0
                || entry.size < -1 || entry.lastModified < -1) {
            throw new IOException("Source contains an invalid file or folder name.");
        }
        for (int index = 0; index < entry.name.length(); index++) {
            if (Character.isISOControl(entry.name.charAt(index))) {
                throw new IOException("Source contains an invalid file or folder name.");
            }
        }
    }

    private static String uniqueName(String name, Set<String> names) {
        String candidate = name;
        int suffix = 2;
        int dot = name.lastIndexOf('.');
        if (dot <= 0) dot = name.length();
        while (!names.add(candidate.toLowerCase(Locale.ROOT))) {
            candidate = name.substring(0, dot) + " (" + suffix++ + ")" + name.substring(dot);
        }
        return candidate;
    }

    private static void removeOwnedOutput(File file) {
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                try {
                    // Do not traverse a symlink installed by another process during cleanup.
                    if (child.getCanonicalFile().equals(child.getAbsoluteFile())) removeOwnedOutput(child);
                    else child.delete();
                } catch (IOException ignored) {
                    child.delete();
                }
            }
        }
        file.delete();
    }
}
