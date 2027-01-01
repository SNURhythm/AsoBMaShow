// Exercise the same decision as EncodeAudio with fixed native format.
#include "storage/AudioTranscoder.h"
#include <sndfile.h>
#include <ctime>
#include <iostream>

int main() {
  using namespace storage_management;
  constexpr int n = 20000;
  const auto caps = ProbeStorageCodecs();
  for (const bool perFile : {true, false, false, true}) {
    int accepted = 0;
    const auto begin = std::clock();
    for (int i = 0; i < n; ++i) {
      const auto decide = [&](const StorageCodecCapabilities &snapshot) {
        return ChooseAudioEncoding(SF_FORMAT_WAV | SF_FORMAT_PCM_16, 44100, 2,
                                   AudioAction::LosslessFlac, snapshot).format;
      };
      if (perFile ? decide(ProbeStorageCodecs()) : decide(caps)) ++accepted;
    }
    const double elapsedMs = (std::clock() - begin) * 1000.0 / CLOCKS_PER_SEC;
    std::cout << "n=" << n << " perFile=" << perFile << " accepted=" << accepted
              << " cpuMs=" << elapsedMs << '\n';
  }
}
