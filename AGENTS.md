# Repository Notes for Agents

## iOS Firebase Deploy

- To deploy an iOS build to Firebase App Distribution from this machine, use:
  `scripts/ios_firebase_deploy.sh`
- Do not run an iOS Fastlane distribution lane directly unless you have already selected the project Ruby. The default Ruby in this environment is the macOS system Ruby, which is too old for this repo.
- The deploy script loads `.env`, `.env.local`, `ios/Xcode/AsoBMaShow/.env`, and `ios/Xcode/AsoBMaShow/.env.local`, then selects the Ruby version from `ios/Xcode/AsoBMaShow/.ruby-version` or `.tool-versions`.
- Use `scripts/ios_firebase_deploy.env.example` as the private env template. Real env files must stay out of git.
- The script simulates the GitHub PR-to-`develop` environment required by the explicit Fastlane `ios firebase` lane. TestFlight uses the separate serialized `ios testflight_release` lane.
- For a fast local compile check without archive, signing, or Firebase upload, run:
  `scripts/ios_firebase_deploy.sh --build-only`
  This still selects the project Ruby and runs `scripts/ios_init.sh` unless `--skip-init` is passed.
- Running the deploy script uploads a build. Only run it when the user explicitly asks for deployment.
- For the release-critical native tests plus an unsigned iOS build, use `scripts/ios_release_verify.sh`; it has no distribution action.

## iOS Build Setup

- `scripts/ios_init.sh` configures the generated bgfx Xcode project and caches only Bundler gems and CocoaPods. It intentionally does not cache `bgfx/build`.
- If an Xcode CMake probe reports `Subprocess killed`, initialization retries once with fresh CMake metadata. Failure diagnostics are retained in `bgfx/build/ios-configure-failure-1.log` (and `-2.log` if the retry fails); ordinary compiler/configuration failures are not retried.
- TestFlight clean builds are intentional. Do not remove the TestFlight clean behavior without the user asking.
- Firebase PR builds should keep checkout-specific DerivedData and the stable Firebase archive object root beneath it. Xcode does not preserve its default archive object location across separate `archive` invocations. `IOS_DERIVED_DATA_PATH` remains available as an explicit override.
- The iOS app target uses an Xcode file-system-synchronized group and automatically discovers supported files under `src`. Keep platform-only and build-metadata exclusions in the synchronized group's small `membershipExceptions` list; do not add normal new source files there.

## Android Firebase Deploy

- To deploy an Android build to Firebase App Distribution from this machine, use:
  `scripts/android_firebase_deploy.sh`
- For a fast local release compile check without upload, run with Android signing env configured:
  `scripts/android_firebase_deploy.sh --build-only`
