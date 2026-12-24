# Library and chart scanning

## Intent and user flow

The library turns chart folders, archives, difficulty tables, and imported
paths into a searchable local catalogue. Users choose library folders in the
main menu, browse/filter/sort discovered charts, and can request a rescan.
Workers list directories and parse charts in parallel. The scanner applies
ready changes through a single database writer while the UI displays progress.

## Built-in selector navigation

PLAY, COURSE, MUSIC, and IR remain reachable in narrow and portrait layouts.
PLAY omits courses; COURSE presents them directly. The two selector tabs retain
their own folder, selection, and scroll state. Music and IR are lazily created,
shell-owned scenes that retain their state and receive lifecycle, language,
input, and deferred work without becoming separate SceneManager destinations.
IR Settings returns to the shell. Profile changes retire preparation before
replacing profile data.

Chart rows stack title and artist, show a slim clear lamp and square letterboxed
jacket or placeholder, and omit redundant column headings and numeric indices.
Details stay expanded; stagefile artwork uses its decoded aspect ratio, and
Viewer/Reveal actions remain in the title overflow. Long level/key labels grow
left while staying right-aligned. Portrait hides the wordmark in both layout
and rendering. The play-options dock includes assist options without duplicate
favorite or records controls in the details overflow.

### Keyboard and controller browsing

PLAY and COURSE start with the chart list as the default for arrow keys
and scratch. Tab and Shift+Tab use the [shared control order](input-and-controllers.md#navigating-controls).
A filled folder supplies the current list. The outline marks the folder
you are browsing. Moving the outline leaves the chart and preview alone
until you open a folder.

| Action | Keyboard | IIDX-style controls (7K or either side of 14K) |
| --- | --- | --- |
| Move one row, wrapping at the ends | ↑ / ↓ (hold to speed up) | Scratch clockwise / counterclockwise |
| Jump to the first or last row | Home / End | |
| Move one screen | Page Up / Page Down | |
| Switch between folders and charts | F6 | Hold SELECT and turn to focus another control |
| Go to folders, collapse a branch, or move to its parent | ← or Backspace | Key 2 or 4 |
| Expand a branch or open a folder | → or Enter | White key |
| Play the selected chart | → or Enter | Key 1 |
| Practice / autoplay / replay | F / J / L on the default keyboard | Keys 3 / 5 / 7 |
| Cycle saved replay slots | 4 | Key 6 |
| Open or close Play Options | Ctrl or ⌘ with O | Focus Play Options and confirm |
| Switch between PLAY and COURSE | Ctrl or ⌘ with 1 or 2 | Focus a tab and confirm |
| Search | 0, Ctrl+F or ⌘F | |

Enter in search selects the first matching chart, skipping random-play
entries. Escape leaves the field, closes the filter or sort panel, clears
the current search, or goes back, depending on focus. When no row is
selected, confirm selects the first row. An empty list cannot launch a
previous chart. On the Playback Unavailable screen, confirm or go back
to return to the selector.

The active profile and music select layout determine the deck bindings.
When a keyboard encoder maps a number or function shortcut to a lane,
START or SELECT, the deck binding takes precedence in the built-in lists.
On the default 7K keyboard the lanes are S, D, F, Space, J, K, L. Tap or
hold a Shift key to scratch. For an analog deck, bind both turntable
directions in Input settings. In 9K, keys 4 and 6 move, 3 goes back, and
5 or 7 opens a folder. Chart actions are 5 for play, 7 for practice, 1 for
autoplay, 8 for the next replay and 9 for replay. As in beatoraja, replay
with no saved slot starts normal play. If the library cannot check for
replays or resolve a saved slot, it opens Records. On the course start
row, the practice key starts the course normally.

#### Held option panels

With a list focused, hold START (default Q), SELECT (W), or both (also
the number 5). Press a lane while holding the modifier. Release to return
to the list. A manually opened Play Options dialog stays open after release.
Course limits and disabled choices still apply.

Hold SELECT and press lane 5 (W+J) to mark processed notes in compatible
gameplay skins. SELECT with lane 6 (W+K) toggles BPM Guide. The other
lanes have no action while only SELECT is held.

| Lane | START | START + SELECT or 5 |
| --- | --- | --- |
| 1 | Next P1 option | Toggle BGA on or off |
| 2 | Previous P1 option | Gauge auto-shift |
| 3 | Gauge | Automatic timing adjustment |
| 4 | DP Normal / Flip | Decrease duration |
| 5 | Hi-Speed fix | Timing −1 ms |
| 6 | Previous P2 option | Increase duration |
| 7 | Next P2 option | Timing +1 ms |

Turn the scratch with START held to cycle pacemaker targets. The Up and
Down arrows work too. In 9K, use START with 8 or 9. The built-in selector
keeps both DP sides linked until you choose a P2 option explicitly.

#### Other selector shortcuts

Use 1 to cycle key modes, 2 for sort order, 3 for long-note mode, 6 for
Settings, 8 for the chart’s folder and 9 for its readme. F2 refreshes the
selected chart’s folder or a highlighted difficulty table. F3 reveals the
file. Ctrl+F3 copies MD5 and Ctrl+Shift+F3 copies SHA-256. F9 toggles the
chart favorite and F11 opens rankings. Rival selection, song review flags
and directory autoplay belong to the skinned selector.

On standard gamepads the west button switches panes, north opens options,
and Back switches PLAY and COURSE. The shoulder buttons cycle all tabs.
Profile bindings override individual gamepad buttons. Ctrl or ⌘ with 1–5
selects a tab directly.

## Difficulty labels and recent improvements

Chart schema 17 normalizes the MD5 and SHA-256 fields in legacy difficulty
entries and courses. The upgrade preserves chart metadata and archive indexes.
Table imports normalize the same fields before saving them.

The selector looks up labels for up to 256 songs at a time using the active
library's hash indexes. All pages of a label lookup share one SQLite snapshot.
SHA-256 labels come first, followed by any additional MD5 labels. Recent lamp
and score folders fetch chart records directly by hash. Each installed path
counts once, including charts inside archives and Android document trees.

## Artist notes (Readme)

Choose a chart, then **Reveal → Readme** to read its artist notes in the app.
The custom selector's chart menu and skin event 17 (`open_document`, including
its readme shortcut) use the same reader. A filename dropdown switches between
notes; an Encoding dropdown corrects ambiguous Japanese/Korean legacy text.
The text wraps and scrolls, and Close or Back/Escape returns to selection.

