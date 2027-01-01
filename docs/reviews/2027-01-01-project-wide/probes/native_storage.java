package com.snurhythm.asobmashow;

import java.io.IOException;
import java.io.InputStream;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;

// Only files under a new temporary root are used. No Android runtime is needed.
final class NativeStorageReview {
    static void deleteTestTree(Path root) throws IOException {
        try (var walked = Files.walk(root)) {
            for (Path p : walked.sorted(Comparator.reverseOrder()).toList()) Files.delete(p);
        }
    }

    static void moveDuringContention(Path working) throws Exception {
        var sourceDir = Files.createDirectory(working.resolve("source"));
        var targetDir = working.resolve("target");
        Files.writeString(sourceDir.resolve("song.bms"), "old");
        var lastList = new CountDownLatch(1);
        var source = new ChartFolderImport.Source() {
            int lists;
            public ChartFolderImport.Entry root() {
                return new ChartFolderImport.Entry("folder", "source", true, -1, -1);
            }
            public List<ChartFolderImport.Entry> children(ChartFolderImport.Entry entry) throws IOException {
                try (var paths = Files.list(sourceDir)) {
                    var result = paths.map(p -> new ChartFolderImport.Entry(p.getFileName().toString(),
                            p.getFileName().toString(), false, p.toFile().length(), p.toFile().lastModified())).toList();
                    if (++lists == 2) lastList.countDown();
                    return result;
                }
            }
            public InputStream open(ChartFolderImport.Entry entry) throws IOException {
                return Files.newInputStream(sourceDir.resolve(entry.name));
            }
            public void delete(ChartFolderImport.Entry directory) throws IOException {
                deleteTestTree(sourceDir); // A provider that deletes directories recursively.
            }
        };
        var lock = DocumentsMutationGuard.LOCK;
        var run = new FutureTask<>(() -> ChartFolderImport.run(source, targetDir.toFile(), true,
                new ChartImportCopyControl(() -> 1, () -> false), (f,t,b,n,s,p) -> {}, () -> {}, lock));
        var worker = new Thread(run);
        try (var reservation = DocumentsMutationGuard.reserveNewDestination(targetDir.toFile())) {
            synchronized (lock) {
                worker.start();
                if (!lastList.await(5, TimeUnit.SECONDS)) throw new AssertionError("No final listing");
                long limit = System.nanoTime() + TimeUnit.SECONDS.toNanos(2);
                while (worker.getState() != Thread.State.BLOCKED && System.nanoTime() < limit) Thread.yield();
                if (worker.getState() != Thread.State.BLOCKED) throw new AssertionError("No contention");
                Files.writeString(sourceDir.resolve("late.bms"), "new");
            }
            var result = run.get(5, TimeUnit.SECONDS);
            System.out.printf("move complete=%b lists=%d oldCopied=%b lateSource=%b lateCopied=%b%n",
                    result.complete, source.lists, Files.exists(targetDir.resolve("song.bms")),
                    Files.exists(sourceDir.resolve("late.bms")), Files.exists(targetDir.resolve("late.bms")));
        }
    }

    interface Operation { void run() throws Exception; }
    static double median(Operation operation) throws Exception {
        long[] samples = new long[5];
        operation.run();
        for (int i = 0; i < samples.length; ++i) {
            long start = System.nanoTime();
            operation.run();
            samples[i] = System.nanoTime() - start;
        }
        Arrays.sort(samples);
        return samples[2] / 1e6;
    }

    static void reservations(Path root) throws Exception {
        var paths = new String[2000];
        for (int i = 0; i < paths.length; ++i)
            paths[i] = Files.createDirectory(root.resolve("song-" + i)).toString();
        for (int n : new int[]{100, 500, 1000, 2000}) {
            var subset = Arrays.copyOf(paths, n);
            double ms = median(() -> {
                try (var lease = DocumentsMutationGuard.reserveExistingSubtrees(subset)) {}
            });
            System.out.printf("reserve and close %d siblings %.2f ms%n", n, ms);
        }
    }

    static void documentPaths(Path root) throws Exception {
        var policy = new DocumentsPathPolicy(root.toFile());
        for (int depth : new int[]{1, 4, 12, 24}) {
            var parent = Files.createDirectories(root.resolve("BMS/".repeat(depth)));
            for (int i = 0; i < 100; ++i) Files.createFile(parent.resolve("song-" + i + ".bms"));
            var files = parent.toFile().listFiles();
            double ms = median(() -> {
                for (var file : files) {
                    var id = policy.documentId(file);
                    var resolved = policy.resolve(id);
                    if (policy.isReadOnly(resolved)) throw new AssertionError(id);
                }
            });
            System.out.printf("path checks 100 files at depth %d %.2f ms%n", depth, ms);
        }
    }

    public static void main(String[] args) throws Exception {
        Path root = Files.createTempDirectory("native-storage-review").toRealPath();
        try {
            moveDuringContention(root);
            reservations(root);
            documentPaths(root);
        } finally {
            deleteTestTree(root);
        }
    }
}
