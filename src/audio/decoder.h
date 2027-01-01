#pragma once
#include <sndfile.h> // Include the sndfile library for handling audio files
#include <vector>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stop_token>
#include "../path.h"

// Preserve the historical floating-point decode conversion for both full
// gameplay buffers and the preview's native-rate cached PCM pages.
inline short audioSampleToPcm16(double sample) {
  // A floating-point WAV can contain NaNs. Clamping leaves them unordered,
  // and converting one to an integer is undefined. Silence only that sample.
  if (std::isnan(sample)) return 0;
  return static_cast<short>(std::clamp(sample, -1.0, 1.0) * 32767);
}

struct AudioDecodeLimits {
  std::size_t maximumEncodedBytes = std::numeric_limits<std::size_t>::max();
  std::size_t maximumPcmSamples = std::numeric_limits<std::size_t>::max();
  // Optional retained-output allowance. Apply its rate ratio to the native
  // decode limit after reading the header, before allocating PCM.
  std::size_t maximumOutputSamples = std::numeric_limits<std::size_t>::max();
  int outputSampleRate = 0;
};

bool decodeAudioToPCM(const path_t &filePath, std::vector<short> &buffer,
                      SF_INFO &fileInfo, std::atomic<bool> &isCancelled);
bool decodeAudioToPCMBounded(const path_t &filePath,
                             std::vector<short> &buffer, SF_INFO &fileInfo,
                             std::atomic<bool> &isCancelled,
                             AudioDecodeLimits limits,
                             std::stop_token stop = {});
#if !defined(_WIN32)
// Borrow the provider descriptor until the decode finishes. Regular files
// are decoded in place, while a pipe is consumed once with bounded reads.
bool decodeAudioDescriptorToPCMBounded(const path_t &displayPath, int descriptor,
                                       std::vector<short> &buffer, SF_INFO &fileInfo,
                                       std::atomic_bool &cancelled,
                                       AudioDecodeLimits limits, std::stop_token stop = {});
#endif
bool decodeAudioBytesToPCM(const path_t &displayPath,
                           const std::vector<unsigned char> &bytes,
                           std::vector<short> &buffer, SF_INFO &fileInfo,
                           std::atomic<bool> &isCancelled);
// Like decodeAudioBytesToPCM but limits actual decoded samples to
// maximumPcmSamples. Short files return their decoded prefix and actual frame
// count; an overstated header does not allocate or synthesize a silent tail.
bool decodeAudioBytesToPCMBounded(const path_t &displayPath,
                                  const std::vector<unsigned char> &bytes,
                                  std::vector<short> &buffer,
                                  SF_INFO &fileInfo,
                                  std::atomic<bool> &isCancelled,
                                  std::size_t maximumPcmSamples);
// Bundle-aware skin-sound decode for the music-select sound set. Reads the
// encoded bytes through SDL_IOFromFile with an explicit iOS/macOS bundle
// fallback, so bundled `assets/*.wav` default sounds load independently of the
// working directory. Decodes from memory with limits.maximumPcmSamples, and
// falls back to decodeAudioToPCMBounded for archive (virtual) paths and user
// files with absolute paths that the bundle lookup cannot see. Returns false
// when neither path yields decodable PCM within the limits or when |stop| is
// requested, so a stop-requested loadSkinSound cannot return audio.
bool decodeSkinSoundBundleAware(const path_t &displayPath,
                                std::vector<short> &buffer, SF_INFO &fileInfo,
                                std::atomic<bool> &isCancelled,
                                AudioDecodeLimits limits,
                                std::stop_token stop = {});
