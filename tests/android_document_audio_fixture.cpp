#if !defined(_WIN32)
// Exercise the provider branch with desktop file descriptors. The regular
// DecodedAssetCache in the rest of the suite still uses the desktop backend.
#include "targets.h"
#include "ArchiveSourceIdentity.h"
#include "audio/decoder.h"
#include <fcntl.h>
#include <fstream>
#include <unistd.h>

#undef TARGET_OS_ANDROID
#define TARGET_OS_ANDROID 1
#ifdef __APPLE__
#define st_mtim st_mtimespec
#define st_ctim st_ctimespec
#endif
#define DecodedAssetCache DocumentAudioCache
#define IsAndroidTreePath IsDocumentAudioFixture
#define OpenAndroidTreeFileDescriptor OpenDocumentAudioFixture
#include "audio/DecodedAssetCache.cpp"
#undef OpenAndroidTreeFileDescriptor
#undef IsAndroidTreePath
#undef DecodedAssetCache
#ifdef __APPLE__
#undef st_mtim
#undef st_ctim
#endif

namespace {
enum class Source { Regular, Pipe, Replaced };
Source source = Source::Regular;
int opens = 0;
std::vector<unsigned char> encoded;

void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}
}

bool IsDocumentAudioFixture(const std::filesystem::path &) { return true; }

std::optional<int> OpenDocumentAudioFixture(const std::filesystem::path &path,
                                            std::string &) {
  ++opens;
  if (source == Source::Replaced && opens == 2)
    std::ofstream(path, std::ios::binary | std::ios::app).put('!');
  if (source != Source::Pipe) {
    const int fd = open(path.c_str(), O_RDONLY);
    require(fd >= 0, "open fixture file");
    return fd;
  }
  int fd[2];
  require(pipe(fd) == 0, "create fixture pipe");
  const auto sent = write(fd[1], encoded.data(), encoded.size());
  close(fd[1]);
  require(sent == static_cast<ssize_t>(encoded.size()), "write fixture pipe");
  return fd[0];
}

void testProviderAudioCache(const std::filesystem::path &path,
                            const std::vector<unsigned char> &bytes,
                            const std::vector<short> &expected) {
  encoded = bytes;
  std::atomic_bool cancel = false;
  std::string error;
  for (const auto mode : {Source::Regular, Source::Pipe, Source::Replaced}) {
    source = mode;
    opens = 0;
    audio::DocumentAudioCache cache;
    const auto first = cache.Load(path, cancel, {}, &error);
    if (mode == Source::Replaced) {
      require(!first && !cache.GetStatistics().retainedBytes &&
                  error.find("changed") != std::string::npos,
              "discard provider data changed between decode and publication");
      continue;
    }
    const auto second = cache.Load(path, cancel, {}, &error);
    const auto stats = cache.GetStatistics();
    require(first && second && *first->pcm.storage() == expected &&
                *second->pcm.storage() == expected && stats.archiveReads == 0,
            "decode provider bytes without routing them through an archive");
    if (mode == Source::Pipe) {
      require(first != second && opens == 2 && stats.decoderOpens == 2 && !stats.retainedBytes,
              "consume each provider pipe once without retaining unversioned bytes");
    } else {
      require(first == second && opens == 3 && stats.decoderOpens == 1,
              "reuse the first descriptor for decode and revalidate the regular file on hit");
    }
  }
}
#endif
