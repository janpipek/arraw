# Review: the clip-signal prototype (ADR 060, option B)

Reviewer: Claude Opus 5.5, 2026-12-11. Inputs:
- [ADR 060](../adr/060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md), section "Decided: blown areas
  stay white" and its amendment of 2026-12-11;
- [the shoulder-anchor review](claude-opus-5-5_2026-12-11_shoulder-anchor.md) (option A, and the proposal of B);
- the prototype in worktree `.claude/worktrees/wf_78df903b-0b6-1`. It is uncommitted, based on `0a6254b`, and
  changes only `src/core/PointwisePlan.h` (+20 lines in `developPixel`). It came with a report that I did not take
  on trust;
- for comparison, option A's prototype in `.claude/worktrees/wf_b50dc753-556-1`, and the old shoulder (B with
  `ARRAW_CLIP_BAND_EV=0`, which skips the new block and leaves the code as it was).

What I did. I rebuilt the worktree (`ARRAW_BUILD_PREFIX=container- just build`). I rendered 61 full-size 8-bit
PNGs on the CPU: the A6400 `XYW02519` and the A6700 `_A671547` at Exposure 0, −1 and −2 with w = 0 (old), 0.5,
1.0 and 1.5, and option A at the same exposures. I also rendered Dehaze 60, a sky mask with Exposure −1 (a
sidecar), mask plus Dehaze, 3000 K, lens vignetting correction, the Canon 80D `_MG_1870`, and a camera JPEG
(`IMG_2610.JPG`). I read the pixels with my own scripts, looked at 1:1 crops, and ran `arraw-tests ~[slow]`. I
did not run the GPU tests and did not time anything. No production code, test or ADR was changed. Scripts,
renders, stats and crops are in `/tmp/claude-1000/-workspace/48668ad3-3cf5-471a-868d-9be1ff2d062b/scratchpad/clipjudge/`.

## Verdict

**Go with changes, with w = 1.0 EV.** Option B does what ADR 060 asks for, and does it better than option A
on every test I ran. Blown areas are exactly 255 at every Exposure, under Dehaze, under a mask, and under both
together. It never raises chroma, and it leaves no coloured fringe. Everything outside the band is
bit-identical. The GPU mirror is about ten lines with no new uniform slot. The report's numbers hold, with one
correction (below).

Before it can merge, two defects must be fixed, plus the usual work:

1. **It also runs on JPEG, TIFF and working-space sources.** In those, a value of 1 is not sensor saturation.
   A camera JPEG at Exposure 0 has 15.5% of its frame brightened (mean +10.7 levels, max +16). Turn it on only
   for camera-native (RAW) sources.
2. **Lens vignetting correction moves the signal.** The lens stage multiplies the source by its gain before the
   chain, and it does not clip (ADR 050). With the A6400's profile at Exposure −1, about **1.13 M pixels that
   were not clipped are forced to pure 255** in the corners (48 k without the correction). Their baseline luma
   was 186 to about 202, and they were smooth sky with real gradation. The signal has to be read against the
   pixel's own sensor white, not against 1.
3. The usual work: a constant instead of the environment variable, a plan field, the GPU mirror, tests, the
   render digest, and ADR 061 (draft below).

The ADR must also state one consequence plainly. Exposure and Highlights no longer darken the top stop of the
sensor's range in proportion. At Exposure −1, unclipped pixels in the band are lifted by a mean of 49 levels.
The only way out is Filmic Highlights 0. See "What w costs".

## What I checked

### Clipped areas: exactly 255 (confirmed)

The mask is the pixels of the old render at Exposure 0 whose channels are all ≥ 247, eroded by 2 px. That is
3.43 M pixels on the A6400 and 63 k on the A6700. The tables give the share at 255,255,255, with the minimum
in brackets when it is below 255.

