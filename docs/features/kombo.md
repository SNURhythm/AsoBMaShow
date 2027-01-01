# Kombo (MVP)

Open the **Kombo** tab beside PLAY, COURSE, MUSIC and IR, then create a routine.
Custom selectors expose the same dashboard through the toolbar’s flame button. Set daily,
weekly and monthly point goals and add assignments. Select levels from any
installed difficulty tables; an assignment matches the union of those levels.
Choose **From level** and **To level**, then **Add levels** to include both
endpoints and every entry between them in table order. Moving an endpoint past
the other moves the other endpoint with it. Equal endpoints add a single level;
existing selections are kept and duplicates are skipped. Switch tables to add
another range.
Summaries condense consecutive entries in imported table order, for example
**Satellite · sl0~sl3, sl5** or **New Generation · 11~11+**. Unselected entries
break ranges, including named levels such as `11+`. Without table metadata,
levels are listed individually.

Every routine includes the permanent **Achieve goals** assignment, even without
installed difficulty tables. Its default quota is **one newly achieved personal
goal per round**, configurable during routine creation or **Edit for tomorrow**.
It cannot be removed or adjusted today. Its button opens Personal goals; the
existing Goals folder in PLAY contains the charts with unfinished goals. The
Assignments folder continues to list table assignments only.

Achievements from saved normal local plays count, including folder goals that
fall below their target after membership changes and are achieved again. Imported
or still-achieved goals, practice, autoplay and replay viewing do not award credit. Each
chart/LN-mode goal counts separately; changing to a new harder target can earn
fresh credit. A goal with both lamp and score targets counts once, when both are
met. Score, first-achievement date and Kombo progress commit together, so recovery
cannot lose or duplicate the reward.

New routines default to **20 daily / 150 weekly / 650 monthly** points, with
**10 fixed points per regular round**. The reward is not editable. Two default
rounds meet the daily goal. Historical earnings and savings remain unchanged.
Daily goals alone total 140 per week and 560–620 per month, so the longer goals require
some optional bonus play. Saved routines retain their chosen goals.

An assignment checks selected table levels, previous best lamp and previous best
score rank. All selected eligibility conditions must match.
Once a chart satisfies all eligibility conditions, it stays eligible for that
assignment for the rest of the day, even if its lamp, score or table membership changes.
An initially ineligible chart can qualify on a later attempt. From that point,
its best lamp and best EX rate accumulate across attempts: the lamp and score
targets can be achieved on different plays. Earlier ineligible attempts do not
contribute retroactively. Daily eligibility and achievements survive app restarts
and reset the next day. Either target may be left
unrestricted, but at least one must be set. Score targets cover E, D, C, B, A,
AA, AAA, MAX -, MAX, and custom EX rates to 0.01 percentage-point precision.
Previous-lamp and previous-score filters support exact values and “or below,”
including NO PLAY. Score ranks include F through MAX; “or below” also includes
charts without a previous score. Best scores use the same LN-mode selection as
the selector and exclude the current attempt and later-dated results during
recovery. Existing routines migrate with no previous-score restriction.
Lamp options and summaries use the shared colored vertical lamp indicators.
The target lamp is a minimum; NO PLAY is an eligibility state, not a result.

The PLAY selector's **Assignments** folder shows all playable charts that can
still contribute today, deduplicated across assignments. Expand it to browse a
subfolder for each assignment. Charts already counted for an assignment are
hidden there; they remain available for other assignments that can still use
them. Sticky-eligible charts stay visible even after their lamp, score or table
membership changes. Lamp/score targets are goals to work toward, not filters on
this list. Once the shared daily bonus budget is spent, the folders are empty.
Both the built-in browser and skin-driven selector support these folders, with
normal search/filter/navigation behavior and refresh after play or day rollover.

Completed rounds award **10 points**, capped at the points remaining to reach
the daily goal. Once a completion reaches that goal, later completions from
the same play immediately use extra-challenge rewards. For example, two
completions at 10/20 award 10 + 1 points, finishing at 21/20 with one point
added to savings. Extra-challenge rounds award
**1 bonus point each**, sharing a hardcoded **10-point daily budget** across all
assignments. There is no per-assignment cap: one assignment can earn all ten.
All assignment progression stops when the shared budget is spent. Simultaneous
completions use stable assignment-ID order.

Each chart counts once per assignment per local calendar day, even if present
in several tables or played in a different LN mode. A play can contribute to
several assignments. After the daily goal, each assignment initially uses **one
new qualifying chart per bonus round**, regardless of its normal chart quota.
Unfinished pre-goal rounds switch to this rule too; their partial counts do not
grant automatic bonus points, and already-counted charts remain used for today.

