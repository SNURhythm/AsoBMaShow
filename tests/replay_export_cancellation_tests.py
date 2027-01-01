#!/usr/bin/env python3
"""Execute the actual export/audio cancellation boundary without a GPU."""
from pathlib import Path
import subprocess
import tempfile

from support.fixture_compiler import FixtureCompiler

compiler = FixtureCompiler.from_environment(shared_headers=True)
root = Path(__file__).resolve().parents[1]
source = (root / 'src/ReplayVideoExporter.cpp').read_text()
start = source.index('ReplayAudioTrackResult\nwriteReplayAudioTrack(')
end = source.index('\nsf_count_t replayAudioFramesForMicros', start)
helper = source[start:end]
fixture = r'''
#include <atomic>
#include <filesystem>
#include <functional>
#include <stop_token>
#include <string>
#include <thread>
#include <stdexcept>
#define TARGET_OS_IPHONE 0
namespace bms_parser { struct Chart {}; }
struct ReplayData { struct { bool clubMode = false; } provenance; };
namespace preparation {
struct Metronome { bool enabled = false; };
struct Plan { int playback = 100; long long playbackStartTimeMicros = 0; Metronome metronome; };
}
struct ReplayVideoExportLog { void write(const std::string &) {} };
struct ReplayAudioTrackResult {
  bool success = false; std::filesystem::path outputPath; std::string message;
  long long durationMicros = 0;
};
std::stop_source nativeStop;
bool cancelDuringRender = false;
namespace chart_audio {
enum class KeySoundMode { ChartTiming, ReplayTiming };
struct RenderOptions {
  KeySoundMode keySoundMode; const ReplayData *replay; int playback; bool clubMode;
  long long keySoundOffsetMicros, timelineStartMicros, playbackEventDeadlineMicros;
  const preparation::Metronome *prepMetronomePlan; std::atomic_bool *isCancelled;
  std::function<void(const std::string &)> log;
};
ReplayAudioTrackResult RenderChartAudioToWav(bms_parser::Chart &, const std::filesystem::path &, const RenderOptions &options) {
  if (cancelDuringRender) {
    if (options.isCancelled->load()) throw std::runtime_error("fresh audio was cancelled");
    std::thread native([] { nativeStop.request_stop(); });
    native.join();
  }
  if (!options.isCancelled->load())
    throw std::runtime_error("native cancellation did not reach audio preparation");
  return {false, {}, "cancelled", 0};
}
}
'''
fixture += helper
fixture += r'''
int main() {
  bms_parser::Chart chart;
  nativeStop.request_stop();
  auto result = writeReplayAudioTrack(chart, {}, {}, 0, 0, {}, nullptr, false, nativeStop.get_token());
  if (result.message != "cancelled") return 1;
  nativeStop = std::stop_source{};
  cancelDuringRender = true;
  result = writeReplayAudioTrack(chart, {}, {}, 0, 0, {}, nullptr, true, nativeStop.get_token());
  return result.message == "cancelled" ? 0 : 1;
}
'''
with tempfile.TemporaryDirectory(prefix='replay-export-cancellation-') as directory:
    cpp = Path(directory) / 'boundary.cpp'
    binary = Path(directory) / ('boundary' + compiler.executable_suffix)
    cpp.write_text(fixture)
    compiler.build([cpp], binary, directory)
    subprocess.run([str(binary)], check=True)
print('Replay export cancellation boundary passed')