| Render | Old shoulder | Option A | B, w 0.5 | B, w 1.0 | B, w 1.5 |
|---|---|---|---|---|---|
| A6400, Exposure 0 | 0% (248) | 100% | 100% | 100% | — |
| A6400, −1 | 0% (188) | 100% | 100% | 100% | 100% |
| A6400, −2 | 0% (137) | 99.997% | 100% | 100% | 100% |
| A6400, Dehaze 60, −1 | 0% (153) | **0% (153)** | 100% | 100% | — |
| A6400, sky mask −1 (global 0) | 0% (188) | **0% (188)** | 100% | 100% | — |
| A6400, mask + Dehaze 60, global −1 | 0% (111) | — | — | 100% | — |
| A6400, 3000 K | 0% (128,210,255) | — | — | 100%, spread 0 | — |
| A6700, Exposure 0 | 0% | 99.991% (254) | 100% | 100% | — |
| A6700, −1 | 0% | 99.64% (249) | 99.991% (254) | 100% | 100% |
| A6700, −2 | 0% | 99.07% (246) | 99.949% (254) | 99.998% (254) | 100% |
| A6700, Dehaze 60, −1 | 0% (184) | **2% (234 mean)** | 99.991% | 100% | — |
| A6700, mask, mask + Dehaze | 0% | **0%** (mask) | 99.989% | 99.997–100% | — |
| A6700, 3000 K | 0% (128,197,255) | — | — | 99.998%, spread ≤ 1 | — |
| Canon 80D `_MG_1870`, −1 (proxy mask, 77 k px) | 0% (188) | — | **96.4% (254)** | 100% | — |

- The sky mask covers the whole clipped sky: the old render shows 188 there at global Exposure 0.
- **Correction to the report:** at w = 0.5 the Canon's clipped pixels are 3.6% at 254. Its decoded
  saturation lands a little below 1.0, because `adjust_maximum_thr = 0`. A narrow band turns that shortfall
  into a missing level. At w = 1.0 the smoothstep is flat enough near 1 that this does not happen. This is one
  more reason for 1.0, and a reason to end the smoothstep a little below 1 (see the ADR draft).

### Elsewhere: bit-identical (confirmed by construction and by pixels)

The block is guarded by `isfinite(knee)` and `s > 0`, so the old arithmetic runs unchanged outside the band.
Of the changed pixels, the lowest luma in the old Exposure 0 render was 188.2 to 188.5 at w = 1.0 (a linear
0.5, which is 2^−1), 219 to 220 at w = 0.5 and 160 at w = 1.5. Nothing below the band moved.

### Chroma: never raised (confirmed)

Across every exposure and both bodies, no changed pixel's channel spread (max − min) grew by more than 1 level,
which is rounding. Mean spread in the changed pixels fell (for example 3.8 → 1.0 on the A6400 at −1).
**Option A raised it** in 308 k to 430 k pixels on the A6400, by up to 101 levels, and on the A6700 by up to 229
levels at −2. In the A6700 crop, A shows orange fringes along the foliage against the blown sky. B shows none.

### Partly clipped pixels and fringes (confirmed)

In the ring 2 to 8 px outside the clip, the mean spread on the A6400 at −1 is 3.5 (old), 0.5 (A) and 0.1 (B at
any w). A has 20 to 92 pixels with spread above 25. The old shoulder and B have none. On the A6700 the ring is
real scene colour (foliage), and B lowers its spread mildly (8.9 → 5.4 at w = 1.0), with fewer outliers than
the old render. A has more (2810 → 4048). Pixels with one or two saturated channels and a min channel above
2^−w are whitened. That is intended, and it is what removes the fringe. See the reconstruction note below for
what it costs later.

### The bridge band: visible, mildly noisy, and w = 1.0 is the best of the three

The band is the 8×8 tiles that w = 1.0 changed at −2, outside the dilated clip, and smooth in the old render
(sd < 3). There are 28.3 k such tiles on the A6400 and 482 on the A6700. Luma tile sd, mean (p95):

| | Old | A | B 0.5 | B 1.0 | B 1.5 |
|---|---|---|---|---|---|
| A6400 −1 | 0.66 (0.86) | 1.76 (6.58) | 1.97 (3.78) | 1.68 (2.69) | 1.19 (2.08) |
| A6400 −2 | 0.51 (0.66) | 2.48 (10.75) | 2.88 (5.83) | 2.32 (3.71) | 1.57 (2.67) |
| A6700 −1 | 1.76 (3.73) | 5.09 (23.2) | 5.43 (17.3) | 4.34 (10.0) | 3.38 (7.9) |
| A6700 −2 | 1.32 (2.80) | 7.21 (36.5) | 7.70 (26.0) | 6.00 (13.7) | 4.45 (10.2) |

