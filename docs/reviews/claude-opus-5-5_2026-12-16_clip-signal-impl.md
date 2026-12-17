# Review: the ADR 061 implementation (blown areas stay white)

Reviewer: Claude Opus 5.5, 2026-12-17. Subject: the uncommitted changes on `clip-signal-impl` in the worktree
`.claude/worktrees/clip-signal`, based on `a8ef9b0`. The spec is
[ADR 061](../adr/061-blown-areas-stay-white-a-clip-signal-from-the-source-blends-to-white-after-the-shoulder.md)
and [the clip-signal review](claude-opus-5-5_2026-12-11_clip-signal.md). I did not take the implementer's
report on trust.

What I did:
- Read the whole diff and the new `tests/test_ClipSignal.cpp`.
- Rebuilt the worktree (`ARRAW_BUILD_PREFIX=container- just build`) and ran every suite.
- Built the base commit (`git archive HEAD`) in the scratchpad.
- Rendered about 70 full-size exports with both `arraw-cli` binaries: the A6400 `XYW02519` and the A6700
  `_A671547`, `--no-sidecar` or a sidecar mask, plus the camera JPEG `IMG_2610.JPG`.
- Read the pixels with my own scripts, against each RAW's decoded per-pixel minimum channel (`arraw.load`
  from the worktree's Python module).
- Diffed the CPU render digest between the two builds.

I changed no production code, test or ADR. `just format-check` is clean, so `just format` changes nothing.
Scripts, renders and outputs are in
`/tmp/claude-1000/-workspace/48668ad3-3cf5-471a-868d-9be1ff2d062b/scratchpad/r2/` and `.../scratchpad/r2-scripts/`.

## Verdict

**Ready to merge after the documentation fixes in findings 1 and 4. No code change is needed first.** The
mechanism is what ADR 061 decided, and CPU and GPU agree. I measured these myself:
- A sensor-clipped pixel is exactly 255 (8-bit) and 65535 (16-bit), under Standard and Linear and at every
  Exposure I tried. That holds under Dehaze, a mask, a mask with Dehaze, and 3000 K.
- Nothing below the band moves.
- JPEG sources and Filmic Highlights 0 are bit-identical to the base.
- The vignetting limitation is the size the ADR says, and no worse.

Two things are open:
- The ADR and todo text added by the implementer misreads its own measurement (finding 1).
- With the default colour noise reduction, a RAW's clipped pixels can miss exact white by a level or two
  (finding 2). It is small, the tests miss it, and it needs a decision, not necessarily a fix.

## Test runs (container, this worktree)

| Suite | Result |
|---|---|
| `arraw-tests '~[slow]'` | 2047 cases, all pass |
| `arraw-tests '[slow]'` | 33 cases, all pass |
| `arraw-widget-tests` | 405 cases, all pass (the known MaskOverlay failure did not occur this run) |
| `arraw-gpu-tests` (lavapipe) | 185 cases, all pass |
| `just py-test` | 814 passed, 2 skipped |
| `just format-check` | clean |

## Findings, most severe first

### 1. Medium (docs): the "Standard moves 4 to 5 levels" note misreads the measurement

The implementer added a paragraph to ADR 061's Consequences and an open item to `docs/todo.md`. Both say a
Standard render moves "by at most 4 levels (A6400) and 5 (A6700) at Exposure 0", which is "more than the 'at
most 2' below, which came from a Linear +1.83 EV proxy". The numbers are right, but they measure a different
thing. They are the largest move of any one channel. The ADR's "at most 2", and the review's 1.6, are
luminance.

My measurement, at Exposure 0 under Standard against the base build:

| | Luma move, max | Luma move, mean of changed | Largest move of one channel | Largest rise of the min channel |
|---|---|---|---|---|
| A6400 | 1.35 | 0.90 | 4 | 4 |
| A6700 | 2.15 (2.29 with colour NR off) | 0.77 | 5 (6 with NR off) | 5 (6) |

The largest single-channel move equals the largest rise of the minimum channel. So the extra levels are the
blend making near-white colours more neutral, which is what it is meant to do. A proxy does not explain them.
Every pixel that moves already had its brightest channel at 253 or more in the base render.

The same mix-up applies to Linear at Exposure 0. The luma lift is 17 (A6400) and 20 (A6700) at most, mean 8.0
and 6.8. The ADR says "about 10 (max 16)". The largest single-channel move is 25 and 32.