# Exercise the real copy/pad loops with a deterministic native cancellation at
# the sndfile I/O boundary. No wall-clock race or large WAV fixture is needed.
audio_start = source.index('sf_count_t replayAudioFramesForMicros(')
audio_end = source.index('\nColor resultGaugeLineColor', audio_start)
audio_fixture = r'''
#include <algorithm>
#include <optional>
#include <limits>
#include <cmath>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>
using sf_count_t = long long;
constexpr int kExportChannels = 2, kExportSampleRate = 44100;
constexpr int SFM_READ = 1, SFM_WRITE = 2, SF_FORMAT_WAV = 4, SF_FORMAT_PCM_16 = 8;
struct SF_INFO { int channels = 0, samplerate = 0, format = 0; };
struct SNDFILE {};
std::stop_source nativeStop;
int writes = 0, reads = 0, opens = 0, cancelAtWrite = 0;
sf_count_t copied = 0, totalFrames = 0;
int sf_close(SNDFILE *output) { delete output; return 0; }
namespace asobmashow::audio {
using SoundFileHandle = std::unique_ptr<SNDFILE>;
SoundFileHandle openSoundFileHandle(const std::filesystem::path &, int, SF_INFO &info) {
  ++opens; info.channels = 2; info.samplerate = kExportSampleRate;
  return std::make_unique<SNDFILE>();
}
}
const char *sf_strerror(SNDFILE *) { return "I/O failure"; }
sf_count_t sf_readf_short(SNDFILE *, short *, sf_count_t frames) { ++reads; copied += frames; return frames; }
sf_count_t sf_writef_short(SNDFILE *, const short *, sf_count_t frames) {
  totalFrames += frames;
  if (++writes == cancelAtWrite) {
    std::thread native([] { nativeStop.request_stop(); });
    native.join();
  }
  return frames;
}
struct ReplayVideoExportLog { void write(const std::string &) {} };
struct ReplayAudioTrackResult {
  bool success = false; std::filesystem::path outputPath; std::string message;
  long long durationMicros = 0;
};
'''
audio_fixture += source[audio_start:audio_end]
audio_fixture += r'''
// Accept the old boundary as well so the regression fails on behavior before
// the cancellation parameter is introduced, rather than failing to compile.
template<class Function, class... Args>
auto invokeWithStop(Function function, Args&&... args) {
  if constexpr (std::is_invocable_v<Function, Args..., std::stop_token>)
    return function(std::forward<Args>(args)..., nativeStop.get_token());
  else
    return function(std::forward<Args>(args)...);
}
void reset(int cancelWrite) {
  nativeStop = std::stop_source{}; writes = reads = opens = 0; cancelAtWrite = cancelWrite;
}
void require(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
int main(int argc, char **argv) {
  const std::string scenario = argc > 1 ? argv[1] : "copy";
  reset(3);
  const std::filesystem::path output = "course.wav";
  if (scenario == "pre-cancel") nativeStop.request_stop();
  if (scenario == "success") cancelAtWrite = 0;
  if (scenario == "aligned") {
    std::string error;
    const bool success = invokeWithStop(writeReplayAudioFileAtDuration,
        std::filesystem::path("input.wav"), output, 600000000LL, 0LL, error);
    require(!success && error.find("cancel") != std::string::npos,
            "aligned replay padding ignored native cancellation");
  } else {
    const bool padding = scenario == "pad";
    CourseReplayAudioWriter writer;
    std::string error;
    const auto stop = nativeStop.get_token();
    const auto timing = courseReplayTiming(0, 600000000LL, 0,
        padding ? 0LL : 600000000LL, std::nullopt, 0);
    const bool success = writer.open(output, stop, error) &&
        writer.append("input.wav", *timing, stop, error) && writer.finish(error);
    if (scenario == "success") {
      require(success && writer.endMicros() == 600000000LL &&
                  totalFrames == 600LL * kExportSampleRate,
              "uncancelled course audio duration changed");
      for (const bool final : {false, true}) {
        for (const bool failed : {false, true}) {
          for (const bool results : {false, true}) {
            CourseReplayAudioWriter fixture;
            const auto tail = final ? std::optional(results ? 4000000LL : 0LL)
                                    : std::nullopt;
            const auto clip = failed ? std::optional(900000LL) : std::nullopt;
            const auto segment = courseReplayTiming(0, 1000000, results ? 100000 : 0,
                                                    2000000, clip, tail);
            copied = totalFrames = 0;
            require(segment && fixture.open(output, stop, error) &&
                        fixture.append("input.wav", *segment, stop, error) &&
                        fixture.finish(error), "course tail fixture writes");
            const long long audible = failed ? 900000 : final ? 2000000 :
                                               results ? 1100000 : 1000000;
            require(copied == courseReplayFrameBoundary(audible, kExportSampleRate),
                    "final audio survives and middle or failed stages stop at cutoff");
          }
        }
      }
      for (const int fps : {60, 120}) {
        CourseReplayAudioWriter repeated;
        require(repeated.open(output, stop, error), "open multi-stage track");
        copied = totalFrames = 0;
        long long frame = 0;
        for (int i = 1; i <= 30; ++i) {
          const auto segment = courseReplayTiming(repeated.endMicros(), 120000000,
                                                  1001000, 0, {}, {});
          require(segment && repeated.append("stage.wav", *segment, stop, error),
                  "append repeated segments");
          const auto resultFrame = courseReplayFrameBoundary(segment->resultStartMicros, fps);
          frame += resultFrame - courseReplayFrameBoundary(segment->startMicros, fps);
          frame += courseReplayFrameBoundary(segment->resultEndMicros, fps) - resultFrame;
          const auto end = i * 121001000LL;
          require(frame == (end * fps + 999999) / 1000000 &&
                      totalFrames == (end * kExportSampleRate + 999999) / 1000000,
                  "stage boundary rounding never accumulates");
        }
        require(repeated.finish(error), "finish repeated track");
      }
      require(!courseReplayTiming(std::numeric_limits<long long>::max(), 1, 0, 0, {}, {}),
              "invalid durations cannot wrap course time");
      return 0;
    }
    require(!success && error.find("cancel") != std::string::npos,
            "course audio ignored native cancellation");
  }
  if (scenario == "pre-cancel") require(opens == 0, "cancelled export opened WAV files");
  else require(writes == 3 && reads <= 3, "audio continued copying after cancellation");
}
'''
with tempfile.TemporaryDirectory(prefix='replay-course-cancellation-') as directory:
    cpp = Path(directory) / 'audio.cpp'
    binary = Path(directory) / ('audio' + compiler.executable_suffix)
    cpp.write_text(audio_fixture)
    compiler.build([cpp], binary, directory)
    results = [subprocess.run([str(binary), scenario], capture_output=True, text=True)
               for scenario in ('copy', 'pad', 'aligned', 'pre-cancel', 'success')]
    for scenario, result in zip(('copy', 'pad', 'aligned', 'pre-cancel', 'success'), results):
        if result.returncode:
            print(f'{scenario}: {result.stderr.strip()}')
    assert all(result.returncode == 0 for result in results), 'audio cancellation regression'
