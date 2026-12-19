# Review: the Standard Base Look fit (ADR 060, section 4)

Reviewer: Claude Opus 5.5, 2026-12-10. Inputs: [ADR 060](../adr/060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md),
the [base look study](../ideas/base-look-study.md), and the three workflow results (top-end tables, candidate fits, E5).
No production code, test or ADR was changed. Nothing is committed.

## Decision

**Standard** (`standard`, "Standard"), in the form of ADR 060 section 4:

| Field | Value |
|---|---|
| `baselineEv` | **1.83** |
| `ToneCurve` points (x, y) | **(0, 0), (0.3, 0.165), (0.6, 0.512), (1, 0.912)** |
| Free numbers | 3: `b`, L(0.3) and L(0.6). L(1) is tied to L(0.6) + 0.4, so the last secant is exactly 1 |
| Fitted on | the 7 non-adaptive Sony shots only (A6400 weight 1, A6700 weight 1; G16 and 400D weight 0) |

Catalogue checks (section 8), through a NumPy mirror of `curvePlanFor` and `evaluateCurve`:

- the curve is well formed: 4 points, x spacing at least 0.3, ends at x = 0 and x = 1, every y in [0, 1];
- L(0) = 0;
- it is monotone;
- the slope at 1 is 1.00 from the left, and the continuation above 1 also has slope 1. Fritsch–Carlson
  sets the end tangent to the last secant, so the curve has **no kink at 1**.

Under this look, sensor white renders at L\* 99.75 (no clip), and Y = 0.18 of the Linear render
lands at L\* 76.3.

