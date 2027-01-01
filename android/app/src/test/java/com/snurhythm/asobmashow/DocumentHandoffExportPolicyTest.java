package com.snurhythm.asobmashow;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class DocumentHandoffExportPolicyTest {
    @Test
    public void unknownAndNonemptyDestinationsAreNeverTouchedOrRestored() {
        DocumentHandoffExportPolicy.Decision unknown =
                DocumentHandoffExportPolicy.decide(-1);
        DocumentHandoffExportPolicy.Decision nonempty =
                DocumentHandoffExportPolicy.decide(8);
        assertEquals(DocumentHandoffExportPolicy.Decision.REFUSE_UNKNOWN, unknown);
        assertEquals(DocumentHandoffExportPolicy.Decision.REFUSE_NONEMPTY, nonempty);
    }

    @Test
    public void emptyDestinationsRequireMatchingFinalSizes() {
        assertEquals(DocumentHandoffExportPolicy.Decision.ACCEPT_EMPTY, DocumentHandoffExportPolicy.decide(0));
        assertFalse(DocumentHandoffExportPolicy.complete(3, 3, 8));
        assertFalse(DocumentHandoffExportPolicy.complete(3, 1, 3));
        assertTrue(DocumentHandoffExportPolicy.complete(3, 3, 3));
    }
}
