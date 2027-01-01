// Access the exporter-local WAV assembly helper while linking the original app.
#define ReplayVideoExporter ProbeReplayVideoExporter
#include "src/ReplayVideoExporter.cpp"
#undef ReplayVideoExporter
#include <iostream>

int main(int, char **) {
  // Two seconds of synthetic PCM with a single impulse in the final half second.
  using namespace std::filesystem;
  const auto root = current_path() / "synthetic-replay";
  if (!create_directory(root)) return 1;
  const auto stagePath = root / "stage.wav";
  SF_INFO format{};
  format.samplerate = kExportSampleRate;
  format.channels = kExportChannels;
  format.format = SF_FORMAT_WAV | SF_FORMAT_PCM_16;
  auto file = asobmashow::audio::openSoundFileHandle(stagePath, SFM_WRITE, format);
  const auto frames = 2 * kExportSampleRate;
  std::vector<short> samples(frames * kExportChannels);
  samples[3 * kExportSampleRate * kExportChannels / 2] = 10101;
  if (!file || sf_writef_short(file.get(), samples.data(), frames) != frames) return 2;
  file.reset();
  for (long long content : {1'000'000LL, 2'000'000LL}) {
    const auto output = root / (std::to_string(content)+".wav");
    // Last stage played for one second without a result screen, then one second of tail.
    const auto mixed = writeCourseReplayAudioTrack(
        {{.wavPath=stagePath,.durationMicros=2'000'000,.contentDurationMicros=content}},
        output, nullptr, {});
    if (!mixed.success) throw std::runtime_error(mixed.message);
    SF_INFO read{};
    auto reader = asobmashow::audio::openSoundFileHandle(output, SFM_READ, read);
    if (!reader || sf_readf_short(reader.get(),samples.data(),frames)!=frames) return 3;
    std::cout << "content_us=" << content << " mixed_us=" << mixed.durationMicros
              << " peak=" << *std::max_element(samples.begin(),samples.end()) << '\n';
  }
  std::cout << "sanitized=" << sanitizeFileNamePart("곡명") << "," << sanitizeFileNamePart("曲名") << '\n';
  const auto folder=root/"replay_20010101_010101_tmp";
  if (!create_directory(folder)) return 4;
  {std::ofstream prior(folder/"prior.txt"); prior << "synthetic"; }
  if (ensureReplayExportDirectoryError(folder,"mkdir")) return 5;
  removeReplayExportWorkDirectory(folder);
  std::cout << "prior after cleanup=" << exists(folder/"prior.txt") << '\n';
}
