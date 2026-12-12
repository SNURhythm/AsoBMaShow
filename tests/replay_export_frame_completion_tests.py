#!/usr/bin/env python3
"""Exercise the shared export readback queue without a GPU or encoder."""
from pathlib import Path
import subprocess
import tempfile
from support.fixture_compiler import FixtureCompiler

root = Path(__file__).resolve().parents[1]
source = (root / 'src/ReplayVideoExporter.cpp').read_text()
fixture = r'''
#include "replay/ReplayFrameQueue.h"

#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

bool drawsAccepted = true, uiComplete = true, allocationFailure = false;
namespace rendering::detail {
extern "C" bool asobmashow_bgfx_frame_draws_accepted() { return drawsAccepted; }
}
void require(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
struct Target {
  uint32_t frame = 0;
  std::stop_source *cancelOnAdvance = nullptr;
  int blits = 0, begun = 0;
  std::vector<size_t> reads;
  size_t textureCount() const { return 2; }
  bool waitForForeground(std::stop_token stop) { return !stop.stop_requested(); }
  void beginFrame() { ++begun; }
  bool frameComplete() const { return uiComplete; }
  uint32_t advance() {
    if (cancelOnAdvance) cancelOnAdvance->request_stop();
    return ++frame;
  }
  void blit(size_t) { ++blits; }
  uint32_t read(size_t texture, uint8_t *) {
    reads.push_back(texture);
    return frame + 3;
  }
};
struct Encoder {
  int acquired = 0, released = 0;
  bool reject = false;
  std::vector<size_t> submitted;
  int acquireFrameBuffer(std::string &) { return acquired++; }
  void releaseFrameBuffer(size_t) { ++released; }
  uint8_t *frameData(size_t) { return nullptr; }
  bool submitFrame(size_t buffer, size_t index, long long time, std::string &) {
    require(buffer == index && time == 10 * index, "frame identity changed");
    if (reject) return false;
    submitted.push_back(index);
    return true;
  }
};
void testFrame(bool complete) {
  Target target;
  Encoder encoder;
  std::string error;
  replay_video_export::ReplayFrameQueue queue(target, encoder, {});
  const bool accepted = queue.render(0, 0, [&] {
    if (allocationFailure) rendering::rejectFrameSubmission();
    return complete;
  }, error);
  require(target.begun == 1 && encoder.acquired == 1, "frame did not start");
  if (complete && drawsAccepted && uiComplete && !allocationFailure) {
    require(accepted && target.blits == 1 && target.reads.size() == 1,
            "complete frame was not queued exactly once");
    require(encoder.released == 0 && encoder.submitted.empty(),
            "queued readback storage recycled early");
    require(queue.drain(error) && encoder.submitted.size() == 1 && target.frame == 5,
            "frame must reach its fence before submission");
  } else {
    require(!accepted && target.blits == 0 && target.reads.empty(),
            "failed render was accepted for readback/encoding");
    require(encoder.released == 1, "rejected frame retained its encoder buffer");
  }
}

void testReadbackLifetime() {
  for (int scenario = 0; scenario < 4; ++scenario) {
    Target target;
    target.frame = UINT32_MAX - 3;
    Encoder encoder;
    std::stop_source stop;
    std::string error;
    {
      replay_video_export::ReplayFrameQueue queue(target, encoder, stop.get_token());
      const auto draw = [] { return true; };
      require(queue.render(0, 0, draw, error) && queue.render(1, 10, draw, error),
              "two readbacks should fit");
      require(encoder.submitted.empty(), "wrapped completion frame appeared ready early");
      if (scenario == 0) {
        require(queue.render(2, 20, draw, error), "full queue failed to recycle");
        require(target.reads == std::vector<size_t>{0, 1, 0}, "wrong texture reused");
        require(queue.drain(error) && encoder.submitted == std::vector<size_t>{0, 1, 2},
                "readbacks must submit in order");
      } else if (scenario == 1) {
        stop.request_stop();
        require(!queue.render(2, 20, draw, error) && encoder.acquired == 2,
                "cancellation acquired another buffer");
      } else if (scenario == 2) {
        encoder.reject = true;
        require(!queue.drain(error), "encoder failure was ignored");
      } else {
        target.cancelOnAdvance = &stop;
        require(!queue.drain(error) && error == "Replay export cancelled",
                "cancellation during a fence wait must prevent submission");
      }
    }
    if (scenario != 0) {
      require(encoder.submitted.empty() && target.frame == 2,
              "teardown must retire all borrowed buffers without further submissions");
    }
  }
}

struct PreparedGameplayBgaFrame {};
int failureStage = 0, stage = 0, liveLeases = 0;
bool videoPending = false, invalidFrame = false;
int pendingPolls = 0, readinessPolls = 0, waitCalls = 0;
std::chrono::steady_clock::time_point testTime{};
std::stop_source *cancelDuringWait = nullptr;
auto testNow() { return testTime; }
void testSleepFor(std::chrono::milliseconds duration) {
  require(stage == 0, "pending video must not emit fullscreen draws");
  testTime += duration;
  ++waitCalls;
  if (cancelDuringWait) cancelDuringWait->request_stop();
}
void resetReadiness(int pending = 0) {
  videoPending = pending != 0; invalidFrame = false;
  pendingPolls = pending; readinessPolls = waitCalls = 0;
  testTime = {}; cancelDuringWait = nullptr;
  failureStage = stage = 0; liveLeases = 1;
}
struct Jukebox {
  enum class FullscreenVideoReadiness { Ready, Pending, InvalidFrame };
  FullscreenVideoReadiness updateFullscreenVideoReadiness(const PreparedGameplayBgaFrame &) {
    ++readinessPolls;
    if (invalidFrame) return FullscreenVideoReadiness::InvalidFrame;
    if (pendingPolls-- > 0) return FullscreenVideoReadiness::Pending;
    videoPending = false;
    return FullscreenVideoReadiness::Ready;
  }
  void finalizePrepared(const PreparedGameplayBgaFrame &) { --liveLeases; }
  bool submitFullscreenComplete(const PreparedGameplayBgaFrame &frame) {
    finalizePrepared(frame);
    return !videoPending && ++stage != failureStage;
  }
};
namespace rendering {
struct BlurPass {
  bool prepareOutput() { return ++stage != failureStage; }
  bool executeComplete() { return ++stage != failureStage; }
  bool drawOutput(float brightness) {
    require(brightness == 0.5f, "export brightness changed");
    return ++stage != failureStage;
  }
};
}
'''
helper_start = source.index('bool submitReplayFullscreenBga(')
helper_end = source.index('\nbool waitForReplayExportForeground(', helper_start)
fixture += source[helper_start:helper_end].replace(
    'std::chrono::steady_clock::now()', 'testNow()').replace(
    'std::this_thread::sleep_for', 'testSleepFor')