- The Android deploy script loads `.env`, `.env.local`, `android/.env`, and `android/.env.local`.
- The script defaults to the `restricted_file_accessRelease` variant and will use `/usr/libexec/java_home -v 17` on this machine if the active shell Java is too new for Gradle.
- Android native builds are pinned to NDK `28.2.13676358` for reproducible 16 KiB page-size support. Install that exact side-by-side NDK or point `ANDROID_NDK_HOME` to it.
- Android Gradle builds select `ninja` from `PATH`, matching desktop builds and shell diagnostics. Keep the same executable when inspecting an existing build directory; check its `CMAKE_MAKE_PROGRAM` in `CMakeCache.txt` before running Ninja directly. Older Android build directories may still reference the SDK-bundled Ninja.
- Use `scripts/android_firebase_deploy.env.example` as the private env template. Real env files must stay out of git.
- The script can infer `FIREBASE_ANDROID_APP_ID` and `FIREBASE_PROJECT` from `android/app/google-services.json`.
- Leave `ANDROID_VERSION_CODE` empty unless the user explicitly wants an override or a local connected-device test needs the installed app's code. For that test, inspect and reuse the installed code with a deliberate build-only override. Do not increment it or uninstall the existing app to bypass a downgrade. The combined Android release workflow builds APK and AAB together with one explicit `GITHUB_RUN_NUMBER`; local builds default to `1`. The script does not query Firebase releases for versioning. Reruns reuse that run's code; start a new workflow run for a new Play upload. The old high-code Play draft was removed before publication; existing high-code test installations cannot accept a lower-code update (see `android/README.md`).
- Android release APK builds require `ANDROID_KEYSTORE_PATH`, `ANDROID_KEYSTORE_PASSWORD`, `ANDROID_KEY_ALIAS`, and `ANDROID_KEY_PASSWORD` for the app-signing key. Play AAB builds use the separate `ANDROID_UPLOAD_KEYSTORE_PATH`, `ANDROID_UPLOAD_KEYSTORE_PASSWORD`, `ANDROID_UPLOAD_KEY_ALIAS`, and `ANDROID_UPLOAD_KEY_PASSWORD` set. Combined builds require both sets and replace only the AAB signature after the shared Gradle build; there is no fallback between keys. Keep real values in private env files, runner environment, or GitHub Actions secrets only.
- The `restricted_file_access` flavor omits `MANAGE_EXTERNAL_STORAGE` and is the default for Firebase testing and Google Play. The `all_file_access` flavor requests that permission. For an explicit all-files release compile check, run:
  `scripts/android_firebase_deploy.sh --build-only --variant all_file_accessRelease`
- Debug variants remain debug-signed. Do not use debug signing for Firebase or Play release builds.
- Running the deploy script uploads a build. Only run it without `--build-only` when the user explicitly asks for deployment.
- GitHub Actions deploys Android Firebase and a Google Play beta draft together through a manual `workflow_dispatch` run of `.github/workflows/android-play-deploy.yml`. It builds the restricted-file APK and AAB once with `scripts/android_firebase_deploy.sh --build-only --apk-and-bundle`, then uploads each existing artifact without rebuilding. It does not run on pushes, tags, or pull requests. The job reads Android signing values from GitHub Actions secrets, and the self-hosted runner is expected to have an authenticated Firebase CLI session; do not add Android Firebase auth secrets unless the user asks.

## Android Google Play Deploy

- Use `scripts/android_play_deploy.sh` for signed AAB builds and Google Play uploads. It selects `android/.ruby-version`, installs the locked Android Fastlane bundle, and loads the same private env files as the Firebase helper.
- Use `scripts/android_play_deploy.sh --build-only` to build without uploading or needing Play credentials. The underlying shared build command is `scripts/android_firebase_deploy.sh --build-only --bundle --variant restricted_file_accessRelease`.
- Use `scripts/android_play_deploy.sh --skip-build` only to upload an existing restricted-file AAB, including the combined CI build. It still requires Play credentials, the upload-key env set and JDK for signature verification, and a deliberate version code locally. It never re-signs the retained artifact. This uploads a draft and requires an explicit deployment request.
- The `android play_beta` lane uploads only the restricted-access AAB to the public beta/open-testing `beta` track as a **draft**. It does not publish the release or update store metadata.
- `.github/workflows/android-play-deploy.yml` is manual-only and serializes Play uploads. It uses both Android signing secret sets and requires `GOOGLE_PLAY_SERVICE_ACCOUNT_JSON` containing a service account JSON key with Play testing-track access. This does not replace or change Firebase authentication.
- Configure the app, first build, open testing and upload certificate in Play Console before the first CI upload. See `android/README.md` for setup. Keep all real credentials private and leave `ANDROID_VERSION_CODE` unset to use the workflow run number.
- Running the helper without `--build-only` uploads a draft. Only do so when the user explicitly requests deployment.

## Android Documents Storage

- User-visible documents live in `getExternalFilesDir(null)/Documents`, with
  `getFilesDir()/Documents` as fallback. Native `Utils::GetDocumentsPath` and the
  Android DocumentsProvider must resolve the same directory.
- The provider exposes that entire subtree (BMS, db, profiles, Skins, exports).
  Keep caches, import staging, credentials and private skin state outside it.
  Rendered music and archive indexes use Android's private cache directory.
