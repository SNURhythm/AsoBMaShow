package com.snurhythm.asobmashow;
import org.junit.Test;
import static org.junit.Assert.*;

public class ReadmeTranslationOutputTest {
    @Test public void restoresUtf16ProseAndLinks() {
        String input = "한🙂  https://example.com/a\n文";
        int first = ReadmeTranslationOutput.partEnd(input, 0, 3);
        int link = ReadmeTranslationOutput.partEnd(input, first, -24);
        assertEquals("한🙂", input.substring(0, first));
        assertEquals("  https://example.com/a\n", input.substring(first, link));
        assertEquals(input.length(), ReadmeTranslationOutput.partEnd(input, link, 1));
        for (int broken : new int[]{0, 2, Integer.MIN_VALUE, 86}) {
            try {
                ReadmeTranslationOutput.partEnd(input, 0, broken);
                fail("Invalid UTF-16 boundary accepted");
            } catch (IllegalArgumentException expected) {}
        }
    }
    @Test public void countsUtf8AndRejectsPassthroughOverflow() {
        ReadmeTranslationOutput output = new ReadmeTranslationOutput(8);
        assertTrue(output.append("한🙂")); // 3 + 4 bytes, not three UTF-16 units.
        assertFalse(output.append("\n\n"));
        assertEquals("한🙂", output.toString());
        assertTrue(output.append("\n"));
        assertFalse(output.append("a"));
        output.clear();
        assertTrue(output.append("12345678"));
        assertFalse(output.append("字"));
    }
}
