package com.snurhythm.asobmashow;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.Map;
import java.util.TreeMap;
import java.util.TreeSet;

/** Coordinates open documents, imports, and native storage maintenance. */
final class DocumentsMutationGuard {
    // Callers hold this monitor across the guard check and actual filesystem
    // mutation. A reservation stays active while a long-running import releases
    // the monitor, allowing mutations in unrelated document subtrees.
    static final Object LOCK = new Object();
    // Each key ends at a component boundary. Reserved subtrees are disjoint,
    // so any covering ancestor is the floor key and the first child is the ceiling.
    private static final TreeMap<String, Reservation> reservations = new TreeMap<>(String.CASE_INSENSITIVE_ORDER);
    private static final HashSet<Reservation> openDocuments = new HashSet<>();

    private static String key(File file) {
        String path = file.getPath();
        return path.endsWith(File.separator) ? path : path + File.separator;
    }

    private static boolean contains(String ancestor, String candidate) {
        return candidate != null && candidate.regionMatches(true, 0, ancestor, 0, ancestor.length());
    }

    private static Reservation covering(String path) {
        Map.Entry<String, Reservation> floor = reservations.floorEntry(path);
        return floor != null && contains(floor.getKey(), path) ? floor.getValue() : null;
    }

    static final class Reservation implements AutoCloseable {
        File canonicalOutput;
        private final boolean blocksReaders;

        private Reservation(File output, boolean blocksReaders) {
            canonicalOutput = output;
            this.blocksReaders = blocksReaders;
        }

        @Override public void close() {
            synchronized (LOCK) {
                // Remove by lease identity: closing an old lease twice must not
                // release a later reservation for the same destination.
                if (!openDocuments.remove(this)) reservations.remove(key(canonicalOutput), this);
            }
        }
    }

    static Reservation reserveNewDestination(File output) throws IOException {
        synchronized (LOCK) {
            File canonicalOutput = output.getCanonicalFile();
            requireUnreservedLocked(key(canonicalOutput), true);
            // Check the original path as well: canonicalization can follow a
            // final symlink. NOFOLLOW also rejects dangling symlinks, and
            // notExists fails closed when absence cannot be established.
            if (!Files.notExists(output.toPath(), LinkOption.NOFOLLOW_LINKS)
                    || !Files.notExists(canonicalOutput.toPath(), LinkOption.NOFOLLOW_LINKS)) {
                throw new IOException("Import destination must be new and accessible: " + output);
            }
            Reservation reservation = new Reservation(canonicalOutput, false);
            reservations.put(key(canonicalOutput), reservation);
            return reservation;
        }
    }

    static Reservation reserveWriter(File file) throws IOException {
        synchronized (LOCK) {
            File canonical = file.getCanonicalFile();
            requireUnreservedLocked(key(canonical), false);
            Reservation lease = new Reservation(canonical, false);
            openDocuments.add(lease);
            return lease;
        }
    }

    static Reservation reserveReader(File file) throws IOException {
        synchronized (LOCK) {
            File canonical = file.getCanonicalFile();
            Reservation reservation = covering(key(canonical));
            if (reservation != null && reservation.blocksReaders) {
                throw new IOException("Cannot read documents: storage maintenance in progress");
            }
            Reservation lease = new Reservation(canonical, false);
            openDocuments.add(lease);
            return lease;
        }
    }

    // Ordinary provider renames remain supported while a document is open.
    // Move its lease with the subtree so maintenance cannot miss the open FD.
    static void rename(File source, File destination) throws IOException {
        synchronized (LOCK) {
            Path from = source.toPath();
            Path to = destination.toPath();
            ArrayList<Reservation> affected = new ArrayList<>();
            for (Reservation document : openDocuments) {
                Path path = document.canonicalOutput.toPath();
                if (isSameOrDescendant(path, from)) {
                    Path prefix = path;
                    while (prefix.getNameCount() > from.getNameCount()) prefix = prefix.getParent();
                    // Case aliases can also be distinct siblings. Identify the
                    // actual subtree while both paths still exist, before moving.
                    if (Files.isSameFile(prefix, from)) affected.add(document);
                }
            }
            Files.move(from, to);
            for (Reservation document : affected) {
                Path path = document.canonicalOutput.toPath();
                // Relativize compares case-sensitive components and can produce
                // ".." for an alias. Keep only the already identified suffix.
                int prefixLength = from.getNameCount();
                document.canonicalOutput = path.getNameCount() == prefixLength
                        ? to.toFile()
                        : to.resolve(path.subpath(prefixLength, path.getNameCount())).toFile();
            }
        }
    }

    static final class ReservationGroup implements AutoCloseable {
        private final ArrayList<Reservation> leases = new ArrayList<>();
        @Override public void close() {
            synchronized (LOCK) {
                for (Reservation lease : leases) lease.close();
                leases.clear();
            }
        }
    }

    static ReservationGroup reserveExistingSubtrees(String[] paths) throws IOException {
        synchronized (LOCK) {
            ReservationGroup group = new ReservationGroup();
            try {
                TreeSet<String> opened = new TreeSet<>(String.CASE_INSENSITIVE_ORDER);
                for (Reservation document : openDocuments) opened.add(key(document.canonicalOutput));
                for (String value : paths) {
                    Path path = new File(value).toPath().toAbsolutePath().normalize();
                    for (Path part = path; part != null; part = part.getParent()) {
                        if (Files.isSymbolicLink(part)) throw new IOException("Storage folder is a symbolic link");
                    }
                    if (!Files.isDirectory(path, LinkOption.NOFOLLOW_LINKS)
                            && !Files.isRegularFile(path, LinkOption.NOFOLLOW_LINKS))
                        throw new IOException("Storage folder or archive is unavailable");
                    File canonical = path.toFile().getCanonicalFile();
                    String subtree = key(canonical);
                    requireUnreservedLocked(subtree, true);
                    if (contains(subtree, opened.ceiling(subtree))) {
                        throw new IOException("Cannot modify documents: import in progress or document open");
                    }
                    Reservation lease = new Reservation(canonical, true);
                    reservations.put(subtree, lease);
                    group.leases.add(lease);
                }
                return group;
            } catch (IOException | RuntimeException error) {
                group.close();
                throw error;
            }
        }
    }

    static void requireUnreserved(File path, boolean recursive) throws IOException {
        synchronized (LOCK) {
            requireUnreservedLocked(key(path.getCanonicalFile()), recursive);
        }
    }

    private static void requireUnreservedLocked(String path, boolean recursive) throws IOException {
        Reservation conflict = covering(path);
        if (conflict == null && recursive) {
            Map.Entry<String, Reservation> next = reservations.ceilingEntry(path);
            if (next != null && contains(path, next.getKey())) conflict = next.getValue();
        }
        if (conflict != null) {
            throw new IOException("Cannot modify documents: import in progress at " + conflict.canonicalOutput);
        }
    }

    private static boolean isSameOrDescendant(Path path, Path ancestor) {
        // External storage may fold case even when Java's Path comparison does
        // not. Conservatively reserve case aliases on every filesystem, while
        // retaining component boundaries so "chart-extra" remains a sibling.
        if (path.getNameCount() < ancestor.getNameCount()
                || !path.getRoot().toString().equalsIgnoreCase(ancestor.getRoot().toString())) {
            return false;
        }
        for (int index = 0; index < ancestor.getNameCount(); ++index) {
            if (!path.getName(index).toString().equalsIgnoreCase(
                    ancestor.getName(index).toString())) return false;
        }
        return true;
    }

    private DocumentsMutationGuard() {}
}
