# Review: spots plan step 2, the CPU Spots pass (round 1)

- Reviewer: claude-opus-5-5, 2026-12-02
- Scope: `src/core/SpotRemoval.{h,cpp}`, `tests/test_SpotRemoval.cpp`, the two CMake list entries.
- Against: ADR 058 (§3, §4 and the amendment "the pass's numbers and edge rules"), the step-2 spec.
- Verdict: **approve**. No blocking findings.

## What I ran

- `ARRAW_BUILD_PREFIX=container- just build`: up to date, no warnings in the new files.
- `arraw-tests "[spots]"`: 38 cases pass. Full `arraw-tests`: 1974 cases pass. `arraw-widget-tests`:
  341 cases pass. `just format-check`: clean.
- A scratch program (outside the repo) linked against the debug `libarraw.a`, to measure the real
  margins behind the test tolerances:

  | Test | Tolerance | Measured |
  |---|---|---|
  | 5, half-pixel offset | 1e-5 (spec 1e-6) | 6.0e-8 |
  | 6, Heal on a gradient | ≤ 1e-5 | 6.0e-8 |
  | 6, Clone in the disc | ≥ 0.05 | 0.080 (prototype 0.08) |
  | 7, Heal with its ring cut by the frame | ≤ 1e-5 | 6.0e-8 (Clone would give 0.224) |
  | 11, quarter size against export | ≤ 0.01 | 0.00549 (prototype 0.0055); change 0.226 |

  The C++ reproduces the NumPy prototype, so the ADR amendment stands as written.
- Extreme inputs (radius 1e-30, radius 1e30, positions ±1e30): no crash or hang; the clamps in
  double before casting work.

## Correctness against the spec and ADR 058

All verified:

- **Geometry.** Positions are normalised per axis, the radius uses the long edge, and pixel
  centres are at `x + 0.5`. `ox` and `oy` are differences in double. The boxes are clamped in double
  before the cast, and an empty box skips the spot.
- **Bilinear.** The input is clamped to [-1, W] and the taps to [0, W-1]. The lerp is written out
  as the spec gives it, so `tx == ty == 0` returns `a` bit for bit. Test 4 relies on this.
- **Paired ring.**
  - An offset counts only when `1 <= d < 1.5`, the destination is in the ring box (so in the
    frame), and the source index lies in [0, size-1] on both axes. The row check is hoisted out of
    the x loop, which is equivalent.
  - Each row writes its own entry, and the rows are summed in order on the caller. A count of zero
    gives an offset of 0.
- **One spot.**
  - The banded body reads only the image and writes only scratch. Scratch is copied back on the
    calling thread.
  - `std::lerp` is used for RGB (with the offset) and for alpha (without it). The results are not
    clamped.
  - A source that overlaps its own disc reads the image as it was before the spot. Test 4's 8 px
    case shows this.
- **Order.** Spots run in list order, each on the output of the ones before.
- **Progress.**
  - There is one weight per `forEachRowBand` that runs: ring ×2 for Heal, then the disc, and only
    for spots whose disc box is not empty. A ring box is never empty when its disc box is not, so
    the declared units match the run units.
  - An empty `unitWeights` (every spot off the frame) gives `units_ == 0`, which the debug assert
    allows.
  - The vector outlives the span, and the step-3 comment is there.
- **Validation** happens before the empty-plan and empty-image early return, as the spec orders it.
  Every message names its field.
- **`spotWeight`** handles feather 0 before calling `smoothstep`. A positive feather that is tiny
  (below float epsilon) makes `smoothstep(1, 1, d)` divide by zero. For `d < 1` that gives `-inf`,
  which is clamped to 0, so the weight is 1. That is correct and needs no change.
- **Thread safety.** `sums[row]` and the scratch rows are disjoint between bands, and the image is
  only read while the bands run.
- **Scale invariance.** The pass has no pixel minimum and no widening, as the amendment requires.
  Test 11 checks this, and its pixel check really sees the spot.

## Findings

### Non-blocking

1. **Test 5's deviation rests on a wrong claim** (`tests/test_SpotRemoval.cpp:246`). The report
   says the result "is not exact to 1e-6 in float". The measured worst error is 6e-8, which is 17
   times inside the spec's 1e-6. Tighten it to `1e-6F` as specified. At 1e-5 the test still tells
   a half-pixel sample (step 0.005) apart, so it is not useless, but the deviation is not justified.
2. **Test 14's completion run checks little** (`tests/test_SpotRemoval.cpp:457`).
   `fractions.empty()` can never be true, because `ProgressRoot` publishes on construction. The
   test would also pass if `applySpots` never reported. Suggestions:
   - assert that `fractions.size()` exceeds the reports seen before the call;
   - assert that the last fraction is 1, since the Lens stand-in is the only weighted step;
   - or both.

   The cancellation deviation (cancel on the first report after the stand-in span is open) is
   reasonable. It guarantees that the throw comes from `applySpots` itself, so I accept it.
3. **Missing `<bit>` include** in the test for `std::bit_cast` (`sameBits`). It compiles through a
   transitive include.
4. **Test 3's pixel check skips x ≥ 128.** All of the disc lies in x < 128, so pixels with x ≥ 128
   should stay bit-equal at 1. One extra `REQUIRE` would cover the rest of the frame. This is a
   nit.
5. **The box is computed twice**, in the progress pre-pass and again in `applySpot`. It is cheap
   and deterministic, so the two always agree. A small `std::vector<Box>` (or passing the boxes in)
   would make "units declared = units run" true by construction rather than by sharing one
   function. This is optional.
6. **Test 1** uses `scene(64, 48)` and also checks the format. That is fine. Test 14 uses a 400×300
   pair instead of test 12's plan, which the spec allows.

### Style (CLAUDE.md)

- The includes follow the grouping rules, and so do the Doxygen comments: noun briefs on the
  types and fields, verb briefs on the functions.
- There are no templates, and the anonymous-namespace types match the spec.
- `requireFinite`, `validate`, `boxAround`, `sampleBilinear` and `distanceInRadii` have no `///`
  brief, while `healOffset` has one. That is acceptable for file-local helpers, but adding one-line
  briefs would make the file consistent.

## Hand-off to step 3

None of the findings affect step 3's interface. `SpotsPlan` and `ResolvedSpot` are as the spec
gives them, with defaulted `==`. `applySpots` takes the image by value, so the driver can pass
`input.clone()` or `toRgbaF32(input)` without a second copy.
