# Profiles and data transfer

## Intent and user flow

Profiles isolate player settings, input bindings, scores, replays, and optional
IR state while preserving a shared chart library. Users can create, duplicate,
switch, export, import, and delete profiles. Import/export must be recoverable
even when filesystem, archive, or database validation fails.

## Code map

- Profile managers, bootstrap helpers, archive code, and path utilities live
  at the `src/` root and in settings/repository domains.
- `src/scene/ProfileSettingsController.*`, profile runtime-reapply code, and
  settings scenes own user interactions and application of an active profile.
- `src/scene/ProfileArchiveWorker.*` owns asynchronous execution and typed
  completion of controller-issued archive tasks.
- Document-handoff services bridge import/export URIs across desktop and mobile
  platforms.
- Repositories and replay lifecycle code provide the profile-scoped durable
  payloads.

## Boundaries and invariants

Each profile has a versioned private directory layout. Create, duplicate, and
non-overwrite import stage their work and report the filesystem-derived
transaction outcome. Overwrite/import validation uses checksums, SQLite backup
or integrity checks, and atomic replacement so active data remains recoverable.
Profile switching rebuilds runtime services through explicit reapply hooks;
scenes do not retain stale profile-owned resources. The coordinator copies the
selected profile ID before callbacks can change the selection. It checks that
both repositories still belong to the target after refreshing caches and
activating the profile. If rollback cannot restore the original bindings and
caches, the session stays suspended until recovery succeeds.

When upgrading a pre-v14 replay database, the migration keeps the original
events, touch samples, lane-cover changes and course stages in the same database
under the `legacy_raw_` prefix. The original IDs link them to the Records
summaries. Profile transfer preserves these tables when present. If an older
release already discarded the inputs, only the remaining facts can be shown.

Profile validation rejects links to metadata, settings, input bindings,
databases, credentials and the IR cache. If startup finds an interrupted
overwrite and cannot safely inspect one of these files, it retains both
directories. This includes settings and input files that cannot be opened and
databases locked by another connection. A confirmed missing required file,
empty database or database corruption allows recovery from a valid backup.

When chart metadata needs rebuilding, score migration defers filling missing
play durations until the rebuild finishes. The retry preserves durations
recorded by new plays in the meantime.

Profile archive execution is not interruptible. Worker shutdown waits for the
transaction and import temporary-document cleanup, then discards completion.
Consuming completion joins before the scene applies it. Settings retains picker
state, generation decisions, and export staging lifetime; native export work
keeps its source owner after the scene releases its own reference.

## Verification

Use `player_profile_manager_tests`, `profile_switch_tests`,
`profile_archive_tests`, `profile_export_staging_tests`,
`profile_runtime_reapply_tests`, and profile settings/controller tests. The
controller target also exercises actual archive worker lifetime and compiled
production scene launch/completion/shutdown with controlled document effects.

## Related pages

- [Input and controllers](input-and-controllers.md)
- [Results, records, and persistence](results-records-and-persistence.md)
- [Mobile and platform integration](mobile-and-platform-integration.md)
