#include "support/FixtureCheck.h"
#include "library/ReadmeTranslation.h"
#include "library/DocumentLinks.h"
#include <cassert>
#include <string>
int main() {
  using namespace readme_translation;
  for (const auto *invalid : {"www.", "www...", "www./path", "www..example.org",
                              "mailto:www.example.org", "custom:https://example.org"})
    CHECK_FIXTURE(document_links::find(invalid).empty());
  const auto valid = document_links::find(
      "한글（WWW.example.org/음악）。 [https://[::1]/a_(b)] https://a.test/{c[d]}]}");
  CHECK_FIXTURE(valid.size() == 3 && valid[0].url == "https://WWW.example.org/음악" &&
                valid[1].url == "https://[::1]/a_(b)" && valid[2].url == "https://a.test/{c[d]}");
  const auto longTail = document_links::find("https://example.org/" + std::string(65536, ')'));
  CHECK_FIXTURE(longTail.size() == 1 && longTail[0].url == "https://example.org/");
  const std::string linked = "Read this: https://example.com/a?q=1&x=2\n다음 www.example.org/path.\n";
  const auto parts = standardParts(linked);
  std::string restored;
  int urls = 0;
  for (const auto &part : parts) {
    restored += part.text;
    if (part.text.find("https://") != std::string::npos || part.text.find("www.") != std::string::npos) {
      assert(!part.translate);
      ++urls;
    }
    if (part.translate) assert(!part.text.empty() && part.text.front() != ' ' && part.text.back() != ' ');
  }
  assert(restored == linked && urls == 2);
  const auto whole = standardParts("Whole document\nwith no URL.\n");
  assert(whole.size() == 1 && whole[0].translate && whole[0].text == "Whole document\nwith no URL.\n");
  const auto onlyUrl = standardParts("https://example.com/한글?q=1#part");
  assert(onlyUrl.size() == 1 && !onlyUrl[0].translate && onlyUrl[0].text == "https://example.com/한글?q=1#part");
  CHECK_FIXTURE(standardTranslationUnits("일반 문서🙂").empty());
  const auto lengths = standardTranslationUnits("한🙂  https://example.com/a\n文");
  CHECK_FIXTURE(lengths == std::vector<int>({3, -24, 1}));
  CHECK_FIXTURE(standardTranslationUnits("https://example.com/🙂") == std::vector<int>({-22}));
  std::string many;
  for (int i = 0; i < 16384; ++i) many += "read https://example.org/ ";
  const auto compact = standardTranslationUnits(many);
  std::size_t total = 0, encodedBytes = 1;
  for (int units : compact) {
    total += static_cast<std::size_t>(std::abs(units));
    encodedBytes += std::to_string(units).size() + 1;
  }
  CHECK_FIXTURE(total == many.size() && compact.size() == 32768 && encodedBytes < many.size() / 4);
  Request first;
  const auto old = first.begin();
  first.cancel();
  deliver(old, State::Complete, "stale");
  CHECK_FIXTURE(!first.take());
  const auto current = first.begin();
  deliver(old, State::Complete, "still stale");
  CHECK_FIXTURE(!first.take());
  deliver(current, State::Working, "");
  const auto working = first.take();
  assert(working && working->state == State::Working);
  deliver(current, State::Complete, "translated");
  const auto complete = first.take();
  assert(complete && complete->text == "translated");
  deliver(current, State::Failed, "late duplicate");
  CHECK_FIXTURE(!first.take());
  const auto oversized = first.begin();
  deliver(oversized, State::Complete, std::string(maximumOutputBytes + 1, 'x'));
  auto rejected = first.take();
  assert(rejected && rejected->state == State::Failed && rejected->text.empty());
}
