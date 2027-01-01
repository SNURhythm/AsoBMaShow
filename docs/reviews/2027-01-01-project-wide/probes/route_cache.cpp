// Build only DecodedAssetCache's Android descriptor branch on the Mac.
// Hardware, user folders, and the Android framework are not used.
#include "targets.h"
#include "ArchiveSourceIdentity.h"
#include "audio/decoder.h"
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <unistd.h>
#undef TARGET_OS_ANDROID
#define TARGET_OS_ANDROID 1
#ifdef __APPLE__
#define st_mtim st_mtimespec
#define st_ctim st_ctimespec
#endif
#define DecodedAssetCache FixtureCache
#include "audio/DecodedAssetCache.cpp"
#undef DecodedAssetCache
#ifdef __APPLE__
#undef st_mtim
#undef st_ctim
#endif

namespace {
std::vector<unsigned char> encoded;
bool viaPipe = false;
int opens = 0;
}
bool IsAndroidTreePath(const std::filesystem::path &) { return true; }
std::optional<int> OpenAndroidTreeFileDescriptor(const std::filesystem::path &path,
                                                  std::string &) {
  ++opens;
  if (!viaPipe) return open(path.c_str(), O_RDONLY);
  int fd[2];
  if (pipe(fd)) throw std::runtime_error("pipe");
  if (write(fd[1], encoded.data(), encoded.size()) != static_cast<ssize_t>(encoded.size()))
    throw std::runtime_error("short fixture write");
  close(fd[1]);
  return fd[0];
}

int main() {
  const auto path = std::filesystem::absolute("sample.wav");
  SF_INFO info{};
  info.channels = 1;
  info.samplerate = 44100;
  info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
  short pcm[32] = {1234, -5678};
  auto file = sf_open(path.c_str(), SFM_WRITE, &info);
  if (!file || sf_write_short(file, pcm, 32) != 32 || sf_close(file) != 0) return 1;
  std::ifstream input(path, std::ios::binary);
  encoded.assign(std::istreambuf_iterator<char>(input), {});
  std::atomic_bool cancel = false;
  viaPipe = true;
  std::string error;
  const int pipeFd = *OpenAndroidTreeFileDescriptor(path, error);
  std::vector<unsigned char> fromPipe(1000);
  const auto n = read(pipeFd, fromPipe.data(), fromPipe.size());
  close(pipeFd);
  if (n <= 0) return 2;
  fromPipe.resize(n);
  if (fromPipe != encoded) return 3;
  std::vector<short> decoded;
  info = {};
  if (!decodeAudioBytesToPCMBounded(path.string(), fromPipe, decoded, info, cancel, 1000))
    return 4;
  std::cout << "pipeBytes=" << n << " directSamples=" << decoded.size() << '\n';
  for (bool pipe : {false, true}) {
    viaPipe = pipe;
    opens = 0;
    audio::FixtureCache cache;
    const auto sound = cache.Load(path, cancel, {}, &error);
    std::cout << "pipe=" << pipe << " sound=" << bool(sound)
              << " identityOpens=" << opens << " decoderOpens="
              << cache.GetStatistics().decoderOpens << " error=[" << error << "]\n";
  }
}
