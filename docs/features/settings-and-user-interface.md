# Settings and user interface

## Intent and user flow

Scenes provide the main menu, chart viewer, settings, music player, gameplay,
results, and supporting overlays. Settings exposes profile-scoped preferences
for input, audio/video, Internet Ranking, gameplay options, tables, and skins.
Views are reusable layout/rendering components, not owners of application
transactions.

When All Songs is empty, **Browse difficulty tables** lists tables with charts
and shows each chart count. If only one table has charts, it opens directly.
Choosing a table expands its levels and loads its charts in the song list.
For eligible missing charts, **Download** replaces **PLAY**. The newcomer tour
previews that button without starting a [GingerRush download](find-bms-and-downloads.md).
Local import stays available and becomes the primary action when no table has charts.

When indexing finishes, the built-in selector updates the selected chart's
details and switches **Download** to **PLAY**. If the player kept that chart
selected during the download, its preview starts once, even if a list update
temporarily hid the row. The list centers the new row only if the old row was
visible. Moving the selection, even away and back, cancels both the automatic
scroll and the preview. A search or filter can hide the installed row while
its details and **PLAY** remain available.

The built-in selector's **Scroll** shortcut opens **Scroll Speed** in Play
Options. It edits the same profile-wide Visible Time as Settings, in the
selected Green Number or millisecond unit. Shorter times make notes scroll
faster. The compact controls step by 10, accept a typed value and reset to
400 green (667 ms). With Fixed Hi-Speed off, the shortcut shows the active
Hi-Speed multiplier. A NO SPEED course keeps the saved duration untouched.

Under **Assist**, check **DRAG** and **BPM GUIDE** separately or together.
Uncheck both to turn these aids off. The BPM GUIDE shortcut also leaves DRAG
unchanged. DRAG always counts as an assist, while BPM GUIDE alone counts
only on charts with BPM changes.

**Song Playback Rate** is a separate assist. **Pitch Shift** and **Time
Stretch** both change tempo from 50% to 200% in 5% steps. Pitch Shift changes
pitch with tempo and remains the default. Time Stretch preserves pitch.
A rate other than 100% counts as an assist in either mode. Courses retain
their required rate. Practice saves its own rate and mode with each preset.

The built-in PLAY selector lists Random Select, No Play Random Select, and
Failed Random Select above the songs whenever each choice is available.
Choose a row and press Play to start a matching chart. The row stays selected
on return as long as it still has eligible charts.
Candidates come from the current folder and active search/filters, including
favorites, difficulty tables and levels, and temporary same-folder views. Random
Select appears with at least two candidates; No Play and Failed appear with at
least one. Missing charts, solid archives, and courses are excluded. No Play uses
the active profile's play count; Failed uses its best clear lamp in the selected
long-note mode. A cleared chart with a failed score attempt is not a Failed candidate.

The built-in selector's All Songs, Favorites, difficulty-table and level folders
show the weakest best clear lamp among their available charts in the selected
long-note mode, following beatoraja's folder-lamp rule. Failed is red; any unplayed
chart or an empty folder leaves the lamp unlit. Missing table downloads do not
lower the lamp, but still appear in the No Play filter counts. Favorites lamps
refresh when a chart is added or removed.

The built-in selector's Key Mode dropdown uses the skin settings' categories:
4K, 5K, 5K1S, 6K, 7K, 7K1S, 8K, 9K, 5KDP, 7KDP, 24K, and 48K, plus All.
It filters the current folder and random candidates alongside the other criteria.
The 5K/7K categories require no stored scratch or long-scratch notes; 5K1S/7K1S
require either kind, matching chart-list labels. This leaves canonical chart
key modes and gameplay scratchless policy unchanged. All removes the restriction,
and Show Same Folder clears it along with the other filters.
The filter panel scrolls within half the song column's height, preserving chart
list space in short landscape windows. Dropdown menus use the overlay layer.

## Pacemaker display

Play Options offers three **Pacemaker Display** modes, saved per profile:

- **Pace** (default): current EX score minus the target's score at the current
  chart progress, including the existing BEST ghost progression when available.