Fix:
- Reword the added paragraph to give both measures and the reason.
- Drop the todo item "the Standard top end moving by 4 to 5 levels … rather than the 2 the ADR first said", or
  turn it into a statement.
- In the bullet below, correct the Linear max to about 17 to 20 luma, or say "luma".
- The same section says "The seven shoulder tests that feed mid-grey values become properties of the band".
  Only the two end-to-end tests were rewritten, because the source gate leaves `test_Tone.cpp` and
  `test_ToneCurve.cpp` alone. The sentence should say that.

### 2. Low: default colour noise reduction keeps some clipped pixels short of exact white; the tests do not see it

`defaultStateFor` turns on colour noise reduction for every RAW (`rawDefaultColorNoiseReduction`). It runs
before the chain. ADR 061 reads the signal from the pixel "as it enters the chain", so it reads it after the
denoise. Colour NR keeps brightness and smooths chroma at blotch size, so it moves colour from the surrounding
sky or foliage into clipped pixels. Their minimum channel falls below `hi = 0.99`, as low as about 0.91.

Decoded-clipped pixels (source min ≥ 0.998):

| Render | Default (colour NR on) | Colour NR 0 |
|---|---|---|
| A6700, Exposure −2, 8-bit | 99.966% at 255, min 253 | 100%, min 255 |
| A6700, Exposure −2, 16-bit TIFF | **78.2%** at 65535, min 65067; 91.3% of the 2-px-eroded interior | 100% |
| A6400, Exposure −2, 8-bit | 100.000% (rounded), min 250 | 100%, min 255 |
| A6700, 3000 K, Exposure −1, 8-bit | 99.922%, min 252 | (not rendered) |

- **What it looks like.** At most 2 to 5 levels short in 8-bit, mostly within a few pixels of the clip
  boundary. That is not the grey sky ADR 060 objected to.
- **Why the tests miss it.** `test_ClipSignal.cpp` develops `DevelopState{}`, which has colour NR at 0, on a
  neutral ramp whose rows are all the same. There, chroma NR has nothing to move.
- **The same effect elsewhere.** It also explains why some pixels below the band seem to change when the band
  is measured from the decode (101 to 1151 px). Every one of them has a neighbour in the band. With colour NR
  at 0, I found no changed pixel with a source min ≤ 0.5 in any render.

Options:
- (a) Accept it and say so in the ADR. "Exactly white" then holds for the chain's input, not the decode.
- (b) Have colour NR leave alone a pixel whose input min is at least `hi`. That is a small rule in the denoise
  stage, on both backends.
- (c) Carry the signal from the decode. This is the same plumbing as the postponed per-pixel sensor white, and
  it would fix both limitations together.

Whichever you choose, add a test that develops `defaultStateFor(camera)`, or a state with colour NR on, on a
clipped patch next to a coloured one. I recommend (a) now and (c) when the sensor-white work happens.

### 3. Low: cached thumbnails do not follow the change

Two keys decide whether a stored thumbnail is current:
- `ThumbnailCache::developedKey` (`src/app/ThumbnailCache.cpp:107`);
- `snapshotThumbnailKey` (`src/core/SnapshotThumbnails.cpp:55`), stored in sidecars as `renderKey`.

Both hash the file and the settings. Neither includes anything about the engine's rendering. After this change,
existing photographs keep their cached film-strip thumbnails and their snapshot thumbnails with the old grey
skies until their settings change, while the preview shows white. The gap existed before this change (the Base
Look and other rendering changes have the same problem), but this change makes it easy to see.

Options:
- (a) Add an engine render-version constant to both keys' ingredients and bump it with changes like this.
  Snapshot keys stored in sidecars would then be regenerated once.
- (b) Accept it and clear the thumbnail cache in release notes.
- (c) Leave it.

I recommend (a), as a separate change.

### 4. Low (docs): the public and user-facing descriptions of Filmic Highlights do not mention the blend

Filmic Highlights 0 now also turns off "blown areas stay white". The following descriptions still describe only
the shoulder:
- `include/ToneSettings.h` `filmicHighlights`: "Not a switch … a photographer changes how much rather than
  whether".
- `include/Develop.h` (the `develop` overview: "its brightest values are rolled toward white").
- The tooltip in `src/app/SettingPresentation.cpp:143`.
- The CLI help ("save for a gentle roll-off … `--filmic-highlights 0` turns it off").