Following beatoraja, discovery includes every immediate `.txt` sibling of the
chart, ignoring extension case. It does not require a `readme` filename or search
nested folders. Local files, indexed archives, and Android SAF folders are
supported. Archive discovery uses metadata and reads only the chosen document.
UTF-8, BOM-marked UTF-16, CP932, and CP949 are supported; the reader reports empty,
unreadable, oversized (over 1 MiB), and excessive-file (over 1024) cases.

## Code map

- `src/repositories/ChartRepository*` owns chart metadata queries and schema.
- `src/repositories/ChartScanStore*` owns scan checkpoints and archive-cache
  persistence.
- `src/ChartLibraryScanner*`, `src/ChartScanWorkScheduler*`, and archive
  helpers implement bounded discovery, parsing, ordering, and cancellation.
- `src/archive/TemporaryCache.*` owns materialized archive-media storage and
  protected cleanup; `ArchiveFile.*` supplies the current root and identities.
- `src/scene/SettingsCacheMaintenance.*` owns asynchronous Settings cleanup and
  measurement; the scene consumes typed results and formats their presentation.
- `src/archive/UnzipOutput.*` owns extraction budgets, bounded output buffering,
  and writer lifetime independently of backend decoding.
- `src/archive/IndexBuildCoordinator.*` owns per-key build admission and waiter
  outcomes; the archive facade retains cache validation and retry policy.
- `src/scene/MainMenuLibrary.*`, `MainMenuScene.*`, and chart-list views
  present the catalogue.
- `MainMenuPreviewController.*` owns preview scheduling and deferred release;
  `ChartPreloadWorker.*` supplies the shared debounced, latest-request worker.
