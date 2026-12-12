#include "audio/AudioMix.h"
#include "audio/PcmResampler.h"
#include "audio/TimeStretch.h"

#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void require(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
void checkSamples() {
  for (const auto rates : {std::pair{48000, 44100}, std::pair{22050, 44100},
                           std::pair{44100, 44100}}) {
    const audio::pcm_resampling::Ratio ratio(rates.first, rates.second);
    audio::pcm_resampling::Cursor advancing(ratio, 100000);
    for (std::uint64_t output = 0; output < 60123; ++output) advancing.advance();
    audio::pcm_resampling::Cursor seeking(ratio, 100000);
    seeking.seek(60123);
    require(seeking.left() == advancing.left() && seeking.right() == advancing.right() &&
                seeking.interpolate(-12345, 30211) == advancing.interpolate(-12345, 30211),
            "highlight seek must preserve exact resampler phase without prefix traversal");
  }
  // At frame 1 the source position is 147/160: -73 + 80*147/160 = +0.5.
  // Opposite stereo channels must round both exact ties away from zero.
  const std::vector<short> ties{-73, 73, 7, -7};
  require(audio::ResamplePcm(ties, 2, 44100, 48000) ==
              std::vector<short>{-73, 73, 1, -1, 7, -7},
          "fractional-rate half samples must round away from zero");
  require(audio::ResamplePcm(std::vector<short>{-32768, 32767}, 1, 1, 2) ==
              std::vector<short>{-32768, -1, 32767, 32767},
          "interpolation must preserve signed endpoints and clamp the final frame");
  require(audio::ResamplePcm(std::vector<short>{0, 100, 200, 300, 400}, 1, 3, 2) ==
              std::vector<short>{0, 150, 300, 400},
          "downsampling must advance whole frames and retain the final interval");
  // Independently calculated with exact fractions across several phase carries.
  const std::vector<short> changing{-32768, 32767, -12345, 23456, -1, 0, 1, 32000,
                                    -32000, 123, 456, -789, 8192, -16384, 30000, -30000};
  require(audio::ResamplePcm(changing, 1, 44100, 48000) ==
              std::vector<short>{-32768, 27442, -5014, 14730, 7623, 0, 1, 13801,
                                 9600, -23367, 185, 324, -564, 7687, -13005, 19854,
                                 -12000, -30000},
          "fractional phase carry must preserve the authored waveform");
  require(audio::ResamplePcm(std::vector<short>{-2, 2}, 1, 1, 3) ==
              std::vector<short>{-2, -1, 1, 2, 2, 2},
          "odd denominators must round signed interior samples symmetrically");
  const int maximumRate = std::numeric_limits<int>::max();
  require(audio::ResamplePcm(std::vector<short>{-32768, 32767}, 1,
                            maximumRate - 1, maximumRate) ==
              std::vector<short>{-32768, 32767, 32767},
          "large rate numerators must not overflow signed sample arithmetic");
  require(audio::ResamplePcm(std::vector<short>{123, -456}, 1, maximumRate, 1) ==
              std::vector<short>{123},
          "a large whole-frame step must not advance beyond the source");
}
void checkTimeStretch() {
  constexpr int rate = 48000;
  constexpr double phase = 440.0 * 2.0 * std::numbers::pi / rate;
  std::vector<short> pcm(rate);
  for (std::size_t i = 0; i < pcm.size(); ++i)
    pcm[i] = static_cast<short>(20000 * std::cos(phase * i));
  const auto read = [&](std::size_t frame) { return pcm.at(frame); };
  for (const int percent : {50, 75, 135, 200}) {
    const auto step = audio::frame_timing::increment(percent);
    const auto frames = audio::frame_timing::outputFrames(rate, percent);
    audio::time_stretch::Cursor cursor;
    double coherent = 0, energy = 0;
    for (std::uint64_t i = 0; i < frames; ++i) {
      const auto blend = cursor.at(i * step, step, pcm.size(), rate, read);
      const auto sample = (read(blend.first) +
          (read(blend.second) - read(blend.first)) * blend.weight) / 20000.0;
      require(i != 0 || sample == 1.0, "time stretching must not delay keysounds");
      coherent += sample * std::cos(phase * i);
      energy += sample * sample;
      if ((i + 1) % 192 == 0) {
        require(energy / 192 > 0.25, "4 ms windows must keep energy through phase anchors");
        energy = 0;
      }
      if (i % 4001 == 17) {
        audio::time_stretch::Cursor seek;
        const auto other = seek.at(i * step, step, pcm.size(), rate, read);
        require(other.first == blend.first && other.second == blend.second &&
                    other.weight == blend.weight,
                "seeking into a grain must recover the continuous overlap and phase");
      }
    }
    require(2 * coherent / frames > 0.90,
            "stretched audio must retain the original 440 Hz tone");
  }

  // At double speed, a hit between grains can disappear in the skipped audio.
  std::fill(pcm.begin(), pcm.end(), 0);
  for (int i = 0; i < 15 * 48; ++i)
    pcm[30 * 48 + i] = static_cast<short>(20000 * std::cos(phase * i) * std::exp(-i / 240.0));
  audio::time_stretch::Cursor cursor;
  const auto step = audio::frame_timing::increment(200);
  float peak = 0;
  for (int i = 0; i < 24 * 48; ++i) {
    const auto blend = cursor.at(i * step, step, pcm.size(), rate, read);
    const auto sample = read(blend.first) +
        (read(blend.second) - read(blend.first)) * blend.weight;
    require(i >= 7 * 48 || sample == 0, "a delayed attack cannot start at the trigger");
    peak = std::max(peak, std::abs(sample));
  }
  require(peak > 12000, "a 30 ms drum onset must survive double speed near 15 ms");

  for (const int percent : {50, 95, 105, 200}) {
    const auto increment = audio::frame_timing::increment(percent);
    for (unsigned n = 1; n <= 32; ++n) {
      pcm.resize(n, 1234);
      const auto frames = audio::frame_timing::outputFrames(n, percent);
      for (std::uint64_t i = 0; i < frames; ++i) {
        const auto blend = cursor.at(i * increment, increment, n, rate, read);
        require(blend.first < n && blend.second < n, "keep tiny keysounds in bounds");
      }
    }
  }
}

void benchmark(double budgetMilliseconds) {
  std::vector<short> input(44100 * 2 * 10);
  for (std::size_t i = 0; i < input.size(); ++i)
    input[i] = static_cast<short>(static_cast<int>((i * 17) % 65536) - 32768);
  const auto start = std::chrono::steady_clock::now();
  const auto output = audio::ResamplePcm(input, 2, 44100, 48000);
  const double milliseconds = std::chrono::duration<double, std::milli>(
      std::chrono::steady_clock::now() - start).count();
  require(output.size() == 960000, "benchmark output length changed");
  std::cout << "Resample 10 s stereo 44.1 -> 48 kHz: " << milliseconds << " ms\n";
  require(milliseconds <= budgetMilliseconds, "device resampling budget exceeded");
}
}

int main(int argc, char **argv) {
  try {
    // Explicit device probe only; ordinary CTest has no wall-clock gate.
    if (argc > 1 && std::string(argv[1]) == "--benchmark") {
      benchmark(argc > 2 ? std::stod(argv[2]) : std::numeric_limits<double>::max());
    } else {
      checkSamples();
      checkTimeStretch();
    }
    return 0;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
