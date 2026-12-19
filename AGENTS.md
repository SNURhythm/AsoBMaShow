# AsoBMaShow

- Unless asked otherwise, commit and push verified task changes to the current branch’s upstream. Leave unrelated changes alone.
- Work in the supplied checkout. Create worktrees under `.worktrees/` only on explicit request. Avoid files under parallel review.
- Format only changed lines. Never run a whole-file formatter.
- Opening or updating a PR from this repository into `develop` may trigger [automatic internal iOS distribution through Firebase](.github/workflows/mobile-beta-deploy.yml) without separate approval.
- All other deployments, including manual Firebase uploads, TestFlight and Play drafts, require an explicit request. Keep credentials and real env files out of Git.

## Build and test

- Reuse `cmake-build-debug`. Run one build per directory at a time. Combine targets in one invocation.
- For desktop builds use `cmake --build cmake-build-debug --target main -j 6`.
- Run the [affected test groups](docs/testing/README.md) at `-j 6`. Use the full suite for broad or uncertain impact. Review the diff for docs-only edits.
- Register tests under `area_*` in `cmake/TestGroupCatalog.cmake`. Extend existing coverage with small, isolated fixtures.
- For unexplained mass rebuilds, inspect Ninja’s `-d explain` output and `.ninja_deps`. To repair corruption, wait for an idle build directory, back up `.ninja_deps` and `.ninja_log`, run `ninja -C cmake-build-debug -t recompact`, then build twice. The second run should neither compile nor link.
- In a fresh worktree, run `git submodule update --init --recursive --depth 1` then `VCPKG_ROOT="$HOME/vcpkg" cmake --preset=debug`.

## Generated files

- Never edit `src/bms_parser.{hpp,cpp}` here. Edit `../bms-parser-cpp`, run `make clean && make test && make test_amalgamation` there, then copy both files from its `build/` to `src/`. Commit and push parser changes in that repo too.
- Use committed shader binaries. After editing `shader_src/`, run `cd shader_src && python3 make.py`. On this Mac it finds or builds `bgfx/bgfx/.build/osx-arm64/bin/shadercRelease` unless `SHADERC` overrides it.

## Mobile

Use the [release wrappers](docs/features/build-release-and-verification.md). The three deploy scripts upload unless given `--build-only`. `--skip-build` also uploads.

| Local check | Command |
| --- | --- |
| Unsigned iOS | `scripts/ios_firebase_deploy.sh --build-only` |
| iOS release tests and unsigned build | `scripts/ios_release_verify.sh` |
| Signed Android APK | `scripts/android_firebase_deploy.sh --build-only` |
| Signed Play AAB | `scripts/android_play_deploy.sh --build-only` |

- **iOS** — Use the project Ruby for Fastlane. Keep TestFlight’s `ios testflight_release` lane clean and serialized. Preserve checkout-specific Firebase DerivedData with a stable archive object root beneath it. Cache gems and Pods only. Xcode discovers `src/` automatically. Reserve `membershipExceptions` for platform and build metadata exclusions.
- **[Android](android/README.md)** — Use NDK `28.2.13676358`. Match `CMAKE_MAKE_PROGRAM` in existing Ninja builds. Default to restricted access. Sign APKs with the app key and Play AABs with the upload key. Never substitute debug keys or swap release keys.
- Keep [Android CI](.github/workflows/android-play-deploy.yml) manual and serialized. Build both artifacts once per run, then upload the APK to Firebase and the AAB as a Play beta draft. Use the runner’s Firebase login unless asked otherwise.
- Leave `ANDROID_VERSION_CODE` unset unless explicitly requested or uploading to Play locally with an unused code. Start a new CI run for a new Play code. For device downgrade conflicts, reuse the installed code with `--build-only --version-code N`. Never increment it or uninstall to bypass a downgrade.
- Keep `Utils::GetDocumentsPath` and DocumentsProvider paths identical, using `getExternalFilesDir(null)/Documents` with `getFilesDir()/Documents` as fallback. The whole subtree is exposed. Keep caches, staging, credentials and private skin state outside it. No flat-layout migration.

### Android smoke tests on this Mac

Use the SDK at `/opt/homebrew/share/android-commandlinetools` and its `platform-tools/adb`. Run `emulator/emulator` with `-no-snapshot -no-audio -no-boot-anim` plus one of these sets of flags.

- Headless — `-avd android10 -no-window -gpu swiftshader_indirect`
- Visible — `-avd Pixel_7a_API_33_GooglePlay -gpu host -feature -Vulkan`

Wait for boot and an unlocked user. Install with `adb install -r` and launch with `adb shell am start --user 0 -n com.snurhythm.asobmashow/.AsoBMaShowActivity`. OpenGL ES is valid on the emulator. Stop only the emulator you started.

## Data and services

- BMS downloads and the embedded browser are retired. Before adding, restoring or expanding access, [record operator permission](docs/features/find-bms-and-downloads.md#external-service-review-before-any-new-integration) covering AsoBMaShow, source, review date, exact method, restrictions and compliance. If blocked or restricted, stop immediately and reconfirm with the operator. Never work around the restriction.
- Expect archives of tens to hundreds of GB. Reuse indexes for browsing, sizing and review. Use only metadata for confirmation. Read only selected media and necessary forward compaction data. Skip untouched prefixes and deleted payloads. Never reread the full archive at completion.
- Batch durable writes, bound memory, scratch and recovery journals, and verify source identity for recovery. Check byte counts with sparse fixtures and time representative workloads.
- The private profile at `~/AsoBMaShow-test-fixtures/repaired-ipad-profile-2026-10-28/` has scores and replay records without replay payloads. Read its README and manifest. Test or migrate temporary copies only. Never commit or upload any of its data. Use synthetic fixtures in CI.
- Light Assist Easy = 50, Assist Easy = 100. Reserve 150 forever as an alias for 50. Use `clearLampRank<N>()` for new ranks and `normalizeClearLamp` at semantic boundaries.
- Migrate 150 to 50 in mutable scores and caches. Preserve authenticated result facts, IR snapshot bytes and fingerprints. Beatoraja skin IDs are Assist = 2 and Light Assist = 3. Compare by logical rank.

## UI and motion

- Apply [settings control rules](docs/features/settings-and-user-interface.md#choosing-a-settings-control) to new and revised controls. Preserve labels, order, saved meaning and visible selection across layouts.
- Before substantial visual work, read the [visual guide](docs/design/visual-implementation-guide.md). Use `motion-design` for choreography and `remotion-best-practices` for Remotion prototypes.
- Show moving alternatives in gameplay before implementing a new direction unless the user chose one or requested direct implementation. Keep authoring tools out of C++/bgfx. Justify any new runtime dependency and its cost.
