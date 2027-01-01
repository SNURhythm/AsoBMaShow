// Exercise only the native payload builder and link extractor.
// The translation endpoint and localized strings are replaced with local stubs.
#include "library/ReadmeTranslation.h"
#include "library/DocumentLinks.h"
#include <array>
#include <chrono>
#include <cstdio>

namespace i18n {
const char *tr(const char *key) { return key; }
}

static std::size_t payloadBytes;
extern "C" bool ReadmeAppleTranslationSupported() { return true; }
extern "C" bool ReadmeAppleTranslationQualitySupported() { return true; }
extern "C" void ReadmeAppleTranslationStop(std::uint64_t) {}
extern "C" void ReadmeAppleTranslate(std::uint64_t, const char *json, const char *,
                                    void (*)(std::uint64_t, int, const char *)) {
  payloadBytes = std::string_view(json).size();
}

template<class F> static double median(F &&operation) {
  std::array<double, 5> samples;
  operation();
  for (auto &elapsed : samples) {
    const auto start = std::chrono::steady_clock::now();
    operation();
    elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  }
  std::sort(samples.begin(), samples.end());
  return samples[2];
}

int main() {
  for (const std::string text : {"www.", "www...", "mailto:www.example.org"}) {
    for (const auto &link : document_links::find(text))
      std::printf("text=%s link=%s\n", text.c_str(), link.url.c_str());
  }
  std::string sample;
  for (int i = 0; i < 16384; ++i) sample += "read https://example.org/ ";
  for (const auto &text : {std::string(sample.size(), 'a'), sample}) {
    const auto parts = readme_translation::standardParts(text).size();
    for (bool fidelity : {false, true}) {
      const auto ms = median([&] {
        readme_translation::start(1, text, "ko", "en", fidelity);
      });
      std::printf("input=%zu parts=%zu high=%d payload=%zu median_ms=%.3f\n",
                  text.size(), parts, fidelity, payloadBytes, ms);
    }
  }
  for (int count : {4096, 8192, 16384, 32768}) {
    const std::string text = "https://example.org/" + std::string(count, ')');
    std::size_t size = 0;
    const auto ms = median([&] {
      const auto links = document_links::find(text);
      size = links.at(0).url.size();
    });
    std::printf("closers=%d preserved=%zu median_ms=%.3f\n", count, size, ms);
  }
}
