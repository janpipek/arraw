# Tone and colour comparison: Arraw vs camera JPG, greycard, LightCraft, RapidRAW

Model: claude-sonnet-5-5 · Date: 2026-12-08 · Arraw build under test: **0.4.2** (repo is at 0.5.0, not yet re-run)

## Method
- 8 scenes (3 Sony ARW, 5 Canon CR2), default settings in every editor, 5 renderings each (camera JPG, arraw, greycard, lightcraft, rapidraw).
- All renderings decoded to sRGB (camera JPGs `_DSC2359`, `_MG_1870` are tagged Adobe RGB and were converted), EXIF orientation applied, `_DSC2359` cropped to the in-camera square (portrait renderings centre-cropped; offset verified by correlation to ~0.49), area-downsampled to 1024 px long edge.
- Statistics in CIELAB (D65). Reference is the camera JPG and the **median of the four non-Arraw renderings**. No pixelwise comparison; quantile-based only.
- Hue-sector chroma only covers sectors holding >1% of pixels with C* > 8 (here: orange to green, and blue).

## Result in one line
Arraw's problem is **tone, not saturation**: its highlights and upper mid-tones are dramatically darker than all other renderings, so the whole image looks dim and flat. Lower chroma is real but is at least partly a consequence.

## Tone (mean over 8 images, L*)

| percentile | 1 | 5 | 10 | 25 | 50 | 75 | 90 | 95 | 99 | std |
|---|---|---|---|---|---|---|---|---|---|---|
| camera | 2.9 | 4.7 | 7.0 | 14.0 | 25.2 | 43.3 | 67.0 | 76.3 | 85.4 | 22.9 |
| **arraw** | **5.2** | **7.6** | **9.6** | **14.3** | **20.6** | **30.3** | **43.8** | **51.5** | **61.3** | **13.7** |
| greycard | 5.8 | 9.2 | 12.3 | 20.4 | 32.3 | 48.7 | 69.2 | 77.9 | 86.0 | 21.7 |
| lightcraft | 3.4 | 5.2 | 7.6 | 14.8 | 26.2 | 43.1 | 65.8 | 75.2 | 84.5 | 22.1 |
| rapidraw | 4.0 | 5.9 | 7.9 | 13.3 | 21.3 | 34.5 | 53.1 | 62.9 | 74.8 | 18.0 |

- Arraw's L* spread is 0.50–0.80× (typically ~0.6×) of the camera's in every scene.
- Quantile curve ([figure](claude-sonnet-5-5_2026-12-08_curve-check/tone_quantiles.png)): Arraw is ≈ +2 L* in the deepest shadows (raised black point), crosses the others at about the 20th percentile, and falls to **−24 L\* at the 90th-99th percentile**. The p99 never exceeds ~61, so Arraw seems to have no real whites.
- LightCraft tracks the camera JPG within ~1 L* everywhere, so the camera look is reproducible by a RAW engine.
- RapidRAW is also darker than the camera (−13 L* at p90) but much less so. Greycard is brighter (+6) than the camera.
- Arraw clips less than anyone (1.9% of pixels below L*5 vs 10% for camera), consistent with the raised black point and the missing top end.

## Colour
- Mean chroma C* (all pixels): camera 11.4, arraw 9.4, greycard 14.4, lightcraft 11.0, rapidraw 10.8.
- Arraw/camera mean-C* ratio per scene: 1.00, 0.92, 0.57, 0.83, 0.64, 0.53, 0.86, 1.52 (`_MG_1870` is the outlier; its camera JPG is very dark, median L* 10 vs 23 in Arraw).
- By hue sector, Arraw / median-of-others: orange 0.73, yellow 0.77, yellow-green 0.77, green 0.90, blue 0.74, blue-violet 0.93 ([figure](claude-sonnet-5-5_2026-12-08_curve-check/hue_chroma.png)). Reds/magentas/cyans are absent from the sample set, so nothing can be said about them.
- Caveat: CIELAB chroma shrinks as lightness drops, so some or all of this deficit follows from the darker tones. It cannot be separated without tone-matching first.

## Caveats
- Arraw 0.4.2 exports; 0.5.0 not yet checked.
- 8 scenes, mostly outdoor; limited hue coverage; two camera models (Sony A6400, Canon, incl. a 400D).
- Distribution-based only; no registration, so local contrast and sharpening are not assessed.
- Camera JPGs are one manufacturer look each, not ground truth.