print('Course copy/pad and aligned audio cancellation passed')

encode_start = source.index('bool encodeFrame(AVCodecContext')
encode_end = source.index('\nbool fillAudioFrame(', encode_start)
encode_fixture = r'''
#include <chrono>
#include <cstdint>
#include <stop_token>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#define AVERROR(value) (-(value))
#define AVERROR_EOF -2
#define AV_NOPTS_VALUE -1
struct AVCodecContext { int time_base = 1; };
struct AVFormatContext {};
struct AVStream { int time_base = 1, index = 0; };
struct AVFrame {};
struct AVPacket { int64_t pts = 0, dts = 0, duration = 0; int stream_index = 0; };
struct ReplayFfmpegEncodeProfile {
  long long receiveMicros = 0, sendMicros = 0, writeMicros = 0, stallMicros = 0, packetCount = 0;
  int stalledRetries = 0;
};
std::stop_source nativeStop;
int delays = 0, sends = 0, receives = 0;
long long elapsedMicros(std::chrono::steady_clock::time_point) { return 0; }
std::string ffmpegError(int) { return "ffmpeg error"; }
void av_packet_unref(AVPacket *) {}
void av_packet_rescale_ts(AVPacket *, int, int) {}
int avcodec_send_frame(AVCodecContext *, AVFrame *) { ++sends; return AVERROR(EAGAIN); }
int avcodec_receive_packet(AVCodecContext *, AVPacket *) { ++receives; return AVERROR(EAGAIN); }
int av_interleaved_write_frame(AVFormatContext *, AVPacket *) { return 0; }
void SDL_Delay(int) { ++delays; nativeStop.request_stop(); }
'''
encode_fixture += source[encode_start:encode_end]
encode_fixture += r'''
template<class Function, class... Args>
auto invokeWithStop(Function function, Args&&... args) {
  if constexpr (std::is_invocable_v<Function, Args..., std::stop_token>)
    return function(std::forward<Args>(args)..., nativeStop.get_token());
  else
    return function(std::forward<Args>(args)...);
}
int main() {
  AVCodecContext codec; AVFormatContext format; AVStream stream; AVPacket packet;
  std::string error;
  bool success = invokeWithStop(encodeFrame, &codec, &format, &stream,
      static_cast<AVFrame *>(nullptr), &packet, error, int64_t(0),
      static_cast<ReplayFfmpegEncodeProfile *>(nullptr));
  if (success || error.find("cancel") == std::string::npos || delays != 1 || sends != 1)
    throw std::runtime_error("encoder retries continued after native cancellation");
}
'''
with tempfile.TemporaryDirectory(prefix='replay-encode-cancellation-') as directory:
    cpp = Path(directory) / 'encode.cpp'
    binary = Path(directory) / ('encode' + compiler.executable_suffix)
    cpp.write_text(encode_fixture)
    compiler.build([cpp], binary, directory)
    subprocess.run([str(binary)], check=True)
