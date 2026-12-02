# Review: spots plan step 5, GUI (round 1)

- Reviewer: claude-opus-5-5, 2026-12-02
- Scope: `SpotPresentation`, `SpotsModel`, style persistence in `SpotEditing`, `SpotOverlay`,
  `SpotsPanel`, changes to `PhotoView`, `DevelopPanel`, `MainWindow` and `HistoryModel`, CMake, the
  new and updated tests, and the docs (keybindings, ADR 058 amendment, ADR 048, spots-plan).
- Measured against ADR 058 (with its amendments), `docs/ideas/spots-plan.md`, the step-5 spec and
  `CLAUDE.md`.

## Verdict: approve

I found no blocking issues. The code follows the spec closely and copies the mask equivalents
where the spec says to. The findings below are nits and small test gaps that can wait for a later
round.

## Verification (run by the reviewer)

- `ARRAW_BUILD_PREFIX=container- just build`: clean (nothing left to build after the engineer's run).
- `arraw-tests`: all passed (2016 test cases).
- `arraw-widget-tests`: all passed (376 test cases). Neither known flake appeared.
- `just format-check`: clean.

## What I checked and found correct

- **Edits are built from the press.** `SpotOverlay::continueGesture` builds every result from
  `baseline_` and `atPress_` (`withSpotReplaced(baseline_, draggedSpot(atPress_, …))`) and never
  from `state_`. The window feeding results back through `setScene` therefore cannot make a drag
  drift. The panel does the same for radius and feather: `editSpot_` is captured at `editStarted`,
  so the source clamp cannot accumulate. Its test checks that every resizer call sees the spot as
  it was at the start.
- **Order of the placement signals.** `spotSelected(id)` is emitted after `editFinished`, so
  `selectSpot` reconciles against a state that already holds the spot. The id is
  `baseline_.nextSpotId`, which is correct.
- **Shortcut exclusivity.**
  - `setSpotMode` calls `leaveMaskMode()` before it enables the spot shortcuts, and `setMaskMode`
    calls `leaveSpotMode()` before it enables the mask shortcuts.
  - `setCropMode(true)`, `setPicking(true)`, `showPhoto` and `closePhoto` leave both modes.
  - The other Esc shortcuts (picking, closing a preview) cannot be on at the same time: picking is
    disarmed on entry, and `editable()` is false during a preview.
- **`PhotoView::showOverlay`** now hides every other overlay that is visible. Before hiding a
  focused overlay it gives the focus to the view (ADR 040), and the ADR comment is kept.
- **Tab and mode are one.** `showModes()` sets the tab under a `QSignalBlocker` and moves the focus
  out of a Masks or Spots page whose mode is off. The `currentChanged` handler enters or leaves the
  right mode. When the photograph cannot be edited, the tab snaps back to Adjustments.
- **`abandonOverlayDrags` / `cancelOverlayGestures`** replace every unconditional call the spec
  lists. The stroke-conditional ones in `updateEdit` and `finishEdit` are untouched. Every
  snapshot gate that the spec lists now uses `inOverlayMode()`.
- **History wording** matches decision 7. Mixed steps count through `changeCount` for masks and
  spots, and the negative branch requires `spots == 0` for `lensOnly`. Tests cover every wording.
- **Reset All** passes the spot count to `confirm` and appends the spots sentence to the real
  dialog. `test_MainWindowNegative` checks the count and that the saved sidecar has no spots.
- **Style persistence** clamps the radius and feather, and falls back to the defaults for values
  that are not numbers, are not finite, or name an unknown mode. It round-trips exactly, because
  a float survives the trip through double.
- **Frames and scale.** The overlay maps through `MaskViewMapping` (frame, view transform, DPR and
  lens), as the mask overlay does. `syncSpots` runs after `syncMasks`, so the frame size is
  current. Radii stay shares of the long edge everywhere, the dots, rim and click distance are in
  logical pixels, and painting is not clipped (step-4 amendment).
- **Drawing** uses `old`'s pens for unselected spots and draws the selected spot last, on top, with
  a rim, opaque white, a dotted feather ring and 5 px dots. The paint test checks unselected
  (≥200, ≤235), selected (≥250) and hidden (all black). Moving the spot to a half pixel in that
  test is a fair fix: it changes no threshold.

## Deviations reported by the engineer

None of them is a problem.
- **Four-argument `confirm`:** this is the spec.
- **A spot in `writeEditedSidecar`:** this adds coverage.
- **Window size 1200×800 in the window tests:** needed, because the first offscreen render is 1×1.
- **Saving before the photograph switch in test 8:** the alternative is a modal prompt that hangs
  the test. The test still shows that the dragged edit leaves no step and that the saved spot
  survives. It no longer covers leaving an unsaved photograph mid-drag, but `confirmLeavingPhoto`
  calls `cancelOverlayGestures()`, which is the same path as the mask mode's.
- **Counters instead of `QSignalSpy` in `test_SpotsModel`:** correct for `arraw-tests`.
- **The Overlay button starts checked:** correct, because the marks are shown by default.

## Findings (non-blocking)

1. **Nit, style (`src/app/ui/SpotOverlay.h:181-204`).** Several members have no `///` brief:
   `state_`, `source_`, `selection_`, `style_`, `marksShown_`, `spaceHeld_`, `handle_`, `press_`,
   `last_` and `moved_`. Also undocumented: `white()` in `SpotOverlay.cpp`, `sameIds()` in
   `SpotsModel.cpp`, and `shown_`, `selected_`, `style_` and `resizer_` in `SpotsPanel.h`.
   `CLAUDE.md` asks for noun briefs on fields.
2. **Nit, dead member (`SpotOverlay.h:199`).** `dragged_` is assigned on the press and never read.
   Either remove it or use it, for example to check in `continueGesture` that the spot still
   exists.
3. **Nit, behaviour (`SpotOverlay::deleteSelected`, `MainWindow::stepSpotRadius`).** While the
   marks are hidden (O), Delete, Backspace, `[` and `]` still act on the selected spot, which the
   user cannot see. Decision 2 only says that a press shows the marks. Following its own reason
   ("no one edits what they cannot see"), consider one of:
   - (a) those keys also show the marks and do nothing else;
   - (b) they show the marks and then act;
   - (c) keep the current behaviour and document it in `keybindings.md`.
4. **Nit, behaviour (copied from `MaskOverlay`).**
   - A pointer that jitters within `maskClickDistance` during a Pan gesture still pans the view
     with `panBy`. The release then places the spot at `press_` through the shifted mapping, so it
     lands up to about 3 px from where it was clicked.
   - In the same way, a handle "click" with sub-threshold jitter records a tiny Move step, because
     `continueGesture` runs on every move.
   
   Both behave as the mask mode does, so they are consistent. If it matters, check `moved_` before
   emitting during a Handle gesture, and keep the press mapping for the click. Fix both overlays
   together if so.
5. **Nit, efficiency (`MainWindow::setSpotStyle`).** During a slider drag on the selected spot,
   every `valueEdited` writes `QSettings` (through `styleChanged`) and re-pushes the style into the
   panel, which calls `setValue` on the slider being dragged. It works, because `setValue` blocks
   signals and the values agree. `changeBrush` does the same. Saving on `editFinished` would be
   tidier.
6. **Test gaps (non-blocking).**
   - No window test presses a spot-mode key after switching M → Q, or a mask-mode key after
     Q → M. Such a test would catch a regression to ambiguous shortcuts, the pitfall the spec
     names first. Suggested: after M then Q, press `]` and expect "Resize Spot 1"; after Q then M
     with a mask selected, press Delete and expect a mask removal.
   - No window test checks that O and the Overlay button stay in sync: O changes the button state,
     and the button hides the overlay's marks. Each half is tested on its own, but the wiring is
     not.
7. **Nit, docs.**
   - The text appended to the amendment line of ADR 048 is a single unwrapped line, while the rest
     of the file wraps at about 100 columns.
   - In `keybindings.md`, *Spot mode* lists "Space (hold) with a drag" under "Window-level
     shortcuts", but Space is handled by the overlay, which must have the focus. The *Mask mode*
     section has the same wording, so this is consistent but inaccurate in both.

## Summary

The step is complete and correct against the spec and ADR 058. Both suites pass and formatting is
clean. All findings are nits or test gaps; none blocks merging.
