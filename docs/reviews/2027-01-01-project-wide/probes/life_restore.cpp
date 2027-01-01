// A two-row library. The manager and loader are real. The scene-side list of
// directories and the selected ID mirror MusicSelectScene's restoration state.
#include "music_select/MusicSelectBarManager.h"
#include "music_select/MusicSelectDirectoryLoader.h"

#include <chrono>
#include <cstdio>
#include <optional>
#include <semaphore>
#include <vector>

int main() {
  using namespace std::chrono_literals;
  MusicSelectBar folder{.id={"folder"}, .kind=skin::MusicSelectBarKind::Folder,
                        .title="Folder", .selectable=true, .childrenLoaded=false};
  MusicSelectBar song{.id={"song"}, .kind=skin::MusicSelectBarKind::Song,
                      .title="Song", .selectable=true};
  song.chart.emplace();
  song.chart->meta.BmsPath = "song.bms";
  MusicSelectProjection root;
  root.root.push_back(folder.id);
  root.bars.push_back(folder);
  for (bool clearIntent : {true, false}) {
    MusicSelectBarManager bars(root);
    if (!bars.installChildren(folder.id, {song}) || !bars.open(folder.id) ||
        !bars.select(song.id)) return 1;
    const auto previous = bars.readView();
    auto restoreDirectories = previous.directory;
    std::optional<MusicSelectBarId> restore = previous.rowAt(previous.selectedIndex).id;
    bars.refresh(root);
    if (!bars.select(folder.id)) return 2;
    const auto refreshed = bars.readView();
    const bool hasChart = refreshed.rowAt(refreshed.selectedIndex).chart.has_value();
    std::binary_semaphore entered(0), finish(0);
    MusicSelectDirectoryLoader loader;
    loader.request(folder.id, [&](std::stop_token) {
      entered.release();
      finish.acquire();
      return MusicSelectDirectoryLoader::Content{{song}};
    });
    if (!entered.try_acquire_for(5s)) {
      finish.release();
      return 3;
    }
    loader.cancel();
    finish.release();
    if (clearIntent) {
      restoreDirectories.clear();
      restore.reset();
    }
    if (!restoreDirectories.empty()) {
      if (!bars.installChildren(folder.id, {song}) || !bars.open(folder.id) ||
          !bars.select(*restore)) return 4;
    }
    const auto result = bars.readView();
    std::printf("folderHasChart=%d clearIntent=%d depth=%zu selected=%s\n",
                hasChart, clearIntent, result.directory.size(),
                result.rowAt(result.selectedIndex).id.value.c_str());
  }
}
