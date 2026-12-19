# Base look study: why Arraw's default export looks bland, and what to do about it

Date: 2026-12-08 · Author: Claude (claude-sonnet-5-5), with sub-agents (Opus for the pipeline trace and the ADR draft,
Sonnet for builds and prior-art studies) · Arraw build under test: 0.5.0 (`just release`, commit `0a6254b`) and 0.4.2 (the
user's existing exports)

This document records everything learnt in one long session: the measurements, the experiments, the prior-art study of
four other editors, the decisions already taken and the (many) decisions still open. It is meant to be picked up later
by someone with no memory of the session. Nothing described here is implemented. Nothing is committed.

Related documents:

- [ADR 060, "A base look is a gain and a curve under the tone controls"](../adr/060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md)
  (status: Proposed): the architecture draft this study feeds.
- [Review: curve check](../reviews/claude-sonnet-5-5_2026-12-08_curve-check.md): the running log of the measurements
  (shorter, chronological), with its figures in `../reviews/claude-sonnet-5-5_2026-12-08_curve-check/`.
- `base-look-study/scripts/` and `base-look-study/data/` (next to this file): the analysis scripts and result data.

## Contents

1. [Summary](#1-summary)
2. [The question and the material](#2-the-question-and-the-material)
3. [Method](#3-method)
4. [Findings about Arraw](#4-findings-about-arraw)
5. [Findings about the camera look and the bodies](#5-findings-about-the-camera-look-and-the-bodies)
6. [Prior art: how four other editors do it](#6-prior-art-how-four-other-editors-do-it)
7. [Design state: decided and open](#7-design-state-decided-and-open)
8. [Open questions, options and recommendations](#8-open-questions-options-and-recommendations)
9. [Next steps and data wanted](#9-next-steps-and-data-wanted)
10. [Reproduction](#10-reproduction)
11. [Limitations and pitfalls met](#11-limitations-and-pitfalls-met)
12. [Licences](#12-licences)
13. [Index of artefacts](#13-index-of-artefacts)

---

## 1. Summary

**Symptom.** Arraw's default export looks bland next to the in-camera JPEG and three other editors.

**Cause.** Not a bug. By design the default develop path is a plain linear render: no baseline exposure, an identity
base tone curve, no auto-brightening (ADR 010 and 013; `src/core/RawImport.cpp:130-188`). The camera JPEG,
LightCraft, greycard and RapidRAW all add a default look on top of that. Measured over 8 scenes, Arraw at default is
~0.6x the contrast (L\* standard deviation) of the camera JPEG, its 95th-percentile tone is L\* 51 against 76, its 99th is
61 against 85 (no real whites), its black point is raised (p1: 5.2 against 2.9), and its chroma is 0.6-0.9x. Most of
the chroma gap looks like a consequence of the dark tones (CIELAB chroma shrinks with lightness): with +1.3 EV, contrast
40 and blacks -30 the mean chroma is 12.0 against the camera's 11.4.

**What the camera look is.** Across five bodies the camera look is close to one curve plus a per-body baseline gain.
A joint fit of one common monotone curve and one gain per body to 11 non-adaptive shots has 1.7 L\* rms residual
(6.9 without per-body gains). The curve is nearly straight in log luminance (about 20 L\* per stop from -6 to -2 stops
of Arraw's linear scale) with a toe below that.

**The per-body baseline is the surprise.** Within a body the baseline is stable (Sony A6400: best per-image gains span
0.12 EV over 6 shots, despite different lenses, ISO 125-2000, Neutral and Standard styles and exposure compensation
-0.7 to -1.7 EV; Canon G16: 0.16 EV over 3 shots). The Sony A6700 agrees with the A6400 within 0.1 EV. The **Canon G16
sits about 0.9 EV below the Sony bodies**; with no per-body gain its shots are 16-19 L\* too bright. The 400D (one shot)
is -0.76 EV and its JPEG is far contrastier than any editor's. The 80D shots have the Auto Lighting Optimizer (ALO) on, so
their JPEGs are scene-adaptive and cannot define a baseline cleanly (they want +0.2 to +0.4 EV).

**Prior art** (section 6): darktable (+0.7 EV, sigmoid), greycard (+0.8 EV, ACES-style curve) and RapidRAW (+0.7 EV,
mild S-curve) all ship a fixed gain and a fixed curve and do not match camera JPEGs; darktable's legacy mode has a
14-model base-curve table; LightCraft instead fits a tone curve and colour to each file's embedded JPEG at load, which
matches the camera by construction. Nobody ships a small per-model baseline table under one global curve, which is
what our data would support.

**Decided so far** (section 7): introduce a **Base Look** (a baseline gain plus a base curve applied under the user's
controls, sliders start at 0), "Linear" being one look and "Standard" the default for new photos; old edits are read
as Linear; shipped looks are immutable (a change means a new id such as `standard-2`); copy/paste carries the look;
Reset moves an old Linear photo to Standard; today's `arraw::Look` type is renamed `CopiedSettings`; the fixed
filmic shoulder of 25 is adequate.

**Open** (section 8): per-body baseline (and how to find it for unseen bodies), a "Match Camera" look fitted per
photo, honouring DNG `BaselineExposure`, exposure-compensation handling, makernote (ALO/DRO) compensation, the curve's
parametrisation and top end, the colour term, the exact "between median and camera" target, more data.

---

## 2. The question and the material

### 2.1 The question

The user felt Arraw's export was "a bit bland" compared with other editors and the in-camera JPEGs, and asked how to
compare colours and tones objectively, and whether a selection of "basic looks" (Linear, Default, others) makes sense.

### 2.2 The sample set

All files are in `samples/curve_check/` (not committed; the repository's `samples/` directory is the user's). The
first nine RAWs came with exports from five renderers; the other nine were added later, as RAWs only.

| RAW | body | lens | ISO | exp. comp. | camera tone setting | adaptive? | embedded preview |
|---|---|---|---|---|---|---|---|
| `DSC03443.ARW` | Sony A6400 | E 70-350 | 2000 | -1.3 | Creative Style Neutral, DRO off | no | 1616x1080 |
| `DSC04869.ARW` | Sony A6400 | FE 70-200 GM | 250 | -1 | Neutral, DRO off | no | 1616x1080 (portrait, tag 8) |
| `_DSC2359.ARW` | Sony A6400 | E 17-70 | 160 | -0.7 | Neutral, DRO off | no | 1088x1080 (square crop, tag 8) |
| `_XYZ9799.ARW` | Sony A6400 | E 17-70 | 1000 | -0.7 | Standard, DRO off | no | 1088x1080 |
| `_XYW0937.ARW` | Sony A6400 | E 17-70 | 125 | -1.7 | Standard, DRO off | no | 1616x1080 (portrait, tag 8) |
| `_XYW1192.ARW` | Sony A6400 | Sigma 56 f/1.4 | 125 | -0.7 | Standard, DRO off | no | 1616x1080 (no paired JPG) |
| `_A670006.ARW` | Sony A6700 | E PZ 16-50 | 400 | -0.3 | Standard, **DRO Auto** | **yes** | 1616x1080 (no paired JPG) |
| `_A670490.ARW` | Sony A6700 | E 70-350 | 500 | -2 | Standard, **DRO Auto** | **yes** | 1088x1080 (no paired JPG) |
| `_A671547.ARW` | Sony A6700 | (unknown) | 250 | -0.3 | Off, DRO off | no | 1616x1080 (no paired JPG) |
| `IMG_2579.CR2` | Canon EOS 80D | 17-50 | 125 | -7/3 | "User Def. 3" (contrast/sat. Normal), **ALO Standard** | **yes** | 6000x4000 |
| `IMG_2801.CR2` | Canon EOS 80D | 17-50 | 160 | -2/3 | same, ALO Standard | **yes** | 6000x4000 |
| `IMG_2839.CR2` | Canon EOS 80D | 17-50 | 200 | -2 | same, ALO Standard | **yes** | 6000x4000 |
| `IMG_2842.CR2` | Canon EOS 80D | 17-50 | 200 | -2/3 | same, ALO Standard | **yes** | 6000x4000 |
| `_MG_1870.CR2` | Canon EOS 400D | n/a | 400 | +1/2 | "User Def. 3", no ALO | no | 3888x2592 |
| `IMG_0770.CR2` | Canon PowerShot G16 | n/a | 80 | -1 | n/a | no | 1600x1200 |
| `IMG_3456.CR2` | Canon PowerShot G16 | n/a | 80 | 0 | n/a | no | 1600x1200 |
| `IMG_5608.CR2` | Canon PowerShot G16 | n/a | 400 | -2/3 | n/a | no | 1600x1200 |

Notes: `_XYW1191.JPG` has no RAW and was ignored. Colour space of the camera JPGs: sRGB (R98) for the Canon
and for `DSC03443`/`DSC04869`; **Adobe RGB** (interop R03, no ICC) for `_DSC2359`, `_MG_1870`, `_XYZ9799`,
`_XYW0937`, `_XYW1192` and the three A6700 files (the A6700 and `_XYW1192` have no JPG; the RAW's interop tag says
Adobe RGB). `_MG_1870`'s RAW says R98 but its JPG says R03; the JPG's tag was used.

### 2.3 The renderings compared

For the first eight RAWs (all but `IMG_*` G16 and the later additions), five renderings:

| renderer | version | export | notes |
|---|---|---|---|
| in-camera JPG | n/a | full size | 4:2:2; sRGB or Adobe RGB (see 2.2) |
| Arraw | **0.4.2** (user's export, `samples/curve_check/arraw/`) and **0.5.0** (re-rendered, release build) | 2048 px, sRGB, 4:2:0 | defaults everywhere |
| greycard | 0.13.1 | 2048 px, sRGB, 4:4:4 | defaults; `.gcd` sidecars have empty `history` |
| LightCraft | version not recorded | 2048 px, sRGB (tag only), 4:4:4 | defaults |
| RapidRAW | version not recorded | full size, sRGB | defaults |

The user stated that all editors were at default settings. For the later RAWs only Arraw (my own renders) and the
embedded preview are available.

### 2.4 Tooling

`exiftool`, Python through `uv` (numpy, Pillow, matplotlib; no scipy), the Arraw CLI (`build/container-release/arraw-cli`,
version 0.5.0, lensfun 0.3.4; built with `ARRAW_BUILD_PREFIX=container- just release`). Exports ran on the CPU because
only a software rasteriser (llvmpipe) was available. CLI flags used: `export --no-sidecar --config-dir <empty> --format
jpeg --encoding srgb --bit-depth 8 --quality 93|95 --resize 2048 --overwrite -o <existing dir> <files>`, plus
`--exposure`, `--contrast`, `--blacks`, `--filmic-highlights` for experiments. The output directory must already exist.

---

## 3. Method

### 3.1 Normalisation

Every rendering is decoded to a common representation before comparing:

1. EXIF orientation applied (the previews embedded in RAWs carry **no** orientation tag; the RAW's tag has to be used,
   see 11.1).
2. Colour: sRGB decoded with the standard transfer function; Adobe RGB (flagged by interop R03) decoded with gamma
   2.19921875 and the Adobe RGB (1998) matrix; both to CIE XYZ (D65, sRGB white) and CIELAB (L\*, a\*, b\*).
3. Geometry: `_DSC2359` (and the Sony 1088x1080 previews) are in-camera square crops; portrait renderings from other
   editors were centre-cropped to the same square (the offset was checked by correlating against LightCraft's square
   output: best offsets were 0.485-0.50 of the available range, so centred). For the joint fit, Arraw's render is
   centre-cropped to the aspect of the target preview.
4. Size: area-average downsampling (Pillow `BOX`) to 1024 px on the long edge.

### 3.2 Statistics

All statistics are distribution-based; pixelwise comparison was not attempted (the renderings differ in crop, lens
correction and resolution, which the user agreed to ignore: "Pixelwise is not important, start with overall
distributions").

- L\* percentiles (1, 5, 10, 25, 50, 75, 90, 95, 99), standard deviation of L\* (contrast measure), fraction of pixels
  below L\* 5 and above L\* 97.
- Mean chroma C\*ab, and mean chroma by 30-degree CIELAB hue sector (only sectors with >1% of pixels having C\* > 8
  are reported; reds, magentas and cyans are absent from the data).
- Quantile curves: for each image, the L\* of renderer R at percentile p against the camera's (or the median of the four
  other renderers') at the same p, averaged over images.
- "Effective tone curve": output L\* of renderer R as a function of Arraw's linear luminance, by quantile matching per
  image (valid because Arraw at default is linear apart from the shoulder above 0.875 linear, and because the same scene
  is rendered).
- Reference for comparisons: the in-camera JPG, and the **median of the four non-Arraw renderings** (the user asked for
  both: "No look is the target. If any, the in-camera one but I would tend to look for the median").

### 3.3 Joint fit (section 5.7)

Model: camera preview L\*(q) = f(Y_arraw(q) x 2^g_body), where q are percentiles 2-96 in steps of 2 (the top 4% is
excluded: clipped highlights), Y_arraw is the linear luminance of Arraw's default render (recovered from its sRGB
JPEG), f is a monotone piecewise-linear curve on a log2 axis with knots every 0.5 stop from -11 to +2, and g_body is
a per-body gain in log2 (EV), with the Sony A6400 as reference (g = 0). Fitted by alternating least squares (f: hat-basis
least squares with a small second-difference ridge, then pool-adjacent-violators isotonic projection; g: grid search).
Eleven non-adaptive shots were fitted; the six adaptive shots (four 80D with ALO, two A6700 with DRO Auto) were held out.

---

## 4. Findings about Arraw

### 4.1 Tone and contrast: Arraw is dark and flat

Mean L\* percentiles over the 8 scenes with five renderings (Arraw 0.4.2):

| renderer | p1 | p5 | p10 | p25 | p50 | p75 | p90 | p95 | p99 | std | mean C\* | <L\*5 | >L\*97 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| camera JPG | 2.9 | 4.7 | 7.0 | 14.0 | 25.2 | 43.3 | 67.0 | 76.3 | 85.4 | 22.9 | 11.4 | 10.2% | 0.5% |
| **Arraw 0.4.2** | 5.2 | 7.6 | 9.6 | 14.3 | 20.6 | 30.3 | 43.8 | 51.5 | 61.3 | 13.7 | 9.4 | 1.9% | 0.3% |
| Arraw 0.5.0 | 5.4 | 7.8 | 9.8 | 14.5 | 20.7 | 30.1 | 43.6 | 51.3 | 61.1 | 13.5 | 9.6 | 1.7% | n/a |
| greycard | 5.8 | 9.2 | 12.3 | 20.4 | 32.3 | 48.7 | 69.2 | 77.9 | 86.0 | 21.7 | 14.4 | 2.1% | 0.7% |
| LightCraft | 3.4 | 5.2 | 7.6 | 14.8 | 26.2 | 43.1 | 65.8 | 75.2 | 84.5 | 22.1 | 11.0 | 8.1% | 0.2% |
| RapidRAW | 4.0 | 5.9 | 7.9 | 13.3 | 21.3 | 34.5 | 53.1 | 62.9 | 74.8 | 18.0 | 10.8 | 7.4% | 0.4% |

- Arraw's L\* standard deviation is 0.50-0.80x (typically ~0.6x) of the camera's in every scene.
- 0.5.0 gives the same numbers as 0.4.2 (the gap was not already closed).
- LightCraft stays within about 1.5 L\* of the camera at every tone. Greycard is 3-6 L\* brighter than the camera in the
  shadows and mid-tones. RapidRAW is darker than the camera (-13 L\* at p90) but much less so than Arraw (-24).
- Arraw clips least (1.9% below L\* 5 against 10% for the camera): consistent with a raised black point and no top end.

### 4.2 Colour: lower chroma, mostly a consequence of the tone

- Arraw/camera mean-C\* ratio per scene (0.4.2): 1.00, 0.92, 0.57, 0.83, 0.64, 0.53, 0.86, **1.52** (`_MG_1870`, whose
  camera JPG is extremely dark: median L\* 10.5 against 23 in Arraw).
- Per hue sector, Arraw/median-of-others (0.4.2 | 0.5.0): orange (30-60 degrees) 0.73 | 0.77; yellow (60-90) 0.77 | 0.78;
  yellow-green (90-120) 0.77 | 0.80; green (120-150) 0.90 | 0.91; blue (240-270) 0.74 | 0.75; blue-violet (270-300)
  0.93 | 0.96. Against the camera: 0.63, 0.76, 0.75, 0.80, 0.73, 0.93 (0.4.2). Pixel share in those sectors (Arraw): 1.3%,
  5.5%, 20.6%, 4.9%, 2.6%, 7.7%.
- With +1.3 EV, contrast 40, blacks -30, mean C\* is 12.0 (camera 11.4, others 10.8-14.4): the saturation gap is
  largely a lightness effect. This was **not** measured under exact tone matching (E2 in section 9 is still open),
  and reds, magentas, cyans and skin are not represented.

### 4.3 Why it is so: code trace (read-only, verified in code at 0.5.0)

By default Arraw produces a plain linear render:

1. LibRaw decode (`src/core/RawImport.cpp:130-188`): `no_auto_bright=1` (:140), `adjust_maximum_thr=0` (:147, keep the
   declared white level), linear output `gamm={1,1}` (:151-152), 16 bit, `output_color=0` (camera space), as-shot white
   balance (:168), `highlight=0` (:187, clip).
2. Integer to float: divide by 65535 (`SampleConversion.h:15-20`, `Develop.cpp:77`): sensor white becomes 1.0.
3. Matrix and white balance: `toWorking = srgbToWorking * rgb_cam` (`RawImport.cpp:216`), with the white-balance delta
   (identity as shot) at `PointwisePlan.h:300`.
4. Exposure: default 0 (`include/ToneSettings.h:46`), gain `exp2(0)` (`TonePlan.h:170`, `PointwisePlan.h:304`). There
   is no BaselineExposure anywhere in `src/` or `include/`.
5. Basic Tone: every control 0, so `shapesTone` is false (`TonePlan.h:216`), early return (`TonePlan.h:274`). No S-curve,
   no toe.
6. Tone curves: identity (`include/ToneCurveSettings.h:54`).
7. Shoulder: `filmicHighlights = 25` (`ToneSettings.h:90`) puts the knee at 0.875 linear (`TonePlan.cpp:56`); linear 1.0
   comes out at 0.9375 (about L\* 97). It cannot cap anything at L\* 61.
8. Colour: saturation and vibrance default to 0 (`include/ColorSettings.h:58,64`).
9. Output: one sRGB encoding, clamped (`EncodedForOutput.cpp:51-68, 227-232`).
10. CLI: same defaults (`src/cli/ExportCommand.cpp:1287-1341`); GPU shader mirrors the steps
    (`src/gpu/shaders/develop.frag:965-1000`; parity tests not run).

ARW and CR2 follow the identical path. Ruled out: a double gamma, a gain error in the normalisation, a shoulder capping
at ~0.3, loss of matrix gain (the last relies on LibRaw's `rgb_cam` keeping white white). **Conclusion: the darkness is
the absence of a default look, not an arithmetic fault.** Whether ADRs 010/013 deliberately chose "no default look" was
not settled by the ADRs read.

### 4.4 Experiments with the CLI

Arraw 0.5.0, 8 scenes, mean L\*:

| rendering | p1 | p5 | p25 | p50 | p75 | p90 | p95 | p99 | std | C\* |
|---|---|---|---|---|---|---|---|---|---|---|
| camera | 2.9 | 4.7 | 14.0 | 25.2 | 43.3 | 67.0 | 76.3 | 85.4 | 22.9 | 11.4 |
| default | 5.4 | 7.8 | 14.5 | 20.7 | 30.1 | 43.6 | 51.3 | 61.1 | 13.5 | 9.6 |
| `--exposure 1.3` | 12.0 | 15.9 | 25.1 | 33.5 | 46.2 | 63.9 | 72.5 | 82.6 | 17.5 | 12.7 |
| `--exposure 1.3 --contrast 40 --blacks -30` | 6.6 | 10.6 | 21.3 | 31.1 | 45.8 | 66.0 | 75.5 | 85.8 | 20.1 | 12.0 |

- +1.3 EV repairs the top end (p90-p99 within ~3 L\*) but lifts shadows and mid-tones a lot.
- Adding contrast and blacks brings the top end within ~1 L\* of the camera; a global contrast and blacks pair does
  **not** recover the toe (p1 6.6 against 2.9; p25 and p50 are ~7 and ~6 L\* too bright). A real S-shaped base curve
  with darker shadows is needed, not just gain.

### 4.5 Deviation from the in-camera tone curve (renderer L\* minus camera L\*, by camera L\*)

Quantile-matched per image, median of 8 images (n falls to 6, 5 and 4 images at L\* 80, 85 and 90; above 80 do not
over-read):

| camera L\* | 5 | 15 | 25 | 35 | 45 | 55 | 65 | 75 | 80 |
|---|---|---|---|---|---|---|---|---|---|
| greycard | +2.6 | +5.0 | +5.4 | +5.4 | +4.8 | +4.8 | +4.3 | +3.0 | +0.9 |
| LightCraft | +0.2 | +1.1 | +1.4 | +0.7 | -0.2 | -1.0 | -1.6 | -1.3 | -1.2 |
| RapidRAW | +1.0 | -1.3 | -4.4 | -7.7 | -11.8 | -14.5 | -16.6 | -17.8 | -16.6 |
| Arraw 0.5.0 | +2.0 | -0.5 | -4.1 | -9.4 | -14.7 | -19.4 | -23.3 | -27.0 | -28.6 |
| Arraw +1.3 EV | +10.0 | +10.1 | +8.7 | +5.2 | +1.5 | -1.4 | -3.2 | -4.7 | -5.0 |
| Arraw +1.3 EV, c40, b-30 | +4.6 | +6.4 | +6.5 | +3.9 | +1.0 | -0.8 | -1.2 | -1.1 | -0.5 |

LightCraft and the camera agree within ~1.5 L\* at all tones. With +1.3 EV, contrast 40, blacks -30, everything from
camera L\* 45 up is within ~1.2 L\*; what remains is a shadow lift of +4 to +6.5 L\* below L\* 40.

### 4.6 The "breakpoint" at the 70-75th percentile

The user noticed a kink in all editors' quantile-difference curves at about the 70-75th percentile. Two causes:

- **Statistics.** In any photo ~3/4 of pixels sit in shadows and mid-tones and the rest are spread thinly over the long
  highlight range, so every quantile curve steepens there (Arraw's own L\* quantile slope: 0.38 per percentile between
  p50 and p75, 0.92 between p75 and p90). A percentile axis exaggerates the kink in a difference plot.
- **Real, but small.** On the camera-L\* axis (4.5), greycard and RapidRAW bend at L\* 70-75 (roughly sRGB 0.8): greycard's
  lead over the camera shrinks, RapidRAW's deficit starts to close. That is a difference in shoulder onset between
  those editors and the camera.

The "effective tone curve" (output L\* against scene-linear luminance relative to Arraw's own maximum; Arraw default as
x-axis, so only up to -2.5 stops is covered) shows the camera and LightCraft at 18-22 L\* per stop from -5 to -3 stops
and slopes peaking around -4 to -3 stops. Output L\* of the camera at -7.5, -6, -5, -4, -3 stops: 3.3, 12.6, 24.7, 44.5, 65.5;
Arraw: 4.5, 13.0, 20.5, 30.0, 42.0; greycard: 4.9, 17.6, 31.2, 50.1, 68.8; LightCraft: 3.4, 12.7, 26.0, 45.0, 63.9;
RapidRAW: 3.9, 10.7, 19.9, 32.7, 49.5.

### 4.7 The shoulder (ADR 060's experiment E1)

With +1.3 EV, contrast 40 and blacks -30 fixed, the filmic highlights slider was varied (0, 25 default, 50). The deviation
of Arraw from the camera JPG at percentiles 90 / 95 / 98 / 99.5 (L\*):

| shoulder | mean deviation | worst per-image |abs| | rms |
|---|---|---|---|
| 0 | -0.9 / -0.7 / +0.4 / +1.2 | 9.2 / 9.2 / 9.8 / 6.4 | 4.8 / 5.0 / 5.7 / 4.1 |
| 25 (default) | -1.0 / -0.8 / +0.1 / +0.8 | 9.2 / 9.2 / 9.6 / 6.4 | 4.7 / 4.9 / 5.5 / 3.7 |
| 50 | -1.1 / -1.1 / -0.3 / +0.3 | 9.2 / 9.2 / 9.1 / 6.4 | 4.6 / 4.8 / 5.1 / 3.4 |

The shoulder setting moves the mean by under 0.5 L\*. The per-image scatter (rms about 5 L\*, worst 9) is not the
shoulder; it was the 80D shots with ALO (section 5.3). **Conclusion: a fixed shoulder of 25 is adequate; ADR 060's
options c2 (wider curve table) and c3 (look sets the shoulder default) are not needed**, on this data. The top ~1.3
stops being shaped by the shoulder alone at +1.3 EV is therefore acceptable. (greycard anchors its shoulder to the
sensor clip regardless of the baseline, see 6.2; worth comparing.)

---

## 5. Findings about the camera look and the bodies

### 5.1 The embedded JPEG preview is the camera JPG

For 7 shots from three bodies, the L\* percentiles (5, 25, 50, 75, 90, 95, 99) of the RAW's embedded preview differ from
the paired camera JPG by at most 0.7 L\*, usually under 0.3 (one `_XYZ9799` at p95: -0.7), including the Sony in-camera
square crop. The embedded preview can therefore be a fit target, and the paired JPG is not needed. Caveats: previews
carry no colour-space tag (the RAW's interop tag was used; the near-zero differences support it) and no orientation tag
(use the RAW's); sizes are 1616x1080 (A6400/A6700), 1088x1080 (square crops), 1600x1200 (G16), full size on the 80D/400D.

### 5.2 The in-camera look is largely global within a body

For the non-adaptive Sony shots, Neutral (3 shots) and Standard (3 shots) styles produce very similar tone under one
fitted curve (rms 0.6-2.4 L\*). The A6400 and A6700 agree within 0.1 EV. This supports the idea of one global look.

### 5.3 The Canon 80D is a confound: ALO makes the JPEG scene-dependent

All four 80D shots have the Auto Lighting Optimizer on (EXIF `AutoLightingOptimizer = Standard`, Highlight Tone Priority
off, picture style "User Def. 3" with contrast and saturation "Normal"). Under one global setting (+1.3 EV, contrast 40,
blacks -30, shoulder 25) the deviation of Arraw from the camera JPG (L\*) is:

| image | group | p25 | p50 | p75 | p90 | p95 |
|---|---|---|---|---|---|---|
| `DSC03443` | Sony | 5.9 | 6.2 | 6.5 | 1.0 | 1.8 |
| `DSC04869` | Sony | 8.2 | 8.4 | 7.8 | 3.3 | 2.6 |
| `_DSC2359` | Sony | 8.8 | 3.5 | 1.1 | 2.1 | 3.3 |
| `_MG_1870` | 400D | 21.0 | 25.5 | 13.7 | 5.8 | 3.2 |
| `IMG_2579` | 80D, ALO | 6.6 | 6.5 | 0.2 | -4.6 | -4.2 |
| `IMG_2801` | 80D, ALO | 2.6 | -2.8 | -4.6 | -1.4 | 3.1 |
| `IMG_2839` | 80D, ALO | 4.3 | 4.6 | 2.7 | -4.7 | -7.2 |
| `IMG_2842` | 80D, ALO | 1.9 | -4.8 | -7.7 | -9.2 | -9.2 |

In the upper tones (p90-p95) the four non-adaptive shots lie within +1.0 to +5.8 and the ALO shots spread -9.2 to +3.1
(range 8-12 L\* against about 2-5). In the mid-tones the picture is less clean: the 400D is a large outlier (about +25
L\* at the median): its JPEG is far darker and contrastier than every editor on that low-key scene. So: the ALO
hypothesis is supported for the highlights but not proved; the sample is small. In the joint fit (5.7) the held-out
80D shots fit well at free per-image gains of +0.22 to +0.40 EV.

Consequence: the camera JPEG is a **weak single target** for adaptive shots and for old bodies like the 400D; the median
of other renderers is the safer second target there. A fit should use shots whose JPEG is not adaptive (ALO, DRO,
HDR and Active D-Lighting off). Picture style (Neutral against Standard) mattered less than expected.

### 5.4 Is exposure compensation compensated by the camera JPEG? No

The shots have exposure compensation from -7/3 to +1/2 EV. The per-body baseline came out stable over these (A6400
across -0.7 to -1.7 EV: spread 0.12 EV), so the camera JPG does **not** undo exposure compensation; it keeps the dark look.
darktable by default cancels the EXIF compensation (6.4): that would brighten these shots and move them away from the
camera look.

### 5.5 What LibRaw offers (header and EXIF checked, not run)

- `libraw_dng_levels_t::baseline_exposure` exists but is populated only for DNG; none of these ARW/CR2 files carry the tag.
- There is no per-camera baseline table for proprietary raws; LibRaw gives black/white levels, white balance, colour
  matrices, ISO/shutter/aperture.
- Makernote fields exist in the header (`AutoLightingOptimizer` for Canon, `ExposureCalibrationShift`); whether they are
  filled for these bodies was not checked. They can **flag** adaptive shots but do not give a baseline.
- `exp_shift` and `bright` are plain gains.

### 5.6 New bodies

The Canon G16 (compact, 1" class sensor) shots, rendered with the global +1.3 EV, contrast 40, blacks -30 setting, are
**17-24 L\* too bright** against their camera JPGs; at Arraw's plain default they are within about ±10 (one frame within
2). Sony A6400 shots with the same global setting: upper tones within +0 to +4 L\* at p90; mid-tones and shadows 5-10 L\* too bright
(the toe again).

### 5.7 The joint fit (common curve plus per-body gain)

Method in 3.3. Fitted per-body gains (EV, relative to A6400) and per-image results:

| body | shots in fit | fitted gain (EV) | per-image best gain (EV) | rms of fit (L\*) |
|---|---|---|---|---|
| Sony A6400 | 6 | 0 (reference) | -0.02 to +0.10 | 0.6 - 2.4 |
| Sony A6700 | 1 (plus 2 DRO Auto, held out) | +0.08 | +0.06 to +0.10 | 0.7 (held out: 0.9, 3.6) |
| Canon G16 | 3 | **-0.90** | -0.82 to -0.98 | 1.0 - 2.1 |
| Canon 400D | 1 | -0.76 | | 5.4 |
| Canon 80D (ALO, held out) | 0 | n/a | +0.22 to +0.40 | 0.8 - 1.7 at best gain; 3.4 - 7.5 at gain 0 |

Per image (rms at body gain / at gain 0 / best gain / rms at best gain, L\*): `DSC03443` 2.4/2.4/+0.10/2.0; `DSC04869`
1.4/1.4/-0.02/1.4; `_DSC2359` 0.6/0.6/-0.02/0.5; `_XYZ9799` 1.2/1.2/+0.04/1.0; `_XYW0937` 1.2/1.2/0.00/1.2; `_XYW1192`
0.6/0.6/-0.02/0.5; `_A670006` 3.6/4.0/+0.10/3.6; `_A670490` 0.9/1.1/+0.06/0.9; `_A671547` 0.7/1.4/+0.08/0.7; `IMG_0770`
1.6/16.5/-0.82/0.2; `IMG_3456` 2.1/19.1/-0.98/1.4; `IMG_5608` 1.0/18.1/-0.92/1.0; `_MG_1870` 5.4/13.6/-0.76/5.4; `IMG_2579`
3.4/3.4/+0.22/0.8; `IMG_2801` 6.4/6.4/+0.36/1.5; `IMG_2839` 5.0/5.0/+0.40/1.0; `IMG_2842` 7.5/7.5/+0.38/1.7.

Mean rms: fit set 1.66 at body gains, 6.92 with all gains 0, 1.39 with a free per-image gain (the noise floor); held-out
adaptive set 4.47 at body gains.

The common curve f (L\* against stops of Arraw default linear luminance, Sony reference): -8: 0.2, -7: 2.8, -6: 9.0,
-5: 22.7, -4: 42.8, -3: 63.3, -2: 83.5, -1: 100 (knots every 0.5 in `data/joint_fit.json`). Straight in log luminance
(about 20 L\* per stop) from -6 to -2, a toe below, and reaching white about 1 EV earlier than Arraw's default render,
that is, **the Sony baseline is about +1 EV**. **Above about -1.7 stops f is unconstrained**: Arraw's default render never
gets there (its p99 is L\* 61). Fitting the top end needs a render with raised exposure (with the shoulder excluded).
Figure: `../reviews/claude-sonnet-5-5_2026-12-08_curve-check/joint_fit.png`.

---

## 6. Prior art: how four other editors do it

Commits studied (shallow clones; read only, never built or run, instruction files in them ignored as untrusted data):
LightCraft `36655be` (2026-12-09), greycard `65052c0` (2026-12-08), RapidRAW `b47d0f1` (2026-12-08), darktable `72ad1d9`
(2026-12-08). Paths are relative to each repository. Verified-in-code statements are marked; recalled or inferred are
marked as such.

### 6.1 LightCraft (storytold/lightcraft, Rust, MIT OR Apache-2.0)

**No fixed base look. It fits a tone curve and colour to each file's own embedded JPEG at load.** For CR2/CR3/ARW/NEF
and so on (files without a colour matrix of their own), your near-match to the camera is by construction.

- Path (`crates/engine/src/files/load.rs`): `camera_preview::starting_colour` first (l.161-167); demosaic to white-balanced
  camera RGB (l.184-188); the colour model applies WB, a fitted look matrix times the camera matrix, a gain
  `2^baseline_exposure` and a hue/sat table (l.193-204); highlight rebuild before it (l.214-219); `camera_tone` goes into
  `SourceInfo` (l.252-257, 280) and is **not** baked into the pixels. Finish: exposure gain `2^Exposure`
  (`pipeline/src/lib.rs:922`); `finish::base_tone` (`crates/pipeline/src/finish.rs:461-491`) picks the tone map: raw with a
  camera curve `camera_rolloff_hdr(curve, 0, whites, 0)`, raw without one the generic `rolloff_hdr`, JPEG/display sources
  the identity; then a chroma curve, calibrated Contrast/Blacks (V4+), the colour stage and sRGB encode with dither
  (`finish.rs:520-530`).
- Look choice (`camera_preview/colour.rs:132-172`): a real matrix (DNG) keeps the file's colour; otherwise
  `fit_preview` (`look_fit.rs:10-23`); order: bundled per-model profile colour (`assets/camera-profiles/*.json`), then the
  per-file fit, then a partial look; only if all fail, spectral matrices (`crates/raw/src/spectral_table.rs`; ILCE-6400 and
  400D listed, 80D not) with the generic tone, or a dark/mono tone-only fit. No DCP ships (users can import their own;
  `docs/raw-parity.md:216`). A DNG's own `ProfileToneCurve` is used when present.
- Per-file tone fit (`camera_preview/tone.rs:118-136`): quantile matching on a proxy of at most 96x96; 32 knots, each the
  median of the i-th 1/32 of sorted scene luminance against the same of the JPEG luminance; both axes linear luminance;
  refused if the scene span is under x1.2; steep segments smoothed (`MAX_TONE_ELASTICITY` = 4); only JPEG luminance up to
  0.85 is used. A separate dark sample set adds dark knots (from JPEG Y 0.0003; needs at least 96 samples below Y 0.015;
  `docs/camera-preview-colour.md:41-53`).
- Colour: a ridge-regularised 3x3 chromaticity matrix, an optional hue/sat table, and an 8-node chroma-versus-luminance
  curve applied right after the tone map (shadows up to 1.4x more colourful; highlights above 0.85 drop to 0.1-0.3x
  colour); the partial look uses the matrix at half weight.
- Per-model data: 13 bundled JSON profiles (matrix plus hue/sat); only D750, D780, D90 have a pooled `tone` (32 knots plus an
  8-node chroma curve). Nothing for Canon 80D/400D or the A6400. Example D780 pooled curve (scene to display, both linear):
  toe .00032 to .00058, .0012 to .0011, .0034 to .0024, .0101 to .0088; mid .0219 to .029, .0371 to .069, .0588 to .136, .0718
  to .179, .0880 to .235, .1179 to .343; last knot .2309 to .629. Display mid-grey (Y .184) comes from scene about .073,
  roughly +1.3 EV in the mid-tones, near-unity slope in the deep toe.
- Baseline EV: `baseline_exposure` (BaselineExposure + Offset, `crates/raw/src/lib.rs:195-198`) is applied as a gain but
  **forced to 0 whenever a JPEG-fitted colour look exists** (`colour.rs:155`); kept for tone-only fits and photos with no
  look. No make/model table of baseline EVs.
- Sliders and versions: `Light` sliders all default to 0 (`crates/develop/src/settings.rs:393`); exposure is a pure gain;
  Contrast/Whites/Blacks adjust the base curve. `Process` V1-V17 (`docs/process-versions.md`): any change of look gets a
  new process; V1 frozen; new photos and Reset get the latest; saved settings without the field load as V1;
  copy/paste/presets never carry the process. Sidecar: `lc:settings` holds the full settings as JSON with `"process": N`
  (omitted for V1; `docs/xmp-interop.md:29`). The fitted curve is **not** stored in the XMP: it is refitted at decode,
  versioned by `LOOK_VERSION` = 32 (`crates/engine/src/camera_preview.rs:108`), kept in smart-preview headers; their docs
  (`camera-preview-colour.md:55`) accept that a change to the fit can change photos edited under an older process.
- Shoulder/toe (V5+): past the last knot the remaining gap to white shrinks as `gap/(1 + c(2^t - 1))` at t stops past the
  knot, with c matched to the curve's slope; the generic fallback is extended Reinhard with white at scene 1.18 (from V5
  rolling off from 0.5 stop below). Below the first knot the curve is a straight line to black.
- Scene-dependent behaviour: `auto_tone`/`auto_wb` (`crates/pipeline/src/auto.rs:20,38`) run on demand and in merges only.
  Sony DRO (maker note `0xb025`) brightening is held to the Standard curve; Canon ALO and Nikon ADL are not handled.
  The per-file fit follows the JPEG's picture style and DRO/ALO. Doc-stated: the generic fallback is ~10.7 L\* too dark
  (median, about 1 EV), which matches our linear-render measurement.
- Not verifiable: the generic `ToneMap` and `CameraTone` maths and the `GREY` constant live in the external crate
  `craft-develop` (`Cargo.toml:28`), not in the clone.

### 6.2 greycard (jessolmstead/greycard, Rust, GPL-3.0; the exports tested were 0.13.1)

**A fixed +0.8 EV gain followed by a fixed per-channel ACES-fit curve, the same for every raw. No auto step, no per-image
adaptation, no camera-specific tone data.**

- Path (`crates/greycard-render/src/finish.rs`): the core develop does levels, as-shot white balance, the "inpaint
  opposed" highlight reconstruction ported from darktable, demosaic and the camera matrix into linear Rec.2020
  (`crates/greycard-core/src/develop/mod.rs:1025-1041`, `develop/highlights.rs`). In the finish, exposure is baseline plus
  slider (`:1066`), one gain 2^exposure (`:1106-1107`); tone sliders (`shape_at`, `:2173-2220`, skipped at defaults); then
  the display curve (a DCP's tone curve only if the user picked a DCP and turned its curve on; otherwise `curve_at`,
  `:316-325`; default `DisplayCurve` is `Channels`, `sections.rs:17-35`, applying `tone_at` per channel; AgX is opt-in);
  then point curves, the matrix to sRGB with a gamut-mapping step, sRGB encode (`:1197-1226`). Default profile: the matrices
  embedded in the raw (`crates/greycard-edit/src/camera.rs`).
- Baseline (`crates/greycard-edit/src/baseline.rs`): 0.8 EV for every body (`DEFAULT`, :41); only the Fujifilm GFX 100S II has
  its own (0.52, `BODIES`, :60), looked up by normalised make/model (:64-97); a DNG's `BaselineExposure` is read but
  not applied (`for_frame`, :95); same for a DCP's `BaselineExposureOffset`; `ADOBE_GREY_LIFT = 0.37` (:161) only matters
  with a DCP curve; Fujifilm DR200/DR400 add 1 or 2 EV (:107).
- Default curve (`finish.rs:2408-2438`): input linear working-space RGB after the gain. Up to mid grey, f(x) =
  x(2.51x + 0.03) / (x(2.43x + 0.59) + 0.14) (Narkowicz's ACES fit, no 0.6 pre-scale); above 0.18 multiplied by a gain that
  eases from 1 at mid grey to 1.114332 at x = 1.736 (`:2308-2313`, a smoothstep in stops over 0 to 3.27 EV); beyond, the
  output is 1.0. 3.27 EV is "scene white" (2.47 EV over grey, where the sensor clips, `:2028`) plus the baseline: **the sensor
  clip maps exactly to display white** regardless of baseline. Tabulated by the agent (stops relative to 0.18 in the
  working space; "with curve" includes the gain):

  | stops | sRGB 8-bit | L\* with curve | L\* linear |
  |---|---|---|---|
  | -6 | 5 | 1.3 | 2.5 |
  | -5 | 12 | 3.3 | 5.1 |
  | -4 | 26 | 9.1 | 10.0 |
  | -3 | 48 | 20.1 | 16.7 |
  | -2 | 84 | 35.7 | 25.3 |
  | -1 | 131 | 54.8 | 36.0 |
  | 0 | 181 | 73.7 | 49.5 |
  | +1 | 222 | 88.5 | 66.5 |
  | +2 | 248 | 97.6 | 88.0 |
  | +2.47 and up | 255 | 100 | about 100 |

- Shoulder, toe, colour: the shoulder meets white with a slope of about 0.1 (notes §145); the toe is the fit's small-x
  behaviour (slope about 0.21 at 0), darker than linear below about -4 EV, no separate black point; colour sliders default
  to 0 (`color.rs:29-37`), no default saturation/vibrance; a per-channel "floor" (`gamut.rs:671`) pulls channels together
  near white to avoid hue shifts as they clip.
- Sliders start at 0 over the base: Light defaults exposure 0, contrast 1, highlights/midtones/shadows/whites/blacks 0
  (`sections.rs:119-128, 210-221`); the base curve stays on even when the Light section is switched off
  (`sections.rs:135-146`; comments `baseline.rs:4-6`).
- Process numbers (`crates/greycard-edit/src/lib.rs:105-144`, `PROCESS = 7`): only stamped on the state (`edit.rs:21-25`);
  before 1.0 nothing renders by it and old renderings are not kept; versions 2-7 are gamut, sharpening, bad-pixel, CA and
  B&W fixes; "is this a default" ignores the process (`develops_as`, `edit.rs:389-405`); the only versioned tone item is
  `light.baseline`, which old sidecars keep at 0.8 (`BEFORE_BODIES`, `baseline.rs:45`). `noise.learned_strength` is always
  written; the learned denoiser defaults to off (`sections.rs:384-395`).
- Adaptive: none at defaults (`auto.rs`'s `auto_light_kept` is called only from the UI button, `viewport.rs:727`).
- Docs: `docs/notes/141-the-default-develop-0-8-stops-brighter.md`, `145-the-shoulder-reaches-white-where-the-raw-clips.md`,
  `348-the-baseline-per-body.md`, `143`, `227`, `230`. **Note 348** measured the default against camera JPEGs and found
  it needs -0.24 to -0.5 EV of slider to match each Canon body (R5 -0.27, R6 Mark II -0.43 median); they kept 0.8 because it
  matched Lightroom on their anchor bodies (R5 Mark II, R6 Mark II). No Sony, 80D or 400D numbers exist.
- Inferred: our measured +5 L\* lift in the shadows and mid-tones fits this curve (scene grey lands at L\* 73.7 against 49.5
  linear); highlights converge because both end at the sensor clip.

### 6.3 RapidRAW (CyberTimon/RapidRAW, Rust + Tauri, AGPL-3.0; the EXIF Software tag "RapidRAW" is set at
`src-tauri/src/metadata/export_metadata.rs:601`)

**A flat +0.7 EV plus a mild S-curve in sRGB space; no per-camera table.**

- Decoder: rawler (dnglab; `src-tauri/Cargo.toml:36`), not LibRaw. `decode/raw_processing.rs` (`develop_raw_image`, l.211)
  linearises and scales, applies as-shot white balance and the camera matrix. The GPU shader `shaders/shader.wgsl` runs
  (from about l.1970): linear exposure (2^EV); white balance; tonal adjustments (highlights/shadows, l.1995); contrast
  (l.2000); whites/blacks (`apply_tone_ends`, l.2001); HSL, colour, vignette; `display_transform` (l.2054, the tone mapper
  plus sRGB encode); Brightness (`apply_filmic_exposure`, after the tone mapper); user curves. So exposure, contrast,
  highlights, shadows, whites and blacks act on linear data before the tone mapper; brightness and the curves after it.
- Default tone mapper: `toneMapper` is `"basic"` (`src/utils/defaultAdjustments.json:340`); the AgX default for RAW
  (`app/settings.rs:1020-1022`) applies only when `tonemapper_override_enabled` is on, which defaults to false
  (`render/options.rs:6`). So a default RAW goes through `basic_raw_curve` (`shaders/shader.wgsl:1613`, mirrored on the CPU
  in `render/hdr.rs:68-75`): sRGB-encode the clamped linear value; raise to 1/1.1 (`BASIC_BRIGHTNESS_GAMMA`, `hdr.rs:6`); blend
  75% (`BASIC_CONTRAST_MIX`, `hdr.rs:7`) of a smoothstep 3e^2 - 2e^3 into it; decode to linear; sRGB-encode at output.
  Points (linear input including baseline to sRGB-encoded output): 0.01 to 0.062; 0.05 to 0.215; 0.18 to 0.493; 0.36 to 0.715;
  0.5 to 0.827; 0.7 to 0.93. A mild S in sRGB space; no hard shoulder; reaches 1.0 only at scene value 1. AgX parameters
  (`render/agx.rs:9-19`): range -10 to +3.4 EV, contrast 3.0, toe and shoulder powers 1.5 and 3.3, exposure bias 0.3 EV.
- Sliders: exposure, contrast, highlights, shadows, whites, blacks all 0 (`defaultAdjustments.json`,
  `src/utils/adjustments.ts:676+`); brightness 0 (inferred).
- Baseline (`decode/baseline_exposure.rs:37-52`): adds a DNG `BaselineExposure` if present; otherwise, for scene-referred
  (non-monochrome) files, **+0.7 EV** from a global setting (`app/settings.rs:596-602`; enable flag and +0.7 both on by
  default). It also adds a per-camera "highlight preservation" compensation (`baseline_exposure.rs:99+`, clamped to -1
  to +4 EV) read from makernotes: Canon lighting optimizer (`0x4018`), Nikon Active D-Lighting, Olympus gradation, Pentax
  dynamic range expansion, Fuji dynamic range (only the constants and the dispatch at l.101-110 were read; **Sony was
  not seen in the list; unverified**). The total is added to the exposure uniform (`render/uniforms.rs:674`), applied
  only while `baselineExposure: true` is in the image's adjustments (`render/adjustment_utils.rs:158-290`); that flag is set
  by default and `is_unedited` treats it as untouched. The slider shows 0.
- Per-camera data: none, apart from a user-owned "develop defaults" overlay keyed by make/model, empty by default
  (`adjustments/develop_defaults.rs:16-50`).
- Adaptive: the shader reads image statistics (`tone_stats`, `shader.wgsl:1992-2000`) to set the white level for tonal
  adjustments and the contrast key; `adjustments/auto_adjust.rs` is opt-in (default state not checked).
- Not verified: rawler's white-level normalisation; the internals of `apply_tonal_adjustments` (whether zero sliders are an
  exact identity); the exact slider mappings.
- Fits our measurement: about +0.7 EV and a mild S leave it darker than the camera JPG (about 6 L\* at the median, 13 at p90).

### 6.4 darktable (darktable-org/darktable, C, GPL-3.0)

**The scene-referred default is deliberately not JPEG-matching.** (The user considers darktable too complex to model
Arraw on; this was a narrow study of the default rendering only.)

- Workflow setting `plugins/darkroom/workflow` defaults to **scene-referred (sigmoid)** (`data/darktableconfig.xml.in:4262-4273`);
  alternatives: filmic, AgX, spektrafilm, display-referred (legacy), none (`src/common/utility.c:1279-1287`).
- Exposure (`src/iop/exposure.c:346-368`): in a scene-referred workflow with a raw input the default is **+0.7 EV plus the
  DNG BaselineExposure**; 0 EV for monochrome. Black level correction default -0.000244140625 (-2^-12). `compensate_exposure_bias`
  is TRUE by default (:610-625): it **subtracts the camera's EXIF exposure-compensation tag**, clamped to ±5 EV (so the
  exposure is 0.7 minus the bias). Highlight-preservation compensation, also on by default, adds back EXIF-reported
  underexposure, clamped to -1 to +4 EV. The "scene-referred default" preset is auto-applied for raws (:330-341).
- Tone mapper (sigmoid, filmic or AgX) is auto-applied for raw plus matrix-correction cameras only for the chosen
  workflow (`filmicrgb.c:3213-3232`). Colour calibration auto-applies for matrix cameras (`channelmixerrgb.c:405-425`);
  its default illuminant was not traced.
- Sigmoid defaults (`sigmoid.c:59-73, 343-390`): contrast 1.5, skew 0, white target follows the output peak (100 nits), black
  target 0.0152 (percent), per-channel processing, hue preservation 100, no primaries inset; middle grey **0.1845** by
  construction (a log-logistic fit). The agent's tabulation (linear scene value relative to the sigmoid input's own grey of
  0.1845, i.e. after the +0.7 EV):

  | EV | linear out | sRGB-encoded out |
  |---|---|---|
  | -8 | 0.0003 | |
  | -4 | 0.0041 | |
  | -2 | 0.028 | 0.18 |
  | -1 | 0.075 | 0.30 |
  | 0 | 0.1845 | 0.47 |
  | +1 | 0.389 | 0.66 |
  | +2 | 0.642 | 0.82 |
  | +3 | 0.835 | |
  | +4 | 0.935 | 0.97 |

  Net: camera 18% grey times 2^0.7 = 0.30 goes to about 0.318 linear, about 0.60 sRGB.
- Filmic defaults (`filmicrgb.c:169-197, 3183-3210`): grey source 18.45%, black -8 EV, white +4 EV, target grey 18.45%, target
  black 0.01518%, target white 100%, contrast 1.0, latitude 0.01, hardness 4.0 with auto-hardness; scene-referred mode shifts
  the range: black -8 + 0.5e, white 4 + 0.8e, with e = 0.7 minus the EXIF bias (about -7.65 and +4.56 at e = 0.7). AgX
  (`agx.c:2713-2738`): range -10 to +6.5 EV, pivot x about 0.606, pivot output 0.18, contrast 3.0, toe 1.5, shoulder 3.3.
- Legacy display-referred mode (`basecurve.c:538-565`): the base curve preset is auto-applied for raws with exposure 0 EV; the
  curve is looked up per camera, then by maker, falling back to an identity "cubic spline" (`reload_defaults`, 495-525);
  the per-camera step runs only if `plugins/darkroom/basecurve/auto_apply_percamera_presets` is set (its default was not
  checked). **14 per-camera presets** (`basecurve.c:265-300`): Nikon D750, D5100, D7000, D7200, D7500, D90, D800; Sony RX100M2;
  Canon 6D and 5D II; Fuji X100S, X100T; Pentax K-5; Olympus E-M10 II; plus **18 maker-level presets** (302-326, such as "canon
  eos like", "nikon like"). An entry: name, maker, model, ISO range, a monotone-Hermite curve of 8-20 nodes in
  display-referred space with luminance-norm colour preservation. Examples: Nikon D750 8 nodes, (0.143, 0.370), (0.330, 0.731),
  (0.458, 0.853); Canon "eos like" 6 nodes, 0.121 to 0.232, 0.460 to 0.748. These are the only measured JPEG-matching curves.
- DNG baseline: `exif.cc:1072-1101` sums `BaselineExposure` and `BaselineExposureOffset`, clamped to ±10 EV
  (`dng_baseline_exposure`); consumed only at `exposure.c:361`.
- Rawspeed `data/cameras.xml` (about 1408 entries, 1153 sensor rows in the file fetched from the develop branch; the shallow
  clone's submodule was empty): black and white levels, crop, CFA, some colour matrices (80D included): **normalisation
  only, no per-camera brightness offsets**. `data/noiseprofiles.json`: about 19 makers, 440 models, noise only.
- Adaptive: not by image content. Defaults depend on the EXIF bias, EXIF highlight-preservation, DNG BaselineExposure and
  the monochrome flag. Filmic's auto-tune pickers and exposure's deflicker are opt-in. Whether a histogram auto-exposure
  runs at load was not checked.
- Verdict (partly inferred; no image rendered): brightness comes from the +0.7 EV gain (adjusted for EXIF bias and DNG
  baseline), the look from the tone curve; only the legacy mode matches camera JPEGs, for 14 models plus generic maker
  curves.

### 6.5 Comparison

| editor | default baseline | default curve | per-camera data | adaptive? | what happens to old photos if the look changes |
|---|---|---|---|---|---|
| darktable (scene-referred) | +0.7 EV, minus EXIF exposure bias, plus DNG tag | sigmoid or filmic or AgX, grey pivot 0.1845 | none (legacy mode: 14 base curves) | no | n/a (history stores module parameters) |
| greycard | +0.8 EV for all (one body 0.52) | ACES fit, shoulder anchored to the sensor clip | one baseline entry | no | baseline versioned via `BEFORE_BODIES`; otherwise unversioned before 1.0 |
| RapidRAW | +0.7 EV (+ DNG tag, + makernote compensation) | mild S in sRGB space ("basic"), AgX opt-in | none | tone stats set the tonal white level | not examined |
| LightCraft | none fixed; per-file fit to the embedded JPEG | 32-knot fitted curve, chroma curve | 13 colour profiles, 3 with tone | no (the fit follows JPEG DRO/ALO) | process versions V1-V17 frozen; fitted look refitted, may change |
| Arraw (our fit) | +1.0 EV for Sony, about +0.1 EV for G16 | log-linear with a toe, to be parametrised | the proposed per-model baseline | no | ADR 060: immutable ids |

Observations:

- Fixed-gain defaults settle between +0.7 and +0.8 EV and then leave the look to the curve; none matches camera JPEGs
  (greycard's own note 348 found it too bright on Canon; LightCraft's generic fallback is 10.7 L\* too dark).
- Matching the camera needs per-model data (darktable legacy) or per-file data (LightCraft).
- Baselines are not strictly comparable between editors: each defines linear 1.0 slightly differently (white-level
  normalisation, working space).
- Nobody ships a small per-model baseline table under one global curve.

---

## 7. Design state: decided and open

### 7.1 Decided by the user in the session

1. **Looks are option B**: a look is a base tone rendering (baseline exposure, base tone curve, perhaps a small colour
   term) applied **under** the user's controls; every slider stays at 0 and means "relative to the look"; sliders start
   centred. A selection of looks is offered; one is **Linear** (exactly today's behaviour); the default for new
   photos is **Standard**.
2. **No per-camera looks for now.** (The data now argues for a per-model baseline *under* a global look; the user said
   "As for the bodies... let me think": **open**.)
3. **Existing edits** (sidecars without a look) are read as **Linear** and render exactly as before.
4. **No formal versioning**: a shipped look is immutable; any pixel-changing change is a new look with a new stable id
   (e.g. `standard-2`); display name separate from id; old sidecars keep their id; new photos get the newest default;
   an unknown id (sidecar from a newer build) falls back gracefully with a warning.
5. **Copy/paste carries the look** (the user: "as you say, copy it too"): the ADR's argument is that every slider is
   relative to the look, so pasting sliders without it onto a Linear photo copies the numbers but not the picture; white
   balance is also pasted by default.
6. **Reset moves an old Linear photo to Standard** (agreed).
7. **Names:** the concept is **Base Look**; today's `arraw::Look` (a bundle of settings to carry onto another photograph)
   is renamed **`CopiedSettings`**, with the names built on it (`lookOf`, `withLook`, `AppliedLook`, `SettingScope::Look`,
   Python's `with_look`) following. A breaking change to the API and Python (about 190 occurrences in `include/`, `src/`,
   `tests/`), to be done as a separate mechanical change before the Base Look is implemented. **Not started**; the user has
   not yet said to start it. UI strings and docs that say "look" for a snapshot or a copy are reworded in the same change.
8. **Fitting target:** "somewhere between the median [of the other renderers] and the camera JPG".
9. **Shoulder:** the fixed shoulder of 25 is adequate (E1, 4.7; the user said "experiment with this").
10. **Sample handling:** filter the fit by metadata (ALO/DRO off) ("try this"); ALO-off 80D pairs may not be findable.

### 7.2 ADR 060 as drafted (Proposed; written by an Opus agent; uncommitted)

- Placement: baseline exposure is a multiply in linear light composed into the colour matrix `toWorking` (same pixels before
  or after white balance; masks, shader and eyedropper unchanged). The base curve is applied first inside the existing
  Basic Tone step, before Contrast; Contrast then pivots on the look's own grey, not the fixed 0.459. The look feeds the
  shoulder and does not replace it (black stays 0, the curve never flattens into white and continues at slope one above
  white; the shoulder remains one absolute setting, default 25). No colour term in v1 (if needed later, an Oklab chroma factor
  multiplied into Saturation after the shoulder, ADR 027). Linear stays bit-identical (render digests unchanged; a look
  change never redoes noise reduction, lens or spots; the GPU needs one extra curve row); the look applies to RAW files only;
  the sidecar version goes to 4 once; a test pins each shipped look's resolved values (immutability).
- Rejected placements: baseline in the decode (clips the 16-bit output, forces a re-decode); a +1.3 EV Exposure default (the
  slider would not start at 0); base curve after Basic Tone, after the user curves or after the shoulder; the look as base
  values of Contrast and Blacks (cannot make the toe); the look replacing the shoulder.
- The ADR also records, as notes under the experiments, the E1 result and the ALO/per-body caveat for E3 (added in this
  session). Experiments listed: E1 shoulder (done), E2 colour, E3 per camera, E4 CPU cost, E5 pivot.
- Files: `docs/adr/060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md` (the first draft was told to name it 030;
  030 existed, 059 was the highest).

### 7.3 Not yet in ADR 060

The joint-fit result for E3 is only a short note; the prior-art section, DNG `BaselineExposure`, exposure-compensation
handling, a "Match Camera" look and makernote compensation are not in the ADR (the user was asked and had not answered
yet).

---

## 8. Open questions, options and recommendations

**Q1. Per-body baseline.** The data (5.7) shows a stable per-body baseline with a spread above the ADR's 0.5 EV
threshold (G16 against Sony 0.9 EV). Options: (A) one global baseline: simplest, G16 visibly too bright; (B) a small
per-model baseline table under the global curve (the DNG `BaselineExposure` idea): the look stays global; (C) a
sensor-class baseline (compact, APS-C, bigger): fewer entries, coarser; (D) per-photo auto baseline estimated from the
embedded preview (see Q2). Nobody else ships B. Recommendation: B, populated from fits, with a documented default for
unknown bodies; consider D as the way to populate and check the table. Unknown: what the default for an unknown body should be
(median of known? sensor-size class?), and how many bodies are needed before the table is credible (we have 5, three
with one shot). How to derive entries from a handful of shots per body.

**Q2. A "Match Camera" look** (LightCraft's approach): fit tone (and maybe colour) per photo from the embedded preview.
It reproduces the camera's picture style and ALO/DRO (a feature for some, a drawback for consistency across a shoot) and
needs a usable preview (some RAWs lack one or have a tiny one). To avoid LightCraft's drift the fitted values should be
stored (a small set of knots) in the sidecar so a photo always renders the same. It is per photo, not per camera, so
compatible with "no per-camera looks". Recommendation: document as an extension, not in the first implementation.
**Decided 2026-12-10:** recorded in ADR 060 as a deferred extension, with constraints so that v1 does not make it harder. Still open: where the fit runs and how long it takes.

**Q3. DNG `BaselineExposure`.** darktable and RapidRAW add it; LightCraft applies it only when there is no JPEG-fitted
look; greycard ignores it. For Arraw: add to the look's baseline for DNG files? Open (the ADR does not address it); I
would honour it. **Decided 2026-12-10:** noted in ADR 060, not developed now, because DNGs cannot be read yet.

**Q4. Exposure compensation (EXIF).** darktable cancels it by default; our data says the camera JPG does not (5.4).
Recommendation: do not compensate by default; optionally a "normalise to metered exposure" action later. **Decided 2026-12-10:** no compensation, since it is a deliberate choice of the photographer; recorded in ADR 060.

**Q5. Makernote compensation (ALO, DRO, ADL).** RapidRAW and darktable add a compensation from makernotes. For ALO shots
(80D) it might explain +0.2 to +0.4 EV; ALO is a tone adjustment and not a pure gain, so only with measurements. **Decided 2026-12-10:** ignore; recorded in ADR 060.

**Q6. The curve's parametrisation and the top end.** Candidates: control points on a log axis; a few parameters (toe, slope
in log, shoulder). The fit's top end (above -1.7 stops of Arraw default) needs a render at raised exposure. How does the
look's curve end at white relative to the sensor clip? (greycard maps the sensor clip to display white regardless of
baseline; ADR 060's look feeds the existing shoulder of 25 instead; the data says the shoulder setting does not matter at
this level.) How is the curve defined: as a function of linear Arraw units after the baseline gain, or relative to a
pivot? Contrast pivots on the look's grey in the ADR: which grey?

**Priority 2026-12-10: the Sony A6400 and A6700 are the bodies that matter; a poor match on others (400D, 80D, G16) is acceptable (ADR 060).**

**Decided 2026-12-10: the target is the camera JPG alone, with as few parameters as possible; the other editors are ignored (ADR 060). The text below is kept as history.**

**Q7. The target: between the median and the camera.** Where exactly on that line? Suggestion (a plan only): fit against the
camera/preview on non-adaptive shots; measure, on the 8 scenes that have all five renderings, where the median of the other
editors sits relative to the camera as a function of L\*; apply a fixed blend of that offset to the larger fit. The offset's
transferability across scenes is unproven; check with 4-5 new RAWs on RapidRAW or greycard (LightCraft tracks the camera and
adds nothing).

**Q8. Colour (E2).** *Decided 2026-12-10: Sony Neutral is the target, no colour term in v1 (ADR 060).* Not yet measured under tone matching. Plan: fit tone first, re-measure chroma per hue sector, accept a
colour term only if outside ±10%. Reds, magentas, cyans and skin are missing from the samples. LightCraft's chroma-versus-lightness
curve (shadows up to 1.4x, highlights drop to 0.1-0.3x) is a hint about what cameras do.

**Q9. Which look names and how many.** The user suggested Linear, Default and "perhaps others". Candidates: Linear, Standard,
and later Vivid, Flat, a darktable-like "Soft". Only Linear and Standard have been discussed concretely. The naming of
"Standard" against "Default" is open (the user wrote "Default" first, then accepted "Standard").

**Q10. Rename of `Look` to `CopiedSettings`.** To be done first, mechanically. Options for the execution: a Sonnet sub-agent
with both test suites; the user prefers to commit themselves.

**Q11. Per-model baseline versus immutability.** If the table changes, photos change. By the immutability rule a changed
table is a new look id (`standard-2`); that is acceptable but makes tables expensive to improve. Alternative: the baseline
table is part of the look's identity and changes only with it. Open.

**Q12. Behaviour for non-RAW inputs.** *Postponed 2026-12-11: DNG cannot be read yet (ADR 060).* The ADR applies the look to RAW files only (JPEG and TIFF unaffected). What about DNG
with an embedded profile and linear DNGs? Open.

**Q13. Interaction with other planned features.** Lens corrections (the in-camera JPGs have lens corrections applied; Arraw's
default has none: a possible source of small quantile differences), the histogram/curve UI (the curve editor should show or
hide the base curve?), masks and local adjustments (they act on the tone chain; unchanged per ADR 060), snapshots, presets
(develop presets carry the look?). Mostly in ADR 060; to review when implementing.

**Q14. Cost and parity.** CPU Pointwise pass timing at 24 MP (E4), GPU shader parity, cache/checkpoint keys; the ADR says one
extra curve row on the GPU.

**Q15. Licensing hygiene.** If anything from greycard (GPL-3.0), RapidRAW (AGPL-3.0), darktable (GPL-3.0) or LightCraft
(MIT/Apache) is ever adopted beyond ideas and published numbers, attribution and licence compatibility must be
checked at that point. This study copied no code.

---

## 9. Next steps and data wanted

**Analysis, not yet done**

1. Re-render with raised exposure and extend the joint fit to the top end (exclude the shoulder region; undo the gain in x).
2. E2: chroma per hue sector after tone matching.
3. Fit and validate a parametrised curve (the shape that will go in the look), against both the preview and the median-of-others
   blend; cross-validate by body (leave one body out).
4. E3 follow-up: more bodies and shots; the 80D with ALO off; check how the estimate varies per shot (noise floor 0.1 EV).
5. E5: the contrast pivot; E4: CPU timing.
6. The "between" blend transferability check on 4-5 new RAWs with RapidRAW or greycard.
7. Plot the prior-art curves (greycard's ACES fit with its gain, RapidRAW's "basic", darktable's sigmoid with +0.7 EV, LightCraft's
   D780 pooled curve) against our fitted curve, in the common axes of 4.6.

**Decisions to take (section 8)**: Q1 (per-body baseline and its default), Q2 (Match Camera), Q3 (DNG baseline), Q4 (exposure
compensation), Q5 (makernote compensation), Q7 (target blend), then update ADR 060 accordingly (prior art, the points above,
the joint-fit result) and start the `Look` to `CopiedSettings` rename.

**Data wanted from the user**: more bodies, ideally other makes (Nikon, Fujifilm, Olympus/OM, Panasonic) and full-frame or
older bodies (each tells us whether the spread is per model or per sensor class); more compact or 1" shots (three G16
shots are thin); skin and reds, low-key and high-key scenes, strong sky (the top end; `_XYZ9799`); exposure compensation 0 where
possible; no adaptive tone (ALO, DRO, HDR, Active D-Lighting off), standard or neutral picture style; Canon 80D with ALO off
if available; RAWs alone are enough (the embedded preview is the target; no JPG or other editor's exports needed).
The user said they cannot necessarily find 80D pairs with ALO off; options were to hold the 80D out as a test set, use the
median of other editors as its target, or have Claude scan a folder by EXIF.

---

## 10. Reproduction

Scripts are in `base-look-study/scripts/`. **They have hard-coded paths** to the session's scratchpad
(`/tmp/claude-1000/-workspace/87ab87cb-7e47-4c32-b9fc-2c19e8f40db0/scratchpad`) and to `/workspace/samples/curve_check`;
adapt `SP`, `S`, `ROOT` and the output directories before use. Run with `uv run --with numpy --with pillow --with matplotlib
python <script>` from the scripts directory (not with `-I`, which hides the sibling `load.py`).

| script | what it does |
|---|---|
| `load.py` | loaders and colour conversion (sRGB and Adobe RGB to CIELAB), renderer paths, `ARRAW_DIR` environment override for the Arraw directory |
| `crop_probe.py` | finds where the in-camera square crop sits in portrait renderings (correlation against LightCraft's square output) |
| `analyse.py <outdir>` | section 4.1-4.2: percentiles, standard deviation, chroma, hue sectors, quantile-difference, histogram and hue figures, contact sheets, `stats.json` |
| `curves.py` | effective tone curves against Arraw's linear luminance (4.6) |
| `vs_camera.py` | deviation against camera L\* (4.5) |
| `e1.py` | shoulder sweep (4.7) |
| `alo.py` | ALO group comparison (5.3) |
| `newset.py` | embedded preview against JPG, and the new bodies (5.1, 5.6; has not been updated for the orientation fix; the fix is in `jointfit.py`) |
| `jointfit.py [defdir] [outdir] [excluded,images]` | the joint fit (5.7) |

Arraw renders used (all with `--no-sidecar --config-dir <empty> --format jpeg --encoding srgb --bit-depth 8 --resize 2048`,
output directory pre-created): default (`all_def`), `--exposure 1.3` (`exp13`), `--exposure 1.3 --contrast 40 --blacks -30`
(`exp13c`), the same with `--filmic-highlights 0` (`sh0`) and `50` (`sh50`). Embedded previews: `exiftool -b -PreviewImage
<raw> > <name>.PreviewImage.jpg` (`-JpgFromRaw` as the fallback). The 0.4.2 Arraw exports are the user's own
(`samples/curve_check/arraw/`).

Result data in `base-look-study/data/`: `joint_fit.json` (gains, curve knots, per-image numbers),
`stats_arraw-0.4.2.json`, `stats_arraw-0.5.0.json`, `stats_exp1.3_c40_b-30.json`.

---

## 11. Limitations and pitfalls met

### 11.1 Pitfalls hit in this analysis (so they are not hit again)

- **Embedded previews carry no orientation tag.** A first run of the joint fit treated three portrait previews as
  landscape and centre-cropped Arraw's portrait render to a landscape aspect: it compared different parts of the scene and
  gave 12.6 L\* rms on `_XYW0937`. Always apply the RAW's `Orientation` to the preview (codes 3, 6, 8 map to rotate 180,
  270, 90 in Pillow).
- **`from load import *` shadows the module name** in scripts that then call `load.load(...)`; import the module under another
  name.
- **The `arraw-cli export` output directory must exist.**
- **Colour space tags.** `ColorSpace = Uncalibrated` plus interop `R03` means Adobe RGB (no ICC). Converting as sRGB would make
  such JPGs look duller. The RAW's tag and the JPG's tag may differ (`_MG_1870`).
- **`-I` mode** hides sibling modules; run scripts without it.
- **Percentile axes exaggerate kinks** (4.6); prefer the camera-L\* axis.
- **Arraw's default render never reaches the scene range above about -1.7 stops** (p99 L\* 61), so anything fitted from it
  is unconstrained at the top; the 8-bit sRGB quantisation also limits the deepest tones (Y below about 1e-3).

### 11.2 Limitations of the data and the claims

- 17 RAWs, 5 bodies (three with at most one non-adaptive shot), mostly outdoor, no reds or skin, few high-ISO frames.
- Distribution matching only: no registration, so local contrast, sharpening, noise reduction and lens corrections are not assessed. The
  in-camera JPEGs have lens corrections the Arraw renders do not.
- The camera JPG is one manufacturer look per body, picture-style-dependent, and for adaptive shots scene-dependent.
- The "other editors" comparison covers only the first 8 scenes; their versions (LightCraft, RapidRAW) were not recorded;
  all were at default settings by the user's statement and the empty `history` of the greycard sidecars (the other two
  editors' defaults were not independently confirmed).
- The percentiles are averaged over images, which hides per-image behaviour (see the tables in 5.3 and 5.7).
- The ALO explanation of the 80D scatter is a hypothesis: no ALO-off 80D file exists in the set.
- The prior-art studies are code readings by sub-agents; items marked unverified were not checked; nothing was built or run.
  The scripts' tabulations of other editors' curves were not saved.
- Wording in this document of "the user wants..." is from the session's transcript; the ADR text is a draft and may deviate.

---

## 12. Licences

- Arraw is GPL-3.0 (`/workspace/LICENSE`).
- LightCraft: MIT OR Apache-2.0 (`LICENSE-MIT`, `LICENSE-APACHE`, `NOTICE`; copyright ArtCraft Team and the LightCraft contributors).
- greycard: GPL-3.0 (`LICENSE`).
- darktable: GPL-3.0.
- RapidRAW: AGPL-3.0.

All four studies described approaches and numbers only; no code was copied into Arraw or into this document beyond short
identifiers and the formulae of public curve fits (e.g. the Narkowicz ACES fit). Any adoption of code or data tables must
be reviewed at that time (GPL-3.0 and AGPL-3.0 combinations, attribution).

---

## 13. Index of artefacts

In the repository (untracked at the time of writing):

- `docs/ideas/base-look-study.md` (this file); `docs/ideas/base-look-study/scripts/*.py`; `docs/ideas/base-look-study/data/*.json`
- `docs/adr/060-a-base-look-is-a-gain-and-a-curve-under-the-tone-controls.md` (Proposed)
- `docs/reviews/claude-sonnet-5-5_2026-12-08_curve-check.md` and the folder `docs/reviews/claude-sonnet-5-5_2026-12-08_curve-check/`
  (figures: `tone_quantiles.png`, `histograms.png`, `hue_chroma.png`, `vs_camera.png`, `effective_curves_exp13.png`, `joint_fit.png`;
  contact sheets `sheet_*.jpg`, camera, Arraw, greycard, LightCraft, RapidRAW from left to right)

Not in the repository (session scratchpad, lost when it is cleaned): the exported renders, embedded previews, the clones of
the four editors (`.../scratchpad/ext/`), and the agent transcripts.
