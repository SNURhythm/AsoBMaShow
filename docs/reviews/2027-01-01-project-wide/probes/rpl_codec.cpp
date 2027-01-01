// Only use the synthetic document factory and JSON conversion helpers.
#ifndef ASOBMASHOW_SOURCE_DIR
#define ASOBMASHOW_SOURCE_DIR "."
#endif
#define main replay_codec_tests_main
#include "tests/beatoraja_replay_codec_tests.cpp"
#undef main

int main() {
  auto source = chartDocument();
  replay::BeatorajaReplayCodec codec;
  std::string error;
  const auto encoded = codec.encodeChart(source, 1000, error);
  if (!encoded) throw std::runtime_error(error);
  const auto base = outerJson(*encoded);
  for (const auto &path : {"/schemaVersion","/stageIndex","/stageCount","/input/0/lane","/setup/longNoteMode","/setup/player1/laneShufflePattern/0"}) {
    auto doc = base;
    auto &v = doc["asobmashow"][Json::json_pointer(path)];
    v = v.get<int>() + 0.5;
    const auto decoded = codec.decode(encodeJson(doc), context(source));
    std::cout << path << "=" << v << " accepted=" << bool(decoded.chart)
              << " unchanged=" << (decoded.chart==std::optional(source)) << " " << decoded.diagnostic << '\n';
  }
  auto doc = base;
  doc["asobmashow"]["schemaVersion"] = 4294967296LL + doc["asobmashow"]["schemaVersion"].get<int>();
  auto decoded = codec.decode(encodeJson(doc), context(source));
  std::cout << "oversize wire version accepted as current=" << bool(decoded.chart && !decoded.stockOnly) << '\n';
  return failures ? 1 : 0;
}
