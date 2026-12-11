# Review: the clip-anchored shoulder prototype

Reviewer: Claude Opus 5.5, 2026-12-11. Inputs:
- [ADR 060](../adr/060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md), section "Decided: blown areas
  stay white, so the shoulder anchors to the clip" (the file is uncommitted in `/workspace`);
- [ADR 010](../adr/010-linear-exposure-perceptual-tone-one-shoulder.md) and [ADR 027](../adr/027-colour-adjustments-follow-the-tone-chain.md);
- the prototype in worktree `.claude/worktrees/wf_b50dc753-556-1`. It is uncommitted, based on `0a6254b` and
  touches 4 files: `TonePlan.h`, `PointwisePlan.h`, `ProcessingPlan.cpp` and `test_ProcessingPlan.cpp`. It has a
  report that I did not take on trust.

What I did. I rebuilt the worktree with `ARRAW_BUILD_PREFIX=container- just build`; it was up to date. I rendered
full-size PNGs on the CPU with the prototype and, as the baseline, with `/workspace/build/container-debug/arraw-cli`
(the old shoulder). I read the pixels, compared the two renders, recomputed the transfer curve independently, and
ran `arraw-tests ~[slow]`. I did not run the GPU tests and did not render on a GPU. No production code, test or ADR
was changed. The scratch outputs are in
`/tmp/claude-1000/-workspace/48668ad3-3cf5-471a-868d-9be1ff2d062b/scratchpad/judge/` and the scripts in
`/tmp/claude-1000/-workspace/48668ad3-3cf5-471a-868d-9be1ff2d062b/scratchpad/judge_scripts/`.

## Verdict

**Go with changes.** The curve family is right. With global settings, a clipped sky comes out at exactly
255,255,255 at every Exposure I tried. Everything below the knee is bit-identical. The curve is monotone, and its
slope is 1 at the knee and 0 at `c`. Before it can merge, four things must change:

1. **A colour bug.** When Exposure is below 0, highlights near the clip get *more* saturated: up to +95 levels of
   channel spread, for example (195,182,104) becomes (231,211,45). Clamp the chroma retention to the range [0, 1].
2. **The bridge at Exposure < 0 is too short.** The knee sits 0.19 EV below the clip at every exposure. That
   gives a ×10 (at −1 EV) to ×24 (at −2 EV) stretch in the encoded output. In a real sky gradient it shows as a
   speckled band of amplified noise (figure below). The ADR has to choose how wide the band is.
3. **`c` is one scalar per photograph.** Dehaze, which is common on skies, leaves a blown sky grey: 234 at
   Exposure 0, 153 at −1. Masks do the same by construction. Either `c` becomes per pixel (see the options), or
   the ADR states the limit explicitly.
4. **The GPU mirror, the tests and the removal of the debug print.** These are the usual work, listed below.

I also recommend prototyping **option B** (a per-pixel clip signal taken from the source) before committing to
the plumbing that option A needs. It removes problem 3 entirely and makes the GPU mirror trivial.

## What I checked

### Clipped pixels: exactly 255 at every Exposure (confirmed, with global settings)

Mask: the pixels that are 248 in every channel in the baseline at Exposure 0 (fully clipped), eroded by 2 px.