The Goals assignment also switches to **one newly achieved goal per bonus
round**, worth 1 point. It has no difficulty escalation or difficulty-reset action.

Entering bonus mode raises **one randomly selected condition once per table assignment**:
the next score rank (custom rate +2 percentage points), the next lamp, or the
next difficulty-table levels in imported table order. Randomness chooses the
condition, not whether promotion happens; the goal play need not already meet
the harder target. Only conditions with an available higher step participate;
if every condition is at its ceiling, targets stay unchanged and no difficulty
reset is offered. Later bonus rounds
never raise difficulty again. These changes never affect pre-goal rounds or the
saved routine.

**Too hard for me!** opens a small confirmation modal showing the original
levels and targets, retained even if Adjust today has changed the live challenge. Confirming restores today's original assignment difficulty
and requires **two new qualifying charts for every remaining bonus round** of
that assignment. Partial round progress resets, earned points and used charts
remain intact, and difficulty stays at that restored setting. Cancel/Escape
changes nothing. The confirmation is rechecked against the current profile and
day, and a repeated confirmation cannot erase newly earned partial progress.
Tomorrow restores all configured chart counts and targets, removes the two-chart
override, and resets the shared bonus budget. **Edit for tomorrow** is the normal
editing flow. Only when fewer distinct eligible, playable charts remain than
needed to finish the current round does **Adjust today** appear on that
assignment. Difficult targets alone do not enable immediate editing. Levels,
eligibility, targets and quota change immediately for today. Rewards, used charts, partial achievements and points are retained;
editing itself awards nothing. A lowered quota still needs another distinct
qualifying chart. The regular routine and pending changes stay unchanged.
Today's points per round and daily goal cannot be raised through this action.

## Daily outcomes

- Reach the point goal: advance the kombo once.
- Play a manual single-chart attempt without reaching the goal: protect the
  kombo without advancing it. Failed and ineligible charts count as attendance.
- Do not play: automatically use one owned freeze, or reset the current kombo.
- Autoplay, replay viewing and practice do not count. Course progress is outside
  this single-chart MVP.

Kombo length counts achieved goal days separated by protected days, rather
than consecutive calendar dates. Dates use local midnight; weeks start Monday.
The first routine starts today. All subsequent routine edits apply tomorrow,
even before the first play; another save replaces the pending changes.
Already-earned points are never recalculated when editing a routine.

Only post-goal bonus points become savings. Freeze prices start at **20 points**
and rise by **5 per purchase**, capped at **50** (20, 25, 30, …, 50), with room
to purchase up to two.
A kombo reset returns the price to 20; using a freeze or protecting a day by
playing does not reset the price. Spending never reduces
earned daily/weekly/monthly totals. No real-money transactions exist.

Milestones at 7, 14, 30, 50, 100 and 365 goal days, completed weekly/monthly goals,
and the best kombo survive resets. The native dashboard uses animated meters,
a flame, progress cards and milestone badges. The flame is gray and still before
the first play, small and animated after playing, and larger and more energetic
once the daily goal is reached. Daily progress
opens automatically in a dismissible slide-over after a fresh manual chart's
successful save, including successful save retries and custom result skins.
It shows saved daily totals rather than claiming a per-attempt point increase.
Escape or tapping outside dismisses it without activating result controls;
custom-skin auto-exit pauses until dismissal. Resizing never reopens it. Completed days lead with “Today is complete”, the current Kombo, today’s earned
points, and a primary “Done for today” action on both the dashboard and result
progress pop-up. The result action dismisses the pop-up so the saved result remains
available to inspect. Optional challenges start collapsed, and bonus points
appear separately from the finished daily goal. Short Earshot-generated progress, completion and freeze-purchase cues use the
system audio bus and master volume; they do not repeat on redraws or failed
purchases. Reaching the daily goal adds a 900 ms ignition: the flame compresses,
flares with a warm glow and embers, then settles. Its short fire-whoosh cue
plays once; later bonus runs do not reignite it. Earshot semantic queries and
artifact checks guide the four bundled sounds (see `assets/audio/kombo/README.md`).
Progress and round animations are finite. The flame animates while a played
day is visible; an unplayed day stays still. Share
cards remain deferred.

Each assignment has **Play eligible charts**, which opens its filtered chart list
in the current native or skin-driven selector. The shortcut clears unrelated
search and chart filters, keeps the selected long-note mode, and does not start
a chart automatically. Remaining charts appear beside the round count and track
the same animation frame; the daily summary also shows points left to the goal.