- A's mean looks similar, but its tail is three to four times heavier: a narrow speckled band. B spreads the
  same rise over a wider range.
- In a 1:1 crop of unclipped A6400 sky inside the w = 1.0 band but below the w = 0.5 band
  (`crop_A6400_ev-2.png`, at x 5500, y 150), w = 1.0 raises tile sd from 0.53 to 3.34. It shows as fine grain
  on a lifted sky, about like a couple of ISO stops more noise. It is visible at 1:1 and not at fit-to-screen
  (`overview_A6400.png`). The transition from the clipped sky to the blue-grey sky looks smooth there.
- At the A6700's foliage edge (`crop_A6700_ev-2.png`), w = 0.5 gives a tight, clean edge. w = 1.0 adds a soft
  glow into the leaves that reads as bloom, and w = 1.5 hazes the foliage visibly.
- Under the Base Look the case is milder. Standard adds about +1.6 to +1.8 EV, so Linear −1 and −2 here are
  about −2.8 and −3.8 under Standard. At +1.83 (the Standard proxy) B changes the band by at most 1.6 levels.
- **A spatially smoothed signal is not the fix.** I simulated it: s recovered from the w = 1.0 and w = 0 renders,
  box-blurred, and recomposed. It brings the sky's sd down to 0.8 (box radius 3) or 0.46 (radius 8). It also
  puts an obvious halo along every edge of the blown area (the last two panels of the A6700 crops). An
  edge-aware version would be a spatial pass with its own GPU work. Parked. Luminance noise reduction, which
  runs before the chain, already lowers the noise in `min(source)`, and with it the grain. I did not measure it.

### What w costs: the band is lifted at every Exposure

| | w 0.5 | w 1.0 | w 1.5 |
|---|---|---|---|
| A6400 pixels in the band (outside the clip) | 1.31 M | 1.91 M | 2.39 M |
| Lift at Exposure 0, mean / max (levels) | 4.8 / 9 | 9.6 / 16 | — |
| Lift at −1, mean / max | 35.9 / 68 | 49.3 / 70 | 49.8 / 72 |
| Lift at −2, mean / max | 63.4 / 118 | 83.4 / 119 | 81.7 / 120 |

This is the price of the goal, whichever mechanism is used. A pixel half a stop below saturation (min channel
0.7) gets s = 0.35 at w = 1.0, whatever Exposure, Highlights or a mask asks for. The detail survives, because
the map is monotone, but it is stretched and bright. Pulling Exposure down to "recover" the last stop before
clipping no longer works, and only Filmic Highlights 0 turns this off. A narrower w costs less range but is
steeper and noisier, and at 0.5 it misses 255 on the Canon. w = 1.0 is the best balance of the three and is
inside the range ADR 060 accepted. w = 1.5 is quieter, but it reaches 1.5 EV down (luma 160 at Exposure 0) and
visibly hazes edges. That is outside the accepted range.

### The two defects

**Non-RAW sources.** `developPixel` cannot tell what 1.0 means. For a camera-native source, LibRaw's
`highlight = 0` clips every white-balanced channel at 1.0, so `min = 1` is exactly "all channels saturated"
(`RawImport.cpp:187`). For a linearised JPEG it means file white. For a working-space source, which is what most
unit tests use, it is just a number, and values above 1 are legitimate. Turning the signal on only for
`CameraNative` (a plan field set in `planFor`) fixes the JPEG lift. It also makes 5 of the 7 failing tests pass
unchanged, because `test_Tone.cpp` and `test_ToneCurve.cpp` plan for `workingEncoding`.

**Vignetting correction.** The lens stage's output is "`RgbaF32` in the source's encoding … a gain above 1 does
not clip" (ADR 050). A corner pixel at 0.6 under a gain of 1.8 arrives at 1.08 and is forced to white. Options:
- **(a) Alpha carries the sensor white.** For RAW sources the lens stage writes its gain `g` into alpha
  (today a synthesised 1). The chain reads `s = smoothstep(lo·a, hi·a, min(rgb))` and writes alpha 1. The buffers
  are RGBA, so spots, the reduced preview and the GPU texture would most likely carry it (I did not check each
  one). Pro: no new plane, one more texel component
  read. Con: it gives alpha a second meaning for RAW. It must stay opaque on output, and a RAW never has real
  alpha.
