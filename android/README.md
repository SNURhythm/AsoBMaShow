# Android Build Notes

The default `restricted_file_access` build copies imported folders into the app's
Documents/BMS directory. Chart loading continues to use native filesystem paths,
so loading thousands of WAV files does not require individual SAF calls. Import
Archive uses the same managed library. Both flavors use the same Documents
subtree and application ID.

Android's **Manage files** button offers folder import, archive import and
**Open in Files**, with a short explanation of each. Folder import offers Copy
(keep the originals) or Move. Move frees space after each subfolder is fully
copied and synced. It removes only verified original files. Source folders stay
in place so that files added during the move are safe. Move needs space for
the current subfolder.
Tasks shows discovery, copied files/bytes, source removal and library indexing.
If a move is interrupted or source deletion fails, completed destination copies
remain in BMS and remaining source content is kept; the task reports the failure.

**Open in Files** opens the Documents root in the system Files browser.
Select BMS to see charts. The app creates Documents/Skins at startup if the
name is free and preserves an existing file with that name.
The AsoBMaShow root exposes the entire Documents directory, including
BMS, databases, Skins and other user files. Files-aware apps can browse, copy and
export these files through Android's permission grants. The db and profiles
subtrees are read-only through the provider; other files can also be edited,
renamed and deleted. The provider uses `getExternalFilesDir(null)/Documents` with `getFilesDir()/Documents`
as fallback, matching the native Documents path. Rendered music and archive
indexes use Android's private cache. Import staging, credentials, private skin
state and shared preferences stay outside the exposed Documents subtree.
This testing layout starts fresh; no migration from the old flat layout is run.

Put charts under BMS. Import Folder rejects the app's own Documents tree to avoid
recursively copying it into itself. Provider changes in BMS are coalesced until writable handles
close and changes settle; the next foreground session queues a library refresh.
Pending changes survive an app restart and clear after the refresh succeeds.
The db and profiles subtrees remain read-only even when the game is closed;
Files supports exporting them, not replacing databases. Other files remain
directly editable, and skin changes may require reopening the app.

`all_file_access` retains Add Folder for users who want direct external folders.
On Android 11+ it requests all-files access before opening the folder picker.
Legacy persisted `@androidtree@` folders remain readable through the SAF bridge;
they are not the default import workflow because each resource read uses SAF.
This flavor's permission policy is independent of Firebase distribution.

Explicit archive imports copy into a private inbox before import. Each archive
copy is capped at 8 GiB and checks that each write leaves at least 256 MiB of
usable storage. These limits do not cap folder imports or the entire library.
Storage availability is not reserved against concurrent writers. Read, write,
close, cancellation and budget failures remove that attempt's partial file;
an oversized package must be handled manually. Find BMS expansion has separate
member/total limits documented in `docs/find-bms-archive-limits.md`.

Renderer order on Android is Vulkan first, then OpenGLES fallback. Package both
`shaders/spirv` and `shaders/essl` into the APK.

The player supports `arm64-v8a`. Keep the ABI filter in `defaultConfig.ndk`
so it covers native dependencies from AARs as well as CMake targets. The
release workflow checks both packages for the game, translation and language
identification libraries before upload. Run the same check locally with
`python3 tests/android_native_libraries_tests.py <apk> <aab>`.
See [build storage](../docs/build-storage.md) for native debug information
and cleanup of obsolete vcpkg installations.

Build from the repository root with a configured Android SDK/NDK, `VCPKG_ROOT`,
and Ninja on `PATH`. Gradle uses that Ninja executable, matching desktop builds
and shell diagnostics instead of the SDK-bundled copy. Changing Ninja versions
can require a one-time native rebuild.

```sh
export ANDROID_HOME=/opt/homebrew/share/android-commandlinetools
export ANDROID_SDK_ROOT=$ANDROID_HOME
export VCPKG_ROOT=/Users/xf/vcpkg
android/gradlew -p android assembleRestricted_file_accessDebug
```

The Firebase helper defaults to `restricted_file_accessRelease`. Build without uploading:

```sh
scripts/android_firebase_deploy.sh --build-only
```

To explicitly build with Android all-files access, use
`scripts/android_firebase_deploy.sh --build-only --variant all_file_accessRelease`.
The restricted flavor omits `MANAGE_EXTERNAL_STORAGE` regardless of where the
APK is distributed.

To deploy to Firebase App Distribution, copy
`scripts/android_firebase_deploy.env.example` to a private env file or set the
same values in your shell, then run:

```sh
scripts/android_firebase_deploy.sh --env-file /path/to/private.env
```