The **Last 7 days** strip uses local calendar dates. It distinguishes goal reached,
played without reaching the goal, freeze used, no play, and dates before the
routine started; today is outlined. It reuses the hero’s gray, small orange and
big completed flame for no-play, played and goal days, held still in the strip;
freeze days use a snowflake. The milestone section previews the next
unearned Kombo badge and the remaining goal days. Playing or freezing a day
protects the Kombo but does not advance that countdown. Earned badges survive
resets; after the final badge, the preview confirms all Kombo milestones earned.

## Storage and recovery

Kombo state belongs to the active profile's score database and follows normal
profile backup/export. Versioned state is updated in the same transaction as a
new projected result. Retrying a save or recalling a result cannot award twice.
A late save uses its original play date. An unnecessarily used freeze is returned
and moved to a later missed day when needed; otherwise it returns to inventory.
Refunds may temporarily exceed the two-freeze purchase capacity. Prices reset
when a newly closed day breaks the current kombo, never when a late save moves
an already observed historical gap.
Version 1 state migrates without changing historical points, balances or progress;
new bonus and purchase counters start at zero. Version 2 persists those counters.
Existing days above the shared bonus budget keep their earnings but cannot earn
additional bonus points. Version 5 stores the one-time promotion and per-assignment bonus quota. Existing
completed days keep their current difficulty without another increase. Older
partial bonus rounds switch to the one-chart rule
on the next saved play, without credit for their partial counts.

Eligibility follows existing normalized chart identity matching (SHA-256, MD5,
and legacy paths), with records ordered before the current attempt. Imported IR
lamps participate when eligible for best records. Modified manual plays count,
using the same effective, assist-capped lamps as normal score display. They may
earn assignments whose targets they meet. Only local saved attempts earn points.

`kombo/KomboModel.*` owns calendar and assignment rules. `kombo/KomboStore.*`
owns versioned persistence and indexed difficulty metadata lookup.
`ScoreRepositoryKombo.cpp` exposes configuration/dashboard actions, and
`SaveProjectedScore` applies rewards atomically. `KomboScene.*` provides the
native dashboard and editor.

## Quick manual test

Use a temporary player profile so the test routine does not affect normal progress.
Open **Kombo**, set the daily goal to **1**, and add an assignment with
broad difficulty-table levels, **Any previous lamp**, **FAILED or above**,
**Any score**, **1 chart** and **1 point**. For a quick milestone check,
set weekly/monthly goals to **3/5** while creating the routine; bonus points
should unlock those milestones during the same session.

1. Finish and save a manual eligible chart. Today should complete, the kombo
   should advance once, and bonus savings should remain zero.
2. Reopen Kombo. Confirm the completion panel and **Done for today** action;
   optional challenges should initially be collapsed.
3. Open the optional challenges. Play different eligible charts to complete
   rounds. Each uses one chart and pays one bonus point, up to ten total.
   Replaying a previously counted chart should add nothing. Score/lamp targets
   must not jump above the result that finished the previous round, and chart
   count stays at one unless “Too hard for me!” is confirmed. Difficulty must
   increase only once, including across app restarts. Confirming the reset restores
   original targets and requires two distinct new charts in each following round.
   Cancel must change nothing. The next day restores the routine quota and targets.
4. Reach the bonus limit. The dashboard should mark bonuses complete without
   showing another unfinished round. Further play must not increase savings.
5. To check overlapping assignments, repeat in another test profile with three
   assignments using the same levels. They must share ten bonus points, even
   when one play completes several rounds.
6. Edit the routine before or after playing. Today stays unchanged, and the
   dashboard shows the effective date for tomorrow. Multiple saves replace the
   pending routine.

To check assignment navigation, first enter an unrelated search/filter, then
choose **Play eligible charts** on a Kombo assignment. Confirm PLAY opens that
assignment with the search/filter cleared. Return to Kombo: it must stay open
without replaying the shortcut. Repeat from a skin-driven selector.

Also select the flame-marked **Assignments** heading in PLAY. The root shows
the union of eligible charts; each named subfolder shows its own candidates.
Complete a chart for one assignment and return: it should disappear from that
subfolder, remaining in another only if it can still contribute there. Search,
filters and random selection must stay within the current assignment folder.
The same folders are available in a skin-driven selector.

To check daily eligibility and combined targets, use a fresh test profile with
an assignment for an EASY-cleared chart, target HARD and a score threshold you
can reach. First finish NORMAL with the target score; it should not count yet.
Then finish HARD with a lower score. It should count once, using the earlier
score, despite the previous lamp now being NORMAL. Restart between attempts to
check persistence. The next day, the previous-lamp filter applies afresh.

At the default ten-point daily bonus maximum, the first freeze needs two fully
completed bonus days. Check prices of 20, 25, 30 and the eventual 50-point ceiling.
For midnight rollover, missing-day protection, price resets and delayed saves,
use the automated model/store tests below instead of changing the system clock.
Only one build may run in this checkout at a time.