## Candidate next steps
1. Render the same RAWs with the current 0.5.0 `arraw` CLI and re-run the script, to see whether the gap is already closed.
2. If it persists, look at where the top end is lost (exposure/baseline gain, white point, tone curve shoulder, output transform) with a synthetic ramp or a grey-step test through the CLI.
3. Fit a corrective tone curve (Arraw → median of others) and re-measure chroma with tones matched, to see how much of the saturation gap remains.

Contact sheets (camera, arraw, greycard, lightcraft, rapidraw, left to right): `claude-sonnet-5-5_2026-12-08_curve-check/sheet_*.jpg`; histograms: `histograms.png` in the same folder.

## Update: 0.5.0 re-render and exposure experiment

**0.5.0 (`just release`, default settings, `--no-sidecar`) is unchanged from 0.4.2.** Mean L* percentiles p1/p50/p90/p95/p99 = 5.4 / 20.7 / 43.6 / 51.3 / 61.1 (0.4.2: 5.2 / 20.6 / 43.8 / 51.5 / 61.3); std 13.5; C* 9.6. Hue-sector chroma ratios also within ±0.04.

**Code trace (read-only, not run):** the default path is a plain linear render. There is no baseline exposure and no base tone curve (exposure 0, identity curves, `src/core/RawImport.cpp:130-188`, `include/ToneSettings.h:46`, `include/ToneCurveSettings.h:54`). LibRaw auto-brightening is off. The filmic shoulder starts at 0.875 linear and cannot explain the cap at L* 61. No arithmetic fault was found (single sRGB encoding, white maps to 1.0). ARW and CR2 share the same path. The darkness looks like a design choice (no default "look"), not a bug.

**Experiment (CLI, 8 images, mean L*):**

| rendering | p1 | p5 | p25 | p50 | p75 | p90 | p95 | p99 | std | C* |
|---|---|---|---|---|---|---|---|---|---|---|
| camera | 2.9 | 4.7 | 14.0 | 25.2 | 43.3 | 67.0 | 76.3 | 85.4 | 22.9 | 11.4 |
| arraw 0.5.0 default | 5.4 | 7.8 | 14.5 | 20.7 | 30.1 | 43.6 | 51.3 | 61.1 | 13.5 | 9.6 |
| `--exposure 1.3` | 12.0 | 15.9 | 25.1 | 33.5 | 46.2 | 63.9 | 72.5 | 82.6 | 17.5 | 12.7 |
| `--exposure 1.3 --contrast 40 --blacks -30` | 6.6 | 10.6 | 21.3 | 31.1 | 45.8 | 66.0 | 75.5 | 85.8 | 20.1 | 12.0 |

- +1.3 EV alone repairs the top end (p90-p99 within ~3 L*), but lifts shadows and mids a lot.
- Adding contrast and blacks gets the top end to within ~1 L* of the camera and the chroma to 12.0 (camera 11.4), which supports the view that the saturation gap was mostly a consequence of the tone.
- A global contrast/blacks pair does not recover the toe: p1 is still 6.6 (camera 2.9) and p25/p50 are still ~7 and ~6 L* too bright. The camera look has darker shadows and low mids plus a lifted upper-mid, i.e. a real S-shaped base curve, not just gain.
- Not yet fitted: an actual base curve. Exposure and contrast values were a single guess, not optimised.

## Update: tone curves against the in-camera JPG

Each rendering's L* as a function of the camera JPG's L*, quantile-matched per image, median of 8 ([figure](claude-sonnet-5-5_2026-12-08_curve-check/vs_camera.png)). Removes the density effect of a percentile axis. Above camera L* ~80 only 4-6 images contribute.

| camera L* | 5 | 15 | 25 | 35 | 45 | 55 | 65 | 75 | 80 |
|---|---|---|---|---|---|---|---|---|---|
| greycard | +2.6 | +5.0 | +5.4 | +5.4 | +4.8 | +4.8 | +4.3 | +3.0 | +0.9 |
| lightcraft | +0.2 | +1.1 | +1.4 | +0.7 | -0.2 | -1.0 | -1.6 | -1.3 | -1.2 |
| rapidraw | +1.0 | -1.3 | -4.4 | -7.7 | -11.8 | -14.5 | -16.6 | -17.8 | -16.6 |
| arraw 0.5.0 | +2.0 | -0.5 | -4.1 | -9.4 | -14.7 | -19.4 | -23.3 | -27.0 | -28.6 |
| arraw +1.3 EV | +10.0 | +10.1 | +8.7 | +5.2 | +1.5 | -1.4 | -3.2 | -4.7 | -5.0 |
| arraw +1.3 EV, contrast 40, blacks -30 | +4.6 | +6.4 | +6.5 | +3.9 | +1.0 | -0.8 | -1.2 | -1.1 | -0.5 |