- **Score -**: maximum attainable final EX score minus the final target. This
  starts with the remaining margin and includes deferred classic-LN judgements.
- **Score +**: current EX score minus the final target.

Positive differences mean ahead of target in every mode. Score modes display
their difference from the start; Pace retains its existing first-note behavior.
The modes apply to the built-in HUD, skin target-difference numbers, and replay
presentation. They change display only; Quick Retry still uses the same final
targets and reachability rules.

## Quick Retry

Play Options offers **Quick Retry** (Off/On, default Off) and **Randomization on retry**
(Keep/Reshuffle, default Keep). Keep preserves the current random layout; Reshuffle
uses the normal retry path to generate another layout. The child options are grouped below
the master switch with indentation and a vertical rule. Three condition checkboxes—**Gauge**, **Pacemaker Target**, and
**Goals**—default checked. **Retry when** offers **Any fails** (default) and
**All fail**. All preferences are saved with the profile. Child controls are
disabled while the master switch is Off; unchecking all three conditions prevents
automatic retries even with the master switch On.

With Quick Retry enabled, the built-in selector's Play button uses a borderless amber
warning treatment and shows the selected chart's concrete hurdles in small text,
such as **Keep HARD + AAA** or **Keep HARD or AAA**. Comparable requirements collapse
to the strictest hurdle for **Any fails** and the easiest hurdle for **All fail**.
A plus joins hurdles
that must all remain reachable; **or** separates alternative ways to keep the
attempt. Unfinished goal alternatives retain that meaning when combined with
gauge and pacemaker requirements. Physical gauge checks stay separate from lamp
goals when auto-shift or assists make them different. Course launches keep the
ordinary button. With no concrete chart selected (including Random entries),
the button shows shared gauge and numeric pacemaker settings, such as
**Keep HARD + AAA** or **Keep HARD or AAA**. When Goals is enabled, its unresolved
conditions appear as **Chart goals**, for example **Keep HARD + AAA + Chart goals**
or **Keep HARD or AAA or Chart goals**. Goals alone displays **Keep Chart goals**.
Chart-specific BEST scores remain unresolved until a chart is selected.
Selecting a chart restores the complete, filtered summary.
The summary excludes requirements disabled by gameplay's startup eligibility
check. If eligibility depends on long-note recovery unavailable in chart metadata,
it shows that targets depend on the chart rather than an estimated hurdle.
The custom selector's toolbar also adds an amber warning icon beside Play Options
while Quick Retry is enabled.

During ordinary single-chart manual play, **Any fails** restarts as soon as one
enabled condition group becomes unreachable with the best possible remaining
judgements. **All fail** waits until every enabled, available condition group is
unreachable. Disabled conditions and unavailable targets do not count. The gauge
requirement works even without a pacemaker or unfinished goals. It uses the
selected gauge for Off and Continue,
and the effective lower-bound gauge for Select-to-Under and Best Clear.
Survival-to-Groove permits either the selected survival gauge or its Normal
fallback to clear. Assist lamp caps do not change the physical gauge requirement.

Pacemaker Target uses the selected numeric pacemaker's final EX target. The Goals
condition considers all unfinished score and lamp conditions for this chart and long-note
mode, independently of the pacemaker selection. **GOAL** pacemaker selections are
governed by the Goals checkbox, not duplicated as a single pacemaker condition.
Within Goals, conditions are alternatives: an impossible score does not end an
attempt that can still earn an unfinished clear lamp, and vice versa. Conditions
already fulfilled by saved results are excluded. In **Any fails**, the three enabled
groups trigger independently: an unreachable
required gauge retries even if a score or goal remains reachable. In **All fail**,
a reachable or already achieved score/goal keeps the attempt going while that
group is enabled.

The check includes deferred classic-LN head judgements, remaining HCN recovery,
gauge auto-shift, and assist lamp limits. Requirements already impossible before
play are disabled independently, avoiding restart loops without disabling other
reachable requirements. Replay, autoplay, practice, course,
and mid-chart starts do not use Quick Retry. Automatic retries follow the same
attempt reset behavior as manual retries and do not save discarded attempts.