- `SettingsLibraryTask.*` owns the exclusive table/folder job and typed updates.
  Difficulty-table import and URL completion retain their existing operation
  and repository boundaries.

## Boundaries and invariants

Workers may parse files and prepare batches but do not mutate the scan
database. Ordered scanner application owns SQLite mutation, progress, and
checkpoint updates. Archive caches are performance hints, never substitutes
for validated chart metadata. A completed or cancelled scan must release all
queued work before the scene discards its lifecycle owner.

Chart metadata is shared across profiles; player settings, scores, and replay
data are not part of the library database contract.

Main Menu keeps the selected chart because normal Start can reuse it. Preview
cancellation returns promptly; deferred media release runs after loading on the
worker. A replacement preview withdraws pending release. A handoff joins preview
work without unconditionally releasing the selected chart. Cleanup and
destruction join replay/export preparation before preview work, while callback
dependencies remain alive.

Chart previews default to a timing-based highlight with a 300 ms fade-in.
The detector scores sustained placed-note and background-sound activity over
12-second windows at measure boundaries, excluding the intro and late outro.
Placed notes count even without keysounds; silent long-note tails do not add
extra attacks. Placed notes and BGM events have equal activity weight. A bounded
density-rise bonus favors entrances where both six-second halves remain busier
than the preceding six seconds, with a soft preference for the chart's middle.
The bonus contributes at most one sixth of the base score, so sustained activity
remains dominant. Sparse bins keep analysis linear in chart data, without audio
decoding or duration-sized allocations. Short or uninformative charts fall back
to the beginning. This is an activity estimate, not chorus recognition. Beginning preserves the original
start and leading-silence trimming. Preview File uses the shared library metadata
to loop the authored `#PREVIEW` asset or a scanner-discovered `preview*` file;
missing/unreadable files use the configured Highlight/Beginning fallback.
The built-in selector drives BGA from absolute consumed chart frames for
synthesized previews. Authored preview files have no chart-time alignment, so
BGA is not advanced. Both synthesized and authored previews drive the built-in
jacket pulse and spectrum from audible output, including playback gain and mute.
Highlight preparation probes bounded WAV/FLAC metadata and Ogg head/tail data to
skip expired past sounds before PCM decoding. Durations still unknown after the
probe use a 60-second overlap lookback for Ogg and 15 seconds for other formats;
known and cached longer tails remain. Ogg is identified from its header rather
than its filename. PCM WAV bounds conservatively include bytes after the first
data header, so trailing metadata does not require seeking through a deflated
payload or turn a known long track into an unknown duration. These are lookback
limits, not playback-duration limits.
Later instances of the same sample remain scheduled. ZIP probes reuse the cached
index and directory, reading at most 128 KiB per past asset and inflating at most
a 64 KiB prefix. Stored ZIP entries support random head/tail reads; larger
Ogg files inside deflated entries use the unknown-duration fallback because
reaching their tail would require full inflation. Opening/overlapping ZIP sounds
are extracted first; the remaining sounds still warm through the indexed batch
pipeline. Other archives inspect already-extracted bytes. Deferred encoded data
stays capped at 8 MiB. Expired native PCM still warms for gameplay, but needs no
preview resampling unless the sample plays later.
Custom selectors reuse preloaded output PCM, including sounds retained when
changing difficulty, and drain previews before gameplay. Converted source buffers
are released per asset. BMSON cuts all dependent slices from one original source
before releasing it. Repeated gameplay preparation reuses each slice whose source
identity and cut definition are unchanged. Only missing or changed slices require
another original-source decode through the existing archive batch path; all
required keysounds from that source are populated before releasing its PCM.