One sentence in each would do. For example: "A RAW's sensor-clipped areas are also held at white (ADR 061)
while it is above 0." The `TonePlan.h` comment on `rollHighlights` ("approaches white without ever reaching
it") is still true of the shoulder alone and can stay. `docs/photo-development.md` §4.4 is pinned to an older
commit and was not updated for the Base Look either, so leave it for its next refresh.

### 5. Nit: code and style

- **A fixed scale beside a variable low end.** `whitenClipped(clipBandLow, …)` takes the low end as a
  parameter but uses the fixed `clipBandScale = 1/(0.99 - clipBandLowValue)`. The shader also hard-codes
  `(clipBandHigh - 0.5)`. Both agree today, because `clipBandLow` is only ever 0 or 0.5. Any other value would
  silently not end at `clipBandHigh`. The ADR asked for `1/(hi - lo)` precomputed in the plan. Options: compute
  the scale from the parameter in both, put it in the plan (and in the GPU block, which has no spare word), or
  make the parameter an on/off flag. Optional while the band is fixed.
- **NaN input.** For a NaN source, the CPU returns `colour` unchanged (`std::clamp` passes the NaN, then
  `!(s > 0)`), while GLSL `min`/`clamp` with NaN are undefined. The two backends could differ only for a NaN
  source, which no stage produces. Not worth code.
- **`tests/test_ClipSignal.cpp`:**
  - `<array>`, `<string>` and `<utility>` are not used.
  - `rampOf` and `fixtureCamera` have noun-form briefs. CLAUDE.md wants verb forms for functions, for
    example "Builds a grey ramp…".
  - `sameBits`, `pixelOf` and `spreadOf` have no brief.
  - The file-level `///` comment after `using namespace` will attach to the next entity in Doxygen; a `//`
    comment would avoid that.
- **ADR 061's status line** names the branch `clip-signal-impl`, which goes stale after the merge. Also, the
  implementer set the ADR to "accepted, 2026-12-17". Please confirm that acceptance is yours; I take your "go on"
  as yes, but the ADR should record who decided.

## What I verified and found correct

**Clipped is exactly white.** The share of decoded-clipped pixels at 255,255,255 in the implementation's
8-bit render, with the base's minimum for comparison. "100%" with a minimum below 255 means a handful of
pixels at the boundary (finding 2).

| Render | A6400 (3.43 M px) | A6700 (98 k px) |
|---|---|---|
| Standard, Exposure 0 | 100%, min 255 (base 251) | 100%, min 255 (base 252) |
| Standard, −1 | 100%, min 254 (base 244) | 100%, min 255 (base 247) |
| Standard, −2 | 100%, min 250 (base 206) | 99.966%, min 253 (base 211) |
| Dehaze 60, −1 | 100%, min 254 (base 244) | 100%, min 255 (base 247) |
| Global mask −1 (sidecar) | 100%, min 255 (base 187) | 100%, min 255 (base 187) |
| Mask −1 with Dehaze 60 | 100%, min 255 (base 153) | 100%, min 255 (base 180) |
| 3000 K, −1 | 100%, min 248 (base 158) | 99.922%, min 252 (base 139) |
| Linear, Exposure 0 / −2 | 100% / 100% (base 233 / 127) | 99.989% / 99.882% (base 239 / 131) |
| All of the above with colour NR 0 (Exposure 0, −2) | 100%, min 255 | 100%, min 255 |
| 16-bit PNG, Exposure 0, colour NR 0 | 100% at 65535 | 100% at 65535 |

**Below the band, bit for bit.** With colour NR 0 there are 0 changed pixels with a source min ≤ 0.5, at
Exposure 0 and −2 in 8-bit and at Exposure 0 in 16-bit, on both cameras. With the default NR, every changed
pixel below 0.5 has a neighbour in the band (finding 2). By construction, `s = 0` returns `colour` untouched,
and `test_ClipSignal.cpp` checks that bit for bit.

**Off where it should be off.**
- Filmic Highlights 0 at −1: 0 changed pixels on both cameras.
- `IMG_2610.JPG` at Exposure 0 and −1: bit-identical to the base.

**Chroma.** No changed pixel's channel spread grows by more than 1 level in 8-bit or 16-bit output, which is
rounding. That matches the report. In the working space, the unit test checks that it never grows. A JPEG
export (`--quality 100`) shows growth of up to 7, from the JPEG encoder's chroma handling, not from the blend.

**CPU against GPU (lavapipe, `--device gpu --allow-software`).**