Goal conditions compile once per attempt to the lowest unfinished EX target and
lamp rank; the numeric pacemaker retains its own EX threshold. Runtime checks do
not iterate goals or remaining notes: they compare those thresholds and the
required gauge using the fixed gauge table. Pending classic-LN judgements
and remaining HCN recovery are maintained as per-note contributions during the
existing judgement/gauge updates. Snapshot publication only copies their cached
aggregate; it does not rescan the chart on input. The fallback controller also
keeps cached totals. Gauge prediction uses a conservative rounding bound instead
of simulating every remaining perfect hit near a clear border.

## Audio timing profiles

Audio offset, visual offset, and the Input Trigger / Auto Timed keysound rule
are saved separately for Bluetooth and non-Bluetooth outputs in each player
profile. Existing settings (including legacy config imports) seed both categories.
Edits then affect only the current category. Audio diagnostics shows that category.
Audio Offset, Visual Offset, and Input Audio headings show a Font Awesome Bluetooth
mark when that profile is active. Count-in has its own section and remains shared
between audio profiles.

Selection follows the actual output route. Songs and calibration retain the
category they started with; new attempts and menus can select the new category.
Finishing a timing text edit also precedes switching. Unknown, disconnected, or
mixed routes retain the current category. Replay/practice keysound overrides
remain separate from the normal-play rule.

Detection uses AVAudioSession on iOS, the active AAudio device on Android,
CoreAudio transport on macOS, audio sessions and hardware ancestry on Windows,
and PipeWire node links/device metadata on Linux (including PipeWire JACK).
Custom virtual routes without identifiable hardware remain unknown. Linux builds
require the system PipeWire development package (`libpipewire-0.3-dev` on Debian/
Ubuntu); native JACK without PipeWire transport metadata remains unknown.

## Application appearance and responsive layout

`src/view/AppTheme.h` shares the selector's typography and palette across
built-in screens: Roboto Condensed with CJK fallback, square controls and
artwork, and flat sections divided by rules. Application scene and modal
backgrounds are opaque in both themes. BGA-facing selector and gameplay HUD
surfaces retain explicit translucency; modal scrims dim surrounding content.
Background fills cover the full window, with safe-area insets applied to content
and controls. Gameplay lanes, user-authored skins, and semantic judgement,
gauge, rank, and graph colors retain their own presentation contracts.

Actions use semantic categories: neutral, primary, confirmation, information,
data transfer, caution, and destructive. Normal, hover, pressed, and disabled
states retain readable labels. Compact profile and replay actions keep localized
captions alongside icons; destructive confirmation keeps explicit text.

`src/rendering/ResponsiveUi.h` chooses compact built-in menus when the shorter
available dimension is below 600 density-independent points, using display
scale rather than device identity. Gameplay and custom skins keep their design
coordinates. Compact layout preserves simultaneous library, songs, and details
views, narrows panels, and hides secondary artwork/summary content. Essential
actions retain 44-point touch heights. Wider windows restore ordinary panels;
dialogs fit safe areas and scroll. Empty or hidden text viewports must not paint
outside their clip.

The built-in gameplay title includes the chart subtitle. It shrinks from 26 to
18 logical units to fit the available width, then uses a clipped marquee if the
combined title still overflows. Shorter titles retain their normal size.

The compact landscape dock gives options and primary actions one shared height.
Its backgrounds extend through the bottom safe area while content stays padded
above it. Rotation restores the ordinary layout. Settings uses a navigation
rail on wide screens and a section dropdown in portrait; Music and IR share the
selector's workspace boundaries without redundant page headers. Results lead
with the current score; practice keeps Start outside scrolling content.

## Settings organization