```sh
cmake --build cmake-build-debug --target kombo_model_tests kombo_store_tests -j 6
ctest --test-dir cmake-build-debug -R '^kombo_(model|store)_tests$' --output-on-failure -j 6
```

## Verification

Build `main`, `tests_results`, `tests_ui`, `tests_profiles`, and
`ir_score_import_projection_tests`. Run their CTest labels plus the projection
test. New coverage includes actual Scene deferred-callback execution, score
thresholds, distinct-chart repeat rounds, kombo/freeze/calendar handling,
damaged state rejection, legacy identities, multi-table deduplication and
transaction rollback. Economy regressions cover next-day edits before play,
simultaneous goal-reaching rounds, daily bonus limits, escalating prices across
restarts, price resets, late attendance and version 1/2 migration. Daily progress
regressions cover eligibility changes, separate target achievements, raised
targets, delayed saves and restart/rollback behavior. Native visual
verification requires a desktop session that exposes the game window to
automation.

### Motion and immediate-adjustment checks

- Complete a manual chart with a configured routine: saved progress opens once
  over built-in or custom result skins. Dismiss with the button, Escape or an
  outside tap; the gesture must not activate the result behind it.
- Rotate while open or after dismissing. The drawer fits the new viewport and
  dismissal stays remembered. Autoplay, replay, practice and history browsing
  do not open it. A successful score-save retry may open it once.
- Verify **Adjust today** appears only when the remaining eligible chart pool
  is too small. Verify points and counted charts remain, the new requirement applies now, and tomorrow retains
  the regular routine. A stale editor crossing midnight must refuse the save.
- Listen for the short progress/completion cue and successful freeze-purchase
  cue. Master mute silences them; redraws and rotation do not replay them.

Assignment meters animate from the previous saved count. A completed round fills
to its original quota, holds a “Round complete” state, then reveals the next
round with a separate promotion cue. The result drawer includes these rows even
when the play reaches the daily goal. Animation receipts are bounded, transient,
created only after a successful score transaction, and claimed once by the
result drawer or dashboard. The result drawer opens only when the saved run
advances at least one assignment; unrelated runs leave the result screen
uninterrupted. Rebuilds retain the animation clock.

Kombo counts use singular/plural English forms (1 chart, 2 charts; 1 point,
2 points), while Korean, Japanese, and Chinese retain their natural count
phrasing. Localized `i18n::plural` text reselects its form after language changes.

## Local reminders (iOS and Android)

After the first routine is saved, a short prompt offers to enable both daily and
comeback notifications with one button. “Not now” skips it; routine edits do not
show it again. The prompt is omitted when both reminders are already enabled.

**Kombo → Reminders** offers separate opt-in daily and comeback notifications,
with one local-time picker. Preferences are device-wide, apply to the active
profile, and are not part of a profile export. Enabling a reminder is the only
Kombo action that requests OS notification permission. Blocked permission is
shown with a link to system settings.

Daily reminders omit a completed goal and past reminder times. When comeback
reminders are enabled, they replace daily reminders after projected Kombo loss:
2, 7, and 14 local calendar days later, then stop. Projection includes owned
freezes, partial-play protection, and retained history after clock rollback.
Returning cancels the old series; a new positive Kombo can begin a new series.
Taps queue navigation to Kombo until a music selector is ready, without switching
profiles or interrupting gameplay.

There is no server or remote push service. Plans contain at most 56 requests;
daily reminders cover up to eight weeks and refresh on app use. Android restores
future alarms after reboot, app update, or clock/time-zone changes and drops
expired reminders. The OS may delay or suppress delivery. Only Kombo-owned
notifications are cancelled; music playback notifications are independent.

On iOS the delegate is installed before UIKit launches. After launch and on
foreground entry, the adapter asks for pending and delivered notifications
asynchronously and clears only the occupied slots from `kombo.0` to `kombo.55`.
It waits for cleanup and any in-flight add before scheduling the latest plan.
Provisional authorization allows quiet reminders when Notification Center is
enabled. The app still requests alerts and sound only when the user opts in.

The optional iOS adapter smoke test runs against an already booted simulator:

```sh
python3 tests/ios_local_notifications_smoke.py --simulator <UDID>
```

A temporary app checks that the simulator can answer a notification settings
query without requesting permission. This can take several minutes on a new
simulator. The runner then installs a separate test app once. It requests
provisional permission and checks replacement, foreground cancellation and
cleanup after process restart. An unrelated request must survive each step.
The runner removes both apps. Permission dialogs and taps on delivered
notifications still require a manual check.
