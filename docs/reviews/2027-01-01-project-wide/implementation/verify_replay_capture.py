"""Encode and decode synthetic course captures with the macOS debug build and FFmpeg."""
from array import array
from fractions import Fraction
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True


def compile_capture(work):
    sys.path.insert(0, str(HERE.parent / "probes"))
    from run import BUILD, commands

    compiler, recipe, _, _ = commands("main")
    obj, executable = work / "capture.o", work / "capture"
    subprocess.run([*compiler, "-O0", "-c", HERE / "replay_capture.cpp", "-o", obj],
                   cwd=work, check=True)
    # Retain the writer's filesystem helpers without starting the app or its UI.
    helpers = ("/AtomicFile.cpp.o", "/Uuid.cpp.o", "/path.cpp.o")
    link = [arg for arg in recipe if not arg.endswith(".o") or arg.endswith(helpers)]
    link = [str(BUILD / arg) if arg.endswith((".a", ".o", ".dylib")) and not arg.startswith("-")
            else arg for arg in link]
    link[1:1] = ["-Wl,-dead_strip", obj]
    link[link.index("-o") + 1] = executable
    subprocess.run(link, cwd=work, check=True)
    return executable


def decode(movie, *options):
    return subprocess.check_output(["ffmpeg", "-v", "error", "-i", movie, *options, "-"],
                                   timeout=30)


def verify(movie, fps, failed, size=(320, 180)):
    streams = json.loads(subprocess.check_output([
        "ffprobe", "-v", "error", "-show_entries",
        "stream=codec_type,codec_name,width,height,duration,nb_frames,r_frame_rate", "-of", "json", movie,
    ], timeout=30))["streams"]
    tracks = {stream["codec_type"]: stream for stream in streams}
    video, audio = tracks["video"], tracks["audio"]
    assert (video["width"], video["height"]) == size, video
    assert video["codec_name"] == "h264" and audio["codec_name"] == "aac", tracks
    assert Fraction(video["r_frame_rate"]) == fps and int(video["nb_frames"]) == 2 * fps, video
    assert abs(float(video["duration"]) - 2) < 0.001, video
    # One decoded pixel per solid frame. Require the exact red to blue transition.
    rgb = decode(movie, "-an", "-vf", "scale=1:1", "-fps_mode", "passthrough",
                 "-pix_fmt", "rgb24", "-f", "rawvideo")
    assert len(rgb) == 2 * fps * 3, len(rgb)
    for frame, (red, blue) in enumerate(zip(rgb[::3], rgb[2::3])):
        assert red > blue if frame < fps else red < blue, (frame, red, blue)

    # Allow AAC padding and compression noise. Compare the two 50 ms windows
    # centred at 0.5 s (gameplay) and 1.5 s (the final stage's tail).
    pcm = array("h", decode(movie, "-vn", "-ac", "1", "-ar", "48000", "-f", "s16le"))
    assert 96000 <= len(pcm) <= 96000 + 2 * 1024, len(pcm)
    peaks = [max(map(abs, pcm[t - 1200:t + 1200])) for t in (24000, 72000)]
    assert peaks[0] > 500 and (peaks[1] < 40 if failed else peaks[1] > 500), peaks
    print(movie.name, "frames", len(rgb) // 3, "first_blue", fps,
          "audio_seconds", audio["duration"], "peaks", peaks)


def main():
    if not __debug__:
        raise SystemExit("Run without -O so the capture assertions execute")
    with TemporaryDirectory(prefix="replay-capture-") as scratch:
        work = Path(scratch)
        executable = compile_capture(work)
        env = dict(os.environ, HOME=scratch, TMPDIR=scratch)
        subprocess.run([executable], cwd=work, env=env, check=True, timeout=90)
        for fps in (60, 120):
            for outcome in ("completed", "failed"):
                verify(work / "out" / f"probe-{fps}-{outcome}.mp4", fps, outcome == "failed")
        assert not list(work.rglob("*.wav")), "work files left after publication"


if __name__ == "__main__":
    main()
