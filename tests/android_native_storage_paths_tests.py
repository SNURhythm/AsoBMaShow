"""Run the native Android storage boundary through the skin store's no-follow check."""

from pathlib import Path
import os
import subprocess
import tempfile
import unittest

from gameplay_terminal_scene_extract import extract
from support.fixture_compiler import FixtureCompiler

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(os.name == "posix", "Android's no-follow storage boundary is POSIX")
class AndroidNativeStoragePathsTests(unittest.TestCase):
    def test_external_container_alias_preserves_document_symlink_rejection(self):
        native = (ROOT / "src/AndroidNatives.cpp").read_text()
        utils = (ROOT / "src/Utils.cpp").read_text()
        skin = (ROOT / "src/skin/SkinStoragePaths.cpp").read_text()
        store = (ROOT / "src/skin/package/SkinPackageStore.cpp").read_text()
        methods = extract(native, "static bool prepareDocumentExport(")
        methods += "\n" + extract(native, "struct DocumentPickerPause {") + ";"
        methods += "\n" + extract(native, "static void splitDocumentImportName(")
        methods += "\n" + extract(native, "std::string GetAndroidExternalFilesDir()")
        methods += "\n" + extract(native, "std::string GetAndroidCacheDir()")
        methods += "\n" + extract(utils, "std::filesystem::path\nUtils::GetDocumentsPath(")
        methods += "\n" + extract(skin, "SkinStorageRoots deriveSkinStorageRoots(")
        methods += "\n" + extract(skin, "SkinStorageRoots defaultSkinStorageRoots()")
        methods += "\n" + extract(store, "class UniqueDirectoryDescriptor") + ";"
        # The last definition is the POSIX branch used by Android (not Windows or iOS).
        no_follow = store[store.rindex("bool ensureDirectoryNoFollow("):]
        methods += "\n" + extract(no_follow, "bool ensureDirectoryNoFollow(")
        source = r'''
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fcntl.h>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>
#include "skin/package/SkinDirectoryTraversal.h"
#define TARGET_OS_ANDROID 1
#define TARGET_OS_IOS 0
#define TARGET_OS_SIMULATOR 0
namespace fs = std::filesystem;
using skin::skinAncestorDirectoryOpenFlag;
std::string externalPath, internalPath, cachePath;
bool cacheUnavailable = false;
const char *SDL_GetAndroidCachePath() { return cacheUnavailable ? nullptr : cachePath.c_str(); }
const char *SDL_GetAndroidExternalStoragePath() { return externalPath.c_str(); }
const char *SDL_GetAndroidInternalStoragePath() { return internalPath.c_str(); }
std::string GetAndroidInternalFilesDir() { return internalPath; }
struct Utils { static fs::path GetDocumentsPath(const fs::path &sub = {}); };
struct SkinStorageRoots {
  fs::path visiblePackages, privateRevisions, privateCatalog, profileOverlays;
  bool liveSources = false;
};
struct PlatformDirectoryImportProgress {};
int pauses = 0;
void RequestAndroidExternalActivityRenderPause() { ++pauses; }
void FinishAndroidExternalActivityRenderPause() { --pauses; }
// PRODUCTION_METHODS
void require(bool value, const char *message) {
  if (!value) throw std::runtime_error(message);
}
int main(int argc, char **argv) {
  const fs::path base = fs::canonical(argv[1]);
  {
    DocumentPickerPause first(1);
    DocumentPickerPause second(2);
    DocumentPickerPause::returned("1");
    DocumentPickerPause::returned("1");
    require(pauses == 1, "A later picker must retain its own pause");
    DocumentPickerPause::returned("2");
    require(pauses == 0, "Rendering should resume before document copying finishes");
    DocumentPickerPause cancelled(3);
    require(pauses == 1, "A new picker pauses rendering");
  }
  DocumentPickerPause::returned("3");
  require(pauses == 0, "A stale callback or cancellation released an unrelated pause");
  std::string staged = "/private/tmp/imported-document.zip\nAlpha.zip", original;
  splitDocumentImportName(staged, &original);
  require(staged == "/private/tmp/imported-document.zip" && original == "Alpha.zip",
          "Provider name must travel separately from the temporary path");
  int doc = open((base / "export").c_str(), O_CREAT | O_EXCL | O_RDWR, 0600);
  int other = open((base / "export").c_str(), O_WRONLY);
  require(doc >= 0 && other >= 0 && prepareDocumentExport(doc), "Cannot prepare an empty export");
  require(write(other, "late", 4) == 4 && write(doc, "new", 3) == 3, "Failed synthetic write");
  char content[7] = {};
  require(pread(doc, content, 7, 0) == 7 && std::string(content, 7) == "latenew",
          "Uncooperative writer's bytes were overwritten");
  require(!prepareDocumentExport(doc) && !prepareDocumentExport(-1),
          "Refuse occupied or invalid descriptors");
  close(other);
  close(doc);
  fs::create_directories(base / "real/files");
  fs::create_directory_symlink(base / "real", base / "alias");
  externalPath = (base / "alias/files").string();
  const auto selected = fs::canonical(externalPath);
  setenv("ASOBMSHOW_DOCUMENTS_CONTAINER", selected.c_str(), 1);
  internalPath = (base / "real/files").string(); // SDL canonicalizes its internal getter.
  const auto roots = defaultSkinStorageRoots();
  require(roots.visiblePackages == base / "real/files/Documents/Skins",
          "visible skin root retains the external container alias");
  require(ensureDirectoryNoFollow(roots.visiblePackages), "visible skin recovery rejected trusted alias");
  require(ensureDirectoryNoFollow(roots.privateCatalog), "private skin recovery failed");
  fs::create_directory(base / "outside");
  fs::remove_all(base / "real/files/Documents");
  fs::create_directory_symlink(base / "outside", base / "real/files/Documents");
  require(!ensureDirectoryNoFollow(defaultSkinStorageRoots().visiblePackages),
          "canonicalization must not follow user-controlled Documents symlinks");
  fs::remove(base / "real/files/Documents");
  fs::create_directory(base / "real/files/Documents");
  fs::create_directory_symlink(base / "outside", base / "real/files/Documents/Skins");
  require(!ensureDirectoryNoFollow(defaultSkinStorageRoots().visiblePackages),
          "canonicalization must not follow user-controlled Skins symlinks");
  require(fs::is_empty(base / "outside"), "rejected symlinks changed outside storage");
  fs::create_directory(base / "real/cache");
  cachePath = (base / "alias/cache").string();
  require(GetAndroidCacheDir() == (base / "real/cache").string(),
          "SDL cache path retains canonical private-container identity");
  cacheUnavailable = true;
  require(GetAndroidCacheDir().empty(), "null SDL cache path must fail closed");
  cacheUnavailable = false;
  cachePath.clear();
  require(GetAndroidCacheDir().empty(), "empty SDL cache path must fail closed");
  cachePath = (base / "missing/cache").string();
  require(GetAndroidCacheDir().empty(), "unresolvable cache path must fail closed");
  fs::create_directories(base / "internal/files/Documents/profiles/same/replay");
  fs::create_directories(selected / "Documents/profiles/same/replay");
  internalPath = (base / "internal/files").string();
  externalPath.clear();
  require(GetAndroidExternalFilesDir() == selected, "SDL availability must not change the live profile");
  setenv("ASOBMSHOW_DOCUMENTS_CONTAINER", internalPath.c_str(), 1);
  externalPath = (base / "another/volume").string();
  require(Utils::GetDocumentsPath("profiles/same/replay") == selected / "Documents/profiles/same/replay",
          "All paths must stay together until process restart");
}
'''.replace("// PRODUCTION_METHODS", methods)
        with tempfile.TemporaryDirectory(prefix="android-native-storage-") as temporary:
            output = Path(temporary)
            fixture = output / "storage.cpp"
            fixture.write_text(source)
            compiler = FixtureCompiler.from_environment()
            binary = output / ("storage" + compiler.executable_suffix)
            compiler.build([fixture], binary, output, includes=[ROOT / "src"])
            subprocess.run([str(binary), str(output)], check=True)


if __name__ == "__main__":
    unittest.main()