Deployment requires `FIREBASE_ANDROID_APP_ID` plus Firebase CLI auth. Leave
`ANDROID_VERSION_CODE` empty for automatic versioning. Build-only and deploy
runs both use `GITHUB_RUN_NUMBER` in CI and default to `1` locally. For a
connected-device test, inspect the installed app's version code and use
`scripts/android_firebase_deploy.sh --build-only --version-code N` with the same
code for an in-place update; do not increment it. Do not uninstall the app to
work around a downgrade; keep its data. This local testing override does not
change CI or Play upload versioning.
`restricted_file_accessRelease` and
`all_file_accessRelease` builds also require release signing env values:
`ANDROID_KEYSTORE_PATH`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`, and
`ANDROID_KEY_PASSWORD`. These identify the app-signing key for Firebase APKs.
Play AABs use a separate upload-key configuration described below.
In GitHub Actions, these values are supplied by secrets on
the manual **Build & Deploy Android Release (Firebase + Play Draft)** workflow in
`.github/workflows/android-play-deploy.yml`. Start it from GitHub Actions using
**Run workflow** and select the branch to build; pushes do not deploy Android.
The script builds first, then uploads the APK with
`firebase appdistribution:distribute`.

## Google Play App Bundles

The manual **Build & Deploy Android Release (Firebase + Play Draft)** workflow in
`.github/workflows/android-play-deploy.yml` builds the signed
`restricted_file_accessRelease` APK and AAB together in one Gradle invocation,
sharing compilation and one `versionCode` from `GITHUB_RUN_NUMBER`. Gradle signs
the APK with the app-signing key; the helper then replaces only the AAB's JAR
signature with the upload key and verifies it before either upload. It uploads
the APK to Firebase and uses the Android Fastlane `upload_beta` lane to upload
the existing AAB to the `beta` track (public beta/open testing) with
`release_status: draft`. Neither upload rebuilds the app. Each upload is attempted
after a successful build even if the other service fails; a failed upload still
fails the workflow.
Finish the release in Play Console when ready. Pushes, tags and pull requests
do not trigger uploads. Store text, images, screenshots and changelogs are not
changed by this lane. The workflow retains both signed artifacts for 14 days,
including when either upload fails. The separate Firebase workflow has been
removed; the existing Play workflow file and its run counter are retained.

Set up `com.snurhythm.asobmashow` in Play Console, configure open testing, and
upload the first build manually before using Fastlane, as described in the
[Fastlane setup guide](https://docs.fastlane.tools/actions/upload_to_play_store/#quick-start).
Enable the Google Play Developer API and invite a service account with access
to this app and permission to release to testing tracks; see
[Google's API setup guide](https://developers.google.com/android-publisher/getting_started).
Add its JSON key contents as the GitHub Actions secret
`GOOGLE_PLAY_SERVICE_ACCOUNT_JSON`. This is separate from the runner's Firebase
CLI login. Configure these two independent sets of environment variables and
GitHub Actions secrets:

| Purpose | Keystore path | Keystore password | Alias | Key password |
| --- | --- | --- | --- | --- |
| Firebase APK / app-signing key | `ANDROID_KEYSTORE_PATH` | `ANDROID_KEYSTORE_PASSWORD` | `ANDROID_KEY_ALIAS` | `ANDROID_KEY_PASSWORD` |
| Play AAB / upload key | `ANDROID_UPLOAD_KEYSTORE_PATH` | `ANDROID_UPLOAD_KEYSTORE_PASSWORD` | `ANDROID_UPLOAD_KEY_ALIAS` | `ANDROID_UPLOAD_KEY_PASSWORD` |

The first certificate must match Play's **App signing key certificate** for
Firebase APKs to update Play installations. The second must match Play's
**Upload key certificate**. Keep both keystores on the self-hosted runner and
set their paths in the corresponding secrets; keep passwords in private env
files or secrets only. Copy `scripts/android_firebase_deploy.env.example` as a
template. Paths can be absolute, start with `~/`, or be relative to the repo root.
Register and activate a new upload certificate in Play before switching CI to it.

APK-only builds require only the app-signing set. Bundle-only builds require
only the upload set and pass it to Gradle's signing configuration. Combined
builds require both complete sets; missing upload values never fall back to the
app key. Debug builds retain debug signing. The helpers are the release entry
points: a raw Gradle bundle uses whatever `ANDROID_KEYSTORE_*` configuration is
provided and does not perform the combined helper's upload-key replacement.

The self-hosted macOS runner needs Python 3 and Ruby from `android/.ruby-version`
in addition to the existing Android SDK, NDK, Ninja, JDK (including `jarsigner`)
and vcpkg setup. The wrapper selects
that Ruby from the current environment, asdf or rbenv and installs the locked
Android-only bundle into `~/Library/Caches/AsoBMaShow/android-play/`.
`ANDROID_PLAY_BUNDLE_PATH` can override the gem cache directory.

From the repository root:

```sh
# Build a signed AAB without Play credentials or an upload.
scripts/android_play_deploy.sh --build-only

