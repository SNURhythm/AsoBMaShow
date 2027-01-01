package com.snurhythm.asobmashow;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.nio.file.DirectoryIteratorException;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.SecureDirectoryStream;
import java.nio.file.attribute.BasicFileAttributeView;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.function.Consumer;
import java.nio.file.Path;

/** Stable, root-relative IDs; neither IDs nor display names may escape Documents. */
final class DocumentsPathPolicy {
    static final String ROOT_ID = "documents";
    static final String ROOT_DOCUMENT_ID = "documents:";
    private final File root;

    DocumentsPathPolicy(File root) throws IOException {
        if (Files.isSymbolicLink(root.toPath())) {
            throw new FileNotFoundException("Documents root cannot be a symbolic link");
        }
        this.root = root.getCanonicalFile();
    }

    File resolve(String documentId) throws IOException {
        if (documentId == null || !documentId.startsWith(ROOT_DOCUMENT_ID)) {
            throw new FileNotFoundException("Unknown document");
        }
        String relative = documentId.substring(ROOT_DOCUMENT_ID.length());
        File file = root;
        if (!relative.isEmpty()) {
            for (String part : relative.split("/", -1)) {
                validateName(part);
                file = new File(file, part);
            }
        }
        file = checked(file);
        if (!file.exists()) throw new FileNotFoundException("Document no longer exists");
        return file;
    }

    String documentId(File file) throws IOException {
        File checked = checked(file);
        return ROOT_DOCUMENT_ID + root.toPath().relativize(checked.toPath()).toString()
                .replace(File.separatorChar, '/');
    }

    private static void validateName(String name) throws FileNotFoundException {
        if (name == null || name.isEmpty() || name.equals(".") || name.equals("..") ||
                name.indexOf('/') >= 0 || name.indexOf('\\') >= 0 || name.indexOf('\0') >= 0) {
            throw new FileNotFoundException("Invalid document name");
        }
    }

    File child(File parent, String name) throws IOException {
        validateName(name);
        return checked(new File(checked(parent), name));
    }

    boolean isReadOnly(File file) throws IOException {
        return readOnlyChecked(checked(file));
    }

    private boolean readOnlyChecked(File canonical) {
        if (canonical.equals(root)) return false;
        String topLevel = root.toPath().relativize(canonical.toPath()).getName(0).toString();
        // These trees contain live SQLite databases and their WAL/SHM files.
        // Reserve the names even before initialization, including case aliases
        // on external storage. Reading and listing remain available for export.
        return topLevel.equalsIgnoreCase("db") || topLevel.equalsIgnoreCase("profiles");
    }

    void requireWritable(File file) throws IOException {
        if (isReadOnly(file)) {
            throw new FileNotFoundException("Application database and profile storage is read-only");
        }
    }

    private File checked(File file) throws IOException {
        Path path = file.getAbsoluteFile().toPath();
        Path rootPath = root.toPath();
        if (Files.isSymbolicLink(rootPath) || !path.startsWith(rootPath)) throw new FileNotFoundException("Outside Documents");
        Path current = rootPath;
        for (Path part : rootPath.relativize(path)) {
            current = current.resolve(part);
            if (Files.isSymbolicLink(current)) throw new FileNotFoundException("Symbolic links are not shared");
        }
        File canonical = file.getCanonicalFile();
        if (!canonical.toPath().startsWith(rootPath)) throw new FileNotFoundException("Outside Documents");
        return canonical;
    }

    static final class Row {
        final String id;
        final File file;
        final BasicFileAttributes attributes;
        final boolean readOnly;

        Row(String id, File file, BasicFileAttributes attributes, boolean readOnly) {
            this.id = id;
            this.file = file;
            this.attributes = attributes;
            this.readOnly = readOnly;
        }
    }

    private static BasicFileAttributes attributes(Path path) throws IOException {
        return Files.readAttributes(path, BasicFileAttributes.class, LinkOption.NOFOLLOW_LINKS);
    }

    Row document(String id) throws IOException {
        File file = resolve(id);
        BasicFileAttributes stat = attributes(file.toPath());
        if (stat.isSymbolicLink()) throw new FileNotFoundException("Symbolic links are not shared");
        return new Row(id, file, stat, readOnlyChecked(file));
    }

    // Rows go to a private cursor. A changed parent invalidates the entire
    // listing before that cursor can be published to Files.
    void listChildren(String parentId, Consumer<Row> add) throws IOException {
        File parent = resolve(parentId);
        Path path = parent.toPath();
        BasicFileAttributes before = attributes(path);
        if (!before.isDirectory()) throw new FileNotFoundException("Not a folder");
        String prefix = documentId(parent) + (parent.equals(root) ? "" : "/");
        boolean parentReadOnly = readOnlyChecked(parent);
        try (DirectoryStream<Path> stream = Files.newDirectoryStream(path)) {
            SecureDirectoryStream<Path> secure = stream instanceof SecureDirectoryStream
                    ? (SecureDirectoryStream<Path>) stream : null;
            if (secure != null && before.fileKey() != null) {
                BasicFileAttributes opened = secure.getFileAttributeView(BasicFileAttributeView.class).readAttributes();
                if (!before.fileKey().equals(opened.fileKey())) throw new FileNotFoundException("Folder changed");
            }
            for (Path child : stream) {
                Path name = child.getFileName();
                String component = name.toString();
                BasicFileAttributes stat;
                try {
                    validateName(component);
                    if (secure != null && before.fileKey() != null) {
                        stat = secure.getFileAttributeView(name, BasicFileAttributeView.class,
                                LinkOption.NOFOLLOW_LINKS).readAttributes();
                    } else {
                        // Providers without directory-relative operations still check
                        // every ancestor once per entry, never once per path component.
                        stat = attributes(checked(child.toFile()).toPath());
                    }
                } catch (NoSuchFileException | FileNotFoundException ignored) {
                    continue;
                }
                if (stat.isSymbolicLink()) continue;
                File file = child.toFile();
                add.accept(new Row(prefix + component, file, stat,
                        parent.equals(root) ? readOnlyChecked(file) : parentReadOnly));
            }
        } catch (DirectoryIteratorException error) {
            throw error.getCause();
        }
        BasicFileAttributes after = attributes(checked(parent).toPath());
        if (!after.isDirectory() || (before.fileKey() != null && !before.fileKey().equals(after.fileKey()))) {
            throw new FileNotFoundException("Folder changed");
        }
    }

    boolean isChild(String parentId, String childId) throws IOException {
        File parent = resolve(parentId);
        File child = resolve(childId);
        return !parent.equals(child) && child.toPath().startsWith(parent.toPath());
    }

    static boolean affectsBms(String documentId) {
        if (!documentId.startsWith(ROOT_DOCUMENT_ID)) return false;
        String relative = documentId.substring(ROOT_DOCUMENT_ID.length());
        int separator = relative.indexOf('/');
        String topLevel = separator < 0 ? relative : relative.substring(0, separator);
        // External storage may resolve case aliases to the same library tree.
        return topLevel.equalsIgnoreCase("BMS");
    }
}
