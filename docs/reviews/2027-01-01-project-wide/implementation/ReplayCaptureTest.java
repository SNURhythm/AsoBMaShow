package com.snurhythm.asobmashow;

/** Minimal JNI host for the APK's encoder selection and native course writer. */
public final class ReplayCaptureTest {
    private int queries;
    private native int capture(int width, int height);

    public String findReplayVideoEncoder(int width, int height, int fps, int bitrate) {
        String name = AndroidReplayCodec.findEncoder(width, height, fps, bitrate);
        System.out.println(width + "x" + height + " at " + fps + " fps, " + bitrate + " bps, "
                + (name.isEmpty() ? "software fallback" : name));
        ++queries;
        return name;
    }

    public static void main(String[] args) {
        for (String library : new String[]{"c++_shared", "SDL3", "SDL3_ttf", "replaytest"}) {
            System.load(args[0] + "/lib" + library + ".so");
        }
        ReplayCaptureTest host = new ReplayCaptureTest();
        int status = host.capture(Integer.parseInt(args[1]), Integer.parseInt(args[2]));
        if (status != 0 || host.queries != 4) {
            throw new AssertionError("Capture status " + status + ", encoder queries " + host.queries);
        }
    }
}
