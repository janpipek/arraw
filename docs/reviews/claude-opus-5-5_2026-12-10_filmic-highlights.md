# Review: should the Filmic Highlights default move from 25 to 0?

Reviewer: Claude Opus 5.5, 2026-12-10. Inputs:
- the highlight check from the Sonnet render step (`scripts/highlights.py`, `data/highlights.json`, `figures/highlights_*.png`);
- [ADR 060](../adr/060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md), including its uncommitted section "Decided: Linear need not stay bit-identical";
- [ADR 019](../adr/019-develop-settings-live-in-an-xmp-sidecar-and-in-json.md) and [ADR 051](../adr/051-the-sidecar-is-versioned-as-a-whole-and-old-versions-are-read-forever.md);
- `Sidecar.cpp`, `DevelopState.cpp`, `TonePlan.{h,cpp}`;
- the [Base Look fit review](claude-opus-5-5_2026-12-10_base-look-fit.md).

No production code, test or ADR was changed, and nothing is committed.

## Verdict

**Keep the default at 25 (option c).** Under the proposed Standard look, 0 is worse than 25 on every
measure I could find. 0 is never better on any shot, and the camera data points towards *more* roll-off, not less.
ADR 060 allows the change "only if … the shoulder fights the look's S". That condition is not met.

## What I added to the check

The Sonnet step rendered a **stand-in** (+1.3 EV, Contrast 40, Blacks −30). That is not the look we
are about to ship, so I repeated the check under the **Standard proxy**: `--exposure 1.83 --tone-curve-luma
'0,0;0.3,0.165;0.6,0.512;1,0.912'`, the chosen S3c look, as in `cli_check.py`. I ran it at shoulder
0, 25, 50 and 100, and added three things:
1. the camera match of the whole tone scale, `cli_check.py` against the embedded previews;
2. a refit of the S3c curve with the shoulder off, to test whether the curve can take over the roll;
3. the analytic transfer near clip.

New files, all under `docs/ideas/base-look-study/`:
- `scripts/highlights_standard.py`: the same region and metrics as `highlights.py`, plus a\*/b\*,
  the share of pixels with one or two channels clipped, and |ΔL\*| outside the region;
- `data/highlights_standard.json` and `data/highlights_standard_cli.json`;
- `figures/highlights_standard_*.png`, with tiles in the order 0 | 25 | 50 | 100.

The renders and the refit copies stay in the session scratchpad and are not kept.

## Checking the Sonnet result

- **The numbers reproduce.** I reran the metrics on its renders and got its table to the digit.
- **The texture claim holds.** Local std of L\* is flat, or rises with the shoulder (DSC04869: 0.42, 0.52, 0.59).
- **The camera columns of XYW02872 and _XYZ9799 are unusable**, as it says. A near-clip region cannot have an L\* of 45 to 52.
- **One claim is wrong.** For _XYZ9799 the summary says "the sky keeps its colour … dull-blue". The
  region in the crop is a sunlit white and cream façade, not sky, and its mean b\* is **+6.9, which is
  yellow**, not blue. At 25 and 50, R and G sit at 255 and B is below, which is a warm tint. In the
  misregistered camera tile the wall is also cream, so the tint looks real. It does not change the verdict.
- **The 250 threshold hides part of the effect.** Display code 250 is about L\* 98. Under Standard,
  shoulder 25 puts the top of the range at L\* 97.9 to 99.8 (see the transfer table below), so its
  pixels count as "white" while they are not flat. Exact 255 tells this apart. In the near-clip region:

  | Image | All channels = 255: 0 / 25 / 50 | Distinct colours: 0 / 25 / 50 |
  |---|---|---|
  | XYW02519 | 99.9 / 0.0 / 0.0 % | 297 / 517 / 661 |
  | DSC04869 | 99.8 / 0.0 / 0.0 % | 10 / 188 / 475 |
  | _XYZ9799 | 91.6 / 0.0 / 0.0 % | 93 / 215 / 301 |
  | _A671547 | 58.3 / 0.0 / 0.0 % | 8387 / 8967 / 9851 |

## (1) Which amount gives the better blown regions

Standard proxy (`data/highlights_standard.json`). The values are for 0 / 25 / 50 / 100, inside the region within one stop of sensor clip:

| Image (region %) | ≥250 white % | Mean L\* | C\* | Local std L\* |
|---|---|---|---|---|
| XYW02519 (22.8) | 99.9 / 98.5 / 82.2 / 0 | 100.0 / 99.6 / 98.9 / 96.6 | 0.0 / 0.4 / 0.4 / 0.4 | 0.06 / 0.08 / 0.09 / 0.10 |
| XYW02872 (0.28) | 99.0 / 48.2 / 16.2 / 0 | 100.0 / 99.4 / 98.4 / 95.3 | 0.1 / 2.0 / 2.6 / 3.4 | 0.77 / 0.86 / 0.89 / 1.00 |
| DSC04869 (0.59) | 100 / 27.5 / 12.0 / 0 (camera 10.7) | 100.0 / 99.3 / 98.2 / 94.8 (camera 96.3) | 0.0 / 2.7 / 2.9 / 3.0 | 0.46 / 0.55 / 0.62 / 0.79 |
| _A670006 (2.78) | 84.2 / 43.2 / 10.7 / 0 | 93.8 / 92.9 / 91.8 / 88.4 | 1.6 / 3.2 / 4.8 / 6.7 | 4.78 / 4.75 / 4.66 / 4.41 |
| _A671547 (1.55) | 61.5 / 46.2 / 30.1 / 0 | 89.7 / 89.3 / 88.5 / 86.0 | 2.3 / 3.1 / 3.2 / 2.8 | 6.31 / 6.23 / 6.12 / 5.85 |
| _XYZ9799 (1.30) | 97.7 / 0.4 / 0.4 / 0 | 100.0 / 99.0 / 98.0 / 94.6 | 0.2 / 8.2 / 7.9 / 6.9 | 0.88 / 0.93 / 0.94 / 0.98 |
| _XYW1192 (0.11) | 35.6 / 2.1 / 0.5 / 0 | 95.6 / 94.8 / 93.9 / 90.6 | 6.9 / 10.2 / 10.0 / 8.8 | 19.3 / 19.0 / 18.7 / 17.5 |

Outside the region, mean |ΔL\*| against 25 is at most 0.08 at 0 and 50. The shoulder touches nothing
but the top, so removing it buys nothing elsewhere in the picture.

The four criteria:

- **Flat clipping.** 0 is the worst. It turns the whole region into a flat 255 plate: on DSC04869 there are 10
  distinct colours in 10 k pixels. 25 leaves no pure white, but its gradation is only about 2 L\*, around 5 code
  values. It is real but subtle: in `highlights_standard_XYW02519.png` the far ridge is faint at 25,
  clear at 50 and obvious at 100.
- **Hue shifts.** 0 avoids hue shifts only by clipping all three channels together, which produces white. Hue shifts appear
  in the ring where one or two channels clip. On _XYW1192, 35 % of the region is partly clipped at 0, and b\* drops
  from 9.6 to 6.2 against 25. The shoulder works on luminance, so a saturated top channel can still reach 255:
  - at 25 and 50, R stays at 255 on the _XYZ9799 façade;
  - B stays at 87 % on _A670006 at 0, 25 and 50 alike.

  These are small residual shifts that 0 does not fix. Only 100 removes them.
- **Texture.** Unchanged within about 3 % where the region has detail. Where 0 had gone flat, the shoulder brings some back.
- **Closeness to the camera.** Only DSC04869 compares cleanly. Its camera JPG has 10.7 % white and L\* 96.3,
  and **50** is the closest of the four amounts (12.0 %, 98.2). 25 is second and 0 is furthest. 100 never reaches
  white anywhere in any of the seven images, so blown areas turn grey (L\* 94.6 to 96.6), which overshoots.

**Ranking: 50 > 25 > 0. 100 is too grey.**

## (2) Would 0 be better, equal or worse for Standard? Worse.

**Transfer near clip.** Luminance only, scene stops relative to sensor clip, output L\*:

| Stops | −2 | −1.5 | −1 | −0.5 | 0 | +0.5 |
|---|---|---|---|---|---|---|
| Standard, shoulder 0 | 87.9 | **100** | **100** | **100** | **100** | 100 |
| Standard, shoulder 25 | 87.9 | 97.9 | 99.2 | 99.6 | 99.8 | 99.8 |
| Standard, shoulder 50 | 87.9 | 95.4 | 97.6 | 98.6 | 99.1 | 99.4 |
| Linear, shoulder 0 | 57.1 | 66.0 | 76.1 | 87.3 | 100 | 100 |

Standard's baseline of 1.83 EV pushes about **1.6 stops of recorded highlight data** past display white. Without a
shoulder, all of it is clipped flat. The shoulder matters more under Standard than under Linear, where 0 clips nothing
below sensor clip.

**Camera match over the whole tone scale** (arraw-cli, 7 non-adaptive Sony shots; rms L\* over p1 to p99, and the deviation at p99):

