#include "audio/NativeMusicPlayer.h"
#include "AndroidNatives.h"
#include "ArchiveFile.h"

#include <cassert>
#include <future>

namespace {
int materializations = 0, fullQueues = 0, cursorUpdates = 0;
AndroidNativeMusicMetadata visible;
AndroidNativeMusicQueue queue;
std::promise<void> entered, release;
}

std::optional<std::filesystem::path> archive_file::materializeFile(
    const std::filesystem::path &source, std::string *, const std::atomic_bool *) {
  ++materializations;
  return source.filename();
}

bool LoadAndroidNativeMusicFile(const std::string &path, const AndroidNativeMusicMetadata &metadata,
                               std::string &) {
  if (path == "second") {
    entered.set_value();
    release.get_future().wait();
  }
  visible = metadata;
  return true;
}
bool LoadAndroidNativeMusicStream(std::shared_ptr<music_stream::Source>,
                                 const AndroidNativeMusicMetadata &metadata,
                                 std::string &error) {
  return LoadAndroidNativeMusicFile("stream", metadata, error);
}
bool UpdateAndroidNativeMusicMetadata(const AndroidNativeMusicMetadata &metadata, std::string &) {
  visible = metadata;
  return true;
}
bool UpdateAndroidNativeMusicQueue(const AndroidNativeMusicQueue &value, std::string &) {
  ++fullQueues;
  queue = value;
  return true;
}
bool UpdateAndroidNativeMusicQueuePosition(int index, std::string &) {
  ++cursorUpdates;
  queue.currentIndex = index;
  return true;
}
bool ApplyAndroidNativeMusicIntent(std::string &) { return true; }
bool PlayAndroidNativeMusic(std::string &) { return true; }
bool PauseAndroidNativeMusic(std::string &) { return true; }
bool StopAndroidNativeMusic(std::string &) { return true; }
bool UnloadAndroidNativeMusic(std::string &) { return true; }
bool SeekAndroidNativeMusic(long long, std::string &) { return true; }
bool SetAndroidNativeMusicPlaybackRate(int, bool, std::string &) { return true; }
AndroidNativeMusicState GetAndroidNativeMusicState() { return {}; }

int main() {
  using namespace native_music_player;
  std::string error;
  constexpr MetadataVisibility hidden{false, false, false};
  assert(SetMetadataVisibility(hidden, error));
  assert(Load("first", {.title = "A", .artist = "Band", .artworkPath = "archive/a.png"}, error));
  assert(materializations == 0 && visible.artworkPath.empty());
  assert(SetMetadataVisibility({}, error));
  assert(visible.artworkPath == "a.png" && materializations == 1);
  assert(SetMetadataVisibility({false, false, true}, error));
  assert(SetMetadataVisibility({}, error));
  assert(materializations == 1);
  assert(SetQueueMetadata({.items = {{{.title = "A"}, 1}, {{.title = "A"}, 2}}}, error));
  for (int i = 0; i < 100; ++i) assert(SetQueuePosition(i % 2, error));
  assert(fullQueues == 1 && cursorUpdates == 100 && queue.currentIndex == 1);
  assert(queue.items[1].itemId == 2);

  auto loading = std::async(std::launch::async, [] {
    std::string error;
    return Load("second", {.title = "B", .artist = "Singer", .artworkPath = "archive/b.png"}, error);
  });
  entered.get_future().wait();
  auto hide = std::async(std::launch::async, [hidden] {
    std::string error;
    return SetMetadataVisibility(hidden, error);
  });
  release.set_value();
  assert(loading.get() && hide.get());
  assert(visible.title == "AsoBMaShow" && visible.artist.empty() && visible.artworkPath.empty());
  assert(queue.items[0].metadata.title == "AsoBMaShow");
  assert(SetMetadataVisibility({}, error));
  assert(visible.title == "B" && visible.artworkPath == "b.png" && materializations == 2);
  assert(queue.currentIndex == 1 && queue.items[1].metadata.title == "A");
  assert(Unload(error));
  assert(!SetQueuePosition(0, error));

  NotifyControlEvent(ControlEvent::Finished);
  NotifyControlEvent(ControlEvent::Next);
  const auto messages = DrainControlEvents();
  assert(messages.size() == 2 && IsCurrentControlMessage(messages[0]));
  InvalidateFinishedEvents();
  assert(!IsCurrentControlMessage(messages[0]) && IsCurrentControlMessage(messages[1]));
  SetControlEventsEnabled(false);
  SetControlEventsEnabled(true);
  assert(!IsCurrentControlMessage(messages[1]));
}
