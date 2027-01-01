# Gameplay skins

## Intent and user flow

Desktop builds can load Beatoraja-compatible Lua gameplay skins alongside the
built-in playfield. Users manage packages and configuration in Settings, select
an eligible skin for a chart, and receive an explicit failure page when a
selected skin cannot safely prepare or render. Android intentionally defaults
this optional feature off.

Each custom gameplay skin has independent **FAST/SLOW** and **+/- ms** dropdowns
before its catalog options in settings and live preview. Both offer the built-in
skin's thresholds: PGREAT or below, GREAT or below, GOOD or below, BAD or below,
and Off. Both default to GREAT or below, including for existing profiles, hiding
early/late labels and numeric timing on PGREAT.
Choices are saved per skin, gameplay mode, and presentation orientation.

FAST/SLOW filters compatible early/late conditions. The millisecond condition
filters numeric properties 525–527 for all three judge regions, using the
renderer’s hidden-value sentinel when excluded. The skin's own display options
and animation still apply (for LR2, enable Judge Detail → +-ms). These controls
do not add a timing display to skins that do not draw one; custom Lua displays
that compute timing without those properties are outside this filtering.

## Decide screen

In **Settings → Appearance & skins → Selected skin**, choose **Decide** to
pick a Beatoraja type 6 Lua, JSON or LR2 skin. For packages imported before
Decide support, run **Rescan** under **Packages & troubleshooting** first.
The built-in choice keeps the usual loading screen and starts play as soon
as the chart is ready.

In both selectors the selected Decide skin replaces the built-in loading
screen. Its timer runs while the chart and audio load, including for replays.
Watch shows the recorded gauge, lane options and DP flip from the first
frame. G-Battle uses the recorded lanes with your current gauge.
Single-play charts ignore the saved 2P modifier and DP flip. On double-play
charts, a manual lane assignment covers both sides, so the 2P modifier is
skipped.

If you skip or the timer expires before loading finishes, the skin keeps
animating until gameplay is ready, then fades out. Courses show Decide once.
Folder autoplay shows it for each song.
Once the skin accepts input, press Enter or tap an empty area to skip.
Press Escape or hold Start and Select together to return to the selector.
Both actions honor the skin's fadeout. If a skin fails to load or render,
the app records a diagnostic and continues without changing the selection.

## LR2 keyboard lane numbering

For type 16 and 17 skins, place the AsoBMaShow extension
`#ASOBMASHOW_LANES,26` before any note sources or destinations to use
one-based numbers for all 26 lanes per player. Use the same lane numbers for
`#SRC_NOTE`, long notes, mines and `#DST_NOTE`.

| Player | Keys | Wheel directions |
| --- | --- | --- |
| 1 | 1–24 | 25, 26 |
| 2 (type 17) | 27–50 | 51, 52 |

Without that line, the existing decimal slots still apply, including slot 11
for the second player's first key. The extension affects skin presentation only.

## Code map

- `src/skin/` owns feature gating, selection, lifecycle, settings, package
  paths, commits, safety policy, and presentation types.
- `src/skin/beatoraja/` implements Lua host bindings, manifest validation,
  model normalization, resource handling, and 2D rendering.
- `src/scene/play/GameplaySkinSessionFactory.*` and presentation coordinator
  code create chart-lifetime sessions without giving the scene direct renderer
  ownership.
- `src/scene/GameplaySkinSettings*` presents package and configuration work.
- `src/scene/DecideLoadingOverlay.cpp` draws the selected skin and holds
  the prepared launch. `DecideSkin.cpp` supplies song data and input to the
  skin. `DecideTimeline.h` advances the input, scene and fadeout timers.

## Boundaries and invariants

Package preparation and commit are transactional; profile configuration writes
are queued and durable. Lua/runtime file access follows the selected package
root and current safety policy. A selected-skin failure is distinct from an
intentional built-in selection: it must not silently change the user's chosen
presentation. Skin sessions consume prepared playfield state and do not become
the authority for judging or result persistence.

## Verification

Use the `lua_skin_*`, `play_skin_*`, `skin_*`,
`gameplay_skin_*`, and `beatoraja_skin_*` test targets. External compatibility
and acceptance evidence remains in [the skin references](../skin-compat/).
To check an extracted Decide skin with a sample chart and a headless render
backend, run
`cmake-build-debug/play_skin_session_tests --decide /path/to/package relative/decide.luaskin`.

## Related pages

- [Gameplay and scoring](gameplay-and-scoring.md)
- [Settings and user interface](settings-and-user-interface.md)
- [Build, release, and verification](build-release-and-verification.md)