fixture += r'''
void testFullscreenInitialVideoFrame() {
  resetReadiness(2);
  Jukebox jukebox; rendering::BlurPass blur; std::string error;
  require(submitReplayFullscreenBga(jukebox, blur, {}, 0.5f, {}, error),
          "export must wait for an initially pending video instead of aborting composition");
  require(liveLeases == 0 && readinessPolls == 3 && waitCalls == 2,
          "ready video must retry without consuming or re-preparing its lease");
}
void testFullscreenVideoWaitFailures() {
  for (int scenario = 0; scenario < 4; ++scenario) {
    resetReadiness(10000);
    std::stop_source stop;
    if (scenario == 0) stop.request_stop();
    if (scenario == 1) cancelDuringWait = &stop;
    if (scenario == 3) invalidFrame = true;
    Jukebox jukebox; rendering::BlurPass blur; std::string error;
    require(!submitReplayFullscreenBga(jukebox, blur, {}, 0.5f, stop.get_token(), error),
            "cancellation, timeout and invalid frames must abort export");
    require(liveLeases == 0 && stage == 0, "wait failure must release once before rendering");
    if (scenario < 2) {
      require(error == "Replay export cancelled" && waitCalls == scenario,
              "cancellation must stop before polling or after the first wait");
    } else if (scenario == 2) {
      require(error.find("timed out") != std::string::npos &&
                  testTime.time_since_epoch() == std::chrono::seconds(5),
              "missing video must have one bounded deadline");
    } else {
      require(waitCalls == 0 && error.find("no longer valid") != std::string::npos,
              "invalid lease must fail immediately, without retrying submission");
    }
  }
  resetReadiness();
}
void testFullscreenFailureStages() {
  for (failureStage = 0; failureStage <= 4; ++failureStage) {
    stage = 0; liveLeases = 1;
    Jukebox jukebox; rendering::BlurPass blur;
    std::string error;
    const bool complete = submitReplayFullscreenBga(jukebox, blur, {}, 0.5f, {}, error);
    require(complete == (failureStage == 0), "fullscreen failure was ignored");
    require(stage == (failureStage == 0 ? 4 : failureStage), "fullscreen work continued after failure");
    require(liveLeases == 0, "fullscreen failure leaked or double-released the prepared lease");
    require(complete || !error.empty(), "fullscreen failure omitted its diagnostic");
  }
}
'''
fixture += r'''
int main() {
  testFullscreenInitialVideoFrame();
  testFullscreenVideoWaitFailures();
  testFullscreenFailureStages();
  testFrame(false);
  drawsAccepted = false;
  testFrame(true);
  drawsAccepted = true;
  uiComplete = false;
  testFrame(true);
  uiComplete = true;
  allocationFailure = true;
  testFrame(true);
  allocationFailure = false;
  testFrame(true);
  testReadbackLifetime();
}
'''
compiler = FixtureCompiler.from_environment()
with tempfile.TemporaryDirectory(prefix='replay-export-completion-') as directory:
    cpp = Path(directory) / 'completion.cpp'
    binary = Path(directory) / ('completion' + compiler.executable_suffix)
    cpp.write_text(fixture)
    try:
        compiler.build([cpp], binary, directory, includes=[root / 'src'])
    except subprocess.CalledProcessError as error:
        print(error.stderr)
        raise
    subprocess.run([str(binary)], check=True)
print('Replay export frame completion gates passed')