**Pivot verdict:** the ADR's `P = L(greyPivot · 2^(b/2.2))` **fails E5**. I recommend
`P = L(greyPivot)` instead. This amends the accepted ADR, so it needs your decision (see [Pivot](#pivot-e5)).

## What I re-checked

1. **`fitfamilies.py` reproduces exactly.** I reran it into the scratchpad, and every theta,
   in-sample error, LOBO error and LOSO error in its summary matched to the printed digit.
2. **Arraw's spline differs from PCHIP.** `ToneCurve.cpp` uses Fritsch–Carlson with the end
   tangent equal to the end secant, while scipy PCHIP uses a three-point end formula. For the
   3-knot spline of `fitfamilies.py`:
   - the slope at 1 is 0.37 under PCHIP and 0.64 under Arraw;
   - the values differ by at most 0.014.

   So `finalfit.py` evaluates every spline through a mirror of `curvePlanFor` (float32 table of
   1024 entries, linear blend, slope 1 above 1). Refitting through that path moves the 3-knot rms
   only slightly (A6400 2.27 → 2.30).
3. **The weights pulled the fit away from the Sony bodies.** `fitfamilies.py` gave the G16 and
   400D 0.15 each. Those bodies want a baseline about 0.8 EV darker, and that pull leaves every
   family biased dark on the Sony bodies: −1.0 to −1.2 L\* on the A6400 and −2.2 to −2.5 on the
   A6700. Setting the Canon weights to 0 cuts the Sony error by 0.8 to 1.7 L\* rms. ADR 060
   ("must not pull the fit away from the Sony bodies") asks for that, so the decision uses
   Sony-only weights. The table below shows both.
4. **The summaries contain two problems.**
   - The "3-parameter parametric" fit pins c at 0.997, so it is really a 2-parameter gain + toe.
     I fitted it as P2.
   - The 2-knot spline has L(1) = 2.22, which a `ToneCurve` cannot hold (y must be ≤ 1).
5. **The arraw-cli check passed** (ADR step 4, by proxy). Each candidate was rendered through
   `arraw-cli export --exposure b --tone-curve-luma <points>`. With every Basic Tone slider at 0,
   the luma curve gives the same pixels as the base curve would at b1: a luminance ratio in the
   perceptual coordinate, slope 1 above 1, applied before the shoulder. The rendered L\*
   quantiles agree with the NumPy model to 0.1 to 0.4 L\* rms (table below).

## Families (all through Arraw's FC path, Sony-only weights)

Errors are rms L\* over p1 to p99. LOSO holds each Sony shot out and refits on the other six. In
the "LOSO A6400" column, the six held-out shots are combined by rms.

| Family | Params | b | In-sample A6400 / A6700 | LOSO A6400 / A6700 | Slope just below 1 |
|---|---|---|---|---|---|
| P2 gain + toe, `(1+t)p²/(p+t)` | 2 | 1.74 | 2.47 / 2.63 | 2.55 / 2.85 | 1.26 (kink) |
| **S3c kink-free, knots .3 .6 (chosen)** | **3** | **1.83** | **1.75 / 2.04** | **1.87 / 2.29** | **1.00** |
| S3 free, knots .3 .6 1 | 4 | 1.86 | 1.53 / 1.39 | 1.68 / 1.80 | 0.78 (kink) |
| S4c kink-free, knots .3 .6 .85 | 4 | 1.80 | 1.57 / 1.60 | 1.73 / 1.96 | 1.00 |
| S5 free, knots .1 .25 .45 .7 1 (best) | 6 | 0.78 | 1.40 / 0.70 | 1.57 / 1.39 | 0.51 (kink) |

With the study's weights (Canon bodies at 0.15) the same families give, in-sample A6400 / A6700:

| Family | In-sample A6400 / A6700 |
|---|---|
| P2 | 3.32 / 4.00 |
| S3c | 2.65 / 3.59 |
| S3 | 2.30 / 3.09 |
| S4c | 2.47 / 3.22 |
| S5 | 2.15 / 2.87 |

**Rule applied:** choose the fewest parameters whose A6400/A6700 error is within about 1 L\* of
the best, judged on LOSO.

- One A6700 shot cannot support an in-sample verdict: the 6-parameter fit reaches 0.70 on it by
  nearly interpolating it.
- S3c is the fewest-parameter family that passes: +0.30 / +0.90 against S5.
- P2 fails on the A6700 (+1.46), and its top end is wrong (p95 +3 to +7, p99 +5).

**arraw-cli renders against the camera** (`data/cli_check.json`; rms / bias in L\*):

| Candidate | A6400 | A6700 | Model's prediction (A6400 / A6700) |
|---|---|---|---|
| **Standard (S3c), b 1.83** | **1.70 / +0.76** | **1.81 / −0.22** | 1.77 / 2.02 |
| S4c, b 1.80 | 1.52 / +0.61 | 1.45 / −0.39 | 1.55 / 1.63 |
| S3, b 1.861 | 1.52 / +0.67 | 1.24 / −0.37 | 1.53 / 1.39 |

## Residuals of the chosen look (model minus camera, L\*)

| Percentile | p1 | p5 | p10 | p25 | p50 | p75 | p90 | p95 | p99 |
|---|---|---|---|---|---|---|---|---|---|
| A6400, mean of 6 shots (model) | +1.7 | +2.0 | +1.4 | +0.6 | +0.2 | +0.6 | +0.7 | +3.0 | +4.0 |
| A6400 (arraw-cli) | +1.6 | +1.9 | +1.4 | +0.8 | +0.3 | +0.7 | +0.7 | +2.9 | +3.5 |
| A6700 `_A671547` (model) | +1.5 | +2.1 | +2.0 | −0.4 | −1.9 | −1.0 | +0.1 | +4.3 | n/a |
| A6700 (arraw-cli) | +1.1 | +1.9 | +1.8 | −0.4 | −1.7 | −1.0 | −0.3 | +3.8 | +3.1 |

Per-shot rms (model):

| Shot | `DSC03443` | `DSC04869` | `_DSC2359` | `_XYZ9799` | `_XYW0937` | `_XYW1192` | `_A671547` |
|---|---|---|---|---|---|---|---|
| rms (L\*) | 1.28 | 1.61 | 1.73 | 2.00 | 2.28 | 1.55 | 2.02 |

From p25 to p90 the look is within ±2 L\* of the camera. Two systematic residuals remain:

- the deep shadows (p1 to p10) are 1.5 to 2 L\* too bright;
- the top 5 % is 3 to 4 L\* too bright, and up to +12 in single shots at p98 and p99.

Figures:

- [`finalfit_curves.png`](../ideas/base-look-study/figures/finalfit_curves.png): camera L\*
  against scene stops for each Sony shot, with Standard and S4c;
- [`finalfit_residuals.png`](../ideas/base-look-study/figures/finalfit_residuals.png): residuals
  by percentile, one line per shot, with the mean;
- [`finalfit_basecurve.png`](../ideas/base-look-study/figures/finalfit_basecurve.png): the
  curves on [0, 1.25].

## Why not the 4-parameter look, given that the top end misses E1

ADR E1 sets the bar: if p90 to p99 miss by more than 2 L\*, choose c2 or c3. S3c's mean over
p90, p95 and p99 is +2.4 (A6400, CLI), so it fails narrowly. The two 4-parameter fits meet the
bar on paper, but the local contrast (L\* per scene stop, by output band) shows how they do it:

| Output L\* | 40–50 | 50–60 | 60–70 | 70–75 | 75–80 | 80–85 | 85–90 | 90–95 |
|---|---|---|---|---|---|---|---|---|
| Camera, median over shots (number of shots) | 21.8 (7) | 18.6 (7) | 19.6 (5) | 20.0 (4) | 17.9 (1) | 10.0 (2) | none | none |
| **Standard, S3c** | 21.7 | 21.1 | 21.6 | 22.6 | 23.5 | 24.6 | 25.9 | 27.4 |
| S4c (kink-free, 4 parameters) | 22.1 | 19.6 | **16.3** | 19.1 | 23.9 | 27.0 | 27.9 | 28.5 |
| S3 (free, 4 parameters) | 21.8 | 19.2 | 17.5 | 17.5 | 18.6 | 21.0 | **28.8** | 29.9 |

- **The camera rolls off above about L\* 75.** All three looks get steeper there instead. The
  cause is structural: ADR 060 §2c continues the curve at slope 1 above 1, and the shoulder knee
  of 0.875 sits at about L\* 95. A curve that lives on [0, 1] cannot change either.
- **S4c is no better, just differently wrong.** It meets the 2 L\* mean by flattening 60–70 to
  16 L\*/stop (the camera has 20) and then re-steepening. That dip comes from the constraint, not
  the data.
- **S3 trades the dip for a kink.** It follows the camera up to L\* 80, but the slope jumps at
  p = 1 (out to L\* 85), from 18.6 to 28.8 L\*/stop, a 55 % step in the middle of sky gradients.
- **c3 does not help.** Freeing the shoulder amount with S3c sends it to the bound of 100, and
  p95 is still +3.2.
- **S3c is the honest choice.** It is smooth, has the fewest parameters, and its error is
  confined to where the data are thinnest: above L\* 80 there are 0 to 2 shots with any points.

## Pivot (E5)

These numbers use the chosen look and the quantile rows. Contrast at ±50 has slope 2^(±0.25).
Each value is the mean change over the 7 Sony shots. The camera medians of these shots run from
L\* 10 to 46.

| Pivot | Output L\* | Median, −50 / +50 | p5, +50 | p95, +50 |
|---|---|---|---|---|
| ADR's P = L(greyPivot · 2^(b/2.2)) | 76.3 | +5.3 / −5.4 | −3.3 | −0.6 |
| greyPivot, constant (today's code) | 49.5 | +2.7 / −2.9 | −2.7 | +5.3 |
| **L(greyPivot)** | **36.7** | **+1.2 / −1.3** | −2.2 | **+9.2** |

- **About P, Contrast is mostly a brightness control.** At +50 it darkens everything below
  L\* 76, the median by 5.4, and barely moves the highlights (p95 −0.6). The pivot sits near p95
  of these scenes, because b raises the Linear render's 0.18 to L\* 76. In Arraw's linear scale
  the camera's own mid-tone lies about b stops below 0.18.
- **About L(greyPivot), Contrast changes contrast.** It does what Contrast does under Linear: it
  pivots on whatever the look makes of the value Linear pivots on, at the crossing. The median
  moves by about 1 L\* and the ends spread symmetrically. For Linear, L is the identity, so the
  pivot resolves to the constant and the bits do not change. The implementation is the same as
  the ADR's (`contrastPivot` in the plan, a uniform in the shader); only the formula changes.
- **The E5 result does not support its own conclusion.** It said "P stands", but:
  - "grey is fixed about P" is true by construction (P is defined as that grey's output), so it
    is not evidence;
  - "Contrast +50 lifts p95 by up to +7 L\*, the wrong direction" is backwards, because raising
    the highlights is what added contrast does;
  - `e5.py` also writes `greyPivot_Lstar_through_L` equal to `P_Lstar`, which is a mislabelled
    field.

  Its own numbers (median ±5.2 about P against ±2.9 about greyPivot) point the other way.

**Options:**

- (a) **Recommended:** amend §2b to `P = L(greyPivot)`.
- (b) Keep the constant `greyPivot` after L. That needs no new plan field, uniform or shader
  change, but the median moves by ±2.8.
- (c) Keep the ADR's P. Contrast then acts as a brightness slider under Standard.

## What remains uncertain

- **The top end above L\* 80.** There are 0 to 2 shots with data, and the structural mismatch is
  described above. E1 should be treated as reopened: its 2026-12-08 result used a stand-in
  (exposure 1.3, Contrast 40, Blacks −30), not a fitted curve. The fix is the ADR's c2 (a curve
  domain beyond 1, so the look can roll off before the shoulder) or a lower default knee. Either
  would come later as `standard-2`, because shipped looks are immutable. Before the catalogue
  entry is frozen, look at a sky gradient by eye under S3c.
- **The deep shadows are +1.5 to +2 L\* (p1 to p10) on every Sony shot.** A lower L(0.3) would
  trade that against p25 to p50. It could also come from flare or the preview's black point.
- **The A6700 is one non-adaptive shot** (`_A671547`). Its LOSO error of 2.29 is "one scene
  predicted from the A6400s", which is not a body verdict. More A6700 frames with DRO off are the
  most valuable data still missing.
- **The Canon bodies are far off under Standard,** as the ADR accepts: the G16 is +19 L\* and the
  400D +13 (bias +19 and +13). This is E3's per-model baseline, the first extension.
- **b is not comparable to the ADR's "b ≈ 1.3".** b trades against L(1) (0.912 here). Across the
  families, b ranges from 0.78 to 1.86 EV for similar error.
- **The scenes are mostly low-key** (camera medians from L\* 10 to 46). A bright-scene set could
  move the top end and the pivot numbers.
- **The fit is luminance-only.** E2 (a chroma residual after the tone is matched) has not been run
  on this curve, and neither has E4 (cost).
- **The arraw-cli check is a proxy:** the luma curve with Exposure, not the `baseLook` code path.
  It must be repeated once `standard` is in the catalogue (ADR step 4).

## Files

New and uncommitted, under `docs/ideas/base-look-study/`:

- `scripts/finalfit.py` does the refit through Arraw's FC path, both weightings, LOSO, E5 with
  three pivots, local contrast and the figures. Its output is `data/finalfit.json`, and it runs in
  about 20 s.
- `scripts/cli_check.py` scores arraw-cli renders against the previews. Its output is
  `data/cli_check.json`.
- The figures are `figures/finalfit_curves.png`, `figures/finalfit_residuals.png` and
  `figures/finalfit_basecurve.png`.
- The renders are in the session scratchpad (`verify/std` for Standard, plus `verify/s4c` and
  `verify/s3`) and are not kept.

## E2 (colour), added 2026-12-10

**Verdict: inconclusive, so ADR 060 2(d) stands for v1 (no colour term).** The ±10% test fails on
the pooled Sony set, but most of the failure comes from which Creative Style the camera used, not
from the look. The remaining evidence is too thin to say whether a colour term is needed.

Inputs: `scripts/e2.py` and `data/e2_chroma.json`. Chroma is the ratio render/camera of summed C\*
per 30° hue sector, after the tone is matched. Sectors come from the camera hue, and pixels count
only at C\* > 10 and L\* 15 to 90.

What holds up:

- **The method is sound.** C\*ab and Oklab agree within 0.03. Taking the sectors from the render
  instead of the camera moves the ratios by 0.02 to 0.05. Clipping the camera to sRGB first changes
  nothing. I also re-ran it without the render's display clip (a scratchpad copy of `e2.py`, not
  kept). The Sony Standard-style and Neutral-style tables stay the same to within 0.01, except for
  one sector: on the A6400 Standard-style shots, skin/orange moves from 0.72 to 0.80. The A6700 moves
  in two sectors (red-orange from 0.80 to 0.96, skin from 0.83 to 0.87). So the display clip is not
  what causes the shortfall.
- **Creative Style decides the result.** The three Neutral A6400 shots give 0.97, 1.07 and 1.03 over
  all their pixels. The three Standard shots give 0.73, 0.70 and 0.69. The A6700 (style "Off") gives
  0.81. One factor cannot fit both styles.

Why the verdict is not "not needed":

- **The Neutral pass is thin.** Two of the three Neutral shots are nearly grey: 73% and 90% of their
  pixels have C\* ≤ 10, with mean C\* of 8.0 and 4.4. Only skin/orange (0.90, on the edge) and
  yellow (0.99) have data from 3 shots. Yellow-green (0.95) and blue (1.06) come from one shot each.
  There are no reds, cyan, magenta or real skin.
- **Style and scene are confounded.** The reds, where the ratio is worst at 0.53, appear only in the
  Standard-style shots. No scene was shot in both styles.

Why the verdict is not "needed" either:

- **The target style was never decided.** If the target is Neutral, the look already passes on the
  data there is.
- **The ADR's single colour term would not be enough for Standard.** The ADR's colour term is one
  Oklab factor `k`. The Standard-style shortfall depends on hue: red/red-orange 0.53, yellow 0.71,
  blue 0.79. The `k` of about 1.4 that the earlier E2 run proposed would leave reds near 0.75 and push
  blue to about 1.1, so it fails ±10% either way. Matching Standard needs a saturation term that
  depends on hue, which is a new design and not ADR 060 2(d) as written.
- **The tone curve was fitted on both styles together.** The ADR assumed one curve; its L\*
  residuals are not compared by style here.

Options (your decision):

- (a) **Neutral as the target.** Keep "no colour term", and record that the Standard look matches
  Sony Neutral in colour. A user who wants more colour uses Vibrance or Saturation. This is the
  cheapest option, and it is consistent with E4. *My recommendation for v1.*
- (b) **Sony Standard as the target.** Add a saturation term that depends on hue. That needs an ADR
  060 amendment and more data, which is a lot to add for one brand's style.
- (c) **Ship (a) now and add a more saturated look later**, under a new id (shipped looks are
  immutable), once the data below exists.

Data that would settle it:

- the same scenes in both Neutral and Standard style. Bracket the style in camera, or export one RAW
  twice from Imaging Edge;
- real skin, foliage, cyan sky and water, and magenta, with DRO off.

The G16 sits at about 1.0 and the 400D at 1.84, but neither result counts here. Both bodies are 13
to 22 L\* off in tone, so their chroma is not tone-matched. That is E3's per-model baseline problem,
not E2's.
