"""Exercise the marker-rename boundary and directory-name limits on a private ZIP."""
from review_probe import ROOT, run_probe


MAIN = r"""
int main() {
  for (const bool temporary : {false, true}) {
    Fixture fixture;
    const auto original = fixture.indexedArchive("a.zip");
    auto session = fixture.repository.OpenSession();
    std::filesystem::path folder;
    std::string key, error;
    const auto extracted = archive_file::unzipArchiveFully(original.meta.BmsPath, fixture.root, &error,
        nullptr, nullptr, nullptr, false, [&](const auto &destination, const auto &identity) {
          folder = destination;
          key = identity;
          return session->SaveUnzipRecovery({
              .archivePath = original.meta.BmsPath, .outputFolder = folder,
              .archiveKey = key, .deleteOriginal = true});
        });
    assert(extracted);
    // Both markers have the same payload. Reconstruct the state either just before
    // writing the temporary file, or just after close() and before rename().
    const auto complete = folder / ".asobmashow_unzip_complete";
    std::filesystem::copy_file(complete, folder / ".asobmashow_unzip_incomplete");
    if (temporary) std::filesystem::rename(complete, folder / ".asobmashow_unzip_complete.tmp");
    else std::filesystem::remove(complete);
    assert(archive_file::unzipFolderHasMatchingIncompleteMarker(folder, original.meta.BmsPath, key));
    for (int pass = 1; pass <= 2; ++pass) {
      const auto result = archive_unzip_recovery::recover(*session);
      std::cout << "temporary=" << temporary << " pass=" << pass << " completed=" << result.completed
                << " pending=" << session->LoadUnzipRecovery()->size()
                << " kept=" << std::filesystem::exists(folder) << std::endl;
      assert(std::filesystem::exists(original.meta.BmsPath));
    }
  }
  for (int length : {238, 239}) {
    for (bool reuse : {false, true}) {
      Fixture fixture;
      auto zip = fixture.archive(1, std::string(length, 'x') + ".zip");
      std::string error;
      auto result = archive_file::unzipArchiveFully(zip.meta.BmsPath, fixture.root, &error,
                                                     nullptr, nullptr, nullptr, reuse);
      std::cout << "stem=" << length << " reuse=" << reuse << " extracted=" << bool(result)
                << " " << error.substr(0, 44) << std::endl;
    }
  }
}
"""
unit = "tests/archive_unzip_operation_tests.cpp"
fixture = (ROOT / unit).read_text().split("int main(int argc, char **argv) {")[0]
run_probe("archive_unzip_operation_tests", unit, fixture + MAIN)
