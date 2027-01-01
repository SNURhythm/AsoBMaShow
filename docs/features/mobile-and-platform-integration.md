# Mobile and platform integration

## Intent and user flow

The Android and iOS applications host the portable C++ runtime while supplying
platform permissions, storage/document access, lifecycle callbacks, media,
input, and package-specific release behavior. Desktop builds retain equivalent
portable behavior without taking a mobile dependency.

## Code map

- `android/app/src/main/java/com/snurhythm/asobmashow/` contains the Activity,
  document handoff, service, and Android-specific integration.
- `ios/Xcode/AsoBMaShow/` contains the Xcode target, native bridges, Fastlane,
  CocoaPods, and Apple resource packaging.
- `src/AndroidNatives.*`, `src/iOSNatives.*`, `src/platform/`, and platform
  branches in input/IR/media domains expose narrow portable interfaces.
- Document-handoff request and write-lease helpers coordinate imports and
  exports without making Android or iOS APIs leak into scenes.

## Boundaries and invariants

Platform code converts OS callbacks, URIs, and permissions into explicit
portable operations. Persisted URI access needs the minimum required grant.
Android export requires an empty, lockable regular file and a non-truncating
descriptor with append support. The lock is advisory. Append mode preserves
concurrent writes, and an unexpected size fails the export. Providers without
these capabilities require a new local destination. Interrupted exports may
leave partial data because reopening a URI to clear it could erase someone
else's changes. The original profile and replay remain available for retry.
Mobile storage paths remain private unless a deliberate user-selected location
is represented through a platform document contract. iOS source membership is
filesystem-synchronized; follow the repository instructions instead of adding
ordinary sources manually to Xcode project metadata.

Android's DocumentsProvider exposes the whole user-visible Documents subtree,
including BMS, databases, profiles, skins, and exports. It shares the native
path under external-files/Documents, with internal-files/Documents as fallback.
Application startup chooses the container for the process and passes that same
path to native code. If the chosen external volume disappears, Files stops
exposing the root and the Activity shuts down through SDL. Reconnecting the
same volume restores access. A new process can select the internal fallback.
An internal session also stays on its selected root until process restart,
even when external storage becomes available again. Neither session merges
profiles or substitutes replay files from another volume.
Caches, import staging, credentials, and private skin state stay outside it.
Provider mutations validate containment, names, root protection, and symlinks.
BMS edits coalesce until writers close and the app resumes, then request a
normal library refresh; pending changes survive process restarts. Other edits
do not trigger scanning. This testing layout has no migration from the earlier
flat files root. Restricted-file access is the default flavor; all-files access
is explicit. Current archive import choices are described in the retained
[SAF archive specification](../superpowers/specs/2026-10-08-android-archive-reference-import-design.md).

## Verification

Use Android Java unit tests, `platform_document_handoff_tests`, Android/iOS
release workflow tests, and the platform build-only commands in the
[build guide](build-release-and-verification.md). For emulator testing and
distribution precautions, follow `AGENTS.md`.

## Related pages

- [Profiles and data transfer](profiles-and-data-transfer.md)
- [Input and controllers](input-and-controllers.md)
- [Build, release, and verification](build-release-and-verification.md)