print('Codec stall cancellation passed')

async_start = source.index('class ReplayAsyncFrameEncoder {')
async_end = source.index('\n};', async_start) + len('\n};')
async_fixture = r'''
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <stop_token>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>
struct ReplayVideoExportLog {};
struct ReplayVideoExportResult {
  bool success = false; std::filesystem::path outputPath; std::string message;
};
std::stop_source nativeStop;
std::atomic_int encoded{0};
long long elapsedMicros(std::chrono::steady_clock::time_point) { return 0; }
void SDL_Delay(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
class ReplayMp4StreamWriter {
  std::stop_token stop;
public:
  bool open(const std::filesystem::path &, const std::filesystem::path &, int, int, int,
            ReplayVideoExportLog *, std::string &, std::stop_token token = {}) {
    stop = token; return true;
  }
  bool encodeVideoFrame(const uint8_t *, size_t, long long, std::string &) {
    ++encoded; nativeStop.request_stop(); return true;
  }
  ReplayVideoExportResult finish() {
    return {!stop.stop_requested(), {}, stop.stop_requested() ? "cancelled" : "finished"};
  }
#define PROFILE(name) long long name() const { return 0; }
  PROFILE(audioEncodeMicros) PROFILE(framePrepareMicros) PROFILE(pixelConvertMicros)
  PROFILE(videoEncodeMicros) PROFILE(videoSendMicros) PROFILE(videoReceiveMicros)
  PROFILE(videoWriteMicros) PROFILE(videoStallMicros) PROFILE(videoFlushMicros)
  PROFILE(videoPackets) PROFILE(videoStalls) PROFILE(videoThreadCount)
  PROFILE(maxVideoFrameRefCount) PROFILE(videoFrameCowCopies)
#undef PROFILE
};
'''
async_fixture += source[async_start:async_end]
async_fixture += r'''
template<class Encoder>
void startEncoder(Encoder &encoder, std::string &error) {
  if constexpr (std::is_invocable_v<decltype(&Encoder::start), Encoder *,
      std::filesystem::path, std::filesystem::path, int, int, int, size_t, size_t,
      ReplayVideoExportLog *, std::string &, std::stop_token>)
    encoder.start({}, {}, 1, 1, 1, 4, 2, nullptr, error, nativeStop.get_token());
  else
    encoder.start({}, {}, 1, 1, 1, 4, 2, nullptr, error);
}
int main() {
  ReplayAsyncFrameEncoder encoder;
  std::string error;
  startEncoder(encoder, error);
  int buffer = encoder.acquireFrameBuffer(error);
  encoder.submitFrame(buffer, 0, 0, error);
  auto result = encoder.finish();
  if (result.success || result.message.find("cancel") == std::string::npos)
    throw std::runtime_error("finalization ignored native cancellation");
}
'''
with tempfile.TemporaryDirectory(prefix='replay-async-cancellation-') as directory:
    cpp = Path(directory) / 'async.cpp'
    binary = Path(directory) / ('async' + compiler.executable_suffix)
    cpp.write_text(async_fixture)
    compiler.build([cpp], binary, directory)
    subprocess.run([str(binary)], check=True, timeout=10)