| Render (XYW02519, A6400, full size) | Baseline mean | Prototype mean | Prototype share at 255 |
|---|---|---|---|
| Exposure 0 | 248,248,248 | 255,255,255 | 100% |
| Exposure −1 | 188,187,188 | 255,255,255 | 100% |
| Exposure −2 | 137,137,137 | 255,255,255 | 100% |
| Exposure +1.83 | 254,254,254 | 255,255,255 | 100% |
| Highlights −100 | 242 | 255 | 100% |
| Whites −100 | 235 | 255 | 100% |
| Luma curve `0,0;1,0.8` | 205 | 255 | 100% |
| Contrast 60, Exposure −1 | 208 | 255 | 100% |
| Clarity 80, Exposure −1 | 188 | 255 | 100% |
| Saturation 80, Exposure −1 (colour block, ADR 027) | 188 | 255 | 100% |
| Filmic Highlights 5 or 100, Exposure −1 | 188 | 255 | 100% |
| **Dehaze 60** | 234 | **234** | **0%** |
| **Dehaze 60, Exposure −1** | 153 | **153** | **0%** |
| **Vignette −80, Exposure −1** | 131 | **179** (min 155) | 0.7% |
| Grain 50 | 247 | 252 (min 233) | 52% |
| Filmic Highlights 0, Exposure −1 | 188 | 188 | 0% (the true neutral, as designed) |
| Temperature 3000 K | 128,210,255 | 253,255,255 | 0% |
| Temperature 3000 K, Exposure −1 | 92,154,255 | 248,254,255 | 0% |
| Temperature 9000 K, Tint 40, Exposure −1 | 230,192,152 | 255,255,254 | 0% |

- On the A6700 `_A671547`, the clipped pixels are 100% at 255 at 0 and +1.83, and 99.97% at −1 (edge pixels at
  254). On the Canon `_MG_1870`, 1.5% of the frame is clipped; it stays at 254.6 on average at −1. That is the
  only clipped Canon sample, and it shows that LibRaw's saturation for the 80D/400D family lands near (1,1,1) as
  the report assumes.
- The report's numbers hold. The "0.5% brightest" statistic in the report mixes partly clipped pixels into the
  bucket, which is why it shows 254.5 on the A6700. With a clean mask, the result is exactly 255.

### The region that is not blown: unchanged below the knee (confirmed)

Every pixel that changed had a baseline maximum channel at or above the knee: ≥ 241 at Exposure 0 (the knee is
240.6), ≥ 177 at −1 (the knee is 176.8), and ≥ 241 at +1.83 (the knee is held at 0.875 in absolute terms).
Below the knee the prototype is bit-identical to the old shoulder.

### Monotone and continuous (confirmed analytically and numerically)

I recomputed the curve in float32 independently of the report's ramp, with Filmic Highlights 25 (k = 0.875).

- The curve is monotone. The only negative step is one float32 ulp (1.2e-7) at Exposure −2, which is noise.
- The slope just above the knee is 1.00–1.04 (the sample spacing); the slope at `c` is 0; `out(c)` is exactly
  1.0.
- The Hermite branch with m0 = s and m1 = 0 is monotone for s ≤ 3. At s = 3 it equals `1 − (1 − x)^3`, so the
  switch to the power branch is C¹-continuous in s. The prototype's reasoning is correct.

### What happens to the highlights below the clip (the knee-as-fraction-of-`c` question)

**They never get darker. They get brighter, and that is the main cost.** Exposure ≤ 0 means `c ≤ 1`. Then the
line from the knee to (c, 1) has a slope of 1 or more, so any curve with slope 1 at the knee and slope 0 at `c`
lies *above* the identity. At `c ≤ 1` the "shoulder" is an expansion into white, not a compression.

sRGB output by distance below the clip (Filmic Highlights 25):

| EV below clip | Exp −2 old → new | Exp −1 old → new | Exp 0 old → new | Exp +1.83 old → new |
|---|---|---|---|---|
| −0.30 | 124 → 124 | 171 → 171 | 233 → 233 | 254.2 → 255 |
| −0.19 (knee for ≤ 0) | 129 → 129 | 177 → 177 | 241 → 241 | 254.3 → 255 |
| −0.15 | 131 → **152** | 179 → **189** | 243 → 244 | 254.3 → 255 |
| −0.10 | 133 → **199** | 182 → **217** | 245 → 249 | 254.3 → 255 |
| −0.05 | 135 → **239** | 185 → **244** | 247 → 253 | 254.3 → 255 |
| 0 (clip) | 137 → 255 | 188 → 255 | 248 → 255 | 254.4 → 255 |
| Peak slope, output per input sRGB level | **23.6** | **10.8** | 1.4 | — |

