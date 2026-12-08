# Review: spots plan step 3, `Stage::Spots` after Lens (round 1)

Reviewer: claude-opus-5-5, 2026-12-02. Against ADR 058 (sections 2, 3, 5, 6 and the amendments),
`docs/ideas/spots-plan.md` step 3 and the step 3 implementation spec.

**Verdict: approve.** Nothing blocks. There are four minor doc and test findings below.

## What I checked and ran

- Build: `ARRAW_BUILD_PREFIX=container- just build` had no work left. `just format-check` is clean.
- The suites, run by me:
  - `arraw-tests`: 1983 cases passed.
  - `arraw-widget-tests`: 341 passed.
  - `arraw-gpu-tests` on llvmpipe: 180 passed.
  - `[spots]` alone: 47 CPU cases and 5 GPU cases passed.
- Digests: I reran both `[.digest]` suites into new files.
  - `cpu-before.txt` and `gpu-before.txt` are exact prefixes of the new output. Their timestamps
    show they were written seconds before the first enum edit.
  - Every extra line belongs to a `/spots-` state.
  - My output is byte-identical to the engineer's `*-after.txt`.
- The SIGABRT the engineer saw in "A Save on another thread waits for the writer's lock and both
  changes land": I ran that case 10 more times and all runs passed. That code does not touch the
  stage table or the plan, so it is unrelated to this step. Worth tracking as a possible new flake.

## Correctness against the design

- **Frames.** `spotsPlanFor` maps each destination and source with `correctedFrom(*brushFrameOf(lens), p)`.
  - Positions are copied unchanged when there is no distortion. Where the map fails, the position
    is kept unmapped, as for a brush dab.
  - Vignetting and lateral CA alone give the same block as no lens (tested).
  - The folded table keeps an unmappable destination and maps its source (tested).
- **Scale invariance.** The block holds normalised positions and long-edge radii and reads no
  size. The 160x100 and 80x50 sources give the same block, and so does the Photo overload. The
  pass works out pixels from the size of the buffer it gets, so pyramid levels and half-size
  decodes share one block.
- **Plan.**
  - The `stagesOf` order is correct.
  - `fieldCount == stageCount + 1` still holds (it compiles).
  - `sameAtTap` compares the spots block, which it must: the curve input and the histogram read
    the spotted image. Test 8 covers this.
  - The encoding-only `planFor` is left alone, as specified.
- **CPU driver.**
  - `applySpots(std::move(pixels).take(), ...)` clones a borrowed rung, so the ladder's Lens rung
    is never written through.
  - A borrowed integer source is converted to float by `HostPixels::take`. The collapsed `RgbaU16`
    case is tested.
- **Ladder.** `keepsRung(Spots)` holds only when the pass runs.
  - A spot edit resumes from Lens, from Denoise with the lens off, and from the source with neither.
  - A develop edit resumes from Spots.
  - Removing every spot drops the rung.
  - All of this is tested on the CPU, and the core of it on the GPU.
- **Region.** The region cut happens at the resize, after the pass. A region render is
  bit-identical to the crop of the whole render, with and without straighten (tested).
- **Progress.**
  - `loopWeightsOf` and `applySpot` share `discBox` and `ringBox`, and both skip on an empty disc
    box. The ring box contains the disc box, so a Heal spot always runs two row-band loops.
  - The unit count therefore always matches the debug assert in `ProgressSpan`. The weights vector
    is declared before the span.
  - `renderStepWeights[Spots]` equals the sum of `spotLoopWeights` at the source size, which is
    the size the pass runs at.
- **GPU.** `spotsOnGpu` returns the image itself for an empty plan.
  - With spots, it checks for cancellation, reads back, runs the host pass (which opens its own
    span) and uploads.
  - `GpuContext::upload` keeps size, encoding, orientation and pixel scale, so the Lens boundary's
    source encoding passes through.
  - The device result is bit-identical to the host pass on the read-back, and the Spots rung is
    resident.
- **Switches and bindings.** All five `switch`es gained the case, as did the Python enum, the
  stub and `test_negative.py`. The stub values shifted correctly.
- **The deviation in the colour tests.** `test_ColorAdjustments.cpp` and `test_ColorGrading.cpp`
  were updated by index to 0–2 unchanged, 3 changed and 4 unchanged. This is correct, and it was
  needed because the pointwise group moved to index 3.

## Findings (non-blocking)

1. **Stale doc on the second `developOnGpu` overload** (`src/gpu/GpuDevelop.h:100`).
   - Its `@return` still says "in the working encoding … at every boundary after
     ::arraw::Stage::Denoise". The first overload was corrected to "after ::arraw::Stage::Spots".
     The Lens and Spots boundaries are in the source encoding, so this line was already wrong
     before this step and is still wrong.
   - The `progress` parameter on that overload also lacks the new note "the Spots pass … notices
     it inside".
   - Fix: copy both sentences from the first overload.
2. **ADR 058 amendment, "Correction to Consequences"**: "`sampleOnGpu` … pays it at the sample's
   size" is wrong.
   - `sampleOnGpu` runs the stages from the uploaded source, and the Spots pass runs before the
     resize. The round trip is paid at the source's size, that is, the size of the pyramid level
     uploaded.
   - The sentence came from the spec. Fix: "at the source's size".
3. **The GPU cancellation test overstates its second half** (`tests/gpu/test_GpuSpots.cpp`).
   - "Cancelled before the read-back, nothing is transferred and the pass says so" uses a channel
     cancelled before the render. That throws at the first check of the render (Denoise), not at
     `spotsOnGpu`'s `throwIfCancelled`. So the check before the read-back is not exercised.
   - Fix, either of:
     - Reword the comment.
     - Test the check itself: cancel from the last Lens report, or call `developOnGpu(atLens, …,
       Stage::Spots)` with a channel that is already cancelled.
4. **The no-read-back claim is not asserted.** The GPU test title says "nothing is read back", but
   only the bits and the progress steps are checked. This is acceptable, since the early return is
   trivial, but the title promises more than the test checks. Fix, either of:
   - Drop the clause.
   - Assert that the Spots checkpoint shares the Lens image (if `DeviceImage` exposes an identity).

## Notes, no action needed

- **CPU cancel test (test 7).** A cancel during the first Spots report would also throw at any
  later check. So the test proves the render cancels, not that it cancels inside the pass. The
  unit test in `test_SpotRemoval.cpp` covers cancelling inside the pass.
- **The `[.spotsbench]` pass figure includes `image.clone()`.** Its label says so.
- **ADR 058 amendment numbers.** It keeps the architect's llvmpipe numbers and adds the rerun
  (295 ms and 175 ms). This is honest. No hardware GPU figure exists yet, and "Open" says so.
- **Python stub.** It was edited by hand, and `just py-test` was run afterwards and left it
  unchanged, so it matches generation.
- **Style.** The includes, `///` briefs and anonymous-namespace constants follow CLAUDE.md. The
  constants' measurement comment says how they were measured and that large spots are
  over-weighted.
