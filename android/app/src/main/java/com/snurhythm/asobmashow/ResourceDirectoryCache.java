package com.snurhythm.asobmashow;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.Map;
import java.util.Set;

// Preparation-scoped, read-only SAF resource names. The Activity holds this
// cache's monitor across lookup, complete provider reads and publication.
final class ResourceDirectoryCache {
    private static final int MAX_DIRECTORIES = 64, MAX_NAMES = 65536, MAX_CHARS = 2 * 1024 * 1024;
    private final LinkedHashMap<String, Directory> directories = new LinkedHashMap<>(16, 0.75f, true);
    private final LinkedHashMap<String, String> aliases = new LinkedHashMap<>(16, 0.75f, true);
    private int names;
    private long chars;

    static String fold(String name) {
        StringBuilder result = new StringBuilder(name.length());
        for (int i = 0; i < name.length(); ++i) {
            char c = name.charAt(i);
            result.append(c >= 'A' && c <= 'Z' ? (char) (c + ('a' - 'A')) : c);
        }
        return result.toString();
    }

    // The player can replace a chart's extension while finding an asset.
    private static String stem(String folded) {
        int dot = folded.lastIndexOf('.');
        return dot > 0 ? folded.substring(0, dot) : folded;
    }

    static final class Directory {
        private final Map<String, String> exact = new HashMap<>();
        private final Map<String, String> folded = new HashMap<>();
        private final Set<String> requestedStems = new HashSet<>();
        private final String requested, requestedFolded;
        private String exactMatch, foldedMatch;
        private boolean ambiguous;
        private int count, scanned;
        private long chars;
        private boolean retain = true;

        Directory(String requested) {
            this.requested = requested;
            requestedFolded = requested == null ? null : fold(requested);
        }

        void request(String filename) {
            if (!retain) return;
            String key = stem(fold(filename));
            if (requestedStems.add(key)) account(key.length());
        }

        boolean covers(String name) {
            return retain && (requestedStems.isEmpty() || requestedStems.contains(stem(fold(name))));
        }

        private void account(long length) {
            ++count;
            chars += length;
            if (count > MAX_NAMES || chars > MAX_CHARS) {
                exact.clear();
                folded.clear();
                requestedStems.clear();
                retain = false; // Still resolve a single streaming lookup after overflow.
            }
        }

        void add(String name, String id) {
            if (name == null || name.isEmpty() || id == null) return;
            ++scanned;
            if (!retain && requested == null) return;
            String key = fold(name);
            if (!requestedStems.isEmpty() && !requestedStems.contains(stem(key))) return;
            if (name.equals(requested)) exactMatch = id;
            if (key.equals(requestedFolded)) {
                if (foldedMatch != null) ambiguous = true;
                foldedMatch = id;
            }
            if (!retain) return;
            account(2L * name.length() + 2L * id.length());
            if (!retain) return;
            exact.put(name, id);
            // Empty ID marks a collision; exact spellings remain usable.
            folded.merge(key, id, (first, second) -> "");
        }

        int scanned() { return scanned; }

        String find(String name) {
            if (!retain) return name.equals(requested)
                    ? (exactMatch != null ? exactMatch : ambiguous ? null : foldedMatch) : null;
            String result = exact.get(name);
            if (result != null) return result;
            result = folded.get(fold(name));
            return result == null || result.isEmpty() ? null : result;
        }
    }

    Directory get(String key) { return directories.get(key); }
    String alias(String key) { return aliases.get(key); }

    void forgetAlias(String key) {
        String previous = aliases.remove(key);
        if (previous != null) {
            --names;
            chars -= (long) key.length() + previous.length();
        }
    }

    void rememberAlias(String key, String id) {
        forgetAlias(key);
        if (id == null) return;
        long length = (long) key.length() + id.length();
        if (length > MAX_CHARS) return;
        // An alias is a shortcut, never evict a complete listing to add one.
        while (!aliases.isEmpty() && (names >= MAX_NAMES || chars + length > MAX_CHARS))
            forgetAlias(aliases.keySet().iterator().next());
        if (names >= MAX_NAMES || chars + length > MAX_CHARS) return;
        aliases.put(key, id);
        ++names;
        chars += length;
    }

    private void forgetDirectory(String key) {
        Directory old = directories.remove(key);
        if (old == null) return;
        names -= old.count;
        chars -= old.chars + key.length();
    }

    void remember(String key, Directory directory) {
        long length = directory.chars + key.length();
        if (!directory.retain || length > MAX_CHARS) return;
        forgetDirectory(key);
        while (!aliases.isEmpty() && (names + directory.count > MAX_NAMES || chars + length > MAX_CHARS))
            forgetAlias(aliases.keySet().iterator().next());
        while (!directories.isEmpty() && (directories.size() >= MAX_DIRECTORIES ||
                names + directory.count > MAX_NAMES || chars + length > MAX_CHARS))
            forgetDirectory(directories.keySet().iterator().next());
        directories.put(key, directory);
        names += directory.count;
        chars += length;
    }

    void forgetTree(String prefix) {
        for (String key : new ArrayList<>(aliases.keySet()))
            if (key.startsWith(prefix)) forgetAlias(key);
        for (String key : new ArrayList<>(directories.keySet()))
            if (key.startsWith(prefix)) forgetDirectory(key);
    }

    int retainedNames() { return names; }
    long retainedChars() { return chars; }

    void clear() { directories.clear(); aliases.clear(); names = 0; chars = 0; }
}