# Build both restricted-file artifacts once without uploading.
scripts/android_firebase_deploy.sh --build-only --apk-and-bundle

# Build and upload a public beta draft (requires Play credentials and an unused code).
# Replace 123 with an unused code coordinated with the Play CI counter.
export ANDROID_VERSION_CODE=123
scripts/android_play_deploy.sh
```

The helpers load `.env`, `.env.local`, `android/.env`, and `android/.env.local`.
Keep real signing and Play credentials in those private files or the environment.
For a local upload, export `GOOGLE_PLAY_SERVICE_ACCOUNT_JSON` with the contents
of a private JSON key file. No key file is written by the lane. CI uploads use
`GITHUB_RUN_NUMBER` when `ANDROID_VERSION_CODE` is unset. Local uploads require
an explicit, unused `ANDROID_VERSION_CODE` coordinated with the Play CI counter;
the wrapper rejects missing or invalid upload codes before setting up Ruby or
building. Local `--build-only` runs still default to `1`. An optional
`ANDROID_VERSION_NAME` sets the version name.
The output is
`android/app/build/outputs/bundle/restricted_file_accessRelease/app-restricted_file_access-release.aab`.
Direct Fastlane commands, after selecting the project Ruby and installing its
bundle, are `bundle exec fastlane android build_bundle` and
`bundle exec fastlane android play_beta` from `android/`; prefer the wrapper for
environment and Ruby setup. Run `python3 tests/android_play_workflow_tests.py`
to exercise build/upload boundaries without contacting Play. Run
`python3 tests/android_bundle_signing_tests.py` to verify signature replacement,
payload preservation, and rejection of incorrect or unsigned bundles using
temporary test keys and the real JDK tools.

To retry only a failed upload, use the retained artifact from that release.
For Firebase, pass `--skip-build --apk /path/to/release.apk --version-code N`
to `scripts/android_firebase_deploy.sh`. For Play, restore the AAB to the output
path above, set `ANDROID_VERSION_CODE` to its actual code, and run
`scripts/android_play_deploy.sh --skip-build`. Play uploads, including retries,
verify the existing AAB against the configured upload key before contacting
Play, so the upload-key env set and JDK are required even with `--skip-build`.
Before either upload, the wrappers compare the package name and version code
inside the retained manifest with the expected app and requested code. Firebase
also needs Python 3 for this check. Verification does not modify or re-sign
retained artifacts. Do not repeat a
successful Play upload with the same code.

### Version-code transition

Version codes use the combined workflow's counter (`1`, `2`, `3`, etc.). Firebase
and Play receive the same code and source revision in each run. The workflow
passes the counter explicitly to the build, so private environment files cannot
override it. Rerunning a workflow keeps its code; start a new workflow run for
each new Play upload. If a code has already been uploaded, do not reuse it.

The previous Unix-second scheme produced an unpublished Play draft with version
code `1791476715`. That draft was removed before release; the small-counter
sequence starts before the app's first publication. Once a version is released,
subsequent releases must use a higher code; never reuse a previously used code.

Android also rejects lower-code updates over existing high-code Firebase or
sideloaded APK installations. Back up charts, profiles and other app data before
uninstalling such a test build and installing a new one; uninstalling can delete
the app's Documents directory. If retaining an existing installation is required,
use the Firebase helper's `--version-code N` option with a code at least as high
as its installed code for that local APK. This also applies when switching
between workflows or installing a local build over a CI build. That override
should not be used for the new Play release sequence. Local Play uploads need
an explicit, unused `ANDROID_VERSION_CODE` coordinated with the Play CI counter;
prefer the workflow for uploads.

Before building after shader changes, generate all shader profiles:

```sh
cd shader_src
SHADERC=../bgfx/bgfx/.build/osx-arm64/bin/shadercRelease python3 make.py
```

## Platform boundary smoke tests

The Android application configures `TMPDIR` and `SQLITE_TMPDIR` to its private
cache before the SDL activity starts. Native downloads and archive processing
use C++ temporary storage, and bundled SQLite needs temporary files during
schema migration. libc++'s default `/data/local/tmp` and Android's working
directory are not writable app storage. The override keeps temporary data
private without moving profile databases or forcing large operations into RAM.
The platform smoke runner verifies both environment variables and a bounded
owned cache-file probe before its network checks.

Both flavors permit legacy public HTTP table/archive hosts, including
user-configured hosts that cannot be covered by a fixed domain allowlist.
HTTP content can be observed or modified in transit; prefer HTTPS sources.
The network-security configuration changes only cleartext admission, not
trusted certificate authorities or TLS verification. Application-level
HTTPS-origin downgrade rejection and authenticated IR's HTTPS/origin checks
remain in force. Android's default for apps targeting API 28+ is to deny
cleartext unless explicitly enabled; see the
[Android network-security documentation](https://developer.android.com/privacy-and-security/security-config#CleartextTrafficPermitted).

Native libcurl uses c-ares so cancelling DNS does not block the skin HTTP
workers. `AsoBMaShowActivity.loadLibraries()` initializes c-ares with the JVM
and application-context `ConnectivityManager` before native workers start.
`ACCESS_NETWORK_STATE` lets new resolver channels use the current network's
DNS configuration; no public resolver is hardcoded.

Native TLS loads a bounded PEM bundle from the active Conscrypt APEX trust
store, falling back to the system-image store only when the APEX store is
absent. Android's old subject-hash filenames cannot be used directly as a
modern OpenSSL `CAPATH`. Each curl handle owns its bundle copy; hostname and
certificate verification stay enabled, and trust-store setup failure stops
the request. The Java HTTP connector continues to use Android's platform TLS.

The framework-only `PlatformBoundaryInstrumentation` is packaged only in the
test APK. With the usual SDK, Java 17, vcpkg and release-signing environment,
build it using `android/gradlew -p android :app:assembleRestricted_file_accessReleaseAndroidTest
-PandroidBoundaryTestBuildType=release`. Use `assembleAll_file_accessReleaseAndroidTest`
for all-files access. Build the matching application with the deployment helper's
`--build-only` option; no upload is needed.

On an already booted, unlocked test emulator, run
`python3 tests/android_platform_boundary_smoke.py --adb /path/to/adb --apk
/path/to/app.apk --test-apk /path/to/test.apk --flavor restricted_file_access` (or `all_file_access`).
The test installs both APKs without clearing application data, exercises the
actual activity HTTP connector with local HTTP/TLS fixtures, and verifies the
assembled target policy and SAF-only direct-path rejection. Its temporary CA
is trusted only inside the instrumentation run; production TLS trust is not
modified. The runner checks HTTP table/archive reads, HTTP-to-HTTPS upgrades,
HTTPS-to-HTTP rejection, and that the rejected destination receives no request.
Host-JVM lifecycle and copy regressions run through the existing Python tests.

For the native chart source reader, first launch the app and dismiss Android's
full-screen tip if shown. The clipboard check needs the app window to have focus.
Run the matching instrumentation APK with
`adb shell am instrument -w -e mode native-document
com.snurhythm.asobmashow.test/com.snurhythm.asobmashow.PlatformBoundaryInstrumentation`.
This opens a temporary overlay with roughly one million UTF-16 units and checks
initial scroll/caret position, focus requested before the first layout, Unicode
copying, distant practice focus after manual scrolling/flings, bounded syntax
colors, theme/resize behavior and selection preservation. Focus assertions also
run across subsequent display frames to detect motion overriding the jump. It writes the
fixture's selected text to the clipboard, removes its overlay, and does not add
files to the chart library. Inspect the `result=PASS` output; `am instrument` can
exit successfully even when the reported test result is `FAIL`.

The optional instrumentation mode `seed-saf` creates a small chart in
`Download/AsoBMaShowTask5Saf`; use it only in an isolated test user. Launch the
test-only `SafGrantActivity`, select that folder, then run mode `saf` with
`deliverSelection=1`. It delivers the real grant through the production
activity result handler and verifies synthetic-path listing and descriptor
reads. Rerun mode `saf` without that flag after stopping the target process to
verify persisted access. This bridge test does not initialize the native player
profile or claim full SQLite library indexing.

## Documents provider checks

Run `python3 tests/android_documents_provider_tests.py` for path containment and
copy-batch coalescing. After installing the matching app and instrumentation APK,
run:

```sh
adb shell am instrument -w -e mode documents-provider \
  com.snurhythm.asobmashow.test/com.snurhythm.asobmashow.PlatformBoundaryInstrumentation
```

This checks full-root browsing, CRUD, truncation, native-path equivalence and
root/path protection. It removes only its uniquely named fixture folder and
cache sentinel. Mode `documents-refresh` runs those checks, launches the app and
also waits for the native library refresh to complete and clear the persisted
pending-change flag. These checks also cover SAF folder Copy/Move and the system
Files launch intent. Mode `documents-open-files` opens the production Documents root
in system Files for manual navigation checks. Run
`python3 tests/android_folder_import_tests.py` for incremental move, interruption,
source-change, deletion-failure and progress cases without a device.