- This Android testing layout intentionally has no migration from the earlier
  flat files-root layout; the user explicitly does not require compatibility.

## Android Emulator Testing

- The Homebrew Android SDK root on this machine is:
  `/opt/homebrew/share/android-commandlinetools`
- For headless smoke tests, prefer the `android10` AVD. `Pixel_7a_API_33_GooglePlay` has been observed to boot as `RUNNING_LOCKED` in headless mode and can reject app launches with a misleading `Activity class ... does not exist` error.
- Build first with Android signing env configured:
  `scripts/android_firebase_deploy.sh --build-only`
- Boot the emulator:
  `/opt/homebrew/share/android-commandlinetools/emulator/emulator -avd android10 -no-window -gpu swiftshader_indirect -no-snapshot -no-audio -no-boot-anim`
- When the user wants to see the emulator window, use the Android 13 AVD without `-no-window`:
  `/opt/homebrew/share/android-commandlinetools/emulator/emulator -avd Pixel_7a_API_33_GooglePlay -gpu host -feature -Vulkan -no-snapshot -no-audio -no-boot-anim`
- Wait for boot and confirm the user is unlocked:
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb wait-for-device`
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb shell getprop sys.boot_completed`
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb shell dumpsys user | sed -n '1,35p'`
- Install and launch with the explicit component. `monkey -p` may fail to resolve the launcher in headless emulator tests:
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb install -r android/app/build/outputs/apk/restricted_file_access/release/app-restricted_file_access-release.apk`
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb logcat -c`
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb shell am start --user 0 -n com.snurhythm.asobmashow/.AsoBMaShowActivity`
- Useful runtime checks:
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb shell pidof com.snurhythm.asobmashow`
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb shell dumpsys activity activities | rg -n "ResumedActivity|com.snurhythm|documentsui|AsoBMaShow"`
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb shell logcat -d -v time | rg -i "AsoBMaShow|SDL|bgfx|AndroidRuntime|FATAL EXCEPTION|Fatal signal|tombstone|ANR|renderer|Vulkan|OpenGLES"`
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb exec-out screencap -p > /tmp/asobmashow-android.png`
- In `all_file_access` builds on Android 11+, Add Folder requests Android all-files access first, then opens `ACTION_OPEN_DOCUMENT_TREE`; if access is granted and the picker returns primary external storage, the app stores a direct `/storage/emulated/0/...` path instead of an `@androidtree@` SAF path. In logs, a good real-device graphics startup includes `bgfx renderer: Vulkan`; the Android emulator may intentionally use OpenGL ES.
- Archive import can be tested without tapping UI by pushing a zip to Downloads, resolving its MediaStore `content://media/external/file/<id>` URI, then launching either:
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb shell am start --user 0 --grant-read-uri-permission -a android.intent.action.VIEW -d content://media/external/file/<id> -t application/zip -n com.snurhythm.asobmashow/.AsoBMaShowActivity`
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb shell am start --user 0 --grant-read-uri-permission -a android.intent.action.SEND -t application/zip --eu android.intent.extra.STREAM content://media/external/file/<id> -n com.snurhythm.asobmashow/.AsoBMaShowActivity`
  A successful import logs `Android archive import result: Imported archive. Library refreshed.` and extracts under the app's internal `files/ImportedCharts`.
- Stop the emulator when done:
  `/opt/homebrew/share/android-commandlinetools/platform-tools/adb emu kill`

## External Service Integrations

- BMS network downloads and the embedded browser are retired. Before adding,
  restoring or expanding an integration, record official permission covering
  AsoBMaShow, its source and review date, the exact access method, applicable
  restrictions and the implementation's compliance with them. Another client's
  source code does not establish service-use permission.
- If access is blocked or restricted, suspend the integration immediately and
  reconfirm the operator's position before deciding whether to resume. Do not
  change User Agent, browser behavior, endpoints or access methods to continue
  using the service while permission is unresolved.
