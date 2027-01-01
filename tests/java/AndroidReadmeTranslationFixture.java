package com.snurhythm.asobmashow;

import java.nio.charset.StandardCharsets;
import java.util.function.Consumer;

public final class AndroidReadmeTranslationFixture {
    static class Client {
        Consumer<String> callback;
        Client translate(String text) { return this; }
        Client addOnSuccessListener(Consumer<String> listener) { callback = listener; return this; }
        void addOnFailureListener(Consumer<Exception> listener) {}
        void close() {}
        void dismiss() {}
    }

    long request;
    Client prompt, translator, identifier;
    String input, source, destination;
    Object labels;
    int[] utf16Units;
    ReadmeTranslationOutput output = new ReadmeTranslationOutput(1024);
    String delivered;
    boolean active(long id) { return request == id; }
    void publish(long id, int state, String text) { delivered = text; }
    void fail(long id, Exception error) { throw new AssertionError(error); }

    // PRODUCTION_METHODS

    void begin(long id) {
        request = id;
        input = "한🙂  https://example.com/a\n文";
        source = "ko";
        destination = "en";
        labels = new Object();
        utf16Units = new int[]{3, -24, 1};
        translator = new Client();
        delivered = null;
        translatePart(id, 0, 0);
    }
    void checkReleased() {
        if (request != 0 || translator != null || input != null || utf16Units != null ||
                labels != null || source != null || destination != null || !output.toString().isEmpty())
            throw new AssertionError("Finished request retained its source or output");
    }
    public static void main(String[] args) {
        var fixture = new AndroidReadmeTranslationFixture();
        fixture.begin(1);
        var late = fixture.translator.callback;
        fixture.cancel(1);
        fixture.checkReleased();
        fixture.begin(2);
        late.accept("stale");
        fixture.cancel(1);
        fixture.translator.callback.accept("Korean");
        fixture.translator.callback.accept("Chinese");
        if (!"Korean  https://example.com/a\nChinese".equals(fixture.delivered))
            throw new AssertionError("Translation must preserve link text and ignore a stale callback");
        fixture.checkReleased();
        fixture.begin(3);
        fixture.cancel(0);
        fixture.checkReleased();
    }
}