- The apparent "breakpoint" near the 70-75th percentile is partly a statistics effect: in any photo ~3/4 of pixels sit in the shadows and mid-tones and the rest are spread thinly over the long highlight range, so every quantile curve steepens there (Arraw's own p50-75 slope is 0.38 L*/percentile, p75-90 is 0.92). It is also real in tone-curve space: against camera L*, greycard and RapidRAW bend at L* ~70-75 (roughly sRGB 0.8), where greycard's lead shrinks and RapidRAW's deficit starts to close, i.e. the shoulder onset of their curves differs from the camera's there.
- The camera and LightCraft agree within ~1.5 L* at all tones, i.e. LightCraft is a near-exact tone match for the in-camera look.
- With +1.3 EV, contrast 40 and blacks -30, everything from camera L* 45 up is within ~1.2 L*; what remains is a shadow lift of +4 to +6.5 L* below L* 40. A real toe (darker shadows) is the missing piece for the "Standard" look fit.

## Update: joint fit, one common curve plus a per-body gain (17 RAWs, 5 bodies)

Target: the embedded JPEG preview (verified equal to the camera JPG to <= 0.7 L\* percentile difference in 7 shots; oriented from the RAW's tag, as previews carry none). Source: Arraw 0.5.0 default render, which is linear apart from the shoulder above 0.875. Quantile-matched per image (percentiles 2-96, so clipped highlights are excluded). Model: camera L\* = f(Arraw linear luminance x 2^g_body), f a monotone piecewise-linear curve on a log2 axis, g = 0 for the Sony A6400. Fit on non-adaptive shots only (11 images); Canon ALO-on (4 x 80D) and Sony DRO-auto (2 x A6700) held out. A first run compared mismatched crops for portrait frames because the previews have no orientation tag; fixed and re-run.

| body | shots in fit | fitted gain vs A6400 (EV) | per-image best gain (EV) | rms of fit (L\*) |
|---|---|---|---|---|
| Sony A6400 | 6 | 0 (reference) | -0.02 to +0.10 | 0.6 - 2.4 |
| Sony A6700 | 1 (+2 DRO-auto) | +0.08 | +0.06 to +0.10 | 0.7 (0.9, 3.6) |
| Canon G16 | 3 | **-0.90** | -0.82 to -0.98 | 1.0 - 2.1 |
| Canon 400D | 1 | -0.76 | | 5.4 (the JPG is much contrastier) |
| Canon 80D (ALO on, held out) | 0 | n/a | +0.22 to +0.40 | 0.8 - 1.7 at best gain |

- With the per-body gain the 11 fit images average 1.7 L\* rms; with no per-body gain (all g = 0) 6.9 L\* rms. The G16 shots are 16 - 19 L\* off at g = 0.
- Within a body the baseline is tight (A6400: best gains span 0.12 EV; G16: 0.16 EV). The A6400 and the A6700 agree within 0.1 EV. The G16 sits about 0.9 EV below them. The held-out ALO shots on the 80D want +0.2 to +0.4 EV, with shapes that fit well at that gain, which is consistent with ALO brightening, but a plain 80D baseline above the Sony cannot be excluded.
- The common curve is close to a straight line in log luminance, about 20 L\* per stop from -6 to -2 stops of Arraw's linear scale, with a toe below -6 (L\* 2.8 at -7, 9 at -6, 22.7 at -5, 42.8 at -4, 63.3 at -3, 83.5 at -2). It reaches white about 1 EV earlier than Arraw's default, i.e. the Sony baseline is about +1 EV. The top end above about -1.7 stops is not constrained, because Arraw's default render never reaches it; it needs a render with raised exposure.
- Not covered: reds and skin, high ISO, more bodies, adaptive-tone shots (excluded by construction).
- Figure: [joint_fit.png](claude-sonnet-5-5_2026-12-08_curve-check/joint_fit.png)