- See [External-service review](docs/features/find-bms-and-downloads.md#external-service-review-before-any-new-integration).

## BMS Parser Updates

- `src/bms_parser.hpp` and `src/bms_parser.cpp` are amalgamated from `../bms-parser-cpp`. Do not edit parser code directly in this repo.
- To change parser behavior, edit `../bms-parser-cpp`, run `make clean && make test && make test_amalgamation` there, then copy `../bms-parser-cpp/build/bms_parser.hpp` and `../bms-parser-cpp/build/bms_parser.cpp` into `src/`.
- Commit and push the parser repo when parser behavior changes.

## Shader Compilation

- Shader sources live under `shader_src/` and are compiled by `shader_src/make.py`.
- The local bgfx shader compiler is:
  `bgfx/bgfx/.build/osx-arm64/bin/shadercRelease`
- To compile shaders from this machine, run:
  `cd shader_src && SHADERC=../bgfx/bgfx/.build/osx-arm64/bin/shadercRelease python3 make.py`

## Archive Scale

- BMS archives are normally tens or hundreds of gigabytes. Treat that scale as
  the baseline, not an exceptional case that can use a slow fallback.
- Reuse archive indexes for browsing, measurement and review. Confirmation must
  read metadata only; do not hash, extract or scan every payload before starting.
- Read payloads only for selected media work or necessary forward compaction.
  Skip untouched prefixes and deleted payloads, batch durable writes with bounded
  memory/scratch space, and do not reread the entire archive at completion.
- Preserve crash recovery with bounded journals and explicit source identity
  checks. Check large-archive behavior with byte counts and sparse fixtures as
  well as representative timing; tiny archives alone hide scaling failures.

## Efficient Tests

Keep test costs in mind: compilation, execution, disk use, and maintenance all
add up. Use judgment proportional to the change; this guidance is not a checklist
or a reason to spend extra time or tokens proving compliance.

- Prefer extending useful behavioral coverage over adding redundant tests.
  Small, low-risk edits do not automatically need new tests.
- Prefer small fixtures that still exercise the relevant boundary. Be mindful
  of large data sets, repeated scenarios, runtime compilation, fixed sleeps,
  and tests that serialize the suite.
- Reuse setup or compilation when straightforward, while keeping test state
  isolated. Controlled clocks and explicit synchronization can help avoid slow
  or flaky waits. Preserve meaningful assertions and real integration coverage.
- Consider cold-run cost too; warm caches can hide expensive work. Around
  **60 seconds at `-j 6`** is a useful local full-suite reference, not a hard
  limit or a requirement to benchmark every change. Investigate noticeable
  regressions when worthwhile, without chasing small timing differences.
- Use focused checks during iteration and broader checks when the change calls
  for them. Avoid repeating expensive runs without a useful reason; documentation
  edits generally only need a diff review.

The [optimization report](docs/testing/cold-suite-optimization-2026-10-17.md)
contains examples and timing context if needed.

## Private Profile Test Fixture

- A repaired real-device profile is available locally at
  `/Users/xf/AsoBMaShow-test-fixtures/repaired-ipad-profile-2026-10-28/`.
  Read its `README.md` and `manifest.json` for provenance, checksums, and counts.
- It contains only consolidated `scores.db` (schema 15, 833 chart scores,
  25 course scores) and `replays.db` (numeric schema 20, 326 chart results,
  12 course results, 323 replay-file references). It predates combo-summary backfill.
- Always copy the databases to a temporary directory before running tests or
  migrations. Keep the baseline unchanged. This is private player data:
  never commit or upload the databases or copies of their contents.
- Settings, credentials, caches, and replay payload files are omitted. Use it
  for schema, score, recommendation, and result-record tests; replay references
  intentionally point to absent payloads, so it is not a playback fixture.
- Keep automated CI tests self-contained with small synthetic fixtures; this
  optional local fixture must not become a required dependency of the suite.

## Local Build Verification

- Start with the relevant subsystem group in [docs/testing/README.md](docs/testing/README.md).
  For example, build audio tests with
  `cmake --build cmake-build-debug --target tests_audio -j 6`, then run
  `ctest --test-dir cmake-build-debug -L '^area_audio$' --output-on-failure --no-tests=error -j 6`.
  Preview membership with `ctest --test-dir cmake-build-debug -N -L '^area_audio$'`.
- Combine affected groups for changes across boundaries; a focused passing run
  is normally sufficient for a localized change. Use the full suite when impact
  is broad or uncertain, not automatically after every edit or before every commit.
  New tests belong in an `area_*` block in `cmake/TestGroupCatalog.cmake`.
- For desktop local compile checks, use the existing `cmake-build-debug` folder:
  `cmake --build cmake-build-debug --target main -j 6`
- For full CTest runs, execute tests in parallel:
  `ctest --test-dir cmake-build-debug --output-on-failure -j 6`
- Clang/GCC test targets use compact debug information by default, retaining
  source breakpoints and stack traces but omitting full local-variable/type
  inspection. For a debugging session that needs it, configure with
  `cmake -S . -B cmake-build-debug -DASOBMASHOW_TEST_FULL_DEBUG_INFO=ON`
  and rebuild the desired test target. Set the option back to `OFF` to restore
  compact test objects. Optimized desktop Debug and RelWithDebInfo app builds
  have a separate `ASOBMASHOW_APP_FULL_DEBUG_INFO` switch. See
  [build storage](docs/build-storage.md) for debugging and the optional
  Android dependency cleanup command.
- Run only one Ninja/CMake build at a time per build directory. Combine targets
  in one invocation; concurrent builds can corrupt `.ninja_deps` and cause
  repeated recompilation of unchanged files.
- Ninja's dependency database sometimes gets corrupted. If a small edit or an
  unchanged checkout triggers suspiciously broad recompilation, investigate
  `.ninja_deps` before accepting another full rebuild. A repeated
  `premature end of file; recovering` warning is a known symptom: recovery can
  retain a bad record and discard newer dependency records on every invocation.
- Repair corrupted build metadata with Ninja's own recompaction tool. First
  ensure no build or other Ninja invocation is using that build directory, then:
  ```sh
  ninja_repair_backup=$(mktemp -d /tmp/asobmashow-ninja-repair.XXXXXX)
  cp cmake-build-debug/.ninja_deps cmake-build-debug/.ninja_log "$ninja_repair_backup/"
  ninja -C cmake-build-debug -t recompact
  cmake --build cmake-build-debug --target main -j 6
  cmake --build cmake-build-debug --target main -j 6
  ```
  The first build may refresh stale dependency records. The second must do no
  compilation or linking; routine shader-copy and build-identity checks are
  normal. If broad recompilation persists, inspect Ninja's rebuild reasons
  instead of repeatedly cleaning or rebuilding the entire tree.

## Git Worktrees

- Commit and push completed, verified work to the current branch's upstream
  unless the user explicitly asks otherwise. Include only task-related changes;
  leave unrelated local changes untouched. This does not authorize deployment.

- Do NOT create worktrees on your own. Only use one when the user has already
  set it up or explicitly requests it. The user owns worktree provisioning
  (they create them deliberately, e.g. to keep a parallel review branch
  conflict-free, and disk space is limited on this machine).
- When the user has provided a worktree, do your work inside that checkout,
  not in the main repo, and keep changes out of files the concurrent branch is
  touching to avoid merge conflicts.
- Worktrees live under `.worktrees/` at the repo root (already gitignored).
  For reference, creating one per feature branch looks like:
  `git worktree add .worktrees/<name> -b <branch> <base-branch>`
- Submodules are empty in a fresh worktree. Always populate them:
  `git submodule update --init --recursive --depth 1`
- `bgfx`, `SDL`, `SDL_ttf`, `yoga`, and `third_party/pcre2` are submodules.
  `bgfx/bgfx/.build` (shaderc, libs) is a build artifact and does not come with
  the submodule. The committed `shaders/*.bin` are used directly at build time,
  so no shaderc rebuild is needed unless `shader_src/` is edited (then run
  `shader_src/make.py`, which builds `shaderc` on demand).
- The macOS desktop build does not need `android/` or `ios/`. When disk is
  tight, prune them with sparse-checkout. The cone `set` rejects submodule
  paths, so pass `--skip-checks`:
  `git sparse-checkout init --cone`
  `git sparse-checkout set --skip-checks src tests docs cmake include assets shaders shader_src bgfx SDL SDL_ttf yoga third_party scripts replay vcpkg-overlays vcpkg-triplets`
  Re-include `android/` (and `ios/` for iOS work) before any platform build.
- Building in a worktree is expensive on disk: a fresh `vcpkg_installed` is
  ~300 MiB and a debug build is several GiB (main repo's `cmake-build-debug`
  is ~7 GiB). Configure with `VCPKG_ROOT` exported (this machine:
  `/Users/xf/vcpkg`), then `cmake --preset=debug`; the worktree gets its own
  `cmake-build-debug`.

## Clear Lamp IDs

- Light Assist Easy is `50`; Assist Easy is `100`. Lamp ID `150` is permanently
  reserved as a legacy alias for Light Assist Easy and must never be reused for
  a new gauge or clear type. Define new lamp ranks through `clearLampRank<N>()`
  so the reserved-ID compile-time guard applies.
- Normalize legacy values with `normalizeClearLamp` at semantic boundaries.
  Mutable score columns and caches migrate `150` to `50`; authenticated modern
  result facts and IR snapshot payloads retain their original bytes for fingerprint
  validation. Do not rewrite those payloads or their fingerprints just to change
  a displayed/sorted lamp.
- Beatoraja skin IDs are a separate external mapping: Assist is `2`, Light Assist
  is `3`. Preserve those IDs and use logical ordering for comparisons.

## Settings Choice Controls

- Follow [Choosing a settings control](docs/features/settings-and-user-interface.md#choosing-a-settings-control)
  when adding or revising settings. Choose by the user's decision, not just the
  number of stored values: a cycling button is the default for opposing states
  (On/Off, Show/Hide, Light/Dark); use checkboxes when clearly labeled independent
  inclusion/enabling options are easier to understand as a checklist or an
  optional part of a task (for example, Quick Retry conditions). Use multiple
  buttons for distinct mutually exclusive modes (including Flick/Tap) or a few
  stable choices (normally 3–4) when they fit legibly, and a dropdown otherwise.
  Dynamic single-selection lists stay dropdowns even with only two entries.
  Do not use checkboxes for mutually exclusive modes or one-shot actions.
  Preserve labels, ordering, saved meaning, and clear current/checked states
  across layouts. Apply this guidance when revising controls; existing
  inconsistencies are not precedents.

## Visual Design and Animation

- Before substantial visual or motion work, read
  [Visual implementation guide](docs/design/visual-implementation-guide.md).
  It records the reusable skill/tool choices, prototype
  workflow, and native-renderer handoff criteria.
- Use `motion-design` for choreography and art direction and
  `remotion-best-practices` when authoring Remotion prototypes. Discover/read the
  installed skills; the guide includes restoration commands if unavailable.
- For a new visual direction, make reviewable moving alternatives in gameplay
  context before committing to native implementation, unless the user already
  chose a direction or explicitly asks for direct implementation. Routine fixes
  and small refinements do not need another exploration phase.
- Keep authoring tools out of the shipped C++/bgfx runtime. Do not add a web
  view, Lottie/Rive runtime, or particle engine just to play a celebration without
  first establishing the need and integration cost.

## Formatting

- Do not run a whole-file formatter (including `clang-format -i`) on this
  repository. Preserve surrounding style and format only the lines changed for
  the task. Whole-file formatting creates noisy diffs and can obscure the
  intended semantic change.
