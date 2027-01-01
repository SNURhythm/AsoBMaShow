package com.snurhythm.asobmashow;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Comparator;
import java.util.concurrent.atomic.AtomicBoolean;

public final class DocumentsProviderTests {
    interface Checked { void run() throws Exception; }
    static void require(boolean value) { if (!value) throw new AssertionError(); }
    static void denied(Checked action) throws Exception {
        try { action.run(); } catch (IOException expected) { return; }
        throw new AssertionError("Unsafe document accepted");
    }
    public static void main(String[] args) throws Exception {
        Path temporary = Files.createTempDirectory("documents-policy-").toRealPath();
        try {
            File root = Files.createDirectory(temporary.resolve("root")).toFile();
            DocumentsPathPolicy policy = new DocumentsPathPolicy(root);
            File skins = Files.createDirectory(root.toPath().resolve("Skins")).toFile();
            File database = Files.createFile(root.toPath().resolve("scores.db")).toFile();
            require(policy.resolve("documents:").equals(root));
            require(policy.resolve(policy.documentId(database)).equals(database));
            require(policy.resolve("documents:Skins").equals(skins));
            require(policy.isChild("documents:", "documents:Skins"));
            require(!policy.isChild("documents:Skins", "documents:Skins"));
            denied(() -> policy.resolve("documents:../outside"));
            denied(() -> policy.resolve("documents:/etc/passwd"));
            denied(() -> policy.resolve("documents:Skins/../scores.db"));
            denied(() -> policy.resolve("other:Skins"));
            denied(() -> policy.resolve("documents:missing"));
            for (String name : new String[]{"", ".", "..", "../escape", "a/b", "a\\b", "a\u0000b"}) {
                denied(() -> policy.child(root, name));
            }
            File sibling = Files.createDirectory(temporary.resolve("root-other")).toFile();
            Files.createFile(sibling.toPath().resolve("secret"));
            denied(() -> policy.documentId(sibling));
            // Download publication scratch and rollback data are siblings of
            // Documents and cannot be addressed, even with a forged ID/link.
            File transactions = Files.createDirectories(temporary.resolve(
                    ".asobmashow-download-transactions/job/commit")).toFile();
            File payload = Files.createFile(transactions.toPath().resolve("payload")).toFile();
            denied(() -> policy.documentId(payload));
            denied(() -> policy.resolve("documents:../.asobmashow-download-transactions/job/commit/payload"));
            Files.createSymbolicLink(root.toPath().resolve("transaction-link"), transactions.toPath());
            denied(() -> policy.resolve("documents:transaction-link/payload"));
            Files.createSymbolicLink(root.toPath().resolve("link"), sibling.toPath());
            denied(() -> new DocumentsPathPolicy(new File(root, "link")));
            denied(() -> policy.resolve("documents:link/secret"));
            denied(() -> policy.child(new File(root, "link"), "created"));
            require(policy.child(skins, "한글.lr2skin").getParentFile().equals(skins));
            for (String alias : new String[]{"BMS", "bms", "BmS", "bMs"}) {
                require(DocumentsPathPolicy.affectsBms("documents:" + alias));
                require(DocumentsPathPolicy.affectsBms("documents:" + alias + "/song/a.wav"));
            }
            for (String unrelated : new String[]{"documents:", "documents:Skins/a",
                    "documents:BMS-other", "documents:bms-other/song", "documents:bms2",
                    "documents:other/bms/song", "other:bms/song", "DOCUMENTS:bms/song"}) {
                require(!DocumentsPathPolicy.affectsBms(unrelated));
            }

            Path deep = Files.createDirectories(root.toPath().resolve("Profiles/" + "a/".repeat(24)));
            for (int i = 0; i < 100; i++) Files.createFile(deep.resolve(i + ".brd"));
            Files.createSymbolicLink(deep.resolve("linked.brd"), payload.toPath());
            String deepId = policy.documentId(deep.toFile());
            java.util.List<DocumentsPathPolicy.Row> rows = new java.util.ArrayList<>();
            policy.listChildren(deepId, rows::add);
            require(rows.size() == 100);
            for (DocumentsPathPolicy.Row row : rows) {
                require(row.readOnly && row.id.equals(deepId + "/" + row.file.getName()));
                require(policy.resolve(row.id).equals(row.file));
            }
            AtomicBoolean changed = new AtomicBoolean();
            denied(() -> policy.listChildren(deepId, row -> {
                if (!changed.compareAndSet(false, true)) return;
                try {
                    Files.move(deep, deep.resolveSibling("old"));
                    Files.createDirectory(deep);
                } catch (IOException error) { throw new AssertionError(error); }
            }));
            require(changed.get());

            AtomicBoolean persisted = new AtomicBoolean();
            DocumentsLibraryChanges changes = new DocumentsLibraryChanges(false, persisted::set);
            require(changes.readyRevision(5000) == 0);
            for (int i = 0; i < 1000; ++i) changes.writerOpened(i, true);
            require(persisted.get());
            require(changes.readyRevision(10000) == 0);
            for (int i = 0; i < 999; ++i) changes.writerClosed(1000 + i);
            require(changes.readyRevision(10000) == 0);
            changes.writerClosed(2000);
            require(changes.readyRevision(3999) == 0);
            long revision = changes.readyRevision(4000);
            require(revision != 0);
            changes.changed(4001);
            changes.acknowledge(revision);
            require(persisted.get());
            changes.acknowledge(changes.readyRevision(6001));
            require(!persisted.get());
            require(changes.readyRevision(9000) == 0);
            changes.changed(9001);
            DocumentsLibraryChanges restarted = new DocumentsLibraryChanges(persisted.get(), persisted::set);
            require(restarted.readyRevision(5000) != 0);
            restarted.acknowledge(restarted.readyRevision(5000));
            require(!persisted.get());
            System.out.println("PASS Documents path boundaries and 1000-writer refresh coalescing");
        } finally {
            try (var paths = Files.walk(temporary)) {
                for (Path path : paths.sorted(Comparator.reverseOrder()).toList()) Files.delete(path);
            }
        }
    }
}