Temporary media writes and cleanup share one mutation lock. Cleanup uses the
current platform path normalizer to protect active top-level cache entries;
usage measurement remains best-effort and does not block writes or cleanup.
Bulk library extraction shares byte, entry, and free-space budgets across archive
writers. Extracting one selected archive has no fixed expanded-byte or entry-count
quota; free-space checks, path validation, cancellation, and output buffering remain.
With libarchive available, fallback extraction (including unsupported direct ZIP
methods) streams output in chunks instead of rejecting entries above 64 MiB.
On builds without a chunked fallback backend, the whole-entry fallback retains a
memory bound for bulk operations and allows oversized entries for a selected
archive. Output streams remain owned until queued writes finish; the pipeline
joins before its guard and cancellation dependencies are released. The archive
workflow retains path reservations, recovery markers, and output publication.

Index-build waiters retain the outcome of the build they joined even when a
later request starts another build for the same key. Cancelling one waiter does
not cancel the builder or other waiters. Builder abandonment publishes failure,
and cache publication precedes successful completion. Checkpoints run outside
the coordinator mutex; data-cache locks remain outside the coordinator.

## Archive chart read budgets

The scanner's 16 MiB in-flight chart budget is a scheduling target, not a
maximum chart size or archive size. Concurrent reads explicitly use
`ConcurrentReadMemoryPolicy::AllowSingleOversizedEntry`: one oversized entry
can be extracted and parsed while all other entry reservations wait. Empty
entries also hold a reservation until their callback finishes. The default
`Strict` policy remains available to callers requiring a hard entry-buffer limit.
Chart audio loading also opts into the oversized-entry scheduling policy.

| Archive family (including extension aliases) | Chart extraction path |
| --- | --- |
| ZIP, CBZ | Direct miniz workers for supported methods; stored entries reserve output bytes, deflated entries reserve output plus compressed scratch. Unsupported methods use the scanner's serial fallback. |
| Non-solid RAR4, CBR | Independent unarr readers, when that backend is available. Each reserves its output bytes. |
| RAR5, CBR | Solid archives and batches up to 512 MiB use one SDK handle. Larger non-solid batches use independent SDK readers. Both respect the scanner's oversized-entry policy. |
| Solid RAR4 or unavailable random-access backend | Serial streaming fallback. |
| 7z, CB7, ZIPX, LHA/LZH | Serial SDK extraction, with libarchive fallback if unavailable; solid-block dependencies are preserved. |
| TAR and gzip/bzip2/xz/zstd variants | Serial libarchive fallback. |

Serial chart parsing already admits a single oversized chart. Its queue
budget and concurrent entry reservations exclude decoder dictionaries,
parsed metadata, and memory retained by consumers. These are not process-wide
memory caps. Bulk extraction and explicitly bounded reads retain their separate
limits.

Regression coverage includes oversized stored/deflated ZIP, RAR4, small and
solid RAR5, and a compact RAR5 fixture with more than 512 MiB of expanded data
to exercise parallel SDK extraction. Tests also check cancellation, strict
rejection, exact-budget stored ZIP reads, 7z/compressed TAR fallback, and an
end-to-end scanner batch containing a 17 MiB chart.

## Verification

Start with `chart_library_scanner_tests`, `chart_scan_work_scheduler_tests`,
`chart_repository_tests`, `chart_record_filters_tests`, and
`difficulty_table_*_tests`. Preview ownership is covered by
`chart_preload_worker_tests`, `main_menu_preview_controller_tests`, and the
Main Menu preview/Records lifecycle fixtures. For the scheduler's detailed operating model, see
[`src/ChartScanWorkScheduler.md`](../../src/ChartScanWorkScheduler.md).
Temporary-media storage is covered by `temporary_archive_cache_tests` and the
private-root integration case in `archive_file_concurrency_tests`.
`settings_cache_maintenance_tests` covers the Settings job lifecycle, stale
completion rejection, and application-thread handoff using the real cache.
`unzip_output_tests` directly covers output policy, cancellation, failures,
backpressure, and destructor joining; backend extraction/recovery cases remain
in the archive concurrency tests.

## Related pages

- [Find BMS and downloads](find-bms-and-downloads.md)
- [Results, records, and persistence](results-records-and-persistence.md)
- [Settings and user interface](settings-and-user-interface.md)

`archive_index_build_coordinator_tests` directly covers admission, per-flight
outcomes, cancellation, exceptions, retries, and builder ownership.
