package com.snurhythm.asobmashow;

import java.nio.charset.StandardCharsets;

final class ReadmeTranslationOutput {
    private final int maximumBytes;
    private StringBuilder text = new StringBuilder();
    private int bytes;
    ReadmeTranslationOutput(int maximumBytes) { this.maximumBytes = maximumBytes; }
    boolean append(String value) {
        int size = value.getBytes(StandardCharsets.UTF_8).length;
        if (size > maximumBytes - bytes) return false;
        text.append(value);
        bytes += size;
        return true;
    }
    static int partEnd(String input, int offset, int units) {
        long end = offset + Math.abs((long) units);
        if (offset < 0 || units == 0 || end > input.length()
                || (end < input.length() && Character.isLowSurrogate(input.charAt((int) end))))
            throw new IllegalArgumentException("Invalid translation boundary");
        return (int) end;
    }
    void clear() { text = new StringBuilder(); bytes = 0; }
    @Override public String toString() { return text.toString(); }
}
