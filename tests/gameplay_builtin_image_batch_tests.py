import pathlib
import re
import subprocess
import tempfile
import unittest

if __package__:
    from .support.fixture_compiler import FixtureCompiler
else:
    from support.fixture_compiler import FixtureCompiler


root = pathlib.Path(__file__).resolve().parents[1]
source = (root / "src/scene/play/GamePlayScene.cpp").read_text(encoding="utf-8")
fixture = r'''
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "archive/ChartImageBatch.h"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <set>
#include <stop_token>
#include <string>
#include <vector>
namespace skin {
struct SkinBuiltinImageBatch { int reference; std::vector<unsigned char> bytes; };
}
namespace archive_file {
namespace fs = std::filesystem;
std::size_t unboundedReads = 0;
std::size_t peakPayload = 0;
std::vector<std::size_t> limits;
std::vector<std::uint64_t> batchLimits;
std::vector<fs::path> targets;
std::size_t resolutions = 0;
bool splitVirtualPath(const fs::path &path, fs::path &archive, fs::path &inner) {
  const auto text = path.string();
  const auto split = text.find('#');
  if (split == std::string::npos) return false;
  archive = text.substr(0, split);
  inner = text.substr(split + 1);
  return true;
}
fs::path makeVirtualPath(const fs::path &archive, const fs::path &inner) {
  return archive.string() + "#" + inner.string();
}
std::size_t size(const fs::path &path) {
  return path.string().find("big") == std::string::npos ? 8 : 256;
}
bool readFileBounded(const fs::path &path, std::vector<unsigned char> &bytes,
                     std::size_t maximum, std::string *, std::stop_token stop) {
  limits.push_back(maximum);
  if (stop.stop_requested() || size(path) > maximum) return false;
  bytes.resize(size(path));
  peakPayload = std::max(peakPayload, bytes.size());
  return true;
}
bool resolveArchiveEntriesWithExtensions(const fs::path &archive,
    const std::vector<fs::path> &paths, const std::vector<std::string_view> &extensions,
    std::vector<std::optional<fs::path>> &resolved, std::string *, PauseCallback progress) {
  ++resolutions;
  assert(archive == "pack.zip" && extensions.empty());
  for (const auto &path : paths) {
    if (!progress()) return false;
    if (path == "missing") resolved.push_back(std::nullopt);
    else resolved.push_back(path == "SMALL" ? fs::path("small") : path);
  }
  return true;
}
bool readArchiveEntriesStreamingBounded(const fs::path &archive,
    const std::vector<fs::path> &paths, FileDataCallback emit, std::uint64_t maximum,
    std::string *, PauseCallback progress) {
  assert(archive == "pack.zip");
  batchLimits.push_back(maximum);
  targets = paths;
  if (maximum == std::numeric_limits<std::size_t>::max()) ++unboundedReads;
  for (const auto &path : paths) {
    // An over-limit or unreadable member stops streaming. Only unresolved
    // members should fall back to individual bounded reads.
    if (!progress() || path == "fallback" || size(path) > maximum) return false;
    peakPayload = std::max(peakPayload, size(path));
    if (!emit({path, std::vector<unsigned char>(size(path))})) return false;
  }
  return true;
}
}
int main() {
  const auto reader = CALLBACK;
  std::vector<skin::SkinBuiltinImageBatch> output;
  const std::map<int, std::filesystem::path> paths{
      {100, "pack.zip#big"}, {101, "pack.zip#small"}, {102, "plain-small"},
      {103, "plain-big"}, {104, "pack.zip#fallback"}};
  assert(reader(paths, output, 32, {}));
  assert(archive_file::unboundedReads == 0 && archive_file::peakPayload <= 32);
  assert(archive_file::batchLimits == std::vector<std::uint64_t>({32}));
  assert(output.size() == 3);
  std::set<int> references;
  for (const auto &item : output) {
    assert(item.bytes.size() == 8);
    references.insert(item.reference);
  }
  assert(references == std::set<int>({101, 102, 104}));
  assert(archive_file::limits.size() == 5);
  for (const auto limit : archive_file::limits) assert(limit == 32);
  output.clear();
  archive_file::limits.clear();
  assert(reader(paths, output, std::numeric_limits<std::size_t>::max(), {}));
  assert(output.size() == 5 && archive_file::unboundedReads == 1);
  assert(archive_file::limits.size() == 3); // Two plain files and the failed member.
  for (const auto limit : archive_file::limits)
    assert(limit == std::numeric_limits<std::size_t>::max());
  output.clear();
  archive_file::limits.clear();
  archive_file::batchLimits.clear();
  const std::map<int, std::filesystem::path> aliases{
      {100, "pack.zip#small"}, {101, "pack.zip#SMALL"}, {102, "pack.zip#missing"}};
  assert(reader(aliases, output, 32, {}));
  assert(archive_file::batchLimits == std::vector<std::uint64_t>({32}));
  assert(archive_file::targets == std::vector<std::filesystem::path>({"small"}));
  assert(output.size() == 2 && output[0].reference == 100 && output[1].reference == 101);
  assert(output[0].bytes.size() == 8 && output[0].bytes == output[1].bytes);
  assert(archive_file::limits.empty() && archive_file::resolutions == 3);
  std::stop_source stop;
  stop.request_stop();
  output.clear();
  archive_file::limits.clear();
  archive_file::batchLimits.clear();
  assert(!reader(paths, output, 32, stop.get_token()));
  assert(output.empty() && archive_file::limits.empty());
  assert(archive_file::batchLimits.empty() && archive_file::resolutions == 3);
  std::cout << "bounded batch: zero unbounded reads, peak <=32; small, fallback, unrestricted, cancellation passed\n";
}
'''
def run_fixture(callback):
    compiler = FixtureCompiler.from_environment()
    with tempfile.TemporaryDirectory(prefix="gameplay-builtin-batch-") as temporary:
        folder = pathlib.Path(temporary)
        translation_unit = folder / "batch.cpp"
        translation_unit.write_text(fixture.replace("CALLBACK", callback), encoding="utf-8")
        executable = folder / ("batch" + compiler.executable_suffix)
        compiler.build([translation_unit], executable, folder, standard=23, includes=[root / "src"])
        subprocess.run([str(executable)], cwd=folder, check=True)


class GameplayBuiltinImageBatchTests(unittest.TestCase):
    def test_bounded_unrestricted_and_cancelled_batches(self):
        # Compile the actual template selected for gameplay, replacing only
        # archive I/O. The scene no longer embeds this reader as a lambda.
        binding = re.search(r"\.builtinImageBatchReader\s*=\s*([^,]+),", source)
        self.assertIsNotNone(binding, "gameplay must install a batch reader")
        run_fixture(binding.group(1))


if __name__ == "__main__":
    unittest.main()