- **Exposure 0:** a gentle change, at most +7 levels in the last 0.19 EV. This is fine.
- **Exposure < 0:** the last 0.19 EV below the clip is stretched by ×10 to ×24. In the A6400 sky at −1, where
  the clipped area grades into sky that is not clipped, the 8×8-tile standard deviation rises from at most 1.2
  levels to 11. That is a visible, speckled, cream-tinted band (the 1:1 crop is `judge/crop_1to1.png`; the
  wider view is `judge/crop_sky.png`). It grows as Exposure goes down: about ×190 at −4. This is the price of
  "blown stays white while everything else darkens". Some band of input must bridge grey to white, and its
  width decides how steep the bridge is. With 0.19 EV it is too narrow. With a band of 1 EV, the stretch at −1
  falls to about ×2.3 on average (×3.5 at the peak), at the cost of lifting a wider band of real sky.
- **Exposure > 0:** the knee stays at 0.875 in absolute terms, and the power branch (s ≈ 21 at +1.83) pushes
  everything above about 1.25 linear (roughly 1.5 EV below the clip) to 255. The old shoulder kept about 3
  levels of separation there (251–254), which was hardly visible either. Under the Standard proxy
  (`--exposure 1.83 --tone-curve-luma '0,0;0.3,0.165;0.6,0.512;1,0.912'`, `c` = 3.18) the change is at most
  ±1.5 L\*, and p99 moves by up to +0.7 L\* on four Sony shots. **ADR 060's fit does not need redoing.**
- **The meaning of the slider changes when `c ≤ 1`.** At Filmic Highlights 100 and Exposure 0, a luminance of
  0.7 renders at 0.748, not below 0.7. That is why `test_Tone.cpp:259` fails. "More Filmic Highlights" now means
  a brighter top end at Exposure 0, where it used to mean softer, more compressed highlights. The ADR has to say
  so, or reshape the curve.
- **Dead zone:** at Filmic Highlights 0 < amount < 9.5, the margin `c/1.05` sets the knee, so all those amounts
  render the same.

### The white-balance cast on a clipped white: neutral only at `c`, amplified just below it (bug)

The `(1 − x²)` factor does make a pixel at `c` neutral. Below `c`, however, the roll *lifts* luminance, so
`ratio = rolled / luminance > 1`. The retention `ratio^1.5 · (1 − x²)` then exceeds 1, and the chroma deviation,
which is already scaled by `ratio`, grows by `ratio^2.5`.

- At Exposure −1, the channel spread (max − min) grew by more than 3 levels in 4.8% (A6400) and 9.6% (A6700) of
  the changed pixels. The worst cases were +19 and +95 levels; the A6700 example is (195,182,104) → (231,211,45).
- At 3000 K, the clipped sky's fringe pixels are about 1% below `c`. They keep a cyan cast (253,255,255 at 0,
  248,254,255 at −1).
- At Exposure 0 and above the effect is negligible (worst +1 level), because the ratio stays near or below 1.

**Fix:** `retention = min(ratio, 1)^1.5 · (1 − x²)`, or make the fade a function of `x` alone. In either case
the retention must never exceed 1.

### What masks and Presence need (not done; confirmed by code and by Dehaze)

`clipLevelFor` uses the photograph's global `toWorking`, tone and curves. `developPixel` uses `plan.clipLevel`
for every pixel, while `amountsAt` gives masked pixels their own Exposure, tone and Temperature/Tint balance
(ADR 044). So a mask with Exposure −1 over a blown sky renders it grey, exactly as before. Presence runs
between Basic Tone and the curves, it depends on the context, and `clipLevelFor` skips it. Dehaze 60 is
therefore unchanged from the baseline (grey), and Clarity was only white in my test because a flat clipped area
has no local contrast.

### What the GPU needs

