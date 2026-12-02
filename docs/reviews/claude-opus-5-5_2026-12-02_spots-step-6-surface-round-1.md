# Review: spots, plan step 6 ("Surface"), round 1

Reviewer: claude-opus-5-5, 2026-12-02. Against ADR 058 (including the step-6 amendment), `docs/ideas/spots-plan.md`
and the step-6 spec.

**Verdict: approve.** No blocking findings.

## Verified by running (container, `ARRAW_BUILD_PREFIX=container-`)

- `just build`: clean (nothing left to rebuild after the engineer's build).
- `arraw-tests`: all passed, 6,235,769 assertions in 2025 test cases.
- `arraw-tests "[spots][e2e]"`: 6 of 6 cases ran and passed (30 assertions). The lensfun case did
  **not** skip here, so the lens-corrections path really was exercised.
- `arraw-widget-tests`: all passed, 4692 assertions in 376 test cases. Neither known flake appeared.
- `just format-check`: clean.
- `just py-test`: 809 passed, 2 skipped (`test_stubs.py` included).

## What was checked

**CLI (`InfoCommand.cpp`).** `writeSpots` prints exactly `  spots: N`, and only when N > 0, after
`writeMasks`. `--all` does not force it. The JSON `spotCount` is always present, 0 under
`--no-sidecar`, and there is no `spots` key. The help text is as specified. No include was added,
which is correct. The tests cover the order after masks, the defaults line, `--no-sidecar`, JSON
presence and absence, and a dropped `smudge` spot reported on stderr while the others are still
counted. That last test inserts before the `</rdf:Seq>` that precedes `</arraw:spots>`, as the spec
says.

**Python bindings.**
- The `SpotId` caster is a faithful copy of the `LocalAdjustmentId` one (no bool, range 0 to
  2^32-1).
- `constructorDefault<float>` now gives the shortest decimal. In the regenerated stub, no existing
  float default changed.
- `canonicalise` raises `nextSpotId` with the `0xFFFFFFFF` guard.
- `Spot` is frozen and keyword-only, and the `radius` and `feather` getters read back the shortest
  decimal.
- `withSpotChanged` refuses `id=` and unknown keywords with `TypeError`, and an unknown id with
  `ValueError`. It goes through `withSpotReplaced`, which clamps and refuses non-finite values.
- The `add_spot` signature and the `HEAL` default in `nb::sig` are spelled so that `test_stubs`
  accepts them.
- `SpotListChange` is not bound.

I probed by hand that a `DevelopState` built in Python with spot id 0, with duplicate ids, or with
a radius below 0.001 is refused by `Photo.with_(state=...)` with a clear `ValueError`. Python
therefore cannot write such a spot into a sidecar through a photograph.

**Stubs.** They were regenerated. The `Stage` renumbering (`SPOTS = 2`) is a correct catch-up for a
stub that was stale since step 3, and not an unintended change.

**End to end (`test_SpotsEndToEnd.cpp`).**
- Each caller is compared bit for bit with `develop` plus `exportImage` of the expected state, and
  also against the picture without spots, so a caller that dropped the spots would fail.
- The thumbnail expectation mirrors `developThumbnail` in `src/app/ThumbnailWorker.cpp` line for
  line: half-size decode, `pyramidLevelFor` on the buffer, halving, and `LensCorrection{}`, which
  is right because the default negative has the lens off. It also uses a fresh cache root.
- The snapshot case computes the states before the session writes a sidecar.
- The Clone fixtures use a horizontal offset, as the ramp pitfall requires.

**Python tests.**
- They cover what the spec lists.
- The pixel assertions are sound for a 32x24 ramp: the disc is centred at x = 8 with r = 3.2 px,
  so columns `:4` and `13:` are untouched.
- CLI parity covers a rotated fixture and a resize.

**Docs.** `desired-features.md`, `todo.md`, the ADR status and amendment, and the plan all match
the spec's wording.

## Non-blocking findings

1. **Library inconsistency (pre-existing, step 2/3, not step 6).**
   - `arraw.develop(photo, state)` with a Python-built state accepts a spot with radius 0.0005.
     The pass only refuses `radius <= 0`, while `Photo.with_(state=...)` refuses anything outside
     0.001 to 0.1.
   - The render is harmless, but the two entry points disagree on what a valid state is.
   - Options:
     - (a) Leave it. The pass is lenient by design.
     - (b) Have `develop` validate spots as `Photo` does.
     - (c) Document it in the `Spot` docstring.
2. **`test_spots.py` imports**: `import json` is placed after `subprocess` in a separate block
   instead of in alphabetical order with the other standard-library imports. A cosmetic nit.
3. **Doc line width.** Several new lines go past the ~100-column wrap used in those files:
   - `desired-features.md`, the histogram sentence and the Reset All bullet.
   - `spots-plan.md`, the status line and step 6.

   Prettier-style rewrapping would fix them. A nit.
4. **The `just py-test <file>` recipe** appends its arguments to `tests/python`, so a single-file
   run still runs the whole suite. The engineer reported this correctly. It is a Justfile matter
   and outside this step.
5. **Thumbnail test fragility.** The expected image duplicates the worker's private render steps.
   If `developThumbnail` changes, this test must change with it. It is acceptable and documented
   in a comment ("What the worker renders, step by step"), but a shared helper would remove the
   duplication if it ever drifts.

## Production code

Unchanged by this review.