| | Exposure −1 | Mask and Dehaze |
|---|---|---|
| A6400 | max 1 level, 529 px differ | max 1, 856 px |
| A6700 | max 1 level, 819 px differ | max 1, 1144 px |

The GPU renders clipped pixels at 255 just as the CPU does.

**Formulas match.** `TonePlan.h` `whitenClipped` and `develop.frag` `whitenClipped` have the same structure:
- an off-gate `!(low > 0)`;
- `min` of the three source channels;
- `clamp((m - low) * 1/(0.99 - 0.5), 0, 1)`;
- the smoothstep `x*x*(3-2x)`;
- an `s > 0` early return;
- the blend written as `c + s*(1-c)`, not `mix`.

Both read the source as the chain receives it: `developPixel`'s argument on the CPU and `texel.rgb` on the GPU.
Both apply the blend after `rollHighlights` and before `adjustColor`, and the `AfterShoulder` probe includes
it. The GPU source texture is RGBA32F, so the two backends read the same source values.

**Layout.**
- `clipBandLow` replaces the padding word at offset 140.
- The `static_assert`s for 132, 136, 140 and 144 hold.
- The shader declares the float in the same place, and std140 puts `hueShift[2]` at 144.
- `test_GpuShaderLayout.cpp` now lists the member and no host-only padding.
- `packPointwise` copies the field.

**Plan, digest and keys.**
- `PointwisePlan` keeps a defaulted `==`, so the new field is part of it. The checkpoint rule (`staleReason`,
  plan equality) and the render digest follow it.
- `test_ProcessingPlan.cpp`'s field count is 9.
- The field sits after the curve-input tap, so `curveInputFieldsOf` correctly leaves it out.
- The CPU render digest, which I diffed myself: 500 of 4040 lines moved, all
  `cpu/linear-32x24-warmwb.dng/<25 states>/{develop, until-pointwise, until-geometry, until-resize,
  until-effects}`. `bayer-32x24.dng` and every non-RAW source are unchanged. That matches the report.

**The RAW gate.** `planFor` sets the field only when `std::holds_alternative<CameraNative>(encoding)` and the
knee is finite.
- **Where `CameraNative` comes from.** Only `RawImport.cpp` creates it (LibRaw, `highlight = 0`, which clips
  every white-balanced channel at 1). Python cannot construct it.
- **Linear DNGs.** A linear DNG is decoded by LibRaw and counts as RAW, which is right: 1 is its WhiteLevel.
- **A working-space source.** It does not pass the gate, and `test_ClipSignal.cpp` checks both encodings.
- **Thumbnails and the preview.** They plan from a buffer that keeps the encoding (`halved`, the pyramid and the
  half-size decode all copy it).

**Thumbnails, previews and histograms.**
- Everything that renders, including thumbnails, snapshots, the preview pyramid and both backends, goes
  through `planFor` and the single `developPixel`/`develop.frag` site. No path calls `rollHighlights` without
  the blend.
- The pyramid's 2×2 box filter keeps a clipped interior at exactly 1.
- The curve-input histogram is taken before the shoulder and is unaffected, as intended. The output histogram
  and the clipping overlay (`ClippingMask.h`, any channel at 255) are computed from the render. They will now
  flag sensor-clipped skies at every Exposure, and lowering Exposure no longer clears the warning. That is the
  ADR's intent, and worth a line in the release notes.

**The vignetting limitation, A6400 with its lensfun profile.** I counted pixels that are white with
`--lens-corrections vignetting` but not without it, with a source min below 0.99:
- about **1.10 M** at Standard −1;
- about **1.06 M** at Standard −2;
- about **1.07 M** at Linear −1.

That is the ADR's "about 1.1 M at Exposure −1", not worse. How visible it is depends on the look:
- At Standard −1, those pixels were already at a luma of 251.6 to 255 in the base, so the change is hard to
  see.
- At Standard −2 they were 216 to 236.
- At Linear −1 they were 185 to 201, which is the review's case. There it is visible.

The ADR's remedy (a lower vignetting amount) still applies. It is still the case worth revisiting with the
per-pixel sensor white.

**Tests are rewritten as properties, not weakened.**
- **`test_Develop.cpp`.** Below the band, a pixel equals the shoulder's value bit for bit. In the band, it is
  at least the shoulder's value and at most 1. A clipped pixel is exactly 1. Both "something rolled" and
  "something blended" must happen. One check is lost: "untouched below the knee" for values in [0.5, 0.875].
  The blend is meant to change those values, so the loss is correct.