`develop.frag:537` still has the old shoulder, so the app's GPU path renders blown areas grey and fails parity.
I did not re-run the 45 parity failures the report lists, but they are expected. The GPU needs a `clipLevel`
float in `GpuPointwiseBlock`: the layout is pinned by `static_assert`s in `GpuPlan.h`, so a new offset and a
re-check of the std140 padding are needed. It also needs the new `rollHighlights` (Hermite or power, with the
chroma clamp), and the per-pixel `c` from whichever option is chosen. `pow` and `min` behave the same in GLSL;
the branch on `slope >= 3` is uniform without masks and divergent with them.

### Tests that pin the old shoulder

`arraw-tests ~[slow]` in the worktree gives 2004 passed and 4 failed, which matches the report:
- `tests/test_Cli.cpp:793`: the exported roll-off stays below 1 (it is now 1.0);
- `tests/test_Develop.cpp:113`: `bent < straight` (the roll now lifts: 0.908 > 0.903);
- `tests/test_Tone.cpp:239`: 0.9375 at white;
- `tests/test_Tone.cpp:259`: a stronger amount gives `rolled(0.7, 100) < 0.7` (it is now 0.748).

The following tests silently test the `c = 1` shape through the default argument, and need `plan.clipLevel`
passed explicitly: `tests/test_ToneCurve.cpp:88` and `:394`, `tests/test_ColorAdjustments.cpp:348`,
`tests/gpu/test_GpuPointwise.cpp:1015`. `tests/test_ProcessingPlan.cpp` goes from 7 to 8 fields. I would also
remove the default argument: it hides call sites that forgot `c`.

### Code notes

- Remove the debug print and the `<cstdio>`/`<cstdlib>` includes in `ProcessingPlan.cpp`.
- `rollHighlights` checks `isfinite(knee)` before it clamps `clipLevel`; that is fine. The fallback to 1 for a
  `c` that is ≤ 0 or not finite (for example a curve that sends white to 0) silently renders blown areas at the
  old level. A comment should say so.
- `plan.pointwise` built outside `planFor` keeps `clipLevel = 1`. Either compute it in `pointwisePlanFor`-like
  code shared by every builder, or assert.
- Vignette and grain act after the shoulder, so they move white (the table above). That is reasonable for
  grain. For vignette, the ADR should state that a post-crop vignette may darken blown corners, as Lightroom's
  "Paint Overlay" style does. Lightroom's "Highlight Priority" style would be a later option.

## Options for `c` under masks and Presence

**A. Per-pixel `c` from the chain (the prototype, extended).** For each pixel whose amounts differ from the
global ones, run sensor white through `toWorking`, the pixel's balance and Exposure, `shapeTone(at.tone)`,
`applyPresence` with the pixel's own context, and the curves, and take the luminance. Pixels without masks and
without Presence use the scalar from the plan.
- Pro: it is what ADR 060 says, and `c` stays a luminance anchor.
- Con: it roughly doubles the tone stage on masked or Presence pixels. It means a second Presence evaluation
  for a white sample, the GPU has to mirror all of it, and it is fragile. Every new stage before the shoulder
  must remember to feed `c`.

**B. A clip signal taken from the source, blended after the shoulder.** Compute
`s = smoothstep(lo, 1, min(source channels))` on the decoded colour before `toWorking`, where a value of 1 is
sensor saturation and `lo` = 2^−w for a band of w EV. After `rollHighlights`, apply
`colour = mix(colour, white, s)`.
- Pro: it follows masks, Presence, curves and WB automatically. It costs one min and one smoothstep, and it is
  trivial on the GPU. Below the band, every pixel is bit-identical to ADR 010 (Linear unchanged outside the band
  even at Filmic Highlights > 0). The roll keeps its old compressive shape, so the slider keeps its meaning, and
  the blend cannot raise chroma.
