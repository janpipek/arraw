# Review: spots plan step 4, editing logic (round 1)

- Reviewer: claude-opus-5-5
- Date: 2026-12-02
- Branch: `spots` (uncommitted working tree)
- Scope: `include/SpotEdits.h`, `src/core/SpotEdits.cpp`, `include/EditSession.h`,
  `src/core/EditSession.cpp`, `src/app/MaskEditing.{h,cpp}` (`correctedFromSensor`),
  `src/app/SpotEditing.{h,cpp}`, `include/Spots.h` (doc), ADR 058 amendment, `CMakeLists.txt`,
  `tests/CMakeLists.txt`, `tests/test_SpotEdits.cpp`, `tests/test_SpotEditing.cpp`.
- Checked against ADR 058 (section 7 and amendments), `docs/ideas/spots-plan.md` and the step 4 spec.

## Verdict

**Approve.** There are no blocking findings. The code follows the spec closely, the frames are
right, and the tests check real behaviour. The nits below can go into step 5 or a later pass.

## Verification (run by the reviewer, in the container)

- `ARRAW_BUILD_PREFIX=container- just build`: OK.
- `arraw-tests "[spot-editing],[spots]"`: 74 test cases, 371 715 assertions, all passed.
- `arraw-tests` (full): 2010 test cases, all passed. The known `test_Progress.cpp:369` flake did
  not fire.
- `arraw-widget-tests`: 341 test cases, all passed.
- `just format-check`: clean.

## Correctness

- **Frames.** I checked `DevelopedFrameMap::longEdgeFrom`. It is `u*W/L, v*H/L`, with no turn or
  flip. So `extentOf` really is the corrected frame's `(W/L, H/L)` under every geometry. The
  random test's independent `sourceOvershoot` is therefore a meaningful check, and does not repeat
  the same mistake as the code it tests.
- **Crop test in `placedSpot`.** `rx = r * longEdge / width` converts the radius into developed-x
  fractions whatever the turn. The crop is axis-aligned in the developed frame and the map is a
  similarity, so "centre inset by r on both developed axes" is the exact disc-in-crop test.
- **"Kept" and the body intersection.** `deltaRange` = `[min(lo-p,0), max(hi-p,0)]`. Each
  interval contains 0, so the intersection is never empty. An end already outside its range can
  only move inward. The hand-built `u = 0.999` test confirms both directions.
- **Bit-identical ends.** In the Destination and Source drags, the other end is copied from
  `result = atPress`. `resizedSpot` compares the doubles exactly before it round-trips the source.
  `draggedSpot` returns `atPress` for a zero body delta. All of this matches the pitfalls section.
- **No accumulation.** Every drag is computed from `atPress`, `press` and `pointer`. The
  EditSession protocol test builds every `update` from the baseline and checks for exactly one
  history step, a named change, cancel restoring the state, and a removal.
- **NaN safety.** `placedSpot` writes the frame test as `!(d.x >= ... )`, so a NaN press returns
  `nullopt`.
- **`describeSpotChange`.** Same algorithm as `describeLocalChange`. A removal alone does not set
  `reordered`, and the counter alone gives an empty change. Both are tested.
- **`correctedFromSensor`.** Agrees with `spotsPlanFor` within 1e-6 under barrel, and is the exact
  identity without a lens. The test also checks that the lens moves the point by more than 0.001,
  so the comparison is not vacuous.

## Findings

None blocking.

### Nits

1. **`placedSpot` fallback (`src/app/SpotEditing.cpp`, end of `placedSpot`).**
   `checkedSpot(..., Spot{})` would return a default spot (a valid-looking spot the user did not
   point at) if normalisation ever threw. It cannot happen today, because every input is finite
   once the press passes the frame test. Still, `std::nullopt` would be the honest fallback, since
   the return type already allows it. The spec asked for `Spot{}`, so this is not the engineer's
   fault.
2. **Doxygen briefs of the anonymous helpers in `SpotEditing.cpp`.** Some are noun phrases for
   functions:
   - "The corrected frame's width and height…"
   - "The range a disc's centre may take…"
   - "One widget pixel along…"

   Several helpers have no comment at all: `longEdgeOfSensor`, `sensorOfLongEdge`, `clampedDisc`,
   `checkedSpot`, `dotReach` and `distanceOf`. CLAUDE.md asks for verb-form briefs on functions.
3. **`ChangeDescription` brief (`include/EditSession.h`).** It still reads "Settings and local
   adjustments two develop states differ in". Spots should be named there too.
4. **Test tolerances.** The spec asked for 1e-6 px on the plain auto-source and destination-drag
   tests, and 1e-9 long-edge units for the body offset. The tests use 1e-3 logical px. This is
   justified: positions are stored as float, about 5e-5 px at fit. The engineer reported it only
   for the body offset, but the same reason covers the others.
5. **Coverage gaps (small).**
   - Body drag and resize are tested only in the Normal geometry without a lens. The random test
     covers their validity under every geometry, but not "same delta for both ends" or
     "destination bit-identical on resize" under a turn or a lens.
   - The dot tie-break (an earlier candidate wins an exact tie) has no direct test.
6. **`testPhoto()` is duplicated** in `tests/test_SpotEditing.cpp` and `tests/test_EditSession.cpp`.
   Moving it into `support/Fixtures.h` would remove the copy, and is what the spec assumed existed.
7. **Test 1 loops over geometries** that `correctedFromSensor` does not depend on. This is harmless
   and makes the test a little future-proof.

## Out of scope, noted for step 5

- `HistoryModel::wordEdit` does not count `change.spots` in its "%n changes" totals, and has no
  wording for a spot-only step. That is expected: the spec leaves it to step 5.
- The Python `ChangeDescription` binding does not expose `spots` yet. That is step 6.

## Spec conformance

- The layering, signatures, constants, CMake placement, include spelling and grouping, the
  `Spots.h` doc edit and the ADR amendment all match the spec.
- The ADR amendment covers every listed decision, plus a body-drag bullet, in the existing prose
  style.
- No widget, `HistoryModel`, `MainWindow` or Python code was touched.
- The unrelated uncommitted work was left alone.