Navigation follows this order: Profiles, Input, Calibration, Scroll & visibility,
Background, Appearance & skins, Audio, Display, BMS Library, Difficulty Tables,
IR, General, Legal. The header keeps the active profile visible and offers a Font
Awesome magnifier button. It opens a full-screen search view with only the input
and Back button in its top row, without the settings title or profile information.
The input activates automatically. Back closes search,
and choosing a result opens its settings editor. Search matches
translated section and setting names plus aliases such as `±ms`, `lane cover`,
and `keybomb`, and opens the corresponding editor without changing a saved skin
selection. Filtering retains the input and its composition/focus. Conditional
search rows use `view_visibility::setLayoutVisible` to update rendering/input
visibility and Yoga layout together, including the no-results label.

Metal uses a fixed pool of three drawable buffers to preserve display
throughput. Buffer count is not a user setting.

- Profiles shows the active profile first, other profiles next, then creation
  and import/export tools.
- Input shows profile-wide settings above the scope selector. Note priority,
  [chattering prevention](input-and-controllers.md#chattering-prevention),
  touch indicators, and iPad gesture reminders apply to every key mode and
  device in the profile. In the scoped section,
  key mode selects touch/virtual-controller layouts and bindings; player and
  device select bindings. Touch and virtual-controller editors precede bindings,
  and the input monitor follows the binding list.
- Calibration contains audio and visual calibration offsets.
- Appearance & skins opens **Selected skin**, with separate destinations for
  **Built-in appearance**, **Shared overlays**, and **Packages & troubleshooting**.
  Built-in HUD owns judgement/combo text, FAST/SLOW and millisecond conditions,
  the built-in indicator layout, and gauge position. Shared overlays owns the
  application's indicator styling and judgement counter; skin editors link to
  this common editor instead of duplicating those controls.
  Custom-skin FAST/SLOW and ±ms conditions precede Skin options and Framing.
  The skin must enable its display separately; LR2's Judge Detail → +-ms enables
  its application timing overlay, while skin-authored timing may differ. Both
  conditions default to GREAT or below and do not modify built-in HUD preferences.
- Built-in appearance has Lane, Notes, Effects and HUD tabs. Lane groups width,
  length, angle, scratch position, opacity, and judge/measure lines; Effects
  groups beams and keybombs. Scope labels distinguish per-mode styling from
  shared layout geometry/beam length and from the HUD shared by all built-in
  modes. Shared-overlay labels explicitly cover all skins and modes in that
  orientation. Custom-skin labels identify skin, screen/mode, and orientation.
  Numeric controls use the same decrement, editable value, increment and reset
  rows in settings and preview. Built-in and shared-overlay editors remain
  accessible without custom-skin services.
- Scroll & visibility contains preview, visible time, lane covers and visibility
  aids. Visible time, automatic speed adjustment and visibility flags are
  profile-wide; covers are orientation-specific. Background groups BGA playback,
  aspect, brightness and blur.
- Reset section and Copy from landscape/portrait require confirmation naming
  the section and destination scope. They replace only that section, using
  destination-orientation defaults for reset and clamping copied geometry to
  that orientation's limits. Mode-specific appearance preserves other modes.
  Custom-skin timing/options/framing actions use the same skin and mode; missing
  source preferences mean defaults, and catalog changes pass through validation
  and activation. Lane-cover actions leave profile-wide scroll preferences alone.
- Package installation, sound-set paths, toolbar visibility, safety policy,
  invalid entries and diagnostic history live under Packages & troubleshooting.
  The selected skin's hashes, package metadata, revalidation and removal are
  under Details / Troubleshooting. Actionable diagnostics stay visible, and
  operations retain their blocking progress/error dialog.
- Audio includes independent 0–100% Non-gameplay SFX (KOMBO, menu cues and
  device reminders) and Gameplay SFX (Full Combo/Perfect/Max and Quick Retry)
  controls. Both default to 100%, apply immediately, and also follow Master.
  They do not change chart BGM/keysounds, previews, or skin-authored music.
- Audio starts with volumes and input sounds/count-in, followed by device,
  sample rate/buffer settings, and test sound/status. Mono audio in Audio Output
  defaults to Off; turning it On immediately averages the left and right channels
  into both ears for gameplay, chart previews, and interface sounds.
  The choice is saved with the profile.
- Display retains orientation and platform display controls.
  iOS keeps `UIRequiresFullScreen` enabled to preserve explicit orientation
  control in iPad Windowed Apps mode. On iOS/iPadOS 27, this compatibility mode
  requests discrete resizing that honors supported orientations; it does not
  prevent window resizing. The deprecated flag remains a compatibility
  workaround, and Direct Metal presentation must be verified separately.
  See [Apple's migration guidance](https://developer.apple.com/documentation/technotes/tn3192-migrating-your-app-from-the-deprecated-uirequiresfullscreen-key).
  On iOS, it also offers a saved **Improved frame pacing** On/Off control,
  which uses CAMetalDisplayLink internally.
  It defaults to On for new profiles and profiles without a saved preference.
  An explicit saved Off remains an override.
  Off uses ordinary Metal drawable acquisition, SDL's high-refresh request and
  the existing frame cap. On enables Metal display-link scheduling in gameplay
  (including preparation and in-game pauses), lane preview, and offset calibration.
  Other settings screens, menus, and results use ordinary rendering. Preview and
  calibration keep their existing orientation behavior; gameplay still detaches
  the link before releasing its orientation lock.
  Acquiring or reattaching the link first presents an ordinary frame and waits
  for its displayed callback. UIKit rotation suspends the link until the
  transition ends. Unsupported frame caps and interrupted callbacks still use
  the normal fallback.
  If an eligible scene loses application activity, ordinary rendering resumes
  immediately on return. Explicit gameplay Resume, Retry, Retry Same, and course
  restart request recovery; reopening lane preview or calibration does too.
  Recovery preserves an already healthy link and respects the saved Off setting.
  There is no timed foreground reattachment. Entry or recovery requested while
  the application is inactive stays on ordinary rendering until another explicit
  request or entry while active.
  A missing ordinary-frame display callback is retried after one second, with
  obsolete callbacks ignored.
  During active rendering the game periodically checks that display-link frames
  reach the screen. If a check goes unconfirmed for 500 ms, the game switches
  to timer pacing. It retries the link once after an ordinary frame reaches the
  screen and at least one second has passed. A second such stall keeps timer
  pacing until a new scene or an explicit recovery request such as Resume or
  Retry. The saved preference stays unchanged. An isolated missed display-link
  callback does not count toward this limit.
  The Simulator uses the ordinary path because it lacks that display callback.
  Some iPads use Composited presentation with this option enabled. The game cannot
  query Direct/Composited through a documented public API; the Metal HUD remains
  the check for that status.
- BMS Library groups folders, chart preview mode, archive preview/extraction
  preferences, and cache cleanup. Chart Preview offers Highlight (default),
  Beginning, and Preview File in both selectors. Preview File reveals a
  “When no preview file” Highlight/Beginning fallback choice. Difficulty Tables puts installation in its own first card, before
  installed-table updates/removal. IR groups connection and submission tools.
- General contains language and application theme.

Keybomb appearance is stored per key mode within each profile and orientation.
Scratchless modes follow the parent mode when their skin is set to follow it.
Other settings retain their existing scope and saved values.

## Choosing a settings control

Use this rule for new or revised built-in settings, including the same choices
shown in Play Options and previews. Existing controls are not exceptions by
precedent; apply the rule when revising them. The [migration inventory](settings-choice-migration-2026-10-24.md) lists the
Settings, Play Options, and preview controls aligned with it. Saved values
retain their existing meaning.

Choose the control by the user's decision, not just the number of stored values.
A cycling button is the default for opposing states. A checkbox is appropriate
when checking a clearly labeled option communicates inclusion or enablement more
naturally, especially when users select several independent options together.
Use visible buttons for a few mutually exclusive choices that fit, and a dropdown
for other single-selection cases. Users must always be able to see the current
value or checked state.

| Control | Use when | Examples |
| --- | --- | --- |
| Checkbox | An independently included or enabled option whose meaning is clear from a persistent label and checked state. Prefer it when a checklist makes several selections easier to scan, or an optional step is naturally attached to the current task. | Quick Retry conditions: Gauge, Pacemaker Target, Goals; Include replay data in an export. |
| Cycling button | The default for two opposing states when explicit current-state text is more informative than a checkmark, especially when both states have meaningful names. Two options alone do not make a toggle. One activation switches directly to the other state. | Show lane indicators: On / Off; appearance: Light / Dark. |
| Multiple choice buttons | A few stable, mutually exclusive choices, including two distinct modes or roughly 3–4 options, with labels that all fit legibly together on the current screen. | Flick / Tap; LR2 / Beatoraja; Auto / Landscape / Portrait. |
| Dropdown | Other single-selection cases: larger sets, dynamic lists, long labels, or a small choice group that does not fit. A dynamic list does not become a toggle just because it currently has two entries. | Language, audio device, resolution, skin package, file choice. |

First distinguish independent options from mutually exclusive choices. For an
independent binary option, use a checkbox when its label makes checked/unchecked
unambiguous and the surrounding task or group is clearly easier to understand
that way. Otherwise, use the default cycling button with explicit state text.
For a mutually exclusive choice, use an opposing-state cycle or distinct-mode
buttons/dropdown as described above. Do not use checkboxes for mutually exclusive
modes or one-shot actions, and do not extend cycling to three or more states to
save space. Continuous numeric values use a slider or editable numeric control.

For example, Quick Retry's master On/Off setting uses a cycling button, while
its Gauge, Pacemaker Target, and Goals checkboxes select which independent
conditions participate. Any fails / All fail and Same / New remain mutually
exclusive choice groups. Checkbox use follows this distinction; it is not an
exception limited to Quick Retry or a reason to replace every binary control.

### Consistent presentation and behavior

- Put a persistent setting label above the control and align the group with
  the section's left edge. Checkboxes use a persistent label beside each box;
  related boxes may share a group label above them. A selected value must not
  be the only explanation of what the setting controls.
- Multiple buttons form one single-selection group with a clear selected
  state and consistent heights, spacing, and widths within the group. Selecting
  the active choice is a no-op. Independent options use separate cycling
  buttons or checkboxes according to the rule above, never a single mutually
  exclusive choice group.
- Checkbox labels describe what is included or enabled; avoid ambiguous or
  double-negative wording. Make the box and its label one activation target,
  preserve the normal touch-target size, and distinguish checked, unchecked,
  focused, and disabled states. Group related options visibly. Disabling a
  parent setting disables its child controls without clearing their saved
  selections.
- A cycling button displays the **current** state and a visible cycle
  affordance. One activation switches to the other state; the next switches
  back. Users must be able to distinguish it from an action button or a
  dropdown that opens a list. Use the Club Beat palette consistently: active
  (On/Show) uses the primary accent, inactive (Off/Hide) uses the neutral control
  surface. Opposing values without an enabled/disabled meaning—Left/Right,
  Regular/Bold, Combined/Separated, and Light/Dark—stay neutral in both states.
  Captions and cycle icons share a contrasting foreground in both themes;
  disabled toggles use muted text.
- Cycling toggles use compact content widths: label, state, icon, and padding,
  with a 190-unit minimum when space permits, capped at the available parent width. Align them to the start of their row;
  do not grow them to fill unused space. Keep the normal touch-target height
  and refresh the width when the label or language changes. This applies to
  named toggles, current-value cycles, and two-state choice controls alike.
- Navigation tabs use transparent surfaces with an accent underline (or a left
  indicator for vertical navigation), keeping them distinct from filled setting
  choice buttons.
- A dropdown displays the current value and a disclosure indicator. Opening
  it does not change the setting. Indicate the selected option in the list;
  commit only the chosen option, and retain the previous value if applying it
  fails. Preserve an unavailable saved value visibly rather than silently
  substituting another choice. Menu rows use the 66-unit touch target in both
  wide and compact layouts. Gauge types and gauge bounds show leading color
  bars using the clear-lamp palette, including the selected trigger. Auto-shift
  modes have no lamp color bars.
- Keep the same labels, option order, selected value, and meaning wherever a
  setting appears. If a compact surface needs a different control, preserve
  those semantics. Use the same control for the same decision across surfaces
  unless layout or task context gives a clear usability reason to change it.
  Choose checkbox versus cycling-button presentation deliberately; inconsistent
  existing controls or a desire to save space alone are not sufficient reasons.

### Compact layouts and localization

Judge whether a button group fits at each supported size using supported
translations, including the smallest layout. A group may use buttons on a
wide screen and a dropdown on a narrow screen while retaining its selection.
Keep readable labels and the existing touch-target metrics. If the group cannot fit in one
row, use a dropdown instead of shrinking text excessively or leaving a lone
wrapped button. Do not replace it with a cycling button just to make it fit.

Dropdown menus use the shared safe-area placement and selected-option reveal
behavior. Verify both the outer allocation and the inner trigger bounds; a
visible row with a collapsed trigger is not a usable control. When changing
the control type, check selection, persistence, and normal/compact layouts
with the relevant existing UI tests.

### Extending control navigation

`SceneManager` routes the foreground scene's roots through `SceneNavigation`.
`NavigationInput` converts keyboard, D-pad and mapped deck events into
`NavigationAction` values. `FocusNavigation` uses the current layout for
[control navigation](input-and-controllers.md#navigating-controls).
An enabled button with a click listener participates automatically.

- Use `setFocusOrder(int)` for an explicit Tab priority. Lower values come
  first, followed by controls without an override. Ties follow geometry.
  Use `setFocusOrder(std::nullopt)` to restore automatic ordering.
- Use `setDefaultFocus()` for the initial arrow or confirm target, and
  `requestFocus()` to transfer focus after an action. Give rebuilt controls
  stable, unique names so focus can follow them across layout changes.
- Blocking overlays and presented portal views isolate focus. Mark a close
  or cancel button with `setBackAction()` to reuse its click handler for
  Back. Hidden or disabled buttons are skipped. Custom dialogs can use
  `setFocusScope()` and `setOnNavigationBack()`. Closing a dialog restores
  its opener when the opener is still available.
- Attach an extension with `addNavigationExtension`. The focused control
  gets the first opportunity, followed by ancestors up to the active scope.
  Handlers on the same view run in registration order. Return true for
  handled actions, including any action that replaces views. Return false
  to continue to another extension or the built-in control behavior.
  Use the returned token with `removeNavigationExtension` to detach early.
- For a key with a special meaning in one scope, register a handler taking
  `(const MusicSelectInputAction &, View *focused)` on that scope. The
  shared dispatcher first offers the original selector command. Returning
  false lets the ordinary control action run. For example, lane 3 starts
  practice on a chart, opens a folder, or presses a focused button. Text
  editing and foreground dialogs isolate these shortcuts. Each chord edge
  resolves against the live scope so fast taps can open, adjust and dismiss
  a panel in a single frame.
- `navigation::tabSwitcher` takes the displayed tab order, the active tab
  and the existing selection callback. The library also attaches a pane
  handler in `MainMenuBrowsing.cpp`. Both use the same navigation actions.

A custom control implements `isFocusable()` and `navigate()`. A container
that renders children outside its Yoga tree must expose those live views
through `visitNavigationChildren()`. Recycled rows outside the viewport
stay out of the focus order.

## Code map

- `src/scene/SceneManager.*` and `Scene.*` define scene navigation and shared
  lifetime conventions.
- `MainMenuScene.*`, `ChartViewerScene.*`, `SettingsScene.*`,
  `MusicPlayerScene.*`, and `ResultScene.*` implement primary flows.
- `src/view/` contains controls, scrolling/recycling, text/image loading,
  dropdowns, overlays, and common UI theme primitives.
- Focused scene models/controllers in `src/scene/` keep persistence, input
  capture, settings validation, and feature actions out of rendering code.
- `SettingsLibraryTask.*` owns the exclusive table/folder worker and typed
  pending updates; its workers capture repository/request data, not the scene.
- `SettingsCacheMaintenance.*` owns archive-cache jobs, admission, completion,
  and joins; Settings formats their typed results on the application thread.

## Boundaries and invariants

Scene changes and modal operations have explicit ownership: background work
must prove the initiating scene/request is still current before applying a
completion. Root-level overlays such as menus and blocking dialogs must not be
clipped by scrolling content. View components present prepared state and send
intent to their controller/scene; they must not open databases, own native
callbacks, or reconstruct feature policy.

Cache cleanup protects the jukebox's active materialized paths and completes
its filesystem work even if shutdown requests stop. Measurement receives a
stop token. Cleanup may supersede an existing measurement, while new
measurement is rejected during cleanup. Admission clears older queued results,
and generation validation/publication share a mutex so stale workers cannot
overwrite the current request. Scene cleanup and destruction join both jobs.

Table/folder jobs hold admission until their operation returns. The latest
status per channel and import progress are consumed on the application thread;
reload requests accumulate until consumption. Shutdown joins uncancellable
operations, suppresses late publication, and discards pending updates. Both
scene cleanup and destruction stop the owner while dependencies remain alive.

## Verification

Use `*_view_tests`, `settings_*_tests`, `dropdown_view_tests`,
`context_menu_view_tests`, text/image tests, and the feature-specific scene
tests named by the affected page.
`settings_cache_maintenance_tests` compiles the real job owner, private cache
operations, and the production scene status methods; it covers overlap,
cancellation, stale results, active-file protection, teardown, and UI handoff.

`settings_library_task_tests` exercises task admission, publication, shutdown,
and complete production launch/delivery methods with controlled repository and
import operations. `settings_library_lifecycle_tests` compiles the production
destructor to verify stop/join before callback dependencies are destroyed.

## Legal information

The Legal section provides an offline license and copyright notice selector,
including the application GPL license and automatic translation disclaimer.
Its text viewport scrolls independently and keeps legal notices in their original
language. See [Legal information](legal-information.md) for sources and maintenance.

## Related pages

- [Profiles and data transfer](profiles-and-data-transfer.md)
- [Input and controllers](input-and-controllers.md)
- [Gameplay skins](gameplay-skins.md)


### Judgement indicator dimensions

The judgement indicator provides independent horizontal line thickness, timing
event bar height, and timing event bar thickness controls. Each accepts 25–400%
in 1% or 5% steps or by framed numeric entry; Reset restores 100%, the original dimensions.
These presentation settings are saved independently for landscape and portrait
and apply to the built-in and selected-skin HUDs, settings preview, and replay
video. Timing event bars use their judgement color and retain the existing fade.


### Judgement indicator event colors

Event Bar Colorization has three modes. Switching modes preserves the edits in
the other modes. Settings are independent for portrait and landscape and also
apply to preview and replay video.

- **Default:** uses the existing judgement colors and visibility.
- **Per Judgement:** provides a Show/Hide toggle, hex RGB input, color picker, and
  Reset for each judgement (including empty POOR). Reset restores the inherited
  judgement color and visible state.
- **Per Range:** uses editable signed millisecond intervals. Negative values are
  early and positive values late; each interval includes its start and excludes
  its end. Bounds cannot overlap neighboring ranges. Colors inherit the event's
  actual judgement until overridden, and each interval has its own visibility.
  Internal gaps use the default judgement color and visibility.
- The fixed **Outer Range** row covers both ends outside the configured
  intervals, or all timings if the list is empty. It defaults to hidden, but its
  color and visibility are editable. It has no editable endpoints or Remove
  button.

Default range boundaries use LR2 NORMAL (rank 2): PGREAT ±18 ms, GREAT ±40 ms,
GOOD ±100 ms, BAD ±200 ms, and early empty POOR down to −1000 ms. These are
starting boundaries, not a change to gameplay judgement rules. Reset LR2 Ranges
restores these boundaries and the hidden Outer Range.

Add Range fills an uncovered interval, or splits the widest interval when there
is no gap. New intervals inherit default appearance. Remove Range deletes just
that interval; the fixed Outer Range remains. Up to 32 intervals may be edited
within −1000 to +1000 ms. Hiding event bars does not exclude inputs from the
timing average or change its pointer.