- Con: it is not the anchoring that ADR 060 describes. The band is defined in sensor EV, not in output. "Blown"
  means all channels are saturated (`min`), so pixels with only one or two channels clipped are not whitened;
  that is the same as the prototype. It interacts with any future highlight reconstruction (compute `s` from
  the unreconstructed source). It needs its own prototype.

**C. Accept the scalar `c` for now.** Document that masks and Presence do not keep blown areas white, and add
per-pixel `c` later.
- Pro: it is the smallest step. Con: Dehaze on a sky is common, so the promise "blown areas stay white" breaks
  in an everyday case.

My order of preference is B, then A, then C. B needs one more short prototype. The same width question (w)
applies to all three.

## Draft for the new ADR

> **061 — Blown areas stay white: the shoulder ends on white at the sensor's clip**
>
> *Context.* ADR 010's shoulder approaches white without reaching it. A sensor-clipped pixel therefore renders
> light grey (248 at Exposure 0, 188 at −1), and it gets greyer whenever Exposure, a tone control, a curve or a
> mask pulls it down. ADR 060 decided (2026-12-10) that blown areas stay white whatever Exposure is.
>
> *Decision.*
> - The **clip level** `c` is the luminance that sensor white (every channel at saturation, (1,1,1) in the
>   decoded buffer) has at the shoulder's input, after `toWorking`, white balance, Exposure, the baseline, Basic
>   Tone, Presence and the tone curves. It is **per pixel**: the plan carries the photograph's value, and a
>   pixel under a mask or under Presence computes its own [option A] / it is replaced by a per-pixel clip signal
>   from the source [option B].
> - The roll starts at the knee `t = k · min(c, 1)`, where `k = 1 − amount/200`, and never closer to `c` than a
>   margin of 5%. The knee is never above white, because the roll has to land on it, so for `c > 1` it stays at
>   `k`. Between `t` and `c`, luminance follows a cubic Hermite with slope 1 at `t` and slope 0 at `c` while
>   `(c − t)/(1 − t) < 3`, and `1 − (1 − x)^s` beyond that, which is the same curve at s = 3. At `c` and above,
>   the pixel is exactly white and neutral.
> - **The bridge below the clip is at least w EV wide** [to be fixed by measurement; 0.19 EV is too narrow
>   below 0 EV, and 0.5–1 EV is the range to test]. For `c < 1` the knee is `c · 2^−w` rather than `k · c`, so
>   lowering Exposure lifts a fixed band of sensor range into white. The steepness of that band, and so its
>   noise gain, is stated and accepted.
> - **Chroma fades and never grows:** retention = `min(ratio, 1)^1.5 · (1 − x²)`, so a clipped white is
>   neutral at `c` whatever the white balance, and a lifted highlight is never more saturated than it was.
> - At `c ≤ 1` the roll lifts the top of the range into white instead of compressing it. A larger Filmic
>   Highlights amount then brightens the highlights below the clip. This is accepted [or: the amount scales the
>   band width w, not the knee].
> - Filmic Highlights 0 stays the true neutral (ADR 010): no roll, and blown areas follow Exposure.
> - The guarantee holds at the shoulder's output. The colour block (ADR 027) keeps a neutral white white.
>   Vignette and grain act later and may move it; a vignette darkens blown corners.
> - CPU (`TonePlan.h`) and GPU (`develop.frag`, plus a `clipLevel` uniform and the per-pixel path) change
>   together.
>
> *Consequences.* Linear's bits change in the top band at every amount above 0, which ADR 060 accepts. ADR
> 010's "approaches white without reaching it" is superseded, and its shoulder note is annotated. Tests that pin
> 0.9375 at white or a compressive roll at `c ≤ 1` are rewritten as properties: exactly white at `c` for
> Exposure −2, 0 and +2; bit-identical below the knee; monotone; slope 1 at the knee; chroma never amplified;
> white under a mask with Exposure −1 and under Dehaze. ADR 060's Standard fit moves by at most 1.5 L\* at the
> top and is not refitted.