print('Async encoder finalization cancellation passed')

native_fixture = r'''
#include <chrono>
#include <future>
#include <stop_token>
#include <stdexcept>
#include <string>
#if __has_include("replay/ReplayNativeExportOperation.h")
#include "replay/ReplayNativeExportOperation.h"
#else
namespace replay_video_export {
template<class Task>
bool runNativeExportOperation(std::stop_token, Task task, std::string &error) {
  return task(error);
}
}
#endif
int main() {
  using namespace std::chrono_literals;
  std::stop_source lifecycle;
  std::promise<void> entered, release, cleaned;
  auto gate = release.get_future().share();
  auto completion = cleaned.get_future();
  std::string error;
  auto owner = std::async(std::launch::async, [&] {
    return replay_video_export::runNativeExportOperation(lifecycle.get_token(),
      [gate, &entered, &cleaned](std::string &) {
        entered.set_value(); gate.wait(); cleaned.set_value(); return true;
      }, error);
  });
  entered.get_future().wait();
  lifecycle.request_stop();
  const bool returnedBeforeNativeCompletion = owner.wait_for(1s) == std::future_status::ready;
  release.set_value();
  const bool result = owner.get();
  completion.wait();
  if (!returnedBeforeNativeCompletion || result || error.find("cancel") == std::string::npos)
    throw std::runtime_error("native export wait blocked owner after cancellation");
  bool started = false;
  if (replay_video_export::runNativeExportOperation(lifecycle.get_token(),
      [&](std::string &) { started = true; return true; }, error) || started)
    throw std::runtime_error("pre-cancelled native work started");
  lifecycle = std::stop_source{};
  if (!replay_video_export::runNativeExportOperation(lifecycle.get_token(),
      [](std::string &) { return true; }, error))
    throw std::runtime_error("successful native export lost result");
  if (replay_video_export::runNativeExportOperation(lifecycle.get_token(),
      [](std::string &message) { message = "native failure"; return false; }, error)
      || error != "native failure")
    throw std::runtime_error("native export lost error");
}
'''
with tempfile.TemporaryDirectory(prefix='replay-native-cancellation-') as directory:
    cpp = Path(directory) / 'native.cpp'
    binary = Path(directory) / ('native' + compiler.executable_suffix)
    cpp.write_text(native_fixture)
    compiler.build([cpp], binary, directory, includes=[root / 'src'])
    subprocess.run([str(binary)], check=True, timeout=10)
print('Native export owner cancellation and completion lifetime passed')

wait_marker = 'bool waitForReplayExportForeground('
wait_fixture = r'''
#include <stop_token>
#include <stdexcept>
#define TARGET_OS_IPHONE 1
#define TARGET_IPHONE_SIMULATOR 0
bool active = false, resume = false;
int waits = 0;
std::stop_source nativeStop;
bool IOSApplicationActive() { return active; }
void SDL_Delay(int) {
  ++waits;
  if (resume) active = true;
  else nativeStop.request_stop();
}
'''
if wait_marker in source:
    wait_start = source.index(wait_marker)
    wait_end = source.index('\nclass ScopedReplayVideoBgfxAccess', wait_start)
    wait_fixture += source[wait_start:wait_end]
else:
    wait_fixture += 'bool waitForReplayExportForeground(std::stop_token) { return true; }\n'
