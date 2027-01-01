# Input and controllers

## Intent and user flow

Players configure keyboard, controller, touch, MIDI, and motion controls per
profile, capture bindings, and use the resulting logical controls in gameplay.
The same logical transitions must remain deterministic for live input, replay
recording, gameplay practice, and visual-controller presentation.
Menus use these bindings for keyboard encoders, IIDX-style decks and gamepads.

## Chattering prevention

Under **Settings → Input → General input**, turn on **Chattering prevention**
to ignore accidental double presses. It defaults to Off for new and existing
profiles. The minimum interval starts at 20 ms and can be set from 1 to 100 ms
in 1 ms steps. Turning it off keeps the saved interval.

The first press is immediate. With a 20 ms interval, another press on the same
lane 19 ms later is ignored, and a press at 20 ms is accepted. An ignored press
does not extend the interval. The filter uses real input time across devices,
so practice speed does not change the interval. Other lanes and releases of
accepted presses remain responsive. Lower the interval if fast repeated notes
stop registering.

For scratches, the filter checks the active direction. Reversing a flick or
spin releases the previous direction and accepts the opposite direction
immediately. The normal lift and spin timeout still release the scratch.
Rejected presses and their releases produce no judgements, keysounds, lane
flashes, touch markers or replay samples. A flick or spin becomes visible
when its direction is accepted. The replay keeps the original touch-down
position and time for that gesture. If a rejected contact reverses direction
or slides onto an accepted lane, the marker starts at that position. Earlier
touch trails keep their original duration. Existing replays and autoplay
are unaffected.

## Navigating controls

The amber outline marks the focused control. Tab follows the visible layout,
starting at the top left. Shift+Tab reverses the order. Arrow keys and the
D-pad move toward a nearby control in the chosen direction. Focus scrolls
into view and stays inside the frontmost dialog or dropdown.

Tap an arrow to move one step. Hold it to speed up gradually. By default,
the first repeat comes after 300 ms, then the interval drops from 120 ms
to 50 ms over one second. Releasing the key stops movement. Changing
direction moves one step immediately and restarts the delay.

| Action | Keyboard | Standard gamepad | 7K / 14K deck |
| --- | --- | --- | --- |
| Previous or next control | Shift+Tab / Tab | D-pad | Turn the scratch, holding SELECT inside lists |
| Activate or select | Enter, keypad Enter or Space | South or Start | White key or START |
| Go back or cancel | Escape or Backspace | East | Key 2 or 4 |
| Change tabs in Settings or the library | Ctrl+Tab or Ctrl+Shift+Tab | Right or left shoulder | Focus a tab and confirm |
| Open or close Play Options in PLAY or COURSE | Ctrl+O or ⌘O | North | Focus Play Options and confirm |
| Change a slider | Left / Right | D-pad left / right | Confirm, turn the scratch, then confirm or go back |

Confirm on a slider enters adjustment mode. A cyan outline means the
turntable changes the value. Back leaves adjustment before it closes the
dialog. For a dropdown, confirm opens the list at the selected value. Move
to another available choice and confirm to apply it, or go back to cancel.

Confirm on a text box starts editing. While editing, normal typing, cursor
movement and IME composition stay with the field. Enter submits and Tab
moves to the next control. Active gameplay, input capture and gameplay
preview keep their own input. In the chart viewer and the skinned selector,
Tab into the controls to leave the native shortcuts temporarily. Back returns
to those shortcuts.