| Shoulder | A6400 rms | A6700 rms | A6400 p99 | A6700 p99 |
|---|---|---|---|---|
| 0 | 1.74 | 2.05 | +4.2 | +3.7 |
| **25** | **1.70** | **1.81** | **+3.5** | **+3.1** |
| 50 | 1.66 | 1.63 | +2.9 | +1.9 |
| 100 | 1.53 | 1.29 | +0.7 | −1.8 |

Per shot, 0 is never better than 25. It is equal on three shots and worse on four.

**The curve cannot take over the roll.** I refit the S3c look with the shoulder off, so the curve was free to
adapt. Sony-only weights, LOSO, A6400 / A6700:

| Shoulder during the fit | LOSO rms, A6400 / A6700 |
|---|---|
| 0 | 1.86 / 2.37 |
| 25 | 1.87 / 2.29 |
| 50 | 1.84 / 2.12 |

The fitted curve barely moves: b 1.80, 1.83 and 1.86, with near-identical knots. A curve on [0, 1] with
slope 1 above 1 has no way to roll off. The fit review's finding stands: the camera rolls off above
L\* 75, and a free shoulder runs to 100.

So the shoulder does not fight the S. The S needs it.

## (3) Consequences of changing the default, and the options

How storage works today:

- **The writer stores every scalar key, defaults included.** `writeSidecar` loops over all descriptors
  (`Sidecar.cpp` 1853–1855). `spell(encode(…))` yields a value for every float, so every sidecar Arraw has
  written since the descriptor table (2026-09-30) holds `arraw:filmicHighlights="25"`. The state JSON does the
  same (`SettingsJson.cpp` 155).
- **The reader applies keys onto a neutral `DevelopState`** (`Sidecar.cpp` 1540–1556). Per the ADR 019 note of
  2026-10-05, a missing key takes the *descriptor* default.
- **No sidecar, a marks-only sidecar, Reset and `arraw-cli --no-sidecar`** start from `defaultStateFor`. The CLI
  gets there through `Photo(path, metadata)`.

Changing the descriptor default would therefore change:
- hand-written or partial sidecars that omit the key. Examples are `samples/XYW02519.xmp` and the frozen fixtures
  `v1/complete.xmp` and `v1/before-adr-051.xmp`;
- every photograph that has no recorded state;
- `DevelopState{}` built in the library and in Python. The `.pyi` default is 25;
- `test_RenderDigest`, which uses the default;
- the CLI help text ("Default: 25", "save for a gentle roll-off").

Real Arraw edits would keep 25 in any case, because they store it explicitly.

| Option | Effect | Cost |
|---|---|---|
| **(a)** 0 only for new photos, through `defaultStateFor`, as colour NR | New RAWs and Reset get 0. Old edits, Linear and `DevelopState{}` keep 25, and digests do not move. | The slider's Reset value then differs from the descriptor's, as with colour NR. JPEGs and PNGs keep 25 unless they are included too. |
| **(b)** 0 everywhere, and the sidecar version pins old files | A missing key means 25 for version < N and 0 from N on. It fits into ADR 060's v4 bump at no extra version. | A reader rule per version, a re-baseline of digests and fixtures, and a Linear render that changes for no-state photographs. That last point matters little, because those become Standard anyway. |
| **(c)** Leave it at 25 | Nothing changes. | None. |

**Recommendation: (c).** The evidence says 0 makes Standard's highlights worse, so neither (a) nor (b) is worth its
machinery. If the photographer wants 0 for particular images, a per-photo value or a develop preset already does it.

## Options beyond the question (your call)

- **A stronger default for Standard.** 50 is closer to the camera on every measure here: blown-area share,
  p99, and rms on both bodies, by 0.04 (A6400) and 0.18 (A6700) L\*. Two ways:
  - ADR 060's c3: `defaultStateFor(raw)` sets 50, which is mechanism (a) with 50 in place of 0;
  - the look's own roll (c2), later and as `standard-2`.

  The evidence is thin: one clean camera comparison and 0 to 2 shots above L\* 80. I would not change it yet,
  and would first look at a few sky gradients at 25 and at 50 by eye.
- **Residual per-channel clipping** in saturated highlights (the _A670006 blue, the _XYZ9799 red) comes
  from the luminance-only shoulder. That is a separate design question: a per-channel or max-channel roll. It is
  not about the default amount.

## Caveats

- The region mask does not apply white balance, as in the Sonnet step. The `--tone-curve-luma` path
  stands in for the not-yet-built `baseLook` path.
- The refit and the camera scores are luminance quantiles. They are weakly sensitive to the top 1 %.
- Seven images. Only DSC04869 has a clean camera comparison in its region.