- **(b) A separate one-channel plane** "sensor white at this pixel" from the lens stage, bound as a second
  texture. Pro: explicit. Con: memory, a checkpoint and a binding.
- **(c) The chain recomputes `g`** from the lens plan's radial table. Con: the chain would need the sensor
  radius of each output pixel, which means repeating the distortion mapping.
- **(d) Accept it.** Document that vignetting correction can whiten bright corners. I do not recommend this:
  it destroys real gradation in an everyday combination.

I prefer (a), then (b). This needs the photographer's call, because it touches ADR 050.

### Tests (confirmed)

My run of `arraw-tests ~[slow]` gave 2008 cases, 2001 passed and 7 failed, at the default w = 0.75. The failures
are at `test_Cli.cpp:760`, `test_Develop.cpp:111`, `test_ToneCurve.cpp:396` and `test_Tone.cpp:229/239/252/258`,
as reported. With the source gate, only `test_Cli.cpp:760` and `test_Develop.cpp:111` remain. Both use the
neutral DNG fixture, whose bright patches sit in the band. They should become properties: "below the band,
bit-identical"; "in the band, at least the rolled value"; "a stop down still darkens a pixel below the band".
I did not run `arraw-gpu-tests`. The shader is untouched, so pointwise parity will fail wherever the band
applies.

### The GPU mirror: much simpler than A

`main` in `develop.frag` already holds the source as `texel.rgb`. The mirror is one function of about ten lines
after `rollHighlights` and before the `probeAfterShoulder` stop, so the probe includes it. It needs one float,
`clipBandLow` (0 = off), which fits in the existing `padding` at offset 132 of `GpuPointwiseBlock` without moving
any `static_assert`. Use `colour + s * (1 - colour)` rather than GLSL `mix`, to match the CPU's rounding. Option
A needed a `clipLevel` uniform, a new Hermite-or-power roll with a divergent branch under masks, and per-pixel
`c` through masks and Presence, which was never written. Vignetting option (a) adds `texel.a` to the read and
`1.0` to the write.

### Highlight reconstruction later

B whitens exactly the pixels a reconstruction would recover: one or two channels clipped and the third high.
On the A6400 those have a min of 0.89 to 0.96, and 100% of them are whitened. So when reconstruction arrives,
`s` must not be computed from the reconstructed values. A reconstructed pixel can exceed 1 in every channel,
and `s` would erase it. `s` should become a per-pixel "unrecoverable" weight that reconstruction supplies, with
`smoothstep(min(source))` as the fallback when reconstruction is off. B gives that hook a single place, and the
signal (or the alpha of option (a)) is where it would travel. Under A, reconstruction would have to move `c`
above sensor white through the whole chain.

### Code notes for the real change

- Replace the function-local `static` and `std::getenv` with a plan field `clipBandLow` (and `1/(hi − lo)`
  precomputed), set by `planFor` for camera-native sources when the knee is finite. Drop `<cstdlib>`.
- Give it a name and a doc comment, for example `whitenClipped(plan, source, colour)` in `TonePlan.h`, beside
  `rollHighlights`, and note that `develop.frag` mirrors it.
- The new field is part of `PointwisePlan`'s `==`, so the render digest and the checkpoint keys pick it up. It
  is after the curve-input tap, so `preTapLocalFieldsOf` does not change.
- Vignette and grain still act after the blend and may move white, as before (shoulder-anchor review).
  Colour Grading's highlight tint also moves white. Both are the photographer's request, and the ADR should
  say so.

## Draft of ADR 061 (replaces the draft in the shoulder-anchor review)