- **`test_Cli.cpp`.** A pixel below the band still darkens by more than 20% a stop down. A pixel in the band
  darkens, but proportionally less. The clipped column is exactly 1.
- **New tests.**
  - CPU: the plan gate, bit-identity below the band, monotonicity, no chroma, and exact white under both
    looks, ±2 EV, Dehaze, a mask with Dehaze, 3000/9000 K and the tone controls.
  - GPU: parity on a band-dense source, the probes, ±2 EV, Dehaze, 3000 K, a mask and Filmic Highlights 0.
- **Gaps.** No test uses the default RAW state with colour NR (finding 2). No test uses a mosaic fixture
  in the band (`bayer-32x24.dng` stays below it).

**Housekeeping.**
- No environment variable, `getenv`, debug output or prototype code is left.
- Includes follow the CLAUDE.md groups.
- The Doxygen briefs on the new production code are in the right form.
- ADR 010's note is dated and links ADR 061.
- `docs/todo.md` has the step, with the open items (but see finding 1).

## Answers to the brief's checklist

| Item | Result |
|---|---|
| Clipped sky 255 at Exposure 0/−1/−2, under Dehaze and a mask | Yes (the table above); a few boundary pixels at 250 to 254 with colour NR on (finding 2) |
| Below the band bit-identical | Yes: 0 pixels with colour NR 0 |
| Filmic Highlights 0 and JPEG unchanged | Yes, bit-identical |
| Standard moves by at most ~1.6 levels at the top end | In luma, 1.35 (A6400) and 2.15 (A6700). Per channel, 4 to 6, from the min channel rising (finding 1) |
| Chroma never raised | Yes, ≤ 1 level of rounding in the output |
| CPU against GPU export | Max 1 level, < 0.005% of pixels |
| Uniform layout and static_asserts | Correct, and tested |
| CPU and GPU formulas identical | Yes (one nit on the shared constants) |
| Field in `==`, digest and checkpoint keys | Yes |
| No env var or debug code | Yes |
| The gate is `CameraNative` | Yes; a working-space source fails it, and a linear DNG passes it, as it should |
| Tests are properties, not weakened | Yes |
| Docs updated | Yes, with errors (findings 1 and 4) |
| Code style | Yes, with nits in the test file |
| Thumbnails and histograms | Rendered through the plan; the cached thumbnails are stale (finding 3) |
| Vignetting corner case | As the ADR says, not worse |
| 16-bit and 8-bit export | Exact 65535 and 255 with colour NR 0; with NR on, see finding 2 |

## Fixes and recheck

Fixed by Claude Sonnet 5.5, 2026-12-17, in the worktree, uncommitted.

| Finding | Action |
|---|---|
| 1 | ADR 061 Consequences now gives luma (1.35 / 2.15) and the largest single channel (4 / 5, 6 with colour NR off) and the reason. Linear is "about 7 to 8 mean, max 17 / 20 luma, 25 / 32 per channel". "Seven shoulder tests" is replaced by the source gate leaving `test_Tone.cpp` and `test_ToneCurve.cpp` alone, with two end-to-end rewrites. The `docs/todo.md` "4 to 5 levels" item is removed. |
| 2 | Option (a): accepted and recorded in the ADR with the measured numbers. New test "With the default colour noise reduction a clipped patch is white to within a level" develops `defaultStateFor(camera)` on a clipped patch beside a coloured one (min channel above 0.98). It is a tolerance, not exact, by design. |
| 3 | Real but older than this change and the reviewer recommended a separate step, so no code. Recorded in the ADR Consequences and `docs/todo.md` (engine render version in both keys). |
| 4 | One sentence each in `include/ToneSettings.h`, `include/Develop.h`, the app tooltip and the CLI export help. |
| 5 | `whitenClipped` and the shader now compute the scale from the low-end parameter (`clipBandScale` removed). The test file lost the unused includes, got verb-form briefs, and the file comment is `//`. The ADR no longer names the branch. NaN left as is. |
| Decision | The ADR status now says acceptance was on the user's "go on", recorded by the implementer. **Still open: Jan to confirm that is his decision.** I did not write that he decided. |

Recheck (container build, rebuilt after the edits; the GLSL change compiles and the parity tests pass):
`arraw-tests` 2081 cases pass, `arraw-widget-tests` 405 pass, `arraw-gpu-tests` 185 pass (lavapipe),
`just py-test` 814 passed 2 skipped, `just format-check` clean. The known MaskOverlay and Progress failures did not occur.
