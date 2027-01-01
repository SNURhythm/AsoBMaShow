// Compile the production writers in this executable's translation unit.
// The fixture supplies pixel and PCM buffers directly, bypassing gameplay.
#if defined(__ANDROID__)
#include <jni.h>
#include <SDL3/SDL.h>
// app_process has no SDL Activity. Supply the current JNI caller at the SDL
// boundary. Its Java method asks the real AndroidReplayCodec in the APK.
static thread_local JNIEnv *callerEnv;
static thread_local jobject caller;
#define SDL_GetAndroidJNIEnv() callerEnv
#define SDL_GetAndroidActivity() callerEnv->NewLocalRef(caller)
#endif
#include "ReplayVideoExporter.cpp"

#include <iostream>
#include <stdexcept>

namespace {
void writeImpulses(const std::filesystem::path &stage) {
  SF_INFO info{};
  info.channels = kExportChannels;
  info.samplerate = kExportSampleRate;
  info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
  auto file = asobmashow::audio::openSoundFileHandle(stage, SFM_WRITE, info);
  if (!file) throw std::runtime_error("Cannot create the temporary WAV");
  std::vector<short> pcm(2 * kExportSampleRate * kExportChannels);
  for (const auto time : {kExportSampleRate / 2, 3 * kExportSampleRate / 2}) {
    std::fill_n(pcm.begin() + time * kExportChannels, 16 * kExportChannels, 10101);
  }
  if (sf_writef_short(file.get(), pcm.data(), 2 * kExportSampleRate) != 2 * kExportSampleRate)
    throw std::runtime_error("Short write of the test impulses");
}

void capture(int width, int height, int fps, bool failed) {
  const auto name = "probe-" + std::to_string(fps) + (failed ? "-failed" : "-completed");
  replay_video_export::ExportWorkspace workspace;
  std::string error;
  if (!workspace.begin("cache", "out", name, error)) throw std::runtime_error(error);
  const auto stage = workspace.directory() / "stage.wav";
  const auto wav = workspace.directory() / "audio.wav";
  writeImpulses(stage);
  const auto timing = courseReplayTiming(0, 1'000'000, 0, 2'000'000,
      failed ? std::optional(900'000) : std::nullopt, 1'000'000);
  CourseReplayAudioWriter audio;
  if (!timing || !audio.open(wav, {}, error) || !audio.append(stage, *timing, {}, error) ||
      !audio.finish(error)) throw std::runtime_error(error);
  std::filesystem::remove(stage);

  ReplayMp4StreamWriter video;
  if (!video.open(wav, workspace.moviePath(), width, height, fps, nullptr, error, {}))
    throw std::runtime_error(error);
  std::vector<std::uint8_t> pixels(width * height * 4);
  for (int frame = 0; frame < courseReplayFrameBoundary(timing->endMicros, fps); ++frame) {
    const bool first = frame < courseReplayFrameBoundary(timing->resultStartMicros, fps);
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
      pixels[i] = first ? 0 : 225;
      pixels[i + 1] = 15;
      pixels[i + 2] = first ? 225 : 0;
      pixels[i + 3] = 255;
    }
    if (!video.encodeVideoFrame(pixels.data(), frame, frame * 1'000'000LL / fps, error))
      throw std::runtime_error(error);
  }
  const auto result = video.finish();
  if (!result.success) throw std::runtime_error(result.message);
  if (!workspace.publish(error)) throw std::runtime_error(error);
}
} // namespace

#if defined(__ANDROID__)
extern "C" JNIEXPORT jint JNICALL
Java_com_snurhythm_asobmashow_ReplayCaptureTest_capture(
    JNIEnv *env, jobject activity, jint width, jint height) {
  callerEnv = env;
  caller = activity;
#else
int main(int, char **) {
  constexpr int width = 320, height = 180;
#endif
  try {
    std::filesystem::create_directory("cache");
    std::filesystem::create_directory("out");
    for (int fps : {60, 120}) {
      capture(width, height, fps, false);
      capture(width, height, fps, true);
    }
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
  return 0;
}