The chart and folder lists use [beatoraja selector shortcuts](library-and-chart-scanning.md#keyboard-and-controller-browsing).
In these lists, hold START (default Q) for play options, SELECT (W) for
assists, or both (also 5) for detailed adjustments. Release to dismiss a
temporary panel. Enter always confirms the highlighted row. A mapped
Space is key 4 on the default 7K deck and goes back in the lists.

## Code map

- `src/input/InputTypes.*`, `InputProfile.*`, `InputBindingResolver.*`, and
  `LogicalGameplayInputAdapter.*` implement the portable input model.
- SDL, MIDI, Android, iOS, Windows, gyroscope, touch, and virtual-controller
  files adapt device-specific APIs to normalized physical events.
- `InputCaptureController.*` owns capture, thresholds, conflicts, and binding
  replacement; settings scenes only present its state.
- Timestamp and callback-lifetime helpers protect cross-thread/native delivery.
- `src/scene/play/RealtimeGameplayInputRegistration.*` owns gameplay's native
  registry subscriptions, optional SDL watch, and device-class routing claims.

## Boundaries and invariants

Native callbacks enqueue normalized events and do not mutate gameplay directly.
The resolver is the single physical-to-logical mapping authority; device
backends must not invent alternate gameplay semantics. Persisted bindings use
versioned profile data, and capture rules use canonical defaults so missing
fields do not silently alter existing profiles.

Gameplay registers native callbacks while delivery is gated, enables scene
ingress, then activates backend claims. Shutdown closes ingress and detaches
native registrations before draining touches and joining the simulation worker.
Registration teardown waits for active callbacks and restores ordinary routing.

## Virtual controller customization

On supported touch platforms, Input settings save a separate controller layout
for each key mode. Start and Select have independent On/Off buttons; disabled
controls are neither drawn nor touchable. Scratch supports Flick, Spin, and
Touch. Touch presses immediately and holds until release, using the same
scratch lane/replay identity as the other methods (including command-only
scratch in scratchless modes).

**Edit layout** opens a full-screen canvas with three editing modes:

- **Whole layout:** drag the controller or the colored size/spacing handles.
- **Individual controls:** drag any key, scratch, Start, or Select to select and
  move it. The amber corner handle resizes it proportionally. Arrow buttons
  select overlapping controls. Reset restores only the selected control.
- **Touch area:** drag horizontally to increase/decrease compensation. Coral
  outlines show the expanded touch targets. Reset restores the default 50%.

Gestures update the preview locally and save on release. A cancelled gesture
rolls back without saving. The Input page also offers a control selector and
numeric size/offset fields with step and reset buttons. Size is 25–300% of the
control's base size; X/Y offsets are percentages of the base button width,
positive right/down. Individual edits keep neighboring controls fixed and keep
controls on the canvas. Whole-layout scaling applies to custom offsets too.

Drag the circular-arrow handle around the center to rotate. **Whole layout**
turns the plate and **Individual controls** turns the selected control.
Lift to save the angle. The −5° and +5° buttons allow small adjustments.
The numeric rotation fields accept exact degrees. Positive angles turn clockwise,
and a control’s individual angle is relative to the plate. Existing layouts
start at zero degrees.

Touch compensation is shared by all controls in that key mode. Its 0–200%
value adds that fraction of each control's shorter dimension to the hit area's
width and height (half on each edge). At 0% the touch target matches the visible
shape. At 50% it preserves the old fixed padding. Visual sizes are unaffected.
Input profile schema 12 persists these options; older profiles retain their
existing layout, enabled system buttons, and compensation defaults.

## Verification

Use `input_binding_resolver_tests`, `input_capture_controller_tests`,
`input_profile_tests`, `input_device_registry_tests`, `logical_gameplay_input_tests`,
`midi_input_tests`, gyroscope tests, and platform-specific input targets.
`navigation_input_tests` checks a virtual SDL deck, scratch wraparound,
short taps, held chords, panel release and unplugging. `intro_scene_navigation_tests`
checks foreground routing and input ownership. `button_enabled_tests` covers
geometry, focus overrides, extensions and modal restoration.
`play_options_panel_view_tests` exercises the retained modal at compact and
desktop widths. `main_menu_tabs_tests` checks the tab and library extensions.
`realtime_gameplay_input_registration_tests` exercises the actual registry and
SDL watches; the gameplay terminal fixture checks the registration-to-worker
shutdown ordering and final replay transfer.

## Related pages

- [Gameplay and scoring](gameplay-and-scoring.md)
- [Profiles and data transfer](profiles-and-data-transfer.md)
- [Settings and user interface](settings-and-user-interface.md)