> **061 — Blown areas stay white: a clip signal from the source blends to white after the shoulder**
>
> Status: proposed.
>
> *Context.* ADR 010's shoulder approaches white without reaching it, so a sensor-clipped pixel renders light
> grey: 248 at Exposure 0, 188 at −1, 137 at −2. It gets greyer whenever Exposure, Basic Tone, a curve,
> Dehaze or a mask pulls it down, and it keeps any white-balance cast (128,210,255 at 3000 K). ADR 060 decided
> (2026-12-10) that blown areas stay white whatever Exposure is. A first prototype anchored the roll to a
> per-photograph clip level `c`. It missed masks and Presence (a blown sky stayed 153 under Dehaze), it bridged
> to white over 0.19 EV, which speckled the sky, and it raised chroma (up to +229 levels). See
> [review](../reviews/claude-opus-5-5_2026-12-11_shoulder-anchor.md) and
> [review](../reviews/claude-opus-5-5_2026-12-11_clip-signal.md).
>
> *Decision.*
> - **The clip signal.** For each pixel, `s = smoothstep(lo, hi, m)`, where `m` is the minimum of the three
>   channels of the pixel as it enters the pointwise chain, divided by that pixel's sensor white: 1, or the lens
>   stage's vignetting gain when that correction is on. `lo = 2^−1` and `hi` is just below 1 (for example
>   0.99) to absorb white levels that land a little short. The band is **1 EV** wide. `m = 1` means every
>   white-balanced channel reached LibRaw's clip (`highlight = 0`).
> - **The blend.** After the shoulder, before the colour block: `colour ← colour + s · (1 − colour)`. A pixel
>   with `s = 0` is not touched, so everything more than 1 EV below saturation is bit-identical to ADR 010.
>   The shoulder keeps its shape and the Filmic Highlights amount keeps its meaning.
> - **Where it applies.** Only to camera-native (RAW) sources, and only when Filmic Highlights is above 0.
>   Filmic Highlights 0 stays the true neutral (ADR 010), and blown areas then follow Exposure. JPEG, TIFF and
>   working-space sources are unchanged.
> - **What follows from where it is.** The signal comes from the source, so masks, Presence, curves, Basic Tone
>   and white balance cannot grey a blown area or tint it. The blend moves toward neutral white, so it never
>   adds chroma. The colour block, the vignette and grain act later and may move white when asked to.
> - **Sensor white per pixel** travels from the lens stage in [alpha / a plane of its own — to decide]. It is 1
>   when vignetting correction is off.
> - CPU (`whitenClipped` beside `rollHighlights`) and GPU (`develop.frag`, one float `clipBandLow` in the
>   pointwise block's padding) change together. The `probeAfterShoulder` stop includes the blend.
>
> *Consequences.*
> - Linear's bits change only where the source's min channel is within 1 EV of saturation. At Exposure 0 that
>   band is lifted by about 10 levels (max 16). Under Standard it is at most 2.
> - **Exposure, Highlights and masks no longer darken the top stop of the sensor's range in proportion.** At
>   Exposure −1 under Linear, that band is lifted by a mean of 49 levels. Its detail survives, stretched, and at
>   1:1 it shows a little more grain (tile sd about 0.5 → 2–3 levels at Linear −2). Filmic Highlights 0 is the
>   way to see that stop unaltered.
> - Pixels with one or two channels clipped and the third within the band are whitened, which removes coloured
>   fringes. A future highlight reconstruction supplies its own "unrecoverable" weight in place of
>   `smoothstep(m)`, and never computes `s` from reconstructed values.
> - ADR 010's "approaches white without reaching it" holds for the shoulder alone. Its note is annotated.
>   ADR 050 is annotated for the sensor-white output.
> - Tests: exactly white for a clipped source at Exposure −2, 0 and +2, under Dehaze 60, under a mask with
>   Exposure −1, and at 3000 K; bit-identical below the band; chroma spread never grows; vignetting correction
>   does not whiten an unclipped corner; a JPEG source is unchanged; GPU parity.
>
> *Alternatives.* (A) A clip level anchored in the chain: right for global settings, but per pixel it needs a
> second tone evaluation under masks and Presence, and it bridges over 0.19 EV. (C) A per-photograph `c`, with
> masks documented as a limit: Dehaze on a blown sky is too common to accept that. A band of 0.5 EV: grainier,
> and it misses 255 on the Canon 80D. A band of 1.5 EV: outside what ADR 060 accepted, and it hazes edges. A
> spatially smoothed signal: no grain, but halos at every edge of a blown area. The Filmic Highlights amount
> setting `w`: possible later, as a handle on the band, not needed now.

## Open questions for the photographer

1. Sensor white through the lens stage: (a) alpha, (b) a separate plane, or (d) accept whitened corners?
2. JPEG and TIFF: leave unchanged (recommended), or treat file white as blown too?
3. A fixed w = 1.0 (recommended), or w driven by the Filmic Highlights amount?