wait_fixture += r'''
int main() {
  if (waitForReplayExportForeground(nativeStop.get_token()) || waits != 1)
    throw std::runtime_error("inactive export did not wait cancellably");
  nativeStop = std::stop_source{}; waits = 0; resume = true;
  if (!waitForReplayExportForeground(nativeStop.get_token()) || waits != 1)
    throw std::runtime_error("export did not resume after temporary inactivity");
}
'''
with tempfile.TemporaryDirectory(prefix='replay-foreground-cancellation-') as directory:
    cpp = Path(directory) / 'foreground.cpp'
    binary = Path(directory) / ('foreground' + compiler.executable_suffix)
    cpp.write_text(wait_fixture)
    compiler.build([cpp], binary, directory)
    subprocess.run([str(binary)], check=True)
print('Inactive export pause/resume and cancellation passed')

workspace_fixture = r'''
#include "replay/ReplayExportWorkspace.h"
#include <cstdlib>
#include <fstream>
#include <stdexcept>

using replay_video_export::ExportWorkspace;
namespace fs = std::filesystem;
std::string read(const fs::path &path) {
  std::string value;
  std::ifstream(path) >> value;
  return value;
}
int main(int argc, char **) {
  fs::create_directory("cache");
  fs::create_directory("exports");
  std::string error;
  const auto begin = [&](ExportWorkspace &workspace) {
    if (!workspace.begin("cache", "exports", "replay", error))
      throw std::runtime_error(error);
  };
  if (argc > 1) {
    ExportWorkspace abandoned;
    begin(abandoned);
    std::ofstream(abandoned.directory() / "audio.wav") << "abandoned";
    std::ofstream("interrupted") << abandoned.directory().string();
    std::_Exit(0);
  }
  const auto interrupted = fs::path(read("interrupted"));
  if (!fs::exists(interrupted / "audio.wav")) return 1;
  fs::create_directory("exports/replay_tmp");
  std::ofstream("exports/replay_tmp/prior.txt") << "unrelated";
  std::ofstream("exports/replay.mp4") << "previous";
  std::ofstream("exports/replay_1.log") << "previous";
  fs::path published, work, cancelled, failed;
  {
    ExportWorkspace first;
    begin(first);
    if (fs::exists(interrupted)) return 2;
    work = first.directory();
    published = first.outputPath();
    std::ofstream(first.moviePath()) << "movie";
    std::ofstream(work / "audio.wav") << "audio";
    try {
      ExportWorkspace second;
      begin(second);
      cancelled = second.directory();
      if (cancelled == work || first.outputPath() == second.outputPath() ||
          first.logPath() == second.logPath()) return 3;
      std::ofstream(cancelled / "stage.wav") << "stage";
      throw 1;
    } catch (int) {}
    if (fs::exists(cancelled) || !fs::exists(work / "audio.wav")) return 4;
    {
      ExportWorkspace other;
      begin(other);
      failed = other.directory();
      std::ofstream(other.moviePath()) << "failed";
      std::ofstream(other.outputPath()) << "new";
      if (other.publish(error) || read(other.outputPath()) != "new") return 5;
    }
    if (!first.publish(error) || fs::exists(work / "audio.wav")) return 6;
  }
  if (fs::exists(work) || fs::exists(failed) || read(published) != "movie") return 7;
  if (read("exports/replay.mp4") != "previous" ||
      read("exports/replay_1.log") != "previous" ||
      read("exports/replay_tmp/prior.txt") != "unrelated") return 8;
  {
    ExportWorkspace cleanup;
    begin(cleanup);
    work = cleanup.directory();
    std::ofstream(work / "foreign") << "keep";
  }
  return read(work / "foreign") == "keep" ? 0 : 9;
}
'''
with tempfile.TemporaryDirectory(prefix='replay-export-workspace-') as directory:
    cpp = Path(directory) / 'workspace.cpp'
    binary = Path(directory) / ('workspace' + compiler.executable_suffix)
    cpp.write_text(workspace_fixture)
    compiler.build([cpp, root / 'src/AtomicFile.cpp', root / 'src/Uuid.cpp'],
                   binary, directory, includes=[root / 'src'])
    subprocess.run([str(binary), 'interrupt'], check=True, cwd=directory)
    subprocess.run([str(binary)], check=True, cwd=directory)
print('Replay export workspace ownership and recovery passed')
